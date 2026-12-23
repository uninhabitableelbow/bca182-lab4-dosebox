"""SYNTHETIC recordings for a pipeline smoke test ONLY.

Generates files in the exact capture format so that train.py, the C export, the native
tests and the on-board self-test can be exercised before real board data exists.
Models trained on this data are exported with MODEL_IS_PLACEHOLDER = 1; the firmware
then shows "PLACEHOLDER MODEL" on the LCD and in every log line. Never report metrics
from this data as results of the lab: they describe a simulator, not the RT-Spark.

    python ml/synth.py --out ml/synthetic_data
"""
import argparse
import csv
import json
import os

import numpy as np

FS = 50


def rot_x(theta):
    c, s = np.cos(theta), np.sin(theta)
    return np.array([0.0, s, c])


def gen(label, seconds, rng):
    n = seconds * FS
    t = np.arange(n) / FS
    a = np.zeros((n, 3))
    g = rng.normal(0, 0.004, (n, 3))
    lux = np.full(n, rng.uniform(60, 400))
    ps = np.clip(rng.normal(8, 3, n), 0, 1023)
    if label == "RESTING":
        a[:] = rot_x(rng.uniform(-0.05, 0.05))
    elif label == "LID_OPEN":
        theta = np.deg2rad(rng.uniform(75, 115)) + 0.05 * np.sin(2 * np.pi * 0.3 * t)
        a = np.stack([rot_x(th) for th in theta]) + rng.normal(0, 0.03, (n, 3))
        g += rng.normal(0, 0.06, (n, 3))
        near = (np.sin(2 * np.pi * rng.uniform(0.1, 0.3) * t + rng.uniform(0, 6)) > 0).astype(float)
        ps = np.clip(near * rng.uniform(250, 800) + rng.normal(10, 5, n), 0, 1023)
        lux = lux * rng.uniform(0.4, 2.5)
    elif label == "CARRIED":
        f = rng.uniform(1.5, 2.3)
        amp = rng.uniform(0.12, 0.35)
        a[:] = rot_x(rng.uniform(-0.25, 0.25))
        a[:, 2] += amp * np.sin(2 * np.pi * f * t)
        a[:, 0] += 0.5 * amp * np.sin(2 * np.pi * f / 2 * t + 1.0)
        a += rng.normal(0, 0.03, (n, 3))
        g += 0.4 * np.stack([np.sin(2 * np.pi * f / 2 * t + k) for k in range(3)], 1) + rng.normal(0, 0.1, (n, 3))
        lux = lux * (1 + 0.3 * np.sin(2 * np.pi * 0.2 * t))
    elif label == "KNOCKED":
        a[:] = rot_x(rng.uniform(-0.05, 0.05))
        for start in np.arange(int(1.5 * FS), n - FS, int(rng.uniform(3, 4) * FS)):
            k = np.arange(8)
            amp = rng.uniform(0.6, 2.5)
            burst = amp * np.exp(-k / 2.5) * np.sin(2 * np.pi * 15 * k / FS + rng.uniform(0, 6))
            axis = rng.integers(0, 3)
            a[start:start + 8, axis] += burst
            g[start:start + 8] += rng.normal(0, amp * 0.8, (8, 3))
        a += rng.normal(0, 0.005, (n, 3))
    return np.column_stack([a, g, lux, ps])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="ml/synthetic_data")
    ap.add_argument("--seed", type=int, default=7)
    args = ap.parse_args()
    rng = np.random.default_rng(args.seed)
    raw = os.path.join(args.out, "raw")
    sessions = [("syn01", "train"), ("syn02", "train"), ("syn03", "train"), ("syn04", "train"),
                ("syn05", "test"), ("syn06", "test")]
    os.makedirs(raw, exist_ok=True)
    with open(os.path.join(args.out, "sessions.csv"), "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["session", "split", "date", "participant", "location", "notes"])
        for s, split in sessions:
            w.writerow([s, split, "synthetic", "none", "simulator", "SYNTHETIC smoke-test data, not board data"])
    for s, _ in sessions:
        os.makedirs(os.path.join(raw, s), exist_ok=True)
        for label in ("RESTING", "LID_OPEN", "CARRIED", "KNOCKED"):
            x = gen(label, 60, rng)
            path = os.path.join(raw, s, f"{label}__t1.csv")
            with open(path, "w", newline="", encoding="utf-8") as f:
                w = csv.writer(f)
                w.writerow(["seq", "t_ms", "ax", "ay", "az", "gx", "gy", "gz", "lux", "ps", "flags"])
                for i, row in enumerate(x):
                    w.writerow([i, i * 20] + [f"{v:.4f}" for v in row] + [0])
            json.dump({"synthetic": True, "label": label, "session": s}, open(path[:-4] + ".json", "w"))
    print(f"wrote synthetic recordings to {args.out}")


if __name__ == "__main__":
    main()
