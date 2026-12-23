/* classifier.c - see classifier.h. Plain C99 + libm. */
#include "classifier.h"

#include <math.h>

#include "model_data.h"

const char *const CLASS_NAMES[N_CLASSES] = {"RESTING", "LID_OPEN", "CARRIED", "KNOCKED"};

const char *classifier_model_id(void) { return MODEL_ID; }
int classifier_is_placeholder(void) { return MODEL_IS_PLACEHOLDER; }

uint32_t classifier_param_count(void)
{
  uint32_t n = 0;
  for (int l = 0; l < MODEL_N_LAYERS; l++)
    n += (uint32_t)MODEL_LAYER_IN[l] * MODEL_LAYER_OUT[l] + MODEL_LAYER_OUT[l];
  return n;
}

uint32_t classifier_flash_bytes(void) { return (classifier_param_count() + 2u * N_FEATURES) * (uint32_t)sizeof(float); }
int classifier_test_count(void) { return MODEL_N_TESTS; }
const sample_t *classifier_test_window(int i) { return MODEL_TEST_WINDOWS[i % MODEL_N_TESTS]; }
uint32_t classifier_test_bytes(void) { return (uint32_t)sizeof(MODEL_TEST_WINDOWS); }

int classifier_mlp(const float features[N_FEATURES], float probs[N_CLASSES])
{
  float a[MODEL_MAX_WIDTH], b[MODEL_MAX_WIDTH];
  for (int i = 0; i < N_FEATURES; i++)
    a[i] = (features[i] - MODEL_FEAT_MEAN[i]) / MODEL_FEAT_SCALE[i];

  float *in = a, *out = b;
  for (int l = 0; l < MODEL_N_LAYERS; l++) {
    const int ni = MODEL_LAYER_IN[l], no = MODEL_LAYER_OUT[l];
    const float *W = MODEL_WEIGHTS[l];   /* row-major [no][ni] */
    const float *B = MODEL_BIASES[l];
    for (int o = 0; o < no; o++) {
      float acc = B[o];
      const float *row = W + o * ni;
      for (int i = 0; i < ni; i++)
        acc += row[i] * in[i];
      out[o] = (l < MODEL_N_LAYERS - 1 && acc < 0.0f) ? 0.0f : acc;   /* ReLU on hidden layers */
    }
    float *t = in;
    in = out;
    out = t;
  }
  /* softmax over the logits in `in` */
  float mx = in[0];
  for (int c = 1; c < N_CLASSES; c++)
    if (in[c] > mx) mx = in[c];
  float sum = 0.0f;
  for (int c = 0; c < N_CLASSES; c++) {
    probs[c] = expf(in[c] - mx);
    sum += probs[c];
  }
  int best = 0;
  for (int c = 0; c < N_CLASSES; c++) {
    probs[c] /= sum;
    if (probs[c] > probs[best]) best = c;
  }
  return best;
}

int classifier_baseline(const float f[N_FEATURES])
{
  /* Order matters: an impact also tilts and moves the box, so it is checked first. */
  if (f[6] > BASE_JERK_KNOCK)
    return CLS_KNOCKED;
  if (f[2] < BASE_AZ_LID)
    return CLS_LID_OPEN;
  if (f[9] > BASE_GSTD_CARRY || f[4] > BASE_ASTD_CARRY)
    return CLS_CARRIED;
  return CLS_RESTING;
}

int classifier_selftest(selftest_report_t report)
{
  int failed = 0;
  for (int t = 0; t < MODEL_N_TESTS; t++) {
    float f[N_FEATURES], p[N_CLASSES];
    features_extract(MODEL_TEST_WINDOWS[t], f);
    float fe = 0.0f, pe = 0.0f;
    for (int i = 0; i < N_FEATURES; i++) {
      float ref = MODEL_TEST_FEATURES[t][i];
      float err = fabsf(f[i] - ref) / (1.0f + fabsf(ref));   /* relative for big values */
      if (err > fe) fe = err;
    }
    int cls = classifier_mlp(MODEL_TEST_FEATURES[t], p);
    for (int c = 0; c < N_CLASSES; c++) {
      float err = fabsf(p[c] - MODEL_TEST_PROBS[t][c]);
      if (err > pe) pe = err;
    }
    int ok = fe < 1e-3f && pe < 1e-3f && cls == MODEL_TEST_CLASS[t] &&
             classifier_baseline(MODEL_TEST_FEATURES[t]) == MODEL_TEST_BASELINE[t];
    if (!ok)
      failed++;
    if (report)
      report(t, ok, fe, pe, cls, MODEL_TEST_CLASS[t]);
  }
  return failed;
}
