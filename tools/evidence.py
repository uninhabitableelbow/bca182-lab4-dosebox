"""Collect board evidence over the serial console and save it unchanged in docs/evidence/.

    python tools/evidence.py --port COM5 snapshot            # status, tasks, mem, stats, selftest, bench, log
    python tools/evidence.py --port COM5 soak --minutes 15   # continuous run, then the same snapshot
    python tools/evidence.py --port COM5 offline --minutes 5 # wifi off for N minutes, inference must continue
    python tools/evidence.py --port COM5 fault imu           # controlled failure: inject, observe 20 s, clear

Every line the board prints is saved, so the numbers in the report can be traced to a log file.
The soak summary counts resets (boot banners), watchdog resets, state changes, rejected windows and
alerts; it does not judge false alerts - mark those from your notes of what really happened.
"""
import argparse
import datetime
import os
import re
import time

import serial

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SNAPSHOT = ["status", "tasks", "mem", "stats", "selftest", "bench 100 csv", "log 30"]


class Board:
    def __init__(self, port, logfile):
        self.port = serial.Serial(port, 115200, timeout=0.1)
        self.log = open(logfile, "a", encoding="utf-8")
        self.lines = []

    def pump(self, seconds):
        end, buf = time.time() + seconds, b""
        while time.time() < end:
            buf += self.port.read(4096)
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                text = line.decode("utf-8", "replace").rstrip("\r")
                self.lines.append(text)
                self.log.write(text + "\n")
                print(text)
        self.log.flush()

    def cmd(self, c, wait=1.5):
        self.log.write(f"### pc> {c}\n")
        self.port.write((c + "\r\n").encode())
        self.pump(wait)


def snapshot(b):
    for c in SNAPSHOT:
        b.cmd(c, wait=6.0 if c.startswith("bench") else 1.5)


def summarise(lines, minutes):
    text = "\n".join(lines)
    count = lambda pat: len(re.findall(pat, text))  # noqa: E731
    print("\n===== soak summary =====")
    print(f"duration             {minutes} min")
    print(f"boot banners (resets){count(r'console ready')}")
    print(f"watchdog resets      {count(r'reset cause: watchdog')}")
    print(f"stack overflow/assert{count(r'STACK OVERFLOW|configASSERT')}")
    print(f"state changes        {count(r'state \S+ -> ')}")
    print(f"rejected windows     {count(r'window rejected')}")
    print(f"IMU re-inits         {count(r'ICM20608: \d+ failed reads')}")
    print(f"alerts (knock/double){count(r'double-dose|state \S+ -> KNOCKED')}")
    print("(missed reads and late periods: see the 'stats' output above)")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True)
    ap.add_argument("what", choices=("snapshot", "soak", "offline", "fault"))
    ap.add_argument("arg", nargs="?", default="imu", help="fault kind: imu, als, flash, hang")
    ap.add_argument("--minutes", type=float, default=15)
    ap.add_argument("--out", default=os.path.join(ROOT, "docs", "evidence"))
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    path = os.path.join(a.out, f"{a.what}{'-' + a.arg if a.what == 'fault' else ''}-{stamp}.log")
    b = Board(a.port, path)
    print(f"logging to {path}")

    if a.what == "snapshot":
        snapshot(b)
    elif a.what == "soak":
        b.cmd("stats")
        b.pump(a.minutes * 60)
        snapshot(b)
        summarise(b.lines, a.minutes)
    elif a.what == "offline":
        b.cmd("status")
        b.cmd("wifi off")
        b.cmd("verbose on")
        b.pump(a.minutes * 60)
        b.cmd("verbose off")
        b.cmd("stats")
        b.cmd("wifi on", wait=20)
        b.cmd("status")
    elif a.what == "fault":
        b.cmd("status")
        b.cmd(f"fault {a.arg}", wait=20 if a.arg != "hang" else 30)
        b.cmd("status")
        b.cmd("fault none", wait=5)
        b.cmd("stats")
        b.cmd("log 10")
    print(f"saved {path}")


if __name__ == "__main__":
    main()
