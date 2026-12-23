/*
 * task_infer.c - on-device inference every 0.5 s (notified by the sensor task).
 *
 *  window (2 s) -> 16 features -> MLP (16 -> hidden -> 4, softmax) on the STM32F407 FPU
 *  + the threshold baseline on the same features (logged for comparison; used as the fallback
 *    when the light/proximity sensor is faulty, because the MLP needs those features).
 *  Smoothing: a new stable state needs 2 of the last 3 predictions with confidence >= 0.55;
 *  KNOCKED is transient, so one confident (>= 0.60) prediction is enough.
 */
#include <string.h>

#include "FreeRTOS.h"
#include "app.h"
#include "app_log.h"
#include "bsp.h"
#include "dose.h"
#include "eventlog.h"
#include "net.h"
#include "stats.h"
#include "task.h"

#define MIN_CONFIDENCE    0.55f
#define KNOCK_CONFIDENCE  0.60f
#define MAX_BAD_SAMPLES   (WIN_LEN / 20)   /* 5 % */

static sample_t window[WIN_LEN];   /* static: keeps 3.2 KB off the task stack */
static volatile int verbose;
void infer_set_verbose(int on) { verbose = on; }

static float cycles_to_us(uint32_t c) { return (float)c / (float)BSP_CYCLES_PER_US; }

void task_infer(void *arg)
{
  (void)arg;
  int hist[3] = {-1, -1, -1}, hpos = 0;
  int stable = -1;
  int fault_reported = 0;
  uint32_t n = 0;

  app_log("model %s: %lu parameters%s", classifier_model_id(), (unsigned long)classifier_param_count(),
          classifier_is_placeholder() ? "  ** PLACEHOLDER trained on SYNTHETIC data - retrain with ml/train.py **" : "");

  for (;;) {
    uint32_t got = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
    app_lock();
    uint32_t faults = g_status.faults;
    uint8_t als_ok = g_status.als_ok;
    app_unlock();
    if (!(faults & FAULT_HANG))
      app_heartbeat(HB_INFER);
    if (!got)
      continue;   /* no new samples (sensor task stalled): nothing to classify */

    uint32_t c0 = bsp_cycles();
    uint32_t t_newest = 0;
    int bad = sensor_get_window(window, &t_newest);
    if (bad > MAX_BAD_SAMPLES) {
      app_lock();
      g_status.invalid_windows++;
      g_status.window_valid = 0;
      app_unlock();
      if (!fault_reported) {
        app_log("infer: window rejected (%d invalid samples) - no prediction while the sensor is faulty", bad);
        eventlog_post(EVT_FAULT, 0xFF, 0, (uint16_t)bad);
        fault_reported = 1;
      }
      ui_post(&(ui_event_t){.type = UI_EV_PREDICTION, .a = -1, .b = t_newest});
      continue;
    }
    if (fault_reported) {
      app_log("infer: valid windows again");
      fault_reported = 0;
    }

    float f[N_FEATURES], p[N_CLASSES];
    uint32_t c1 = bsp_cycles();
    features_extract(window, f);
    uint32_t c2 = bsp_cycles();
    int cls = classifier_mlp(f, p);
    uint32_t c3 = bsp_cycles();
    int base = classifier_baseline(f);
    uint32_t c4 = bsp_cycles();

    decision_source_t src = SRC_MLP;
    float conf = p[cls];
    if (!als_ok) {   /* MLP inputs 12..15 come from the faulty sensor: fall back to the baseline */
      src = SRC_BASELINE;
      cls = base;
      conf = 1.0f;
    }

    stats_add(ST_FEATURES, cycles_to_us(c2 - c1));
    stats_add(ST_MLP, cycles_to_us(c3 - c2));
    stats_add(ST_INFER_TOTAL, cycles_to_us(c4 - c0));

    /* smoothing */
    hist[hpos] = conf >= MIN_CONFIDENCE ? cls : -1;
    hpos = (hpos + 1) % 3;
    int candidate = stable;
    if (cls == CLS_KNOCKED && conf >= KNOCK_CONFIDENCE) {
      candidate = CLS_KNOCKED;   /* transient event: react at once */
    } else {
      int majority = -1;
      for (int c = 0; c < N_CLASSES; c++)
        if (c != CLS_KNOCKED && (hist[0] == c) + (hist[1] == c) + (hist[2] == c) >= 2)
          majority = c;
      if (majority >= 0)
        candidate = majority;
      else if (stable == CLS_KNOCKED)   /* leave KNOCKED as soon as the impact is out of the window */
        candidate = conf >= MIN_CONFIDENCE ? cls : CLS_RESTING;
    }

    app_lock();
    g_status.windows++;
    g_status.window_valid = 1;
    g_status.cls = (int8_t)cls;
    g_status.baseline_cls = (int8_t)base;
    g_status.source = src;
    memcpy(g_status.probs, p, sizeof p);
    int old = g_status.stable_cls;
    g_status.stable_cls = (int8_t)candidate;
    app_unlock();

    if (candidate != stable) {
      app_log("state %s -> %s (p=%.2f, %s; baseline says %s)", stable < 0 ? "-" : CLASS_NAMES[stable],
              candidate < 0 ? "-" : CLASS_NAMES[candidate], (double)conf, src == SRC_MLP ? "MLP" : "baseline fallback",
              CLASS_NAMES[base]);
      if (candidate >= 0) {
        eventlog_post(EVT_STATE, (uint8_t)candidate, (uint16_t)(conf * 1000.0f), (uint16_t)src);
        net_publish_state(candidate, conf);
        dose_on_state_change(old, candidate, conf);
      }
      stable = candidate;
    }
    ui_post(&(ui_event_t){.type = UI_EV_PREDICTION, .a = cls, .b = t_newest});

    if (verbose && (n % 2 == 0))
      app_log("infer #%lu: MLP %s %.2f [%.2f %.2f %.2f %.2f] base %s | feat %.0f us, mlp %.1f us", (unsigned long)n,
              CLASS_NAMES[cls], (double)conf, (double)p[0], (double)p[1], (double)p[2], (double)p[3], CLASS_NAMES[base],
              (double)cycles_to_us(c2 - c1), (double)cycles_to_us(c3 - c2));
    n++;
  }
}
