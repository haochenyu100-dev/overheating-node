#!/usr/bin/env python3
"""Pull all log files from the board's LittleFS and merge them into a single CSV for reporting and plotting.

Why this is needed: the board has no RTC, so log files are split by boot sequence (b0001.csv, b0002.csv, ...),
and each file's t starts from 0 seconds. Opening them directly in Excel yields fragments; merging and adding
boot index and wall-clock time columns produces a continuous time series.

Usage (connect your PC to the board's Wi-Fi AP first):

    python tools/dump_log.py                 # Pull all logs, save to data/raw/ and data/log_merged_*.csv
    python tools/dump_log.py --keep-raw      # Same as above, also keep each raw file
    python tools/dump_log.py --host 192.168.4.1

Output:
    data/log_merged_<timestamp>.csv   Merged result, columns: boot,wall,t,T,RH,...
    data/raw/bNNNN.csv                Raw per-boot files (when --keep-raw is set)

Merge rules:
  * If `wall_at_open=` in a file header is a timestamp, compute each row's wall-clock time as wall_at_open + t
    (if header says unsynced, the web UI was not opened during that boot, so leave blank rather than guessing);
  * `# MARK` lines are merged as separate `kind=MARK` rows (other columns blank) for drawing vertical markers;
  * Files are sorted by boot index, with leading columns `boot` and `wall`.
"""
import argparse
import csv
import datetime as dt
import io
import json
import os
import re
import sys
import urllib.request

DEFAULT_HOST = "192.168.4.1"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def http_get(url: str, timeout=10) -> bytes:
    with urllib.request.urlopen(url, timeout=timeout) as r:
        return r.read()


def list_logs(host: str):
    raw = http_get(f"http://{host}/logs").decode("utf-8", "replace")
    return json.loads(raw)


def fetch_log(host: str, name: str) -> str:
    return http_get(f"http://{host}/log?f={name}").decode("utf-8", "replace")


WALL_RE = re.compile(r"wall_at_open=(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2})")
SYNC_RE = re.compile(r"# WALLSYNC t=(\d+) wall=(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2})")


def parse_file(text: str):
    """Return (rows, marks, meta, wall_open, syncs).

    syncs is [(t, "YYYY-MM-DD HH:MM:SS")]: when the web UI syncs time after boot,
    the header says unsynced, so these mid-run anchors are used to reconstruct wall-clock time.
    """
    rows, marks, meta, syncs = [], [], {}, []
    wall_open = None
    for line in text.splitlines():
        line = line.strip()
        if not line:
            continue
        if line.startswith("#"):
            m = WALL_RE.search(line)
            if m:
                wall_open = m.group(1)
            ms = SYNC_RE.search(line)
            if ms:
                syncs.append((int(ms.group(1)), ms.group(2)))
            for key in ("build=", "reset=", "mac=", "boot="):
                i = line.find(key)
                if i < 0:
                    continue
                rest = line[i + len(key):]
                # build value itself contains spaces (e.g. "Oct 26 2026 17:13:50"); read until next double-space
                val = rest.split("  ")[0].strip()
                meta[key.rstrip("=")] = val
            if line.startswith("# MARK"):
                marks.append(line)
            continue
        if line.startswith("t,"):          # Column header line
            continue
        rows.append(line)
    return rows, marks, meta, wall_open, syncs


def wall_for(wall_open, t: int, syncs=None):
    """Convert boot-relative seconds to wall-clock time; prefer file header, fallback to mid-run sync anchors."""
    if wall_open:
        base = dt.datetime.strptime(wall_open, "%Y-%m-%d %H:%M:%S")
        return (base + dt.timedelta(seconds=t)).strftime("%Y-%m-%d %H:%M:%S")
    if syncs:
        # Pick the nearest anchor to this row and extrapolate linearly by second delta
        st, sval = min(syncs, key=lambda s: abs(t - s[0]))
        base = dt.datetime.strptime(sval, "%Y-%m-%d %H:%M:%S")
        return (base + dt.timedelta(seconds=t - st)).strftime("%Y-%m-%d %H:%M:%S")
    return ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default=DEFAULT_HOST)
    ap.add_argument("--keep-raw", action="store_true")
    ap.add_argument("--outdir", default=os.path.join(ROOT, "data"))
    args = ap.parse_args()

    try:
        files = list_logs(args.host)
    except Exception as e:
        print(f"[!] Cannot connect to {args.host}: {e}")
        print("    Connect your PC to the board's Wi-Fi AP first, then retry.")
        return 1
    if not files:
        print("[!] No log files found on the board")
        return 1

    files.sort(key=lambda f: f["n"])
    rawdir = os.path.join(args.outdir, "raw")
    os.makedirs(rawdir, exist_ok=True)

    stamp = dt.datetime.now().strftime("%Y%m%d_%H%M")
    out = os.path.join(args.outdir, f"log_merged_{stamp}.csv")

    total_rows = total_marks = 0
    with io.open(out, "w", newline="", encoding="utf-8") as fo:
        w = csv.writer(fo)
        w.writerow(["boot", "wall", "t", "T", "RH", "LUX", "EXT", "WBGT", "HI",
                    "SL", "ETA", "MODE", "SIM", "P", "CF", "kind"])
        for f in files:
            name = f["n"]
            try:
                text = fetch_log(args.host, name)
            except Exception as e:
                print(f"[!] Failed to fetch {name}: {e}")
                continue
            if args.keep_raw:
                with io.open(os.path.join(rawdir, name), "w", encoding="utf-8", newline="\n") as fr:
                    fr.write(text)
            rows, marks, meta, wall_open, syncs = parse_file(text)
            boot = meta.get("boot", name[1:5].lstrip("0") or "0")
            for line in rows:
                parts = line.split(",")
                t = parts[0]
                w.writerow([boot, wall_for(wall_open, int(t), syncs)] + parts + ["DATA"])
                total_rows += 1
            for line in marks:
                m = re.search(r"t=(\d+)", line)
                mt = int(m.group(1)) if m else 0
                note = line.split("note=")[-1] if "note=" in line else ""
                w.writerow([boot, wall_for(wall_open, mt, syncs), mt] + [""] * 12 + ["MARK:" + note])
                total_marks += 1
            how = "header" if wall_open else ("sync-anchor" if syncs else "none (unsynced)")
            print(f"[ok] {name}: {len(rows)} rows  wall_clock={how}")

    print(f"[done] {total_rows} rows + {total_marks} marks -> {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
