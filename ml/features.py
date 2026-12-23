"""Window features - a line-by-line mirror of firmware/App/Model/features.c.

If you change one, change the other: `pio test -e native` and the board's `selftest`
command compare the C implementation against values computed here.
"""
import numpy as np

FS_HZ = 50
WIN_LEN = 100  # 2.0 s
CLASSES = ["RESTING", "LID_OPEN", "CARRIED", "KNOCKED"]  # fixed order, same as classifier.h
FEATURE_NAMES = [
    "ax_mean", "ay_mean", "az_mean", "amag_mean", "amag_std", "amag_range",
    "jerk_max", "gmag_mean", "gmag_max", "gmag_std", "band_low", "band_high",
    "lux_logrange", "lux_logdelta", "ps_mean", "ps_max",
]
SAMPLE_COLUMNS = ["ax", "ay", "az", "gx", "gy", "gz", "lux", "ps"]

LOW_K = (2, 6)     # 1.0-3.0 Hz
HIGH_K = (10, 24)  # 5.0-12.0 Hz


def _band_power(x, k0, k1):
    spec = np.fft.fft(x)
    p = np.abs(spec[k0:k1 + 1]) ** 2
    return float(p.sum() / (WIN_LEN * WIN_LEN))


def extract(win):
    """win: array (WIN_LEN, 8) with columns SAMPLE_COLUMNS. Returns float32 array (16,)."""
    w = np.asarray(win, dtype=np.float32)
    assert w.shape == (WIN_LEN, len(SAMPLE_COLUMNS)), w.shape
    ax, ay, az, gx, gy, gz, lux, ps = (w[:, i] for i in range(8))
    amag = np.sqrt(ax * ax + ay * ay + az * az).astype(np.float64)
    gmag = np.sqrt(gx * gx + gy * gy + gz * gz).astype(np.float64)
    luxc = np.maximum(lux.astype(np.float64), 0.0)
    amean = amag.mean()
    f = [
        ax.mean(), ay.mean(), az.mean(),
        amean,
        amag.std(),                       # population std, as in C
        amag.max() - amag.min(),
        (np.abs(np.diff(amag)) * FS_HZ).max(),
        gmag.mean(), gmag.max(), gmag.std(),
        np.log1p(1000.0 * _band_power(amag - amean, *LOW_K)),
        np.log1p(1000.0 * _band_power(amag - amean, *HIGH_K)),
        np.log1p(luxc).max() - np.log1p(luxc).min(),   # light change in the window, not the room's brightness
        np.log1p(luxc[-1]) - np.log1p(luxc[0]),
        ps.astype(np.float64).mean() / 1023.0,
        ps.astype(np.float64).max() / 1023.0,
    ]
    return np.asarray(f, dtype=np.float32)


def extract_many(windows):
    return np.stack([extract(w) for w in windows]) if len(windows) else np.zeros((0, len(FEATURE_NAMES)), np.float32)
