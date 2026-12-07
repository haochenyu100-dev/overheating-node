"""Regenerate report assets in one command: run both plotting scripts and copy figures and data snapshots into docs/report/.

Usage (from project root):
    python tools/make_report_assets.py

Steps:
  1. Run tools/plot_step.py and tools/replay_predictor.py in sequence (single source of truth for figures;
     do not recompute here so figures and report numbers stay consistent).
  2. Copy generated PNGs from data/ to docs/report/figures/.
  3. Copy raw CSV snapshots to docs/report/data/ (data/*.csv is gitignored, so the report keeps
     tracked copies in the repo).
  4. Write docs/report/figures/manifest.md with filenames, sizes, generator scripts, and current commit.
"""

from __future__ import annotations

import shutil
import subprocess
import sys
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FIG_DIR = ROOT / "docs" / "report" / "figures"
DATA_DIR = ROOT / "docs" / "report" / "data"

SCRIPTS = [
    ("tools/plot_step.py", "data/step_response_fit.png"),
    ("tools/replay_predictor.py", "data/replay_prediction.png"),
]

# Raw data snapshots: source file -> name in report
CSV_SNAPSHOTS = [
    ("data/step_response_20261023_2306.csv", "E1_step_response.csv"),
]


def run(script: str) -> bool:
    print(f"[run] {script}")
    r = subprocess.run(
        [sys.executable, script],
        cwd=ROOT,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    out = (r.stdout or "") + (r.stderr or "")
    for line in out.splitlines():
        if line.strip().startswith(("[ok]", "[real]", "[fit]", "[warn]")):
            print("      " + line.strip())
    if r.returncode != 0:
        print(f"[error] {script} exited with code {r.returncode}")
        for line in out.splitlines()[-6:]:
            print("      " + line.strip())
        return False
    return True


def git_commit() -> str:
    try:
        r = subprocess.run(
            ["git", "rev-parse", "--short", "HEAD"],
            cwd=ROOT,
            capture_output=True,
            text=True,
        )
        return r.stdout.strip() or "unknown"
    except OSError:
        return "unknown"


def main() -> int:
    FIG_DIR.mkdir(parents=True, exist_ok=True)
    DATA_DIR.mkdir(parents=True, exist_ok=True)

    ok = True
    for script, _ in SCRIPTS:
        ok &= run(script)

    lines = [
        "# Figure Manifest",
        "",
        f"Generated: {datetime.now().astimezone().strftime('%Y-%m-%d %H:%M %Z')}  ",
        f"Commit: `{git_commit()}`  ",
        "Regenerate: `python tools/make_report_assets.py` (overwrites this directory)",
        "",
        "| File | Pixels | Size | Generator Script |",
        "|---|---|---|---|",
    ]
    for script, rel in SCRIPTS:
        src = ROOT / rel
        if not src.exists():
            lines.append(f"| `{Path(rel).name}` | missing | - | `{script}` |")
            ok = False
            continue
        dst = FIG_DIR / Path(rel).name
        shutil.copy2(src, dst)
        size_kb = dst.stat().st_size / 1024
        lines.append(f"| `{dst.name}` | see file | {size_kb:.0f} KB | `{script}` |")

    snap_lines = ["", "## Raw Data Snapshots", "", "| Report File | Source | Rows |", "|---|---|---|"]
    for src_rel, name in CSV_SNAPSHOTS:
        src = ROOT / src_rel
        if not src.exists():
            snap_lines.append(f"| `{name}` | `{src_rel}` (missing) | - |")
            ok = False
            continue
        dst = DATA_DIR / name
        shutil.copy2(src, dst)
        n = sum(1 for _ in open(dst, encoding="utf-8")) - 1
        snap_lines.append(f"| `docs/report/data/{name}` | `{src_rel}` | {n} |")

    (FIG_DIR / "manifest.md").write_text(
        "\n".join(lines + snap_lines) + "\n", encoding="utf-8"
    )
    print(f"[ok] docs/report/figures/manifest.md ({'all succeeded' if ok else 'some failed'})")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
