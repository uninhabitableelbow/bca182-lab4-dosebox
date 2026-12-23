/*
 * task_sensor.c - deterministic 50 Hz acquisition (vTaskDelayUntil, 20 ms).
 *   every tick:   ICM20608 accel + gyro (soft I2C2)
 *   every 5th:    AP3216C light + proximity (10 Hz; the sensor converts every ~112 ms)
 *   every 25th:   notify the infer task (0.5 s hop, 2 s window)
 * Invalid readings are flagged per sample and never interpreted as data: the infer task
 * rejects windows with too many flagged samples or a time gap.
 */
#include <string.h>

#include "FreeRTOS.h"
#include "ap3216c.h"
#include "app.h"
#include "app_log.h"
#include "bsp.h"
#include "eventlog.h"
#include "icm20608.h"
#include "semphr.h"
#include "soft_i2c.h"
#include "task.h"

#define PERIOD_MS     20
#define HOP           25
#define RING          128   /* > WIN_LEN + HOP, power of two */
#define REINIT_AFTER  25    /* consecutive IMU failures (0.5 s) before re-initialising */

extern TaskHandle_t g_infer_task;

static sample_t ring[RING];
static uint32_t ring_t_us[RING];
static uint8_t ring_bad[RING];
static uint32_t written;   /* total samples */
static SemaphoreHandle_t ring_mutex;
static volatile int recal_requested;

void sensor_request_recalibration(void) { recal_requested = 1; }

int sensor_get_window(sample_t *dst, uint32_t *t_newest_us)
{
  xSemaphoreTake(ring_mutex, portMAX_DELAY);
  if (written < WIN_LEN) {
    xSemaphoreGive(ring_mutex);
    return WIN_LEN;
  }
  uint32_t first = written - WIN_LEN;
  int bad = 0;
  for (uint32_t i = 0; i < WIN_LEN; i++) {
    uint32_t k = (first + i) % RING;
    dst[i] = ring[k];
    bad += ring_bad[k];
  }
  uint32_t t0 = ring_t_us[first % RING], t1 = ring_t_us[(written - 1) % RING];
  xSemaphoreGive(ring_mutex);
  *t_newest_us = t1;
  /* a gap (missed periods, recalibration) stretches the window: reject it as a whole */
  if (t1 - t0 > (uint32_t)(WIN_LEN - 1) * PERIOD_MS * 1000u * 11u / 10u)
    bad = WIN_LEN;
  return bad;
}

static int imu_start(void)
{
  uint8_t who = 0;
  if (!icm20608_init(&who))
    return 0;
  int n = icm20608_calibrate_gyro(50);   /* 0.5 s, board should be still */
  app_lock();
  g_status.imu_who_am_i = who;
  g_status.imu_addr = icm20608_address();
  app_unlock();
  if (n > 0)
    app_log("ICM20608 at 0x%02X, WHO_AM_I 0x%02X, gyro bias from %d still readings", icm20608_address(), who, n);
  else
    app_log("ICM20608 at 0x%02X, WHO_AM_I 0x%02X, board moving at start-up: gyro bias will be set when it rests",
            icm20608_address(), who);
  return 1;
}

void task_sensor(void *arg)
{
  (void)arg;
  ring_mutex = xSemaphoreCreateMutex();

  int imu_ok = imu_start();
  if (!imu_ok) {
    app_log("ICM20608 not found on soft I2C2 (PF1/PF0): sensor fault, will retry");
    eventlog_post(EVT_FAULT, 0, 0, 1);
  }
  int als_ok = ap3216c_init();
  app_log("AP3216C (0x1E): %s", als_ok ? "ready (ALS + PS mode)" : "NOT FOUND");
  if (!als_ok)
    eventlog_post(EVT_FAULT, 0, 0, 2);

  sample_t s;
  memset(&s, 0, sizeof s);
  float imu_temp = 0.0f;
  ap3216c_reading_t als = {0};
  int ps_valid = 0, consecutive_fail = 0;
  uint32_t seq = 0, tick = 0, als_fail_run = 0;
  TickType_t next = xTaskGetTickCount();

  for (;;) {
    /* FreeRTOS 10.3.1: vTaskDelayUntil returns nothing, so lateness is checked here. If the next
     * wake time has already passed by a whole period, resynchronise and count a missed period. */
    if ((TickType_t)(xTaskGetTickCount() - next) >= pdMS_TO_TICKS(PERIOD_MS)) {
      next = xTaskGetTickCount();
      app_lock();
      g_status.deadline_miss++;
      app_unlock();
    }
    vTaskDelayUntil(&next, pdMS_TO_TICKS(PERIOD_MS));
    uint32_t t_us = bsp_micros();
    uint8_t flags = 0;

    app_lock();
    uint32_t faults = g_status.faults;
    app_mode_t mode = g_status.mode;
    app_unlock();

    if (recal_requested) {
      recal_requested = 0;
      app_log(icm20608_calibrate_gyro(50) > 0 ? "gyro re-calibrated" : "gyro not re-calibrated: board was moving");
      next = xTaskGetTickCount();   /* the gap invalidates the current windows */
      continue;
    }

    /* --- IMU --- */
    imu_sample_t imu;
    int ok = !(faults & FAULT_IMU) && imu_ok && icm20608_read(&imu, (tick % 50 == 0) ? &imu_temp : NULL);
    if (ok) {
      s.ax = imu.ax; s.ay = imu.ay; s.az = imu.az;
      s.gx = imu.gx; s.gy = imu.gy; s.gz = imu.gz;
      icm20608_track_bias(&imu);   /* affects the next samples, not this one */
      consecutive_fail = 0;
    } else {
      flags |= 1;   /* sample keeps the last values but is marked invalid */
      if (++consecutive_fail % REINIT_AFTER == 0 && !(faults & FAULT_IMU)) {
        soft_i2c_recover(SOFT_I2C2);
        imu_ok = imu_start();
        app_lock();
        g_status.imu_reinit++;
        app_unlock();
        app_log("ICM20608: %d failed reads, re-initialised: %s", consecutive_fail, imu_ok ? "ok" : "still failing");
        next = xTaskGetTickCount();
      }
    }

    /* --- light / proximity at 10 Hz --- */
    if (tick % 5 == 0) {
      int aok = !(faults & FAULT_ALS) && ap3216c_read(&als);
      if (aok) {
        s.lux = als.lux;
        if (als.ps_valid)
          s.ps = als.ps;
        ps_valid = als.ps_valid;
        als_fail_run = 0;
        if (!als_ok) {
          als_ok = 1;
          app_log("AP3216C readings restored");
        }
      } else if (++als_fail_run == 10) {   /* 1 s of failures */
        als_ok = 0;
        app_log("AP3216C read failures: light/proximity marked invalid");
        if (!(faults & FAULT_ALS))
          ap3216c_init();
      }
    }
    if (!als_ok)
      flags |= 2;

    /* --- into the window ring --- */
    xSemaphoreTake(ring_mutex, portMAX_DELAY);
    uint32_t k = written % RING;
    ring[k] = s;
    ring_t_us[k] = t_us;
    ring_bad[k] = (flags & 1) ? 1 : 0;
    written++;
    xSemaphoreGive(ring_mutex);

    if (mode == MODE_CAPTURE) {
      capture_sample_t c = {seq, t_us / 1000u, s, flags};
      if (!capture_push(&c)) {
        app_lock();
        g_status.capture_dropped++;
        app_unlock();
      }
    }
    seq++;

    if (written >= WIN_LEN && written % HOP == 0 && g_infer_task)
      xTaskNotifyGive(g_infer_task);

    if (tick % 5 == 0) {
      app_lock();
      g_status.last = s;
      g_status.imu_temp_c = imu_temp;
      g_status.ir_raw = als.ir;
      g_status.imu_ok = (uint8_t)(imu_ok && consecutive_fail == 0);
      g_status.als_ok = (uint8_t)als_ok;
      g_status.ps_valid = (uint8_t)ps_valid;
      app_unlock();
    }
    app_lock();
    g_status.samples++;
    if (flags & 1) g_status.imu_fail++;
    if (flags & 2 && tick % 5 == 0) g_status.als_fail++;
    app_unlock();

    tick++;
    app_heartbeat(HB_SENSOR);
  }
}
