/*
 * lcd_st7789.c - ST7789V3 240x240 LCD on FSMC bank 1 NE3 (8-bit), A18 = D/C.
 * Bus timing and the controller init sequence follow the RT-Thread RT-Spark driver
 * (libraries/Board_Drivers/lcd/drv_lcd.c); the code is a new STM32 HAL implementation.
 */
#include "lcd_st7789.h"

#include "FreeRTOS.h"
#include "app_log.h"
#include "board_pins.h"
#include "bsp.h"
#include "task.h"

typedef struct {
  volatile uint8_t reg;    /* A18 = 0: command */
  volatile uint8_t pad;
  volatile uint8_t ram;    /* A18 = 1: data (address +2 on this mapping) */
} lcd_port_t;
#define LCD ((lcd_port_t *)LCD_BASE_ADDR)

static SRAM_HandleTypeDef hsram;

static inline void wr_cmd(uint8_t c) { LCD->reg = c; }
static inline void wr_data(uint8_t d) { LCD->ram = d; }
static inline uint8_t rd_data(void) { return LCD->ram; }

static void cmd_data(uint8_t c, const uint8_t *d, int n)
{
  wr_cmd(c);
  for (int i = 0; i < n; i++)
    wr_data(d[i]);
}

static void delay_ms(uint32_t ms)
{
  if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING)
    vTaskDelay(pdMS_TO_TICKS(ms));
  else
    HAL_Delay(ms);
}

static void fsmc_gpio_init(void)
{
  GPIO_InitTypeDef g = {0};
  __HAL_RCC_FSMC_CLK_ENABLE();
  g.Mode = GPIO_MODE_AF_PP;
  g.Pull = GPIO_NOPULL;
  g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  g.Alternate = GPIO_AF12_FSMC;
  /* D2 PD0, D3 PD1, NOE PD4, NWE PD5, A18 PD13, D0 PD14, D1 PD15 */
  g.Pin = GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_4 | GPIO_PIN_5 | GPIO_PIN_13 | GPIO_PIN_14 | GPIO_PIN_15;
  HAL_GPIO_Init(GPIOD, &g);
  /* D4..D7 PE7..PE10 */
  g.Pin = GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_10;
  HAL_GPIO_Init(GPIOE, &g);
  /* NE3 PG10 */
  g.Pin = GPIO_PIN_10;
  HAL_GPIO_Init(GPIOG, &g);

  GPIO_InitTypeDef o = {0};
  o.Mode = GPIO_MODE_OUTPUT_PP;
  o.Pull = GPIO_NOPULL;
  o.Speed = GPIO_SPEED_FREQ_LOW;
  o.Pin = LCD_RST_PIN;
  HAL_GPIO_Init(LCD_RST_PORT, &o);
  o.Pin = LCD_BL_PIN;
  HAL_GPIO_WritePin(LCD_BL_PORT, LCD_BL_PIN, GPIO_PIN_RESET);
  HAL_GPIO_Init(LCD_BL_PORT, &o);
}

static int fsmc_init(void)
{
  FSMC_NORSRAM_TimingTypeDef rd = {0}, wr = {0};
  hsram.Instance = FSMC_NORSRAM_DEVICE;
  hsram.Extended = FSMC_NORSRAM_EXTENDED_DEVICE;
  hsram.Init.NSBank = FSMC_NORSRAM_BANK3;
  hsram.Init.DataAddressMux = FSMC_DATA_ADDRESS_MUX_DISABLE;
  hsram.Init.MemoryType = FSMC_MEMORY_TYPE_SRAM;
  hsram.Init.MemoryDataWidth = FSMC_NORSRAM_MEM_BUS_WIDTH_8;
  hsram.Init.BurstAccessMode = FSMC_BURST_ACCESS_MODE_DISABLE;
  hsram.Init.WaitSignalPolarity = FSMC_WAIT_SIGNAL_POLARITY_LOW;
  hsram.Init.WrapMode = FSMC_WRAP_MODE_DISABLE;
  hsram.Init.WaitSignalActive = FSMC_WAIT_TIMING_BEFORE_WS;
  hsram.Init.WriteOperation = FSMC_WRITE_OPERATION_ENABLE;
  hsram.Init.WaitSignal = FSMC_WAIT_SIGNAL_DISABLE;
  hsram.Init.ExtendedMode = FSMC_EXTENDED_MODE_ENABLE;
  hsram.Init.AsynchronousWait = FSMC_ASYNCHRONOUS_WAIT_DISABLE;
  hsram.Init.WriteBurst = FSMC_WRITE_BURST_DISABLE;
  hsram.Init.PageSize = FSMC_PAGE_SIZE_NONE;
  /* RT-Spark BSP values (HCLK 168 MHz) */
  rd.AddressSetupTime = 0x0F;
  rd.AddressHoldTime = 0x00;
  rd.DataSetupTime = 60;
  rd.BusTurnAroundDuration = 0;
  rd.CLKDivision = 16;   /* unused in mode A, must be in range for the HAL check */
  rd.DataLatency = 17;
  rd.AccessMode = FSMC_ACCESS_MODE_A;
  wr.AddressSetupTime = 9;
  wr.AddressHoldTime = 0x00;
  wr.DataSetupTime = 8;
  wr.BusTurnAroundDuration = 0;
  wr.CLKDivision = 16;
  wr.DataLatency = 17;
  wr.AccessMode = FSMC_ACCESS_MODE_A;
  return HAL_SRAM_Init(&hsram, &rd, &wr) == HAL_OK;
}

static uint8_t read_reg1(uint8_t cmd)
{
  wr_cmd(cmd);
  (void)rd_data();   /* dummy */
  return rd_data();
}

/* Console 'lcd': dump the bus configuration, read status registers, then show test colours. */
void lcd_debug(int reinit)
{
  app_log("FSMC BCR3 %08lX BTR3 %08lX BWTR3 %08lX", (unsigned long)FSMC_Bank1->BTCR[4],
          (unsigned long)FSMC_Bank1->BTCR[5], (unsigned long)FSMC_Bank1E->BWTR[4]);
  app_log("GPIOD MODER %08lX AFR %08lX %08lX", (unsigned long)GPIOD->MODER, (unsigned long)GPIOD->AFR[0], (unsigned long)GPIOD->AFR[1]);
  app_log("GPIOE MODER %08lX AFR %08lX %08lX", (unsigned long)GPIOE->MODER, (unsigned long)GPIOE->AFR[0], (unsigned long)GPIOE->AFR[1]);
  app_log("GPIOG MODER %08lX AFR %08lX %08lX", (unsigned long)GPIOG->MODER, (unsigned long)GPIOG->AFR[0], (unsigned long)GPIOG->AFR[1]);
  app_log("PD3(RST) out=%d  PF9(BL) out=%d", (int)((GPIOD->ODR >> 3) & 1u), (int)((GPIOF->ODR >> 9) & 1u));
  IWDG->KR = 0xAAAAu;
  if (reinit)
    app_log("re-init: id %06lX", (unsigned long)lcd_init());
  app_log("RDDID(04)->%02X  RDDST(09)->%02X  RDDPM(0A)->%02X  RDDCOLMOD(0C)->%02X  ID1(DA)->%02X ID2(DB)->%02X ID3(DC)->%02X",
          read_reg1(0x04), read_reg1(0x09), read_reg1(0x0A), read_reg1(0x0C), read_reg1(0xDA), read_reg1(0xDB), read_reg1(0xDC));
  static const uint16_t cols[] = {C_RED, C_GREEN, C_BLUE, C_WHITE, C_BLACK};
  static const char *const names[] = {"red", "green", "blue", "white", "black"};
  for (int i = 0; i < 5; i++) {
    app_log("fill %s", names[i]);
    lcd_fill(cols[i]);
    for (int k = 0; k < 3; k++) {
      IWDG->KR = 0xAAAAu;   /* the ui task (which feeds the watchdog) is suspended */
      delay_ms(500);
    }
  }
}

/* ---- bit-banged 8080 bus test: same pins as GPIOs, no FSMC (console 'lcd bitbang') ---- */
#define BB_CS(v)  HAL_GPIO_WritePin(GPIOG, GPIO_PIN_10, (v) ? GPIO_PIN_SET : GPIO_PIN_RESET)
#define BB_DC(v)  HAL_GPIO_WritePin(GPIOD, GPIO_PIN_13, (v) ? GPIO_PIN_SET : GPIO_PIN_RESET)
#define BB_RD(v)  HAL_GPIO_WritePin(GPIOD, GPIO_PIN_4, (v) ? GPIO_PIN_SET : GPIO_PIN_RESET)
#define BB_WR(v)  HAL_GPIO_WritePin(GPIOD, GPIO_PIN_5, (v) ? GPIO_PIN_SET : GPIO_PIN_RESET)
#define BB_DPINS_D (GPIO_PIN_14 | GPIO_PIN_15 | GPIO_PIN_0 | GPIO_PIN_1)
#define BB_DPINS_E (GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_10)

static void bb_data_mode(int output)
{
  GPIO_InitTypeDef g = {0};
  g.Mode = output ? GPIO_MODE_OUTPUT_PP : GPIO_MODE_INPUT;
  g.Pull = GPIO_NOPULL;
  g.Speed = GPIO_SPEED_FREQ_HIGH;
  g.Pin = BB_DPINS_D;
  HAL_GPIO_Init(GPIOD, &g);
  g.Pin = BB_DPINS_E;
  HAL_GPIO_Init(GPIOE, &g);
}

static void bb_put(uint8_t v)
{
  uint32_t d = ((v & 1u) ? GPIO_PIN_14 : 0) | ((v & 2u) ? GPIO_PIN_15 : 0) | ((v & 4u) ? GPIO_PIN_0 : 0) | ((v & 8u) ? GPIO_PIN_1 : 0);
  uint32_t e = (uint32_t)((v >> 4) & 0xFu) << 7;
  GPIOD->BSRR = d | ((uint32_t)(BB_DPINS_D & ~d) << 16);
  GPIOE->BSRR = e | ((uint32_t)(BB_DPINS_E & ~e) << 16);
}

static void bb_write(int dc, uint8_t v)
{
  BB_DC(dc);
  bb_put(v);
  BB_WR(0);
  bsp_delay_us(1);
  BB_WR(1);
  bsp_delay_us(1);
}

static uint8_t bb_read(void)
{
  BB_DC(1);
  BB_RD(0);
  bsp_delay_us(2);
  uint32_t d = GPIOD->IDR, e = GPIOE->IDR;
  BB_RD(1);
  bsp_delay_us(1);
  return (uint8_t)(((d >> 14) & 1u) | (((d >> 15) & 1u) << 1) | ((d & 1u) << 2) | (((d >> 1) & 1u) << 3) | (((e >> 7) & 0xFu) << 4));
}

void lcd_bitbang_test(void)
{
  GPIO_InitTypeDef g = {0};
  g.Mode = GPIO_MODE_OUTPUT_PP;
  g.Pull = GPIO_NOPULL;
  g.Speed = GPIO_SPEED_FREQ_HIGH;
  BB_CS(1); BB_RD(1); BB_WR(1); BB_DC(1);
  g.Pin = GPIO_PIN_13 | GPIO_PIN_4 | GPIO_PIN_5;
  HAL_GPIO_Init(GPIOD, &g);
  g.Pin = GPIO_PIN_10;
  HAL_GPIO_Init(GPIOG, &g);
  bb_data_mode(1);

  HAL_GPIO_WritePin(LCD_RST_PORT, LCD_RST_PIN, GPIO_PIN_RESET);
  delay_ms(100);
  HAL_GPIO_WritePin(LCD_RST_PORT, LCD_RST_PIN, GPIO_PIN_SET);
  delay_ms(120);
  BB_CS(0);

  bb_write(0, 0x04);
  bb_data_mode(0);
  uint8_t id[4];
  for (int i = 0; i < 4; i++)
    id[i] = bb_read();
  bb_data_mode(1);
  app_log("bitbang RDDID: %02X %02X %02X %02X (expect dummy, 85 or 81, B3 ...)", id[0], id[1], id[2], id[3]);

  /* the same ST7789 init as lcd_init(), as {cmd, n, data...} */
  static const uint8_t seq[] = {
    0x36, 1, 0x00,  0x3A, 1, 0x65,  0xB2, 5, 0x0C, 0x0C, 0x00, 0x33, 0x33,  0xB7, 1, 0x35,  0xBB, 1, 0x37,
    0xC0, 1, 0x2C,  0xC2, 1, 0x01,  0xC3, 1, 0x12,  0xC4, 1, 0x20,  0xC6, 1, 0x0F,  0xD0, 2, 0xA4, 0xA1,
    0xE0, 14, 0xD0, 0x04, 0x0D, 0x11, 0x13, 0x2B, 0x3F, 0x54, 0x4C, 0x18, 0x0D, 0x0B, 0x1F, 0x23,
    0xE1, 14, 0xD0, 0x04, 0x0C, 0x11, 0x13, 0x2C, 0x3F, 0x44, 0x51, 0x2F, 0x1F, 0x1F, 0x20, 0x23,
    0x21, 0,  0x11, 0};
  for (unsigned i = 0; i < sizeof seq;) {
    bb_write(0, seq[i]);
    unsigned n = seq[i + 1];
    for (unsigned k = 0; k < n; k++)
      bb_write(1, seq[i + 2 + k]);
    i += 2 + n;
  }
  delay_ms(120);
  bb_write(0, 0x29);
  IWDG->KR = 0xAAAAu;

  static const uint8_t win[] = {0x00, 0x00, 0x00, 0xEF};
  bb_write(0, 0x2A); for (int i = 0; i < 4; i++) bb_write(1, win[i]);
  bb_write(0, 0x2B); for (int i = 0; i < 4; i++) bb_write(1, win[i]);
  bb_write(0, 0x2C);
  uint16_t red = C_RED;
  for (int32_t n = 0; n < LCD_W * LCD_H; n++) {
    bb_write(1, (uint8_t)(red >> 8));
    bb_write(1, (uint8_t)red);
    if ((n & 0x3FFF) == 0)
      IWDG->KR = 0xAAAAu;
  }
  BB_CS(1);
  app_log("bitbang: init sent and screen filled RED - is the LCD red now?");
  for (int k = 0; k < 10; k++) {   /* hold it 5 s so it can be seen */
    IWDG->KR = 0xAAAAu;
    delay_ms(500);
  }
  fsmc_gpio_init();   /* back to the FSMC driver */
  app_log("restored FSMC: id %06lX", (unsigned long)lcd_init());
}

void lcd_backlight(int on) { HAL_GPIO_WritePin(LCD_BL_PORT, LCD_BL_PIN, on ? GPIO_PIN_SET : GPIO_PIN_RESET); }

uint32_t lcd_init(void)
{
  fsmc_gpio_init();
  if (!fsmc_init())
    return 0;

  HAL_GPIO_WritePin(LCD_RST_PORT, LCD_RST_PIN, GPIO_PIN_RESET);
  delay_ms(100);
  HAL_GPIO_WritePin(LCD_RST_PORT, LCD_RST_PIN, GPIO_PIN_SET);
  delay_ms(100);

  wr_cmd(0x04);   /* read display ID: dummy byte, then ID1..ID3 */
  (void)rd_data();
  uint32_t id = (uint32_t)rd_data() << 16;
  id |= (uint32_t)rd_data() << 8;
  id |= rd_data();

  static const uint8_t porch[] = {0x0C, 0x0C, 0x00, 0x33, 0x33};
  static const uint8_t pwr1[] = {0xA4, 0xA1};
  static const uint8_t gamma_p[] = {0xD0, 0x04, 0x0D, 0x11, 0x13, 0x2B, 0x3F, 0x54, 0x4C, 0x18, 0x0D, 0x0B, 0x1F, 0x23};
  static const uint8_t gamma_n[] = {0xD0, 0x04, 0x0C, 0x11, 0x13, 0x2C, 0x3F, 0x44, 0x51, 0x2F, 0x1F, 0x1F, 0x20, 0x23};
  uint8_t b;
  b = 0x00; cmd_data(0x36, &b, 1);   /* MADCTL */
  b = 0x65; cmd_data(0x3A, &b, 1);   /* RGB565 */
  cmd_data(0xB2, porch, sizeof porch);
  b = 0x35; cmd_data(0xB7, &b, 1);
  b = 0x37; cmd_data(0xBB, &b, 1);
  b = 0x2C; cmd_data(0xC0, &b, 1);
  b = 0x01; cmd_data(0xC2, &b, 1);
  b = 0x12; cmd_data(0xC3, &b, 1);
  b = 0x20; cmd_data(0xC4, &b, 1);
  b = 0x0F; cmd_data(0xC6, &b, 1);
  cmd_data(0xD0, pwr1, sizeof pwr1);
  cmd_data(0xE0, gamma_p, sizeof gamma_p);
  cmd_data(0xE1, gamma_n, sizeof gamma_n);
  wr_cmd(0x21);   /* inversion on (IPS panel) */
  wr_cmd(0x11);   /* sleep out */
  delay_ms(120);
  wr_cmd(0x29);   /* display on */

  lcd_fill(C_BLACK);
  lcd_backlight(1);
  return id;
}

static void set_window(int x0, int y0, int x1, int y1)
{
  wr_cmd(0x2A);
  wr_data((uint8_t)(x0 >> 8)); wr_data((uint8_t)x0);
  wr_data((uint8_t)(x1 >> 8)); wr_data((uint8_t)x1);
  wr_cmd(0x2B);
  wr_data((uint8_t)(y0 >> 8)); wr_data((uint8_t)y0);
  wr_data((uint8_t)(y1 >> 8)); wr_data((uint8_t)y1);
  wr_cmd(0x2C);
}

void lcd_fill_rect(int x, int y, int w, int h, uint16_t color)
{
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > LCD_W) w = LCD_W - x;
  if (y + h > LCD_H) h = LCD_H - y;
  if (w <= 0 || h <= 0)
    return;
  set_window(x, y, x + w - 1, y + h - 1);
  uint8_t hi = (uint8_t)(color >> 8), lo = (uint8_t)color;
  for (int32_t n = (int32_t)w * h; n > 0; n--) {
    wr_data(hi);
    wr_data(lo);
  }
}

void lcd_fill(uint16_t color) { lcd_fill_rect(0, 0, LCD_W, LCD_H, color); }

/* Classic 5x7 font, ASCII 0x20..0x7E, 5 columns per glyph, bit 0 = top row. */
static const uint8_t font5x7[95][5] = {
  {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},{0x14,0x7F,0x14,0x7F,0x14},
  {0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},{0x36,0x49,0x56,0x20,0x50},{0x00,0x05,0x03,0x00,0x00},
  {0x00,0x1C,0x22,0x41,0x00},{0x00,0x41,0x22,0x1C,0x00},{0x14,0x08,0x3E,0x08,0x14},{0x08,0x08,0x3E,0x08,0x08},
  {0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},{0x20,0x10,0x08,0x04,0x02},
  {0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
  {0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
  {0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},{0x00,0x56,0x36,0x00,0x00},
  {0x08,0x14,0x22,0x41,0x00},{0x14,0x14,0x14,0x14,0x14},{0x00,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},
  {0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
  {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},{0x3E,0x41,0x49,0x49,0x7A},
  {0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},{0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},
  {0x7F,0x40,0x40,0x40,0x40},{0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
  {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},
  {0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},
  {0x63,0x14,0x08,0x14,0x63},{0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},{0x00,0x7F,0x41,0x41,0x00},
  {0x02,0x04,0x08,0x10,0x20},{0x00,0x41,0x41,0x7F,0x00},{0x04,0x02,0x01,0x02,0x04},{0x40,0x40,0x40,0x40,0x40},
  {0x00,0x01,0x02,0x04,0x00},{0x20,0x54,0x54,0x54,0x78},{0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},
  {0x38,0x44,0x44,0x48,0x7F},{0x38,0x54,0x54,0x54,0x18},{0x08,0x7E,0x09,0x01,0x02},{0x0C,0x52,0x52,0x52,0x3E},
  {0x7F,0x08,0x04,0x04,0x78},{0x00,0x44,0x7D,0x40,0x00},{0x20,0x40,0x44,0x3D,0x00},{0x7F,0x10,0x28,0x44,0x00},
  {0x00,0x41,0x7F,0x40,0x00},{0x7C,0x04,0x18,0x04,0x78},{0x7C,0x08,0x04,0x04,0x78},{0x38,0x44,0x44,0x44,0x38},
  {0x7C,0x14,0x14,0x14,0x08},{0x08,0x14,0x14,0x18,0x7C},{0x7C,0x08,0x04,0x04,0x08},{0x48,0x54,0x54,0x54,0x20},
  {0x04,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},{0x3C,0x40,0x30,0x40,0x3C},
  {0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},{0x44,0x64,0x54,0x4C,0x44},{0x00,0x08,0x36,0x41,0x00},
  {0x00,0x00,0x7F,0x00,0x00},{0x00,0x41,0x36,0x08,0x00},{0x10,0x08,0x08,0x10,0x08},
};

static void draw_char(int x, int y, char c, int scale, uint16_t fg, uint16_t bg)
{
  if (c < 0x20 || c > 0x7E)
    c = '?';
  const uint8_t *glyph = font5x7[c - 0x20];
  int w = 6 * scale, h = 8 * scale;
  if (x < 0 || y < 0 || x + w > LCD_W || y + h > LCD_H)
    return;
  set_window(x, y, x + w - 1, y + h - 1);
  for (int row = 0; row < 8; row++) {
    for (int sy = 0; sy < scale; sy++) {
      for (int col = 0; col < 6; col++) {
        int on = col < 5 && row < 7 && (glyph[col] >> row) & 1;
        uint16_t px = on ? fg : bg;
        for (int sx = 0; sx < scale; sx++) {
          wr_data((uint8_t)(px >> 8));
          wr_data((uint8_t)px);
        }
      }
    }
  }
}

int lcd_text(int x, int y, const char *s, int scale, uint16_t fg, uint16_t bg)
{
  for (; *s; s++) {
    draw_char(x, y, *s, scale, fg, bg);
    x += 6 * scale;
  }
  return x;
}

void lcd_text_field(int x, int y, int width, const char *s, int scale, uint16_t fg, uint16_t bg)
{
  int end = lcd_text(x, y, s, scale, fg, bg);
  if (end < x + width)
    lcd_fill_rect(end, y, x + width - end, 8 * scale, bg);
}
