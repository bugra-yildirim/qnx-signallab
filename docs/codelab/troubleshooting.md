# If something goes wrong

The problems a reader of this codelab can meet, in the order of the parts, with what to do.

## Installing and creating the target (part 0)

| What you see | Why | What to do |
|---|---|---|
| *Windows protected your PC* when you start the installer | The installer is not signed | **More info**, then **Run anyway** |
| The QNX VM stops at *QNX v1.2d Boot Loader*, or Studio says the Windows hypervisor is on | Hyper-V, WSL 2, Docker Desktop or *Memory integrity* keep VT-x from VirtualBox, which falls back to a slow mode | In a Command Prompt as administrator: `bcdedit /set hypervisorlaunchtype off`, then **Restart** Windows. *Shut down* is not enough: with Fast Startup the old kernel comes back |
| A red ✗ under **What is needed** in **Create QNX target…** | Something is missing on the PC | The line says what to do. No SSH key: **Create key**. Address in use: choose another one in `192.168.56.x` |
| **Start VM** says VirtualBox refuses a saved state | The VM was saved, not shut down, and the saved state no longer fits | Let Studio discard the saved state; the target boots normally |
| The chain on **Target** shows an older `signallab-runtime` version | The target still has the programs of an earlier installation | **Target → Install / update programs** |

## SSH from a terminal (parts 0.6, 1.8, 3.4 and 4)

| What you see | Why | What to do |
|---|---|---|
| `Corrupted MAC on input` | Windows' own `ssh` and QNX's SSH server agree on a MAC that this client handles badly | Add the `MACs` line of part 0.6 to the `signallab-qnx` entry in `%USERPROFILE%\.ssh\config` |
| `kex_exchange_identification: Connection closed by remote host` on a new VM | On its very first boot the VM creates its SSH host keys but does not serve yet | Restart the VM once: **Target → Stop VM**, then **Start VM** (the wizard does this by itself) |
| `ssh: Could not resolve hostname signallab-qnx` | The SSH entry of part 0.6 is missing | Add it, or use `root@192.168.56.10` with `-o MACs=hmac-sha2-256-etm@openssh.com,hmac-sha2-256` |
| `REMOTE HOST IDENTIFICATION HAS CHANGED` | You built a new target with the same address | `ssh-keygen -R 192.168.56.10`, then connect again |

## Running (parts 1 to 3)

| What you see | Why | What to do |
|---|---|---|
| The pump's run ends before any row arrives | The runtime waits for the first row only for its **Start-up wait** (120 s) | **Deploy and run** again and click **Start feed** within two minutes |
| Windows Firewall asks whether Studio may use the network (part 2.6) | On the Windows simulator the pipeline receives the rows over UDP on this PC | **Cancel** is enough: it keeps the traffic on this PC |
| Studio cannot reach the runtime after **Deploy and run** | The VM is off, or the address on **Target** is not the VM's | **Target → Check**; start the VM, or correct the address |

## Your own QNX program (part 4)

| What you see | Why | What to do |
|---|---|---|
| `'qcc' is not recognized` | The SDP's environment is not set in this window | Run `%USERPROFILE%\qnx800\qnxsdp-env.bat` in the same **Command Prompt** (not PowerShell) |
| `fatal error: signallab/qnx_device.h: No such file or directory` | `qcc` runs outside the repository folder, or without `-I include` | `cd /d` to the folder with `include` and `examples`, and keep `-I include` |
| `/data/plant_watch: Permission denied` | `scp` copies the file without its execute permission | `ssh signallab-qnx chmod +x /data/plant_watch` |
| `plant_watch: /dev/signallab/status: No such file or directory (is a pipeline live?)` | `/dev/signallab` exists only while a run is live | **Deploy and run** in Studio first, then start the watcher |

Back to the [overview](index.md).
