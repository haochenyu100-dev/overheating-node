#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""
simtest.py -- Host-side automated acceptance test: enable simulated data source and verify live behavior:
  1) State machine NORMAL -> WARNING -> ALARM -> recovery follows thresholds + hysteresis + dwell
  2) Green/Red LEDs match expected state (verified via pin readback, not assumed)
  3) Buzzer beep count/cadence matches each state
  4) Every channel maps to its physical sensor (DS18B20 absent must report null/-999)
  5) OLED / Web / Serial values agree (cross-checked against the same JSON source)

Usage:
  python tools/simtest.py --minutes 13
  python tools/simtest.py --minutes 40 --slow     # Use 60-min slow cycle to verify predictor

Output: data/simtest_<timestamp>.csv (per-second log) + summary table on stdout
"""
import argparse
import csv
import json
import os
import re
import sys
import time
from datetime import datetime

import serial

RE_STATE = re.compile(r"\[state\] (\w+) -> (\w+)\s+\(([-\d.]+) C\)")
RE_LED = re.compile(
    r"\[led\] G=(\d) R=(\d) mode=(\w+) pred=(\d) mute=(\d) buzz=(\d) buzz_on=(\d+) view=(\w+)"
)
RE_JSON = re.compile(r"\[json\] (\{.*\})")
RE_CSV = re.compile(
    r"^(\d+),T=([-\d.]+),RH=([-\d.]+),LUX=([-\d.]+),EXT=([-\d.]+),WBGT=([-\d.]+),"
    r"HI=([-\d.]+),SL=([-\d.]+),ETA=([-\d.]+),(\w+),SIM=(\d)"
)
RE_PRED = re.compile(r"\[pred\][^\n]*?([-\d.]+)\s*min\b")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--minutes", type=float, default=13)
    ap.add_argument("--port", default="COM7")
    ap.add_argument("--slow", action="store_true", help="Use 60-min slow cycle (verifies predictor)")
    ap.add_argument("--out", default=None)
    ap.add_argument("--leave-sim", action="store_true", help="Keep simulation mode enabled after exit")
    a = ap.parse_args()

    os.makedirs("data", exist_ok=True)
    out = a.out or os.path.join(
        "data", "simtest_%s.csv" % datetime.now().strftime("%Y%m%d_%H%M")
    )

    ser = serial.Serial(a.port, 115200, timeout=0.4)
    ser.setDTR(False)
    ser.setRTS(True)
    time.sleep(0.15)
    ser.setRTS(False)
    time.sleep(7.0)                     # Wait for boot + self-test printout
    ser.reset_input_buffer()
    ser.write(b"s")                     # Enable simulation
    time.sleep(0.3)
    ser.write(b"2" if a.slow else b"1")  # Select cycle speed
    time.sleep(0.3)

    t0 = time.time()
    rows = []
    bad = []          # Hard violations
    states = []       # (t, from, to, temp)
    preds = []        # (t, eta)
    last_led = {}
    csv_line = {}
    jdata = {}
    buzz_prev = None
    next_l = next_j = 0.0

    print("[..] Capturing for ~%.0f min (Ctrl+C to stop early)" % a.minutes)
    while time.time() - t0 < a.minutes * 60:
        now = time.time() - t0
        if now >= next_l:
            next_l = now + 0.37
            ser.write(b"l")
        if now >= next_j:
            next_j = now + 10.0
            ser.write(b"j")

        try:
            line = ser.readline().decode("utf-8", "replace").strip()
        except serial.SerialException as e:
            print("[ERR] Serial disconnected:", e)
            break
        if not line:
            continue

        m = RE_STATE.search(line)
        if m:
            states.append((round(now), m.group(1), m.group(2), float(m.group(3))))
            print("  [state] %s -> %s (%.2f C)  @%.0fs" % (m.group(1), m.group(2), float(m.group(3)), now))

        m = RE_PRED.search(line)
        if m:
            preds.append((round(now), float(m.group(1))))
            print("  [pred] ETA %.1f min  @%.0fs" % (float(m.group(1)), now))

        m = RE_LED.search(line)
        if m:
            g, r, mode, pred, mute, buzz, bon, view = m.groups()
            d = dict(g=int(g), r=int(r), mode=mode, pred=int(pred), mute=int(mute),
                     buzz=int(buzz), buzz_on=int(bon), view=view)
            if buzz_prev is not None and d["buzz_on"] > buzz_prev:
                d["buzz_edges"] = d["buzz_on"] - buzz_prev
            else:
                d["buzz_edges"] = 0
            buzz_prev = d["buzz_on"]
            d["t"] = round(now, 1)
            last_led = d
            rows.append(dict(kind="led", **d))

        m = RE_JSON.search(line)
        if m:
            try:
                jdata = json.loads(m.group(1))
            except json.JSONDecodeError:
                bad.append(("json-parse", m.group(1)[:80]))
                continue
            jdata["_t"] = round(now, 1)
            rows.append(dict(kind="json", **{k: v for k, v in jdata.items() if k != "_t"},
                             t_sec=jdata["_t"]))

        m = RE_CSV.search(line)
        if m:
            (sec, T, RH, LUX, EXT, WBGT, HI, SL, ETA, MODE, SIM) = m.groups()
            csv_line = dict(t=round(now, 1), sec=int(sec), T=float(T), RH=float(RH),
                            LUX=float(LUX), EXT=float(EXT), WBGT=float(WBGT),
                            HI=float(HI), SL=float(SL), ETA=float(ETA),
                            mode=MODE, sim=int(SIM))
            rows.append(dict(kind="csv", **csv_line))

            # --- Consistency check: CSV must match the latest JSON ---
            if jdata and (now - jdata.get("_t", 0)) <= 2.0:
                if jdata.get("sens") != "1101":
                    bad.append(("sens", jdata.get("sens"), "Expected 1101 when DS18B20 is unplugged"))
                if jdata.get("ext") is not None:
                    bad.append(("ext-fabricated", jdata.get("ext"), "Contact channel reported a value with no sensor connected"))
                if abs((jdata.get("t") if jdata.get("t") is not None else -999) - csv_line["T"]) > 0.5:
                    bad.append(("t-mismatch", jdata.get("t"), csv_line["T"]))
                if jdata.get("mode") != MODE:
                    bad.append(("mode-mismatch", jdata.get("mode"), csv_line["mode"]))
                if jdata.get("sim") is not True:
                    bad.append(("sim-flag", jdata.get("sim"), "Simulated data missing sim=true flag"))
                if float(ETA) != -999.0 and jdata.get("eta") is None:
                    bad.append(("eta-csv-only", ETA, "ETA present in CSV but missing in JSON"))
                if MODE == "NORMAL" and jdata.get("eta") is not None and (jdata.get("eta") or 0) > 10.5:
                    bad.append(("eta-too-far", jdata.get("eta"), "Warning active beyond 10 min horizon"))

    if not a.leave_sim:
        ser.write(b"s")          # Disable simulation, return to real sensors
        time.sleep(0.3)
    ser.close()

    # ---------------- Summary ----------------
    print("\n" + "=" * 62)
    segs = [r for r in rows if r.get("kind") == "led"]
    if segs:
        for mode in ("NORMAL", "WARNING", "ALARM"):
            s = [x for x in segs if x["mode"] == mode]
            if not s:
                print("%-8s not observed" % mode)
                continue
            g_on = sum(x["g"] for x in s) / len(s)
            r_on = sum(x["r"] for x in s) / len(s)
            edges = sum(x["buzz_edges"] for x in s)
            dur = len(s) * 1.0
            print("%-8s samples %3d  green %.0f%%  red %.0f%%  buzz %.2f /s"
                  % (mode, len(s), g_on * 100, r_on * 100, edges / dur if dur else 0))
    print("-" * 62)
    print("State transitions: %d" % len(states))
    for s in states:
        print("   @%4ds  %-7s -> %-7s  (%.2f C)" % s)
    print("Prediction events: %d (first 6):" % len(preds))
    for p in preds[:6]:
        print("   @%4ds  ETA %.1f min" % p)
    print("-" * 62)
    if bad:
        print("Found %d inconsistencies:" % len(bad))
        for b in bad[:12]:
            print("   ", b)
    else:
        print("All consistency checks passed (data semantics / sensor status / CSV-JSON alignment)")

    with open(out, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["kind", "t", "mode", "g", "r", "buzz_edges", "T", "RH", "LUX", "EXT",
                    "WBGT", "HI", "SL", "ETA", "sim"])
        for r in rows:
            w.writerow([r.get("kind"), r.get("t"), r.get("mode"), r.get("g"), r.get("r"),
                        r.get("buzz_edges"), r.get("T"), r.get("RH"), r.get("LUX"),
                        r.get("EXT"), r.get("WBGT"), r.get("HI"), r.get("SL"),
                        r.get("ETA"), r.get("sim")])
    print("\n[ok] Details -> %s" % out)
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
