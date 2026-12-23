/*
 * task_ui.c - everything the user sees, hears and presses (20 ms loop).
 *
 * Keys (debounced 30 ms, long press = 1 s)
 *   RUN : UP = acknowledge / snooze   DOWN = next page   RIGHT (hold) = mark dose taken by hand
 *         LEFT (hold) = diagnostics   IR remote: any button = acknowledge (accessibility)
 *   DIAG: UP = run this page's test   DOWN/RIGHT = next page   LEFT = previous   LEFT (hold) = back to RUN
 * Feedback: LCD (state, confidence, dose, environment, alerts), RGB matrix colour, red alert LED,
 *           blue heartbeat LED, buzzer patterns. Feeds the watchdog when all critical tasks are alive.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "app.h"
#include "app_log.h"
#include "bsp.h"
#include "dose.h"
#include "eventlog.h"
#include "icm20608.h"
#include "ir_nec.h"
#include "lcd_st7789.h"
#include "queue.h"
#include "rtc_clock.h"
#include "soft_i2c.h"
#include "stats.h"
#include "task.h"
#include "ws2812.h"

extern QueueHandle_t g_ui_queue;
void app_watchdog_service(void);

#define LOOP_MS       20
#define LONG_PRESS_MS 1000
#define RUN_PAGES     3
#define DIAG_PAGES    5

/* ------------------------------------------------------------------- buzzer patterns ---- */
static const uint16_t PAT_CLICK[] = {15, 0};
static const uint16_t PAT_OK[] = {120, 0};
static const uint16_t PAT_WARN[] = {150, 120, 150, 0};
static const uint16_t PAT_ALARM[] = {200, 100, 200, 100, 200, 0};
static const uint16_t *pattern;
static int pat_i;
static uint32_t pat_until;

static void beep(const uint16_t *p, int muted)
{
  if (muted && p != PAT_CLICK)
    return;
  pattern = p;
  pat_i = 0;
  pat_until = xTaskGetTickCount() + p[0];
  bsp_buzzer(1);
}

static void buzzer_service(uint32_t now)
{
  if (!pattern || (int32_t)(now - pat_until) < 0)
    return;
  pat_i++;
  if (pattern[pat_i] == 0) {
    pattern = NULL;
    bsp_buzzer(0);
    return;
  }
  bsp_buzzer(!(pat_i & 1));
  pat_until = now + pattern[pat_i];
}

/* ------------------------------------------------------------------------ keys ---- */
typedef struct {
  uint8_t stable, raw_prev;
  uint32_t changed_at, pressed_at;
  uint8_t long_fired;
} key_state_t;
static key_state_t keys[KEY_COUNT];

typedef enum { KEV_NONE, KEV_SHORT, KEV_LONG } key_ev_t;

static key_ev_t key_poll(bsp_key_t k, uint32_t now)
{
  key_state_t *s = &keys[k];
  uint8_t raw = (uint8_t)bsp_key_pressed(k);
  if (raw != s->raw_prev) {
    s->raw_prev = raw;
    s->changed_at = now;
  }
  key_ev_t ev = KEV_NONE;
  if (now - s->changed_at >= 30 && raw != s->stable) {
    s->stable = raw;
    if (raw) {
      s->pressed_at = now;
      s->long_fired = 0;
    } else if (!s->long_fired) {
      ev = KEV_SHORT;
    }
  }
  if (s->stable && !s->long_fired && now - s->pressed_at >= LONG_PRESS_MS) {
    s->long_fired = 1;
    ev = KEV_LONG;
  }
  return ev;
}

/* ---------------------------------------------------------------------- UI state ---- */
static int page, diag_page, dirty = 1;
static int alert_active;
static ui_level_t alert_level;
static char alert_text[40];
static char toast[40];
static ui_level_t toast_level;
static uint32_t toast_until;
static int last_drawn_cls = -2;
static ir_code_t last_ir;
static uint32_t diag_msg_until;
static char diag_msg[40];

static uint16_t level_color(ui_level_t l)
{
  switch (l) {
  case LVL_OK:    return C_GREEN;
  case LVL_WARN:  return C_AMBER;
  case LVL_ALARM: return C_RED;
  default:        return C_BLUE;
  }
}

static uint16_t class_color(int c)
{
  switch (c) {
  case CLS_RESTING:  return C_GREEN;
  case CLS_LID_OPEN: return C_CYAN;
  case CLS_CARRIED:  return RGB565(190, 120, 255);
  case CLS_KNOCKED:  return C_RED;
  default:           return C_GREY;
  }
}

static const char *class_label(int c)
{
  static const char *const labels[N_CLASSES] = {"RESTING", "LID OPEN", "CARRIED", "KNOCKED"};
  return (c >= 0 && c < N_CLASSES) ? labels[c] : "--";
}

/* -------------------------------------------------------------------- RGB matrix ---- */
static void matrix_update(const app_status_t *st)
{
  static uint32_t last_rgb = 0xFFFFFFFF;
  uint8_t r = 0, g = 0, b = 0;
  const uint8_t L = 28;   /* brightness: readable, not glaring */
  uint32_t now = xTaskGetTickCount();
  if (st->mode == MODE_CAPTURE) {
    r = g = b = (now / 250) % 2 ? L / 2 : 0;
  } else if (alert_active) {
    if (alert_level == LVL_ALARM) { r = (now / 250) % 2 ? L * 2 : 0; }
    else { r = L; g = L / 2; }
  } else if (dose_reminding()) {
    r = L; g = L / 2;
  } else if (!st->window_valid && st->windows + st->invalid_windows > 0) {
    r = (now / 500) % 2 ? L : 0;
  } else {
    switch (st->stable_cls) {
    case CLS_RESTING:  g = L / 3; break;
    case CLS_LID_OPEN: g = L / 2; b = L; break;
    case CLS_CARRIED:  r = L / 2; b = L; break;
    case CLS_KNOCKED:  r = L * 2; break;
    default: break;
    }
  }
  uint32_t rgb = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
  if (rgb != last_rgb && st->matrix_ok) {
    ws2812_fill(r, g, b);
    if (ws2812_show())
      last_rgb = rgb;
  }
}

/* ------------------------------------------------------------------ RUN screens ---- */
static void draw_header(const app_status_t *st, int full)
{
  char t[24] = "--:--";
  rtc_time_t now;
  if (rtc_clock_get(&now))
    snprintf(t, sizeof t, "%02u:%02u", now.hour, now.minute);
  if (full) {
    lcd_fill_rect(0, 0, LCD_W, 28, C_DKGREY);
    lcd_text(6, 6, st->mode == MODE_DIAG ? "DIAGNOSTICS" : st->mode == MODE_CAPTURE ? "CAPTURE" : "DoseBox", 2,
             C_WHITE, C_DKGREY);
  }
  if (classifier_is_placeholder() && st->mode == MODE_RUN)
    lcd_text(96, 2, "DEMO MODEL", 1, C_AMBER, C_DKGREY);
  lcd_text_field(176, 6, 60, t, 2, rtc_clock_was_set() ? C_WHITE : C_AMBER, C_DKGREY);
}

static void draw_banner(int full)
{
  static char shown[40];
  static uint16_t shown_bg = 1;
  const int y = 160, h = 40;
  const char *text = "";
  uint16_t bg = C_BLACK;
  if (alert_active) {
    text = alert_text;
    bg = level_color(alert_level);
  } else if (toast[0] && (int32_t)(toast_until - xTaskGetTickCount()) > 0) {
    text = toast;
    bg = level_color(toast_level);
  }
  if (!full && bg == shown_bg && strcmp(text, shown) == 0)
    return;   /* unchanged: no redraw, no flicker */
  strncpy(shown, text, sizeof shown - 1);
  shown_bg = bg;
  lcd_fill_rect(0, y, LCD_W, h, bg);
  if (!text[0])
    return;
  char l1[21] = {0}, l2[21] = {0};
  size_t n = strlen(text);
  if (n <= 19) {
    strncpy(l1, text, 19);
  } else {   /* wrap at the last space before column 19 */
    int cut = 19;
    for (int i = 19; i > 8; i--)
      if (text[i] == ' ') { cut = i; break; }
    strncpy(l1, text, (size_t)cut);
    strncpy(l2, text + cut + ((text[cut] == ' ') ? 1 : 0), 19);
  }
  uint16_t fg = (bg == C_AMBER || bg == C_GREEN) ? C_BLACK : C_WHITE;
  lcd_text(6, y + 4, l1, 2, fg, bg);
  if (l2[0])
    lcd_text(6, y + 22, l2, 2, fg, bg);
}

static void draw_state(const app_status_t *st)
{
  int c = st->window_valid ? st->stable_cls : -1;
  const char *label = st->window_valid ? class_label(c) : (st->windows + st->invalid_windows ? "SENSOR?" : "WAIT...");
  uint16_t col = st->window_valid ? class_color(c) : C_RED;
  lcd_text_field(6, 44, 228, label, 4, col, C_BLACK);
  float conf = (st->cls >= 0 && st->window_valid) ? st->probs[st->cls] : 0.0f;
  if (st->source == SRC_BASELINE)
    conf = 1.0f;
  int w = (int)(conf * 180.0f);
  lcd_fill_rect(6, 80, w, 8, col);
  lcd_fill_rect(6 + w, 80, 180 - w, 8, C_DKGREY);
  char p[16];
  snprintf(p, sizeof p, "%3d%%", (int)(conf * 100.0f + 0.5f));
  lcd_text_field(192, 80, 42, p, 1, C_WHITE, C_BLACK);
}

static void draw_run_main(const app_status_t *st, int full)
{
  if (full) {
    lcd_fill_rect(0, 28, LCD_W, LCD_H - 28, C_BLACK);
    lcd_text(6, 32, "Handling state", 1, C_GREY, C_BLACK);
  }
  lcd_text_field(120, 32, 114, st->source == SRC_BASELINE ? "rules (fallback)" : "on-device MLP", 1,
                 st->source == SRC_BASELINE ? C_AMBER : C_GREY, C_BLACK);
  draw_state(st);
  char line[32];
  dose_line_next(line, sizeof line);
  lcd_text_field(6, 98, 228, line, 2, dose_reminding() ? C_AMBER : C_WHITE, C_BLACK);
  dose_line_last(line, sizeof line);
  lcd_text_field(6, 118, 228, line, 2, C_GREY, C_BLACK);
  if (st->aht_ok)
    snprintf(line, sizeof line, "%.1fC  %.0f%%RH", (double)st->temp_c, (double)st->rh);
  else
    snprintf(line, sizeof line, "Temp/RH sensor --");
  lcd_text_field(6, 138, 228, line, 2, st->aht_ok ? C_WHITE : C_AMBER, C_BLACK);
  draw_banner(full);
  const char *net = st->net == NET_MQTT_UP ? "cloud" : st->net == NET_DISABLED ? "offline" :
                    st->net == NET_OFF_BY_USER ? "wifi off" : st->net == NET_FAILED ? "no net" : "net...";
  snprintf(line, sizeof line, "%s  log:%s%s", net, st->log_in_ram ? "RAM" : "flash", st->muted ? "  muted" : "");
  lcd_text_field(6, 206, 228, line, 1, C_GREY, C_BLACK);
  lcd_text_field(6, 222, 228, "UP ack  DOWN page  LEFT~diag", 1, C_GREY, C_BLACK);
}

static void draw_run_details(const app_status_t *st, int full)
{
  if (full) {
    lcd_fill_rect(0, 28, LCD_W, LCD_H - 28, C_BLACK);
    lcd_text(6, 34, "Model output (last window)", 1, C_GREY, C_BLACK);
  }
  char line[48];
  for (int c = 0; c < N_CLASSES; c++) {
    int y = 52 + c * 24;
    int w = (int)(st->probs[c] * 120.0f);
    lcd_text_field(6, y, 66, class_label(c), 1, class_color(c), C_BLACK);
    lcd_fill_rect(72, y, w, 10, class_color(c));
    lcd_fill_rect(72 + w, y, 120 - w, 10, C_DKGREY);
    snprintf(line, sizeof line, "%.2f", (double)st->probs[c]);
    lcd_text_field(198, y + 1, 36, line, 1, C_WHITE, C_BLACK);
  }
  stat_summary_t s, e;
  stats_summary(ST_INFER_TOTAL, &s);
  stats_summary(ST_SAMPLE_TO_UI, &e);
  snprintf(line, sizeof line, "baseline: %s", st->baseline_cls >= 0 ? CLASS_NAMES[st->baseline_cls] : "-");
  lcd_text_field(6, 152, 228, line, 1, C_WHITE, C_BLACK);
  snprintf(line, sizeof line, "inference p50 %.0f us  p95 %.0f us", (double)s.median, (double)s.p95);
  lcd_text_field(6, 166, 228, line, 1, C_WHITE, C_BLACK);
  snprintf(line, sizeof line, "sample->feedback p50 %.1f ms", (double)(e.median / 1000.0f));
  lcd_text_field(6, 180, 228, line, 1, C_WHITE, C_BLACK);
  snprintf(line, sizeof line, "windows %lu  rejected %lu", (unsigned long)st->windows, (unsigned long)st->invalid_windows);
  lcd_text_field(6, 194, 228, line, 1, C_WHITE, C_BLACK);
  lcd_text_field(6, 210, 228, classifier_model_id(), 1, classifier_is_placeholder() ? C_AMBER : C_GREY, C_BLACK);
}

static void draw_run_schedule(const app_status_t *st, int full)
{
  (void)st;
  if (full) {
    lcd_fill_rect(0, 28, LCD_W, LCD_H - 28, C_BLACK);
    lcd_text(6, 34, "Dose schedule", 2, C_WHITE, C_BLACK);
  }
  char line[40];
  for (int s = 0; s < DOSE_SLOTS; s++) {
    int t = rtc_dose_get(s);
    if (t < 0)
      snprintf(line, sizeof line, "%d  --:--", s + 1);
    else
      snprintf(line, sizeof line, "%d  %02d:%02d", s + 1, t / 60, t % 60);
    lcd_text_field(6, 60 + s * 22, 228, line, 2, C_WHITE, C_BLACK);
  }
  dose_line_last(line, sizeof line);
  lcd_text_field(6, 156, 228, line, 2, C_GREY, C_BLACK);
  snprintf(line, sizeof line, "Clock: %s (%s)", rtc_clock_was_set() ? "set" : "NOT SET", rtc_clock_source());
  lcd_text_field(6, 184, 228, line, 1, rtc_clock_was_set() ? C_GREY : C_AMBER, C_BLACK);
  lcd_text_field(6, 200, 228, "Set times over USB: dose set 1 08:00", 1, C_GREY, C_BLACK);
  lcd_text_field(6, 214, 228, "Hold RIGHT: mark dose taken", 1, C_GREY, C_BLACK);
}

/* ------------------------------------------------------------------ DIAG screens ---- */
static void dline(int row, uint16_t color, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void dline(int row, uint16_t color, const char *fmt, ...)
{
  char line[48];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  lcd_text_field(4, 50 + row * 13, 232, line, 1, color, C_BLACK);
}

static uint16_t okc(int ok) { return ok ? C_WHITE : C_RED; }

static void draw_diag(const app_status_t *st, int full)
{
  static const char *const titles[DIAG_PAGES] = {"1/5 Sensors", "2/5 Keys + outputs", "3/5 Storage + clock",
                                                  "4/5 IR + Wi-Fi", "5/5 RTOS + model"};
  static const char *const actions[DIAG_PAGES] = {"UP: re-calibrate gyro", "UP: LED/buzzer/matrix test",
                                                   "UP: write a test log record", "UP: send IR (NEC 00/A5)",
                                                   "UP: reset latency stats"};
  if (full) {
    lcd_fill_rect(0, 28, LCD_W, LCD_H - 28, C_BLACK);
    lcd_text(4, 32, titles[diag_page], 1, C_CYAN, C_BLACK);
    lcd_text(4, 226, actions[diag_page], 1, C_GREY, C_BLACK);
  }
  const sample_t *s = &st->last;
  switch (diag_page) {
  case 0:
    dline(0, okc(st->imu_ok), "ICM20608 @%02X id %02X %s", st->imu_addr, st->imu_who_am_i, st->imu_ok ? "OK" : "FAIL");
    dline(1, okc(st->imu_ok), " acc %+.3f %+.3f %+.3f g", (double)s->ax, (double)s->ay, (double)s->az);
    dline(2, okc(st->imu_ok), " gyr %+.3f %+.3f %+.3f r/s", (double)s->gx, (double)s->gy, (double)s->gz);
    dline(3, C_WHITE, " die temp %.1f C  fails %lu reinit %lu", (double)st->imu_temp_c, (unsigned long)st->imu_fail,
          (unsigned long)st->imu_reinit);
    dline(4, okc(st->als_ok), "AP3216C @1E %s", st->als_ok ? "OK" : "FAIL");
    dline(5, okc(st->als_ok), " light %.1f lux  prox %u%s", (double)s->lux, (unsigned)s->ps, st->ps_valid ? "" : " (IR ovf)");
    dline(6, C_WHITE, " IR channel %u  fails %lu", st->ir_raw, (unsigned long)st->als_fail);
    dline(7, okc(st->aht_ok), "AHT10 @38 %.2f C  %.1f %%RH", (double)st->temp_c, (double)st->rh);
    dline(8, C_WHITE, " fails %lu", (unsigned long)st->aht_fail);
    dline(9, C_WHITE, "samples %lu  late %lu", (unsigned long)st->samples, (unsigned long)st->deadline_miss);
    dline(10, C_WHITE, "I2C2 err %lu  I2C3 err %lu", (unsigned long)soft_i2c_errors(SOFT_I2C2),
          (unsigned long)soft_i2c_errors(SOFT_I2C3));
    dline(11, C_GREY, "ES8388 codec @10: %s", "see console i2cscan");
    break;
  case 1: {
    char k[40];
    snprintf(k, sizeof k, "keys: %s %s %s %s", bsp_key_pressed(KEY_UP) ? "UP" : "--", bsp_key_pressed(KEY_DOWN) ? "DN" : "--",
             bsp_key_pressed(KEY_LEFT) ? "LF" : "--", bsp_key_pressed(KEY_RIGHT) ? "RT" : "--");
    dline(0, C_WHITE, "%s", k);
    dline(1, C_WHITE, "LCD ST7789 id %06lX", (unsigned long)st->lcd_id);
    dline(2, okc(st->matrix_ok), "RGB matrix %d x WS2812: %s", ws2812_count(), st->matrix_ok ? "OK" : "init failed");
    dline(3, C_WHITE, "LED red PF12, blue PF11, buzzer PB0");
    dline(4, C_WHITE, "IR remote: any key = acknowledge");
    dline(6, C_GREY, "The test lights red, blue, the");
    dline(7, C_GREY, "matrix R-G-B-white and beeps.");
    break;
  }
  case 2: {
    char t[24];
    rtc_clock_format(t, sizeof t);
    dline(0, okc(st->rtc_ok), "RTC %s src %s", t, rtc_clock_source());
    dline(1, rtc_clock_was_set() ? C_WHITE : C_AMBER, " clock %s", rtc_clock_was_set() ? "set" : "NOT set (console: time)");
    dline(2, okc(st->flash_ok), "W25Q JEDEC %06lX  %lu MB", (unsigned long)st->flash_jedec, (unsigned long)(st->flash_size >> 20));
    dline(3, st->log_in_ram ? C_AMBER : C_WHITE, " log: %s, %lu records this boot", st->log_in_ram ? "RAM fallback" : "flash",
          (unsigned long)st->log_records);
    dline(4, C_WHITE, " capacity %lu records", (unsigned long)eventlog_capacity());
    dline(5, st->sd_ok ? C_WHITE : C_GREY, "microSD: %s %lu MB", st->sd_ok ? "card OK" : "no card", (unsigned long)st->sd_capacity_mb);
    dline(6, C_WHITE, "reset cause: %s", app_reset_cause());
    break;
  }
  case 3: {
    static const char *const ns[] = {"disabled (no config)", "starting", "joining", "connected", "MQTT up", "failed/retrying", "off (user)"};
    uint32_t ip = st->net_ip;
    dline(0, C_WHITE, "Wi-Fi RW007: %s", ns[st->net]);
    dline(1, C_WHITE, " IP %lu.%lu.%lu.%lu  RSSI %d", (unsigned long)(ip & 0xFF), (unsigned long)((ip >> 8) & 0xFF),
          (unsigned long)((ip >> 16) & 0xFF), (unsigned long)(ip >> 24), st->net_rssi);
    dline(2, C_WHITE, " sent %lu dropped %lu reconn %lu", (unsigned long)st->net_published, (unsigned long)st->net_dropped,
          (unsigned long)st->net_reconnects);
    dline(4, C_WHITE, "IR rx edges %lu frames %lu", (unsigned long)ir_edges_seen(), (unsigned long)ir_frames_received());
    if (last_ir.valid || last_ir.repeat)
      dline(5, C_WHITE, " last: addr %02X cmd %02X %s", last_ir.address, last_ir.command, last_ir.repeat ? "(repeat)" : "");
    else
      dline(5, C_GREY, " last: none yet");
    dline(6, C_GREY, "Point a NEC remote at the board,");
    dline(7, C_GREY, "or press UP: TX PB1 -> RX PF8.");
    break;
  }
  case 4: {
    TaskStatus_t ts[14];
    uint32_t total;
    UBaseType_t n = uxTaskGetSystemState(ts, 14, &total);
    for (UBaseType_t i = 0; i < n && i < 11; i++)
      dline((int)i, C_WHITE, "%-11s p%-2lu free %4lu B", ts[i].pcTaskName, (unsigned long)ts[i].uxCurrentPriority,
            (unsigned long)ts[i].usStackHighWaterMark * 4);
    dline(11, C_WHITE, "heap free %u min %u B", (unsigned)xPortGetFreeHeapSize(), (unsigned)xPortGetMinimumEverFreeHeapSize());
    stat_summary_t sm;
    stats_summary(ST_INFER_TOTAL, &sm);
    dline(12, C_WHITE, "infer p50 %.0f p95 %.0f us (n=%lu)", (double)sm.median, (double)sm.p95, (unsigned long)sm.count);
    break;
  }
  }
  if (diag_msg[0] && (int32_t)(diag_msg_until - xTaskGetTickCount()) > 0)
    lcd_text_field(4, 212, 232, diag_msg, 1, C_AMBER, C_BLACK);
  else
    lcd_fill_rect(4, 212, 232, 8, C_BLACK);
}

static void diag_note(const char *msg)
{
  strncpy(diag_msg, msg, sizeof diag_msg - 1);
  diag_msg_until = xTaskGetTickCount() + 3000;
}

static void diag_action(int muted)
{
  switch (diag_page) {
  case 0:
    sensor_request_recalibration();
    diag_note("Keep still: gyro calibrating");
    break;
  case 1:
    bsp_led(LED_RED, 1);
    bsp_led(LED_BLUE, 1);
    beep(PAT_OK, muted);
    for (int i = 0; i < 4; i++) {
      ws2812_fill(i == 0 || i == 3 ? 40 : 0, i == 1 || i == 3 ? 40 : 0, i == 2 || i == 3 ? 40 : 0);
      ws2812_show();
      vTaskDelay(pdMS_TO_TICKS(250));
      app_heartbeat(HB_UI);
    }
    ws2812_fill(0, 0, 0);
    ws2812_show();
    diag_note("LEDs, buzzer, matrix tested");
    break;
  case 2:
    eventlog_post(EVT_CONFIG, 0xFF, 0, 0xABCD);
    diag_note("Test record queued (console: log)");
    break;
  case 3:
    diag_note(ir_send(0x00, 0xA5) ? "IR frame sent (00/A5)" : "IR transmitter busy");
    break;
  case 4:
    for (int i = 0; i < ST_COUNT; i++)
      stats_reset((stat_id_t)i);
    diag_note("Latency statistics reset");
    break;
  }
}

/* ---------------------------------------------------------------------- task ---- */
static void set_mode(app_mode_t m)
{
  app_lock();
  g_status.mode = m;
  app_unlock();
  dirty = 1;
}

void task_ui(void *arg)
{
  (void)arg;
  uint32_t id = lcd_init();
  int matrix = ws2812_init();
  app_lock();
  g_status.lcd_id = id;
  g_status.matrix_ok = (uint8_t)matrix;
  app_unlock();
  app_log("LCD: ST7789 id %06lX%s; RGB matrix (19 x WS2812B): %s", (unsigned long)id,
          id == 0 ? " (bus read 0: check FSMC wiring)" : "", matrix ? "OK" : "FAILED");

  lcd_fill(C_BLACK);
  lcd_text(12, 70, "DoseBox", 4, C_WHITE, C_BLACK);
  lcd_text(12, 110, "pill-box companion", 2, C_GREY, C_BLACK);
  lcd_text(12, 140, classifier_model_id(), 1, classifier_is_placeholder() ? C_AMBER : C_GREY, C_BLACK);
  if (classifier_is_placeholder())
    lcd_text(12, 156, "PLACEHOLDER MODEL (synthetic data)", 1, C_AMBER, C_BLACK);
  lcd_text(12, 180, DEVICE_FW_VERSION, 1, C_GREY, C_BLACK);
  beep(PAT_CLICK, 0);
  vTaskDelay(pdMS_TO_TICKS(1200));

  TickType_t next = xTaskGetTickCount();
  uint32_t last_draw = 0, last_wd = 0;
  app_mode_t last_mode = (app_mode_t)-1;
  for (;;) {
    vTaskDelayUntil(&next, pdMS_TO_TICKS(LOOP_MS));
    uint32_t now = xTaskGetTickCount();
    app_status_t st;
    app_status_snapshot(&st);
    if (st.mode != last_mode) {   /* also catches mode changes made from the console */
      last_mode = st.mode;
      dirty = 1;
    }
    int prediction_feedback_pending = 0;
    uint32_t feedback_t_us = 0;

    /* --- messages --- */
    ui_event_t ev;
    while (xQueueReceive(g_ui_queue, &ev, 0) == pdTRUE) {
      switch (ev.type) {
      case UI_EV_PREDICTION:
        prediction_feedback_pending = 1;
        feedback_t_us = ev.b;
        break;
      case UI_EV_ALERT:
        alert_active = 1;
        alert_level = ev.level;
        strncpy(alert_text, ev.text, sizeof alert_text - 1);
        beep(ev.level == LVL_ALARM ? PAT_ALARM : PAT_WARN, st.muted);
        dirty |= (st.mode == MODE_RUN && page == 0) ? 2 : 0;
        break;
      case UI_EV_INFO:
        strncpy(toast, ev.text, sizeof toast - 1);
        toast_level = ev.level;
        toast_until = now + 4000;
        beep(ev.level == LVL_OK ? PAT_OK : PAT_CLICK, st.muted);
        break;
      case UI_EV_CLEAR_ALERT:
        alert_active = 0;
        break;
      }
    }

    /* --- inputs --- */
    ir_code_t ir;
    int ir_ack = 0;
    while (ir_receive(&ir, 0)) {
      last_ir = ir;
      if (ir.valid && !ir.repeat)
        ir_ack = 1;
    }
    key_ev_t up = key_poll(KEY_UP, now), down = key_poll(KEY_DOWN, now);
    key_ev_t left = key_poll(KEY_LEFT, now), right = key_poll(KEY_RIGHT, now);

    if (left == KEV_LONG && st.mode != MODE_CAPTURE) {
      app_mode_t m = st.mode == MODE_DIAG ? MODE_RUN : MODE_DIAG;
      set_mode(m);
      beep(PAT_CLICK, st.muted);
      app_log("mode -> %s", m == MODE_DIAG ? "DIAG" : "RUN");
      st.mode = m;
      last_mode = m;
    } else if (st.mode == MODE_DIAG) {
      if (up == KEV_SHORT)
        diag_action(st.muted);
      if (down == KEV_SHORT || right == KEV_SHORT) { diag_page = (diag_page + 1) % DIAG_PAGES; dirty = 1; }
      if (left == KEV_SHORT) { diag_page = (diag_page + DIAG_PAGES - 1) % DIAG_PAGES; dirty = 1; }
    } else {
      if (up == KEV_SHORT || ir_ack) {
        if (alert_active || dose_reminding()) {
          alert_active = 0;
          dose_acknowledge();
          ui_info(LVL_INFO, ir_ack ? "Acknowledged (remote)" : "Acknowledged");
          app_log("alert acknowledged (%s)", ir_ack ? "IR remote" : "UP key");
        }
        beep(PAT_CLICK, st.muted);
      }
      if (down == KEV_SHORT) { page = (page + 1) % RUN_PAGES; dirty = 1; beep(PAT_CLICK, st.muted); }
      if (right == KEV_LONG) dose_manual_taken();
      if (right == KEV_SHORT) ui_info(LVL_INFO, "Hold RIGHT = dose taken");
    }

    /* --- outputs --- */
    buzzer_service(now);
    int fault = st.windows + st.invalid_windows > 0 && !st.window_valid;
    bsp_led(LED_RED, (alert_active || fault) && (now / 250) % 2);
    uint32_t blink = st.mode == MODE_CAPTURE ? 100 : 1000;
    bsp_led(LED_BLUE, st.mode == MODE_DIAG || (now % blink) < blink / 10);
    matrix_update(&st);

    if (st.mode == MODE_RUN && page == 0 && prediction_feedback_pending) {
      int shown = st.window_valid ? st.stable_cls : -1;
      if (shown != last_drawn_cls || dirty) {
        if (dirty) {
          draw_header(&st, 1);
          draw_run_main(&st, 1);
          dirty = 0;
        } else {
          draw_state(&st);
        }
        last_drawn_cls = shown;
      } else {
        draw_state(&st);   /* confidence bar */
      }
    }
    if (prediction_feedback_pending && feedback_t_us)
      stats_add(ST_SAMPLE_TO_UI, (float)(bsp_micros() - feedback_t_us));

    /* --- periodic redraw (5 Hz) --- */
    if (dirty || now - last_draw >= 200) {
      int full = dirty != 0;
      dirty = 0;
      last_draw = now;
      draw_header(&st, full);
      if (st.mode == MODE_DIAG) {
        draw_diag(&st, full);
      } else if (st.mode == MODE_CAPTURE) {
        if (full)
          lcd_fill_rect(0, 28, LCD_W, LCD_H - 28, C_BLACK);
        char line[40];
        lcd_text(6, 50, "Recording board data", 2, C_WHITE, C_BLACK);
        snprintf(line, sizeof line, "samples %lu", (unsigned long)st.samples);
        lcd_text_field(6, 80, 228, line, 2, C_WHITE, C_BLACK);
        snprintf(line, sizeof line, "dropped %lu", (unsigned long)st.capture_dropped);
        lcd_text_field(6, 104, 228, line, 2, st.capture_dropped ? C_AMBER : C_WHITE, C_BLACK);
        draw_state(&st);
        lcd_text_field(6, 140, 228, "Stop from the PC tool", 1, C_GREY, C_BLACK);
      } else if (page == 0) {
        draw_run_main(&st, full);
      } else if (page == 1) {
        draw_run_details(&st, full);
      } else {
        draw_run_schedule(&st, full);
      }
    }

    app_heartbeat(HB_UI);
    if (now - last_wd >= 1000) {
      last_wd = now;
      app_watchdog_service();
    }
  }
}
