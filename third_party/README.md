# Third-party code

Vendored, header-only, unmodified except pocketfft, which has a small SignalLab patch
(`pocketfft/SIGNALLAB_PATCH.md`; the SHA-256 below is the upstream file's). Each directory keeps
the upstream license file.

| Library | Version | Source | License | SHA-256 of header |
|---|---|---|---|---|
| pocketfft (C++ header-only) | commit `4d865cba24359b05b37da4e75aee24498c3b78e7` (2026-10-18, `cpp` branch) | https://github.com/mreineck/pocketfft | BSD-3-Clause (`pocketfft/LICENSE.md`) | `518a95c552aeaee352aa30122137cd9e135d23c91e2863d9272aaa758744c86d` |
| nlohmann/json | v3.12.0 (single header) | https://github.com/nlohmann/json | MIT (`nlohmann_json/LICENSE.MIT`) | `aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63` |
| GNU LGPL-3.0 and GPL-3.0 texts (`qt/`) | as published by the FSF | https://www.gnu.org/licenses/ | verbatim copying permitted | LGPL `e3a994d8…5c5f23118`, GPL `3972dc97…c9dfb36986` |
| doctest | v2.4.12 | https://github.com/doctest/doctest | MIT (`doctest/LICENSE.txt`) | `94029a7d32da24a56249658147dbd2b33ff0b9ed665295cbbaf19aafff5b0ced` |

Why these:

- **pocketfft** is the FFT used by NumPy (`numpy.fft`) and SciPy, so the C++ engine and the
  Python reference share an FFT algorithm family. Parity is still checked with tolerances,
  not assumed.
- **nlohmann/json** for experiment, pipeline, model and result files on both Windows and QNX.
- **doctest** for C++ unit and parity tests; it builds on QNX without extra dependencies.
