"""Mute the buzzer, then continue appending step-response readings to the same CSV."""
import serial, time, csv, os, glob

DURATION_S = 1380   # Capture for another 23 min
OUT_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data')
files = sorted(glob.glob(os.path.join(OUT_DIR, 'step_response_*.csv')))
path = files[-1]
print('append to', path)

s = serial.Serial('COM7', 115200, timeout=1)
s.setDTR(False)
s.setRTS(False)
time.sleep(0.2)
s.write(b'm')
time.sleep(0.5)
while s.in_waiting:
    line = s.readline().decode('utf-8', 'replace').strip()
    if 'buzz' in line:
        print('ACK:', line)

f = open(path, 'a', newline='', encoding='utf-8')
w = csv.writer(f)
t0 = time.time()
n = 0
while time.time() - t0 < DURATION_S:
    line = s.readline().decode('utf-8', 'replace').strip()
    if ',EXT=' not in line:
        continue
    w.writerow([time.strftime('%Y-%m-%d %H:%M:%S')] + line.split(','))
    f.flush()
    n += 1

f.close()
s.close()
print('appended rows', n)
