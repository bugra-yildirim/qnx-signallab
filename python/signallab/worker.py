"""Design-time jobs for Studio, one process per job (docs/adr/004-python-worker.md).

    python -m signallab.worker describe job.json result.json
    python -m signallab.worker train job.json result.json
    python -m signallab.worker onnx job.json result.json

describe job: {"code": "...", "name": "x.slblock.py"}
    result: {"ok": true, "block": {id, title, task, description, category, params, doc}}
train job:    {"code", "name", "params": {...}, "X": [[...]], "names": [...], "y": [...], "classes": [...]}
    result: {"ok": true, "model": {...}, "python_out": [[...]], "frames": n, "check": {...}}
onnx job:     {"model": "<path>", "X": [[...]]}  -> ONNX Runtime's outputs (signallab.onnx_check)
On error: {"ok": false, "error": "...", "trace": "..."}.
"""

from __future__ import annotations

import inspect
import json
import sys
import traceback

import numpy as np

from .blocks import describe, instantiate, load_block
from .export import to_model


def _select(X, names, wanted: str):
    names = list(names)
    if not wanted or not wanted.strip():
        return X, names
    cols, sel = [], []
    for w in [s.strip() for s in wanted.split(",") if s.strip()]:
        if w not in names:
            raise ValueError(f"the block's input has no feature '{w}' (it has: {', '.join(names)})")
        cols.append(names.index(w))
        sel.append(w)
    return X[:, cols], sel


def train(job: dict) -> dict:
    cls = load_block(job["code"], job.get("name", "block.slblock.py"))
    meta = describe(cls)
    obj = instantiate(cls, job.get("params") or {})
    X = np.asarray(job["X"], dtype=float)
    if X.ndim != 2 or len(X) < 2:
        raise ValueError("training needs at least 2 frames of features")
    X, names = _select(X, job["names"], getattr(obj, "features", ""))
    y = job.get("y")
    classes = job.get("classes")
    if meta["task"] == "classify" and not y:
        raise ValueError("a classifier needs labelled frames")
    kwargs = {}
    sig = inspect.signature(obj.fit)
    if "y" in sig.parameters:
        kwargs["y"] = np.asarray(y) if y is not None else None
    if "classes" in sig.parameters:
        kwargs["classes"] = classes
    est = obj.fit(X, names, **kwargs)
    model, reference = to_model(est, names, meta["task"], classes)
    if classes and set(model.classes) == {str(c) for c in classes} and model.classes != [str(c) for c in classes]:
        # Outputs in the order Studio gave the classes (healthy first), not the library's
        # sorted order, so `value` = 0 means the first class.
        perm = [model.classes.index(str(c)) for c in classes]
        P = np.zeros((len(perm), len(perm)))
        for i, j in enumerate(perm):
            P[i, j] = 1.0
        model.affine(P, np.zeros(len(perm)))
        model.classes = [str(c) for c in classes]
        model.outputs = list(model.classes)
        library = reference
        reference = lambda Z: library(Z)[:, perm]  # noqa: E731
    model.trained = {"frames": int(len(X)), "source": job.get("source", "")}
    doc = model.to_json()
    py_out = reference(X)
    ours = model.predict(X)
    diff = float(np.max(np.abs(py_out - ours))) if py_out.shape == ours.shape else float("inf")
    return {"ok": True, "model": doc, "python_out": py_out.tolist(), "frames": int(len(X)),
            "check": {"numpy_vs_library_max_abs": diff}}


def main(argv: list[str]) -> int:
    if len(argv) != 4 or argv[1] not in ("describe", "train", "onnx"):
        print(__doc__, file=sys.stderr)
        return 2
    _, cmd, job_path, out_path = argv
    try:
        with open(job_path, encoding="utf-8") as f:
            job = json.load(f)
        if cmd == "describe":
            result = {"ok": True, "block": describe(load_block(job["code"], job.get("name", "block.slblock.py")))}
        elif cmd == "onnx":
            from . import onnx_check

            result = onnx_check.run(job)
        else:
            result = train(job)
    except Exception as e:  # noqa: BLE001 - every error goes back to Studio
        result = {"ok": False, "error": f"{type(e).__name__}: {e}", "trace": traceback.format_exc(limit=6)}
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(result, f)
    return 0 if result.get("ok") else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
