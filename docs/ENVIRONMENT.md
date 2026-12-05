# Development environment

Recorded: 2026-11-19. Versions below are the ones the project was first built and tested with.

## Windows host

| Component | Version / location | Status |
|---|---|---|
| OS | Windows 10 Pro 22H2 (build 19045), x86_64 | ✅ |
| Visual Studio | Community 2026, 18.10.2 | ✅ |
| MSVC compiler | 19.51.36260 (toolset 14.51); 14.44 also installed | ✅ build verified |
| CMake | 4.3.1-msvc1 (bundled with Visual Studio) | ✅ |
| Ninja | 1.13.2 (bundled with Visual Studio) | ✅ |
| Qt | 6.8.3, `C:\Qt\6.8.3\msvc2022_64` (Widgets; Qt Graphs not installed) | ✅ build + offscreen run verified |
| Python | 3.11.3, project venv at `.venv/` | ✅ |
| Python packages | pinned in `python/requirements.lock.txt` (numpy 2.4.6, scipy 1.17.1, scikit-learn 1.9.1, matplotlib 3.11.2, pytest 9.2.0) | ✅ |
| Git | 2.54.0 | ✅ |
| OpenSSH client | Windows built-in `ssh.exe` / `scp.exe` | ✅ key login and file copy to QNX verified |
| Windows hypervisor | `bcdedit /set hypervisorlaunchtype off` (WSL2/Docker unavailable while off; revert with `auto`) | ✅ required for VirtualBox VT-x |

## QNX target

| Component | Status |
|---|---|
| QNX Everywhere non-commercial license | ✅ deployed |
| QNX Software Center | 2.0.4 |
| QNX SDP 8.0 | Build 141 baseline + updates up to GA8.0.6, at `%USERPROFILE%\qnx800` |
| QNX compiler | QCC / GCC 12.2.0, libc++; binutils 2.43 | 
| Cross-compile `signallab` | ✅ x86_64 and aarch64le (`scripts\build-qnx.cmd`) |
| Target VM | VirtualBox 7.2.8 (installed) via `mkqnximage --type=vbox`; host-only network for SSH. mkqnximage's QEMU backend reports "Networking not supported" on Windows hosts, so QEMU is not used. |
| VM image | Built with `scripts\qnx-vm.cmd build` in `D:\qnx_vm\signallab`: hostname `signallab-qnx`, static IP 192.168.56.10, 4 vCPU, 1 GB RAM, root login by SSH key |
| VM boot | ✅ Boots with VT-x (`HM: Using VT-x implementation 3.0`). Reports `QNX signallab-qnx 8.0.0 2026/10/30 x86pc x86_64`, 4 CPUs, 1 GB RAM. |
| Cross-compiled `signallab` run on QNX | ✅ `test_build_info` passes; `signallab smoke` bit-identical to Windows |

### Known pitfalls

- **Windows hypervisor:** with Hyper-V/WSL2/VBS active, VirtualBox has no VT-x and falls back
  to NEM (`HM: Attempting fall back to NEM: VT-x is not available` in VBox.log). QNX then hangs
  at "QNX v1.2d Boot Loader: qnx_sdp.ifs". Fix: `bcdedit /set hypervisorlaunchtype off`, then a
  **full restart**. With Fast Startup enabled, "Shut down" + power on resumes the old kernel
  (System event 27, boot type 0x1) and the hypervisor stays; use Restart or `shutdown /r /t 0`.
- **mkqnximage on Windows:** sshd host-key pregeneration fails (use `--sshd-pregen=no`), and
  paths must use forward slashes because the tool runs under bash.
- **Network:** keep the VM on the host-only network. The image made by `mkqnximage` also runs
  `qconn` on port 8000 (the QNX IDE's target agent: no authentication, starts processes as
  root) besides `sshd` (key login), and the live runtime's control port 5170 has no
  authentication either (`--bind 127.0.0.1` limits it to the target; docs/PROTOCOL.md).
- **First boot of a new VM: restart it once.** Without pregenerated keys, sshd creates its host
  keys on the first boot but does not serve: every login ends with `kex_exchange_identification:
  Connection closed by remote host`. Restart the VM once (`VBoxManage controlvm <name> reset`);
  SSH then works within seconds and from then on (verification F-008).
- **VirtualBox host-only network:** its DHCP server is disabled by default, so the VM gets a
  static IP (`--ip=192.168.56.10`).
- **Windows' own OpenSSH (9.5, `C:\Windows\System32\OpenSSH`):** QNX's sshd negotiates
  `umac-128-etm@openssh.com`, and this client then fails with "Corrupted MAC on input". Git's
  ssh works, so it only shows up when Windows' ssh comes first on PATH (PowerShell, Studio
  started from Explorer). Every SignalLab ssh/scp call therefore passes
  `-o MACs=hmac-sha2-256-etm@openssh.com,hmac-sha2-256`.

## Build (Windows)

```bat
scripts\build-windows.cmd windows-debug
```

The script locates Visual Studio, loads the MSVC x64 environment, then runs the
CMake configure, build and test presets. Set `SIGNALLAB_QT_DIR` to override the Qt path.

Python environment:

```bat
python -m venv .venv
.venv\Scripts\python -m pip install -r python\requirements.lock.txt
rem Only to train the C-MAPSS and SKAB Conv-AE projects or regenerate the ONNX examples/fixtures:
.venv\Scripts\python -m pip install -r python\requirements-examples.txt --index-url https://download.pytorch.org/whl/cpu
```

## Build and run on QNX

```bat
scripts\build-qnx.cmd qnx-x86_64-release
scripts\qnx-vm.cmd build
scripts\qnx-vm.cmd run
scripts\qnx-run.cmd smoke
scripts\qnx-test.cmd          # C++ tests + example pipeline on QNX, results copied back
```

## Maintainer tools

- `signallab-studio --make-example-models`: retrains the shipped Python-trained models of the
  examples from frames of the simulated board.
- `signallab-studio --make-example-onnx`: regenerates the example ONNX models.
- `signallab-studio --qnx-experiment`: runs only the priority-under-load experiment on the target.
- `signallab-studio --story all --story-out DIR`: plays the codelab's chapters on the target and saves
  the window pictures and `events.jsonl` (times, captions, widget rectangles) for the codelab's
  images and the video.
- `scripts\ci-local.cmd` (Windows) and `scripts/ci-linux.sh` (Linux, GCC): the CI checks.

## Notes

- Run Studio on the PC that hosts the QNX VM. From inside a second VirtualBox VM (a clean
  Windows test VM), `scp` of the runtime stalls on the VM-to-VM host-only path.
- The first time a pipeline receives UDP on the PC, Windows Firewall asks whether Studio may use
  the network; *Cancel* keeps it to this PC.
- QNX timing results are not published in this repository: the QNX non-commercial licence does not allow publishing performance evaluations of QNX without BlackBerry's approval. The development log with its measurements is not part of the public
  repository.
