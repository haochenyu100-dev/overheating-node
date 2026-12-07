#!/usr/bin/env python3
"""System architecture diagram (for report and presentation slides).

    python tools/plot_architecture.py

Draws the **as-implemented** four-layer architecture (not an aspirational diagram):
Sensors -> Edge Computing -> Local Closed Loop (OLED/LEDs/Buzzer/Logging) -> Cloud Bypass.
All numbers on the diagram (thresholds, periods, topic names) come from firmware macros and must stay in sync.
"""
import os

import matplotlib
matplotlib.use("Agg")
import matplotlib.patches as mpatches
import matplotlib.pyplot as plt
from matplotlib.patches import FancyArrowPatch

plt.rcParams["font.sans-serif"] = ["Microsoft YaHei", "SimHei", "DejaVu Sans"]
plt.rcParams["axes.unicode_minus"] = False

OUT = "docs/report/figures/sys_architecture.png"


def box(ax, x, y, w, h, title, lines, face, edge, title_size=10, line_size=8):
    ax.add_patch(mpatches.FancyBboxPatch(
        (x, y), w, h, boxstyle="round,pad=0.012,rounding_size=0.03",
        fc=face, ec=edge, lw=1.4, zorder=2))
    ax.text(x + w / 2, y + h - 0.035, title, ha="center", va="top",
            fontsize=title_size, color="#f0f6fc", weight="bold", zorder=3)
    for i, ln in enumerate(lines):
        ax.text(x + 0.012, y + h - 0.085 - i * 0.042, ln, ha="left", va="top",
                fontsize=line_size, color="#c9d5e1", zorder=3)


def arrow(ax, p1, p2, color="#4cc2ff", style="-|>", lw=1.6, ls="-"):
    ax.add_patch(FancyArrowPatch(p1, p2, arrowstyle=style, mutation_scale=13,
                                 color=color, lw=lw, linestyle=ls, zorder=1,
                                 shrinkA=2, shrinkB=2))


def main() -> None:
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    fig, ax = plt.subplots(figsize=(11.5, 6.2))
    ax.set_xlim(0, 1)
    ax.set_ylim(0, 1)
    ax.axis("off")
    fig.patch.set_facecolor("#0b0f14")
    ax.set_facecolor("#0b0f14")

    # --- Layer 1: Sensing ---------------------------------------------------
    box(ax, 0.02, 0.62, 0.235, 0.24, "Sensing · I2C / 1-Wire",
        ["AHT20   Temp/RH   0x38", "BH1750  Light     0x23",
         "BMP280  Pressure  0x77", "DS18B20 Contact   G6"],
        "#12202e", "#2b6fa8")

    # --- Layer 2: Edge Computing --------------------------------------------
    box(ax, 0.30, 0.47, 0.245, 0.39, "Edge Compute · 1 s Tick (On-Board)",
        ["Metrics: WBGT / HI / Dew / Comfort",
         "Predict: 10-min OLS slope window",
         "         -> ETA to cross 27 °C",
         "FSM: NORMAL/WARNING/ALARM/FAIL",
         "     + hysteresis + 3 s dwell",
         "WDT: 20 s watchdog, fed in loops"],
        "#16202b", "#3f8f5f")

    # --- Layer 3: Local Closed Loop -----------------------------------------
    box(ax, 0.60, 0.47, 0.375, 0.39, "Local Closed Loop · Offline-Ready (Edge-First)",
        ["OLED 3-page carousel: AIR / COMFORT / HEAT STRESS",
         "Red LED G15 (warn/alarm) · Green LED G16 (status)",
         "Buzzer G7: cont. ALARM / short WARN / 2x FAIL",
         "Button G17: short press switches page & locks 30 s",
         "LittleFS: 5 s CSV row, <=30 s loss on power cut",
         "LAN Dashboard http://192.168.4.1 + PWA"],
        "#1b1626", "#8b5cf6")

    # --- Layer 4: Cloud Bypass ----------------------------------------------
    box(ax, 0.60, 0.10, 0.375, 0.28, "Cloud Bypass · Every 5 s (Optional)",
        ["WiFi AP+STA -> broker.emqx.io:1883",
         "Topic overheat/<ID>/state, LWT lwt=offline",
         "Payload = same JSON as Web UI (single source)",
         "Subscribers: CSV logger / Cloud Dash / Mobile PWA"],
        "#101a24", "#d29922")

    # --- Bottom: Experiments & Evidence -------------------------------------
    box(ax, 0.02, 0.10, 0.535, 0.28, "Experiments & Evidence (Traceable to Raw Data)",
        ["E1 Step fit tau=38.9 min (R²=0.9977)  E2 Replay 9.7-13 min lead",
         "E4 25 min soak: 0 reboots, max gap 2 s  E5 Fault inject -> FAIL",
         "E6 Cloud uplink: 0.0000 °C diff across all 3 endpoints",
         "Evidence: docs/report/data/*.csv + script-generated plots"],
        "#141a12", "#4c8f5a")

    # --- Arrows -------------------------------------------------------------
    arrow(ax, (0.257, 0.74), (0.298, 0.74))
    arrow(ax, (0.547, 0.74), (0.598, 0.74))
    arrow(ax, (0.787, 0.465), (0.787, 0.395), color="#d29922", ls="--")
    ax.text(0.797, 0.415, "Bypass: offline-safe", fontsize=7.5, color="#d29922", va="center")

    ax.text(0.02, 0.945, "Overheat Warning Node · Edge Intelligence + Cloud Bypass (As-Implemented)",
            fontsize=13, color="#f0f6fc", weight="bold")
    ax.text(0.02, 0.905, "Implemented: multi-index / trend prediction / fail-safe / LAN dashboard / cloud uplink    Not built: multi-node mesh / cloud TSDB",
            fontsize=8, color="#8b98a5")

    fig.tight_layout()
    fig.savefig(OUT, dpi=200, facecolor=fig.get_facecolor(), bbox_inches="tight")
    print(f"[ok] {OUT}")


if __name__ == "__main__":
    main()
