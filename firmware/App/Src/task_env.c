/*
 * task_env.c - context sensing and slow housekeeping (1 Hz):
 *   AHT10 temperature/humidity every 5 s -> storage-condition warning (pills: keep < 30 degC, dry)
 *   dose schedule (reminders, missed doses)
 *   microSD presence check at start-up (diagnostics)
 */
#include <stdio.h>

#include "FreeRTOS.h"
#include "aht10.h"
#include "app.h"
#include "app_log.h"
#include "dose.h"
#include "eventlog.h"
#include "net.h"
#include "rtc_clock.h"
#include "sdcard.h"
#include "task.h"

float g_storage_temp_limit = 30.0f;   /* console "storage <degC> <%RH>" */
float g_storage_rh_limit = 80.0f;
#define STORAGE_PERSIST_S 300         /* 5 minutes above the limit before warning */
#define STORAGE_REPEAT_S  3600

void task_env(void *arg)
{
  (void)arg;
  char info[64];
  uint32_t cap = 0;
  int sd = sdcard_probe(&cap, info, sizeof info);
  app_log("microSD: %s", info);
  app_lock();
  g_status.sd_ok = (uint8_t)sd;
  g_status.sd_capacity_mb = cap;
  g_status.rtc_ok = rtc_clock_get(&(rtc_time_t){0});
  app_unlock();
  rtc_clock_format(info, sizeof info);
  app_log("RTC (%s): %s%s", rtc_clock_source(), info, rtc_clock_was_set() ? "" : "  - clock NOT set: use 'time YYYY-MM-DD HH:MM:SS'");

  int aht = aht10_init();
  app_log("AHT10/AHT2x (0x38, soft I2C3 PE0/PE1): %s", aht ? aht10_variant() : "NOT FOUND");
  if (!aht)
    eventlog_post(EVT_FAULT, 0, 0, 3);

  uint32_t tick = 0, above = 0, last_warn = 0;
  TickType_t next = xTaskGetTickCount();
  for (;;) {
    vTaskDelayUntil(&next, pdMS_TO_TICKS(1000));
    tick++;
    if (tick % 5 == 0) {
      float t = 0, rh = 0;
      int ok = aht && aht10_measure(&t, &rh) && rh >= 0.0f && rh <= 100.0f && t > -40.0f && t < 85.0f;
      if (!ok && tick % 60 == 0)
        aht = aht10_init();   /* retry a missing/failed sensor once a minute */
      app_lock();
      g_status.aht_ok = (uint8_t)ok;
      if (ok) {
        g_status.temp_c = t;
        g_status.rh = rh;
      } else {
        g_status.aht_fail++;
      }
      app_unlock();
      if (ok) {
        above = (t > g_storage_temp_limit || rh > g_storage_rh_limit) ? above + 5 : 0;
        if (above >= STORAGE_PERSIST_S && (last_warn == 0 || tick - last_warn >= STORAGE_REPEAT_S)) {
          last_warn = tick;
          char msg[40];
          snprintf(msg, sizeof msg, "Storage %s: %.1fC %.0f%%", t > g_storage_temp_limit ? "too warm" : "too humid",
                   (double)t, (double)rh);
          ui_alert(LVL_WARN, msg);
          eventlog_post(EVT_STORAGE_WARN, 0xFF, 0, (uint16_t)(t * 10.0f));
          net_publish_text("storage_warning", msg);
          app_log("%s (limits %.1f C / %.0f %%RH)", msg, (double)g_storage_temp_limit, (double)g_storage_rh_limit);
        }
      }
    }
    dose_tick();
  }
}
