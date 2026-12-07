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
    box(ax, 0.02, 0.62, 0.235, 0.24, "感知层 · I2C / 1-Wire",
        ["AHT20  温湿度  0x38", "BH1750 照度   0x23",
         "BMP280 气压   0x77", "DS18B20 接触温度 G6"],
        "#12202e", "#2b6fa8")

    # --- Layer 2: Edge Computing --------------------------------------------
    box(ax, 0.30, 0.47, 0.245, 0.39, "边缘计算 · 1 s 一拍（板上完成）",
        ["指标：WBGT / HI / 露点 / 体感分级",
         "预测：10 min 滑窗最小二乘斜率",
         "        → 还有几分钟越过 27 °C",
         "状态机：NORMAL/WARNING/ALARM/FAIL",
         "        + 迟滞 + 3 s 驻留",
         "保护：看门狗 20 s，长任务边干边喂"],
        "#16202b", "#3f8f5f")

    # --- Layer 3: Local Closed Loop -----------------------------------------
    box(ax, 0.60, 0.47, 0.375, 0.39, "本地闭环 · 断网照常工作（edge-first）",
        ["OLED 三页轮播：AIR / COMFORT / HEAT STRESS",
         "红灯 G15 预警报警 · 绿灯 G16 系统状态",
         "蜂鸣器 G7：越线长鸣 / 预警短鸣 / FAIL 双短鸣",
         "按钮 G17：短按切页并锁定 30 s",
         "LittleFS：5 s 一行 CSV，掉电丢 ≤30 s",
         "局域网看板 http://192.168.4.1 + PWA"],
        "#1b1626", "#8b5cf6")

    # --- Layer 4: Cloud Bypass ----------------------------------------------
    box(ax, 0.60, 0.10, 0.375, 0.28, "云端旁路 · 每 5 s 一条（可选）",
        ["WiFi AP+STA → broker.emqx.io:1883",
         "主题 overheat/<ID>/state，遗嘱 lwt=offline",
         "报文 = 网页同一份 JSON（三端同源）",
         "订阅端：CSV 留痕 / 云端大屏 / 手机 PWA"],
        "#101a24", "#d29922")

    # --- Bottom: Experiments & Evidence -------------------------------------
    box(ax, 0.02, 0.10, 0.535, 0.28, "实验与证据（每个结论都能追到原始数据）",
        ["E1 阶跃标定 τ=38.9 min (R²=0.9977)   E2 预测回放 提前 9.7–13 min",
         "E4 25 min 跑机 0 重启 最大行间隔 2 s   E5 故障注入 → FAIL 态",
         "E6 云端上行 三端偏差 0.0000 °C",
         "证据：docs/report/data/*.csv + 图由脚本生成，不手改"],
        "#141a12", "#4c8f5a")

    # --- Arrows -------------------------------------------------------------
    arrow(ax, (0.257, 0.74), (0.298, 0.74))
    arrow(ax, (0.547, 0.74), (0.598, 0.74))
    arrow(ax, (0.787, 0.465), (0.787, 0.395), color="#d29922", ls="--")
    ax.text(0.797, 0.415, "旁路：连不上不影响本地", fontsize=7.5, color="#d29922", va="center")

    ax.text(0.02, 0.945, "过热预警节点 · 边缘智能 + 云端旁路（实现状态，非设想）",
            fontsize=13, color="#f0f6fc", weight="bold")
    ax.text(0.02, 0.905, "已实现：多指标 / 趋势预测 / 失效安全 / 局域网看板 / 云端上行　　未做：多节点组网 / 云端时序库",
            fontsize=8, color="#8b98a5")

    fig.tight_layout()
    fig.savefig(OUT, dpi=200, facecolor=fig.get_facecolor(), bbox_inches="tight")
    print(f"[ok] {OUT}")


if __name__ == "__main__":
    main()
