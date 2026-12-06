# Third-party notices

QNX SignalLab is MIT-licensed (see `LICENSE`). It uses the following third-party software.

## In the source tree (vendored, header-only; unmodified except a small pocketfft patch)

| Component | Version | License | License file |
|---|---|---|---|
| pocketfft (C++ header-only) | commit `4d865cba`, with a small SignalLab patch (caller-supplied scratch buffer, `third_party/pocketfft/SIGNALLAB_PATCH.md`) | BSD-3-Clause | `third_party/pocketfft/LICENSE.md` |
| nlohmann/json | 3.12.0 | MIT | `third_party/nlohmann_json/LICENSE.MIT` |
| doctest (tests only) | 2.4.12 | MIT | `third_party/doctest/LICENSE.txt` |

Details and checksums: `third_party/README.md`.

## In the Windows package only

**Qt 6.8.3** (Qt Core, Gui, Widgets, Network, Concurrent, Svg and their plugins), © The Qt Company Ltd and
other contributors, used under the **GNU Lesser General Public License v3** (LGPL-3.0).
SignalLab Studio links to the unmodified Qt libraries dynamically; the Qt DLLs and plugins in
the package can be replaced by any compatible Qt 6.8 build. The Qt source code is available at
https://download.qt.io/archive/qt/6.8/6.8.3/ and licensing information at
https://www.qt.io/licensing/. The license texts are in the package's `licenses/` folder
(LGPL-3.0 and the GPL-3.0 it builds on; source: `third_party/qt/`).

**Microsoft Visual C++ runtime** (`msvcp140*.dll`, `vcruntime140*.dll`, `concrt140.dll`),
redistributed app-locally under the Visual Studio redistribution terms.

## Demo data in the Windows installer

The installer (`SignalLab-<version>-setup.exe`, not the source tree) puts two excerpts of public
data sets in `examples\data`, so that the live demos work without downloading them. Their
sources and licences are in `examples\data\README.txt` (`installer/DATA_NOTICE.txt`):

- **NASA IMS bearing data**, excerpt `ims_m01_scenario.csv` (70 snapshots of bearing 1 of the 2nd
  test, unchanged values): J. Lee, H. Qiu, G. Yu, J. Lin and Rexnord Technical Services (2007),
  IMS, University of Cincinnati, "Bearing Data Set", NASA Prognostics Data Repository; a work of
  the U.S. Government. `python/tools/get_ims_data.py --scenario` writes the same file from the
  full data set.
- **Skoltech Anomaly Benchmark (SKAB)** v0.9, experiment `skab/valve1/1.csv`, unchanged:
  I. Katser, V. Kozitsin, doi:10.34740/KAGGLE/DSV/1693952, https://github.com/waico/SKAB;
  GNU General Public License v3.0, whose text is installed next to it (`skab/LICENSE.txt`).
  The data file is distributed as a separate work alongside SignalLab, which stays MIT-licensed.

## Not included

The full **NASA IMS bearing data** (used by `examples/ims_bearing.slpipe.json`): same source as
above; `python/tools/get_ims_data.py` downloads it from data.nasa.gov.

The other data sets of [docs/PROJECTS.md](docs/PROJECTS.md) are downloaded by
`python/tools/get_project_data.py` to your disk and are not distributed with SignalLab:

- **NASA C-MAPSS** (`examples/cmapss_rul.slpipe.json`): A. Saxena, K. Goebel, D. Simon,
  N. Eklund, "Damage Propagation Modeling for Aircraft Engine Run-to-Failure Simulation",
  PHM08, 2008; NASA Prognostics Data Repository; U.S. Government Works.
- **Condition Monitoring of Hydraulic Systems** (`examples/hydraulic.slpipe.json`): N. Helwig,
  E. Pignanelli, A. Schütze, UCI Machine Learning Repository, doi:10.24432/C5CW21; CC BY 4.0.
- **Skoltech Anomaly Benchmark (SKAB)** (`examples/skab_pump.slpipe.json`): I. Katser,
  V. Kozitsin, doi:10.34740/KAGGLE/DSV/1693952; GPL-3.0 (the whole set is used from disk; one
  experiment is in the installer, above).

The example ONNX models in `examples/models/` were trained by SignalLab's tools: `cmapss_*` on
C-MAPSS (U.S. Government Works), `hydraulic_*` on the UCI data (CC BY 4.0, attribution above),
`fan_*` on SignalLab's simulator, and `skab_convae.onnx` (the P-01 demo's autoencoder) on the first
400 rows of SKAB experiment valve1/1 (`python/tools/project_skab_convae.py`). As it is derived from
SKAB data, `skab_convae.onnx` is distributed under the GPL-3.0 with the SKAB attribution above, as a
separate work alongside the MIT-licensed SignalLab.

The QNX® Software Development Platform 8.0, the QNX target image and QNX tools are **not**
part of this repository or the package. Building the QNX programs and the target VM requires
your own QNX SDP 8.0 (a free non-commercial license is available from QNX). The package's QNX
programs (`qnx-x86_64`: signallab-runtime, -vboard, -ctl, -load) are built with the QNX SDP 8.0
under its non-commercial license and distributed under BlackBerry's Exhibit B EULA
(`installer/QNX_EULA.txt`; `licenses\QNX_EULA.txt` in the package, and the installer's licence
page). QNX is a trademark of BlackBerry Limited.
