# ADR-004: Python at design time, in a separate process

**Status:** accepted (v1.3, 2026-11-21). Replaces the earlier plan of a persistent Python
worker with one process per job.

## Decision

- Studio never embeds CPython. Each job runs as a separate process:
  `python -m signallab.worker <describe|train> <job.json> <result.json>`, with the bundled
  `python/` folder on `PYTHONPATH`. A job takes a few seconds (importing scikit-learn), which
  is acceptable for training. A crash or hang cannot take Studio down; Studio applies a timeout.
- Data goes through JSON files: feature matrix, labels, feature names, block parameters. The
  result holds the model and Python's own predictions on the training data, so Studio can
  compare them with the C++ engine (the "Python = C++" check).
- **Interpreter:**
  - Studio looks for one in this order: Studio's setting, `SIGNALLAB_PYTHON`, the repository's
    `.venv`, then `py -3` / `python` on PATH.
  - **Set up Python** creates a venv under `Documents\SignalLab\python` and installs the
    locked requirements. The user starts it, because it downloads packages.
- **Without Python:**
  - Studio, the examples and the shipped models work unchanged.
  - Only training and describing Python blocks are disabled, with a message.

## Consequences

No GIL, ABI or DLL conflicts with Qt; Python versions can change independently of Studio.
