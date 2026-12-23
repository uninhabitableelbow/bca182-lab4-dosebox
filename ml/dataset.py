"""Loads board recordings made with tools/capture.py and cuts them into labelled windows.

Layout:
    data/raw/<session>/<LABEL>__<trial>.csv    one recording (board samples, 50 Hz)
    data/raw/<session>/<LABEL>__<trial>.json   capture metadata (written by capture.py)
    data/sessions.csv                          session -> split (train / test), conditions

Leakage rules (lab sheet, section 3):
  * the train/test split is by SESSION, so windows of one trial never land on both sides;
  * test windows never overlap each other (hop = window length);
  * train windows may overlap (hop 0.5 s) because they are only used for fitting.
"""
import csv
import json
import os
from dataclasses import dataclass, field

import numpy as np

from features import CLASSES, FS_HZ, SAMPLE_COLUMNS, WIN_LEN

TRIM_S = 0.5           # drop the start/end of each recording (button press, settling)
TRAIN_HOP = 25         # 0.5 s
TEST_HOP = WIN_LEN     # no overlap
MAX_GAP = 2            # a sequence gap longer than this many samples splits the recording
KNOCK_JERK = 4.0       # g/s: an impact in a KNOCKED recording (see find_events)
KNOCK_SEPARATION = 75  # samples (1.5 s) between two impacts
KNOCK_POS_TRAIN = (20, 35, 50, 65, 80)   # impact position inside a training window
KNOCK_POS_TEST = (50,)


@dataclass
class Recording:
    path: str
    session: str
    label: str
    trial: str
    samples: np.ndarray          # (n, 8) SAMPLE_COLUMNS
    segments: list               # [(start, end)] usable index ranges
    excluded_rows: int = 0
    gaps: int = 0
    meta: dict = field(default_factory=dict)


@dataclass
class Window:
    x: np.ndarray                # (WIN_LEN, 8)
    label: int
    session: str
    path: str
    start: int                   # sample index in the recording


def read_sessions(data_dir):
    path = os.path.join(data_dir, "sessions.csv")
    with open(path, newline="", encoding="utf-8") as f:
        rows = list(csv.DictReader(f))
    for r in rows:
        if r["split"] not in ("train", "test", "trial", "exclude"):
            raise ValueError(f"{path}: session {r['session']} has split {r['split']!r}")
    return {r["session"]: r for r in rows}


def remove_gyro_offset(x, block=50, still_rad=0.02, still_g=0.01):
    """Offline counterpart of the firmware's icm20608_track_bias(): the board's start-up gyro bias was
    wrong when it was plugged in while moving (s01 RESTING/LID_OPEN read 0.53 rad/s at rest). Take the
    stillest 1 s block of the recording; if it is still by the firmware's own test (gyro spread < 0.02
    rad/s per axis, |a| spread < 0.01 g), its mean gyro is residual bias and is removed from the whole
    recording. Recordings with no still second (e.g. continuous carrying) are left unchanged."""
    if len(x) < block:
        return x
    best, best_score = None, np.inf
    for i in range(0, len(x) - block + 1, block):
        seg = x[i:i + block]
        g_sd = seg[:, 3:6].std(axis=0)
        a_sd = np.linalg.norm(seg[:, 0:3], axis=1).std()
        if (g_sd < still_rad).all() and a_sd < still_g and g_sd.max() < best_score:
            best, best_score = seg[:, 3:6].mean(axis=0), g_sd.max()
    if best is None:
        return x
    x = x.copy()
    x[:, 3:6] -= best
    return x


def load_recording(path, session):
    name = os.path.splitext(os.path.basename(path))[0]
    label, _, trial = name.partition("__")
    if label not in CLASSES:
        raise ValueError(f"{path}: file name must start with one of {CLASSES}")
    rows, excluded = [], 0
    with open(path, newline="", encoding="utf-8") as f:
        for r in csv.DictReader(f):
            try:
                v = [float(r[c]) for c in SAMPLE_COLUMNS]
                seq, flags = int(r["seq"]), int(r["flags"])
            except (KeyError, ValueError):
                excluded += 1
                continue
            if flags & 1 or not np.all(np.isfinite(v)):   # bit 0: IMU read failed
                excluded += 1
                continue
            if flags & 2:                                  # bit 1: light/proximity invalid -> hold last
                if rows:
                    v[6], v[7] = rows[-1][1][6], rows[-1][1][7]
            rows.append((seq, v))
    meta_path = os.path.splitext(path)[0] + ".json"
    meta = json.load(open(meta_path, encoding="utf-8")) if os.path.exists(meta_path) else {}
    if not rows:
        return Recording(path, session, label, trial, np.zeros((0, 8), np.float32), [], excluded, 0, meta)
    seqs = np.array([s for s, _ in rows])
    x = np.array([v for _, v in rows], dtype=np.float32)
    x = remove_gyro_offset(x)
    # split at sequence gaps (dropped samples) so no window spans missing data
    cut = [0] + [i for i in range(1, len(seqs)) if seqs[i] - seqs[i - 1] > MAX_GAP] + [len(seqs)]
    trim = int(TRIM_S * FS_HZ)
    segments = [(a + trim, b - trim) for a, b in zip(cut[:-1], cut[1:]) if b - a - 2 * trim >= WIN_LEN]
    return Recording(path, session, label, trial, x, segments, excluded, len(cut) - 2, meta)


def load_all(data_dir):
    sessions = read_sessions(data_dir)
    recs = []
    raw = os.path.join(data_dir, "raw")
    for session in sorted(os.listdir(raw)):
        sdir = os.path.join(raw, session)
        if not os.path.isdir(sdir):
            continue
        if session not in sessions:
            raise ValueError(f"session folder {session} is not listed in data/sessions.csv")
        for fn in sorted(os.listdir(sdir)):
            if fn.endswith(".csv"):
                recs.append(load_recording(os.path.join(sdir, fn), session))
    return recs, sessions


def find_events(x, a, b):
    """Impact indices in x[a:b]: jerk of |a| above KNOCK_JERK, at least KNOCK_SEPARATION apart."""
    amag = np.sqrt((x[a:b, :3].astype(np.float64) ** 2).sum(axis=1))
    jerk = np.abs(np.diff(amag)) * FS_HZ
    events, last = [], -10 ** 9
    for i in np.argsort(-jerk):                     # strongest first
        if jerk[i] < KNOCK_JERK:
            break
        if all(abs(i - e) >= KNOCK_SEPARATION for e in events):
            events.append(int(i))
    return sorted(a + e + 1 for e in events)


def windows_for(rec, train):
    out = []
    y = CLASSES.index(rec.label)
    for a, b in rec.segments:
        if rec.label == "KNOCKED":
            for e in find_events(rec.samples, a, b):
                for pos in (KNOCK_POS_TRAIN if train else KNOCK_POS_TEST):
                    s = e - pos
                    if s >= a and s + WIN_LEN <= b:
                        out.append(Window(rec.samples[s:s + WIN_LEN], y, rec.session, rec.path, s))
        else:
            hop = TRAIN_HOP if train else TEST_HOP
            for s in range(a, b - WIN_LEN + 1, hop):
                out.append(Window(rec.samples[s:s + WIN_LEN], y, rec.session, rec.path, s))
    return out


def build(data_dir):
    recs, sessions = load_all(data_dir)
    train, test, log = [], [], []
    for r in recs:
        split = sessions[r.session]["split"]
        if split in ("train", "test"):
            w = windows_for(r, train=(split == "train"))
            (train if split == "train" else test).extend(w)
        else:
            w = []
        log.append({
            "file": os.path.relpath(r.path, data_dir).replace("\\", "/"), "session": r.session, "split": split,
            "label": r.label, "samples": int(len(r.samples)), "excluded_rows": r.excluded_rows,
            "seq_gaps": r.gaps, "windows": len(w),
        })
    return train, test, log
