#!/usr/bin/env python3
"""PTY simulator for PC Connect hosts. Prints slave paths, one per --board."""

from __future__ import annotations

import argparse
import json
import os
import pty
import select
import sys
import time
from typing import Dict, List


APPS = {
    "sticks3": [
        "wifi.analyzer",
        "ble.scan",
        "gpio",
        "ir.rx",
        "ir.tx",
        "ir.tx_raw",
        "rf.rx",
        "rf.rssi",
        "rf.tx",
        "rfid.read",
        "nfc.manage",
        "jam.detect",
        "gps.read",
        "cli",
    ],
    "cardputer-adv": [
        "wifi.analyzer",
        "ble.scan",
        "gpio",
        "ir.rx",
        "ir.tx",
        "ir.tx_raw",
        "rf.rx",
        "rf.rssi",
        "rf.tx",
        "rfid.read",
        "nfc.manage",
        "jam.detect",
        "gps.read",
        "cli",
    ],
}


class Sim:
    def __init__(self, board: str, mac: str):
        self.board = board
        self.mac = mac
        self.ready = False
        self.master, slave = pty.openpty()
        self.path = os.ttyname(slave)
        os.close(slave)
        os.set_blocking(self.master, False)
        self.buf = b""
        self.streaming = None
        self.last_emit = 0.0
        self.unplug_at = 0.0

    def hello(self) -> dict:
        obj = {
            "evt": "hello",
            "name": "kvxputer",
            "board": self.board,
            "mac": self.mac,
            "version": "0.5.0",
            "ready": self.ready,
        }
        if self.ready:
            obj["apps"] = APPS.get(self.board, APPS["cardputer-adv"])
        else:
            obj["hint"] = "open USB PC Connect"
        return obj

    def write(self, obj: dict) -> None:
        line = (json.dumps(obj, separators=(",", ":")) + "\n").encode()
        try:
            os.write(self.master, line)
        except OSError:
            pass

    def handle(self, line: str) -> None:
        line = line.strip()
        if not line:
            return
        if line.lower() == "hello":
            self.write(self.hello())
            return
        if line.lower() == "pcconnect":
            self.ready = True
            return
        if not self.ready:
            self.write({"evt": "err", "cmd": line.split()[0], "ok": False, "msg": "PC Connect closed"})
            return
        if line.lower() == "stop":
            self.streaming = None
            self.write({"evt": "ack", "cmd": "stop", "ok": True})
            return
        if line.startswith("cli "):
            cmd = line[4:]
            if cmd.strip() == "i2c":
                self.write({"evt": "cli", "text": "Scanning..."})
                self.write({"evt": "cli", "text": "I2C device found at address 0x28"})
            else:
                self.write({"evt": "cli", "text": cmd})
            self.write({"evt": "ack", "cmd": "cli", "ok": True})
            return
        if line.startswith("rfid.read"):
            self.streaming = "rfid"
            self.write({"evt": "ack", "cmd": "rfid.read", "ok": True})
            return
        if line.startswith("gps.read"):
            self.streaming = "gps"
            self.write({"evt": "ack", "cmd": "gps.read", "ok": True})
            return
        cmd = line.split()[0]
        self.write({"evt": "ack", "cmd": cmd, "ok": True})

    def tick(self) -> None:
        now = time.time()
        if self.streaming and now - self.last_emit >= 0.4:
            self.last_emit = now
            if self.streaming == "rfid":
                self.write({"evt": "rfid", "uid": "DEADBEEF", "type": "ISO14443A"})
            elif self.streaming == "gps":
                self.write(
                    {
                        "evt": "gps",
                        "data": True,
                        "fix": False,
                        "sats": 3,
                        "lat": 0,
                        "lon": 0,
                    }
                )
        r, _, _ = select.select([self.master], [], [], 0)
        if not r:
            return
        try:
            chunk = os.read(self.master, 1024)
        except OSError:
            chunk = b""
        if not chunk:
            return
        self.buf += chunk
        while b"\n" in self.buf:
            raw, self.buf = self.buf.split(b"\n", 1)
            self.handle(raw.decode("utf-8", errors="replace"))


def main() -> int:
    p = argparse.ArgumentParser()
    p.add_argument("--board", action="append", required=True)
    p.add_argument("--seconds", type=float, default=0, help="exit after N seconds (0 = forever)")
    p.add_argument("--unplug-after", type=float, default=0, help="close first device after N seconds")
    args = p.parse_args()

    boards = []
    for b in args.board:
        if b in ("adv", "cardputer-adv"):
            boards.append("cardputer-adv")
        elif b in ("sticks3", "stick"):
            boards.append("sticks3")
        else:
            boards.append(b)

    macs = ["AA:BB:CC:DD:EE:01", "AA:BB:CC:DD:EE:02", "AA:BB:CC:DD:EE:03"]
    sims: List[Sim] = []
    paths = []
    for i, board in enumerate(boards):
        s = Sim(board, macs[i % len(macs)])
        sims.append(s)
        paths.append(s.path)
        print(s.path, flush=True)

    os.environ["KVX_PCCONNECT_PORTS"] = ",".join(paths)
    t0 = time.time()
    try:
        while True:
            if args.seconds and time.time() - t0 >= args.seconds:
                break
            if args.unplug_after and sims and time.time() - t0 >= args.unplug_after:
                try:
                    os.close(sims[0].master)
                except OSError:
                    pass
                sims = sims[1:]
                args.unplug_after = 0
            for s in list(sims):
                s.tick()
            time.sleep(0.02)
    except KeyboardInterrupt:
        pass
    finally:
        for s in sims:
            try:
                os.close(s.master)
            except OSError:
                pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
