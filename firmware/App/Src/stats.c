/* stats.c - see stats.h */
#include "stats.h"

#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "semphr.h"

typedef struct {
  float v[STATS_RING];
  uint32_t count;
} ring_t;

static ring_t rings[ST_COUNT];
static SemaphoreHandle_t lock;
static float scratch[STATS_RING];

static const char *const names[ST_COUNT] = {"features_us", "mlp_us", "inference_total_us", "sample_to_feedback_us"};

const char *stats_name(stat_id_t id) { return id < ST_COUNT ? names[id] : "?"; }

void stats_init(void)
{
  if (!lock)
    lock = xSemaphoreCreateMutex();
}

void stats_add(stat_id_t id, float value)
{
  xSemaphoreTake(lock, portMAX_DELAY);
  ring_t *r = &rings[id];
  r->v[r->count % STATS_RING] = value;
  r->count++;
  xSemaphoreGive(lock);
}

void stats_reset(stat_id_t id)
{
  xSemaphoreTake(lock, portMAX_DELAY);
  rings[id].count = 0;
  xSemaphoreGive(lock);
}

static int cmp(const void *a, const void *b)
{
  float x = *(const float *)a, y = *(const float *)b;
  return (x > y) - (x < y);
}

void stats_summarise(float *v, uint32_t n, stat_summary_t *out)
{
  memset(out, 0, sizeof *out);
  out->n = n;
  if (n == 0)
    return;
  qsort(v, n, sizeof v[0], cmp);
  double sum = 0;
  for (uint32_t i = 0; i < n; i++)
    sum += v[i];
  out->min = v[0];
  out->max = v[n - 1];
  out->mean = (float)(sum / n);
  out->median = (n % 2) ? v[n / 2] : 0.5f * (v[n / 2 - 1] + v[n / 2]);
  uint32_t k = (uint32_t)(0.95f * (float)(n - 1) + 0.5f);   /* nearest-rank on 0..n-1 */
  out->p95 = v[k];
}

void stats_summary(stat_id_t id, stat_summary_t *out)
{
  xSemaphoreTake(lock, portMAX_DELAY);
  const ring_t *r = &rings[id];
  uint32_t n = r->count < STATS_RING ? r->count : STATS_RING;
  memcpy(scratch, r->v, n * sizeof(float));
  uint32_t count = r->count;
  stats_summarise(scratch, n, out);   /* scratch is only used under the lock */
  xSemaphoreGive(lock);
  out->count = count;
}
