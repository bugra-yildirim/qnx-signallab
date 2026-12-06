"""Project P1: condition of a hydraulic test rig (UCI #447, Helwig, Pignanelli and Schütze 2015),
docs/PROJECTS.md.

1. Writes examples/hydraulic.slpipe.json: 11 sensors read cycle by cycle (source.rows, one line
   = one 60 s load cycle), time-domain features of each (features.time), merged into one
   vector of 55 features, and one ONNX classifier per component.
2. Runs the pipeline without the classifiers in signallab-runtime (SignalLab's C++ engine) over
   all 2205 cycles and records the feature vectors.
3. Trains per component (cooler, valve, pump leakage, accumulator) a gradient-boosting
   classifier and an LDA (the method of the original paper). Held-out data are whole blocks
   of 50 consecutive cycles (every block whose index ends in 2, 5 or 8: 30 % of the cycles,
   spread over the whole test): the rig repeats each condition for a median of 10 cycles, so a
   random split would put near-identical neighbours in train and test (random split: accumulator
   97.9 %; blocks: 79 %, docs/ALGORITHM_ANALYSIS.md). The model with the better 5-fold
   cross-validation over training blocks is exported as ONNX for the pipeline. Both are
   reported on the held-out blocks.
4. Runs the full pipeline in signallab-runtime and scores the classifiers' labels on the
   held-out 30 %; checks them against ONNX Runtime.
5. Writes docs/projects/hydraulic.json (the numbers Studio's selftest reproduces).

    .venv\\Scripts\\python python\\tools\\project_hydraulic.py   (data: get_project_data.py hydraulic)
"""

from __future__ import annotations

import base64
import json
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
from sl_paths import data_dir  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
DATA = data_dir() / "hydraulic"  # Documents\SignalLab\data as Studio sees it, or $SIGNALLAB_DATA
RUNTIME = ROOT / "build" / "windows-release" / "signallab-runtime.exe"
BLOCK = 50              # cycles per held-out block
TEST_BLOCKS = [2, 5, 8]  # block index mod 10: 30 % of the cycles, spread over the test
# file (in the data folder), sample rate
SENSORS = [("PS1", "PS1_10hz.txt", 10), ("PS2", "PS2_10hz.txt", 10), ("PS3", "PS3_10hz.txt", 10), ("EPS1", "EPS1_10hz.txt", 10),
           ("FS1", "FS1.txt", 10), ("FS2", "FS2.txt", 10), ("TS1", "TS1.txt", 1), ("VS1", "VS1.txt", 1), ("CE", "CE.txt", 1),
           ("CP", "CP.txt", 1), ("SE", "SE.txt", 1)]
TARGETS = [("cooler", 0), ("valve", 1), ("pump", 2), ("accumulator", 3)]  # columns of profile.txt


def pipeline(with_models: bool) -> dict:
    blocks = []
    for name, file, fs in SENSORS:
        blocks.append({"id": name.lower(), "type": "source.rows",
                       "params": {"path": f"hydraulic/{file}", "fs": float(fs), "frame_interval_s": 60.0}})
        blocks.append({"id": name.lower() + "_t", "type": "features.time", "inputs": {"in": name.lower() + ".out"}})
    prev = None
    for k, (name, _, _) in enumerate(SENSORS):
        if k == 0:
            continue
        a = prev or SENSORS[0][0].lower() + "_t.out"
        mid = "features" if k == len(SENSORS) - 1 else f"m{k}"
        blocks.append({"id": mid, "type": "features.merge", "inputs": {"a": a, "b": name.lower() + "_t.out"},
                       "params": {"prefix_a": SENSORS[0][0] + "_" if k == 1 else "", "prefix_b": name + "_"}})
        prev = mid + ".out"
    if with_models:
        for t, _ in TARGETS:
            blocks.append({"id": t, "type": "ml.onnx", "inputs": {"in": "features.out"}, "params": {"onnx": {"name": f"hydraulic_{t}.onnx"}}})
    return {"format": "signallab.pipeline/1", "name": "hydraulic",
            "description": "Condition of a hydraulic test rig (UCI, Helwig et al. 2015): 11 sensors per 60 s load cycle, "
                           "time-domain features, and one classifier (ONNX) per component, LDA or gradient boosting chosen by cross-validation on the training blocks: cooler, valve, "
                           "pump leakage, accumulator. One step = one cycle. Data: python/tools/get_project_data.py hydraulic",
            "blocks": blocks}


def run(pipe: dict, records: dict[str, str], tmp: Path, models: bool = False) -> dict:
    p = json.loads(json.dumps(pipe))
    for b in p["blocks"]:
        if b["type"] == "source.rows":
            b["params"]["path"] = str(DATA / Path(b["params"]["path"]).name)
        if b["type"] == "ml.onnx":
            b["params"]["onnx"]["data"] = base64.b64encode((ROOT / "examples" / "models" / b["params"]["onnx"]["name"]).read_bytes()).decode()
    for ref, name in records.items():
        p["blocks"].append({"id": "rec_" + name, "type": "output.recorder", "inputs": {"in": ref}, "params": {"path": name + ".csv"}})
    pp = tmp / "p.json"
    pp.write_text(json.dumps(p))
    out = tmp / ("out_models" if models else "out")
    subprocess.run([str(RUNTIME), "run", str(pp), "--out", str(out)], check=True, capture_output=True)
    return {name: np.genfromtxt(out / f"{name}.csv", delimiter=",", names=True) for name in records.values()}


def main() -> int:
    from sklearn.discriminant_analysis import LinearDiscriminantAnalysis
    from sklearn.ensemble import GradientBoostingClassifier
    from sklearn.model_selection import GroupKFold, cross_val_score
    from skl2onnx import to_onnx
    import onnxruntime as ort

    (ROOT / "examples" / "hydraulic.slpipe.json").write_text(json.dumps(pipeline(True), indent=1) + "\n")
    profile = np.loadtxt(DATA / "profile.txt")
    n = len(profile)
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        rec = run(pipeline(False), {"features.out": "features"}, tmp)["features"]
        names = [c for c in rec.dtype.names if c != "step"]
        X = np.stack([rec[c] for c in names], axis=1).astype(np.float32)
        assert len(X) == n, f"{len(X)} feature rows for {n} cycles"
        print(f"features: {X.shape[1]} per cycle, {n} cycles (C++ engine)")
        idx = np.arange(n)
        # one split for all targets: held-out blocks of BLOCK consecutive cycles
        block = idx // BLOCK
        held = np.isin(block % 10, TEST_BLOCKS)
        train, test = idx[~held], idx[held]
        res = {"cycles": int(n), "features": names, "train": int(len(train)), "test": int(len(test)),
               "protocol": f"held-out blocks of {BLOCK} consecutive cycles (block index mod 10 in {TEST_BLOCKS}); "
                           "model chosen by 5-fold cross-validation over training blocks", "targets": {}}
        out = ROOT / "examples" / "models"
        for target, col in TARGETS:
            y = profile[:, col].astype(np.int64)
            gbm = GradientBoostingClassifier(n_estimators=60, max_depth=3, learning_rate=0.1, random_state=0)
            lda = LinearDiscriminantAnalysis()
            # the model for the pipeline is chosen on the training cycles only (5-fold CV)
            cv = {name: float(np.mean(cross_val_score(m, X[train], y[train], cv=GroupKFold(5), groups=block[train])))
                  for name, m in (("gbm", gbm), ("lda", lda))}
            chosen = max(cv, key=lambda k: (cv[k], k == "gbm"))
            gbm.fit(X[train], y[train])
            lda.fit(X[train], y[train])
            model = gbm if chosen == "gbm" else lda
            onx = to_onnx(model, X[:1], options={id(model): {"zipmap": False}}, target_opset={"": 17, "ai.onnx.ml": 3})
            onx.doc_string = f"{target} state of the hydraulic test rig from 55 time-domain features of 11 sensors ({chosen.upper()}; labels: " +                              ", ".join(str(int(c)) for c in model.classes_) + ")"
            (out / f"hydraulic_{target}.onnx").write_bytes(onx.SerializeToString())
            res["targets"][target] = {"classes": [int(c) for c in model.classes_], "model": chosen, "cv_accuracy": cv,
                                      "gbm_accuracy": float(np.mean(gbm.predict(X[test]) == y[test])),
                                      "lda_accuracy": float(np.mean(lda.predict(X[test]) == y[test]))}
        # the classifiers in the C++ pipeline, every cycle
        recs = run(pipeline(True), {f"{tg}.value": tg for tg, _ in TARGETS}, tmp, models=True)
        for target, col in TARGETS:
            y = profile[:, col].astype(np.int64)
            pred = recs[target]["value"].astype(np.int64)
            s = ort.InferenceSession(str(out / f"hydraulic_{target}.onnx"))
            ref = s.run(None, {s.get_inputs()[0].name: X})[0].astype(np.int64)
            classes = res["targets"][target]["classes"]
            cm = [[int(np.sum((y[test] == a) & (pred[test] == b))) for b in classes] for a in classes]
            r = res["targets"][target]
            r.update({"accuracy": float(np.mean(pred[test] == y[test])), "confusion": cm,
                      "cpp_equals_onnxruntime": bool(np.array_equal(pred, ref)), "test_errors": int(np.sum(pred[test] != y[test]))})
            print(f"{target:12s} {r['model'].upper()} (chosen by CV) {r['accuracy'] * 100:6.2f} % ({r['test_errors']} errors in {len(test)})   "
                  f"GBM {r['gbm_accuracy'] * 100:6.2f} %  LDA {r['lda_accuracy'] * 100:6.2f} %   C++ = ONNX Runtime: {r['cpp_equals_onnxruntime']}")
        res["test_cycles"] = [int(i) for i in sorted(test)]
    dst = ROOT / "docs" / "projects"
    dst.mkdir(parents=True, exist_ok=True)
    (dst / "hydraulic.json").write_text(json.dumps(res, indent=1) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
