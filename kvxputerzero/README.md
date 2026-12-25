<div align="center">

# kvxputerzero - a hacker's multi-tool kit

**The kvxputer toolkit as a native Cardputer Zero app, and as a HackberryPi CM5 build.**

A Wii-style **3×2 channel launcher** (purple tiles, green selection) and the full Cardputer tool set —
Wi‑Fi, NetOps, BLE, Sub‑GHz, NRF24, LoRa, FM, Infrared, Ethernet, GPS, RFID, NFC, Files, Scripts and
everyday utilities — in one arm64 package, running on the Zero's Linux image instead of an ESP32.

[![Platform](https://img.shields.io/badge/platform-Cardputer_Zero_arm64-6E56CF)](#install-on-cardputer-zero)
[![Interface](https://img.shields.io/badge/UI-LVGL_320x170-33CC33)](#screenshots)
[![License](https://img.shields.io/badge/license-AGPL--3.0--or--later-2B7489)](../LICENSE)

</div>

> **Use responsibly.** Only on networks and devices you own or have explicit permission to test.

On launch the app plays a matrix rain with the **KVXPUTER** wordmark for five seconds; press any key to skip (the same animation is under **Tools → Matrix**). The keyboard layout, the desktop emulator and the cross-compile steps are in [`app/README.md`](app/README.md).

---

## Contents

- [Highlights](#highlights)
- [Screenshots](#screenshots)
- [Using the app](#using-the-app)
- [Channels and tools](#channels-and-tools)
- [SSH CLI](#ssh-cli)
- [Run on a PC (desktop emulator)](#run-on-a-pc-desktop-emulator)
- [Install on Cardputer Zero](#install-on-cardputer-zero)
- [HackberryPi CM5 build](#hackberrypi-cm5-build)
- [Where things live](#where-things-live)
- [License](#license)

---

## Highlights

| Area | What you get |
| --- | --- |
| **Channel menu** | A 3×2 grid across several pages; the footer shows the selected channel and the page (`1/4`). |
| **Discovery** | The Cardputer ADV discovery set — BLE scan, Wall of Flipper, Wall of AirTag, spectrum, wardrive, and the rest this port ships. |
| **Wireless toolkit** | Wi‑Fi analyzer, BLE scan and walls, Cap radios (CC1101, NRF24, SX1262, Si4713), Infrared, RFID, and a full NFC channel. |
| **Everyday tools** | Scientific and engineering calculators, codec, passwords, TOTP, PDA, media, clock, charge, camera, and gallery. |
| **PC Connect** | Live USB hub for StickS3 and/or Cardputer ADV, plus bundled Python host scripts. |
| **SSH CLI** | `kvxputerzero-cli` runs the same tools from a terminal when the screen app is closed. |

---

## Screenshots

Captured from the desktop emulator at the device's real **320×170** resolution, dark theme.

<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/screenshots/channel-home.png" width="320" alt="Channel home grid"><br>
      <sub><b>Channel home</b> — Wii-style 3×2 grid, paged</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/screenshots/offline-maps.png" width="320" alt="Offline map of Buenos Aires"><br>
      <sub><b>Offline maps</b> — pan/zoom OSM vector tiles with GPS</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="docs/screenshots/wifi-analyzer.png" width="320" alt="Wi-Fi channel analyzer"><br>
      <sub><b>Wi&#8209;Fi analyzer</b> — per-channel bars, AP / DHCP / ARP tabs</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/screenshots/calculator.png" width="320" alt="Scientific calculator"><br>
      <sub><b>Calculator</b> — scientific expressions, <code>ans</code>, DEG/RAD</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="docs/screenshots/tools-catalog.png" width="320" alt="Tools catalog list"><br>
      <sub><b>Tools catalog</b> — searchable list of every instrument</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/screenshots/wardriving.png" width="320" alt="Wardriving menu"><br>
      <sub><b>Wardriving</b> — log Wi&#8209;Fi/BLE to GPS, review on the map</sub>
    </td>
  </tr>
  <tr>
    <td align="center" colspan="2">
      <img src="docs/screenshots/kvxputerzero.jpeg" width="480" alt="Cardputer Zero running the kvxputerzero boot screen"><br>
      <sub><b>On the Cardputer Zero</b> — boot screen</sub>
    </td>
  </tr>
</table>

---

## Using the app

Open **kvxputerzero** from APPLaunch, or run `kvxputerzero` in a shell on the device. The graphical app needs the framebuffer; over SSH use the [CLI](#ssh-cli) instead.

### Channel home

The bottom bar is the Cardputer Zero **4 5 6 7 8** row.

| Key | On the channel home | Inside a menu |
| --- | --- | --- |
| **4 / 8** | Previous / next page | **4** back, **8** home |
| **5 / 7** | Up / down | Up / down |
| **6** | Open the channel | Select |
| **Fn + F / X / Z / C** | Up / down / left / right | Same. Menus also accept those keys without Fn |
| **Enter** | Open | Activate |
| **Space** | Search menus and tools | Activate |
| **Esc** | — | Back one screen |
| **Hold Esc** for 3 seconds | Quit the app. The bar appears after 1 second | Quit the app. The bar appears after 1 second |
| **Hold Tab** for 3 seconds | Blank the display and lock the keys. The device stays on. Press any two keys, then hold Enter. The bar appears after 1 second | Same |
| **Fn+H** | Keyboard help | Keyboard help |
| **Fn+J** | Screenshot | Screenshot |

**Shift** is uppercase. **Sym** is the blue symbol on a key (**Sym+B** is `.`, **Sym+V** is `,`, **Sym+N** is `/`). **Fn** is the orange shortcut. Number keys stay digits so **4–8** keep driving the bar.

Settings, PDA data, scans, and radio prefs live under `~/.config/kvxputerzero/`.

---

## Channels and tools

**Radios & wireless:** [WiFi](#wifi) · [Discovery](#discovery) · [NetOps](#netops) · [BLE](#ble) · [RF](#rf-cap-cc1101) · [NRF24](#nrf24) · [LoRa](#lora-cap-sx1262) · [FM](#fm-si4713) · [Infrared](#infrared) · [Ethernet](#ethernet) · [USB](#usb)
**Sensing & data:** [GPS](#gps) · [RFID](#rfid) · [NFC](#nfc)
**System & utilities:** [Files](#files) · [Camera](#camera) · [Gallery](#gallery) · [Scripts](#scripts) · [PC Connect](#pc-connect) · [Clock / Charge](#clock--charge) · [AI](#ai) · [Tools](#tools) · [Modules](#modules) · [Config](#config)

Cap radios (RF, NRF24, LoRa, FM, NFC) need the matching Cardputer Cap fitted and the user in the `spi`, `i2c`, and `gpio` groups. Do not hot-plug a Cap. Optional bus overrides, one path per file:

| File under `~/.config/kvxputerzero/` | Bus |
| --- | --- |
| `spi_cc1101.txt` | CC1101 |
| `spi_nrf24.txt` | NRF24 |
| `spi_sx1262.txt` | SX1262 |
| `i2c_si4713.txt` | Si4713 |
| `i2c_pn532.txt` | PN532 |

Cap radios default to `/dev/spidev0.1` (CE1). Cap NFC (ST25R3916) shares that SPI, with soft-CS on GPIO22 and IRQ on GPIO23.

### WiFi

Onboard scan goes through `nmcli`. A USB adapter in monitor mode is optional and only used when you pick it.

> **Red-team tools** (the bold capture/attack entries here and in NetOps/BLE) run their
> Linux counterpart **as root** behind the admin-password prompt. Press **Fn+H** inside any
> tool for full instructions — controls, an example, and the exact tool/adapter it needs.
> Use only on networks and devices you are authorized to test.

| Tool | Purpose |
| --- | --- |
| **WiFi Analyzer** | Channel bars and SSID list. **F/X** pick a channel, **Z/C** change dwell, **Enter** lists APs on that channel, **L** lists all APs, **K** locks or hops (monitor mode), **E** exports CSV, **Esc** back. |
| **Monitor adapter** | Choose onboard Wi‑Fi or a USB stick that can do monitor mode. Saved in `wifi_monitor_iface`. |
| **Connect / Disconnect / Start WiFi AP / AP info** | Join or leave a network, start or stop a hotspot (`nmcli`), and show the current AP. |
| **Jam Detect** | Channel airtime bars with a threshold alert. USB monitor adapter preferred for live airtime. |
| **Deauth IDS** | Count-only view of deauth/disassoc frames (USB monitor adapter). Detection only. |
| **Net Toolkit** | Port scan, banners, ping, and small lookups while associated. |
| **Scan Hosts** | Hosts on the local network. |
| **Listen TCP / Client TCP** | Raw TCP listen or outbound client. |
| **SOCKS4 Proxy** | SOCKS4 proxy. |
| **TelNET** | Telnet client. |
| **File Share** | Browser file access to the device over Wi‑Fi. |
| **WiFi Dead Drop** | Leave or pick up a file on the LAN. |
| **LAN Watch** | Watch the gateway and DNS while associated. |
| **PineAP Hunter** | Look for rogue multi-SSID access points. |
| **Open networks** | Open and weak networks from the last scan. |
| **AP detail** | Details for one access point. |
| **Roku Remote** | Device list, then a D-pad remote. Also under Infrared. |
| **WireGuard** | Tunnel helper. |
| **Printer Tools** | Network printer discovery. |
| **UPnP list** | UPnP devices on the LAN. |
| **HoneyPot** | Lightweight listeners. |
| **SSH (launcher)** | Opens the system SSH client. |
| **Wall Of Flipper** | Flipper Zero devices seen over BLE. |
| **Check Handshakes** | Inspect captured handshake files. |
| **Change MAC** | Set the active interface MAC (random or a given value) via `ip link`. Root. |
| **Sniffer** | Live `tcpdump` on the monitor adapter (802.11) or the active interface. Root. |
| **Handshake / PMKID** | Capture WPA handshakes and PMKIDs (hashcat 22000) with `hcxdumptool`; no deauth. Saved to `/tmp/kvxputerzero-captures`. Monitor adapter + root. |
| **Evil Portal** | Rogue open AP + captive login page that logs posted credentials (`hostapd`/`dnsmasq`/`python3`). AP-capable adapter + root. |
| **Pass Recovery** | List this device's saved Wi‑Fi networks and PSKs (NetworkManager). Root. |
| **Probes** | Passive 802.11 probe-request capture (`tcpdump`). Monitor adapter + root. |
| **Kvxgotchi** | Pwnagotchi-style passive WPA harvester — a mood face + capture stats, same `hcxdumptool` backend. Monitor adapter + root. |

USB monitor capture uses `/usr/lib/kvxputerzero/kvxputerzero-wifimon`. The `.deb` sets that helper up on install.

**Roku Remote keys:** **F/X/Z/C** are the D-pad, **Enter** is Select, **Backspace** is Back. **4** Vol−, **5** Rew, **6** Play, **7** FF, **8** Vol+. Tap **Esc** to switch Remote and Keyboard; hold **Esc** to leave. **S** search, **Q** Home, **M** mute, **I** info, **G** replay, **A** apps, **B** audio status, **P** power, **R** find remote, **D** devices, **H** help.

### Discovery

Discovery tools, matching the Cardputer ADV catalog: BLE Scan, BLE Hunter, Wall Of Flipper, Wall Of AirTag, Skimmer Detector, WiFi Analyzer, Jam Detect, Deauth IDS, PineAP Hunter, LAN Watch, Scan Hosts, Open networks, Roku Remote, BadUSB Hunter, RF Spectrum, NRF Spectrum, WD Both, Site Survey, Wardriving Master, and UPnP Tools. **Enter** opens the one you highlight. Search from the channel home (Space) finds these and every other menu item.

### NetOps

LAN tools that do not need a radio menu of their own. Several entries are the same code as under WiFi.

| Tool | Purpose |
| --- | --- |
| **Net Toolkit / Scan Hosts / Listen TCP / Client TCP / SOCKS4 / TelNET** | Same as under WiFi. |
| **File Share / Printer Tools / UPnP list / HoneyPot / SSH (launcher)** | Same as under WiFi. |
| **UART Shell** | Serial shell on a UART you pick. |
| **Loot Console** | Browse captured portal, responder, and hash files. |
| **Check Handshakes** | Handshake files. |
| **NTLM Clean** | Clean up NTLM hash captures. |
| **SMB Status** | Read-only SMB/NetBIOS probe. |
| **SIP OPTIONS** | SIP OPTIONS probe. |
| **LDAP Read** | LDAP read against a server you name. |
| **Responder** | LLMNR/NBT-NS/mDNS poisoning + NTLMv2 capture (`responder`). Root. |
| **Reverse Shell** | Connect-back root shell to a `host:port` listener via bash `/dev/tcp`. |
| **Reverse Tunnel** | Expose a device-local port on a remote host via `ssh -R` (key auth). |
| **EAP Identity Sniff** | Passive 802.1X EAPOL capture (`tcpdump`). Root. |
| **SSDP Poisoner** | Spoof SSDP/UPnP discovery to a fake page (`evil-ssdp`). Root. |
| **SMB Enum** | SMB shares/users/policy recon (`enum4linux`/`smbclient`). Root. |
| **Switch DNS** | Point the device resolver at a chosen DNS server. Root. |
| **Network Hijack** | ARP-MITM a victim ↔ gateway with IP forwarding on (`arpspoof`). Root. |
| **Rogue DHCP** | Serve rogue DHCP leases handing out your gateway/DNS (`dnsmasq`). Root. |
| **IPv6-RA MITM** | Advertise this host as the default IPv6 router (`fake_router6`; not a flood). Root. |

### BLE

Scan and identify nearby advertisers. Raw advertisements come from `/usr/lib/kvxputerzero/kvxputerzero-blescan` (set up by the package install).

| Tool | Purpose |
| --- | --- |
| **BLE Scan** | Nearby advertisers. |
| **BLE Hunter** | Follow one device. |
| **BLE Sniffer** | Advertisement detail view. |
| **Wall Of Flipper** | Flipper Zero BLE advertisements. |
| **Wall Of Airtag** | AirTag / Find My advertisements. |
| **Skimmer Detector** | Heuristics for BLE skimmer modules. |
| **Drone ID (BLE)** | Only drones: `DRONE` broadcasts Bluetooth Remote ID (OpenDroneID); `DRONE?` is a guess from a drone maker's MAC. Wi-Fi Remote ID is not scanned. Recon and Wardrive use the same badges. |
| **Disconnect** | Drop the current BLE session. |
| **kvxkeyboard HID** | The Zero as a Bluetooth LE keyboard, mouse, presenter and media remote. Same app as under **USB**. |
| **Ninebot / Amiibolink / PN532-BLE / Chameleon Status** | Companion status: connect and read. They do not clone those devices. |
| **iBeacon** | Advertise an Apple iBeacon frame via `btmgmt` (prompts UUID / major / minor). Root. |

### RF (Cap CC1101)

Sub-GHz tools for the CC1101 Cap. There is no jammer and no bruteforce.

| Tool | Purpose |
| --- | --- |
| **Cap Status** | Is the CC1101 answering on SPI. |
| **Spectrum** | Live RSSI across the band. |
| **Listen** | Demodulated listen. |
| **Record RAW** | Capture a remote into a `.sub` file. |
| **Replay / Custom** | Send a capture or a custom frame. |
| **Protocol Library** | Browse and send known `.sub` presets. |
| **Send Test** | Short test transmission. Confirm before it transmits. |

### NRF24

NRF24L01 on the Cap SPI bus. There is no MouseJack and no jammer.

| Tool | Purpose |
| --- | --- |
| **Information** | What the module reports. |
| **Module Status** | SPI presence. |
| **Spectrum** | 2.4 GHz channel view. |
| **Listen** | Receive payloads. |
| **Send Payload** | Transmit one payload. |

### LoRa (Cap SX1262)

| Tool | Purpose |
| --- | --- |
| **Cap Status** | SX1262 presence and antenna switch. |
| **Chat** | Text chat on the configured frequency. |
| **Antenna Check** | RSSI with the antenna path on and off. |
| **Frequency / Username** | Radio frequency and the name other nodes see. |
| **Meshtastic** | Nodes and chat over a Meshtastic USB serial port (Phone API, or line mode when `lora/mesh_mode.txt` is `text`). |

Meshtastic prefs live in `~/.config/kvxputerzero/lora/`: `mesh_port.txt` (for example `/dev/ttyACM0`), optional `mesh_baud.txt`, and `mesh_mode.txt`. The Cap GPS UART (`/dev/serial0`) is not the mesh port.

### FM (Si4713)

| Tool | Purpose |
| --- | --- |
| **Information / Module Status** | I2C presence of the Si4713. |
| **Broadcast** | Transmit on a chosen FM frequency. |
| **Stop** | End the transmission. |
| **Spectrum** | RSSI across the FM band. |

### Infrared

Onboard IR is TX GPIO12 and RX GPIO13. The library is Flipper-style `.ir` files.

| Tool | Purpose |
| --- | --- |
| **Use** | Send a saved remote. |
| **Learn** | Capture a button into the library. |
| **Browse** | Walk the `.ir` library. |
| **Read** | Show an unknown code as it arrives. |
| **Favorites** | Pinned remotes. |
| **Config** | Library folder and a TX/RX pin test. |
| **TV-B-Gone** | Common TV power codes. |
| **TagTinker ESL** | Electronic shelf-label helpers. |
| **IR Carrier** | Raw carrier output. |
| **Roku Remote** | Same remote as under WiFi. |

### Ethernet

| Tool | Purpose |
| --- | --- |
| **Link status** | Onboard Ethernet link, address, and gateway. |
| **Scan Hosts** | Hosts on the Ethernet LAN. |

### USB

| Tool | Purpose |
| --- | --- |
| **kvxkeyboard HID** | Keyboard, mouse, presenter, and media remote over USB or BLE (see the USB section below). |
| **BadUSB Hunter** | Host-side look at plugged-in USB devices. Flags HID keyboard interfaces. Does not emulate a keyboard. |

### GPS

Wardriving needs a GPS: the LoRa Cap’s GPS or a Unit GPS v1.1 on Grove. Both use `/dev/serial0` at 115200. Unit GPS turns on Grove UART and 5V and prefers raw NMEA over gpsd. Cap GPS turns on `ext_5v_out`. If Unit GPS shares the Grove port with Unit Scroll, disable `scrolld`’s Grove setup. The desktop emulator has no GPS.

| Tool | Purpose |
| --- | --- |
| **Wardriving** | **Scan WiFi**, **Scan BLE**, or **Scan Both** into a live table and a WiGLE CSV. **View Captures** opens saved sessions. **WD Config** holds scan, quality, and upload options. **Wardriving Master** is a stub. |
| **Site Survey** | Channel airtime with a GPS fix. |
| **GPS Tracker** | A track written as GPX. |
| **Config** | Hardware (`cap` or `unit_v11` in `gps/hardware.txt`), source, NMEA path, baud, live status, captures folder. |

### RFID

A thin UID channel on the Cap ST25 or an optional PN532. Full card tools are under **NFC**.

| Tool | Purpose |
| --- | --- |
| **Module Status** | Which reader answered. |
| **Read / Scan** | UID and card type. |
| **Load / Save** | Dump files for that UID. |

### NFC

Same shape as the Cardputer ADV NFC menu. The reader is the Cap ST25R3916 (on the Cap coil, not the RP-SMA) or an optional PN532. Dumps go to `~/.config/kvxputerzero/nfc/` as `.nfc` and `.rfid`.

The top menu stays short: **Module Status**, **Read Tag**, **Emulate Tag**, **Write Tag**, **Scan tags**, **Load file**, **Erase data**, then the submenus.

| Submenu | What is inside |
| --- | --- |
| **Classic...** | Dict attack, NFC Magic, dump editor. Detect Reader and MFKey are stubs. |
| **Tags...** | ISO15693, DESFire browser, FeliCa services, forced-type read. Ultralight-C is a stub. |
| **NDEF tools...** | Write, emulate, read records, save as file, memory dump, chip info, lock, password, format, one NFC command. |
| **Lab...** | APDU script, compare a file to a live tag, field poll. |
| **Parsers...** | Amiibo, transit parse, ePassport (your own documents), Picopass / iCLASS, NFC e-ink. |
| **Companions...** | Read EMV (PN532), SRIX, Amiibolink, PN532 BLE, PN532 UART, Chameleon. |
| **Config** | Module (Auto / ST25 / PN532), wiring help, add a MIFARE key. |

### Files

| Tool | Purpose |
| --- | --- |
| **Browse** | Home and mounts. Text preview. Delete asks first. |
| **File Share (Wi-Fi)** | Opens the Wi‑Fi File Share tool. |

### Camera

Live preview. On the desktop build the screen is labeled Simulation. On the device it uses V4L2 or CSI when a camera is present.

**H/J** or left/right change the filter. Up/down change brightness. **Enter** or **6** takes a still (`~/Pictures/DCIM/Camera`). **R** records MJPEG AVI (`~/Videos/Camera`). **G** cycles framing guides. **1** hides the chrome.

**P** opens a Photo-Booth-style 3×3 filter grid (paged across all filters; arrows pick, Enter applies). **N** starts a WiFi web remote: a phone on the same network / the Cardputer's hotspot opens the shown `http://<ip>:<port>/` page for a live preview and shutter / filter / record buttons. The shutter and self-timer play tones and flash the screen (toggle **Sounds** in Settings). **Settings — press S** also configures a **multi-exposure** mode (2–9 shots blended in linear light with a film shoulder, plus grain and film-strength `k`): you take each shot by hand — every shutter press adds one frame (`shot 2/3 — tap again`) and the blend is saved on the last one. While multi-exposure is on an **ME ×N** badge stays in the corner. **M** cycles a coverage **mask** that blacks out part of each frame (left/right/top/bottom half, a centre circle/square/star or their inverted forms) so the sensor records nothing there and a later exposure fills it cleanly — ideal for split or framed double exposures; the mask edge is feathered so the two exposures fuse without a hard seam (**Mask fade** in Settings sets how soft, from a hard edge to very soft), and on any shape mask up/down resize it. Settings also covers photo/video size, quality, folders and the self-timer.

### Gallery

Stills under `~/Pictures` (JPEG and PNG), including subfolders. **Enter** opens one photo with zoom and pan (**5/7** zoom). **1** hides the chrome. **8** jumps to the Camera. **Esc** goes back.

### Scripts

| Tool | Purpose |
| --- | --- |
| **Local scripts** | Run scripts from the allowlist in `~/.config/kvxputerzero/scripts/`. |
| **PC Connect scripts** | Browse the bundled Python host. |
| **PC Connect how to** | Short instructions for the host script. |

### PC Connect

This channel is the live hub client. StickS3 and/or Cardputer ADV plug in over USB; the Zero scans hello identity (`board` + MAC), opens PC Connect if needed, and runs the tools those devices report.

| Tool | Purpose |
| --- | --- |
| **Devices** | Scan USB, list board / ID / tools, run a tool on one or both devices. Esc stops the active tool. |
| **How to use** | Leave each hub on the home screen, plug it in, open Devices. The host can send `pcconnect`. |
| **What you need** | StickS3 and/or Cardputer ADV (full build), a data cable, `uucp`/`dialout`. Native UI needs no Python. |
| **Browse scripts** | Read the bundled `pcconnect.py`, `kvxctl.py`, `protocol.py`, and `apps/`. |
| **Export to config** | Copy that tree to `~/.config/kvxputerzero/pcconnect/` so you can move it to a PC. |

The bundled copy is [`app/assets/pcconnect/`](app/assets/pcconnect/README.md).

### Clock / Charge

| Channel | Purpose |
| --- | --- |
| **Clock** | Full-screen clock. **Enter** opens the Timer. |
| **Charge** | Charge-style face, color cycle, backlight steps. |

### AI

Local models on the Cardputer Zero (download and chat without another PC), plus the existing remote URL client.

| Entry | What it does |
| --- | --- |
| **Code** | Projects under `~/kvxputer-code`. A local model can write shell/Python; you confirm before a script runs. |
| **Chat** | Talk to a downloaded GGUF through the bundled `llama-server`. |
| **Vision** | Camera OCR (tesseract when installed), photos, optional ONNX detector when that model is downloaded. |
| **Models** | Download / select / delete catalog GGUFs (and any `.gguf` / `.onnx` you copy in). Stored on the microSD under `~/kvxputer/models`; only the active model is loaded into RAM when you chat. Download as many as disk space allows. |
| **Settings** | Active model, RAM note, **Power mode** (`gpu_mem=16` so a ~350 MB model fits; reversible; needs admin password and reboot), camera flip. |
| **LLM Chat** | Remote HTTP chat (Ollama or OpenAI-compatible URL) — unchanged from the old Tools entry. |

Stock RAM only keeps ~90 MB models resident. Use Power mode for larger ones. Build the `.deb` on a PC; do not compile on the device.

### Tools

| Tool | Purpose |
| --- | --- |
| **Calculator** | Scientific: `sin(90)`, `2^10`, `ans*2`. **Enter** evaluates. DEG/RAD chip sets angle mode. **Tab** opens help. |
| **Calculators** | Network, electronics, radio, cyber, data, GPS, and general helpers (subnet, Ohm’s law, MAC vendor, CRC, distance, …). Labeled fields with **F/X**; **Tab** help; last inputs and favorites under `~/.config/kvxputerzero/calc/`. |
| **Vendor MAC Search** | Same as Calculators → Cyber → MAC vendor. Looks up a MAC/OUI in the packaged vendor table (longest prefix). Also on the Tools menu. |
| **Codec / Hash** | Base64, hex, URL encode/decode, MD5, SHA1, SHA256. |
| **Passgen** | **Z/C** length, **F/X** count, **Enter** generates. **Sym+U/L/D/C** toggle charsets. **Sym+S** appends to `passwords.txt`. |
| **TOTP** | Authenticator codes in `totp.json` (mode 0600). Needs the right clock. **Z/C** switch accounts. |
| **Combo** | Combinations from a charset and a length. |
| **QRCodes / Barcode** | **Enter** draws the code. **Space** inverts a QR. Type **B** for `.` in a URL or IP. |
| **PDA** | 4×2 hub: Notes, Memos, To-Do, Calendar, Contacts, Alarms, World Clock, Calculator. Data is under `pda/`. **1–8** open a tile, **9** rebinds. Lists: **Del** deletes, **8** or **Sym+N** creates. Calendar: **Z/C** day, **F/X** week, **L/M** month. Alarms only fire while the app is open. |
| **Media Player** | Play audio files through the system player. |
| **Timer** | Countdown. Also opened from Clock. |
| **Matrix** | The boot rain. Any key leaves early. |
| **DTMF / Morse** | Tones and Morse through the speaker. |
| **Microphone** | Level and a short recording. |
| **MQTT** | Connect, subscribe, publish. |
| **Drone ID** | Same drone list as under BLE. |
| **iButton** | 1-Wire iButton read. The live read is also under Modules. |

On calculator screens, fill the labeled fields (or paste box) and press **Enter**. **Tab** opens that calculator’s help. **Esc** returns to that tool’s menu, then to Tools. After **Enter**, **F/X** scroll the result. Codec screens still use a single input line.

### Modules

Grove and Cap bring-up. PORT-style modules share the Grove connector; do not put two of them on it at once.

| Tool | Purpose |
| --- | --- |
| **Cap Probe** | Which Cap chips answer (power, SPI, I2C). |
| **Bus Scanner** | I2C addresses on the Grove bus. |
| **Unit Scroll** | Encoder at I2C `0x40`. |
| **Unit Joystick** | Stick at I2C `0x63`. |
| **UART Shell** | Same serial shell as NetOps. |
| **PaHub Scan** | Channels on a PaHub mux (`0x70`–`0x77`). |
| **Companion bins** | Lists `~/.config/kvxputerzero/companions/*.bin` with a flash-from-PC note. Does not flash on the Zero. |
| **PaHub presence** | Whether the mux itself answers. |
| **iButton Read** | Read a 1-Wire iButton. |
| **PN532Killer UART** | Status of a UART-attached PN532Killer. |
| **UART LLM** | Chat over a UART link instead of Wi‑Fi. |

### Config

| Entry | Purpose |
| --- | --- |
| **Main color / Accent color / Background** | Theme. Swatches start from the kvxputer purple, green, and black. |
| **Reset colors** | Restore the defaults and return home. |
| **Brightness** | Panel backlight. |
| **Dim time** | Idle time before the panel dims. |
| **Sound** | UI beeps. |
| **Power** | Reboot or power off. |
| **About** | Short intro, repository and GitHub links with QR codes, and a buy-me-a-coffee link. System details (host, OS, CPU, memory, disk, battery, network) stay at the bottom. Scroll with **5 / 7**. |

### USB

**kvxkeyboard HID** turns the Zero into a keyboard, mouse, presenter and media remote for a computer or phone, over a **USB cable** or **Bluetooth LE**. It is the Cardputer ADV app of the same name. It also includes a **BadUSB Script** mode that plays a DuckyScript payload automatically — over USB this is BadUSB, over BLE it is Bad BLE (same mode, the transport is the only difference). For quick access there is a **BadUSB** entry in the USB menu and a **BadUSB BLE** entry in the Bluetooth menu that open straight into that mode on the matching transport. **BadUSB Hunter** (same channel) inspects plugged-in USB devices for HID keyboard interfaces. File copy uses the Zero’s own Linux tools (SSH, `scp`).

**Connect**

| Transport | How |
| --- | --- |
| **USB cable** | Set the Host/Slave switch to **Slave** and plug **USB-C2** into the computer. The host sees a generic USB keyboard + mouse. While it runs, any other USB gadget (ADB, serial) is paused and comes back when you leave. Slave mode also turns off the Zero’s USB-A ports and Ethernet. |
| **Bluetooth LE** | Six host slots. Press **1–6**: an empty slot opens pairing for one new host (pair **kvxKeyboard** from the host’s Bluetooth menu); a filled slot reconnects that host and turns away any other. **Hold** a filled slot for Connect / Rename / Disconnect / Forget. **Enter** continues; **S** opens settings. |

**Modes** (Esc returns to the list; the 4–8 bar has each mode’s main keys)

| Mode | Keys |
| --- | --- |
| **Presenter** | **F/X/Z/C** arrows, **Enter** next, **Bksp** previous, **Space**, **B/N** PgUp/PgDn, **H/E** Home/End, **P** play/pause, **5** F5. Bar: ← F5 Space Esc →. |
| **Presenter Vertical** | Same, with the arrows turned for holding the Zero upright (rotated clockwise). |
| **Keyboard** | Everything you type goes to the host, with Shift, Sym punctuation and the Fn layer (Fn+1…0 = F1–F10, Fn+O/P = F11/F12, Fn+F/X/Z/C arrows, Fn+K/N Home/End, Fn+L/M PgUp/PgDn, Fn+B Insert, Fn+Bksp Delete, Fn media keys). **Ctrl**+key sends Ctrl chords. **Tap Esc / Tab** sends them; **Fn+Esc** or **hold Esc** goes back, **hold Tab** opens System Shortcuts. Fn+H (help) and Fn+J (screenshot) stay on the Zero. |
| **Media / Apple Music / Movie** | **Space** play, **F/X** volume, **Z/C** prev/next, **M** mute, **S** stop, **K** mic (Ctrl+Shift+M), **V** Win+Ctrl+V, **A** Win+A, **D** Win+P, **W** Win+D, **B/N** ±5 s, **O** F11. Fn media keys also go to the host. |
| **Mouse** | **F/X/Z/C** move (hold to accelerate), **Enter/Space/L** left click, **R** right, **M** middle, **W/S** wheel, **1/2** slower/faster. |
| **Shorts** | Up / Down / Space for vertical video feeds. **Enter** remaps the up and down keys. |
| **Mouse Clicker** | **Space** start/stop, **Z/C** delay ±50 ms, **B** button. |
| **Mouse Jiggler** | **Space** start/stop, **Z/C** interval, **F/X** amount, **D** direction. Moves out and back. |
| **Stealth Jiggler** | Random moves at random times: **Z/C** min, **U/I** max, **F/X** amount, **D** direction. |
| **Push-to-Talk** | **Hold Space** to talk, **Enter** latches, **P** picks the key (Teams Ctrl+Shift+M, Zoom Space, Meet Ctrl+D, F13, Zoom Mac Cmd+Shift+A). |
| **System Shortcuts** | 38 common shortcuts (Alt+Tab, Ctrl+Alt+Del, copy/paste, Win/Cmd combos, Print Screen, Lock keys …). |
| **BadUSB Script** | Play a DuckyScript payload at the host (BadUSB over USB, Bad BLE over BLE). **Up/Down** pick a `*.txt` payload from `~/kvxputer/badusb`, **Enter** runs it, progress shows `N / total`. **Esc** stops a run, Esc again leaves. Supports `REM`, `STRING`/`STRINGLN`, `DELAY`, `DEFAULTDELAY`, `STRING_DELAY`, `REPEAT`, `WAIT_FOR_BUTTON_PRESS`, named keys (`ENTER`, arrows, `F1`–`F12`, …) and modifier combos (`GUI r`, `CTRL ALT DELETE`, `CTRL-ALT z`). US keyboard layout. For authorized testing only. |

**Settings** hold the BLE name, mouse speed, jiggler / clicker / push-to-talk values, Shorts keys, and **Alt key**. The Zero keymap may report its **Sym** key as Alt, so by default Alt stays the Sym layer. Turn **Alt key: sends Alt to host** on if your Alt key is separate; switch it back if Sym punctuation starts arriving as Alt chords. Settings and host slots are saved in `~/.config/kvxputerzero/hid_remote.txt`.

No setup is needed. The Host/Slave switch is physical, so the app cannot flip it: when USB is picked it shows a checklist (switch on Slave, cable in the right USB-C port, computer connected), detects the switch position, and keeps retrying until the computer sees the keyboard. When Bluetooth is picked it unblocks the radio, starts the Bluetooth service and lets your user reach BlueZ (it writes `/etc/dbus-1/system.d/kvxputerzero-hid.conf` once). Both go through `/usr/lib/kvxputerzero/kvxputerzero-hidgadget`, set up by the package install. While the app runs the Bluetooth adapter is renamed to the BLE name and only accepts new pairings while a slot is pairing; name, pairable and discoverable are restored when you leave.

---

## SSH CLI

Quit the graphical app first (hold **Esc** on the channel home). Then:

```bash
kvxputerzero-cli                 # channel, then tool
kvxputerzero-cli list            # channels
kvxputerzero-cli list wifi       # tools in one channel
kvxputerzero-cli run tools codec b64e hello
kvxputerzero-cli run --yes rf rf_send_test   # confirm a transmit
```

The CLI uses the same `~/.config/kvxputerzero/` tree as the screen app. Arrows or **j/k** move, **Enter** opens, **Esc** or **q** goes back, **Ctrl-C** cancels a live tool. Do not run radio, SPI, or Bluetooth tools while the graphical app is still open.

---

## Run on a PC (desktop emulator)

Useful for the UI. Radios, GPS, and the camera are simulated or report that the hardware is missing. You need a graphical session (`DISPLAY` set), CMake ≥ 3.31, Ninja, SDL2, libpng, and FreeType.

```bash
cd kvxputerzero/app
cmake --preset linux-x86-64
cmake --build --preset linux-x86-64-dbg
./build/linux-x86-64/Debug/kvxputerzero
```

Release build: `cmake --build --preset linux-x86-64-rel`, then `./build/linux-x86-64/Release/kvxputerzero`.

macOS presets are `darwin-arm64` and `darwin-x86-64`.

The large UI simulator (720×720, Hackberry layout) is:

```bash
cmake --preset linux-x86-64-large
cmake --build --preset linux-x86-64-large-dbg
./build/linux-x86-64-large/Debug/kvxputerzero
```

On the compact desktop window, click the 320×170 screen (the bezel keys still work). Right-click opens the Tab menu. The wheel scrolls lists.

---

## Install on Cardputer Zero

Build the `.deb` on a PC. Do not compile on the device (512 MB RAM).

Needs `aarch64-linux-gnu-g++` (Arch: package `aarch64-linux-gnu-gcc`; Debian/Ubuntu: `g++-aarch64-linux-gnu`), plus the same CMake and Ninja as the desktop build.

```bash
cd kvxputerzero/app
cmake --workflow --preset cp0-cross-package
```

The package is `dist/kvxputerzero_<version>_revN_arm64.deb`.

Copy and install (replace the user and address):

```bash
scp dist/kvxputerzero_*_arm64.deb user@192.168.1.10:~/
ssh user@192.168.1.10 'sudo apt install -y ~/kvxputerzero_*_arm64.deb'
```

The colon after the host is required. Without it, `scp` writes a local file named `user@host` instead of copying to the device.

Or from `kvxputerzero/app`:

```bash
REMOTE_USER=pi REMOTE_HOST=192.168.1.10 ./deploy.sh
```

`deploy.sh` only copies the package. It does not publish to the App Store.

Launch from APPLaunch, or run `kvxputerzero`.

A USB mouse on USB-A works while the Host/Slave switch is on **Host**. Slave/gadget mode disables USB-A. Move the cursor, left-click to open, right-click for the Tab menu, wheel to scroll. The keypad still works.

**Update** — rebuild, copy the new `.deb`, then `sudo apt install -y ~/kvxputerzero_*_arm64.deb`. A newer package replaces the installed one.

**Remove:**

```bash
sudo apt remove kvxputerzero
```

**Also delete settings:**

```bash
sudo apt purge kvxputerzero
rm -rf ~/.config/kvxputerzero
```

Publishing to the Cardputer Zero Store is separate. Store metadata is [`app/app-builder.json`](app/app-builder.json).

---

## HackberryPi CM5 build

The same code also builds for the [HackberryPi CM5](https://github.com/ZitaoTech/HackberryPiCM5) (`-DKVX_DEVICE=hackberry-cm5`). That build has a native 720×720 touch UI, runs fullscreen in your desktop session, and leaves out the apps that need Cardputer-only hardware. On the device:

```bash
cd kvxputerzero/app
cmake --workflow --preset hackberrycm5
sudo apt install -y ./dist/kvxputerzero-hackberry_*_arm64.deb
```

Build dependencies, controls, the list of hidden apps, and battery/backlight setup are in [`docs/hackberry-cm5.md`](docs/hackberry-cm5.md).

---

## Where things live

| Path | What it is |
| --- | --- |
| `app/src/model/channel_registry.h` | Channel ids and labels |
| `app/src/model/tool_registry.h` | Tool ids shared by the GUI and the CLI |
| `app/src/app/tool_screens.cpp` | Channel menus and tool screens |
| `app/src/cli/` | `kvxputerzero-cli` |
| `app/assets/pcconnect/` | Bundled PC Connect host scripts |
| `~/.config/kvxputerzero/` | Theme, PDA, TOTP, GPS, NFC dumps, LoRa, scripts |

---

## License

The app package metadata is MIT ([`app/app-builder.json`](app/app-builder.json)). The kvxputer repository that contains this tree is AGPL-3.0-or-later; see [LICENSE](../LICENSE).

Maintained at [github.com/kvx17/kvxputer](https://github.com/kvx17/kvxputer).
