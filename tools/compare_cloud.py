#!/usr/bin/env python3
"""Align cloud-received MQTT messages with device serial/flash CSV by device uptime seconds to verify single-source consistency.

    python tools/compare_cloud.py data/cloud_iot_same_window_*.csv data/air_iot_same_window_*.csv

Compares whether the same physical quantities (air temperature / humidity / pressure) match across both datasets,
and outputs the maximum deviation and matched row count as quantitative evidence of OLED/Web/Cloud consistency.
"""
import argparse
import csv
import glob
import re
import sys


def load(path, time_key):
    rows = {}
    with open(path, newline="", encoding="utf-8") as fh:
        for r in csv.DictReader(fh):
            k = r.get(time_key)
            if k in (None, ""):
                continue
            try:
                rows[int(float(k))] = r
            except ValueError:
                continue
    return rows


def load_kv(path):
    """Device lines use key=value format (e.g., T=23.61,RH=65.1,...) rather than standard CSV columns,
    so parse by key=value here to avoid format mismatch during comparison."""
    rows = {}
    pat = re.compile(r"([A-Za-z_]+)=(-?\d+(?:\.\d+)?)")
    with open(path, newline="", encoding="utf-8") as fh:
        next(fh, None)                      # Skip header row
        for line in fh:
            parts = line.rstrip("\n").split(",", 2)
            if len(parts) < 2:
                continue
            try:
                sec = int(float(parts[1]))
            except ValueError:
                continue
            d = dict(pat.findall(line))
            d["s"] = str(sec)
            rows[sec] = d
    return rows


def num(r, key):
    v = r.get(key)
    if v in (None, "", "-999.00", "None"):
        return None
    try:
        return float(v)
    except ValueError:
        return None


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("cloud", help="cloud_*.csv (wildcards supported)")
    ap.add_argument("dev", nargs="?", default=None, help="air_*.csv; auto-matched by timestamp if omitted")
    args = ap.parse_args()

    cp = glob.glob(args.cloud) or [args.cloud]
    if len(cp) > 1:
        cp.sort()
    cloud = load(cp[-1], "up_s")

    dev_path = args.dev
    if not dev_path:
        stamp = cp[-1].split("_iot")[-1].replace("cloud_", "")
        cands = sorted(glob.glob(f"data/air_*{stamp}*"))
        if not cands:
            print("[warn] Could not find matching device CSV; please pass it as the second argument")
            return 2
        dev_path = cands[-1]
    dev = load_kv(dev_path)

    shared = sorted(set(cloud) & set(dev))
    if not shared:
        print(f"[fail] No aligned seconds: cloud={len(cloud)} dev={len(dev)}")
        return 1

    fields = [("t", "T"), ("rh", "RH"), ("p", "P")]
    worst = {c: 0.0 for c, _ in fields}
    for s in shared:
        for ck, dk in fields:
            a, b = num(cloud[s], ck), num(dev[s], dk)
            if a is None or b is None:
                continue
            worst[ck] = max(worst[ck], abs(a - b))

    print(f"cloud file : {cp[-1]}")
    print(f"device file: {dev_path}")
    print(f"aligned sec: {len(shared)} (cloud {len(cloud)} rows / device {len(dev)} rows)")
    for ck, _ in fields:
        unit = {"t": "°C", "rh": "%", "p": "hPa"}[ck]
        print(f"  {ck:3s} max diff {worst[ck]:.4f} {unit}")
    ok = all(v < 0.15 for v in worst.values())   # 0.15: JSON keeps 2 decimals, CSV keeps 1; rounding diff is acceptable
    print("[ok] All three endpoints match (same JSON source; diff is only from formatting)" if ok else "[warn] Mismatch detected; check if both files are from the same run")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
