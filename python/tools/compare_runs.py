"""Compare the CSV outputs of two pipeline runs (e.g. Windows vs QNX).

Usage:
    python python/tools/compare_runs.py <run_dir_a> <run_dir_b> [--rtol 1e-9] [--atol 1e-12]

For every CSV present in both directories, reports per column: exact matches, the largest
absolute difference and whether all values satisfy |a - b| <= atol + rtol * |b|.
Exit code 0 if every column is within tolerance, 1 otherwise.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

import numpy as np


def read_csv(path: Path) -> tuple[list[str], np.ndarray]:
    lines = path.read_text(encoding="utf-8").splitlines()
    header = lines[0].split(",")
    data = np.array([[float(v) for v in ln.split(",")] for ln in lines[1:] if ln], dtype=np.float64)
    return header, data.reshape(-1, len(header))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("a", type=Path)
    ap.add_argument("b", type=Path)
    ap.add_argument("--rtol", type=float, default=1e-9)
    ap.add_argument("--atol", type=float, default=1e-12)
    args = ap.parse_args()

    ok = True
    files = sorted({p.name for p in args.a.glob("*.csv")} & {p.name for p in args.b.glob("*.csv")})
    if not files:
        print("no common CSV files")
        return 1
    for name in files:
        ha, da = read_csv(args.a / name)
        hb, db = read_csv(args.b / name)
        if ha != hb or da.shape != db.shape:
            print(f"{name}: shape/header differs {da.shape} vs {db.shape}")
            ok = False
            continue
        print(f"{name}: {da.shape[0]} rows")
        for j, col in enumerate(ha):
            x, y = da[:, j], db[:, j]
            diff = np.abs(x - y)
            exact = int(np.sum(x == y))
            within = bool(np.all(diff <= args.atol + args.rtol * np.abs(y)))
            ok &= within
            print(f"  {col:<16} exact {exact:>5}/{len(x):<5} max|diff| {diff.max():.3e}  {'ok' if within else 'FAIL'}")
    print("RESULT:", "within tolerance" if ok else "OUT OF TOLERANCE")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
