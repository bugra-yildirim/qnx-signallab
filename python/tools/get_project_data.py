"""Prepares the public data sets of the SignalLab projects (docs/PROJECTS.md) in
Documents\\SignalLab\\data\\<project>. Nothing of it goes into the repository.

    .venv\\Scripts\\python python\\tools\\get_project_data.py [cmapss] [skab] [hydraulic] [--out DIR]   (default: all)

The data goes to Documents\\SignalLab\\data (the Documents folder Windows reports, also when it is
redirected; Studio looks there too), to $SIGNALLAB_DATA, or to --out DIR.

cmapss     NASA C-MAPSS turbofan engine degradation (Saxena et al., PHM08), FD001:
           train_FD001.csv, test_FD001.csv (header: unit, cycle, setting1-3, s1-s21) and
           RUL_FD001.csv (unit, rul). U.S. Government Works.
skab       Skoltech Anomaly Benchmark v0.9 (Katser and Kozitsin, 2020): the 35 CSV files as they
           are (';' separated). GPL-3.0: used from your disk, not redistributed by SignalLab.
hydraulic  UCI Condition Monitoring of Hydraulic Systems (Helwig, Pignanelli, Schütze, 2015),
           CC BY 4.0: one line per 60 s load cycle. The 1 Hz and 10 Hz sensors as they are; the
           100 Hz sensors (PS1-6, EPS1) averaged over 10 samples to 10 Hz (<name>_10hz.txt) to
           keep them small. profile.txt holds the component states of every cycle.

The archives are downloaded to D:\\datasets\\<project> (or $SIGNALLAB_DATASETS) once.
"""

from __future__ import annotations

import io
import os
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

import numpy as np

SOURCES = {
    "cmapss": ("turbofan.zip", "https://phm-datasets.s3.amazonaws.com/NASA/6.+Turbofan+Engine+Degradation+Simulation+Data+Set.zip"),
    "skab": ("skab.zip", "https://github.com/waico/SKAB/archive/refs/heads/master.zip"),
    "hydraulic": ("hydraulic.zip", "https://archive.ics.uci.edu/static/public/447/condition+monitoring+of+hydraulic+systems.zip"),
}


sys.path.insert(0, str(Path(__file__).resolve().parent))
from sl_paths import data_dir as default_data_dir  # noqa: E402

OUT: Path | None = None  # --out


def data_dir() -> Path:
    return OUT if OUT is not None else default_data_dir()


def complete(path: Path) -> bool:
    """Whether path is a whole, readable zip archive (an interrupted download is not)."""
    if not path.exists() or path.stat().st_size == 0 or not zipfile.is_zipfile(path):
        return False
    try:
        with zipfile.ZipFile(path) as z:
            return z.testzip() is None
    except (zipfile.BadZipFile, OSError):
        return False


def archive(project: str) -> Path:
    name, url = SOURCES[project]
    root = Path(os.environ.get("SIGNALLAB_DATASETS", r"D:\datasets"))
    path = root / project / name
    if complete(path):
        return path
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists() and path.stat().st_size > 0:
        # An interrupted download: resume it; if the server cannot resume, start again.
        print(f"{path} is incomplete: resuming the download")
        subprocess.run(["curl", "-L", "--fail", "-C", "-", "-o", str(path), url], check=False)
        if complete(path):
            return path
        print(f"{path} is still not a valid archive: downloading it again")
        path.unlink()
    print(f"downloading {url}")
    subprocess.run(["curl", "-L", "--fail", "-o", str(path), url], check=True)
    if not complete(path):
        raise SystemExit(f"{path}: the download is not a valid zip archive; delete it and try again later")
    return path


def cmapss() -> None:
    out = data_dir() / "cmapss"
    out.mkdir(parents=True, exist_ok=True)
    outer = zipfile.ZipFile(archive("cmapss"))
    inner_name = next(n for n in outer.namelist() if n.endswith("CMAPSSData.zip"))
    inner = zipfile.ZipFile(io.BytesIO(outer.read(inner_name)))
    cols = ["unit", "cycle", "setting1", "setting2", "setting3"] + [f"s{k}" for k in range(1, 22)]
    for part in ("train_FD001", "test_FD001"):
        a = np.loadtxt(io.StringIO(inner.read(f"{part}.txt").decode()))
        with open(out / f"{part}.csv", "w", newline="\n") as f:
            f.write(",".join(cols) + "\n")
            for row in a:
                f.write(",".join([str(int(row[0])), str(int(row[1]))] + [repr(float(v)) for v in row[2:]]) + "\n")
        print(f"cmapss: {part}.csv, {len(a)} rows, {int(a[:, 0].max())} engines")
    rul = np.loadtxt(io.StringIO(inner.read("RUL_FD001.txt").decode()))
    with open(out / "RUL_FD001.csv", "w", newline="\n") as f:
        f.write("unit,rul\n")
        for k, v in enumerate(rul, 1):
            f.write(f"{k},{int(v)}\n")
    print(f"cmapss: RUL_FD001.csv, {len(rul)} engines")


def skab() -> None:
    out = data_dir() / "skab"
    if out.exists():
        shutil.rmtree(out)
    z = zipfile.ZipFile(archive("skab"))
    n = 0
    for name in z.namelist():
        if "/data/" in name and name.endswith(".csv"):
            rel = name.split("/data/", 1)[1]
            dst = out / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(z.read(name))
            n += 1
    (out / "LICENSE.txt").write_bytes(z.read(next(x for x in z.namelist() if x.endswith("SKAB-master/LICENSE"))))
    print(f"skab: {n} files")


def hydraulic() -> None:
    out = data_dir() / "hydraulic"
    out.mkdir(parents=True, exist_ok=True)
    z = zipfile.ZipFile(archive("hydraulic"))
    for name in z.namelist():
        stem = Path(name).stem
        data = z.read(name)
        if stem in ("PS1", "PS2", "PS3", "PS4", "PS5", "PS6", "EPS1"):
            a = np.loadtxt(io.StringIO(data.decode()), dtype=np.float64)
            a = a.reshape(a.shape[0], -1, 10).mean(axis=2)  # 100 Hz -> 10 Hz
            np.savetxt(out / f"{stem}_10hz.txt", a, fmt="%.6g", delimiter="\t")
            print(f"hydraulic: {stem}_10hz.txt {a.shape}")
        else:
            (out / name).write_bytes(data)
    print("hydraulic: done")


def main(argv: list[str]) -> int:
    global OUT
    if "--out" in argv:
        i = argv.index("--out")
        if i + 1 >= len(argv):
            raise SystemExit("--out needs a folder")
        OUT = Path(argv[i + 1])
        argv = argv[:i] + argv[i + 2:]
    unknown = [a for a in argv if a not in ("cmapss", "skab", "hydraulic")]
    if unknown:
        raise SystemExit(f"unknown project {unknown[0]!r}: cmapss, skab or hydraulic")
    todo = argv or ["cmapss", "skab", "hydraulic"]
    for t in todo:
        {"cmapss": cmapss, "skab": skab, "hydraulic": hydraulic}[t]()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
