/* sdcard.c - SDIO card check (pins from the RT-Spark BSP .ioc: D0 PC8, CK PC12, CMD PD2). */
#include "sdcard.h"

#include <stdio.h>

#include "stm32f4xx_hal.h"

static SD_HandleTypeDef hsd;
static uint8_t block[512];   /* main SRAM; polling mode, no DMA */

void HAL_SD_MspInit(SD_HandleTypeDef *h)
{
  (void)h;
  GPIO_InitTypeDef g = {0};
  __HAL_RCC_SDIO_CLK_ENABLE();
  g.Mode = GPIO_MODE_AF_PP;
  g.Pull = GPIO_PULLUP;
  g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  g.Alternate = GPIO_AF12_SDIO;
  g.Pin = GPIO_PIN_8 | GPIO_PIN_12;   /* D0, CK (1-bit mode) */
  HAL_GPIO_Init(GPIOC, &g);
  g.Pin = GPIO_PIN_2;                 /* CMD */
  HAL_GPIO_Init(GPIOD, &g);
}

int sdcard_probe(uint32_t *capacity_mb, char *info, int info_size)
{
  hsd.Instance = SDIO;
  hsd.Init.ClockEdge = SDIO_CLOCK_EDGE_RISING;
  hsd.Init.ClockBypass = SDIO_CLOCK_BYPASS_DISABLE;
  hsd.Init.ClockPowerSave = SDIO_CLOCK_POWER_SAVE_DISABLE;
  hsd.Init.BusWide = SDIO_BUS_WIDE_1B;
  hsd.Init.HardwareFlowControl = SDIO_HARDWARE_FLOW_CONTROL_DISABLE;
  hsd.Init.ClockDiv = 4;   /* 48 MHz / (4 + 2) = 8 MHz after identification */
  *capacity_mb = 0;
  if (HAL_SD_Init(&hsd) != HAL_OK) {
    snprintf(info, (size_t)info_size, "no card (err 0x%lx)", (unsigned long)hsd.ErrorCode);
    HAL_SD_DeInit(&hsd);
    return 0;
  }
  HAL_SD_CardInfoTypeDef ci;
  HAL_SD_GetCardInfo(&hsd, &ci);
  *capacity_mb = (uint32_t)((uint64_t)ci.LogBlockNbr * ci.LogBlockSize / (1024u * 1024u));
  int ok = HAL_SD_ReadBlocks(&hsd, block, 0, 1, 1000) == HAL_OK;
  uint32_t t0 = HAL_GetTick();
  while (ok && HAL_SD_GetCardState(&hsd) != HAL_SD_CARD_TRANSFER && HAL_GetTick() - t0 < 500) {
  }
  snprintf(info, (size_t)info_size, "%s %lu MB, block 0 %s%s", ci.CardType == CARD_SDHC_SDXC ? "SDHC/XC" : "SDSC",
           (unsigned long)*capacity_mb, ok ? "read OK" : "READ FAILED",
           ok && block[510] == 0x55 && block[511] == 0xAA ? " (MBR/boot signature)" : "");
  return 1;
}
