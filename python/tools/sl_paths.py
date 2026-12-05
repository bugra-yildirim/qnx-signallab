"""Where the project data lives, the same folder Studio uses.

Documents\\SignalLab\\data, with Documents as Windows knows it (also when it is redirected,
e.g. to OneDrive), or the folder in the environment variable SIGNALLAB_DATA.
"""

from __future__ import annotations

import os
import sys
from pathlib import Path


def documents() -> Path:
    """The user's Documents folder as Windows knows it (also when it is redirected)."""
    if sys.platform == "win32":
        import ctypes

        buf = ctypes.create_unicode_buffer(260)
        if ctypes.windll.shell32.SHGetFolderPathW(None, 5, None, 0, buf) == 0:  # CSIDL_PERSONAL
            return Path(buf.value)
    return Path.home() / "Documents"


def data_dir() -> Path:
    """Documents\\SignalLab\\data, or $SIGNALLAB_DATA."""
    env = os.environ.get("SIGNALLAB_DATA")
    return Path(env) if env else documents() / "SignalLab" / "data"
