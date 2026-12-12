# 0. A QNX 8.0 target

`VIRTUAL INDUSTRIAL I/O` · *about 60 minutes, most of it the QNX SDP download*

> Your first day at Plant 07. Before you can monitor anything, you set up your engineering
> station: SignalLab Studio on Windows, the QNX Software Development Platform 8.0, and a QNX 8.0
> target that runs in a virtual machine on the same PC.

**You will learn** how a QNX 8.0 target image is built from the SDP with `mkqnximage`, how to
reach the target, and what runs on it. If a step does not work as described, see
[If something goes wrong](troubleshooting.md).

## 0.1 Install SignalLab

1. Run `SignalLab-2.0.0-setup.exe`. If Windows SmartScreen says it protected your PC, click
   **More info**, then **Run anyway** (the installer is not signed).
2. Choose **Install for me only (recommended)**: no administrator rights are needed.

   ![Install mode](images/00_01_install_mode.png)

3. Accept the licence (SignalLab's MIT licence, then BlackBerry's terms for the QNX programs in
   `qnx-x86_64`: demonstration and evaluation only), keep the folder and the shortcut, click
   **Install**, then
   **Finish** with *Start SignalLab Studio* ticked.

   ![Licence](images/00_02_license.png)

**What you should see:** a **SignalLab** folder in the Start menu and SignalLab Studio's Start page.

> **Why:** SignalLab brings the design tool for Windows (Studio) and the real-time programs for
> QNX (`signallab-runtime`, the loop; `signallab-vboard`, the virtual I/O board) together. The QNX
> programs are in the installation's `qnx-x86_64` folder; Studio copies them to the target. The
> demo data of this codelab is in `examples\data`.

## 0.2 A first look at Studio

![Studio's Start page](images/00_07_start.png)

The **Browser** on the left lists the example pipelines; this codelab uses the `plant07_...`
ones. The navigation bar opens the pages: **Pipeline** to design, **Live** to run, **QNX** to look
inside the target, **Target** to manage it. Bottom left, the target's state: no target yet.

## 0.3 VirtualBox and the Windows hypervisor

1. Install VirtualBox 7 with its default options (it adds the *Host-Only* network the target uses).
2. If the Windows hypervisor is on (Hyper-V, WSL 2, Docker Desktop or *Memory integrity*),
   VirtualBox falls back to a slow mode in which QNX hangs at boot. Open a **Command Prompt as
   administrator**, run

   ```bat
   bcdedit /set hypervisorlaunchtype off
   ```

   and **Restart** Windows (Restart, not Shut down). `... auto` turns it on again later.

> **Why:** the target is a real QNX 8.0 operating system in a virtual machine. Studio checks the
> hypervisor before it starts or builds a VM and tells you when it is on.

## 0.4 The QNX SDP 8.0

1. Create a **myQNX** account on qnx.com and get the free **non-commercial** licence for QNX SDP 8.0.
2. Install **QNX Software Center** and sign in with your myQNX account.
3. **Add Installation…** → **QNX® Software Development Platform 8.0**, folder
   `C:\Users\<you>\qnx800` (SignalLab looks for the SDP there), **Next**, **Finish**, accept the
   licence agreements. About 7 GB; 20–40 minutes depending on your connection.

**What you should see:** *Active Installation: qnx800* at the bottom of QNX Software Center.

> **Why:** the SDP holds QNX's compiler (`qcc`), the target's file systems and `mkqnximage`, the
> tool that builds a bootable QNX 8.0 image for a virtual machine. SignalLab's QNX programs are
> built with this same SDP.

## 0.5 Create the QNX target

1. In Studio open **Target**. The chain at the top is red: there is no VM yet.
2. Click **Create QNX target…**. The dialog first checks this PC.

   ![Create QNX target: what is needed](images/00_21_wizard_checks.png)

3. Every line under **What is needed** should be a green ✓. A red ✗ says what to do; without an
   SSH key, click **Create key**.
4. Keep the defaults (name `signallab-qnx`, address `192.168.56.10`, 2 CPUs, 1024 MB, a 512 MB
   data partition) and click **Create target**. The picture above was taken on a PC that already
   had a target, so it shows another name and address; the rest of the codelab uses the defaults.
   Wait for **Done.** in the log (2–5 minutes).

The wizard runs the SDP's `mkqnximage` to build a QNX 8.0 x86_64 VirtualBox image with your SSH
public key in it, registers and starts the VM, restarts it once if its SSH server is not ready
yet, copies SignalLab's QNX programs to `/data/signallab/bin` and makes it the target.

![The target is ready](images/00_24_target_ready.png)

**What you should see:** the chain green from *Windows PC* to *signallab-runtime 2.0.0 installed*
(the virtual board starts with a live run, so it stays orange for now).

## 0.6 Look inside the target

The target is an ordinary QNX 8.0 system. First give it a name for SSH: open
`%USERPROFILE%\.ssh\config` in a text editor (in PowerShell: `notepad $env:USERPROFILE\.ssh\config`;
create it if it does not exist) and add:

```
Host signallab-qnx
    HostName 192.168.56.10
    User root
    MACs hmac-sha2-256-etm@openssh.com,hmac-sha2-256
```

> The `MACs` line matters with Windows' own `ssh`: with the default choice it fails against QNX's
> SSH server with *Corrupted MAC on input*. Studio pins the same MACs on every call.

Then open a terminal (PowerShell, Command Prompt or Git Bash):

```sh
ssh signallab-qnx
uname -a                          # QNX signallab-qnx 8.0.0 ... x86_64
pidin info                        # CPUs, memory, boot time
pidin | head -20                  # threads: pid, tid, name, priority and policy, state
ls /data/signallab/bin            # signallab-runtime, signallab-vboard, signallab-ctl, signallab-load
```

> **Why:** on QNX almost everything outside the microkernel is a process, drivers included.
> `pidin` shows each thread with its scheduling policy and priority; you will use it in part 1 to
> see the monitoring loop at `SCHED_FIFO` priority 20. Devices are paths that a *resource
> manager* serves: SignalLab's virtual I/O board will appear under `/dev/vboard` and
> `/dev/gpio`, the running loop under `/dev/signallab`.

## What you learned

- QNX SDP 8.0 builds a QNX 8.0 target image with `mkqnximage`; Studio's wizard does it for you
  and checks the PC first.
- The target is reachable over SSH (`ssh signallab-qnx`), and `uname` and `pidin` show what runs
  on it.
- SignalLab's real-time programs live on the target in `/data/signallab/bin`.

Next: [1. Before the Breakdown](01-before-the-breakdown.md)
