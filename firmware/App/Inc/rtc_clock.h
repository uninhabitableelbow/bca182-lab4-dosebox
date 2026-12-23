/* rtc_clock.h - calendar RTC (LSE 32.768 kHz, LSI fallback) and battery-backed settings. */
#ifndef RTC_CLOCK_H
#define RTC_CLOCK_H

#include <stdint.h>

typedef struct {
  uint16_t year;
  uint8_t month, day, hour, minute, second;
} rtc_time_t;

/* Call from main() BEFORE any FreeRTOS object is created (uses HAL_Delay timeouts). */
void rtc_clock_init(void);
int rtc_clock_get(rtc_time_t *t);
int rtc_clock_set(const rtc_time_t *t);
uint32_t rtc_clock_unix(void);            /* seconds since 1970-01-01 (local time, no zone) */
const char *rtc_clock_source(void);       /* "LSE", "LSI" or "none" */
int rtc_clock_was_set(void);              /* 0 until the time was set once (backup domain flag) */
void rtc_clock_mark_set(void);
void rtc_clock_format(char *buf, int size);   /* "YYYY-MM-DD HH:MM:SS" */

/* Backup registers 1..4: dose times in minutes after midnight (+1, 0 = slot unused). */
#define DOSE_SLOTS 4
int rtc_dose_get(int slot);               /* minutes after midnight, or -1 */
void rtc_dose_set(int slot, int minutes); /* minutes < 0 clears the slot */

#endif
