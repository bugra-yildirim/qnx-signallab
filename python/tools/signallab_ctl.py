"""signallab-ctl: deploy, start, watch and drive a SignalLab target from Windows.

Developer tool until Studio (v0.5) takes over. Standard library only.

    python python/tools/signallab_ctl.py deploy
    python python/tools/signallab_ctl.py board                 # (re)start the virtual board
    python python/tools/signallab_ctl.py start examples/fan_live.slpipe.json --fit 20
    python python/tools/signallab_ctl.py watch --seconds 30 --inject 12:"imbalance 0.5"
    python python/tools/signallab_ctl.py stop
    python python/tools/signallab_ctl.py demo                  # all of the above

Local test without QNX: run `signallab-runtime live examples/fan_live.slpipe.json --board sim --fit 20`
and use `watch --host 127.0.0.1`.
"""

from __future__ import annotations

import argparse
import json
import os
import socket
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REMOTE = "/data/signallab"
PORT = 5170
# Windows' own OpenSSH (9.5) corrupts umac-128-etm, which QNX's sshd prefers.
SSH_MACS = "MACs=hmac-sha2-256-etm@openssh.com,hmac-sha2-256"


def ssh_base(args) -> list[str]:
    return ["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=10", "-o", "LogLevel=ERROR", "-o", SSH_MACS,
            "-i", str(Path(args.key).expanduser()), f"root@{args.host}"]


def ssh(args, command: str, check: bool = True) -> str:
    r = subprocess.run(ssh_base(args) + [command], capture_output=True, text=True)
    if check and r.returncode != 0:
        raise SystemExit(f"ssh failed ({r.returncode}): {command}\n{r.stderr.strip()}")
    return r.stdout


def scp(args, files: list[Path], remote_dir: str) -> None:
    cmd = ["scp", "-q", "-o", "BatchMode=yes", "-o", "LogLevel=ERROR", "-o", SSH_MACS, "-i", str(Path(args.key).expanduser())]
    cmd += [str(f) for f in files] + [f"root@{args.host}:{remote_dir}/"]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        raise SystemExit(f"scp failed: {r.stderr.strip()}")


# ---------------------------------------------------------------------------- commands

def cmd_deploy(args) -> None:
    build = ROOT / "build" / args.preset
    bins = [build / n for n in ("signallab-runtime", "signallab-vboard", "signallab-load")]
    missing = [b.name for b in bins if not b.exists()]
    if missing:
        raise SystemExit(f"missing {missing} in {build}; run scripts\\build-qnx.cmd {args.preset}")
    # Running programs cannot be overwritten on QNX ("text busy"): stop them first.
    ssh(args, "for p in signallab-runtime signallab-vboard signallab-load; do slay -f $p 2>/dev/null; done; sleep 0.3",
        check=False)
    ssh(args, f"mkdir -p {REMOTE}/bin {REMOTE}/examples {REMOTE}/runs")
    scp(args, bins, f"{REMOTE}/bin")
    scp(args, sorted((ROOT / "examples").glob("*.json")), f"{REMOTE}/examples")
    ssh(args, f"chmod +x {REMOTE}/bin/*")
    print(f"deployed {len(bins)} programs and examples to {args.host}:{REMOTE}")


def cmd_board(args) -> None:
    ssh(args, f"slay -f signallab-runtime 2>/dev/null; slay -f signallab-vboard 2>/dev/null; sleep 0.3; "
              f"({REMOTE}/bin/signallab-vboard --duty {args.duty} > {REMOTE}/vboard.log 2>&1 < /dev/null &); sleep 0.5; "
              f"cat {REMOTE}/vboard.log", check=False)
    status = ssh(args, "cat /dev/vboard/status")
    print("board:", status.strip())


def cmd_start(args) -> None:
    pipeline = f"{REMOTE}/examples/{Path(args.pipeline).name}"
    fit = f"--fit {args.fit}" if args.fit else ""
    ssh(args, f"slay -f signallab-runtime 2>/dev/null; sleep 0.3; "
              f"({REMOTE}/bin/signallab-runtime live {pipeline} --prio {args.prio} {fit} --out {REMOTE}/runs "
              f"> {REMOTE}/runtime.log 2>&1 < /dev/null &)", check=False)
    print(f"runtime starting on {args.host}:{PORT} (priority {args.prio}{', learning ' + str(args.fit) + ' frames' if args.fit else ''})")


def cmd_stop(args) -> None:
    try:
        with connect(args.host, 3) as s:
            s.sendall(b'{"cmd":"stop"}\n')
            time.sleep(0.5)
    except OSError:
        pass
    if args.host not in ("127.0.0.1", "localhost"):
        ssh(args, "slay -f signallab-runtime 2>/dev/null", check=False)
        print(ssh(args, f"tail -n 40 {REMOTE}/runtime.log", check=False))


def connect(host: str, timeout_s: float) -> socket.socket:
    deadline = time.time() + timeout_s
    while True:
        try:
            s = socket.create_connection((host, PORT), timeout=2)
            s.settimeout(None)
            return s
        except OSError:
            if time.time() > deadline:
                raise
            time.sleep(0.3)


def lines(sock: socket.socket):
    buf = b""
    while True:
        chunk = sock.recv(65536)
        if not chunk:
            return
        buf += chunk
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            if line.strip():
                yield json.loads(line)


def parse_injections(items: list[str]) -> list[tuple[float, str]]:
    out = []
    for it in items or []:
        t, _, line = it.partition(":")
        out.append((float(t), line.strip().strip('"')))
    return sorted(out)


def parse_load(item: str) -> tuple[float, int, int, float]:
    t, threads, prio, secs = item.split(":")
    return float(t), int(threads), int(prio), float(secs)


def cmd_watch(args) -> dict:
    injections = parse_injections(args.inject)
    loads = sorted(parse_load(x) for x in (args.load or []))
    sock = connect(args.host, args.connect_timeout)
    sock.settimeout(0.5)
    # Faults are scheduled on the board's own clock right away, so they happen on time even
    # if this client or the runtime is starved of CPU later (priority experiments).
    t_connect = time.time()
    for t, line in [x for x in injections if x[1] != "ack"]:
        sock.sendall((json.dumps({"cmd": "board", "line": f"after {t:.3f} {line}"}) + "\n").encode())
        print(f"[  0.00s] scheduled on the board at t={t:.1f} s: {line}")
    injections = [x for x in injections if x[1] == "ack"]
    out = open(args.out, "w", encoding="utf-8") if args.out else None
    hello, last_print, start = None, 0.0, t_connect
    alarm_prev, board, reaction_reported = None, {}, set()
    summary = {}
    buf = b""
    try:
        while time.time() - start < args.seconds:
            now = time.time() - start
            while loads and loads[0][0] <= now:
                t, threads, prio, secs = loads.pop(0)
                subprocess.Popen(ssh_base(args) + [f"{REMOTE}/bin/signallab-load --threads {threads} --prio {prio} --seconds {secs}"],
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                print(f"[{now:6.2f}s] >>> CPU load: {threads} busy threads at priority {prio} for {secs} s")
            while injections and injections[0][0] <= now:
                t, line = injections.pop(0)
                if line == "ack":
                    sock.sendall(b'{"cmd":"ack"}\n')
                    print(f"[{now:6.2f}s] >>> acknowledge alarm")
                else:
                    sock.sendall((json.dumps({"cmd": "board", "line": line}) + "\n").encode())
                    print(f"[{now:6.2f}s] >>> inject: {line}")
            try:
                chunk = sock.recv(65536)
                if not chunk:
                    break
                buf += chunk
            except socket.timeout:
                continue
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                if not raw.strip():
                    continue
                msg = json.loads(raw)
                if out:
                    out.write(json.dumps(msg) + "\n")
                kind = msg.get("type")
                if kind == "hello":
                    hello = msg
                    p = msg["platform"]
                    print(f"connected: pipeline '{msg['pipeline']}' on {p['system']} {p['processor']} ({p['compiler']}), "
                          f"board {msg['board']}, frame period {msg['frame_period_s']*1000:.1f} ms")
                elif kind == "board":
                    board = msg["status"]
                    r = board.get("reaction_ms")
                    if r is not None and board.get("reactions") not in reaction_reported:
                        reaction_reported.add(board.get("reactions"))
                        print(f"[{now:6.2f}s] *** alarm reaction time (fault injected -> GPIO{board['alarm_pin']} high): {r:.1f} ms")
                elif kind == "frame":
                    ports = msg["ports"]
                    z = ports.get("z.score", {}).get("v")
                    alarm = ports.get("alarm.alarm", {}).get("active")
                    rpm = ports.get("tach.rpm", {}).get("v")
                    if alarm is not None and alarm != alarm_prev:
                        print(f"[{now:6.2f}s] alarm {'RAISED' if alarm else 'cleared'} (z={z:.1f})")
                        alarm_prev = alarm
                    if now - last_print >= args.every:
                        last_print = now
                        pins = board.get("pins", "")
                        led = pins[17] if len(pins) > 27 else "?"
                        buz = pins[27] if len(pins) > 27 else "?"
                        print(f"[{now:6.2f}s] step {msg['step']:5d}  z {z if z is None else round(z, 2):>6}  "
                              f"rpm {rpm if rpm is None else round(rpm):>5}  LED(GPIO17)={led} buzzer(GPIO27)={buz}  "
                              f"proc {msg['proc_us']:.0f} us  period {msg['interval_us']/1000:.1f} ms  misses {msg['misses']}")
                elif kind == "summary":
                    summary = msg
                elif kind == "reply" and not msg.get("ok", True):
                    print("command failed:", msg.get("error"))
    finally:
        if args.stop_at_end:
            try:
                sock.sendall(b'{"cmd":"stop"}\n')
                sock.settimeout(5)
                for m in lines(sock):
                    if m.get("type") == "summary":
                        summary = m
                        break
            except OSError:
                pass
        sock.close()
        if out:
            out.close()
    if summary:
        print_summary(summary)
    return summary


def print_summary(s: dict) -> None:
    pu, iu, dv = s.get("processing_us") or {}, s.get("interval_us") or {}, s.get("abs_period_deviation_us") or {}
    b = s.get("board_status") or {}
    print("\n=== live run summary ===")
    print(f"steps {s['steps']}  duration {s['duration_s']:.1f} s  frame period {s['frame_period_ms']:.1f} ms  "
          f"priority: {s['priority']}  pacing: {s['pacing']}")
    if pu:
        print(f"processing per frame: mean {pu['mean']:.1f} us, p99 {pu['p99']:.1f} us, max {pu['max']:.1f} us")
    if dv:
        print(f"frame interval deviation from period: p50 {dv['p50']:.0f} us, p99 {dv['p99']:.0f} us, max {dv['max']:.0f} us")
    print(f"deadline misses {s['deadline_misses']}  telemetry drops {s['telemetry_drops']}")
    if b:
        print(f"board: rpm {b.get('rpm')}, imbalance {b.get('imbalance_g')} g, reaction {b.get('reaction_ms')} ms, "
              f"dropped samples {b.get('dropped')}")


def cmd_demo(args) -> None:
    cmd_deploy(args)
    cmd_board(args)
    args.pipeline = "examples/fan_live.slpipe.json"
    cmd_start(args)
    args.inject = args.inject or ["14:imbalance 0.5"]
    args.stop_at_end = True
    cmd_watch(args)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default=os.environ.get("QNX_VM_IP", "192.168.56.10"))
    ap.add_argument("--key", default=os.environ.get("QNX_SSH_KEY", "~/.ssh/id_ed25519"))
    ap.add_argument("--preset", default="qnx-x86_64-release")
    sub = ap.add_subparsers(dest="cmd", required=True)

    sub.add_parser("deploy")
    b = sub.add_parser("board")
    b.add_argument("--duty", type=float, default=83.3)
    s = sub.add_parser("start")
    s.add_argument("pipeline")
    s.add_argument("--fit", type=int, default=20)
    s.add_argument("--prio", type=int, default=20)
    sub.add_parser("stop")
    for name in ("watch", "demo"):
        w = sub.add_parser(name)
        w.add_argument("--seconds", type=float, default=30)
        w.add_argument("--inject", action="append", help='time:"command", e.g. 12:"imbalance 0.5"; "ack" acknowledges a latched alarm')
        w.add_argument("--load", action="append", help="time:threads:priority:seconds, start CPU load on the target")
        w.add_argument("--out", help="write all telemetry to a JSON-lines file")
        w.add_argument("--every", type=float, default=1.0, help="status line interval, s")
        w.add_argument("--connect-timeout", type=float, default=20)
        w.add_argument("--stop-at-end", action="store_true")
        if name == "demo":
            w.add_argument("--duty", type=float, default=83.3)
            w.add_argument("--fit", type=int, default=20)
            w.add_argument("--prio", type=int, default=20)

    args = ap.parse_args()
    {"deploy": cmd_deploy, "board": cmd_board, "start": cmd_start, "stop": cmd_stop,
     "watch": cmd_watch, "demo": cmd_demo}[args.cmd](args)


if __name__ == "__main__":
    main()
