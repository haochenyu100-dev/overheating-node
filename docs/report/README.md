# Report & Defense Materials

This directory contains materials **ready to be cited directly in the lab report**: an independent record for each experiment (objective / setup / procedure / results / limitations), reproducible figures, raw data snapshots, and an evidence ledger.

Daily development progress, wiring tables, and troubleshooting logs are in [`../STATUS.md`](../STATUS.md) and are not duplicated here.

## Directory Structure

```
docs/report/
├── README.md                  <- This file
├── evidence.md                <- Evidence ledger + data authenticity statement + defense Q&A
├── E1-step-response.md        <- Experiment 1: Hot-water step response to calibrate τ
├── E2-predictor-replay.md     <- Experiment 2: Offline predictor replay & defect fixes
├── E4-stability.md            <- Experiment 4: 25 min unattended real-world soak test (stability/data quality)
├── E5-failsafe.md             <- Experiment 5: Fail-safe (what happens when the sensor is unplugged)
├── E6-cloud-uplink.md         <- Experiment 6: MQTT cloud uplink + 3-endpoint consistency check
├── data/
│   ├── E1_step_response.csv         <- Raw data snapshot (CSVs in data/ are gitignored; tracked here)
│   ├── E6_cloud_iot_20261104.csv    <- 34 raw MQTT messages received from cloud
│   └── E6_device_iot_20261104.csv   <- Device local CSV over the same time window (for comparison)
└── figures/
    ├── manifest.md            <- Figure manifest (dimensions/size/generator script/commit hash)
    ├── step_response_fit.png
    ├── replay_prediction.png
    ├── E6_cloud_uplink.png
    └── sys_architecture.png   <- Four-layer architecture diagram (tools/plot_architecture.py)
```

## Regenerate All Figures in One Command

```bash
python tools/make_report_assets.py
```

This runs `tools/plot_step.py` and `tools/replay_predictor.py` (the single source of truth for figures), copies the outputs into `figures/`, updates `manifest.md`, and syncs the raw data snapshots.
**Figures are generated solely by scripts and never edited by hand**, ensuring text numbers and plots always match.

## Reproducing Individual Experiments

| Experiment | Command |
|---|---|
| E1 Calibration | `tools/capture_step.py --port COM7 --minutes 25` → `tools/fit_step.py` → `tools/plot_step.py` |
| E2 Replay | `python tools/replay_predictor.py` (no hardware required) |
| E4 Soak Test | `python tools/soak_log.py --minutes 25 --no-sim --mute` (board connected) |
| E5 Fail-Safe | Send `z` via serial to inject fault; enters `FAIL` after 30 s; send `z` again to recover |
| E6 Cloud Uplink | Capture `tools/capture_air.py` + `tools/mqtt_sub.py` in same window → `tools/compare_cloud.py` → `tools/plot_iot.py` |
| Cloud Dashboard (Demo) | `python tools/cloud_dash.py --port 8080` → open `http://127.0.0.1:8080` |

## Writing Conventions

- Every experiment includes a **Limitations** section; proactively stating limitations during a defense is stronger than having them pointed out.
- Cite commit hashes alongside numbers (e.g., `ae2ddd1`) so every claim in the report traces back to an exact code revision.
- Rules for labeling simulated data are in Section 1 of [`evidence.md`](evidence.md).
