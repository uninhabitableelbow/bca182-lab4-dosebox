/*
 * features.h - window feature extraction shared by the firmware and (mirrored line by line)
 * ml/features.py. If you change anything here, change features.py the same way: the native
 * test (pio test -e native) fails when the two disagree on the stored test windows.
 *
 * Window: WIN_LEN samples at FS_HZ (2.0 s). One sample = IMU + the latest light/proximity value
 * (the AP3216C updates every ~112 ms, so it is sample-and-hold at 50 Hz, the same in capture mode).
 */
#ifndef FEATURES_H
#define FEATURES_H

#include <stdint.h>

#define FS_HZ      50
#define WIN_LEN    100
#define N_FEATURES 16

typedef struct {
  float ax, ay, az;   /* g, gravity included */
  float gx, gy, gz;   /* rad/s, bias removed */
  float lux;          /* ambient light, lux */
  float ps;           /* proximity, raw 0..1023 */
} sample_t;

/* Feature order (index: name):
 *  0 ax_mean   1 ay_mean   2 az_mean   3 amag_mean   4 amag_std   5 amag_range
 *  6 jerk_max  7 gmag_mean 8 gmag_max  9 gmag_std   10 band_low  11 band_high
 * 12 lux_logrange 13 lux_logdelta 14 ps_mean 15 ps_max */
extern const char *const FEATURE_NAMES[N_FEATURES];

/* `win` holds WIN_LEN samples, oldest first. */
void features_extract(const sample_t *win, float out[N_FEATURES]);

#endif
