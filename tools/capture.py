"""Record labelled RT-Spark sensor data for training (board in capture mode).

    python tools/capture.py --port COM5 --session s01 --split train --label RESTING --trial t1 --seconds 70

The board streams every 50 Hz sample as  D,seq,t_ms,ax,ay,az,gx,gy,gz,lux,ps,flags  while in capture mode.
This script switches capture on, waits for you, records, switches it off and writes:
    data/raw/<session>/<LABEL>__<trial>.csv   board samples, unchanged
    data/raw/<session>/<LABEL>__<trial>.json  who/where/when, sample counts, sequence gaps
and adds the session to data/sessions.csv if it is new.

Labels (see docs/data-collection.md for the full protocol):
    RESTING   box closed and standing still (shelf, table, drawer)
    LID_OPEN  lid open, a hand taking or touching pills, small movements
    CARRIED   box picked up and carried around (walking, moving between rooms)
    KNOCKED   box bumped, tipped over or dropped from <= 10 cm: one impact every ~3 s
"""
import argparse
import csv
import datetime
import json
import os
import sys
import time

import serial

LABELS = ("RESTING", "LID_OPEN", "CARRIED", "KNOCKED")
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
COLUMNS = ["seq", "t_ms", "ax", "ay", "az", "gx", "gy", "gz", "lux", "ps", "flags"]


def send(port, cmd):
    port.write((cmd + "\r\n").encode())
    port.flush()


def add_session(data_dir, session, split, participant, location, notes):
    path = os.path.join(data_dir, "sessions.csv")
    rows = []
    if os.path.exists(path):
        with open(path, newline="", encoding="utf-8") as f:
            rows = list(csv.DictReader(f))
    if any(r["session"] == session for r in rows):
        return
    rows.append({"session": session, "split": split, "date": datetime.date.today().isoformat(),
                 "participant": participant, "location": location, "notes": notes})
    with open(path, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=["session", "split", "date", "participant", "location", "notes"])
        w.writeheader()
        w.writerows(rows)
    print(f"added session {session} ({split}) to {path}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True)
    ap.add_argument("--session", required=True, help="e.g. s01; one session = one sitting/place/day")
    ap.add_argument("--split", choices=("train", "test", "trial"), required=True,
                    help="train/test for the model; 'trial' for the final product trials (never trained on)")
    ap.add_argument("--label", choices=LABELS, required=True)
    ap.add_argument("--trial", default="t1")
    ap.add_argument("--seconds", type=float, default=70)
    ap.add_argument("--participant", default="P1", help="a code, never a name")
    ap.add_argument("--location", default="")
    ap.add_argument("--notes", default="")
    ap.add_argument("--data", default=os.path.join(ROOT, "data"))
    ap.add_argument("--no-wait", action="store_true", help="start without waiting for Enter")
    a = ap.parse_args()

    out_dir = os.path.join(a.data, "raw", a.session)
    os.makedirs(out_dir, exist_ok=True)
    path = os.path.join(out_dir, f"{a.label}__{a.trial}.csv")
    if os.path.exists(path):
        sys.exit(f"{path} exists: use another --trial name")

    with serial.Serial(a.port, 115200, timeout=0.2) as port:
        send(port, "capture off")
        time.sleep(0.3)
        # The board has no RTC battery: set its clock from this PC so its logs carry real times.
        send(port, "time " + datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S"))
        time.sleep(0.3)
        port.reset_input_buffer()
        if not a.no_wait:
            input(f"Get ready to record {a.label} for {a.seconds:.0f} s, then press Enter...")
        for i in (3, 2, 1):
            print(f"  starting in {i}")
            time.sleep(1)
        send(port, "capture on")
        print("RECORDING - perform the activity now")
        rows, buf, other = [], b"", []
        end = time.time() + a.seconds
        last_rx = time.time()
        stalled = False
        while time.time() < end:
            chunk = port.read(4096)
            if chunk:
                last_rx = time.time()
            elif time.time() - last_rx > 3.0:
                # The ST-LINK virtual COM port sometimes stops forwarding (seen after cable movement).
                stalled = True
                break
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                text = line.decode("ascii", "replace").strip()
                if text.startswith("D,"):
                    parts = text.split(",")[1:]
                    if len(parts) == len(COLUMNS):
                        rows.append(parts)
                elif text:
                    other.append(text)
            left = int(end - time.time())
            print(f"\r  {len(rows)} samples, {left:3d} s left ", end="", flush=True)
        send(port, "capture off")
        print()
        if stalled:
            print("WARNING: the board stopped streaming for 3 s (ST-LINK serial link stalled?). "
                  "Unplug and replug the USB cable, then record this label again.")

    if not rows:
        sys.exit("no samples received: is the board connected and running the Lab 4 firmware?")
    seqs = [int(r[0]) for r in rows]
    gaps = sum(1 for x, y in zip(seqs, seqs[1:]) if y - x != 1)
    missing = sum(max(0, y - x - 1) for x, y in zip(seqs, seqs[1:]))
    imu_fail = sum(1 for r in rows if int(r[-1]) & 1)
    with open(path, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(COLUMNS)
        w.writerows(rows)
    meta = {
        "label": a.label, "session": a.session, "split": a.split, "trial": a.trial, "participant": a.participant,
        "location": a.location, "notes": a.notes, "recorded": datetime.datetime.now().isoformat(timespec="seconds"),
        "seconds_requested": a.seconds, "samples": len(rows), "sequence_gaps": gaps, "missing_samples": missing,
        "imu_failed_samples": imu_fail, "stream_stalled": stalled, "board_messages": other[:50], "source": "RT-Spark board (capture mode, 50 Hz)",
    }
    with open(path[:-4] + ".json", "w", encoding="utf-8") as f:
        json.dump(meta, f, indent=2)
    add_session(a.data, a.session, a.split, a.participant, a.location, a.notes)
    rate = len(rows) / a.seconds
    print(f"saved {path}: {len(rows)} samples ({rate:.1f}/s), {gaps} sequence gaps ({missing} missing), "
          f"{imu_fail} IMU failures")
    span = (int(rows[-1][1]) - int(rows[0][1])) / 1000.0
    if span < 0.95 * a.seconds:
        print(f"WARNING: only {span:.1f} s of the requested {a.seconds:.0f} s were recorded")
    if missing > 0.01 * len(rows):
        print("WARNING: more than 1 % of samples missing - check the USB cable / close other serial programs")


if __name__ == "__main__":
    main()
