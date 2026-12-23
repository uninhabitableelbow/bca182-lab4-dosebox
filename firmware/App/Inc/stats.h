/* stats.h - latency measurements kept on the board (median / 95th percentile over the last N). */
#ifndef STATS_H
#define STATS_H

#include <stdint.h>

typedef enum {
  ST_FEATURES = 0,   /* feature extraction, us */
  ST_MLP,            /* MLP forward pass, us */
  ST_INFER_TOTAL,    /* window copy + features + MLP + baseline, us */
  ST_SAMPLE_TO_UI,   /* newest sample in the window -> LED/buzzer feedback applied, us */
  ST_COUNT
} stat_id_t;

typedef struct {
  uint32_t count;      /* values recorded since boot */
  uint32_t n;          /* values in the summary (last <= STATS_RING) */
  float min, median, p95, max, mean;
} stat_summary_t;

#define STATS_RING 256

void stats_init(void);
void stats_add(stat_id_t id, float value);
void stats_summary(stat_id_t id, stat_summary_t *out);
void stats_reset(stat_id_t id);
const char *stats_name(stat_id_t id);
/* Summarises an arbitrary array (sorted in place). */
void stats_summarise(float *v, uint32_t n, stat_summary_t *out);

#endif
