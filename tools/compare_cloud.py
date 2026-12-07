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
    ap.add_argument("cloud", help="cloud_*.csv（可用通配符）")
    ap.add_argument("dev", nargs="?", default=None, help="air_*.csv；不填则自动找同名时间戳")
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
            print("[warn] 找不到对应的设备 CSV，请手动指定第二个参数")
            return 2
        dev_path = cands[-1]
    dev = load_kv(dev_path)

    shared = sorted(set(cloud) & set(dev))
    if not shared:
        print(f"[fail] 没有对齐上的秒：cloud={len(cloud)} dev={len(dev)}")
        return 1

    fields = [("t", "T"), ("rh", "RH"), ("p", "P")]
    worst = {c: 0.0 for c, _ in fields}
    for s in shared:
        for ck, dk in fields:
            a, b = num(cloud[s], ck), num(dev[s], dk)
            if a is None or b is None:
                continue
            worst[ck] = max(worst[ck], abs(a - b))

    print(f"cloud 文件 : {cp[-1]}")
    print(f"device 文件: {dev_path}")
    print(f"对齐秒数   : {len(shared)}（cloud {len(cloud)} 行 / device {len(dev)} 行）")
    for ck, _ in fields:
        unit = {"t": "°C", "rh": "%", "p": "hPa"}[ck]
        print(f"  {ck:3s} 最大偏差 {worst[ck]:.4f} {unit}")
    ok = all(v < 0.15 for v in worst.values())   # 0.15: JSON keeps 2 decimals, CSV keeps 1; rounding diff is acceptable
    print("[ok] 三端一致（同一份 JSON，偏差仅来自字符串格式化）" if ok else "[warn] 存在偏差，检查是否同一次运行")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
