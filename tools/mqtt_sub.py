#!/usr/bin/env python3
"""Subscribe to uplink MQTT messages from the device, print summaries, and save to CSV.

Two purposes:
  1) Integration check: verify OLED / Web UI / Cloud report identical values from the same JSON payload.
  2) Evidence capture: save raw cloud-received messages as CSV for E6 cloud uplink analysis in the report.

    python tools/mqtt_sub.py --minutes 10 --tag room

Output: data/cloud_<tag>_<YYYYmmdd_HHMM>.csv, header row followed by one row every 5 s.
"""
import argparse
import csv
import json
import os
import sys
import time
from datetime import datetime

import paho.mqtt.client as mqtt

BROKER = "broker.emqx.io"
PORT = 1883
TOPIC = "overheat/+/state"

COLS = ["wall", "up_s", "t", "rh", "lux", "ext", "wbgt", "hi", "dew",
        "p", "cf", "cfz", "eta", "sl", "mode", "fail", "sent"]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--minutes", type=float, default=10.0, help="Subscription duration (minutes)")
    ap.add_argument("--tag", default="room", help="Tag in output filename")
    ap.add_argument("--broker", default=BROKER)
    args = ap.parse_args()

    os.makedirs("data", exist_ok=True)
    out = os.path.join("data", f"cloud_{args.tag}_{datetime.now():%Y%m%d_%H%M}.csv")
    fh = open(out, "w", newline="", encoding="utf-8")
    wr = csv.DictWriter(fh, fieldnames=COLS)
    wr.writeheader()
    fh.flush()

    seen = {"n": 0}

    def on_connect(c, u, flags, rc):
        print(f"[mqtt] connected rc={rc}", flush=True)
        c.subscribe(TOPIC, qos=0)

    def on_message(c, u, msg):
        try:
            d = json.loads(msg.payload.decode("utf-8", "replace"))
        except Exception as e:                      # Surface malformed payloads instead of silently dropping them
            print(f"[warn] bad payload: {e}", flush=True)
            return
        row = {"wall": datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
               "up_s": d.get("up"), "t": d.get("t"), "rh": d.get("rh"),
               "lux": d.get("lux"), "ext": d.get("ext"), "wbgt": d.get("wbgt"),
               "hi": d.get("hi"), "dew": d.get("dew"), "p": d.get("p"),
               "cf": d.get("cf"), "cfz": d.get("cfz"), "eta": d.get("eta"),
               "sl": d.get("sl"), "mode": d.get("mode"),
               "fail": d.get("fail"), "sent": d.get("sent")}
        wr.writerow(row)
        fh.flush()
        seen["n"] += 1
        if seen["n"] % 6 == 1:                      # Print one line every 30 s to avoid flooding the terminal
            print(f"[{row['wall']}] t={row['t']} rh={row['rh']} mode={row['mode']} "
                  f"sens={d.get('sens')} mqtt={d.get('mqtt')} sent={row['sent']}", flush=True)

    cli = mqtt.Client(client_id=f"overheat-sub-{os.getpid()}")
    cli.on_connect = on_connect
    cli.on_message = on_message
    cli.connect(args.broker, PORT, 30)
    cli.loop_start()

    t0 = time.time()
    try:
        while time.time() - t0 < args.minutes * 60:
            time.sleep(1)
    except KeyboardInterrupt:
        print("\n[stop] Interrupted by user")
    finally:
        cli.loop_stop()
        cli.disconnect()
        fh.close()

    print(f"[ok] {seen['n']} messages -> {out}")
    return 0 if seen["n"] else 1


if __name__ == "__main__":
    sys.exit(main())
