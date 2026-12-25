# PC Connect

**PC Connect** lets a Linux host drive kvxputer tools on **M5StickS3** and **Cardputer ADV** over USB. The device is a module hub (WiFi, BLE, IR, Sub-GHz, RFID, NFC, GPIO, GPS). The host is a Linux PC, HackberryPi CM5, or Cardputer Zero.

There are two halves:

| Half | Where | What it does |
| ---- | ----- | ------------ |
| **PC Connect app** | On the hub: home tile **PC Connect**, or **USB → PC Connect** | Runs the requested radio tool and streams JSON lines over USB. **Esc** leaves. The host can also open it with the `pcconnect` serial command. |
| **Host tools** | This folder | `pcconnect.py` is the interactive menu. `kvxctl.py` is the non-interactive CLI. Cardputer Zero also has a native Devices UI. |

Not available in the **lite** build.

---

## Requirements

- **Linux or macOS** with Python 3.8+. Windows is not supported natively (the scripts use `termios` for the serial port and keyboard).
- `pyserial` (`pip install -r requirements.txt`). Host open uses `os.open` + termios, not pyserial `Serial.open()`, so USB-Serial-JTAG does not reset the ESP32-S3.
- A **data-capable** USB cable. One or both hubs at once.
- Linux: your user in the `uucp` (Arch) or `dialout` (Debian/Ubuntu) group so you can open `/dev/ttyACM*`. Log out and back in after adding the group.
- No other program holding the port (close `pio device monitor`, Arduino serial monitor, etc.).

Devices are identified by hello **`board` + MAC**, never by `ttyACM` number.

---

## Getting the scripts onto a PC

You can clone the repo, **or** carry the scripts on a Cardputer SD card:

1. Copy this whole `PCConnect/` folder onto the microSD card (see [SD card](../README.md#sd-card)).
2. On any PC, plug in the Cardputer and open **USB → Mass Storage** (also under **Files**). The SD card shows up as a USB drive.
3. Copy the `PCConnect` folder from the drive to the PC, then eject the drive and leave Mass Storage on the Cardputer.
4. Continue with **Quick start** below.

Mass Storage and PC Connect both use the USB port, so only one can run at a time.

---

## Quick start

```bash
cd PCConnect
python3 -m pip install -r requirements.txt
```

1. Leave each hub on the **home screen**. Plug it into the host with a data cable.
2. Interactive menu:

   ```bash
   python3 pcconnect.py
   ```

   The script sends `hello`. If `ready:false`, it sends `pcconnect` and polls until PC Connect is open. You do not have to press a button on the device.
3. CLI:

   ```bash
   python3 kvxctl.py devices
   python3 kvxctl.py --device sticks3 run rfid.read --count 1 --timeout 15
   python3 kvxctl.py --device adv cli "i2c"
   python3 kvxctl.py --device adv run gps.read --timeout 60
   ```

   `--device` accepts `sticks3`, `adv` / `cardputer-adv`, or a MAC. `--port` still works. JSON lines go to stdout (with `board` and `id`); messages go to stderr. Exit 0 success, 1 error, 2 timeout. A lock file is taken per MAC so two processes can use two devices, not the same one.

4. **q** returns to the menu / quits. Pressing **Esc** on the device ends the session on both sides.

Skip discovery:

```bash
python3 pcconnect.py --port /dev/ttyACM0      # Linux
python3 pcconnect.py --port /dev/cu.usbmodem1101   # macOS
```

---

## Tools

The host only lists tools the firmware reports in hello `apps`. Typical set: `wifi.analyzer`, `ble.scan`, `gpio`, `ir.rx`, `ir.tx`, `ir.tx_raw`, `rf.rx`, `rf.rssi`, `rf.tx`, `rfid.read`, `nfc.manage`, `jam.detect`, `gps.read`, `cli`, plus evil BLE apps on full Cardputer builds.

| Menu entry | Needs | What you get on the host |
| ---------- | ----- | ------------------------ |
| **kvx wifi analyzer** | — | Per-channel airtime bars plus a live AP list. Saves a CSV to `logs/`. |
| **BLE Scan** | — | Live BLE advertiser table. |
| **Wall of Flipper** *(ext)* | — | Flipper Zero devices seen over BLE. |
| **Wall of Airtag** *(ext)* | — | AirTag / Find My trackers nearby. |
| **Skimmer Detector** *(ext)* | — | Suspicious BLE skimmer modules. |
| **GPIO** | — | Interactive console: `read`, `mode`, `set` on allowed pins. |
| **IR Receive** | IR RX | Decoded IR signals. Cardputer ADV IR RX is the Grove SCL pin (G1) and needs an external receiver. StickS3 IR RX is G42. |
| **Sub-GHz RX** | RF433R or CC1101 | Captured remote signals. |
| **Sub-GHz RSSI** | CC1101 | Live signal strength. |
| **RFID Read** | RFID2 / RC522 | Tag UID and type. |
| **NFC Toolkit** | PN532 / M5 Unit NFC | Full NFC menu (below). |
| **Jam Detect** | — | WiFi jamming / noise heuristics. |
| **GPS Read** | GPS v1.1 | `gps.read` events: no-data / no-fix / fix. StickS3 GPS is Grove UART only (RX G10 / TX G9). |

*(ext)* entries only appear on builds with `EVIL_EXTENSIONS`.

Modules (RFID, NFC, RF, IR) are picked on the device in each app's **Config**, or over `cli settings` for PaHub (`pahubEnabled`, `pahubAddr`, `pahubCh0`…`pahubCh5`).

### NFC Toolkit

The device handles the radio; the PC shows dumps, files and status.

| # | Option | Purpose |
| - | ------ | ------- |
| 1 | Live read | Continuous read; each tag shows up as it is presented. |
| 2 | Read once | Single read with full dump. |
| 3 | Emulate NDEF | Type a URL or text on the PC and the device emulates it as an NDEF tag. |
| 4 | Emulate loaded dump | Emulate a dump file from storage. |
| 5 | Write / Clone / Erase / NDEF write | Write operations on a blank or writable tag. |
| 6 | Recorded files | Browse saved dumps. |
| 7 | Lab | APDU scripts, compare file vs live tag, field presence. |
| 8 | Classic | Dictionary attack and magic-card helpers. |
| 9 | Protocols | ISO15693, DESFire, FeliCa and other protocol tools. |

---

## Simulator

```bash
python3 sim_device.py --board sticks3 --board adv
```

Prints PTY slave paths. Point hosts at them with `KVX_PCCONNECT_PORTS` (comma-separated).

---

## Logs

Results are written next to the script in `logs/`:

- `wifi.analyzer-<timestamp>.csv` and other per-session CSV files from live tables.
- `<app>.jsonl` event logs (for example `nfc.read.jsonl`).

---

## Troubleshooting

`No kvxputer device answered hello` — work through the checklist the script prints:

1. Firmware is current; `lsusb` shows **Espressif 303a:1001**.
2. The cable carries data (many charge cables don't) and you are in `uucp` / `dialout`.
3. Nothing else is holding `/dev/ttyACM*`.
4. The device is on the home screen, or PC Connect is already open. The host can send `pcconnect`.

Other messages:

- `Device left PC Connect` — Esc was pressed on the device.
- `USB connection lost` — cable unplugged or the device rebooted.
- `radio busy` / `start failed` / `module not found` / `CC1101 required` — the tool needs hardware that isn't configured.
