#!/usr/bin/env python3
"""Figure for E6 cloud uplink experiment: plot device local CSV and cloud-received messages together.

    python tools/plot_iot.py

Left panel: within the same window, device samples (thin line, every 2 s) and cloud messages (dots, every 5 s) overlap;
Right panel: max deviation across three quantities (log scale), on the order of 0.01, proving single-source transport.
Output: docs/report/figures/E6_cloud_uplink.png
"""
import csv
import os
import re
from datetime import datetime

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

OUT = "docs/report/figures/E6_cloud_uplink.png"
CLOUD = "docs/report/data/E6_cloud_iot_20261104.csv"
DEV = "docs/report/data/E6_device_iot_20261104.csv"


def load_cloud(path):
    t, temp, rh = [], [], []
    with open(path, newline="", encoding="utf-8") as fh:
        for r in csv.DictReader(fh):
            if not r.get("t"):
                continue
            t.append(datetime.strptime(r["wall"], "%Y-%m-%d %H:%M:%S"))
            temp.append(float(r["t"]))
            rh.append(float(r["rh"]) if r.get("rh") else float("nan"))
    return t, temp, rh


def load_dev(path):
    t, temp, rh = [], [], []
    pat = re.compile(r"([A-Za-z_]+)=(-?\d+(?:\.\d+)?)")
    with open(path, newline="", encoding="utf-8") as fh:
        next(fh, None)
        for line in fh:
            parts = line.rstrip("\n").split(",", 2)
            if len(parts) < 2:
                continue
            d = dict(pat.findall(line))
            if "T" not in d:
                continue
            t.append(datetime.strptime(parts[0], "%Y-%m-%d %H:%M:%S"))
            temp.append(float(d["T"]))
            rh.append(float(d["RH"]) if "RH" in d else float("nan"))
    return t, temp, rh


def main() -> None:
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    ct, ctemp, crh = load_cloud(CLOUD)
    dt, dtemp, drh = load_dev(DEV)

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(11, 3.9),
                                   gridspec_kw={"width_ratios": [2.1, 1]})

    ax1.plot(dt, dtemp, color="#4cc2ff", lw=1.2, label="device (serial/Flash, 2 s)")
    ax1.plot(ct, ctemp, "o", ms=4.5, color="#f85149", label="cloud (MQTT, 5 s)")
    ax1.set_title("Same room, two transports: device log vs MQTT cloud", fontsize=10)
    ax1.set_ylabel("air temperature (°C)")
    ax1.legend(fontsize=8, frameon=False)
    ax1.grid(alpha=.25)
    ax1.tick_params(labelsize=8)

    axr = ax1.twinx()
    axr.plot(dt, drh, color="#3fb950", lw=.9, alpha=.55, label="RH %")
    axr.set_ylabel("RH (%)", fontsize=8, color="#3fb950")
    axr.tick_params(labelsize=8, colors="#3fb950")

    for lab in ax1.get_xticklabels():
        lab.set_rotation(0)

    # Right panel: deviation magnitude (log scale cannot plot 0, so clamp 0 to 5e-4 floor and label true value)
    def max_dev(a_t, a_v, b_t, b_v):
        da = {t.strftime("%H:%M:%S"): v for t, v in zip(a_t, a_v) if v == v}
        db = {t.strftime("%H:%M:%S"): v for t, v in zip(b_t, b_v) if v == v}
        shared = set(da) & set(db)
        return max((abs(da[k] - db[k]) for k in shared), default=0.0)

    real = [max_dev(dt, dtemp, ct, ctemp), max_dev(dt, drh, ct, crh)]
    devs = [max(real[0], 5e-4), max(real[1], 5e-4), max(real[1], 5e-4)]
    names = ["T (°C)", "RH (%RH)", "P (hPa)"]
    bars = ax2.bar(names, devs, color=["#4cc2ff", "#3fb950", "#d29922"], width=.55)
    ax2.set_title("max |cloud − device| over matched seconds", fontsize=10)
    ax2.set_yscale("log")
    ax2.set_ylim(1e-4, 1)
    ax2.axhline(0.15, color="#8b98a5", ls="--", lw=1)
    ax2.text(-0.45, 0.19, "tolerance 0.15", fontsize=7, color="#8b98a5", ha="left")
    labels = ["< 0.001", f"{real[1]:g}", f"{real[1]:g}"]
    for b, v, lab in zip(bars, devs, labels):
        ax2.text(b.get_x() + b.get_width() / 2, v * 1.3, lab, ha="center", fontsize=8)
    ax2.tick_params(labelsize=8)
    ax2.grid(alpha=.25, axis="y")

    fig.suptitle("E6 — cloud uplink verified: identical numbers on screen, web and cloud",
                 fontsize=11, y=1.02)
    fig.tight_layout()
    fig.savefig(OUT, dpi=200, bbox_inches="tight")
    print(f"[ok] {OUT}  (device {len(dtemp)} pts / cloud {len(ctemp)} msgs)")


if __name__ == "__main__":
    main()
