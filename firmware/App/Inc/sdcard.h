/* sdcard.h - microSD presence/health check over SDIO (1-bit, polling). Diagnostics only:
 * the product log lives in the W25Q flash, so a missing card never affects the product. */
#ifndef SDCARD_H
#define SDCARD_H

#include <stdint.h>

/* Initialises the card and reads block 0. Returns 1 if a card answered; capacity in MB. */
int sdcard_probe(uint32_t *capacity_mb, char *info, int info_size);

#endif
