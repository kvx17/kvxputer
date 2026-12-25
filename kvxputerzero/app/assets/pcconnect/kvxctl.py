#!/usr/bin/env python3
"""Non-interactive PC Connect client. JSON lines on stdout; messages on stderr."""

from __future__ import annotations

import argparse
import fcntl
import json
import os
import signal
import sys
import time
from pathlib import Path
from typing import Any, Dict, List, Optional

_ROOT = Path(__file__).resolve().parent
if str(_ROOT) not in sys.path:
    sys.path.insert(0, str(_ROOT))

from protocol import (  # noqa: E402
    APP_COMMANDS,
    NeedPcConnectApp,
    PcConnectError,
    PcConnectSession,
    device_record,
    discover,
)

LOCK_DIR = Path("/tmp")


def log(msg: str) -> None:
    print(msg, file=sys.stderr, flush=True)


def emit(dev: Dict[str, Any], obj: Dict[str, Any]) -> None:
    out = dict(obj)
    out["board"] = dev.get("board") or ""
    out["id"] = dev.get("mac") or ""
    out["name"] = dev.get("name") or "kvxputer"
    print(json.dumps(out, separators=(",", ":")), flush=True)


def board_matches(dev: Dict[str, Any], want: str) -> bool:
    board = (dev.get("board") or "").lower()
    mac = (dev.get("mac") or "").lower()
    w = want.lower()
    if w in ("adv", "cardputer-adv", "cardputer_adv"):
        return board == "cardputer-adv"
    if w in ("sticks3", "stick", "m5sticks3"):
        return board == "sticks3"
    if w == "cardputer":
        return board in ("cardputer", "cardputer-adv")
    return mac == w or board == w


def lock_device(mac: str):
    safe = "".join(c if c.isalnum() else "_" for c in (mac or "unknown"))
    path = LOCK_DIR / f"kvxctl-{safe}.lock"
    fd = os.open(str(path), os.O_CREAT | os.O_RDWR, 0o644)
    try:
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        os.close(fd)
        raise PcConnectError(f"device {mac} is already in use by another kvxctl")
    return fd


def list_devices(verbose: bool = False) -> List[Dict[str, Any]]:
    return discover(timeout=2.0, verbose=verbose)


def pick_device(
    devices: List[Dict[str, Any]],
    want: Optional[str],
    port: Optional[str],
    tool: Optional[str],
) -> Dict[str, Any]:
    if port:
        for d in devices:
            if d.get("port") == port:
                return d
        # Probe the given port even if discover skipped it.
        sess = PcConnectSession(port, settle=0.15)
        try:
            try:
                hello = sess.do_hello(timeout=3.0, require_ready=False)
            except NeedPcConnectApp as e:
                hello = e.hello
            return device_record(port, hello)
        finally:
            sess.close()

    if want:
        matched = [d for d in devices if board_matches(d, want)]
        if not matched:
            raise PcConnectError(f"no device matches --device {want}")
        if len(matched) > 1:
            opts = ", ".join(f"{d.get('board')} {d.get('mac')}" for d in matched)
            raise PcConnectError(f"multiple devices match --device {want}: {opts}")
        return matched[0]

    if not devices:
        raise PcConnectError("no device answered hello")
    if len(devices) == 1:
        return devices[0]

    if tool:
        capable = []
        for d in devices:
            apps = d.get("apps") or []
            if not apps or tool in apps or tool == "cli":
                capable.append(d)
        if len(capable) == 1:
            return capable[0]
        opts = ", ".join(
            f"--device {d.get('board') or d.get('mac')} ({d.get('mac')})" for d in (capable or devices)
        )
        raise PcConnectError(f"both devices connected; choose one: {opts}")

    opts = ", ".join(
        f"--device {d.get('board') or d.get('mac')} ({d.get('mac')})" for d in devices
    )
    raise PcConnectError(f"both devices connected; choose one: {opts}")


def open_session(dev: Dict[str, Any], need_ready: bool) -> PcConnectSession:
    sess = PcConnectSession(dev["port"], settle=0.15)
    try:
        hello = sess.do_hello(timeout=3.0, require_ready=False)
    except NeedPcConnectApp as e:
        hello = e.hello
    dev.update(device_record(dev["port"], hello, dev.get("desc") or ""))
    if need_ready:
        hello = sess.ensure_ready()
        dev.update(device_record(dev["port"], hello, dev.get("desc") or ""))
    return sess


def cmd_devices(_args: argparse.Namespace) -> int:
    found = list_devices(verbose=False)
    if not found:
        log("no device answered hello")
        return 1
    for d in found:
        emit(
            d,
            {
                "evt": "device",
                "port": d.get("port"),
                "board": d.get("board"),
                "mac": d.get("mac"),
                "version": d.get("version"),
                "ready": d.get("ready"),
                "apps": d.get("apps") or [],
            },
        )
    return 0


def with_session(args: argparse.Namespace, tool: Optional[str], need_ready: bool):
    found = [] if args.port else list_devices()
    dev = pick_device(found, args.device, args.port, tool)
    lock_fd = lock_device(dev.get("mac") or dev.get("port") or "")
    sess = None
    try:
        sess = open_session(dev, need_ready=need_ready)
        return dev, sess, lock_fd
    except Exception:
        if sess is not None:
            sess.close()
        os.close(lock_fd)
        raise


def cmd_status(args: argparse.Namespace) -> int:
    dev, sess, lock_fd = with_session(args, None, need_ready=False)
    try:
        emit(dev, {"evt": "hello", **(sess.hello or {})})
        return 0
    finally:
        sess.close()
        os.close(lock_fd)


def cmd_close(args: argparse.Namespace) -> int:
    dev, sess, lock_fd = with_session(args, None, need_ready=False)
    try:
        if sess.alive and sess.hello.get("ready"):
            sess.stop()
        emit(dev, {"evt": "ack", "cmd": "close", "ok": True})
        return 0
    finally:
        sess.close()
        os.close(lock_fd)


def cmd_send(args: argparse.Namespace) -> int:
    line = args.line
    tool = line.split()[0] if line else None
    need_ready = not (line.strip().lower() in ("hello", "pcconnect"))
    dev, sess, lock_fd = with_session(args, tool, need_ready=need_ready)
    got = False
    try:
        sess.write_line(line)
        deadline = time.time() + (args.timeout or 5.0)
        while time.time() < deadline:
            ev = sess.read_event(timeout=0.2)
            if not ev:
                if not sess.alive:
                    break
                continue
            emit(dev, ev)
            got = True
            if ev.get("evt") in ("ack", "err", "hello", "bye"):
                if ev.get("evt") == "err":
                    return 1
                return 0
        return 2 if not got else 0
    finally:
        try:
            if sess.alive and sess.hello.get("ready"):
                sess.stop()
        except Exception:
            pass
        sess.close()
        os.close(lock_fd)


def cmd_cli(args: argparse.Namespace) -> int:
    dev, sess, lock_fd = with_session(args, "cli", need_ready=True)
    try:
        sess.write_line("cli " + args.command)
        deadline = time.time() + (args.timeout or 15.0)
        saw_end = False
        while time.time() < deadline:
            ev = sess.read_event(timeout=0.2)
            if not ev:
                if not sess.alive:
                    break
                continue
            emit(dev, ev)
            if ev.get("evt") in ("ack", "err") and ev.get("cmd") == "cli":
                saw_end = True
                return 0 if ev.get("ok", ev.get("evt") == "ack") else 1
            if ev.get("evt") == "bye":
                return 1
        return 2 if not saw_end else 0
    finally:
        try:
            if sess.alive:
                sess.stop()
        except Exception:
            pass
        sess.close()
        os.close(lock_fd)


def start_command(app: str) -> str:
    if app in APP_COMMANDS:
        return APP_COMMANDS[app]
    if app.endswith(".start"):
        return app
    return app + " start"


def cmd_run(args: argparse.Namespace) -> int:
    app = args.app
    tool = app.split()[0]
    dev, sess, lock_fd = with_session(args, tool, need_ready=True)
    count = 0
    want = args.count
    timeout = args.timeout if args.timeout is not None else 15.0
    data_evts = {
        "rfid.read": "rfid",
        "gps.read": "gps",
        "ble.scan": "ble",
        "wifi.analyzer": "ap",
        "ir.rx": "ir",
        "rf.rx": "rf",
        "rf.rssi": "rf.rssi",
        "jam.detect": "jam",
        "nfc.manage": "nfc",
    }
    want_evt = data_evts.get(tool)
    try:
        sess.write_line(start_command(app))
        deadline = time.time() + timeout
        started = False
        while time.time() < deadline:
            ev = sess.read_event(timeout=0.2)
            if not ev:
                if not sess.alive:
                    log("device disconnected")
                    return 1
                continue
            emit(dev, ev)
            if ev.get("evt") == "err":
                return 1
            if ev.get("evt") == "ack" and ev.get("cmd") in (tool, app):
                started = True
                continue
            if ev.get("evt") == "bye":
                return 1
            if want_evt and ev.get("evt") == want_evt:
                # GPS: any gps event counts, including no-data / no-fix.
                count += 1
                if want and count >= want:
                    return 0
            elif not want_evt and ev.get("evt") not in ("ack",):
                count += 1
                if want and count >= want:
                    return 0
        if want and count >= want:
            return 0
        if not sess.alive:
            log("device disconnected")
            return 1
        if want and count < want:
            return 2
        if count > 0:
            return 0
        return 2
    finally:
        try:
            if sess.alive:
                sess.stop()
        except Exception:
            pass
        sess.close()
        os.close(lock_fd)


def parse_args(argv: Optional[List[str]] = None) -> argparse.Namespace:
    p = argparse.ArgumentParser(description="kvxputer PC Connect CLI")
    p.add_argument("--device", help="sticks3 | adv | MAC")
    p.add_argument("--port", help="serial port path")
    sub = p.add_subparsers(dest="cmd", required=True)

    sub.add_parser("devices")
    sub.add_parser("status")
    sub.add_parser("close")

    run = sub.add_parser("run")
    run.add_argument("app")
    run.add_argument("--count", type=int, default=0)
    run.add_argument("--timeout", type=float, default=15.0)

    send = sub.add_parser("send")
    send.add_argument("line")
    send.add_argument("--timeout", type=float, default=5.0)

    cli = sub.add_parser("cli")
    cli.add_argument("command")
    cli.add_argument("--timeout", type=float, default=15.0)

    return p.parse_args(argv)


def main(argv: Optional[List[str]] = None) -> int:
    args = parse_args(argv)
    stop = {"flag": False}

    def _sig(_s, _f):
        stop["flag"] = True
        raise KeyboardInterrupt

    signal.signal(signal.SIGINT, _sig)
    signal.signal(signal.SIGTERM, _sig)

    try:
        if args.cmd == "devices":
            return cmd_devices(args)
        if args.cmd == "status":
            return cmd_status(args)
        if args.cmd == "close":
            return cmd_close(args)
        if args.cmd == "run":
            return cmd_run(args)
        if args.cmd == "send":
            return cmd_send(args)
        if args.cmd == "cli":
            return cmd_cli(args)
        log("unknown command")
        return 1
    except PcConnectError as e:
        log(str(e))
        return 1
    except KeyboardInterrupt:
        log("interrupted")
        return 1


if __name__ == "__main__":
    sys.exit(main())
