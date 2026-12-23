/*
 * test_model.c - PC unit test (pio test -e native): the C feature extraction, MLP and baseline
 * must reproduce the Python reference values that ml/train.py stored in model_data.h.
 */
#include <stdio.h>
#include <unity.h>

#include "classifier.h"
#include "features.h"

void setUp(void) {}
void tearDown(void) {}

static void report(int i, int ok, float fe, float pe, int cls, int expected)
{
  printf("  window %d: %s  max feature err %.2e  max prob err %.2e  class %s (python %s)\n", i, ok ? "ok" : "FAIL",
         (double)fe, (double)pe, CLASS_NAMES[cls], CLASS_NAMES[expected]);
}

static void test_selftest_matches_python(void) { TEST_ASSERT_EQUAL_INT(0, classifier_selftest(report)); }

static void test_resting_window_features(void)
{
  sample_t w[WIN_LEN];
  for (int i = 0; i < WIN_LEN; i++)
    w[i] = (sample_t){0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 100.0f, 0.0f};
  float f[N_FEATURES];
  features_extract(w, f);
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 1.0f, f[2]);    /* az_mean */
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 1.0f, f[3]);    /* amag_mean */
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.0f, f[4]);    /* amag_std */
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.0f, f[6]);    /* jerk */
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.0f, f[10]);   /* band_low */
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.0f, f[13]);   /* lux delta */
}

static void test_probabilities_sum_to_one(void)
{
  float f[N_FEATURES] = {0}, p[N_CLASSES];
  f[2] = 1.0f;
  f[3] = 1.0f;
  int c = classifier_mlp(f, p);
  float s = 0;
  for (int i = 0; i < N_CLASSES; i++)
    s += p[i];
  TEST_ASSERT_FLOAT_WITHIN(1e-5f, 1.0f, s);
  TEST_ASSERT_TRUE(c >= 0 && c < N_CLASSES);
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_selftest_matches_python);
  RUN_TEST(test_resting_window_features);
  RUN_TEST(test_probabilities_sum_to_one);
  return UNITY_END();
}
