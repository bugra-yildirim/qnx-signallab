"""Independent Python reference for QNX SignalLab (see docs/DSP_CONTRACT.md)."""

from .dsp import CONTRACT_VERSION, FEATURE_NAMES, FrameResult, process_frame

__all__ = ["CONTRACT_VERSION", "FEATURE_NAMES", "FrameResult", "process_frame"]
