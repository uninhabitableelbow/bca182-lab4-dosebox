/*
 * eventlog.h - persistent event log: 32-byte records in a ring of 64 sectors (256 KB) at the END
 * of the W25Q flash (the start is left alone in case it holds the board's factory demo data).
 * If the flash is missing or fails, records go to a 64-entry RAM ring and the UI says so.
 */
#ifndef EVENTLOG_H
#define EVENTLOG_H

#include <stdint.h>

typedef enum {
  EVT_BOOT = 1, EVT_STATE, EVT_DOSE_TAKEN, EVT_DOUBLE_DOSE, EVT_DOSE_MISSED, EVT_REMINDER,
  EVT_KNOCK, EVT_STORAGE_WARN, EVT_ACK, EVT_FAULT, EVT_NET, EVT_MANUAL_DOSE, EVT_LID_UNSCHEDULED,
  EVT_CONFIG,
} evt_type_t;

typedef struct __attribute__((packed)) {
  uint16_t magic;      /* 0xD05E */
  uint8_t type;        /* evt_type_t */
  uint8_t cls;         /* class or slot, 0xFF = n/a */
  uint32_t seq;        /* increasing across reboots */
  uint32_t unix_s;     /* RTC time (0 if the clock was never set) */
  uint32_t uptime_ms;
  int16_t temp_c100;
  uint16_t rh100;
  uint16_t conf1000;   /* model confidence x1000 */
  uint16_t value;      /* event-specific */
  uint8_t pad[6];
  uint16_t crc;        /* CRC-16/CCITT of the bytes before it */
} evt_record_t;

void eventlog_init_queue(void);                  /* before the scheduler */
/* Any task: queue an event for the logger task (never blocks). */
void eventlog_post(evt_type_t type, uint8_t cls, uint16_t conf1000, uint16_t value);
const char *eventlog_type_name(uint8_t type);

/* Logger task helpers (console): print the last n records through app_log. */
void eventlog_dump(int n);
int eventlog_erase(void);   /* erases the log region; 1 on success */
uint32_t eventlog_capacity(void);

#endif
