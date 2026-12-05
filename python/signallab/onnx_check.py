"""ONNX models at design time (docs/adr/008-onnx.md): ONNX Runtime is the reference that
SignalLab's C++ interpreter is checked against. Nothing here runs on the target.

onnx job:   {"model": "<path to .onnx>", "X": [[...], ...]}   (each row: the model's input, flattened)
    result: {"ok": true, "outputs": [[...], ...], "inputs_info": [...], "outputs_info": [...],
             "producer": "...", "opsets": {...}, "onnxruntime": "1.32.0"}
"""

from __future__ import annotations

import numpy as np


def _shape(value_info) -> list:
    dims = []
    for d in value_info.type.tensor_type.shape.dim:
        dims.append(d.dim_value if d.HasField("dim_value") else (d.dim_param or "?"))
    return dims


def run(job: dict) -> dict:
    import onnx
    import onnxruntime as ort

    path = job["model"]
    model = onnx.load(path)
    sess = ort.InferenceSession(path, providers=["CPUExecutionProvider"])
    inp = sess.get_inputs()[0]
    shape = [d if isinstance(d, int) and d > 0 else 1 for d in inp.shape]
    X = np.asarray(job.get("X") or [], dtype=np.float32)
    outputs = []
    for row in X:
        res = sess.run(None, {inp.name: row.reshape(shape)})
        flat: list[float] = []
        for r in res:
            flat.extend(np.asarray(r, dtype=np.float64).ravel().tolist())
        outputs.append(flat)
    initializers = {i.name for i in model.graph.initializer}
    return {
        "ok": True,
        "outputs": outputs,
        "inputs_info": [{"name": i.name, "shape": _shape(i)} for i in model.graph.input if i.name not in initializers],
        "outputs_info": [{"name": o.name, "shape": _shape(o)} for o in model.graph.output],
        "producer": f"{model.producer_name} {model.producer_version}".strip(),
        "opsets": {(o.domain or "ai.onnx"): o.version for o in model.opset_import},
        "onnxruntime": ort.__version__,
    }
