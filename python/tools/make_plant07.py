"""Writes the Plant 07 demo pipelines (the tutorials "Before the Breakdown" and "The Silent Sensor").

Plant 07 is a fictional plant; the data is real:
  M-01  motor bearing   NASA IMS test 2, bearing 1 (run to failure), replayed live at 20 kHz from
                        ims_m01_scenario.csv (python/tools/get_ims_data.py --scenario)
  P-01  water pump      SKAB valve1/1 (8 sensors), streamed over UDP row by row by Studio's data feed
                        (or `signallab-runtime stream --rows`); Conv-AE model examples/models/skab_convae.onnx

For each asset a completed pipeline (with its learned limits) and a starter pipeline (the
signal path only; the tutorial adds the detectors and the outputs):

    examples/plant07_m01_bearing.slpipe.json   examples/plant07_m01_start.slpipe.json
    examples/plant07_p01_pump.slpipe.json      examples/plant07_p01_start.slpipe.json

    python python/tools/make_plant07.py

Learned values (measured with this repository's runtime):
  M-01  `signallab-runtime run plant07_m01_bearing.slpipe.json --board sim --fit 290`: the 0.999
        quantile of the BPFO band energy over the 290 healthy frames (snapshots 30-59, hours 5-10)
  P-01  the 0.999 quantile of the Conv-AE score over the first 400 rows of valve1/1 (fault-free),
        as python/tools/project_skab_convae.py learns it
"""

from __future__ import annotations

import copy
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EX = ROOT / "examples"
FORMAT = "signallab.pipeline/1"

M01_QUANTILE = 0.00012941049362654374  # BPFO band energy, g^2 (290 healthy frames)
P01_QUANTILE = 0.49491247889399526     # Conv-AE score (400 fault-free rows)
SKAB_CHANNELS = ("Accelerometer1RMS, Accelerometer2RMS, Current, Pressure, Temperature, Thermocouple, Voltage, "
                 "Volume Flow RateRMS")


def m01() -> tuple[dict, dict]:
    source = [
        {"id": "rec", "type": "source.recording",
         "params": {"path": "ims_m01_scenario.csv", "column": "accel_g", "frame_size": 2048}},
        {"id": "env", "type": "analysis.envelope", "params": {"band_low_hz": 2000, "band_high_hz": 8000},
         "inputs": {"in": "rec.out"}},
        {"id": "bpfo", "type": "features.band", "params": {"bands_hz": [225, 245]}, "inputs": {"in": "env.spectrum"}},
    ]
    # latched: once raised, an alarm stays until the operator acknowledges it
    limit = {"feature": "band_225_245", "quantile": 0.999, "on_frames": 3, "off_frames": 6, "latch": True}
    full = source + [
        {"id": "warning", "type": "detect.limit",
         "params": dict(limit, factor=2.0, learned={"frames": 290, "quantile_value": M01_QUANTILE, "limit": 2.0 * M01_QUANTILE}),
         "inputs": {"in": "bpfo.out"}},
        {"id": "critical", "type": "detect.limit",
         "params": dict(limit, factor=6.0, learned={"frames": 290, "quantile_value": M01_QUANTILE, "limit": 6.0 * M01_QUANTILE}),
         "inputs": {"in": "bpfo.out"}},
        {"id": "warn_led", "type": "output.gpio",
         "params": {"pin": 22, "function": "early warning LED (yellow)", "safe_state": "on"}, "inputs": {"in": "warning.alarm"}},
        {"id": "crit_led", "type": "output.gpio",
         "params": {"pin": 17, "function": "critical LED (red)", "safe_state": "on"}, "inputs": {"in": "critical.alarm"}},
        {"id": "buzzer", "type": "output.gpio", "params": {"pin": 27, "function": "buzzer"}, "inputs": {"in": "critical.alarm"}},
        {"id": "drive", "type": "output.pwm", "params": {"normal_duty": 83.3, "protect_duty": 40, "safe_duty": 40},
         "inputs": {"in": "critical.alarm"}},
    ]
    story = ("Plant 07 / asset M-01, motor bearing. REAL RECORDED DATA: NASA IMS test 2, bearing 1, a bearing run to "
             "failure (outer race, about 164 hours at 2000 rpm). RECORDED DATA REPLAY at the recorded 20 kHz: 30 snapshots "
             "of the healthy start (hours 5-10), 20 of early damage (hours 96-99) and 20 of advanced damage (hours "
             "157-160), 72 s in all. Envelope analysis (2-8 kHz band) and the energy at the outer-race defect frequency "
             "(BPFO, about 236 Hz).")
    completed = {
        "format": FORMAT, "name": "plant07_m01_bearing",
        "description": story + " Two limits learned from the healthy start: early warning at 2x (yellow LED) and "
                       "critical at 6x (red LED, buzzer, motor drive reduced from 83.3 % to 40 %). The outputs are on the "
                       "VIRTUAL INDUSTRIAL I/O board; the recorded vibration does not change when the drive is reduced.",
        "blocks": full,
    }
    starter = {
        "format": FORMAT, "name": "plant07_m01_start",
        "description": story + " Starter of the tutorial 'Before the Breakdown': the signal path only. Add the early "
                       "warning and critical limits and the outputs (docs/tutorials).",
        "blocks": copy.deepcopy(source),
    }
    return completed, starter


def p01() -> tuple[dict, dict]:
    source = [
        {"id": "pump", "type": "source.udp_rows",
         "params": {"port": 5181, "channels": SKAB_CHANNELS, "rate": 10.0, "timeout_s": 1.0, "start_timeout_s": 120.0}},
        {"id": "win", "type": "features.window", "params": {"length": 60}, "inputs": {"in": "pump.out"}},
        {"id": "ae", "type": "ml.onnx", "params": {"onnx": {"name": "skab_convae.onnx"}}, "inputs": {"in": "win.out"}},
    ]
    full = source + [
        {"id": "advisory", "type": "detect.limit",
         "params": {"quantile": 0.999, "factor": 4.0 / 3.0, "on_frames": 5, "off_frames": 5,
                    "learned": {"frames": 400, "quantile_value": P01_QUANTILE, "limit": 4.0 / 3.0 * P01_QUANTILE}},
         "inputs": {"in": "ae.value"}},
        {"id": "link", "type": "detect.threshold", "params": {"threshold": 50, "latch": True}, "inputs": {"in": "pump.lost"}},
        {"id": "advisory_led", "type": "output.gpio",
         "params": {"pin": 22, "function": "maintenance advisory LED (yellow)", "safe_state": "on"},
         "inputs": {"in": "advisory.alarm"}},
        {"id": "fault_led", "type": "output.gpio",
         "params": {"pin": 17, "function": "data link fault LED (red)", "safe_state": "on"}, "inputs": {"in": "link.alarm"}},
        {"id": "drive", "type": "output.pwm", "params": {"normal_duty": 83.3, "protect_duty": 83.3, "safe_duty": 40},
         "inputs": {"in": "advisory.alarm"}},
    ]
    story = ("Plant 07 / asset P-01, water pump. REAL RECORDED DATA: Skoltech Anomaly Benchmark (SKAB), experiment "
             "valve1/1, 8 sensors at 1 row/s. The data feed sends one row per UDP datagram with a sequence number at "
             "10 rows/s: ACCELERATED REPLAY, 10x the recorded rate. A 1-D convolutional autoencoder (PyTorch, exported "
             "to ONNX, trained on the first 400 rows) scores the last 60 rows.")
    replay = {"table": "skab/valve1/1.csv", "speedup": 10}
    completed = {
        "format": FORMAT, "name": "plant07_p01_pump",
        "description": story + " A limit learned on the same 400 rows (4/3 x the 0.999 quantile, confirmed over 5 rows) "
                       "gives an experimental maintenance advisory (yellow LED); it does not change the pump. Bad data "
                       "(a NaN) and a silent sender are handled by the runtime, not by the model: safe state (red LED, "
                       "drive 40 %). More than 50 lost rows latch the data link fault.",
        # the sensor timeout (1 s) comes before the board watchdog (1.5 s): the runtime's rule
        # puts the outputs into the safe state; the watchdog stays for a crashed or hung runtime
        "runtime": {"safe_bad_data": 1, "watchdog_ms": 1500},
        "replay": replay,
        "blocks": full,
    }
    starter = {
        "format": FORMAT, "name": "plant07_p01_start",
        "description": story + " Starter of the tutorial 'The Silent Sensor': the data path and the model only. Add the "
                       "advisory limit, the data link check and the outputs (docs/tutorials).",
        "runtime": {"safe_bad_data": 1, "watchdog_ms": 1500},
        "replay": replay,
        "blocks": copy.deepcopy(source),
    }
    return completed, starter


def main() -> None:
    (c1, s1), (c2, s2) = m01(), p01()
    for name, p in (("plant07_m01_bearing", c1), ("plant07_m01_start", s1), ("plant07_p01_pump", c2), ("plant07_p01_start", s2)):
        path = EX / f"{name}.slpipe.json"
        path.write_text(json.dumps(p, indent=1) + "\n", encoding="utf-8", newline="\n")
        print("written", path.relative_to(ROOT))


if __name__ == "__main__":
    main()
