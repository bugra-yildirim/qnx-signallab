"""WP3 / WP4 of docs/process/ALGORITHM_ANALYSIS_PLAN.md: cost of every block, allocations in the loop.

Writes small pipelines (generator or table source + the block under test), runs
`signallab-bench pipeline` on each, and the FFT comparison at several sizes. On QNX the same
pipelines run with the QNX build of signallab-bench (copy the work folder to the target).

    .venv\\Scripts\\python -I scripts\\analysis\\wp3_bench.py [--bench PATH] [--work DIR] [--write-only]
"""
from __future__ import annotations

import argparse
import base64
import json
import subprocess
import tempfile
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
FS = 3200


def gen(n: int) -> dict:
    return {"id": "src", "type": "source.generator",
            "params": {"fs": FS, "frame_size": n, "tone_freqs_hz": [41.7, 83.4], "tone_amps": [1.0, 0.3],
                       "noise_std": 0.05, "impulse_rate_hz": 147.0, "impulse_amp": 0.6, "resonance_hz": 1200,
                       "decay_ms": 2, "seed": 7, "duration_s": 100000}}


def table(work: Path, name: str, cols: int, rows: int = 4000) -> dict:
    rng = np.random.default_rng(cols)
    x = rng.normal(size=(rows, cols))
    p = work / f"{name}.csv"
    p.write_text(",".join(f"f{i}" for i in range(cols)) + "\n" + "\n".join(",".join(f"{v:.6g}" for v in r) for r in x))
    # relative: the bench runs in the work folder (also on QNX)
    return {"id": "src", "type": "source.table", "params": {"path": p.name, "frame_interval_s": 1.0}}


def onnx_block(name: str, inp: str) -> dict:
    data = base64.b64encode((ROOT / "examples" / "models" / f"{name}.onnx").read_bytes()).decode()
    return {"id": "m", "type": "ml.onnx", "params": {"onnx": {"name": f"{name}.onnx", "data": data}}, "inputs": {"in": inp}}


def cases(work: Path) -> list[tuple[str, list, int]]:
    out = []
    for n in (256, 1024, 4096, 16384):
        s = gen(n)
        out += [
            (f"butterworth_bp4_{n}", [s, {"id": "b", "type": "filter.butterworth",
                                         "params": {"kind": "bandpass", "order": 4, "cutoff_hz": 800, "cutoff_high_hz": 1500},
                                         "inputs": {"in": "src.out"}}], 0),
            (f"fir_129_{n}", [s, {"id": "b", "type": "filter.fir", "params": {"kind": "lowpass", "taps": 129, "cutoff_hz": 500},
                                  "inputs": {"in": "src.out"}}], 0),
            (f"spectrum_{n}", [s, {"id": "b", "type": "analysis.spectrum", "inputs": {"in": "src.out"}}], 0),
            (f"envelope_{n}", [s, {"id": "b", "type": "analysis.envelope", "inputs": {"in": "src.out"}}], 0),
            (f"time_{n}", [s, {"id": "b", "type": "features.time", "inputs": {"in": "src.out"}}], 0),
        ]
    s = gen(1024)
    spec = {"id": "sp", "type": "analysis.spectrum", "inputs": {"in": "src.out"}}
    tf = {"id": "tf", "type": "features.time", "inputs": {"in": "src.out"}}
    out += [
        ("band_1024", [s, spec, {"id": "b", "type": "features.band", "inputs": {"in": "sp.out"}}], 0),
        ("order_1024", [s, spec, {"id": "rpm", "type": "source.constant", "params": {"value": 2500}},
                        {"id": "b", "type": "features.order", "params": {"orders": [1, 2, 3.52]},
                         "inputs": {"spectrum": "sp.out", "rpm": "rpm.out"}}], 0),
        ("zscore", [s, tf, {"id": "b", "type": "detect.zscore", "inputs": {"in": "tf.out"}}], 50),
        ("mahalanobis_5", [s, tf, {"id": "b", "type": "detect.mahalanobis", "inputs": {"in": "tf.out"}}], 50),
        ("ewma", [s, tf, {"id": "b", "type": "detect.ewma", "inputs": {"in": "tf.out"}}], 50),
        ("cusum", [s, tf, {"id": "b", "type": "detect.cusum", "inputs": {"in": "tf.out"}}], 50),
        ("limit", [s, tf, {"id": "b", "type": "detect.limit", "params": {"feature": "rms"}, "inputs": {"in": "tf.out"}}], 50),
        ("rul_window120", [s, tf, {"id": "b", "type": "prognosis.rul",
                                   "params": {"feature": "rms", "failure_threshold": 10, "window_s": 120},
                                   "inputs": {"in": "tf.out"}}], 50),
        ("onnx_cnn_512", [gen(512), onnx_block("fan_fault_cnn", "src.out")], 0),
        ("onnx_autoencoder_8", [table(work, "t8", 8), onnx_block("fan_autoencoder", "src.out")], 0),
        ("onnx_lstm_30x14", [table(work, "t14", 14),
                             {"id": "w", "type": "features.window", "params": {"length": 30}, "inputs": {"in": "src.out"}},
                             onnx_block("cmapss_rul_lstm", "w.out")], 0),
        ("onnx_hydraulic_trees_55", [table(work, "t55", 55), onnx_block("hydraulic_pump", "src.out")], 0),
    ]
    return out


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--bench", default=str(ROOT / "build" / "windows-release" / "signallab-bench.exe"))
    ap.add_argument("--work", default=str(Path(tempfile.gettempdir()) / "signallab_wp3"))
    ap.add_argument("--write-only", action="store_true", help="only write the pipelines (for the QNX run)")
    a = ap.parse_args()
    work = Path(a.work)
    work.mkdir(parents=True, exist_ok=True)
    cs = cases(work)
    manifest = []
    for name, blocks, fit in cs:
        p = work / f"{name}.slpipe.json"
        p.write_text(json.dumps({"format": "signallab.pipeline/1", "name": name, "blocks": blocks}))
        manifest.append({"name": name, "file": p.name, "fit": fit})
    (work / "manifest.json").write_text(json.dumps(manifest, indent=1))
    if a.write_only:
        return
    res = {"fft": [], "blocks": {}}
    for n in (256, 1024, 4096, 16384):
        r = subprocess.run([a.bench, "fft", str(n), "3000"], capture_output=True, text=True, check=True)
        res["fft"].append(json.loads(r.stdout))
        print("fft", r.stdout.strip())
    for m in manifest:
        args = [a.bench, "pipeline", str(work / m["file"]), "--steps", "3000"]
        if m["fit"]:
            args += ["--fit", str(m["fit"])]
        r = subprocess.run(args, capture_output=True, text=True, cwd=work)
        if r.returncode != 0:
            print(m["name"], "ERROR", r.stderr.strip())
            continue
        j = json.loads(r.stdout)
        res["blocks"][m["name"]] = j
        target = [b for b in j["blocks"] if b["id"] in ("b", "m")][0]
        print(f"{m['name']:28s} mean {target['mean_us']:8.2f} us  p99 {target['p99_us']:8.2f}  max {target['max_us']:8.2f}"
              f"  allocs/step {j['allocs_per_step_mean']:.1f}")
    (work / "wp3_results.json").write_text(json.dumps(res, indent=1))


if __name__ == "__main__":
    main()
