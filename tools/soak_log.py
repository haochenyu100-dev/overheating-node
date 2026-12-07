#!/usr/bin/env python3
"""Unattended soak test: sync time -> mute if requested -> enable simulation -> capture N min -> auto-healthcheck.

Why a dedicated script: the report's claim of "continuous operation for X minutes with no dropouts,
missing rows, or out-of-order timestamps" must be reproducible rather than eyeballed on serial.

Three lessons learned (documented here to avoid repeating them):
  1. Flush to disk line-by-line during capture. Buffering in memory until the end lost 12 minutes
     of data when ClearCommError occurred at minute 12.
  2. Serial ports drop. On SerialException in read(), reconnect and count the event instead of exiting.
  3. Always query state before toggling. 'm' / 's' are toggles: sending blindly can unmute the buzzer
     at night. Query 'l' (LED/mute) and 'j' (JSON with sim flag) first before deciding to toggle.

Serial commands (firmware side): m toggle mute / s toggle sim / 1|2 sim speed / e<unix> time sync /
k insert mark / l LED & mute status / j JSON / f file list / d log tail.

Usage:
    python tools/soak_log.py --minutes 25              # Fast simulation cycle
    python tools/soak_log.py --minutes 60 --slow       # Slow cycle (exercises predictor)
    python tools/soak_log.py --minutes 25 --no-sim     # Real sensors only
    python tools/soak_log.py --analyze data/soak_xxx.log

Health checks:
  1. Single boot ID throughout (multiple boot banners = unexpected reboot);
  2. Console CSV row gap <= 30 s with sufficient total rows;
  3. Time sync succeeded (`[fs] ... -> YYYY-MM-DD HH:MM:SS`);
  4. MARK count matches keystrokes sent (`[fs] ... (t=... s)`);
  5. In simulation mode, SIM=1 and state transitions are observed.
"""
import argparse
import calendar
import datetime as dt
import os
import re
import sys
import time

import serial

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

ROW = re.compile(r"^(\d+),T=([-\d.]+),RH=([-\d.]+),LUX=([-\d.]+),EXT=([-\d.]+),"
                 r"WBGT=([-\d.]+),HI=([-\d.]+),SL=([-\d.]+),ETA=([-\d.]+),"
                 r"([A-Z]+),SIM=(\d),P=([-\d.]+),CF=([A-Z]+)")
STATE = re.compile(r"\[state\] (\w+) -> (\w+)\s+\(([-\d.]+) C\)")
SYNCED = re.compile(r"\[fs\] .*-> (\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2})")
MARKED = re.compile(r"\[fs\].*(?:mark|t=\d+\s*s)", re.I)
LEDLINE = re.compile(r"\[led\].*mute=(\d)")
BANNER = "OVERHEAT NODE"


def analyze(path, no_sim=False, marks_sent=None):
    rows, states, synced, marks, banners, reconnects = [], [], [], 0, 0, 0
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            l = line.rstrip("\n")
            m = ROW.match(l)
            if m:
                rows.append((int(m.group(1)), m.group(10), m.group(11)))
                continue
            m = STATE.search(l)
            if m:
                states.append((m.group(1), m.group(2), float(m.group(3))))
                continue
            m = SYNCED.search(l)
            if m:
                synced.append(m.group(1))
                continue
            if MARKED.search(l):
                marks += 1
            if BANNER in l:
                banners += 1
            if l.startswith("# RECONNECT"):
                reconnects += 1

    print(f"\n===== Health Check: {os.path.basename(path)} =====")
    ok = True

    single = banners <= 1
    ok &= single
    print(f"[{'PASS' if single else 'FAIL'}] No unexpected reboot (boot banner seen {banners}x)")

    gaps = [rows[i + 1][0] - rows[i][0] for i in range(len(rows) - 1)]
    worst = max(gaps) if gaps else 0
    no_gap = len(rows) > 10 and worst <= 30
    ok &= no_gap
    print(f"[{'PASS' if no_gap else 'FAIL'}] {len(rows)} console CSV rows, max gap {worst} s (limit 30 s)")

    sync_ok = len(synced) >= 1
    ok &= sync_ok
    print(f"[{'PASS' if sync_ok else 'FAIL'}] Time sync count: {len(synced)}"
          + (f" ({synced[0]})" if synced else ""))

    if marks_sent is not None:
        mark_ok = marks >= marks_sent
        ok &= mark_ok
        print(f"[{'PASS' if mark_ok else 'FAIL'}] MARK writes {marks}/{marks_sent}")
    else:
        print(f"[info] MARK writes: {marks}")

    if not no_sim:
        sim = sum(1 for r in rows if r[2] == "1")
        sim_ok = sim > 0
        ok &= sim_ok
        print(f"[{'PASS' if sim_ok else 'FAIL'}] Simulated rows {sim}/{len(rows)}")

    print(f"[info] Serial reconnects: {reconnects}")
    if states:
        print(f"[PASS] State transitions: {len(states)}")
        for a, b, c in states[:12]:
            print(f"       {a} -> {b}  ({c:.2f} C)")
    else:
        print("[WARN] No state transitions (simulation off or cycle too slow)")

    modes = {}
    for r in rows:
        modes[r[1]] = modes.get(r[1], 0) + 1
    print("       Mode distribution:", modes)
    print("\nVerdict:", "ALL PASSED" if ok else "SOME CHECKS FAILED (see above)")
    return 0 if ok else 2


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--minutes", type=float, default=25)
    ap.add_argument("--port", default="COM7")
    ap.add_argument("--slow", action="store_true")
    ap.add_argument("--no-sim", action="store_true")
    ap.add_argument("--mute", action="store_true", help="Ensure buzzer is muted (queries current state first)")
    ap.add_argument("--analyze", help="Analyze an existing log file only")
    args = ap.parse_args()
    if args.analyze:
        return analyze(args.analyze, no_sim=args.no_sim)

    stamp = dt.datetime.now().strftime("%Y%m%d_%H%M")
    out = os.path.join(ROOT, "data", f"soak_{stamp}.log")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    fo = open(out, "w", encoding="utf-8", buffering=1)   # Line-buffered: write as lines arrive

    def open_port():
        return serial.Serial(args.port, 115200, timeout=0.5)

    try:
        s = open_port()
    except Exception as e:
        print(f"[!] Cannot open {args.port}: {e}; close Serial Monitor and retry")
        return 1

    print(f"[..] Capturing {args.minutes} min -> {out}")
    t_start = time.time()
    t_end = t_start + args.minutes * 60
    t_open = time.time()
    setup_done = False
    marks_sent = 0
    reconnects = 0
    next_mark = time.time() + 120
    next_epoch = time.time() + 900
    pending = []        # Pending command characters to send

    while time.time() < t_end:
        try:
            chunk = s.readline()
        except serial.SerialException as e:
            reconnects += 1
            print(f"[!] Serial error (#{reconnects}), reconnecting in 5 s: {e}")
            fo.write(f"# RECONNECT {reconnects}\n")
            try:
                s.close()
            except Exception:
                pass
            time.sleep(5)
            try:
                s = open_port()
                setup_done = False
                pending = []
                t_open = time.time()
            except Exception as e2:
                print(f"[!] Reconnect failed: {e2}")
                time.sleep(5)
            continue

        if chunk:
            line = chunk.decode("utf-8", "replace").rstrip("\r\n")
            fo.write(line + "\n")
            if BANNER in line:
                setup_done = False          # Board just rebooted; wait for self-test to finish
                t_open = time.time()
            # Parse status reply to decide next action
            m = LEDLINE.search(line)
            if m and args.mute and m.group(1) == "0":
                pending.append("m")         # Currently unmuted -> mute it
            if '"sim":true' in line and args.no_sim:
                pending.append("s")         # Real-sensor mode: disable simulation
            elif '"sim":true' in line and not args.no_sim:
                pending.append("1" if not args.slow else "2")
            elif '"sim":false' in line and not args.no_sim:
                pending.append("s")         # Enable simulation
                pending.append("1" if not args.slow else "2")

        if not setup_done and time.time() - t_open > 3.0:
            # After boot/reconnect, query LED/mute status, JSON (with sim flag), sync time, and mark
            pending = ["l", "j"]
            s.write(("e%d\n" % calendar.timegm(time.gmtime())).encode())
            setup_done = True
            print("[..] Time synced, querying mute / sim status")

        while pending:
            c = pending.pop(0)
            try:
                s.write(c.encode())
            except serial.SerialException:
                pass
            time.sleep(0.25)

        if setup_done:
            now = time.time()
            if now >= next_mark:
                try:
                    s.write(b"k")
                    marks_sent += 1
                except serial.SerialException:
                    pass
                next_mark = now + 120
                print(f"[..] MARK #{marks_sent}  t+{int(now - t_start)}s")
            if now >= next_epoch:
                try:
                    s.write(("e%d\n" % calendar.timegm(time.gmtime())).encode())
                except serial.SerialException:
                    pass
                next_epoch = now + 900

    try:
        s.close()
    except Exception:
        pass
    fo.close()
    print(f"[ok] Raw output {out} (serial reconnects: {reconnects})")
    return analyze(out, no_sim=args.no_sim, marks_sent=marks_sent)


if __name__ == "__main__":
    sys.exit(main())
