/* LCD-only test: init the ST7789V3 over FSMC bank 3 exactly as RT-Thread's drv_lcd.c, then cycle
 * red / green / blue / white / black every second. Red LED (PF12) blinks to show the CPU runs. */
#include "stm32f4xx_hal.h"

#define LCD_CMD  (*(volatile uint8_t *)0x6803FFFEu)   /* A18 = 0 */
#define LCD_DATA (*(volatile uint8_t *)0x68040000u)   /* A18 = 1 */

void SysTick_Handler(void) { HAL_IncTick(); }

static SRAM_HandleTypeDef hsram;

static void wr_cmd(uint8_t c) { LCD_CMD = c; }
static void wr_data(uint8_t d) { LCD_DATA = d; }

static void fill(uint16_t c)
{
  wr_cmd(0x2A); wr_data(0); wr_data(0); wr_data(0); wr_data(239);
  wr_cmd(0x2B); wr_data(0); wr_data(0); wr_data(0); wr_data(239);
  wr_cmd(0x2C);
  for (int i = 0; i < 240 * 240; i++) { wr_data((uint8_t)(c >> 8)); wr_data((uint8_t)c); }
}

int main(void)
{
  HAL_Init();
  __HAL_RCC_GPIOD_CLK_ENABLE(); __HAL_RCC_GPIOE_CLK_ENABLE();
  __HAL_RCC_GPIOF_CLK_ENABLE(); __HAL_RCC_GPIOG_CLK_ENABLE();
  __HAL_RCC_FSMC_CLK_ENABLE();

  GPIO_InitTypeDef g = {0};
  g.Mode = GPIO_MODE_OUTPUT_PP; g.Speed = GPIO_SPEED_FREQ_LOW;
  g.Pin = GPIO_PIN_9 | GPIO_PIN_12;            /* PF9 backlight, PF12 red LED */
  HAL_GPIO_Init(GPIOF, &g);
  g.Pin = GPIO_PIN_3;                          /* PD3 LCD reset */
  HAL_GPIO_Init(GPIOD, &g);

  g.Mode = GPIO_MODE_AF_PP; g.Speed = GPIO_SPEED_FREQ_VERY_HIGH; g.Alternate = GPIO_AF12_FSMC;
  g.Pin = GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_4 | GPIO_PIN_5 | GPIO_PIN_13 | GPIO_PIN_14 | GPIO_PIN_15;
  HAL_GPIO_Init(GPIOD, &g);
  g.Pin = GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_10;
  HAL_GPIO_Init(GPIOE, &g);
  g.Pin = GPIO_PIN_10;
  HAL_GPIO_Init(GPIOG, &g);

  /* backlight on, reset pulse */
  HAL_GPIO_WritePin(GPIOF, GPIO_PIN_9, GPIO_PIN_SET);
  HAL_GPIO_WritePin(GPIOD, GPIO_PIN_3, GPIO_PIN_RESET);
  HAL_Delay(100);
  HAL_GPIO_WritePin(GPIOD, GPIO_PIN_3, GPIO_PIN_SET);
  HAL_Delay(100);

  FSMC_NORSRAM_TimingTypeDef rd = {0}, wr = {0};
  hsram.Instance = FSMC_NORSRAM_DEVICE;
  hsram.Extended = FSMC_NORSRAM_EXTENDED_DEVICE;
  hsram.Init.NSBank = FSMC_NORSRAM_BANK3;
  hsram.Init.MemoryType = FSMC_MEMORY_TYPE_SRAM;
  hsram.Init.MemoryDataWidth = FSMC_NORSRAM_MEM_BUS_WIDTH_8;
  hsram.Init.WriteOperation = FSMC_WRITE_OPERATION_ENABLE;
  hsram.Init.ExtendedMode = FSMC_EXTENDED_MODE_ENABLE;
  rd.AddressSetupTime = 15; rd.DataSetupTime = 60; rd.AccessMode = FSMC_ACCESS_MODE_A;
  wr.AddressSetupTime = 9;  wr.DataSetupTime = 8;  wr.AccessMode = FSMC_ACCESS_MODE_A;
  HAL_SRAM_Init(&hsram, &rd, &wr);
  HAL_Delay(100);

  static const uint8_t seq[] = {
    0x36, 1, 0x00,  0x3A, 1, 0x65,  0xB2, 5, 0x0C, 0x0C, 0x00, 0x33, 0x33,  0xB7, 1, 0x35,  0xBB, 1, 0x37,
    0xC0, 1, 0x2C,  0xC2, 1, 0x01,  0xC3, 1, 0x12,  0xC4, 1, 0x20,  0xC6, 1, 0x0F,  0xD0, 2, 0xA4, 0xA1,
    0xE0, 14, 0xD0, 0x04, 0x0D, 0x11, 0x13, 0x2B, 0x3F, 0x54, 0x4C, 0x18, 0x0D, 0x0B, 0x1F, 0x23,
    0xE1, 14, 0xD0, 0x04, 0x0C, 0x11, 0x13, 0x2C, 0x3F, 0x44, 0x51, 0x2F, 0x1F, 0x1F, 0x20, 0x23,
    0x21, 0,  0x11, 0};
  for (unsigned i = 0; i < sizeof seq;) {
    wr_cmd(seq[i]);
    for (unsigned k = 0; k < seq[i + 1]; k++) wr_data(seq[i + 2 + k]);
    i += 2u + seq[i + 1];
  }
  HAL_Delay(120);
  wr_cmd(0x29);

  static const uint16_t cols[] = {0xF800, 0x07E0, 0x001F, 0xFFFF, 0x0000};
  for (int n = 0;; n = (n + 1) % 5) {
    fill(cols[n]);
    HAL_GPIO_TogglePin(GPIOF, GPIO_PIN_12);
    HAL_Delay(1000);
  }
}
