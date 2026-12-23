/* features.c - see features.h. Plain C99 + libm, no hardware access (unit-tested on the PC). */
#include "features.h"

#include <math.h>

const char *const FEATURE_NAMES[N_FEATURES] = {
  "ax_mean", "ay_mean", "az_mean", "amag_mean", "amag_std", "amag_range",
  "jerk_max", "gmag_mean", "gmag_max", "gmag_std", "band_low", "band_high",
  "lux_logrange", "lux_logdelta", "ps_mean", "ps_max",
};

/* DFT bins of the 100-sample window: bin k = k * FS / N = k * 0.5 Hz */
#define LOW_K0  2    /* 1.0 Hz  */
#define LOW_K1  6    /* 3.0 Hz  (handling / walking with the box) */
#define HIGH_K0 10   /* 5.0 Hz  */
#define HIGH_K1 24   /* 12.0 Hz (impacts, rattling) */

static float twiddle_cos[WIN_LEN], twiddle_sin[WIN_LEN];
static int twiddle_ready;

static void twiddle_init(void)
{
  for (int m = 0; m < WIN_LEN; m++) {
    double a = 2.0 * 3.14159265358979323846 * m / WIN_LEN;
    twiddle_cos[m] = (float)cos(a);
    twiddle_sin[m] = (float)sin(a);
  }
  twiddle_ready = 1;
}

/* Power of bins k0..k1 of x (already mean-removed), normalised by N^2. */
static float band_power(const float *x, int k0, int k1)
{
  float total = 0.0f;
  for (int k = k0; k <= k1; k++) {
    float re = 0.0f, im = 0.0f;
    int idx = 0;
    for (int n = 0; n < WIN_LEN; n++) {
      re += x[n] * twiddle_cos[idx];
      im -= x[n] * twiddle_sin[idx];
      idx += k;
      if (idx >= WIN_LEN)
        idx -= WIN_LEN;
    }
    total += re * re + im * im;
  }
  return total / ((float)WIN_LEN * (float)WIN_LEN);
}

void features_extract(const sample_t *w, float out[N_FEATURES])
{
  if (!twiddle_ready)
    twiddle_init();

  float amag[WIN_LEN], gmag[WIN_LEN];
  float sx = 0, sy = 0, sz = 0, sa = 0, sg = 0, sp = 0;
  float lmin = 1e9f, lmax = -1e9f;
  float amin = 1e9f, amax = -1e9f, gmax = 0.0f, pmax = 0.0f, jerk = 0.0f;

  for (int i = 0; i < WIN_LEN; i++) {
    const sample_t *s = &w[i];
    amag[i] = sqrtf(s->ax * s->ax + s->ay * s->ay + s->az * s->az);
    gmag[i] = sqrtf(s->gx * s->gx + s->gy * s->gy + s->gz * s->gz);
    sx += s->ax;
    sy += s->ay;
    sz += s->az;
    sa += amag[i];
    sg += gmag[i];
    float ll = log1pf(s->lux > 0.0f ? s->lux : 0.0f);
    if (ll < lmin) lmin = ll;
    if (ll > lmax) lmax = ll;
    sp += s->ps;
    if (amag[i] < amin) amin = amag[i];
    if (amag[i] > amax) amax = amag[i];
    if (gmag[i] > gmax) gmax = gmag[i];
    if (s->ps > pmax) pmax = s->ps;
    if (i > 0) {
      float d = fabsf(amag[i] - amag[i - 1]) * (float)FS_HZ;
      if (d > jerk) jerk = d;
    }
  }
  const float n = (float)WIN_LEN;
  float amean = sa / n, gmean = sg / n;
  float va = 0, vg = 0;
  for (int i = 0; i < WIN_LEN; i++) {
    va += (amag[i] - amean) * (amag[i] - amean);
    vg += (gmag[i] - gmean) * (gmag[i] - gmean);
    amag[i] -= amean;   /* detrended for the spectrum */
  }

  float l0 = w[0].lux > 0.0f ? w[0].lux : 0.0f;
  float l1 = w[WIN_LEN - 1].lux > 0.0f ? w[WIN_LEN - 1].lux : 0.0f;

  out[0] = sx / n;
  out[1] = sy / n;
  out[2] = sz / n;
  out[3] = amean;
  out[4] = sqrtf(va / n);
  out[5] = amax - amin;
  out[6] = jerk;
  out[7] = gmean;
  out[8] = gmax;
  out[9] = sqrtf(vg / n);
  out[10] = log1pf(1000.0f * band_power(amag, LOW_K0, LOW_K1));
  out[11] = log1pf(1000.0f * band_power(amag, HIGH_K0, HIGH_K1));
  out[12] = lmax - lmin;   /* light change in the window, independent of how bright the room is */
  out[13] = log1pf(l1) - log1pf(l0);
  out[14] = sp / n / 1023.0f;
  out[15] = pmax / 1023.0f;
}
