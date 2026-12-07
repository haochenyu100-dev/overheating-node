"""Capture DS18B20 step response (natural cooling in hot water) to CSV for fitting time constant tau."""
import serial, time, csv, os

DURATION_S = 1500   # 25 min
OUT_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data')
os.makedirs(OUT_DIR, exist_ok=True)
path = os.path.join(OUT_DIR, 'step_response_%s.csv' % time.strftime('%Y%m%d_%H%M'))

s = serial.Serial('COM7', 115200, timeout=1)
s.setDTR(False)
s.setRTS(False)

f = open(path, 'w', newline='', encoding='utf-8')
w = csv.writer(f)
w.writerow(['wall_iso', 't_s', 'T_air', 'RH', 'LUX', 'EXT', 'WBGT', 'HI', 'SL', 'ETA', 'MODE'])

t0 = time.time()
n = 0
while time.time() - t0 < DURATION_S:
    line = s.readline().decode('utf-8', 'replace').strip()
    if ',EXT=' not in line:
        continue
    parts = line.split(',')
    ts = parts[0]
    w.writerow([time.strftime('%Y-%m-%d %H:%M:%S')] + parts)
    f.flush()
    n += 1

f.close()
s.close()
print('saved', path, 'rows', n)
