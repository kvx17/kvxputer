# kvxputer - **a firmware focused on flexibility** 

### **a pocket toolkit for the M5Stack Cardputer family, in one repository.**

![kvxputer boot animation](docs/boot.gif)

*Cardputer / Cardputer Adv*

![Cardputer Zero](kvxputerzero/docs/screenshots/kvxputerzero.jpeg)

*Cardputer Zero — boot screen*

![Firmware](https://img.shields.io/badge/firmware-ESP32--S3-6E56CF)
![Zero app](https://img.shields.io/badge/app-Cardputer_Zero_arm64-33CC33)
![License](https://img.shields.io/badge/license-AGPL--3.0--or--later-2B7489)



**kvxputer** is a pocket toolkit for the M5Stack Cardputer family and the HackberryPi CM5, in this one repository. Firmware and Linux apps are selected at compile time.

The **Cardputer** and **Cardputer Adv** build is ESP32-S3 firmware: a Wii-style channel menu, wireless and network tools (WiFi, BLE, Sub-GHz RF, NRF24, Infrared, RFID/NFC, GPS, FM, LoRa), USB/BLE HID and BadUSB, and a Grove module system for optional hardware. It is meant to be customized on the device: remappable shortcuts, SD themes (menu art, colors, boot animation), RGB LED effects, brightness and UI options, and a configurable startup app. Secondary PlatformIO environments also build for **M5StickS3** (button-only) and **M5Stack Tab5** (keyboard + touch; same app catalog, hosted C6 WiFi/BLE).

**[kvxputerzero](#kvxputerzero-cardputer-zero)** is the Linux app: Cardputer **Zero** (CM0, 320×170, keypad plus optional USB mouse) and **HackberryPi CM5** (720×720 touch). Same channel-home idea, as one LVGL package rather than a PlatformIO flash. CMake picks the device (`KVX_DEVICE`). Desktop emulator and arm64 `.deb` packages. Details are in the [kvxputerzero section](#kvxputerzero-cardputer-zero); the key map and install notes live in [kvxputerzero/app/README.md](kvxputerzero/app/README.md).

The project began by borrowing ideas from [Bruce](https://github.com/BruceDevices/Firmware) and [Evil-Cardputer](https://github.com/7h30th3r0n3/Evil-M5project), but its architecture, UI, module layout, and feature set have since diverged into their own thing.

> **Use responsibly.** Only on networks and devices you own or have explicit permission to test.

---

## Contents

- [Highlights](#highlights)
- [Getting started](#getting-started)
- [kvxputerzero (Cardputer Zero)](#kvxputerzero-cardputer-zero)
- [Using the device](#using-the-device)
- [Modules & Add-ons](#modules--add-ons)
- [Menus & tools](#menus--tools)
- [M5StickS3](#m5sticks3)
- [M5Stack Tab5](#m5stack-tab5)
- [Project layout](#project-layout)
- [Docs](#docs)
- [License & credits](#license--credits)

---

## Highlights

| Area | What you get |
| --- | --- |
| **Channel menu** | Wii-style 2×3 grid with the purple/green theme. |
| **Wireless toolkit** | WiFi, BLE, Sub-GHz RF, NRF24, Infrared, RFID, NFC, GPS, FM, LoRa. |
| **Customization** | Shortcuts, SD themes, RGB LED, UI colors/brightness, startup app (**Config**). |
| **NetOps** | Scanning, rogue DHCP/DNS, NTLM, WPAD, SIP, CCTV, SSH, tunnels, and related lab tools. |
| **PC Connect** | Drive WiFi/BLE/IR/RF/RFID/NFC tools from a Linux or macOS PC over one USB cable ([PC Connect](PCConnect/README.md)). |
| **Meshtastic** | Chat on Meshtastic (EU868) and list nearby nodes from the Cardputer Adv LoRa Cap. |
| **Quick search** | Press **Space** on the home grid to find any app or file. |
| **HID & BadUSB** | USB/Bluetooth HID via [kvxkeyboard](docs/HID_REMOTE.md). |
| **Universal remote** | Learn/replay Flipper-style `.ir` profiles with [kremote](docs/KREMOTE.md). |
| **Grove ecosystem** | Scroll, Joystick, PaHub, RFID, RF, IR, GPS, and more on PORT.A. |
| **Lite / StickS3 / Tab5** | Smaller flash, button-only, or Tab5 keyboard+touch builds when needed. |
| **[kvxputerzero](kvxputerzero/)** | Cardputer Zero and HackberryPi CM5 Linux app (desktop emulator + arm64 `.deb`); not ESP firmware. |

![kvxputer channel menu](docs/menu.gif)

---

## Getting started

### Requirements

- [PlatformIO](https://platformio.org/) (`pio` on PATH)
- M5Stack Cardputer or Cardputer ADV (primary); M5StickS3 or M5Stack Tab5 (+ Tab5 Keyboard) secondary
- USB data cable
- Linux: membership in `uucp` / `dialout` for serial upload

### Build

```bash
cd /path/to/kvxputer
pio run -e m5stack-cardputer
```

Lite (fewer features, smaller image):

```bash
pio run -e m5stack-cardputer-lite
```

M5StickS3:

```bash
pio run -e m5stack-sticks3
```

M5Stack Tab5:

```bash
pio run -e m5stack-tab5
```

Merged flash images land at the project root:

```text
kvxputer-m5stack-cardputer.bin
kvxputer-m5stack-sticks3.bin
kvxputer-m5stack-tab5.bin
```

Prefer those at offset `0x0`. Raw app image: `.pio/build/<env>/firmware.bin` at `0x10000`.

Optional LittleFS factory seed:

```bash
pio run -e m5stack-cardputer -t uploadfs
```

### Flash

```bash
pio run -e m5stack-cardputer -t upload
# or
pio device list
pio run -e m5stack-cardputer -t upload --upload-port /dev/ttyACM0
```

StickS3:

```bash
pio run -e m5stack-sticks3 -t upload
```

Tab5 (enter download mode: hold reset ~2s until the green LED flashes):

```bash
pio run -e m5stack-tab5 -t upload
```

esptool:

```bash
pio pkg exec -p tool-esptoolpy -- esptool --chip esp32s3 \
  --port /dev/ttyACM0 write_flash 0x0 kvxputer-m5stack-cardputer.bin
```

If upload fails, hold the shoulder button (GPIO0) while plugging USB, then retry.

```bash
pio device monitor -e m5stack-cardputer
```

### SD card

Copy the **contents** of `[tools/sd_pack/](tools/sd_pack/README.md)` to the microSD **root** so the card has `/support_files/`, `/root/themes/`, `/menu/scripts/`. Firmware checks SD first, then LittleFS.

```text
/support_files/
  companions/          companion *.bin
  wifi/                portals, wordlists, deaddrop, probes, …
  netops/              ciw, cctv, crawler, printer, responder
  infrared/profiles/   Flipper-style .ir library
  infrared/esl/        ESL bitmaps
  rf/library/          sample .sub presets (RF → Protocol Library)
  ble/  rfid/  media/
/root/themes/
/menu/scripts/         BadUSB / interpreter samples
/PCConnect/            optional: PC-side scripts to copy to any PC
```

| Source                            | Goes where                        |
| --------------------------------- | --------------------------------- |
| `tools/sd_pack/` contents         | SD card root                      |
| `PCConnect/` folder (recommended) | SD card root → `/PCConnect/`      |
| Companion `.bin`                  | SD → `/support_files/companions/` |
| `tools/build/data/support_files/` | LittleFS via `uploadfs`           |
| `kvxputer-*.bin`                  | Flash over USB                    |

**Tip: also copy the** `PCConnect/` **folder to the SD card.** Then the Cardputer carries its own PC-side scripts. On any computer:

1. Plug in the Cardputer and open **USB → Mass Storage**. The SD card appears as a USB drive.
2. Copy `PCConnect/` from the drive to the PC, then eject and exit Mass Storage.
3. Open **PC Connect** on the Cardputer and run `python3 pcconnect.py` on the PC (needs `pip install pyserial`).

You don't need the repo or an internet connection on that PC. Full guide: [PC Connect](PCConnect/README.md).

Details: [SD pack](tools/sd_pack/README.md), [Reference / storage](docs/REFERENCE.md).

---

## kvxputerzero (Cardputer Zero)

**kvxputerzero** is the [M5Stack Cardputer Zero](https://docs.m5stack.com/en/core/CardputerZero) app in this repo (Raspberry Pi CM0, Linux, 320×170). It is not the ESP32 firmware above: no PlatformIO flash and no `kvxputer-*.bin`. One package draws a Wii-style channel grid and runs the tools as in-process screens. Hardware tools need the matching cap or module; without it the app says so instead of hanging. Captures and dumps go under `~/kvxputer/`.

|                                                                                       |                                                                                     |                                                                                       |
| ------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------- |
| ![Channel home grid](kvxputerzero/docs/screenshots/channel-home.png) **Channel home** | ![Offline map](kvxputerzero/docs/screenshots/offline-maps.png) **Offline maps**     | ![Wi-Fi analyzer](kvxputerzero/docs/screenshots/wifi-analyzer.png) **Wi‑Fi analyzer** |
| ![Scientific calculator](kvxputerzero/docs/screenshots/calculator.png) **Calculator** | ![Tools catalog](kvxputerzero/docs/screenshots/tools-catalog.png) **Tools catalog** | ![Wardriving](kvxputerzero/docs/screenshots/wardriving.png) **Wardriving**            |

*Desktop-emulator screenshots at the device's real 320×170 resolution, dark theme. The hardware photo is at the top of this page.*

| | Cardputer / Adv (firmware) | Cardputer Zero (`kvxputerzero`) |
| --- | --- | --- |
| Hardware | ESP32-S3 | CM0 aarch64 Linux |
| Deliverable | PlatformIO / merged `.bin` | arm64 `.deb`, launched from APPLaunch |
| UI | TFT + matrix keyboard | LVGL at 320×170 + keypad; USB mouse on USB-A in Host mode |
| Docs | Getting started above | This section, plus the [user guide](kvxputerzero/app/README.md) |

**Desktop emulator** (try the UI on a PC):

```bash
cd kvxputerzero/app
cmake --preset linux-x86-64
cmake --build --preset linux-x86-64-dbg
./build/linux-x86-64/Debug/kvxputerzero
```

Large 720×720 profile (Hackberry layout on a PC): `cmake --preset linux-x86-64-large` then `cmake --build --preset linux-x86-64-large-dbg`. Click the 320×170 (or 720×720) app surface; right-click opens the Tab menu; the wheel scrolls.

**Install on a Cardputer Zero** (cross-build on a host — do not compile large apps on-device):

```bash
cd kvxputerzero/app
REMOTE_USER=pi REMOTE_HOST=192.168.1.42 ./deploy.sh
# on the device:
sudo apt install ./kvxputerzero_*_arm64.deb
```

Then open **kvxputerzero** from APPLaunch. A USB mouse plugs into USB-A with the Host/Slave switch on **Host** (Slave/gadget mode turns USB-A off). Keys, build dependencies, and Store publishing: [kvxputerzero/app/README.md](kvxputerzero/app/README.md). HackberryPi CM5: `cmake --workflow --preset hackberrycm5` on the device, then install `kvxputerzero-hackberry_*_arm64.deb`. Portability notes: [AUDIT.md](kvxputerzero/AUDIT.md), [WAVES.md](kvxputerzero/WAVES.md).

### On the Zero

The home grid is adjustable (columns, rows, density, short labels, hidden channels, order). Layout is `~/kvxputer/Favorites/layout.json`. A Favorites page pins tools from their menus. **Space** searches every channel and tool. **Tab** opens a control panel (Wi-Fi and Bluetooth power, brightness, volume, Settings, Customize). Hold **Esc+1+Tab+Backspace** to rearrange tiles. Hold **Esc** to quit. Boot plays a matrix rain with the KVXPUTER wordmark; any key skips it.

| Key | On the channel home |
| --- | --- |
| **Fn + F / X / Z / C** | Up / down / left / right |
| **5 / 7 / 6** | Up / down / open |
| **4 / 8** | Previous / next page |
| **Enter** | Open the selected tile |
| **Space** | Search |
| **Tab** | Control panel (hold Tab locks the keypad) |
| **Esc** | Back. Hold to quit |

### What the Zero app includes

**Wi-Fi.** Analyzer with channel bars and an SSID list (optional USB monitor adapter). Connect, Disconnect, Start WiFi AP, and AP info. Jam Detect and Deauth IDS listen and report; they do not transmit attacks. PineAP Hunter, open networks, and AP detail use the shared result table. Net Toolkit (port scan, banner, ping, dig, traceroute, curl), Scan Hosts, Listen TCP, Client TCP, SOCKS4, Telnet, LAN Watch, UPnP, and Printer tools. File Share serves the home folder on the LAN behind a login, with a QR code, and can edit a text or CSV file in the browser. WiFi Dead Drop, WireGuard, and HoneyPot. Check Handshakes, and a pointer to the launcher SSH client.

**Discovery.** Recon keeps scanning Wi-Fi and Bluetooth, tags each device from its MAC vendor and advert, and can stamp a GPS fix (save as CSV). Wardriver, Site Survey, and Wardriving Master. My Networks, plus Discovered Networks and Discovered Devices as spreadsheets you can filter, search, and copy from. The same menu reaches the BLE walls, spectrum tools, LAN Watch, Scan Hosts, Roku Remote, BadUSB Hunter, and UPnP.

**NetOps.** Network Analyzer and the shared net tools (Net Toolkit through HoneyPot and UART Shell), plus Loot Console, Check Handshakes, NTLM Clean, SMB Status, SIP OPTIONS, LDAP Read, Web Crawler, and CCTV Scan.

**BLE.** Scan, Hunter, and Sniffer. Hunter sorts by signal and shows the name or MAC, a type badge, and the vendor. Wall of Flipper, Wall of AirTag, Skimmer Detector, and Drone ID. kvxkeyboard HID over Bluetooth LE, with several host slots. Status pages for Ninebot, Amiibolink, PN532-BLE, and Chameleon (connect and read only). Disconnect.

**Ethernet and USB.** Ethernet is link status, Scan Hosts, and Network Analyzer. USB is kvxkeyboard HID (keyboard, mouse, presenter, media remote, clicker, jigglers, push-to-talk, system shortcuts) with the USB switch on Slave, using USB-C2. USB Mass Storage turns the Cardputer into a removable drive: SD card or disk images, FAT images, copy files in, and download a bootable ISO from the Mountable catalog. BadUSB Hunter lists host-side USB devices and flags HID keyboards.

**GPS.** Wardriving for Wi-Fi, BLE, or both, with a live table and WiGLE CSV export. Site Survey and a GPX tracker. Config for Cap GPS or Unit GPS v1.1, NMEA path, baud, status, and the captures folder. Desktop builds show that no GPS is attached.

**RF, nRF24, LoRa, and FM.** Sub-GHz (CC1101 cap): status, spectrum, listen, record `.sub`, library and replay, send a code, and a carrier test. No jammer and no bruteforce. nRF24: info, status, spectrum, listen, and send a payload. LoRa (SX1262 cap): status, chat, antenna check, frequency, and username, plus Meshtastic nodes and chat over USB when a radio is attached. FM (Si4713): status, broadcast, stop, and spectrum. World Radios plays internet stations from Radio Browser: search by name, place, or tag, browse countries, pick a station on a globe, and keep favorites.

**Infrared.** Use, Learn, Browse, Read, and Favorites. Learn walks through scan, test, name, and save as a Flipper `.ir` file (NEC and raw). On a saved remote: copy, cut, paste, rename, rescan, and delete. Config for the library folder and the onboard transmitter and receiver. TV-B-Gone, TagTinker ESL, IR carrier, and Roku Remote.

**RFID and NFC.** RFID (ST25 or PN532): status, read, scan a UID, and load or save dumps. NFC: read, emulate, write, scan, load, and erase, with dumps under `~/kvxputer/nfc/`. Classic (dictionary, magic, dump editor, reader detect, MFKey), tag types (ISO15693, DESFire, Ultralight-C, FeliCa, forced type), NDEF tools, a lab (APDU script, compare dumps, field poll), parsers (Amiibo, transit, ePassport, Picopass / iCLASS, NFC e-ink), and companions (EMV, SRIX, Amiibolink, PN532 over BLE or UART, Chameleon). Config for Auto, ST25, or PN532, plus wiring help and MIFARE keys.

**Files, Camera, and Gallery.** Files browses home and mounts. Tab opens Open, Copy, Cut, Paste, Rename, Edit, Delete, and Properties. Text files open in an editor (Esc or Tab there is Save, Save as, and Close). CSV files open as a sheet you can scroll, sort, search, and edit. Camera is a live preview with film-style filters; stills go to Pictures and video is MJPEG AVI. QR Scan reads a code in the viewfinder. Gallery browses pictures with zoom and pan.

**Scripts and PC Connect.** Run allowlisted scripts from `~/kvxputer/scripts/`. PC Connect explains what the host needs, browses the bundled scripts, and exports them for a Cardputer running PC Connect.

**Clock, Charge, Level, Weather, and PDA.** Clock has a digital face, a countdown timer (presets, optional repeat), a chronometer with laps, and a searchable world clock. Charge is a battery face with color themes, date, a compact calendar, and cached weather. Level is a bubble level, angle finder, and compass. Motion shows acceleration, a magnitude trace, shake detection, and an impact log. Weather uses Open-Meteo (current, hourly, daily, up to ten cities). PDA holds notes, memos, a to-do list, a calendar, contacts, alarms, a world clock, and the scientific calculator. Tab on the PDA hub opens an encrypted vault for notes.

**Multimedia.** Media Player, World Radios, Guitar Chords (fretboard, strum, progressions, capo, key helper, tuner), Metronome, an Audio screen (level meter, 32-band spectrum, note tuner, short recorder), Microphone, and shortcuts back to Gallery and Camera.

**Tools.** Scientific calculator and engineering calculators (network, electronics, radio, cyber, data, GPS, general), plus Vendor MAC Search and life counters for Yu-Gi-Oh, Magic, and Truco. Codec and hash, password generator, TOTP, and a combo list tool. QR codes, barcodes, and QR Scan. Dictionary is an offline WordNet lookup; language packs download over Wi-Fi, and flashcards review a pack or a word list. Timer, chronometer, counter, and Matrix. Flashlight and a keyboard tester. Tone Dialer, Morse, and Text to SAM. MQTT client and LLM chat. Drone ID, an iButton hint, and system info.

**Modules.** Cap Probe, I2C and bus scan, Unit Scroll, UART Shell, and PaHub scan. Companion bins, iButton read, PN532Killer over UART, UART LLM, and a joystick presence check.

**Config.** Theme colors, brightness, dim time, and sound. Home layout, shortcuts, and power (reboot or shut down). About shows links, then host, OS, CPU, memory, disk, battery, and network.

---

## Using the device

### Main menu

The home screen is a **2×3 channel grid**. The green footer shows the selected app.

| Key             | Action                        |
| --------------- | ----------------------------- |
| `;` / `,`       | Move up / left                |
| `.` / `/`       | Move down / right             |
| Enter           | Open selected app             |
| ``` / Backspace | Back                          |
| Unit Scroll     | Rotate = select, press = open |

Tiles map to WiFi, Discovery, NetOps, BLE, RF, Infrared, RFID, NFC, Files, and the other apps below. Some appear only when the hardware or build flag is present (LoRa Cap, FM Si4713, Ethernet, `EVIL_EXTENSIONS`, non-lite).

### G0 (shoulder button)

On Cardputer / Adv, the side **G0** button (GPIO0 — same as the download/boot button) is a global shortcut. Behavior depends on **tap** vs **hold**:

| Action                        | What happens                                                                                                                                                                                                                                                                           |
| ----------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **Tap** (release before ~3 s) | **Fake-off** — blanks the display and turns the status LED off. The device stays awake; Wi‑Fi/BLE/apps keep running. Tap **G0** again to wake the screen (restores brightness). In **Charge**, tap blanks the panel but keeps a dim (~20%) battery-colored LED on (purple at 95–100%). |
| **Hold** (≥ 3 s)              | **Force home** — escapes the current app/submenu and returns to the main channel grid (fires once per hold; keep holding does not spam). If the screen was fake-off, it wakes first.                                                                                                   |

Notes:

- Fake-off is not deep sleep. For full sleep use **Config → Power → Deep Sleep**.
- G0 is also used for flashing: hold G0 while plugging USB if upload fails (bootloader mode).
- StickS3 does not use this Cardputer G0 fake-off / force-home path; see [M5StickS3](#m5sticks3) for its tap/hold button map.

### Home grid keyboard

On the main channel grid (Cardputer / Adv):

| Keys                                                    | What happens                         |
| ------------------------------------------------------- | ------------------------------------ |
| **Space**                                               | Quick search (apps; Tab toggles files) |
| **FN +** `;`                                            | Brightness up 5% (5–100%)            |
| **FN +** `.`                                            | Brightness down 5% (5–100%)          |
| **FN +** `,`                                            | Volume down 5% (0–100)               |
| **FN +** `/`                                            | Volume up 5% (beep at the new level) |
| **FN + Space**                                          | Mute (volume 0%)                     |
| **backtick + Ctrl + Backspace + Space** (all four held) | Open **Mainscreen Shortcuts**        |

`;` `.` `,` `/` without FN still move the tile cursor. App letter shortcuts are unchanged.

**Quick search:** type to filter the app catalog; empty shows the last 4 launches. `;` ****`.` ****`,` ****`/` move the list (up/down/page); **FN+**`;` ****`.` ****`,` ****`/` type those characters. **FN+1–4** opens that ranked result, **Enter** launches the selection, **Esc** closes. **Tab** switches to file name search under LittleFS `/` and SD `/kvxputer/` (progressive, capped).

---

## Modules & Add-ons

Hardware plugs into Grove **PORT.A** unless noted. On Cardputer / Adv, PORT.A is **SDA=G2**, **SCL=G1**, plus 5V and GND. Do **not** use Adv system I2C (G8/G9 — keyboard bus) for Grove modules.

On-device setup lives under **Modules**. Domain-specific pin/module picks live under each app's **Config** (RFID Module, RF Module, IR pins, GPS baud, …).

**Conflict rule:** do not share PORT.A between a Grove CC1101/SPI RF stack and PaHub/I2C RFID at the same time.

### Quick map

| Add-on                                                                | Interface             | Serves                                 | Setup                                    |
| --------------------------------------------------------------------- | --------------------- | -------------------------------------- | ---------------------------------------- |
| [Unit Scroll](https://docs.m5stack.com/en/unit/UNIT-Scroll)           | I2C `0x40`            | Global navigation                      | **Modules → Unit Scroll**                |
| [Unit Joystick2](https://docs.m5stack.com/en/unit/Unit%20Joystick2)   | I2C `0x63`            | Global navigation                      | **Modules → Unit Joystick**              |
| [Unit PaHub v2.1](https://docs.m5stack.com/en/unit/Unit-PaHub%20v2.1) | I2C mux `0x70`–`0x77` | Multiplexes Grove units                | **Modules → PaHub**                      |
| [Unit RFID2](https://docs.m5stack.com/en/unit/rfid2)                  | I2C `0x28`            | **RFID** read/write/clone              | **RFID → Config → Module**               |
| PN532 (Elechouse / ITEAD)                                             | I2C or SPI            | **RFID** + NDEF emulate                | **RFID → Config → Module** + Wiring help |
| RC522                                                                 | SPI                   | **RFID** read/write                    | **RFID → Config → Module**               |
| ST25R3916                                                             | SPI or I2C            | **RFID** + emulate                     | **RFID → Config → Module**               |
| M5 RF433T / RF433R                                                    | Grove GPIO            | **RF** TX/RX (simple)                  | **RF → Config**                          |
| CC1101                                                                | SPI (+ GDO on Grove)  | **RF** full toolkit                    | **RF → Config → RF Module**              |
| NRF24L01(+)                                                           | SPI (+ CE on Grove)   | **NRF24**                              | Auto / pin config on some boards         |
| M5 IR Mod / Grove IR                                                  | Grove GPIO            | **Infrared**                           | **Infrared → Config**                    |
| GPS module                                                            | UART on Grove         | **GPS** wardriving / tracker           | **GPS → Config**                         |
| Adafruit Si4713                                                       | I2C                   | **FM** broadcast                       | Board flag `FM_SI4713`                   |
| W5500 Ethernet                                                        | SPI                   | **Ethernet**                           | SPI CS shared with Grove SPI stack       |
| Cardputer Adv LoRa Cap                                                | Onboard SX1262 + GPS  | **LoRa** chat, Meshtastic; **GPS**     | Present when `HAS_LORA_CAP`              |
| Mic (SPM1423 / INMP441)                                               | Onboard / board pins  | **Tools → Microphone**                 | Board mic flags                          |
| Chameleon Ultra                                                       | BLE                   | **RFID → Chameleon**                   | Power on companion, then open app        |
| Amiibolink                                                            | BLE                   | **RFID → Amiibolink**                  | Power on companion, then open app        |
| PN532 BLE / PN532Killer                                               | BLE or UART           | **RFID → PN532 BLE / UART**            | Pair / wire UART                         |
| Companion ESP sketches                                                | Separate MCU          | CSI Radar, FindMy, ChatMesh, C5 Serial | Flash from PC; bins on SD                |

### Input: Unit Scroll

Rotary encoder + press for menu navigation.

1. Plug into PORT.A (or a PaHub channel assigned to Scroll).
2. Boot probes `0x40`; if missing, keyboard-only continues.
3. **Modules → Unit Scroll** — status, reconnect, invert direction, test screen.
4. Rotate to move selection; press to open / confirm.

### Input: Unit Joystick2

Analog stick for navigation on supported builds (`UNIT_JOYSTICK2`).

1. Plug into PORT.A or a PaHub channel.
2. **Modules → Unit Joystick** — status / reconnect.

### Hub: Unit PaHub v2.1

PCA9548A mux that splits one PORT.A into **six** Grove channels. Off by default.

1. Plug PaHub into PORT.A. Set DIP address (`0x70`–`0x77`, default `0x70`).
2. **Modules → PaHub** — enable, set or auto-detect address, assign channels, scan.
3. Supported channel assignments: **RFID2**, **NFC (PN532 I2C)**, **Unit Scroll**, **Joystick2**, **RF433R**.
4. When RFID2/NFC channels are assigned, **RFID → Config → RFID Module** can select **M5 RFID2 (chN)** and **NFC → Config → NFC Module** can select **M5 Unit NFC (chN)** / **PN532 on I2C (chN)**.

### RFID / NFC readers

RFID and NFC are separate menus (Flipper-style). Pick the reader under each channel’s own Config:

- **RFID → Config → RFID Module** — Unit RFID2 / RC522 (`rfidModule`)
- **NFC → Config → NFC Module** — PN532 / ST25 (`nfcModule`)

On-device pinouts: **Wiring help** in the matching Config menu.

| Module                           | Chip      | Menu | Choice              | Emulate                 | Apps                                                 |
| -------------------------------- | --------- | ---- | ------------------- | ----------------------- | ---------------------------------------------------- |
| M5 Unit RFID2                    | WS1850S   | RFID | M5 RFID2            | No                      | RFID read/write/clone; no emulate                    |
| RC522                            | MFRC522   | RFID | RC522 on SPI        | No                      | RFID read / write / clone                            |
| [M5 Unit NFC](https://docs.m5stack.com/en/unit/Unit_NFC) (U216) | ST25R3916 | NFC  | **M5 Unit NFC**     | Yes                     | Full NFC tools (I2C `0x50` on PORT.A)                |
| Elechouse PN532 V3 / ITEAD PN532 | PN532     | NFC  | PN532 on I2C or SPI | Yes (NDEF / T4T limits) | Full NFC tools + on-the-fly Emulate NDEF             |
| ST25R3916 (SPI boards)           | ST25R3916 | NFC  | ST25R3916 SPI       | Yes                     | NFC read / write / emulate (non-lite)                |

**M5 Unit NFC on Cardputer (recommended for Unit NFC)** — select **NFC → Config → NFC Module → M5 Unit NFC** (not PN532). Grove PORT.A: VCC 5V, GND, SDA, SCL. I2C address `0x50`.

**PN532 I2C on Cardputer Adv**

| PN532 | Cardputer Adv | Grove  |
| ----- | ------------- | ------ |
| VCC   | 5V            | red    |
| GND   | GND           | black  |
| SDA   | G2            | yellow |
| SCL   | G1            | white  |

| Board            | Switches        | Module       |
| ---------------- | --------------- | ------------ |
| Elechouse V3     | CH1 ON, CH2 OFF | PN532 on I2C |
| ITEAD / Katranji | SET0 H, SET1 L  | PN532 on I2C |

**PN532 SPI (advanced):** shared SPI with SD; CS on G1 (`GROVE_SCL`). Do not run I2C NFC on PORT.A at the same time. Then **NFC → Config → NFC Module → PN532 on SPI**.

**Typical workflows:**

- **On-the-fly Emulate NDEF** (PN532/ST25): **NFC → Emulate NDEF** → pick content (URL, text, Wi-Fi, …) → arm radio. No blank tag required.
- **Read / write:** Module → Read tag → Save `.rfid` under `support_files/rfid/` → Emulate or Write.
- **Save as file:** compose NDEF → pick card type → save dump for later Load.

### Sub-GHz RF: RF433 and CC1101

| Module             | How                                                | Apps                                                                        |
| ------------------ | -------------------------------------------------- | --------------------------------------------------------------------------- |
| M5 RF433T / RF433R | Single-wire Grove TX/RX                            | **RF** scan/copy, basic send                                                |
| CC1101             | SPI bus + GDO0 (often Grove SDA); CS on shared SPI | **RF** spectrum, RAW record, Sub-GHz presets, jammer, bruteforce, waterfall |

1. Wire the module (CC1101 commonly via microSD SPI sniffer + Grove GDO).
2. **RF → Config** — RF Module, frequency, TX/RX pins.
3. Open **RF** tools (Scan/copy, Spectrum, Record RAW, …).

PaHub can host **RF433R** on a channel; do not combine that with a CC1101 occupying the same PORT.A SPI/Grove wiring.

### NRF24

NRF24L01(+) on the shared SPI stack (CE often on Grove SDA, CS on SPI SS).

| Serves    | Apps                                         |
| --------- | -------------------------------------------- |
| **NRF24** | Information, Spectrum, MouseJack, NRF Jammer |

Some boards expose **NRF24 → Config pins** (legacy vs shared SPI).

### Infrared

| Module                                            | How                        | Apps                                                                                |
| ------------------------------------------------- | -------------------------- | ----------------------------------------------------------------------------------- |
| Built-in IR LED                                   | Board TX pin               | kremote, TV-B-Gone, Custom IR, IR Read, jammer                                      |
| [M5 Unit IR](https://docs.m5stack.com/en/unit/ir) | Grove yellow TX / white RX | kremote Settings (Cardputer / Unit / Both); other IR apps via **Infrared → Config** |

StickS3 enables EXT 5V while the Infrared menu is open for Grove IR power.

### GPS

UART GPS on Grove (TX/RX selectable under **GPS → Config**).

| Serves  | Apps                                                                   |
| ------- | ---------------------------------------------------------------------- |
| **GPS** | Wardriving (WiFi / BLE / both), GPS Tracker, Wardriving Master *(ext)* |

Set baud rate to match the module (common: 9600 / 115200).

### FM (Si4713)

Adafruit Si4713 FM transmitter when the board build defines `FM_SI4713` (Cardputer does).

| Serves | Apps                                                  |
| ------ | ----------------------------------------------------- |
| **FM** | Broadcast live/reserved, stop, FM spectrum, Hijack TA |

### Ethernet (W5500)

SPI Ethernet module on the shared SPI CS line.

| Serves       | Apps                                      |
| ------------ | ----------------------------------------- |
| **Ethernet** | Scan Hosts, DHCP Starvation, MAC Flooding |

### LoRa Cap (Cardputer Adv)

Bundled SX1262 LoRa when `HAS_LORA_CAP` is set.

| Serves   | Apps                                                               |
| -------- | ------------------------------------------------------------------ |
| **LoRa** | Chat, Meshtastic, Antenna Check, settings, username, frequency     |

The LoRa Cap also carries a GPS. **GPS → Config → GPS Source** picks **Auto (Cap then Grove)**, **Cap LoRa-1262**, or **Unit GPS (Grove)**; **Configure LoRa Cap** sets GPS 115200 baud (RX15/TX13), the SX1262 at 868 MHz, and turns the antenna switch on.

#### Meshtastic

**LoRa → Meshtastic** talks to real Meshtastic devices (phones, T-Beams, Heltecs, …) on the same channel.

| Entry        | What it does                                                                                                                                  |
| ------------ | --------------------------------------------------------------------------------------------------------------------------------------------- |
| **Chat**     | Channel chat. **Enter** types a message, `;` / `.` scroll, **Esc** leaves. "Send failed / duty" means the radio is busy or the duty-cycle limit was hit; wait and retry. |
| **Nodes**    | Nodes heard so far: short name / ID, SNR, seconds since last heard. The top line shows your own name, node ID, frequency, and preset.          |
| **Settings** | Modem preset (**LongFast** default, LongSlow, MediumSlow, MediumFast), channel name, PSK (**Default (AQ==)** or a hex key), short name (4 chars), long name. **Apply radio** restarts the radio with the new values. |

- Region is fixed to **EU868** in this release.
- With the default channel and PSK you join the public LongFast mesh. To talk privately, set the same channel name and hex PSK on every device.
- Your node announces itself periodically so it shows up in other nodes' lists. The default name is `kvxputer xxxx` (last bytes of the MAC).
- Settings are saved to the LoRa settings file on LittleFS.

#### Antenna Check

**LoRa → Antenna Check** samples RSSI with the Cap's antenna switch on and off and reports **Antenna connected**, **RF energy present**, or **Antenna looks open**. Use it before transmitting to make sure an antenna is attached.

### Microphone

Onboard SPM1423 (Cardputer) or INMP441 on boards that define the mic pins.

| Serves                 | Apps                                             |
| ---------------------- | ------------------------------------------------ |
| **Tools → Microphone** | Spectrum, Record (WAV to `support_files/media/`) |

### Wireless RFID companions

No Grove required — BLE/UART companions:

| Device             | Open                  | Role                              |
| ------------------ | --------------------- | --------------------------------- |
| Chameleon Ultra    | **RFID → Chameleon**  | Dump / emulate via Chameleon BLE  |
| Amiibolink         | **RFID → Amiibolink** | Amiibo upload / UID modes         |
| PN532 over BLE     | **RFID → PN532 BLE**  | HF/LF tools without wiring PORT.A |
| PN532Killer (UART) | **RFID → PN532 UART** | UART-attached PN532Killer         |

### Companion ESP firmwares

Separate sketches in `[tools/companions/](tools/companions/README.md)`. **Not** part of Cardputer flash. Build/upload from a PC, copy `.bin` to SD `/support_files/companions/`, list under **Modules → Companions**.

| Env                        | Hardware | Serves                    |
| -------------------------- | -------- | ------------------------- |
| `companion-csi-beacon`     | ESP32-S3 | **WiFi → CSI Radar**      |
| `companion-findmy`         | ESP32-S3 | **BLE → FindMyEvil**      |
| `companion-chatmesh-relay` | ESP32    | **NetOps → EvilChatMesh** |
| `companion-c5-unified`     | ESP32-C5 | **WiFi → ESP32C5 Serial** |
| `companion-c5-802154`      | ESP32-C5 | **WiFi → ESP32C5 Serial → 802.15.4 Sniff** (Zigbee/Thread channels) |

`companion-c5-802154` is a separate image from `companion-c5-unified`; flash the one that matches the submenu you want to use.

```bash
pio run -e companion-csi-beacon
pio run -e companion-c5-unified -t upload
```

---

## Menus & tools

**(ext)** = needs `-DEVIL_EXTENSIONS=1` (on for Cardputer full, off for lite).
**(lite off)** = missing from `m5stack-cardputer-lite`.

### WiFi

| Tool                                      | Purpose                                                                                                                                                   |
| ----------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **Connect to Wifi**                       | Join an AP as STA.                                                                                                                                        |
| **Start WiFi AP**                         | SoftAP for portals and labs.                                                                                                                              |
| **File Share**                            | WPA2 AP or existing Wi‑Fi file browser (SD/LittleFS); portal login on device. Also under Files.                                                           |
| **Turn Off WiFi**                         | Tear down STA/AP.                                                                                                                                         |
| **AP info**                               | Connected-network details (STA).                                                                                                                          |
| **Wifi Atks**                             | Target AP, Karma, Beacon SPAM, Deauth Flood, Enhanced Deauth. Target mode: Information, Deauth, Handshake capture, Clone Portal, Deauth+Clone (± verify). |
| **Evil Portal**                           | Captive portal from SD/LittleFS HTML; logs credentials.                                                                                                   |
| **NetCut**                                | Disrupt/select clients on the local segment.                                                                                                              |
| **Listen TCP / Client TCP** *(lite off)*  | Raw TCP listen or outbound client.                                                                                                                        |
| **SOCKS4 Proxy** *(lite off)*             | SOCKS4 proxy (default port 1080).                                                                                                                         |
| **TelNET / SSH** *(lite off)*             | Telnet / SSH clients.                                                                                                                                     |
| **Sniffer** *(lite off)*                  | 802.11 capture / PCAP-style dumps.                                                                                                                        |
| **Channel Analyzer** *(lite off)*         | Channel occupancy view.                                                                                                                                   |
| **Jam Detect** *(lite off)*               | Heuristic jamming / noise detection.                                                                                                                      |
| **Deauth IDS** *(lite off)*               | Per-BSSID deauth/disassoc counts + SD log.                                                                                                                |
| **PineAP / Rogue AP Hunter** *(lite off)* | Multi-SSID BSSIDs + same-SSID twin APs (`t` toggles).                                                                                                     |
| **LAN Watch** *(lite off)*                | Gateway MAC/IP/DNS change alerts while STA.                                                                                                               |
| **Scan Hosts** *(lite off)*               | ARP host discovery on the Wi‑Fi LAN.                                                                                                                      |
| **Wireguard** *(lite off)*                | WireGuard tunnel.                                                                                                                                         |
| **Responder** *(lite off)*                | LLMNR/NBT-NS style responder for hash labs.                                                                                                               |
| **Net Toolkit** *(lite off)*              | Port scan + banners, ping, dig, curl-lite (STA).                                                                                                          |
| **Kvxgotchi** *(lite off)*                | Pwnagotchi-inspired grid companion UI.                                                                                                                    |
| **WiFi Pass Recovery** *(lite off)*       | Offline helpers against captured material.                                                                                                                |
| **Probes** *(ext)*                        | Probe SSID lists / spear content.                                                                                                                         |
| **Handshakes** *(ext)*                    | Handshake Master — collect/manage PCAPs.                                                                                                                  |
| **Wall Of Flipper** *(ext)*               | Flipper-oriented Wi‑Fi wall.                                                                                                                              |
| **WiFi Dead Drop** *(ext)*                | Covert file drop (`wifi/deaddrop/`).                                                                                                                      |
| **Open Wifi Checker** *(ext)*             | Find open / weak networks.                                                                                                                                |
| **Aircrack** *(ext)*                      | On-device helpers against stored captures.                                                                                                                |
| **CSI Radar** *(ext)*                     | CSI sensing (pair with CSI companion).                                                                                                                    |
| **ESP32C5 Serial** *(ext)*                | Dual-radio link to ESP32-C5 companion.                                                                                                                    |
| **Config**                                | MAC, AP creds, hidden SSID scan, etc.                                                                                                                     |

See [WiFi / raw frames](docs/WIFI_P0_AND_RAW_FRAMES.md).

### Discovery

Shortcuts to tools tagged as discovery in the app catalog (sniffer, analyzers, wardriving, Wall of Flipper/Airtag, CSI Radar, UPnP, CCTV, …). Same code as the home menus — Discovery is quick access only.

### NetOps

| Tool                                     | Purpose                                                 |
| ---------------------------------------- | ------------------------------------------------------- |
| **SSH** *(lite off)*                     | SSH client.                                             |
| **Scan Hosts** *(lite off)*              | ARP discovery.                                          |
| **Listen TCP / Client TCP** *(lite off)* | Raw TCP.                                                |
| **Responder** *(lite off)*               | Name-service poisoning / hash collection.               |
| **Net Toolkit** *(lite off)*             | Port scan + banners, ping, dig, curl-lite (STA).        |
| **Loot Console** *(lite off)*            | Unified portal / responder / EAP loot browser + export. |
| **Reverse Shell** *(lite off)*           | Reverse shell / web-shell helper.                       |
| **mDNS Poison** *(ext)*                  | Spoof Bonjour/mDNS answers (lab).                       |
| **SMB Enum** *(ext)*                     | SMB/NetBIOS port probe + share-name helpers.            |
| **IPv6 RA** *(ext)*                      | ICMPv6 Router Advertisement lab helper.                 |
| **Web Crawler** *(ext)*                  | HTTP crawl with SD wordlists.                           |
| **Reverse TCP Tunnel** *(ext)*           | Reverse tunnel for a local service.                     |
| **DHCP Starvation** *(ext)*              | Exhaust DHCP pools.                                     |
| **Rogue DHCP** *(ext)*                   | Rogue DHCP (STA/AP variants).                           |
| **Switch DNS** *(ext)*                   | DNS redirect for MITM/portal labs.                      |
| **Network Hijacking** *(ext)*            | Gateway/route hijack helpers.                           |
| **WPAD Abuse** *(ext)*                   | WPAD / proxy autodiscovery abuse.                       |
| **NTLMv2** *(ext)*                       | Crack/clean NTLMv2 hashes.                              |
| **UART Shell** *(ext)*                   | Serial shell bridge.                                    |
| **Printer Tools** *(ext)*                | Network printer discovery/abuse.                        |
| **HoneyPot** *(ext)*                     | Lightweight honeypot listeners.                         |
| **EvilChatMesh** *(ext)*                 | Mesh chat (optional relay companion).                   |
| **SIP Toolkit** *(ext)*                  | VoIP/SIP lab tools.                                     |
| **CCTV Toolkit** *(ext)*                 | CCTV stream / credential helpers.                       |
| **SSDP Poisoner** *(ext)*                | SSDP/UPnP discovery poisoning.                          |
| **SkyJack** *(ext)*                      | Wi‑Fi drone control experiments.                        |
| **UPnP Tools** *(ext)*                   | UPnP/IGD enumeration.                                   |
| **LDAP Dump** *(ext)*                    | LDAP enumeration.                                       |
| **Autodiscover Abuse** *(ext)*           | Exchange Autodiscover lab.                              |
| **CIW Zeroclick** *(ext)*                | CIW helpers (assets on SD).                             |
| **EAP Identity Sniff** *(ext)*           | Capture EAP Identity on Wi‑Fi.                          |

### BLE

| Tool                                                   | Purpose                                                                                             |
| ------------------------------------------------------ | --------------------------------------------------------------------------------------------------- |
| **kvxkeyboard HID** *(lite off)*                       | Bluetooth HID remote (keyboard, media, mouse, presenter, jiggler, PTT). [Docs](docs/HID_REMOTE.md). |
| **Media / Keyboard / Presenter (legacy)** *(lite off)* | Older single-purpose HID entry points.                                                              |
| **BLE Scan** *(lite off)*                              | Scan advertisers.                                                                                   |
| **iBeacon** *(lite off)*                               | Advertise as iBeacon.                                                                               |
| **Bad BLE** *(lite off)*                               | DuckyScript over BLE. [Docs](docs/HID_BADUSB.md).                                                   |
| **BLE Spam**                                           | Spoofed/noisy BLE advertisements.                                                                   |
| **BLE Suite** *(lite off)*                             | Multi-tool BLE utilities.                                                                           |
| **Ninebot** *(lite off)*                               | Scooter BLE experiments.                                                                            |
| **BLE Sniffer** *(lite only)*                          | Lite-build sniffer.                                                                                 |
| **BLE Name Flood** *(ext)*                             | Flood name advertisements.                                                                          |
| **Wall Of Airtag** *(ext)*                             | AirTag / Find My wall.                                                                              |
| **FindMyEvil** *(ext)*                                 | Find My experiments (keys on SD; optional companion).                                               |
| **Skimmer Detector** *(ext)*                           | Suspicious BLE skimmer heuristics.                                                                  |

### RF (Sub-GHz)

Needs RF433 and/or CC1101 — see [Modules & Add-ons](#modules--add-ons).

| Tool                                            | Purpose                                |
| ----------------------------------------------- | -------------------------------------- |
| **Scan/copy**                                   | Capture and replay remotes.            |
| **Record RAW** *(lite off)*                     | Raw Sub-GHz captures.                  |
| **Custom SubGhz** *(lite off)*                  | Send presets from storage.             |
| **Protocol Library** *(lite off)*               | Browse and send known `.sub` presets from `support_files/rf/library/` (samples: gate, car fob, doorbell) and your own `rf/presets`. |
| **Spectrum**                                    | Live spectrum.                         |
| **RSSI / SquareWave / Spectogram** *(lite off)* | Alternate visualizations.              |
| **Listen** *(lite off)*                         | Audio listen path when speaker exists. |
| **Bruteforce** *(lite off)*                     | Protocol brute helpers.                |
| **Jammer** *(lite off)*                         | Continuous TX jammer.                  |
| **Config**                                      | Module, frequency, pins.               |

### NRF24

| Tool                       | Purpose                                          |
| -------------------------- | ------------------------------------------------ |
| **Information**            | Probe NRF24 status.                              |
| **Spectrum**               | 2.4 GHz channel view.                            |
| **MouseJack** *(lite off)* | Research against vulnerable 2.4 GHz HID dongles. |
| **NRF Jammer**             | Jam selected channels.                           |

### Infrared

| Tool                          | Purpose                                                                  |
| ----------------------------- | ------------------------------------------------------------------------ |
| **kvxputer universal remote** | **kremote** — learn/save/replay `.ir` profiles. [Docs](docs/KREMOTE.md). |
| **TV-B-Gone**                 | Common TV power-off blasts.                                              |
| **Custom IR**                 | Play codes from SD `infrared/profiles/`.                                 |
| **IR Read**                   | Capture unknown remotes.                                                 |
| **IR Jammer** *(lite off)*    | Frequency-adjustable jammer.                                             |
| **TagTinker ESL** *(ext)*     | Electronic shelf-label tools.                                            |
| **Config**                    | TX/RX pins and repeats.                                                  |

### RFID

RFID2 / RC522 (13.56 MHz basics) and 125 kHz. NFC tools live under **NFC** with a separate module picker.

| Tool                              | Purpose                                       |
| --------------------------------- | --------------------------------------------- |
| **Read / Scan / Load / Erase**    | Tag-O-Matic with RFID2 or RC522.              |
| **Read 125kHz** *(lite off)*      | LF RFID125 path.                              |
| **Config**                        | RFID Module (RFID2 / RC522) and wiring help.  |

### NFC

13.56 MHz PN532 / **M5 Unit NFC (ST25R3916)** tools — see [Modules & Add-ons](#modules--add-ons). Separate from **RFID** (RFID2/RC522/125 kHz). Behavior inspired by Flipper NFC / mfkey / NFC Maker; reimplemented on kvxputer drivers (no Flipper source).

Top menu stays short: **Read / Scan / Load / Erase**, then **Classic…**, **Tags…**, **NDEF tools…**, **Lab…**, **Parsers…**, **Companions…**, **Config**.

| Tool / submenu                    | Purpose                                                        |
| --------------------------------- | -------------------------------------------------------------- |
| **Read / Scan / Load / Erase**    | Tag-O-Matic dump and file workflows (NFC module).              |
| **Classic…**                      | Detect Reader *(lite off)*, MFKey *(lite off)*, dict attack, Magic wizard, dump editor. Nonces under `/support_files/rfid/nonces/`. Unit NFC I2C has no IRQ — harvest can be slow or empty. |
| **Tags…**                         | ISO15693 inventory/blocks, DESFire browser, Ultralight-C auth (`ulc_keys.txt`), FeliCa services, forced-type read. |
| **NDEF tools…**                   | Write/emulate NDEF, records (+ Show QR), memory/chip, lock/PWD/format, single APDU, save dump. Compose includes Android App record and multi-record URI append. |
| **Lab…**                          | APDU scripts (`/support_files/rfid/apdu/`), compare file vs live tag, field presence poll. |
| **Parsers…**                      | Amiibo dump write/emulate *(lite off)*, transit heuristics *(lite off)*, ePassport BAC probe *(lite off, own documents only)*, Picopass/e-ink honest stubs. |
| **Companions…**                   | EMV, SRIX, Amiibolink, PN532 BLE/UART *(lite off)*, Chameleon. |
| **Config**                        | NFC Module (PN532 / Unit NFC ST25) and wiring help.            |

Post-read Tag-O-Matic actions (NFC domain) also offer Compare, Magic write, Detect Reader, and Dict retry. Flipper `.nfc` save/load works on ST25 and PN532.

### GPS

| Tool                          | Purpose                                                              |
| ----------------------------- | -------------------------------------------------------------------- |
| **Wardriving**                | Scan WiFi, BLE, or both with GPS and log WiGLE-format CSV. Submenu also has **View Captures** and **WD Config**. |
| **Site Survey** *(lite off)*  | Channel airtime × GPS CSV under `/kvxputer/app/WdBoth/survey_*.csv`. |
| **Wardriving Master** *(ext)* | Multi-device collector mode.                                         |
| **GPS Tracker** *(lite off)*  | Tracks / simple map HTML.                                            |
| **Config**                    | GPS Source (Auto / LoRa Cap / Grove), baud rate, UART pins, Configure LoRa Cap. |

**Wardriving details**

- **Live screen:** GPS status (`not connected` / `detecting location` / `fix OK`), rows logged, WiFi/BLE counts, unique devices, sweeps, distance. Logs go to SD if present, otherwise LittleFS.
- **Summary** on exit: file name, rows, unique count, distance, bytes on disk, and a warning if the file looks too small (SD write problem).
- **View Captures:** browse saved sessions in `/kvxputer/app/WdBoth/` and open any network for SSID, BSSID, auth, and first-seen details.
- **WD Config** (saved per device):
  - *GPS & quality:* GPS log mode, minimum satellites, accuracy threshold (m), GMT offset.
  - *Scanning:* scan mode, active/passive dwell, scan delay, country code, TX power.
  - *Privacy:* MAC rotate interval, MAC OUI spoof.
  - *Alerts:* beep on new AP, on blocked (excluded) device, on geofence hit.
  - *WiGLE upload:* auto-upload on launch when your **Upload SSID** (home Wi‑Fi) is in range, Wi‑Fi password, gzip, delete after upload, minimum sweeps before a session counts (thin sessions are quarantined).
  - *Other:* stats CSV, **Clear exclude lists**, **Save**.

### USB

| Tool                                             | Purpose                                                                                       |
| ------------------------------------------------ | --------------------------------------------------------------------------------------------- |
| **PC Connect** *(lite off)*                      | Control radio tools from a PC over USB with `PCConnect/pcconnect.py`. [Docs](PCConnect/README.md). Also a home-grid tile. |
| **kvxkeyboard HID** *(lite off)*                 | USB HID remote.                                                                               |
| **BadUSB** *(lite off)*                          | DuckyScript over USB.                                                                         |
| **USB Keyboard / Clicker (legacy)** *(lite off)* | Older HID helpers.                                                                            |
| **USB U2F** *(when USB_as_HID)*                  | U2F gadget experiments.                                                                       |
| **BadUSB Hunter** *(OTG, lite off)*              | USB host profiler: plug a suspicious USB device into the Cardputer to see if it acts like a BadUSB keyboard. |
| **Mass Storage** *(OTG)*                         | Expose SD/FS as a USB disk (handy for copying `PCConnect/` to a PC).                          |

**PC Connect in short:** open **PC Connect** on the Cardputer (screen shows `Link: waiting`), then on a Linux/macOS PC run `python3 pcconnect.py` from the `PCConnect/` folder. The script finds the device and offers WiFi analyzer, BLE scan, IR receive/send, Sub-GHz RX/RSSI, RFID read, a full NFC toolkit, GPIO console, and Jam Detect (plus Wall of Flipper / Airtag / Skimmer on full builds). Results stream to the PC terminal and logs land in `PCConnect/logs/`. **Esc** on the Cardputer ends the session.

### Files

| Tool                     | Purpose                                |
| ------------------------ | -------------------------------------- |
| **SD Card / LittleFS**   | Browse and manage files.               |
| **WebUI**                | HTTP file manager over Wi‑Fi.          |
| **File Share**           | Browser-based file manager for phones/PCs, password-protected. |
| **Connect** *(lite off)* | Send/receive files and commands between two kvxputer devices over ESP-NOW. |
| **Mass Storage**         | Same MSC expose as USB.                |

**File Share** lets any phone or PC browse, download, and upload files on the SD card / LittleFS from a web browser, with no app needed.

1. **Files → File Share** (or **WiFi → File Share**). First set credentials if you like: **Set AP SSID**, **Set AP password** (min 8 chars), **Set portal user**, **Set portal pwd** (min 4 chars).
2. **Start**, then pick a mode:
   - **Create AP** — the Cardputer makes its own WPA2 network. Scan the QR on screen to join from a phone.
   - **Use WiFi** — share over the Wi‑Fi you are already connected to (connect first under **WiFi → Connect to Wifi**).
3. Open the URL shown on screen and log in with the portal user/password.

On the share screen:

| Key                  | Action                                                                                         |
| -------------------- | ---------------------------------------------------------------------------------------------- |
| **Space**            | Show / hide the passwords                                                                      |
| **Enter**            | Open the transfer log (uploads, downloads, logins)                                             |
| Next (`/` or `.`)    | Cycle screens: info → Wi‑Fi join QR → URL QR (**Use WiFi** mode has only info → URL QR)        |
| **Esc**              | Stop sharing. During an upload it asks first: **Enter** stops the upload, **Esc** keeps going |

The info screen shows the SSID, URL, portal user, connected clients, and the last transfer. WebUI and File Share cannot run at the same time.

### Scripts *(lite off)*

Run `.bjs` scripts from `/menu/scripts/` (SD preferred). **Load…** to browse. Can be set as startup app under Config.

### Tools

| Tool                            | Purpose                                                                                                                                                                                                                                                                                                                                                                                                                                           |
| ------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **Calculator**                  | Scientific calculator: `+ - * / ^ %`, trig/logs, `pi`/`e`/`ans`, DEG/RAD; letter shortcuts (`s`/`c`/`t`…), Fn overlay; Esc/`clear, fn+Ok exit;`*`multiplies (drawn as green`x`),` x `solves linear equations (`2x=4`).                                                                                                                                                                                                                            |
| **Calculators**                 | Quick engineering/IT calculators: Subnet, Base converter, Byte units, Resistor color, LED resistor, Voltage divider, Baud bit-time, dBm and power, Epoch, Temp/Length/AWG, Bitmask, CRC, Units, Ohm's law, Voltage drop, Motor, Gas law, Flow and pipe. |
| **Media Player** *(speaker)*    | Browse audio on SD/`support_files/media/audio` and play via the built-in audio pipeline (MP3/WAV/FLAC/AAC/OPUS/MOD/RTTTL).                                                                                                                                                                                                                                                                                                                        |
| **PDA** *(lite off)*            | Pocket Device Assistant with a Wii-style channel hub: Notes, Memos, To-Do, Calendar, Contacts, Alarms, World Clock, and Calculator. Data lives under `support_files/pda/`. Cardputer uses a physical-keyboard caret editor; boards without a keyboard keep the on-screen pad. Calendar: `[]` / Fn+←→ month, Fn+↑↓ year, arrows day. Settings (timezone, shortcuts, LED, …) mirror to SD `/kvxputer/userSettings.json` when an SD card is mounted. |
| **QRCodes**                     | Built-in and custom QR codes. Defaults lead with [https://github.com/kvx17/kvxputer](https://github.com/kvx17/kvxputer), then softAP Wi‑Fi and Rickroll.                                                                                                                                                                                                                                                                                          |
| **TOTP** *(lite off, keyboard)* | Authenticator codes; device-bound store under `/kvxputer/totp/`.                                                                                                                                                                                                                                                                                                                                                                                  |
| **Codec / Hash** *(lite off)*   | Base64/hex/URL + MD5/SHA1/SHA256 of text or SD file.                                                                                                                                                                                                                                                                                                                                                                                              |
| **MQTT** *(lite off)*           | Connect / subscribe / publish (ESP-IDF mqtt client).                                                                                                                                                                                                                                                                                                                                                                                              |
| **Bus Scanner**                 | Grove I2C scan (+ PaHub) and SPI pin map (Modules).                                                                                                                                                                                                                                                                                                                                                                                               |
| **Microphone**                  | Spectrum and WAV record.                                                                                                                                                                                                                                                                                                                                                                                                                          |
| **iButton** *(lite off)*        | 1-Wire iButton read/write.                                                                                                                                                                                                                                                                                                                                                                                                                        |
| **LLM Chat** *(ext)*            | Stream chat to a configured LLM endpoint.                                                                                                                                                                                                                                                                                                                                                                                                         |

### Clock / Charge

| Tool       | Purpose                                                                                                                                                                                                                            |
| ---------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **Clock**  | Full-screen clock; submenu opens Timer.                                                                                                                                                                                            |
| **Charge** | Charge-friendly UI. Up/Down steps panel brightness 0–100% (0% blanks the panel). LED stays a solid 20% battery color unless L toggles it off. S / G0 sleep the panel only. USB + charge switch off shows “Flip the charge switch”. |

### Config

| Section                            | Purpose                                                 |
| ---------------------------------- | ------------------------------------------------------- |
| **Display & UI**                   | Brightness, dim, orientation, colors, theme, shortcuts. |
| **LED Config**                     | RGB color / effect / brightness.                        |
| **Audio Config** *(lite off)*      | Beeps / speaker options.                                |
| **System Config**                  | Clock/NTP, language, network creds, startup app, sleep. |
| **Power**                          | Sleep and power helpers.                                |
| **Install App Store** *(lite off)* | Seed JS app-store script if missing.                    |
| **Dev Mode**                       | Extra developer toggles.                                |
| **About**                          | Device / build info.                                    |

![kvxputer RGB LED effects](docs/led.gif)

*RGB LED*

### Board-gated menus

| Menu         | Needs                 | Tools                                  |
| ------------ | --------------------- | -------------------------------------- |
| **LoRa**     | LoRa Cap / board LoRa | Chat, Meshtastic *(LoRa Cap)*, Antenna Check, settings, username, frequency |
| **FM**       | Si4713                | Broadcast, spectrum, Hijack TA         |
| **Ethernet** | W5500                 | Scan hosts, DHCP starvation, MAC flood |

---

## M5StickS3

Same `src/` tree; board HAL under `tools/porting/boards/m5stack-sticks3/`.

|               | Cardputer                              | StickS3                                                        |
| ------------- | -------------------------------------- | -------------------------------------------------------------- |
| Input         | Full keyboard (+ optional Unit Scroll) | Side: tap = next, hold = previous. Main: tap = OK, hold = back |
| USB / BLE HID | Yes                                    | Yes (button / on-screen entry)                                 |
| IR            | TX + Grove                             | TX/RX onboard; EXT 5V in Infrared menu                         |
| Artifact      | `kvxputer-m5stack-cardputer.bin`       | `kvxputer-m5stack-sticks3.bin`                                 |

Cardputer Adv extras (TCA8418 path, LoRa Cap, Scroll/PaHub defaults) stay off on StickS3.

## M5Stack Tab5

Same `src/` tree; board HAL under `tools/porting/boards/m5stack-tab5/`. Boot, M5GFX 1280×720, Tab5 Keyboard, touch, Grove, and SD match milestone 1. The app catalog matches Cardputer. BLE is the hosted-C6 GAP backend; raw WiFi inject / promiscuous / CSI / GATT HID fail closed with a named message.

|                | Cardputer                                 | Tab5                                                                                          |
| -------------- | ----------------------------------------- | --------------------------------------------------------------------------------------------- |
| Input          | Onboard keyboard (+ optional Unit Scroll) | Tab5 Keyboard (Character mode) + touch (tap tile / swipe L/R / 3s hold Esc)                   |
| Channel grid   | 2×3 (6 per page)                          | 3×6 (18 per page)                                                                             |
| Display        | 240×135 ST7789                            | 1280×720 MIPI (ST7123 / ST7121 / ILI9881C via M5GFX)                                          |
| IR / RF / RFID | Onboard + Grove                           | Grove PORT.A (G53/G54); EXT 5V in Infrared menu                                               |
| WiFi / BLE     | Full NimBLE-Arduino + raw TX              | Same menus. Hosted C6 GAP scan/adv and STA/AP. Raw TX, promiscuous, CSI, GATT HID fail closed |
| Artifact       | `kvxputer-m5stack-cardputer.bin`          | `kvxputer-m5stack-tab5.bin`                                                                   |

Pin matrix: `[tools/porting/boards/m5stack-tab5/connections.md](tools/porting/boards/m5stack-tab5/connections.md)`.

---

## Project layout

| Path                                              | Purpose                                   |
| ------------------------------------------------- | ----------------------------------------- |
| `src/root/`                                       | Core: UI, config, HAL, storage, net       |
| `src/menu/<domain>/`                              | One folder per main-menu app              |
| `tools/build/data/`                               | LittleFS factory seed                     |
| `tools/build/embedded_resources/`                 | Assets compiled into firmware             |
| `platformio.ini`, `tools/porting/boards/`, `lib/` | Build and board porting                   |
| `docs/`                                           | Architecture, feature maps, HID/IR guides |
| `tools/sd_pack/`                                  | Copy-to-SD assets                         |
| `tools/companions/`                               | Extra-ESP companion sketches              |
| `PCConnect/`                                      | PC-side Python host for **PC Connect**    |
| `kvxputerzero/`                                   | Cardputer Zero / Hackberry CM5 app        |
| `resources/`                                      | Gitignored local reference only           |

---

## Docs

- [Architecture](docs/ARCHITECTURE.md)
- [Feature map](docs/EVIL_FEATURE_MAP.md)
- [Reference / storage](docs/REFERENCE.md)
- [SD pack](tools/sd_pack/README.md)
- [PC Connect](PCConnect/README.md)
- [kvxputerzero (Cardputer Zero)](kvxputerzero/README.md) · [user guide](kvxputerzero/app/README.md)
- [Companion firmware](tools/companions/README.md)
- [WiFi / raw frames](docs/WIFI_P0_AND_RAW_FRAMES.md)
- [kvxkeyboard HID](docs/HID_REMOTE.md)
- [HID / BadUSB](docs/HID_BADUSB.md)
- [kremote IR](docs/KREMOTE.md)
- [QA matrix](docs/QA_MATRIX.md)

---

## License & credits

**AGPL-3.0-or-later.** See [LICENSE](LICENSE) and [NOTICE](NOTICE).

Maintained at [github.com/kvx17/kvxputer](https://github.com/kvx17/kvxputer).

Do you like or enjoy this project? You can support me by [buying me a coffee!](https://buymeacoffee.com/kvx17)

!["Buy Me A Coffee"](https://www.buymeacoffee.com/assets/img/custom_images/orange_img.png)

Early ideas came from Bruce (BruceDevices) and Evil-Cardputer (7h30th3r0n3); upstream notices remain where applicable, and the combined distribution is AGPL-3.0 because of the Bruce lineage. The project has since grown into its own codebase and direction.

Use responsibly: only on networks and devices you own or have explicit permission to test.