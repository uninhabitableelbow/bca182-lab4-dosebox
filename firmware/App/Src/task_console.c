/*
 * task_console.c - serial command line on USART1 (115200 8N1, ST-LINK virtual COM port).
 * RX: RXNE interrupt -> stream buffer -> this task. TX: app_log (mutex-protected, blocking).
 * Type "help" for the command list.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "app.h"
#include "app_log.h"
#include "bsp.h"
#include "dose.h"
#include "eventlog.h"
#include "ir_nec.h"
#include "net.h"
#include "rtc_clock.h"
#include "sdcard.h"
#include "soft_i2c.h"
#include "stats.h"
#include "stream_buffer.h"
#include "task.h"
#include "usart.h"
#include "ws2812.h"
#include "lcd_st7789.h"


extern float g_storage_temp_limit, g_storage_rh_limit;
void infer_set_verbose(int on);
extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;

static StreamBufferHandle_t rx_stream;

/* ------------------------------------------------------------------ UART RX IRQ ---- */
void USART1_IRQHandler(void)
{
  uint32_t sr = USART1->SR;
  if (sr & (USART_SR_RXNE | USART_SR_ORE)) {
    uint8_t c = (uint8_t)USART1->DR;   /* reading DR also clears ORE */
    BaseType_t woken = pdFALSE;
    if (rx_stream)
      xStreamBufferSendFromISR(rx_stream, &c, 1, &woken);
    portYIELD_FROM_ISR(woken);
  }
}

static void rx_start(void)
{
  rx_stream = xStreamBufferCreate(256, 1);
  HAL_NVIC_SetPriority(USART1_IRQn, 7, 0);
  HAL_NVIC_EnableIRQ(USART1_IRQn);
  USART1->CR1 |= USART_CR1_RXNEIE;
}

/* --------------------------------------------------------------------- helpers ---- */
static void set_fault(uint32_t mask)
{
  app_lock();
  g_status.faults = mask;
  app_unlock();
}

static void cmd_help(void)
{
  static const char *const lines[] = {
    "status                      product state, sensors, model, network",
    "tasks                       FreeRTOS tasks: priority, state, stack high-water mark, CPU %",
    "mem                         flash/RAM/CCM use and FreeRTOS heap",
    "stats                       live inference latency + sampling-to-feedback (median/p95)",
    "bench [n] [csv]             run n (default 100) inferences on the stored test windows",
    "selftest                    C features + MLP vs. the Python reference values",
    "time [YYYY-MM-DD HH:MM:SS]  show / set the RTC",
    "dose | dose set N HH:MM | dose clear N   dose schedule (slots 1-4)",
    "log [n] | log erase         show the newest n events / erase the log",
    "capture on|off              stream raw samples (D,...) for tools/capture.py",
    "verbose on|off              print every inference",
    "diag on|off                 diagnostics mode (same as holding LEFT)",
    "wifi on|off|scan            network: off = offline test",
    "mute on|off                 buzzer",
    "storage <degC> <RH%>        storage warning limits",
    "fault imu|als|flash|hang|none   inject a failure (controlled failure tests)",
    "calib                       re-calibrate the gyro (keep the board still)",
    "i2cscan | sd | ir <hex> | beep | volume [0-100] | lcd [init] | matrix r g b | reboot",
  };
  for (unsigned i = 0; i < sizeof lines / sizeof lines[0]; i++)
    app_log("  %s", lines[i]);
}

static void cmd_status(void)
{
  app_status_t st;
  app_status_snapshot(&st);
  char t[24];
  rtc_clock_format(t, sizeof t);
  static const char *const modes[] = {"RUN", "DIAG", "CAPTURE"};
  app_log("DoseBox %s  mode %s  uptime %lu s  reset cause: %s", DEVICE_FW_VERSION, modes[st.mode],
          (unsigned long)(xTaskGetTickCount() / 1000), app_reset_cause());
  app_log("model %s%s", classifier_model_id(), classifier_is_placeholder() ? " (PLACEHOLDER, synthetic data)" : "");
  app_log("state %s (raw %s, baseline %s, source %s)  p=[%.2f %.2f %.2f %.2f]",
          st.stable_cls >= 0 ? CLASS_NAMES[st.stable_cls] : "-", st.cls >= 0 ? CLASS_NAMES[st.cls] : "-",
          st.baseline_cls >= 0 ? CLASS_NAMES[st.baseline_cls] : "-", st.source == SRC_MLP ? "MLP" : "baseline",
          (double)st.probs[0], (double)st.probs[1], (double)st.probs[2], (double)st.probs[3]);
  app_log("IMU %s acc [%.3f %.3f %.3f] g gyro [%.3f %.3f %.3f] rad/s | light %.1f lux prox %u | %.2f C %.1f %%RH",
          st.imu_ok ? "ok" : "FAIL", (double)st.last.ax, (double)st.last.ay, (double)st.last.az, (double)st.last.gx,
          (double)st.last.gy, (double)st.last.gz, (double)st.last.lux, (unsigned)st.last.ps, (double)st.temp_c, (double)st.rh);
  app_log("RTC %s (%s, %s)  flash %s  log %s  microSD %s", t, rtc_clock_source(), rtc_clock_was_set() ? "set" : "NOT SET",
          st.flash_ok ? "ok" : "missing", st.log_in_ram ? "RAM" : "flash", st.sd_ok ? "card" : "none");
  app_log("network: state %d, published %lu, dropped %lu, faults 0x%lx, muted %d", st.net, (unsigned long)st.net_published,
          (unsigned long)st.net_dropped, (unsigned long)st.faults, st.muted);
  char next[32];
  dose_line_next(next, sizeof next);
  app_log("dose: %s", next);
}

static void cmd_tasks(void)
{
  static uint32_t last_total;
  static uint32_t last_run[20];
  static char last_name[20][configMAX_TASK_NAME_LEN];
  TaskStatus_t ts[20];
  uint32_t total;
  UBaseType_t n = uxTaskGetSystemState(ts, 20, &total);
  uint32_t dt = total - last_total;
  static const char *const states[] = {"run", "ready", "blocked", "susp", "deleted", "?"};
  app_log("%-12s %4s %-8s %10s %7s", "task", "prio", "state", "stack_free", "cpu%");
  for (UBaseType_t i = 0; i < n; i++) {
    uint32_t prev = 0;
    for (int k = 0; k < 20; k++)
      if (strcmp(last_name[k], ts[i].pcTaskName) == 0) { prev = last_run[k]; break; }
    float cpu = (last_total && dt) ? 100.0f * (float)(ts[i].ulRunTimeCounter - prev) / (float)dt
                                   : (total ? 100.0f * (float)ts[i].ulRunTimeCounter / (float)total : 0.0f);
    app_log("%-12s %4lu %-8s %8lu B %6.2f", ts[i].pcTaskName, (unsigned long)ts[i].uxCurrentPriority,
            states[ts[i].eCurrentState < 5 ? ts[i].eCurrentState : 5], (unsigned long)ts[i].usStackHighWaterMark * 4,
            (double)cpu);
  }
  for (UBaseType_t i = 0; i < n && i < 20; i++) {
    strncpy(last_name[i], ts[i].pcTaskName, configMAX_TASK_NAME_LEN - 1);
    last_run[i] = ts[i].ulRunTimeCounter;
  }
  last_total = total;
  app_log("(cpu%% since the previous 'tasks' call; first call: since boot)");
}

static void cmd_mem(void)
{
  uint32_t data = (uint32_t)&_edata - (uint32_t)&_sdata;
  uint32_t bss = (uint32_t)&_ebss - (uint32_t)&_sbss;
  uint32_t flash = (uint32_t)&_sidata + data - 0x08000000u;
  app_log("flash used %lu B of 1048576 (%.1f %%)", (unsigned long)flash, (double)(100.0f * (float)flash / 1048576.0f));
  app_log("SRAM .data %lu B + .bss %lu B = %lu B of 131072 (rest: MSP stack + newlib heap)", (unsigned long)data,
          (unsigned long)bss, (unsigned long)(data + bss));
  app_log("CCM  FreeRTOS heap %u B: free now %u B, minimum ever %u B", (unsigned)configTOTAL_HEAP_SIZE,
          (unsigned)xPortGetFreeHeapSize(), (unsigned)xPortGetMinimumEverFreeHeapSize());
  app_log("model: %lu parameters, %lu B in flash (weights, biases, standardisation); self-test windows %lu B",
          (unsigned long)classifier_param_count(), (unsigned long)classifier_flash_bytes(),
          (unsigned long)classifier_test_bytes());
}

static void print_summary(const char *name, const stat_summary_t *s, const char *unit, float div)
{
  app_log("%-24s n=%-4lu (of %lu)  min %.1f  median %.1f  p95 %.1f  max %.1f  mean %.1f %s", name, (unsigned long)s->n,
          (unsigned long)s->count, (double)(s->min / div), (double)(s->median / div), (double)(s->p95 / div),
          (double)(s->max / div), (double)(s->mean / div), unit);
}

static void cmd_stats(void)
{
  stat_summary_t s;
  for (int i = 0; i < ST_COUNT; i++) {
    stats_summary((stat_id_t)i, &s);
    if (i == ST_SAMPLE_TO_UI)
      print_summary("sample_to_feedback", &s, "ms", 1000.0f);
    else
      print_summary(stats_name((stat_id_t)i), &s, "us", 1.0f);
  }
  app_status_t st;
  app_status_snapshot(&st);
  app_log("samples %lu, late periods %lu, IMU read failures %lu (re-inits %lu), light/prox failures %lu, AHT failures %lu",
          (unsigned long)st.samples, (unsigned long)st.deadline_miss, (unsigned long)st.imu_fail,
          (unsigned long)st.imu_reinit, (unsigned long)st.als_fail, (unsigned long)st.aht_fail);
  app_log("windows classified %lu, rejected %lu, capture samples dropped %lu, uptime %lu s", (unsigned long)st.windows,
          (unsigned long)st.invalid_windows, (unsigned long)st.capture_dropped, (unsigned long)(xTaskGetTickCount() / 1000));
}

static float bench_buf[3][512];

static void cmd_bench(int n, int csv)
{
  if (n < 1) n = 100;
  if (n > 512) n = 512;
  app_log("benchmark: %d inferences on %d stored test windows (scheduler suspended during each run)", n, classifier_test_count());
  for (int i = 0; i < n; i++) {
    const sample_t *w = classifier_test_window(i);
    float f[N_FEATURES], p[N_CLASSES];
    vTaskSuspendAll();
    uint32_t c0 = bsp_cycles();
    features_extract(w, f);
    uint32_t c1 = bsp_cycles();
    int cls = classifier_mlp(f, p);
    uint32_t c2 = bsp_cycles();
    xTaskResumeAll();
    bench_buf[0][i] = (float)(c1 - c0) / BSP_CYCLES_PER_US;
    bench_buf[1][i] = (float)(c2 - c1) / BSP_CYCLES_PER_US;
    bench_buf[2][i] = (float)(c2 - c0) / BSP_CYCLES_PER_US;
    if (csv)
      app_log("B,%d,%.2f,%.2f,%.2f,%s", i, (double)bench_buf[0][i], (double)bench_buf[1][i], (double)bench_buf[2][i],
              CLASS_NAMES[cls]);
    if (i % 32 == 31)
      vTaskDelay(1);   /* let lower-priority work run */
  }
  stat_summary_t s;
  static const char *const names[] = {"features", "mlp", "features+mlp"};
  for (int k = 0; k < 3; k++) {
    stats_summarise(bench_buf[k], (uint32_t)n, &s);
    s.count = (uint32_t)n;
    print_summary(names[k], &s, "us", 1.0f);
  }
  app_log("CPU %lu MHz, compiled with GCC %s, -O2, FPU fpv4-sp-d16 hard-float", (unsigned long)(SystemCoreClock / 1000000u),
          __VERSION__);
}

static void selftest_report(int i, int ok, float fe, float pe, int cls, int expected)
{
  app_log("  window %d: %s  feature err %.2e  prob err %.2e  MLP %s (python %s)", i, ok ? "ok" : "FAIL", (double)fe,
          (double)pe, CLASS_NAMES[cls], CLASS_NAMES[expected]);
}

static void cmd_i2cscan(void)
{
  static const char *const bus_names[] = {"I2C2 (PF1/PF0)", "I2C3 (PE0/PE1)"};
  for (int b = 0; b < SOFT_I2C_COUNT; b++) {
    char line[96] = "";
    int len = 0;
    for (uint8_t a = 0x08; a < 0x78; a++)
      if (soft_i2c_probe((soft_i2c_bus_t)b, a))
        len += snprintf(line + len, sizeof line - (size_t)len, " %02X", a);
    app_log("%s:%s%s", bus_names[b], line, len ? "" : " (nothing)");
  }
  app_log("expected: I2C2 0x10 ES8388 codec, 0x1E AP3216C, 0x68 ICM20608; I2C3 0x38 AHT10");
}

static int parse_hhmm(const char *s, int *minutes)
{
  int h, m;
  if (sscanf(s, "%d:%d", &h, &m) != 2 || h < 0 || h > 23 || m < 0 || m > 59)
    return 0;
  *minutes = h * 60 + m;
  return 1;
}

/* ---------------------------------------------------------------------- dispatcher ---- */
static void execute(char *line)
{
  char *argv[6];
  int argc = 0;
  for (char *tok = strtok(line, " \t"); tok && argc < 6; tok = strtok(NULL, " \t"))
    argv[argc++] = tok;
  if (argc == 0)
    return;
  const char *c = argv[0];
  int on = argc > 1 && strcmp(argv[1], "on") == 0;

  if (!strcmp(c, "help") || !strcmp(c, "?")) cmd_help();
  else if (!strcmp(c, "status")) cmd_status();
  else if (!strcmp(c, "tasks")) cmd_tasks();
  else if (!strcmp(c, "mem")) cmd_mem();
  else if (!strcmp(c, "stats")) cmd_stats();
  else if (!strcmp(c, "bench")) cmd_bench(argc > 1 ? atoi(argv[1]) : 100, argc > 2 && !strcmp(argv[2], "csv"));
  else if (!strcmp(c, "selftest")) {
    int failed = classifier_selftest(selftest_report);
    app_log("selftest: %d of %d windows failed -> %s", failed, classifier_test_count(), failed ? "FAIL" : "PASS");
  } else if (!strcmp(c, "time")) {
    if (argc >= 3) {
      rtc_time_t t;
      unsigned y, mo, d, h, mi, s;
      if (sscanf(argv[1], "%u-%u-%u", &y, &mo, &d) == 3 && sscanf(argv[2], "%u:%u:%u", &h, &mi, &s) == 3) {
        t = (rtc_time_t){(uint16_t)y, (uint8_t)mo, (uint8_t)d, (uint8_t)h, (uint8_t)mi, (uint8_t)s};
        if (rtc_clock_set(&t)) {
          rtc_clock_mark_set();
          eventlog_post(EVT_CONFIG, 0xFF, 0, 1);
        } else {
          app_log("invalid date/time");
        }
      } else {
        app_log("usage: time 2026-12-22 08:30:00");
      }
    }
    char buf[24];
    rtc_clock_format(buf, sizeof buf);
    app_log("RTC %s (%s, %s)", buf, rtc_clock_source(), rtc_clock_was_set() ? "set" : "not set");
  } else if (!strcmp(c, "dose")) {
    int slot = argc > 2 ? atoi(argv[2]) - 1 : -1, m;
    if (argc >= 4 && !strcmp(argv[1], "set") && slot >= 0 && slot < DOSE_SLOTS && parse_hhmm(argv[3], &m)) {
      rtc_dose_set(slot, m);
      eventlog_post(EVT_CONFIG, (uint8_t)slot, 0, (uint16_t)m);
    } else if (argc >= 3 && !strcmp(argv[1], "clear") && slot >= 0 && slot < DOSE_SLOTS) {
      rtc_dose_set(slot, -1);
    } else if (argc > 1) {
      app_log("usage: dose set <1-4> HH:MM | dose clear <1-4>");
    }
    dose_print_schedule();
  } else if (!strcmp(c, "log")) {
    if (argc > 1 && !strcmp(argv[1], "erase"))
      app_log("log erase: %s", eventlog_erase() ? "done" : "FAILED");
    else
      eventlog_dump(argc > 1 ? atoi(argv[1]) : 20);
  } else if (!strcmp(c, "capture")) {
    app_lock();
    g_status.mode = on ? MODE_CAPTURE : MODE_RUN;
    g_status.capture_dropped = 0;
    app_unlock();
    app_log(on ? "#CAP,start,fs=50,cols=seq,t_ms,ax,ay,az,gx,gy,gz,lux,ps,flags" : "#CAP,stop");
  } else if (!strcmp(c, "verbose")) {
    infer_set_verbose(on);
  } else if (!strcmp(c, "diag")) {
    app_lock();
    g_status.mode = on ? MODE_DIAG : MODE_RUN;
    app_unlock();
  } else if (!strcmp(c, "wifi")) {
    if (argc > 1 && !strcmp(argv[1], "scan")) {
      net_request_scan();
    } else if (argc > 1) {
      app_lock();
      g_status.wifi_wanted = (uint8_t)on;
      app_unlock();
      app_log("Wi-Fi %s%s", on ? "enabled" : "disabled (offline test: inference and alerts continue)",
              net_has_credentials() ? "" : " - note: no wifi_config.h, the firmware is offline anyway");
    }
  } else if (!strcmp(c, "mute")) {
    app_lock();
    g_status.muted = (uint8_t)on;
    app_unlock();
  } else if (!strcmp(c, "storage") && argc >= 3) {
    g_storage_temp_limit = (float)atof(argv[1]);
    g_storage_rh_limit = (float)atof(argv[2]);
    app_log("storage limits %.1f C, %.0f %%RH", (double)g_storage_temp_limit, (double)g_storage_rh_limit);
  } else if (!strcmp(c, "fault") && argc >= 2) {
    uint32_t f = !strcmp(argv[1], "imu") ? FAULT_IMU : !strcmp(argv[1], "als") ? FAULT_ALS :
                 !strcmp(argv[1], "flash") ? FAULT_FLASH : !strcmp(argv[1], "hang") ? FAULT_HANG : 0;
    set_fault(f);
    eventlog_post(EVT_FAULT, 0xFE, 0, (uint16_t)f);
    app_log("fault injection: %s%s", argv[1], f == FAULT_HANG ? " - the watchdog should reset the board within ~5 s" : "");
  } else if (!strcmp(c, "calib")) {
    sensor_request_recalibration();
  } else if (!strcmp(c, "i2cscan")) {
    cmd_i2cscan();
  } else if (!strcmp(c, "sd")) {
    char info[64];
    uint32_t cap;
    int ok = sdcard_probe(&cap, info, sizeof info);
    app_lock();
    g_status.sd_ok = (uint8_t)ok;
    g_status.sd_capacity_mb = cap;
    app_unlock();
    app_log("microSD: %s", info);
  } else if (!strcmp(c, "ir")) {
    uint8_t cmd = argc > 1 ? (uint8_t)strtoul(argv[1], NULL, 16) : 0xA5;
    app_log("IR send NEC addr 00 cmd %02X: %s", cmd, ir_send(0x00, cmd) ? "sent" : "busy");
  } else if (!strcmp(c, "beep")) {
    bsp_buzzer(1);
    vTaskDelay(pdMS_TO_TICKS(150));
    bsp_buzzer(0);
  } else if (!strcmp(c, "matrix") && argc >= 4) {
    ws2812_fill((uint8_t)atoi(argv[1]), (uint8_t)atoi(argv[2]), (uint8_t)atoi(argv[3]));
    ws2812_show();
  } else if (!strcmp(c, "volume")) {
    if (argc > 1)
      bsp_buzzer_volume(atoi(argv[1]));
    app_log("buzzer volume %d %%", bsp_buzzer_get_volume());
    bsp_buzzer(1);
    vTaskDelay(pdMS_TO_TICKS(150));
    bsp_buzzer(0);
  } else if (!strcmp(c, "lcd")) {
    TaskHandle_t ui = xTaskGetHandle("ui");
    if (ui) vTaskSuspend(ui);
    if (argc > 1 && !strcmp(argv[1], "bitbang"))
      lcd_bitbang_test();
    else
      lcd_debug(argc > 1 && !strcmp(argv[1], "init"));
    if (ui) vTaskResume(ui);
  } else if (!strcmp(c, "reboot")) {
    app_log("rebooting");
    vTaskDelay(pdMS_TO_TICKS(100));
    NVIC_SystemReset();
  } else {
    app_log("unknown command '%s' - type help", c);
  }
}

void task_console(void *arg)
{
  (void)arg;
  rx_start();
  vTaskDelay(pdMS_TO_TICKS(1500));   /* after the start-up messages */
  app_log("console ready - type 'help'");
  eventlog_post(EVT_BOOT, 0xFF, 0, 0);
  char line[96];
  size_t len = 0;
  for (;;) {
    uint8_t ch;
    if (xStreamBufferReceive(rx_stream, &ch, 1, portMAX_DELAY) != 1)
      continue;
    if (ch == '\r' || ch == '\n') {
      if (len) {
        line[len] = 0;
        app_log("> %s", line);
        execute(line);
        len = 0;
      }
    } else if ((ch == 0x08 || ch == 0x7F) && len) {
      len--;
    } else if (ch >= 0x20 && ch < 0x7F && len < sizeof line - 1) {
      line[len++] = (char)ch;
    }
  }
}
