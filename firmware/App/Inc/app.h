/*
 * app.h - DoseBox application: shared state, task entry points and inter-task messages.
 *
 * Task overview (priorities are FreeRTOS numbers; higher runs first):
 *   sensor   45  every 20 ms (vTaskDelayUntil)  IMU 50 Hz + light/proximity 10 Hz -> window ring
 *   infer    41  task notification every 0.5 s   features + MLP (+ baseline) -> dose logic -> ui queue
 *   ui       33  every 20 ms + ui queue          keys, IR remote, LCD, LEDs, buzzer, LED matrix, watchdog
 *   env      26  every 1 s                       AHT10, RTC, dose reminders, storage conditions
 *   console  22  UART RX stream buffer           command line (status, bench, capture, fault injection)
 *   logger   20  log queue + capture queue       event log in W25Q flash (RAM fallback), capture stream
 *   net      18  net queue                       optional Wi-Fi/MQTT event upload (never needed to decide)
 * Library tasks: wifi_xfer 40, wifi_handle 32 (RW007), tcpip (lwIP), Tmr Svc 2, IDLE 0.
 */
#ifndef APP_H
#define APP_H

#include <stdint.h>

#include "classifier.h"
#include "features.h"

#define DEVICE_FW_VERSION "lab4-1.0"

/* ---------------------------------------------------------------- task entry points ---- */
void app_boot_mark(const char *text);   /* polled UART line, safe before the scheduler and in faults */
void app_fault_dump(const uint32_t *frame);
void app_boot_report_previous(void);
void app_init(void);   /* creates every queue, mutex and task (called from MX_FREERTOS_Init) */
void task_sensor(void *arg);
void task_infer(void *arg);
void task_ui(void *arg);
void task_env(void *arg);
void task_console(void *arg);
void task_logger(void *arg);
void task_net(void *arg);

/* ------------------------------------------------------------------- shared status ---- */
typedef enum { MODE_RUN = 0, MODE_DIAG, MODE_CAPTURE } app_mode_t;
typedef enum { NET_DISABLED = 0, NET_STARTING, NET_JOINING, NET_CONNECTED, NET_MQTT_UP, NET_FAILED, NET_OFF_BY_USER } net_state_t;
typedef enum { SRC_MLP = 0, SRC_BASELINE = 1 } decision_source_t;

/* Fault injection for controlled failure tests (console "fault ..."). */
#define FAULT_IMU    (1u << 0)   /* every IMU read reports failure */
#define FAULT_ALS    (1u << 1)   /* every AP3216C read reports failure */
#define FAULT_FLASH  (1u << 2)   /* event log treats the flash as unavailable */
#define FAULT_HANG   (1u << 3)   /* infer task stops feeding the watchdog (restart test) */

typedef struct {
  /* mode */
  app_mode_t mode;
  uint32_t faults;
  uint8_t muted;

  /* latest sensor values (sensor task) */
  sample_t last;
  float imu_temp_c;
  uint16_t ir_raw;
  uint8_t imu_ok, als_ok, ps_valid;
  uint8_t imu_who_am_i, imu_addr;
  uint32_t samples, imu_fail, als_fail, deadline_miss, imu_reinit;
  uint32_t capture_dropped;

  /* environment (env task) */
  float temp_c, rh;
  uint8_t aht_ok;
  uint32_t aht_fail;

  /* latest inference (infer task) */
  uint32_t windows, invalid_windows;
  int8_t cls;                 /* last raw prediction, -1 = none yet */
  int8_t stable_cls;          /* after smoothing */
  int8_t baseline_cls;
  float probs[N_CLASSES];
  decision_source_t source;
  uint8_t window_valid;

  /* modules */
  uint32_t lcd_id;
  uint8_t matrix_ok, flash_ok, sd_ok, rtc_ok;
  uint32_t flash_jedec, flash_size;
  uint32_t sd_capacity_mb;
  uint32_t log_records;       /* records written this boot */
  uint8_t log_in_ram;         /* 1 = flash unavailable, logging to the RAM ring */

  /* network */
  net_state_t net;
  uint32_t net_ip;            /* network byte order */
  int16_t net_rssi;
  uint32_t net_published, net_dropped, net_reconnects;
  uint8_t wifi_wanted;        /* console "wifi on/off" */
} app_status_t;

extern app_status_t g_status;
void app_lock(void);     /* short critical sections only (copy in / copy out) */
void app_unlock(void);
void app_status_snapshot(app_status_t *out);

/* ------------------------------------------------------------------- UI messages ---- */
typedef enum {
  UI_EV_PREDICTION = 0,   /* new inference result (a = class, b = t_sample_us) */
  UI_EV_ALERT,            /* text + level, needs acknowledgement */
  UI_EV_INFO,             /* short toast */
  UI_EV_CLEAR_ALERT,
} ui_ev_type_t;

typedef enum { LVL_INFO = 0, LVL_OK, LVL_WARN, LVL_ALARM } ui_level_t;

typedef struct {
  ui_ev_type_t type;
  ui_level_t level;
  int32_t a;
  uint32_t b;
  char text[40];
} ui_event_t;

void ui_post(const ui_event_t *ev);   /* never blocks; drops the event if the queue is full */
void ui_alert(ui_level_t level, const char *text);
void ui_info(ui_level_t level, const char *text);

/* ------------------------------------------------------------------- watchdog ---- */
#define HB_SENSOR (1u << 0)
#define HB_INFER  (1u << 1)
#define HB_UI     (1u << 2)
void app_heartbeat(uint32_t bit);     /* each critical task checks in; ui task feeds the IWDG */
const char *app_reset_cause(void);

/* ------------------------------------------------------------------ capture ---- */
typedef struct {
  uint32_t seq;
  uint32_t t_ms;
  sample_t s;
  uint8_t flags;   /* bit0 IMU read failed, bit1 light/proximity invalid */
} capture_sample_t;
int capture_push(const capture_sample_t *c);   /* sensor task -> logger task, non-blocking */

/* ------------------------------------------------------------------- sensors ---- */
/* Copies the newest WIN_LEN samples (oldest first). Returns the number of invalid samples in
 * the window and the timestamp (us) of the newest sample. */
int sensor_get_window(sample_t *dst, uint32_t *t_newest_us);
void sensor_request_recalibration(void);

#endif /* APP_H */
