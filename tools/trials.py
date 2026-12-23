"""Product trials (lab sheet section 5): at least 20 independent trials per state, on the finished
firmware, with data that was NOT used to train or tune the model.

    python tools/trials.py --port COM5 --state LID_OPEN --count 20 --tester P2 --out docs/evidence/trials

For every trial you perform the action when asked and press Enter at the moment you start it.
The script then watches the board's log ("state A -> B" lines printed by the infer task) for
--window seconds and records what the PRODUCT reported:
    RESTING trials : pass if no other state is reported during the window (false alarms otherwise)
    other states   : pass if that state is reported; the delay from Enter is recorded (human-timed)
Results: <out>/<state>_<timestamp>.csv and a line appended to <out>/summary.csv.
Run `python tools/trials.py --summary docs/evidence/trials` for the confusion matrix over all runs.
"""
import argparse
import collections
import csv
import datetime
import os
import re
import sys
import time

STATES = ("RESTING", "LID_OPEN", "CARRIED", "KNOCKED")
INSTRUCTIONS = {
    "RESTING": "Put the closed box down on a surface and leave it alone.",
    "LID_OPEN": "Open the lid and take/touch a pill as in normal use (keep it open ~5 s).",
    "CARRIED": "Pick the box up and carry it while walking for ~5 s.",
    "KNOCKED": "Bump the box once (or tip it over / drop it from <= 10 cm onto a soft surface).",
}
STATE_RE = re.compile(r"state (\S+) -> (\S+)")


def summary(folder):
    rows = []
    for fn in sorted(os.listdir(folder)):
        if fn.endswith(".csv") and fn != "summary.csv":
            with open(os.path.join(folder, fn), newline="", encoding="utf-8") as f:
                rows += list(csv.DictReader(f))
    if not rows:
        sys.exit("no trial files found")
    cm = collections.Counter((r["expected"], r["observed"]) for r in rows)
    cols = list(STATES) + ["NONE"]
    print("| expected \\ observed | " + " | ".join(cols) + " | trials | correct |")
    print("|---|" + "---|" * (len(cols) + 2))
    for e in STATES:
        n = sum(cm[(e, o)] for o in cols)
        if n:
            print(f"| **{e}** | " + " | ".join(str(cm[(e, o)]) for o in cols) + f" | {n} | {cm[(e, e)] / n:.0%} |")
    delays = [float(r["delay_s"]) for r in rows if r["delay_s"] and r["expected"] == r["observed"] and r["expected"] != "RESTING"]
    if delays:
        delays.sort()
        print(f"\ndetection delay (Enter -> state on the board), n={len(delays)}: median {delays[len(delays)//2]:.2f} s, "
              f"max {delays[-1]:.2f} s")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port")
    ap.add_argument("--state", choices=STATES)
    ap.add_argument("--count", type=int, default=20)
    ap.add_argument("--window", type=float, default=6.0)
    ap.add_argument("--tester", default="P1")
    ap.add_argument("--out", default="docs/evidence/trials")
    ap.add_argument("--summary", metavar="FOLDER")
    ap.add_argument("--auto", type=float, metavar="RESET_S",
                    help="no Enter key: wait RESET_S seconds for the box to be back at rest, then the board beeps "
                         "and the trial starts at the beep (the tester acts on each beep)")
    a = ap.parse_args()
    if a.summary:
        return summary(a.summary)
    if not (a.port and a.state):
        ap.error("--port and --state are required")
    import serial

    os.makedirs(a.out, exist_ok=True)
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    path = os.path.join(a.out, f"{a.state}_{stamp}.csv")
    results = []
    with serial.Serial(a.port, 115200, timeout=0.1) as port, open(path, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["trial", "expected", "observed", "delay_s", "states_seen", "tester", "time"])
        for i in range(1, a.count + 1):
            if a.auto is not None:
                print(f"\nTrial {i}/{a.count} [{a.state}]: back to rest, act at the beep", flush=True)
                time.sleep(a.auto)
                port.write(b"beep\r\n")
            else:
                input(f"\nTrial {i}/{a.count} [{a.state}] {INSTRUCTIONS[a.state]}\n  Reset the box to rest, then press Enter AS YOU START... ")
            port.reset_input_buffer()
            t0 = time.time()
            seen, buf = [], b""
            while time.time() - t0 < a.window:
                buf += port.read(1024)
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    m = STATE_RE.search(line.decode("ascii", "replace"))
                    if m:
                        seen.append((round(time.time() - t0, 2), m.group(2)))
            if a.state == "RESTING":
                others = [s for _, s in seen if s != "RESTING"]
                observed, delay = (others[0] if others else "RESTING"), ""
            else:
                hit = [(t, s) for t, s in seen if s == a.state]
                if hit:
                    observed, delay = a.state, hit[0][0]
                else:
                    non_rest = [s for _, s in seen if s != "RESTING"]
                    observed, delay = (non_rest[0] if non_rest else "NONE"), ""
            ok = observed == a.state
            print(f"  -> board reported {observed} {'(PASS)' if ok else '(FAIL)'}  transitions: {seen}")
            w.writerow([i, a.state, observed, delay, " ".join(f"{t}:{s}" for t, s in seen), a.tester,
                        datetime.datetime.now().isoformat(timespec="seconds")])
            f.flush()
            results.append(ok)
    print(f"\n{sum(results)}/{len(results)} trials passed; saved {path}")


if __name__ == "__main__":
    main()
