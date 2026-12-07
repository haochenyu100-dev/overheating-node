"""Fit natural cooling curve of hot water to obtain the first-order thermal time constant tau.

Model: T(t) = T_inf + (T0 - T_inf) * exp(-t / tau)
Method: 2D grid search over (tau, T_inf); for any given pair, amplitude A has a closed-form least-squares
        solution, so no nonlinear optimizer is needed.
"""
import csv, glob, os, sys
import numpy as np

f = sorted(glob.glob(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data', 'step_response_*.csv')))[-1]
print('file:', os.path.basename(f))

ts, temps, states = [], [], []
with open(f, encoding='utf-8') as fh:
    r = csv.reader(fh)
    next(r)
    for row in r:
        try:
            t = float(row[5].split('=')[1])          # EXT=
        except Exception:
            continue
        if not (-50 < t < 150):
            continue
        ts.append(row[0])
        temps.append(t)
        states.append(row[-1])

if len(temps) < 60:
    print('Too few samples:', len(temps)); sys.exit(1)

# Convert wall-clock timestamps to relative seconds; firmware millis resets on reboot, so wall clock is more reliable
from datetime import datetime
t0 = datetime.strptime(ts[0], '%Y-%m-%d %H:%M:%S')
x = np.array([(datetime.strptime(s, '%Y-%m-%d %H:%M:%S') - t0).total_seconds() for s in ts])
y = np.array(temps)

print('Samples: %d pts, span %.1f min, temp %.2f -> %.2f C' % (len(y), x[-1] / 60, y[0], y[-1]))

# Use pre-immersion probe readings (in ambient room air) as T_inf rather than fitting it freely:
# 3-parameter fitting over ~1.3 tau is ill-conditioned because T_inf and tau trade off against each other.
i_step = int(np.argmax(y > 45)) if (y > 45).any() else int(np.argmax(y))
t_amb_meas = float(np.median(y[max(0, i_step - 30):i_step])) if i_step > 0 else float(np.min(y))

# Fit only from the hot-water immersion peak onward; pre-step room-temp samples would pull T0 down
i0 = int(np.argmax(y))
x = x[i0:] - x[i0]
y = y[i0:]
print('Step start %s, peak %.2f C, fitting %d pts' % (ts[i0], y[0], len(y)))
print('Pre-immersion ambient reading %.2f C (used as T_inf)' % t_amb_meas)

# Grid search
taus = np.linspace(60, 7200, 1200)          # 1 min .. 2 h
inf_g = np.linspace(10, 35, 250)            # Ambient temperature grid
best = None
for t_inf in inf_g:
    e = np.exp(-x[None, :] / taus[:, None])          # (ntau, n)
    num = (e * (y - t_inf)).sum(axis=1)
    den = (e * e).sum(axis=1)
    A = num / den                                    # (ntau,)
    pred = t_inf + A[:, None] * e
    sse = ((pred - y) ** 2).sum(axis=1)              # (ntau,)
    i = int(np.argmin(sse))
    if best is None or sse[i] < best[0]:
        best = (sse[i], taus[i], t_inf, A[i])

# Primary result: fix T_inf to measured room temperature and fit only tau (physically interpretable and well-conditioned)
t_inf = t_amb_meas
e = np.exp(-x[None, :] / taus[:, None])
A = (e * (y - t_inf)).sum(axis=1) / (e * e).sum(axis=1)
sse_fixed = ((t_inf + A[:, None] * e - y) ** 2).sum(axis=1)
i = int(np.argmin(sse_fixed))
tau = taus[i]
A = A[i]
sse = sse_fixed[i]
yhat = t_inf + A * np.exp(-x / tau)
r2 = 1 - sse / ((y - y.mean()) ** 2).sum()
rmse = float(np.sqrt(sse / len(y)))

print()
print('Fit result (T_inf = measured ambient %.2f C, 1-param tau)' % t_inf)
print('  T0     (initial temp)  = %.2f C' % (t_inf + A))
print('  tau    (time constant) = %.1f s = %.2f min' % (tau, tau / 60))
print('  R^2              = %.4f' % r2)
print('  RMSE             = %.3f C' % rmse)
print()
print('i.e.: delta-T halves every %.1f min (half-life)' % (tau * np.log(2) / 60))
print('      90%% heat exchange completes in %.0f min' % (2.3 * tau / 60))

if best is not None:
    b_sse, b_tau, b_inf, b_A = best
    print()
    print('Ref: 3-param free fit tau=%.1f min, T_inf=%.1f C (T_inf hit grid bound=%s)'
          % (b_tau / 60, b_inf, 'yes' if b_inf > inf_g[-1] - 1e-6 else 'no'))

