"""Downloads the NASA IMS bearing dataset and prepares the run-to-failure test for SignalLab.

Data: J. Lee, H. Qiu, G. Yu, J. Lin, and Rexnord Technical Services (2007). IMS, University
of Cincinnati. "Bearing Data Set", NASA Prognostics Data Repository, NASA Ames Research
Center, Moffett Field, CA. https://data.nasa.gov/dataset/ims-bearings (U.S. Government Works).

The data is not part of the repository. This script:
  1. downloads IMS.zip (1.06 GB) to DIR (default D:\\datasets\\ims), resuming if interrupted,
  2. extracts the 2nd test (bearing 1: outer race failure after about 7 days at 2000 rpm),
  3. writes ims_test2_bearing1.csv (about 16 MB) to Documents\\SignalLab\\data, where Studio
     looks for recordings: the first SAMPLES samples of every 10-minute snapshot of
     bearing 1 (20 kHz), one after the other, for source.recording with frame = SAMPLES and
     frame_interval_s = 600 (examples/ims_bearing.slpipe.json).

With --scenario it writes ims_m01_scenario.csv instead (about 19 MB), the live replay of the
Plant 07 tutorial "Before the Breakdown" (examples/plant07_m01_*.slpipe.json): whole snapshots
of bearing 1 at the recorded 20 kHz, in time order, 71.7 s in all:
     healthy          snapshots 30-59    hours   5.0-9.8     replay  0.0-30.7 s
     early damage     snapshots 574-593  hours  95.7-98.8    replay 30.7-51.2 s
     advanced damage  snapshots 940-959  hours 156.7-159.8   replay 51.2-71.7 s
Columns accel_g and source_hour (the hour of the test the sample comes from).

    python python\\tools\\get_ims_data.py [--dir D:\\datasets\\ims] [--samples 2048] [--csv-dir DIR] [--scenario]
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import urllib.request
import zipfile
from pathlib import Path

URL = "https://data.nasa.gov/docs/legacy/IMS.zip"
SIZE = 1061902801


sys.path.insert(0, str(Path(__file__).resolve().parent))
from sl_paths import data_dir  # noqa: E402


def download(dest: Path) -> None:
    have = dest.stat().st_size if dest.exists() else 0
    if have == SIZE:
        print(f"{dest} already complete")
        return
    curl = shutil.which("curl")
    if curl:  # resumes, follows the redirect to the storage bucket, retries
        subprocess.run([curl, "-sSL", "--retry", "5", "-C", "-", "-o", str(dest), URL], check=True)
    else:
        req = urllib.request.Request(URL, headers={"Range": f"bytes={have}-"} if have else {})
        with urllib.request.urlopen(req, timeout=120) as r, open(dest, "ab" if have else "wb") as f:
            shutil.copyfileobj(r, f, 1 << 20)
    if dest.stat().st_size != SIZE:
        raise SystemExit(f"download incomplete: {dest.stat().st_size} of {SIZE} bytes; run again to resume")


def extract_test2(zip_path: Path, out: Path) -> Path:
    found = [p for p in out.rglob("2nd_test") if p.is_dir() and any(p.iterdir())]
    if found:
        return found[0]
    with zipfile.ZipFile(zip_path) as z:
        inner = [n for n in z.namelist() if "2nd_test" in n and not n.startswith("__MACOSX")]
        if not inner:
            raise SystemExit(f"no 2nd_test in {zip_path}: {z.namelist()[:10]}")
        print("extracting", ", ".join(inner[:3]))
        for n in inner:
            z.extract(n, out)
    archives = [p for p in out.rglob("2nd_test*") if p.suffix.lower() in (".rar", ".7z", ".zip")]
    if archives:
        seven = shutil.which("7z") or r"C:\Program Files\7-Zip\7z.exe"
        tool = [seven, "x", "-y", f"-o{out}", str(archives[0])] if Path(seven).exists() else ["tar", "-xf", str(archives[0]), "-C", str(out)]
        print("unpacking", archives[0].name, "with", Path(tool[0]).name)
        subprocess.run(tool, check=True, stdout=subprocess.DEVNULL)
    found = [p for p in out.rglob("2nd_test") if p.is_dir() and any(p.iterdir())]
    if not found:
        raise SystemExit("2nd_test folder not found after extraction")
    return found[0]


def convert(folder: Path, csv: Path, samples: int) -> None:
    files = sorted(p for p in folder.iterdir() if p.is_file())
    with open(csv, "w", encoding="ascii", newline="\n") as out:
        out.write(f"# NASA IMS bearing data, 2nd test, bearing 1 (outer race failure); fs=20000; "
                  f"{samples} samples of each 10-minute snapshot; {len(files)} snapshots from {files[0].name} to {files[-1].name}\n")
        out.write("accel_g\n")
        for p in files:
            n = 0
            with open(p, encoding="ascii") as f:
                for line in f:
                    v = line.split()
                    if not v:
                        continue
                    out.write(v[0] + "\n")  # column 1: bearing 1
                    n += 1
                    if n == samples:
                        break
            if n < samples:
                raise SystemExit(f"{p.name}: only {n} samples")
    print(f"{csv}: {len(files)} snapshots x {samples} samples")


SCENARIO = (("healthy", 30, 60), ("early damage", 574, 594), ("advanced damage", 940, 960))


def scenario(folder: Path, csv: Path) -> None:
    files = sorted(p for p in folder.iterdir() if p.is_file())
    if len(files) != 984:
        raise SystemExit(f"{folder}: {len(files)} snapshots, expected 984")
    n = 0
    with open(csv, "w", encoding="ascii", newline="\n") as out:
        out.write("# fs=20000\n")
        out.write("accel_g,source_hour\n")
        for _, a, b in SCENARIO:
            for i in range(a, b):
                hour = f"{i * 10 / 60:.3f}"
                k = 0
                with open(files[i], encoding="ascii") as f:
                    for line in f:
                        v = line.split()
                        if not v:
                            continue
                        out.write(f"{float(v[0]):.3f},{hour}\n")  # column 1: bearing 1
                        k += 1
                if k != 20480:
                    raise SystemExit(f"{files[i].name}: {k} samples, expected 20480")
                n += k
    print(f"{csv}: {n} samples, {n / 20000:.2f} s")
    for name, a, b in SCENARIO:
        print(f"  {name}: snapshots {a}-{b - 1} ({files[a].name} to {files[b - 1].name})")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", default=r"D:\datasets\ims")
    ap.add_argument("--samples", type=int, default=2048)
    ap.add_argument("--csv-dir", default=str(data_dir()))
    ap.add_argument("--scenario", action="store_true", help="write the Plant 07 M-01 live replay (ims_m01_scenario.csv)")
    a = ap.parse_args()
    out = Path(a.dir)
    out.mkdir(parents=True, exist_ok=True)
    zip_path = out / "IMS.zip"
    download(zip_path)
    folder = extract_test2(zip_path, out)
    csv_dir = Path(a.csv_dir)
    csv_dir.mkdir(parents=True, exist_ok=True)
    if a.scenario:
        scenario(folder, csv_dir / "ims_m01_scenario.csv")
    else:
        convert(folder, csv_dir / "ims_test2_bearing1.csv", a.samples)


if __name__ == "__main__":
    sys.exit(main())
