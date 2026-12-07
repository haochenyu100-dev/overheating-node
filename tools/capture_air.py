"""Capture ambient air data (AHT20 + BH1750) to CSV for E3 experimental analysis.

Usage:
    python tools/capture_air.py --minutes 10 --tag baseline

Output: data/air_<tag>_<YYYYmmdd_HHMM>.csv
Columns: wall_iso, t_s, T_air, RH, LUX, EXT, WBGT, HI, SL, ETA, MODE
(-999 indicates no data on that channel, the firmware's placeholder value)
"""
import argparse
import csv
import os
import time

import serial

ap = argparse.ArgumentParser()
ap.add_argument('--minutes', type=float, default=10.0)
ap.add_argument('--tag', default='baseline')
ap.add_argument('--port', default='COM7')
ap.add_argument('--baud', type=int, default=115200)
args = ap.parse_args()

OUT_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data')
os.makedirs(OUT_DIR, exist_ok=True)
path = os.path.join(OUT_DIR, 'air_%s_%s.csv' % (args.tag, time.strftime('%Y%m%d_%H%M')))

s = serial.Serial(args.port, args.baud, timeout=1)
s.setDTR(False)
s.setRTS(False)

f = open(path, 'w', newline='', encoding='utf-8')
w = csv.writer(f)
w.writerow(['wall_iso', 't_s', 'T_air', 'RH', 'LUX', 'EXT', 'WBGT', 'HI', 'SL', 'ETA', 'MODE'])

t0 = time.time()
n = 0
try:
    while time.time() - t0 < args.minutes * 60:
        line = s.readline().decode('utf-8', 'replace').strip()
        if ',EXT=' not in line:
            continue
        parts = line.split(',')
        w.writerow([time.strftime('%Y-%m-%d %H:%M:%S')] + parts)
        f.flush()
        n += 1
except KeyboardInterrupt:
    pass
finally:
    f.close()
    s.close()
    print(f'[ok] {n} rows -> {os.path.normpath(path)}')
