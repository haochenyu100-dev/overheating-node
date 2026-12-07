"""Plot step response + first-order model fit for report and slides."""
import csv, glob, os
import numpy as np
from datetime import datetime
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt

base = os.path.dirname(os.path.abspath(__file__))
f = sorted(glob.glob(os.path.join(base, '..', 'data', 'step_response_*.csv')))[-1]

ts, y = [], []
with open(f, encoding='utf-8') as fh:
    r = csv.reader(fh); next(r)
    for row in r:
        try:
            v = float(row[5].split('=')[1])
        except Exception:
            continue
        if -50 < v < 150:
            ts.append(row[0]); y.append(v)

t0 = datetime.strptime(ts[0], '%Y-%m-%d %H:%M:%S')
x = np.array([(datetime.strptime(s, '%Y-%m-%d %H:%M:%S') - t0).total_seconds() / 60 for s in ts])
y = np.array(y)

i0 = int(np.argmax(y))
t_amb = 25.28
tau = 2334.8 / 60.0
seg = slice(i0, None)
A = (np.exp(-(x[seg] - x[i0]) / tau) * (y[seg] - t_amb)).sum() / (np.exp(-2 * (x[seg] - x[i0]) / tau)).sum()
yfit = t_amb + A * np.exp(-(x - x[i0]) / tau)

fig, ax = plt.subplots(figsize=(9, 4.2), dpi=160)
ax.plot(x, y, lw=1.6, color='#c0392b', label='DS18B20 measured')
ax.plot(x[seg], yfit[seg], lw=1.4, ls='--', color='#2c3e50',
        label='1st-order fit: $\\tau$ = %.1f min' % tau)
ax.axhline(t_amb, lw=0.8, ls=':', color='gray', label='ambient %.2f C' % t_amb)
ax.axvline(x[i0], lw=0.8, ls=':', color='#4a90d9')
ax.set_xlabel('time (min)')
ax.set_ylabel('temperature (C)')
ax.set_title('Step response: hot water cooling in a mug')
ax.legend(loc='upper right', fontsize=8)
ax.grid(alpha=0.3)
fig.tight_layout()
out = os.path.join(base, '..', 'data', 'step_response_fit.png')
fig.savefig(out)
print('saved', out)
