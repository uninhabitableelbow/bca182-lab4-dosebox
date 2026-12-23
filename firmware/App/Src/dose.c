/* dose.c - see dose.h */
#include "dose.h"

#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "app.h"
#include "app_log.h"
#include "eventlog.h"
#include "rtc_clock.h"
#include "semphr.h"

static SemaphoreHandle_t mtx;
static uint32_t day;                       /* unix day of the flags below */
static uint8_t taken[DOSE_SLOTS], missed[DOSE_SLOTS];
static uint32_t taken_at[DOSE_SLOTS];      /* unix seconds */
static uint32_t last_taken_unix;
static int reminding_slot = -1;
static uint32_t next_reminder_unix, snooze_until_unix;

void dose_init(void) { mtx = xSemaphoreCreateMutex(); }

static int clock_ok(void) { return rtc_clock_was_set(); }

static int minutes_now(uint32_t unix_s) { return (int)((unix_s % 86400u) / 60u); }

static void new_day_check(uint32_t unix_s)
{
  uint32_t d = unix_s / 86400u;
  if (d != day) {
    day = d;
    memset(taken, 0, sizeof taken);
    memset(missed, 0, sizeof missed);
    reminding_slot = -1;
  }
}

/* Slot whose window contains `m` (minutes after midnight) and is not yet taken, or -1. */
static int open_slot(int m)
{
  for (int s = 0; s < DOSE_SLOTS; s++) {
    int t = rtc_dose_get(s);
    if (t < 0 || taken[s])
      continue;
    if (m >= t - DOSE_WINDOW_BEFORE_MIN && m <= t + DOSE_WINDOW_AFTER_MIN)
      return s;
  }
  return -1;
}

static void hhmm(char *buf, int size, uint32_t unix_s)
{
  snprintf(buf, (size_t)size, "%02lu:%02lu", (unsigned long)(unix_s % 86400u / 3600u),
           (unsigned long)(unix_s % 3600u / 60u));
}

static void mark_taken(int slot, uint32_t now, int manual)
{
  taken[slot] = 1;
  taken_at[slot] = now;
  last_taken_unix = now;
  if (reminding_slot == slot)
    reminding_slot = -1;
  char t[8], msg[40];
  hhmm(t, sizeof t, now);
  snprintf(msg, sizeof msg, "%s %s", manual ? "Dose marked" : "Dose logged", t);
  eventlog_post(manual ? EVT_MANUAL_DOSE : EVT_DOSE_TAKEN, (uint8_t)slot, 0, (uint16_t)minutes_now(now));
  ui_post(&(ui_event_t){.type = UI_EV_CLEAR_ALERT});
  ui_info(LVL_OK, msg);
  app_log("dose: slot %d %s at %s", slot + 1, manual ? "marked taken by the user" : "taken (lid opened)", t);
}

void dose_on_state_change(int old_cls, int new_cls, float confidence)
{
  (void)old_cls;
  uint16_t conf = (uint16_t)(confidence * 1000.0f);
  if (new_cls == CLS_KNOCKED) {
    eventlog_post(EVT_KNOCK, CLS_KNOCKED, conf, 0);
    ui_alert(LVL_ALARM, "Box knocked! Check pills");
    return;
  }
  if (new_cls != CLS_LID_OPEN)
    return;

  xSemaphoreTake(mtx, portMAX_DELAY);
  if (!clock_ok()) {
    eventlog_post(EVT_LID_UNSCHEDULED, CLS_LID_OPEN, conf, 0);
    ui_info(LVL_INFO, "Lid open (clock not set)");
    xSemaphoreGive(mtx);
    return;
  }
  uint32_t now = rtc_clock_unix();
  new_day_check(now);
  int slot = open_slot(minutes_now(now));
  if (slot >= 0) {
    mark_taken(slot, now, 0);
  } else if (last_taken_unix && now - last_taken_unix < DOUBLE_DOSE_GUARD_MIN * 60u) {
    char t[8], msg[40];
    hhmm(t, sizeof t, last_taken_unix);
    snprintf(msg, sizeof msg, "Already taken at %s!", t);
    eventlog_post(EVT_DOUBLE_DOSE, CLS_LID_OPEN, conf, (uint16_t)((now - last_taken_unix) / 60u));
    ui_alert(LVL_ALARM, msg);
    app_log("dose: lid opened %lu min after the last dose -> double-dose warning",
            (unsigned long)((now - last_taken_unix) / 60u));
  } else {
    eventlog_post(EVT_LID_UNSCHEDULED, CLS_LID_OPEN, conf, (uint16_t)minutes_now(now));
    ui_info(LVL_INFO, "Lid open (no dose due)");
  }
  xSemaphoreGive(mtx);
}

void dose_tick(void)
{
  if (!clock_ok())
    return;
  xSemaphoreTake(mtx, portMAX_DELAY);
  uint32_t now = rtc_clock_unix();
  new_day_check(now);
  int m = minutes_now(now);
  for (int s = 0; s < DOSE_SLOTS; s++) {
    int t = rtc_dose_get(s);
    if (t < 0 || taken[s] || missed[s])
      continue;
    if (m > t + DOSE_WINDOW_AFTER_MIN) {
      missed[s] = 1;
      if (reminding_slot == s)
        reminding_slot = -1;
      eventlog_post(EVT_DOSE_MISSED, (uint8_t)s, 0, (uint16_t)t);
      ui_alert(LVL_WARN, "Dose missed - logged");
      app_log("dose: slot %d (%02d:%02d) missed", s + 1, t / 60, t % 60);
    } else if (m >= t && now >= snooze_until_unix && (reminding_slot != s || now >= next_reminder_unix)) {
      char msg[40];
      snprintf(msg, sizeof msg, "Time for dose %02d:%02d", t / 60, t % 60);
      if (reminding_slot != s)
        eventlog_post(EVT_REMINDER, (uint8_t)s, 0, (uint16_t)t);
      reminding_slot = s;
      next_reminder_unix = now + REMINDER_REPEAT_MIN * 60u;
      ui_alert(LVL_WARN, msg);
    }
  }
  xSemaphoreGive(mtx);
}

void dose_acknowledge(void)
{
  xSemaphoreTake(mtx, portMAX_DELAY);
  if (reminding_slot >= 0 && clock_ok()) {
    snooze_until_unix = rtc_clock_unix() + SNOOZE_MIN * 60u;
    next_reminder_unix = snooze_until_unix;
  }
  xSemaphoreGive(mtx);
  eventlog_post(EVT_ACK, 0xFF, 0, 0);
}

void dose_manual_taken(void)
{
  xSemaphoreTake(mtx, portMAX_DELAY);
  if (clock_ok()) {
    uint32_t now = rtc_clock_unix();
    new_day_check(now);
    int slot = open_slot(minutes_now(now));
    if (slot >= 0)
      mark_taken(slot, now, 1);
    else
      ui_info(LVL_INFO, "No dose due now");
  } else {
    ui_info(LVL_WARN, "Set the clock first");
  }
  xSemaphoreGive(mtx);
}

int dose_reminding(void) { return reminding_slot >= 0; }

void dose_line_next(char *buf, int size)
{
  if (!clock_ok()) {
    snprintf(buf, (size_t)size, "Clock not set");
    return;
  }
  uint32_t now = rtc_clock_unix();
  int m = minutes_now(now), best = -1, best_d = 100000;
  xSemaphoreTake(mtx, portMAX_DELAY);
  new_day_check(now);
  for (int s = 0; s < DOSE_SLOTS; s++) {
    int t = rtc_dose_get(s);
    if (t < 0 || taken[s] || missed[s])
      continue;
    int d = t + DOSE_WINDOW_AFTER_MIN >= m ? t - m : t + 1440 - m;
    if (d < best_d) {
      best_d = d;
      best = t;
    }
  }
  int any = 0;
  for (int s = 0; s < DOSE_SLOTS; s++)
    any |= rtc_dose_get(s) >= 0;
  xSemaphoreGive(mtx);
  if (!any)
    snprintf(buf, (size_t)size, "No dose times set");
  else if (best < 0)
    snprintf(buf, (size_t)size, "All doses done today");
  else
    snprintf(buf, (size_t)size, "%s %02d:%02d", best_d <= 0 ? "Due now" : "Next dose", best / 60, best % 60);
}

void dose_line_last(char *buf, int size)
{
  if (!last_taken_unix) {
    snprintf(buf, (size_t)size, "No dose logged yet");
    return;
  }
  char t[8];
  hhmm(t, sizeof t, last_taken_unix);
  snprintf(buf, (size_t)size, "Last dose %s", t);
}

void dose_print_schedule(void)
{
  for (int s = 0; s < DOSE_SLOTS; s++) {
    int t = rtc_dose_get(s);
    if (t < 0)
      app_log("  slot %d: -", s + 1);
    else
      app_log("  slot %d: %02d:%02d  %s", s + 1, t / 60, t % 60, taken[s] ? "taken today" : missed[s] ? "missed today" : "pending");
  }
}
