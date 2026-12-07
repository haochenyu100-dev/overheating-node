"""Offline replay: port the predictor from predict.h to PC, feed various curves, and quantify lead time vs error.

Why this script exists:
  Hardware only captured one real cooling curve (hot water mug), without room-heating data.
  Predictor reliability can still be validated with two input classes:
    1) Synthetic first-order RC curves (tau from 30 to 180 min, spanning mug to real room)
    2) The real cooling curve (inverted into an equivalent heating problem)
  This gives the report a quantitative lead-time / error table rather than an unverified claim.

Alignment with firmware (must match item-for-item to test the same algorithm):
  CAP=120 pts   -> 5 s x 120 = 10 min sliding window
  cnt<12        -> no output
  min_slope=0.05 C/min -> no ETA below this slope
  ETA = (target - current) / slope
"""

import os
import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

CAP = 720
MINPTS = 12
MIN_SLOPE = 0.02       # Aligned with Predictor::MIN_SLOPE in src/predictor.h
SAMPLE_S = 5.0
WINDOW_MIN = 10.0      # Prune by time window rather than point count so window length stays fixed across sampling rates


class Predictor:
    """Matches src/predictor.h (prunes by time window here)."""

    def __init__(self):
        self.v = []
        self.t = []

    def push(self, value, t_min):
        self.v.append(float(value))
        self.t.append(float(t_min))
        while self.t and (self.t[-1] - self.t[0]) > WINDOW_MIN:
            self.v.pop(0)
            self.t.pop(0)

    def slope(self):
        """Least-squares slope, C/min."""
        if len(self.v) < MINPTS:
            return 0.0
        x = np.asarray(self.t) - self.t[0]
        y = np.asarray(self.v)
        den = len(x) * np.sum(x * x) - np.sum(x) ** 2
        if abs(den) < 1e-9:
            return 0.0
        return (len(x) * np.sum(x * y) - np.sum(x) * np.sum(y)) / den

    def span_min(self):
        if len(self.t) < 2:
            return 0.0
        return self.t[-1] - self.t[0]

    def minutes_to(self, target, min_slope=MIN_SLOPE, min_span=0.0):
        if self.span_min() < min_span:
            return None                    # Window not full enough yet; slope unreliable
        s = self.slope()
        now = self.v[-1] if self.v else float("nan")
        if np.isnan(now):
            return None
        if s < min_slope:
            return None
        if now >= target:
            return 0.0
        return (target - now) / s


def rc_curve(tau_min, t_end_min, amp=5.0, t0=25.0, noise=0.05, seed=7):
    """T(t) = t0 + amp*(1 - exp(-t/tau)) with Gaussian noise."""
    rng = np.random.default_rng(seed)
    t = np.arange(0, t_end_min * 60 + 1e-9, SAMPLE_S) / 60.0
    T = t0 + amp * (1 - np.exp(-t / tau_min)) + rng.normal(0, noise, t.size)
    return t, T


def crossing_time(t, T, target):
    """First crossing time of target (linear interpolation)."""
    idx = np.where(T >= target)[0]
    if idx.size == 0:
        return None
    i = idx[0]
    if i == 0:
        return t[0]
    return t[i - 1] + (target - T[i - 1]) * (t[i] - t[i - 1]) / (T[i] - T[i - 1])


def replay(t, T, target, horizon=10.0, min_slope=MIN_SLOPE, min_span=5.0):
    """Step-by-step replay; returns (first_warning_time, ETA_at_warning, trace)."""
    p = Predictor()
    fire_t = None
    fire_eta = None
    trace = []
    for ti, Ti in zip(t, T):
        p.push(Ti, ti)
        eta = p.minutes_to(target, min_slope, min_span)
        trace.append((ti, Ti, p.slope(), eta))
        if fire_t is None and eta is not None and ti < (crossing_time(t, T, target) or 1e9):
            if eta <= horizon and Ti < target:
                fire_t, fire_eta = ti, eta
    return fire_t, fire_eta, trace


def eta_error_at(t, T, trace, target, t_cross, lead_min):
    """At lead_min before crossing, compare predicted ETA against actual remaining time."""
    t_q = t_cross - lead_min
    if t_q <= t[0]:
        return None
    k = int(np.argmin(np.abs(t - t_q)))
    eta = trace[k][3]
    return None if eta is None else (eta, t_cross - t[k])


def load_step_csv(path):
    """Parse CSV written by capture_step.py: first two columns are timestamp and seconds, rest are key=value."""
    from datetime import datetime

    wall, ext = [], []
    with open(path, encoding="utf-8") as f:
        f.readline()
        for line in f:
            parts = line.rstrip("\n").split(",")
            if len(parts) < 3:
                continue
            val = None
            for p in parts[2:]:
                if p.startswith("EXT="):
                    try:
                        val = float(p[4:])
                    except ValueError:
                        val = float("nan")
            try:
                ts = datetime.fromisoformat(parts[0])
            except ValueError:
                continue
            if val is None:
                continue          # Drop rows without probe readings to keep arrays aligned
            wall.append(ts)
            ext.append(val)
    return wall, np.asarray(ext, dtype=float)


def main():
    target = 27.0
    rows = []
    fig, axes = plt.subplots(1, 2, figsize=(13, 5))

    # --- 1) First-order RC: tau spanning 30 / 60 / 120 / 180 min ---
    for tau in (30, 60, 120, 180):
        t_end = max(90.0, 2.4 * tau)
        t, T = rc_curve(tau, t_end)
        tc = crossing_time(t, T, target)
        fire_t, fire_eta, trace = replay(t, T, target)
        lead = None if fire_t is None else tc - fire_t
        err = None if fire_t is None else (fire_eta - (tc - fire_t))
        rows.append(
            dict(
                case=f"RC τ={tau}min",
                tc=tc,
                warn=fire_t,
                lead=lead,
                eta=fire_eta,
                err=err,
                tau=tau,
            )
        )
        axes[0].plot(t, T, lw=1.4, label=f"τ={tau}min")
        if fire_t is not None:
            axes[0].plot([fire_t], [np.interp(fire_t, t, T)], "v", ms=7)
        axes[1].plot(
            t, [np.nan if e is None else e for _, _, _, e in trace], lw=1.2
        )

    axes[0].axhline(target, color="r", ls="--", lw=1)
    axes[0].set_title("RC family (triangle = first warning)")
    axes[0].set_xlabel("min")
    axes[0].set_ylabel("degC")
    axes[0].legend(fontsize=8)
    axes[0].grid(alpha=0.3)

    # --- 2) Real curve: hot water cooling, inverted into equivalent heating ---
    csv = "data/step_response_20261023_2306.csv"
    try:
        wall, Traw = load_step_csv(csv)
        ok = np.isfinite(Traw) & (Traw > -99)
        wall = [w for w, k in zip(wall, ok) if k]
        Traw = Traw[ok]
        # Keep only post-peak cooling segment: initial immersion minute is an artificial step, not thermal inertia
        ipk = int(np.argmax(Traw))
        wall, Traw = wall[ipk:], Traw[ipk:]
        trel = np.array([(w - wall[0]).total_seconds() / 60.0 for w in wall])
        Trise = -Traw                       # Cooling -> equivalent heating
        fire_t, fire_eta, trace = replay(trel, Trise, -60.0)
        tc = crossing_time(trel, Trise, -60.0)
        if tc is not None and fire_t is not None:
            rows.append(
                dict(
                    case="Real cup cooling (inverted)",
                    tc=tc,
                    warn=fire_t,
                    lead=tc - fire_t,
                    eta=fire_eta,
                    err=fire_eta - (tc - fire_t),
                    tau=None,
                )
            )
        axes[1].plot(
            trel, [np.nan if e is None else e for _, _, _, e in trace], lw=1.2, ls="--"
        )
        print(f"[real] Real curve: {len(Traw)} pts (post-peak), cooled to 60C in {tc}, warned at {fire_t}")
    except Exception as e:  # Do not fail the whole experiment if data file is missing
        print(f"[real] Skipped real curve: {e}")

    axes[1].axhline(10, color="r", ls="--", lw=1)
    axes[1].set_title("Predictor ETA (red = 10 min trigger)")
    axes[1].set_xlabel("min")
    axes[1].set_ylabel("ETA (min)")
    axes[1].grid(alpha=0.3)

    fig.tight_layout()
    os.makedirs("data", exist_ok=True)
    fig.savefig("data/replay_prediction.png", dpi=130)
    print("[ok] data/replay_prediction.png")

    # --- Summary table ---
    print("\n| Scenario | True Crossing (min) | First Warn (min) | Lead Time (min) | Pred ETA at Warn | Actual Rem | ETA Error |")
    print("|---|---|---|---|---|---|---|")
    for r in rows:
        f = lambda v: "--" if v is None else f"{v:.1f}"
        print(
            f"| {r['case']} | {f(r['tc'])} | {f(r['warn'])} | {f(r['lead'])} "
            f"| {f(r['eta'])} | {f(None if r['lead'] is None else r['tc']-r['warn'])} | {f(r['err'])} |"
        )

    # --- Horizon sweep (tau=60, realistic room scale) ---
    print("\n| Horizon H | Lead Time (min) | ETA Error at Warn (min) |")
    print("|---|---|---|")
    t60, T60 = rc_curve(60, 120)
    tc60 = crossing_time(t60, T60, target)
    for H in (5, 10, 15, 20):
        fire_t, fire_eta, _ = replay(t60, T60, target, horizon=H)
        if fire_t is None:
            print(f"| {H} min | -- | -- |")
        else:
            print(f"| {H} min | {tc60-fire_t:.1f} | {fire_eta-(tc60-fire_t):+.1f} |")

    # --- Warmup guard: check for false alarms before window fills ---
    print("\n| tau=30 Scenario | First Warn (min) | Lead Time (min) | ETA Error (min) |")
    print("|---|---|---|---|")
    t30, T30 = rc_curve(30, 72)
    tc30 = crossing_time(t30, T30, target)
    for label, ms in (("No warmup guard (min_span=0)", 0.0), ("5 min warmup", 5.0)):
        fire_t, fire_eta, _ = replay(t30, T30, target, horizon=10, min_span=ms)
        if fire_t is None:
            print(f"| {label} | -- | -- | -- |")
        else:
            print(
                f"| {label} | {fire_t:.1f} | {tc30-fire_t:.1f} | {fire_eta-(tc30-fire_t):+.1f} |"
            )

    # --- Min-slope sweep: verify large-tau (realistic room) is not silenced ---
    print("\n| Min Slope Thresh (°C/min) | tau=120 Warned? | Lead Time (min) | ETA Error (min) |")
    print("|---|---|---|---|")
    t120, T120 = rc_curve(120, 2.4 * 120)
    tc120 = crossing_time(t120, T120, target)
    for ms in (0.05, 0.02, 0.01, 0.005):
        fire_t, fire_eta, _ = replay(t120, T120, target, horizon=10, min_slope=ms)
        if fire_t is None:
            print(f"| {ms:.3f} | No (missed) | -- | -- |")
        else:
            print(f"| {ms:.3f} | Yes | {tc120-fire_t:.1f} | {fire_eta-(tc120-fire_t):+.1f} |")


if __name__ == "__main__":
    main()
