/* eventlog.c - see eventlog.h. Also contains the logger task (event log + capture stream). */
#include "eventlog.h"

#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "app.h"
#include "app_log.h"
#include "queue.h"
#include "rtc_clock.h"
#include "semphr.h"
#include "task.h"
#include "w25q.h"

#define MAGIC          0xD05Eu
#define REGION_SECTORS 64u
#define REC_SIZE       ((uint32_t)sizeof(evt_record_t))
#define RECS_PER_SEC   (W25Q_SECTOR / REC_SIZE)
#define RAM_RING       64u

_Static_assert(sizeof(evt_record_t) == 32, "record must be 32 bytes");

typedef struct {
  uint8_t type, cls;
  uint16_t conf1000, value;
  uint32_t uptime_ms;
} post_t;

static QueueHandle_t log_q, cap_q;
static SemaphoreHandle_t log_mutex;
static uint32_t region_start, head, next_seq = 1;
static int flash_ready, write_failures;
static evt_record_t ram_ring[RAM_RING];
static uint32_t ram_count;

static const char *const type_names[] = {
  "?", "BOOT", "STATE", "DOSE_TAKEN", "DOUBLE_DOSE", "DOSE_MISSED", "REMINDER", "KNOCK",
  "STORAGE_WARN", "ACK", "FAULT", "NET", "MANUAL_DOSE", "LID_UNSCHEDULED", "CONFIG",
};

const char *eventlog_type_name(uint8_t t) { return t < sizeof type_names / sizeof type_names[0] ? type_names[t] : "?"; }

static uint16_t crc16(const uint8_t *p, size_t n)
{
  uint16_t crc = 0xFFFF;
  while (n--) {
    crc ^= (uint16_t)(*p++ << 8);
    for (int i = 0; i < 8; i++)
      crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
  }
  return crc;
}

static int valid(const evt_record_t *r)
{
  return r->magic == MAGIC && r->crc == crc16((const uint8_t *)r, offsetof(evt_record_t, crc));
}

uint32_t eventlog_capacity(void) { return flash_ready ? REGION_SECTORS * RECS_PER_SEC : RAM_RING; }

void eventlog_init_queue(void)
{
  log_q = xQueueCreate(16, sizeof(post_t));
  cap_q = xQueueCreate(64, sizeof(capture_sample_t));
  log_mutex = xSemaphoreCreateMutex();
}

void eventlog_post(evt_type_t type, uint8_t cls, uint16_t conf1000, uint16_t value)
{
  post_t p = {(uint8_t)type, cls, conf1000, value, xTaskGetTickCount()};
  xQueueSend(log_q, &p, 0);   /* never block the caller; a full queue drops the event */
}

int capture_push(const capture_sample_t *c) { return xQueueSend(cap_q, c, 0) == pdTRUE; }

/* ------------------------------------------------------------------ flash ring ---- */
static uint32_t wrap(uint32_t addr)
{
  uint32_t end = region_start + REGION_SECTORS * W25Q_SECTOR;
  if (addr >= end)
    addr = region_start + (addr - end);
  return addr;
}

static int flash_scan(void)
{
  uint32_t size = w25q_size();
  if (size < 2 * REGION_SECTORS * W25Q_SECTOR)
    return 0;
  region_start = size - REGION_SECTORS * W25Q_SECTOR;
  uint32_t best_seq = 0, best_sector = 0;
  evt_record_t r;
  for (uint32_t s = 0; s < REGION_SECTORS; s++) {
    if (!w25q_read(region_start + s * W25Q_SECTOR, &r, sizeof r))
      return 0;
    if (valid(&r) && r.seq >= best_seq) {
      best_seq = r.seq;
      best_sector = s;
    }
  }
  if (best_seq == 0) {   /* empty (or foreign) region */
    head = region_start;
    next_seq = 1;
    return 1;
  }
  uint32_t base = region_start + best_sector * W25Q_SECTOR;
  head = wrap(base + W25Q_SECTOR);   /* sector full unless an empty slot is found */
  for (uint32_t i = 0; i < RECS_PER_SEC; i++) {
    if (!w25q_read(base + i * REC_SIZE, &r, sizeof r))
      return 0;
    if (r.magic == 0xFFFF) {
      head = base + i * REC_SIZE;
      break;
    }
    if (valid(&r) && r.seq >= best_seq)
      best_seq = r.seq;
  }
  next_seq = best_seq + 1;
  return 1;
}

static int flash_append(const evt_record_t *r)
{
  if ((head % W25Q_SECTOR) == 0 && !w25q_erase_sector(head))
    return 0;
  if (!w25q_write_page(head, r, sizeof *r))
    return 0;
  evt_record_t check;
  if (!w25q_read(head, &check, sizeof check) || memcmp(&check, r, sizeof check) != 0)
    return 0;
  head = wrap(head + REC_SIZE);
  return 1;
}

static void store(evt_record_t *r)
{
  xSemaphoreTake(log_mutex, portMAX_DELAY);
  r->seq = next_seq++;
  r->crc = crc16((const uint8_t *)r, offsetof(evt_record_t, crc));
  int to_flash = flash_ready && !(g_status.faults & FAULT_FLASH);
  int ok = 0;
  if (to_flash) {
    ok = flash_append(r);
    if (!ok && ++write_failures >= 3) {
      flash_ready = 0;
      app_log("eventlog: flash write failed 3 times, logging to RAM from now on");
    }
    if (ok)
      write_failures = 0;
  }
  if (!ok)
    ram_ring[ram_count++ % RAM_RING] = *r;
  xSemaphoreGive(log_mutex);

  app_lock();
  g_status.log_records++;
  g_status.log_in_ram = !ok;
  app_unlock();
}

static void print_record(const evt_record_t *r)
{
  char when[24];
  if (r->unix_s) {
    uint32_t s = r->unix_s % 86400u;
    snprintf(when, sizeof when, "day %lu %02lu:%02lu:%02lu", (unsigned long)(r->unix_s / 86400u),
             (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
  } else {
    snprintf(when, sizeof when, "clock not set");
  }
  app_log("#%lu %-15s %s up=%lus cls=%d conf=%u val=%u T=%d.%02dC RH=%u%%", (unsigned long)r->seq,
          eventlog_type_name(r->type), when, (unsigned long)(r->uptime_ms / 1000), r->cls == 0xFF ? -1 : r->cls,
          r->conf1000, r->value, r->temp_c100 / 100, (r->temp_c100 < 0 ? -r->temp_c100 : r->temp_c100) % 100,
          r->rh100 / 100);
}

void eventlog_dump(int n)
{
  xSemaphoreTake(log_mutex, portMAX_DELAY);
  if (flash_ready) {
    uint32_t span = REGION_SECTORS * W25Q_SECTOR;
    uint32_t addr = head;
    int shown = 0;
    evt_record_t r;
    for (uint32_t i = 0; i < REGION_SECTORS * RECS_PER_SEC && shown < n; i++) {
      addr = (addr == region_start) ? region_start + span - REC_SIZE : addr - REC_SIZE;
      if (!w25q_read(addr, &r, sizeof r))
        break;
      if (r.magic == 0xFFFF)
        continue;
      if (valid(&r)) {
        print_record(&r);
        shown++;
      }
    }
    app_log("(%d records from flash, newest first; region 0x%06lX, %lu KB)", shown, (unsigned long)region_start,
            (unsigned long)(span / 1024));
  } else {
    uint32_t have = ram_count < RAM_RING ? ram_count : RAM_RING;
    for (uint32_t i = 0; i < have && (int)i < n; i++)
      print_record(&ram_ring[(ram_count - 1 - i) % RAM_RING]);
    app_log("(%lu records from the RAM fallback log, newest first)", (unsigned long)have);
  }
  xSemaphoreGive(log_mutex);
}

int eventlog_erase(void)
{
  int ok = 1;
  xSemaphoreTake(log_mutex, portMAX_DELAY);
  if (flash_ready) {
    for (uint32_t s = 0; s < REGION_SECTORS && ok; s++)
      ok = w25q_erase_sector(region_start + s * W25Q_SECTOR);
    head = region_start;
  }
  ram_count = 0;
  next_seq = 1;
  xSemaphoreGive(log_mutex);
  return ok;
}

/* ------------------------------------------------------------------- logger task ---- */
static void print_capture(const capture_sample_t *c)
{
  char line[128];
  int n = snprintf(line, sizeof line, "D,%lu,%lu,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.1f,%u,%u\r\n", (unsigned long)c->seq,
                   (unsigned long)c->t_ms, (double)c->s.ax, (double)c->s.ay, (double)c->s.az, (double)c->s.gx,
                   (double)c->s.gy, (double)c->s.gz, (double)c->s.lux, (unsigned)c->s.ps, (unsigned)c->flags);
  app_log_raw(line, n);
}

void task_logger(void *arg)
{
  (void)arg;
  int ok = w25q_init();
  if (ok) {
    xSemaphoreTake(log_mutex, portMAX_DELAY);
    flash_ready = flash_scan();
    xSemaphoreGive(log_mutex);
  }
  app_lock();
  g_status.flash_ok = (uint8_t)ok;
  g_status.flash_jedec = w25q_jedec_id();
  g_status.flash_size = w25q_size();
  g_status.log_in_ram = !flash_ready;
  app_unlock();
  if (flash_ready)
    app_log("W25Q flash: JEDEC %06lX, %lu MB; event log at 0x%06lX, next record #%lu", (unsigned long)w25q_jedec_id(),
            (unsigned long)(w25q_size() >> 20), (unsigned long)region_start, (unsigned long)next_seq);
  else
    app_log("W25Q flash: %s (JEDEC %06lX) - event log kept in RAM only", ok ? "too small" : "NOT FOUND",
            (unsigned long)w25q_jedec_id());

  for (;;) {
    capture_sample_t c;
    /* the capture stream has priority: drain it, then handle at most one log record */
    while (xQueueReceive(cap_q, &c, 0) == pdTRUE)
      print_capture(&c);
    post_t p;
    if (xQueueReceive(log_q, &p, 0) == pdTRUE) {
      evt_record_t r;
      memset(&r, 0, sizeof r);
      memset(r.pad, 0xFF, sizeof r.pad);
      r.magic = MAGIC;
      r.type = p.type;
      r.cls = p.cls;
      r.conf1000 = p.conf1000;
      r.value = p.value;
      r.uptime_ms = p.uptime_ms;
      r.unix_s = rtc_clock_was_set() ? rtc_clock_unix() : 0;
      app_lock();
      r.temp_c100 = (int16_t)(g_status.temp_c * 100.0f);
      r.rh100 = (uint16_t)(g_status.rh * 100.0f);
      app_unlock();
      store(&r);
      continue;
    }
    if (xQueueReceive(cap_q, &c, pdMS_TO_TICKS(20)) == pdTRUE)
      print_capture(&c);
  }
}
