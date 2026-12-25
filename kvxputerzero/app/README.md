# kvxputerzero — user guide

**kvxputerzero** is a Cardputer Zero app: a Wii-style channel home (like Cardputer kvxputer). The channel and tool catalog is in [`../README.md`](../README.md). This file is the keyboard, emulator, and install reference.

On launch it plays a live matrix rain with the **KVXPUTER** wordmark for 5 seconds. **Press any key to skip.** The same animation is in **Tools → Matrix**.

This guide covers **how to use the app**, **how to run the desktop emulator**, and **how to build and install it on a Cardputer Zero**.

---

## How to use

### Channel home

On launch you get a channel grid (default **3×2**, purple tiles, green selection border). **Config → Home layout** sets columns (1–8) and rows (1–6), density, boot page, order, short labels, and hidden channels. The layout file is `~/kvxputer/Favorites/layout.json` (the Files browser starts at home, so you can copy it in and out). Infrared Favorites and calculator favorites stay on their own paths. A missing or invalid layout file keeps today’s 3×2 catalog grid with no Favorites page.

When a valid layout file is present, a **Favorites** page sits ahead of the channels (one page, capped at the current grid size). Pinned tiles show a star badge. Pin or unpin from a tile’s Backspace menu, or from Tab menus elsewhere in the app.

The footer shows the selected item’s full catalog name and page (`1/4`, or page dots when they fit).

The bottom bar is the Cardputer Zero **4 5 6 7 8** row. The green number is the key; the icon is what it does on this screen.

| Control | Action |
| --- | --- |
| **Fn + F / X / Z / C** | Up / down / left / right. Menus also accept those keys bare |
| **Letter key** | Types the letter, including **F X Z C** while a text field is open |
| **Sym + letter** | Blue punctuation on that key (**Sym+Q**=`~` **Sym+B**=`.` **Sym+V**=`,` **Sym+N**=`/` …). On device many Sym chords arrive as ready-made codes (`KEY_DOT`, `F13`…). Desktop: click **sym** or hold **Left Alt** |
| **Fn + letter** | Orange Fn legend (Help, Insert, media, arrows) |
| **4 / 8** on the channel home | Previous / next page |
| **5 / 7 / 6** on the channel home | Up / down / open |
| **1 / 2 / 3 / 9** on the channel home | Open that slot on the current page when the cell exists (1 = first slot). Digits do not open slots past 9 |
| **4 / 5 / 6 / 7 / 8** on a menu | Back / up / select / down / home |
| **Enter** | Open or activate |
| **Space** on the channel home | Search menus and the items inside them. Recent searches stay on screen |
| **Space** in a menu | Activate |
| **Esc** | Go back one screen. A short tap on the channel home stays there |
| **Hold Esc** for 3 seconds | After 1 second a progress bar appears, then the app quits |
| **Hold Tab** for 3 seconds | After 1 second a progress bar appears, then the display turns off and the keypad locks. Apps keep running. Press any two keys to wake the display, then hold Enter. That unlock bar appears only on the prompt, after 1 second |
| **Short Tab** on the channel home | Control panel: Wi-Fi / Bluetooth on-off with Settings rows under each, brightness and volume (−/bar/+, OK mutes volume), Settings, Customize Main Menu. Hold Tab still locks |
| **Backspace** on the channel home | Tile menu: Open, Add/Remove Favorite, Hide, Move, Bind shortcut |
| **Hold Esc+1+Tab+Backspace** for 2 seconds | After 1 second a progress bar appears, then rearrange mode (tiles wiggle). Esc discards and reopens the Tab panel; **Tab** again (or **Save layout** in the panel) writes `~/kvxputer/Favorites/layout.json` and toasts that path. A Tab-only hold still locks |
| **Hold F / X / Z / C** or an arrow | Keep moving in that direction |
| **Fn+H** | Keyboard help overlay |
| **Fn+J** | Screenshot |

Letters are bare keys. **Shift** is uppercase, **Sym** is the blue symbol, **Fn** is the orange shortcut. Number keys stay digits so **4–8** keep driving the bar; **Fn+1**…**0** are F1–F10; **Sym+1**… emit `!@#…`.

### What’s available now

| Channel | What you get |
| --- | --- |
| **AI** | **Code** (on-device projects; local model writes scripts you confirm before run), **Chat** (local GGUF via bundled `llama-server`), **Vision** (camera OCR / photos; ONNX detection when a model is downloaded), **Models** (download / select / delete from the device), **Settings** (active model, Power mode for RAM, camera flip), **LLM Chat** (remote URL client — Ollama / OpenAI-compatible) |
| **Tools** | **Calculator** (scientific), **Dictionary** (bundled offline WordNet + CMU; lookup / Did you mean / senses / SAM speak), Calculators (engineering), **Vendor MAC Search**, Codec / Hash, Passgen, TOTP, Combo, QR / Barcode, **PDA**, Media Player, **World Radios** (Radio Browser search / globe / favorites; needs `curl` + `mpv`), Timer, **Matrix**, DTMF, Morse, **Text to SAM** (SAM speech synth; type a phrase, Enter speaks, Fn+F/X change voice), Microphone, MQTT, Drone ID (BLE), iButton hint |
| **WiFi / NetOps** | **WiFi Analyzer** (Adv-style channel bars + SSIDs; onboard scan, optional USB monitor), Monitor adapter, **Recon** (combined tagged scan), Connect (live AP list in the shared unified view — Enter opens a Connect / Details menu), Disconnect, **Start WiFi AP**, AP info, **Jam Detect**, **Deauth IDS**, Net Toolkit (Help + port scan/banner/ping/dig/trace/curl), Scan Hosts, Listen/Client TCP, SOCKS4, Telnet, File Share, Dead Drop, LAN Watch, PineAP Hunter, open networks, AP detail, **Roku Remote** (device grid → D-pad: F/X/Z/C arrows, Enter Select, Bksp Back; 4 Vol− / 5 Rew / 6 Play / 7 FF / 8 Vol+; Esc tap Remote↔Keyboard, hold Esc exit; S Search; Q Home; M Mute; I Info; G Replay; A Apps; B audio status; P Power; R FindRemote; D devices; H help), WireGuard, Printer, UPnP list, HoneyPot; Loot Console, Check Handshakes, NTLM Clean; SMB Status, SIP OPTIONS, LDAP Read (shared tools; NetOps also has UART Shell); **red-team (run as root, press Fn+H in-tool for controls + an example + the tool/adapter needed):** Change MAC, Sniffer, Handshake/PMKID, Evil Portal, Pass Recovery, Probes, **Kvxgotchi** (pwnagotchi-style face + stats screen), Responder, Reverse Shell, Reverse Tunnel, EAP Identity Sniff, SSDP Poisoner, SMB Enum, Switch DNS, Network Hijack, Rogue DHCP, IPv6-RA MITM. Authorized testing only |
| **BLE** | **Recon** (combined tagged scan — top entry), Scan, Hunter (unified device list — names or MAC, type badge, OUI vendor, sorted by signal/closest-first, openable detail), Sniffer UI, Wall Of Flipper / Airtag (raw AD via `kvxputerzero-blescan`, same matchers as Cardputer), Skimmer Detector, Disconnect; Ninebot / Amiibolink / PN532 / Chameleon status (connect/read only). Scan and the Flipper / AirTag / Skimmer / Drone detectors use the shared unified list/detail view (auto device-type badges, signal-coloured RSSI, radio icon) and offer CSV save on exit under `~/kvxputer/ble-*/scans/`; **iBeacon** (advertise an Apple iBeacon via btmgmt, prompts UUID/major/minor, root; Fn+H for help) |
| **Ethernet** | Link status, Scan Hosts (onboard NIC) |
| **Infrared** | Use, **Learn** (guided flow: scan a button → confirm/test/redo → name it → scan another or finish → saves the remote as a Flipper `.ir` file under `~/kvxputer/ir/`; captures NEC *and* raw non-NEC signals), Browse (Flipper `.ir` library), Read, Favorites (learned remotes appear under Learned), Config (library folder, onboard TX GPIO12 / RX GPIO13 test); TV-B-Gone, TagTinker ESL, IR Carrier; Roku Remote. Receiver reads the kernel LIRC node in raw MODE2 and decodes in-app (needs `/dev/lirc*` RX, i.e. `dtoverlay=gpio-ir,gpio_pin=13`); NEC repeat frames (held button) are suppressed and captures are split on the inter-frame gap so a learned button replays as a single press; NEC decoded to address/command, Sony SIRC and RC5 recognised for display (all protocols still saved/replayed as raw). Use → open a remote → Tab: context menu (copy / cut / paste / rename / rescan / delete button, rename / delete remote) |
| **Files** | Browse home / mounts, text preview, confirmed delete; File Share stays under Wi-Fi |
| **Camera** | Live filtered preview (desktop: labeled Simulation; device: V4L2 / CSI when present). 50+ filters including analog film looks (Kodak Gold / Portra / Ektar / Kodachrome, Fuji Superia / Velvia / Pro 400H, cross-process, expired, bleach bypass, aerochrome, sunburn, Super 8, sepia, …). Cycle filters, brightness, framing guides (grid / diamond / lines), stills to `~/Pictures/DCIM/Camera`, MJPEG AVI to `~/Videos/Camera`. A 3×3 filter grid (P), a WiFi web remote for a phone browser (N, live preview + shutter / filter / record), shutter & self-timer tones + flash, and a user-paced multi-exposure mode (2–9 shots, one per shutter press, blended in linear light with film shoulder, grain and strength) round it out. Folders, resolution, JPEG quality, self-timer, sounds and multi-exposure are all configurable in **Settings — press S**. An **ME ×N** badge marks when multi-exposure is active, and **M** cycles a coverage mask (half / circle / square / star + inverted forms, blacks out part of each frame for split or framed double exposures, with a feathered edge — softness set by **Mask fade** in Settings — so exposures fuse seamlessly; up/down resize the shape). Keys: left/right or H/J filter, up/down brightness, Enter/6 shutter, R record, G guides, P filter grid, N WiFi remote, M ME mask, S settings, 1 hide chrome, 8 open Gallery |
| **Gallery** | Recursive stills under `~/Pictures` (JPEG/PNG). Enter opens detail with zoom/pan (5/7 zoom); 1 hides chrome; 8 jumps to the Camera. Esc backs out |
| **GPS** | ADV menu: **Recon** (continuous Wi-Fi + BLE scan that identifies each device from its MAC vendor and BLE advert — router / phone / AirTag / AirPods / Flipper / Tile / Samsung SmartTag / iBeacon / Eddystone / … — GPS-stamped when a fix is present; runs until Esc; shared list/detail view with a per-row Wi-Fi/BLE radio icon, the guessed type as a colour-coded row badge, band-coloured channels and a green→red RSSI gradient; on exit it offers to save the capture as CSV under `~/kvxputer/recon/scans/`. Also listed first in the **Discovery**, **WiFi** and **BLE** menus), **Wardriving** (Wi-Fi / BLE / Both → live table + WiGLE CSV; View Captures; WD Config; Master stub), **Site Survey**, **GPS Tracker** (GPX), **Config** (hardware Cap vs Unit GPS v1.1 / source / NMEA path / baud / live Status / captures folder). Prefs under `~/.config/kvxputerzero/gps/` (`hardware.txt`: `unit_v11` or `cap_lora`). Both use `/dev/serial0` @ 115200; Unit enables Grove UART+5V (and prefers NMEA over gpsd), Cap enables `ext_5v_out`. Disable `scrolld` grove-setup if Unit GPS shares the Grove port. Desktop shows “No GPS on desktop” |
| **Scripts** | Local allowlist runner under `~/kvxputer/scripts/`; PC Connect script browser + how-to |
| **PC Connect** | How to use / what you need; browse bundled host scripts; export to `~/kvxputer/pcconnect/` (for a Cardputer running kvxputer PC Connect — not on Zero) |
| **Modules** | Cap Probe, Bus / I2C scan, Unit Scroll, UART Shell, PaHub scan, Companion bins, iButton, PN532Killer UART, UART LLM, Joystick presence |
| **RF** | Cap-CC1101 status, spectrum, listen, record `.sub`, library / replay, test TX (no jammer/bruteforce) |
| **NRF24** | Info, status, spectrum, listen, send payload (no MouseJack / jammer) |
| **LoRa** | Cap-SX1262 status, chat, antenna check, frequency / username; Meshtastic Nodes/Chat over USB CDC PhoneAPI (or TEXTMSG when `lora/mesh_mode.txt` is `text`), else one clear “no mesh serial API” row |
| **RFID** | Cap ST25 / PN532 status, read/scan UID, load/save dumps |
| **NFC** | ADV menu parity: Read/Scan/Load/Erase; Classic (dict/magic/dump editor; Detect Reader/MFKey stubs); Tags (ISO15693/DESFire/FeliCa/forced type; UL-C stub); NDEF write/emulate/records/save-as/memory/chip/lock/password/format/APDU; Lab (APDU script, compare, field poll); Parsers; Companions (EMV on PN532, SRIX gate, BLE/UART status links); Config (Auto/ST25/PN532, wiring, MIF keys). Dumps under `~/kvxputer/nfc/` (`.nfc` / `.rfid`) |
| **FM** | **World Radios** (internet radio via Radio Browser), Si4713 status, broadcast, stop, spectrum (no TA hijack) |
| **Discovery** | Discovery tools (BLE scan, walls, spectrum, wardrive), same set as ADV |
| **Clock** | Live face (digital / charge-style); Enter → Timer |
| **Charge** | Charge-style face, color cycle, backlight steps |
| **Config** | Colors, brightness, dim time, sound, power (reboot / off), shortcuts, **Home layout** (columns / rows / density / boot / order table / reset → `~/kvxputer/Favorites/layout.json`), About (intro, repo / GitHub / coffee links with QR codes, then host, OS, CPU, memory, disk, battery, and network). Shortcuts bind a free letter to an app: tap, or hold for 3 seconds. 4–8, F/X/Z/C, Ok, Esc, Space, and Tab cannot be bound |
| **USB** | **kvxkeyboard HID**: keyboard, mouse, presenter, media remote, clicker, jigglers, push-to-talk, system shortcuts, and a **BadUSB Script** mode (plays a DuckyScript payload from `~/kvxputer/badusb` — BadUSB over USB, Bad BLE over BLE; authorized testing only) over USB (Host/Slave switch on Slave, USB-C2) or Bluetooth LE (6 host slots). Also under BLE. **USB Mass Storage**: present the Cardputer to a host PC as a removable USB drive — tick any of the SD card and disk images / bootable ISOs kept on internal storage or the SD card, then plug USB-C2 into the computer (switch on Slave). Create new FAT images in-app and copy files or whole folders into them with `mcopy` (no mount, no root) so the Cardputer's own files show up on the PC — the straightforward way to file-share over USB. The running root filesystem is never offered (a live journaling fs can't be mounted by a host). Backspace deletes a highlighted image (double-confirm); a writable block device is unmounted locally while shared and remounted on Stop. Backend: Linux USB-gadget `mass_storage` via `/usr/lib/kvxputerzero/kvxputerzero-msgadget`; needs `mtools` + `dosfstools`. **BadUSB Hunter**: host-side USB device list with HID keyboard flags. Desktop emulator adds a **Simulator** transport that logs reports to stderr. Keys: see the USB section of [`../README.md`](../README.md) |

Optional Cap SPI/I2C paths: `~/.config/kvxputerzero/spi_cc1101.txt`, `spi_nrf24.txt`, `spi_sx1262.txt`, `i2c_si4713.txt`, `i2c_pn532.txt`. Cap radios default to **`/dev/spidev0.1`** (CE1). Cap-CC1101 NFC is **ST25R3916** on the same SPI (mode 1, 5 MHz) with soft-CS **GPIO22** / IRQ **GPIO23** on Zero (Cap docs Adv map is G6/G4). Card Emulation is NFC-A Passive Target on the Cap PCB coil (not the RP-SMA). Bring-up enables `/sys/class/leds/ext_5v_out`, GPIO26 POWER_EN/RST, CC1101 RF_SW0 (GPIO14), and Cap-LoRa PI4IOE@0x43 antenna (P0). Keep the user in `spi`/`i2c`/`gpio`. Do not hot-plug Caps.

Meshtastic serial prefs (under `~/.config/kvxputerzero/lora/`): `mesh_port.txt` (e.g. `/dev/ttyACM0`), optional `mesh_baud.txt`, and `mesh_mode.txt`=`text` for TEXTMSG line mode. Cap-LoRa GPS UART (`/dev/serial0`) is not used as a mesh API.

Settings and secrets (theme colors, IPs, auth tokens, TOTP, passwords, VPN config, caches) live under `~/.config/kvxputerzero/`. User-facing generated files and data — captures, recordings, NFC/IR/RFID dumps, PDA notes, saved QR codes, disk images, scan logs — go to `~/kvxputer/<app>/` (on device or desktop). The Camera is the exception: it saves to the XDG Pictures/Videos folders by default, though its photo and video folders can be pointed anywhere from its Settings screen (press S). Network / BLE / audio helpers need the matching host tools (`nmcli`, `bluetoothctl`, `aplay`/`arecord`, …); desktop builds show a clear error instead of hanging.

**WiFi Analyzer** (`WiFi → WiFi Analyzer`) opens a ten-tab strip: **CH**, **AP**, **STAT**, **DHCP**, **VLAN**, **PING**, **NET**, **ARP**, **PORT**, **LOG**. CH is the channel chart (onboard `nmcli` scan by default); AP is the access-point list and detail. The other eight tabs share the Network Analyzer instrument on the associated Wi-Fi STA iface. Optional **WiFi → Monitor adapter**: pick a USB stick with monitor mode for real airtime hopping (Host switch toward the hub; drivers already installed). Saved as `~/.config/kvxputerzero/wifi_monitor_iface` (`onboard` or iface name). USB capture uses `/usr/lib/kvxputerzero/kvxputerzero-wifimon`.

**Wall Of Flipper / AirTag** use `/usr/lib/kvxputerzero/kvxputerzero-blescan` for raw LE adverts (same matchers as Cardputer). The App Store package does not change sudoers or file modes. The first time you open a BLE wall, Deauth IDS, or USB HID, the app asks for your administrator password and runs `sudo` for that action only. The password is not saved. Wi-Fi Analyzer keeps scanning with the onboard radio without that prompt.

CH keys: **Left/Right** and **F/X** change channel, **Z/C** dwell, **K** lock/hop (monitor), **E** export CSV, **Enter** AP tab for the selected channel, **L** AP tab with every access point, short **Tab** next tab, **Backspace** previous tab, **Esc** leaves the tool.

### Tools briefly

1. Open **Tools** → pick Calculator, Calculators, Vendor MAC Search, Codec / Hash, Passgen, TOTP, Combo, QRCodes, Barcode, PDA, Media Player, Timer, Matrix, DTMF, Morse, Text to SAM, Microphone, MQTT, LLM, or Drone ID. Matrix plays the boot rain for 5 seconds; any key leaves it early.
2. **Calculator**: type an expression (`sin(90)`, `2^10`, `ans*2`). **Enter** evaluates; DEG/RAD chip sets angle mode. PDA → Calc opens the same screen. **Tab** opens calculator help (hold Tab still locks the screen).
3. On Codec/Combo work screens: type input in the field, press **Enter** to run, **Esc** to go back to that tool’s menu (then Esc again to Tools).
4. **Calculator / Calculators:** labeled fields with **F/X** to move, **Z/C** to change mode when a mode chip exists, ops strip inserts punctuation (**↑** focuses it). **Tab** opens per-calc help; click the info icon on the hint bar for the same modal. Favorites (list icon) live under `~/.config/kvxputerzero/calc/`. After **Enter**, **F/X** scroll the result. Vendor MAC Search is also under Calculators → Cyber and uses the packaged OUI table.
5. **Passgen**: **Z/C** length, **F/X** count, **Enter** / **Sym+G** generate, **Sym+U/L/D/C** charsets, **Sym+S** append to `~/.config/kvxputerzero/passwords.txt`.
6. **TOTP**: accounts stored plaintext in `~/.config/kvxputerzero/totp.json` (mode 0600). Needs correct system time. **Z/C** switch accounts.
7. **QR / Barcode**: Enter on the work screen draws the glyph; **Space** inverts QR; Esc returns to the tool menu. Type **B** for `.` in URLs / IPs.
8. **PDA**: 4×2 hub (Notes, Memos, To-Do, Calendar, Contacts, Alarms, World Clock, Calculator). **F/X/Z/C** move; Enter opens; keys **1–8** open the bound channel; **9** rebinds. Calculator tile opens the in-app scientific Calculator. Data lives under `~/kvxputer/pda/` (notes/, memos.txt, todo.txt, calendar/events.txt, contacts.txt, alarms.txt). Editor: **Tab** opens a context menu (copy / cut / paste / clear) backed by a shared in-app clipboard. Lists: **Del** deletes; **8** / **Sym+N** new. Calendar: **Z/C** day, **F/X** week, **L/M** month, **-/+** (bare R/T) year. World Clock: **Z/C** cycle faces; Enter sets app TZ offset (not OS timezone); **Sym+Y** toggles 12/24h. Alarms fire only while this app is open (about every 15s); any key dismisses.
9. **Run screens** (scans, shares, BLE, UART, IR, media, …): Esc cancels the worker and returns. Optional save writes under `~/kvxputer/<app>/`.

---

## Desktop emulator (PC / laptop)

Use this to try the UI without a Cardputer Zero. You need a graphical session (a normal desktop; `DISPLAY` set on Linux).

### Requirements

- CMake **≥ 3.31**
- **Ninja** (Multi-Config generator; install `ninja` / `ninja-build`)
- **SDL2**, PNG, FreeType (and a C++17 compiler)

On Arch-like systems, for example:

```bash
sudo pacman -S cmake ninja sdl2 libpng freetype2 gcc
```

### Build and run (Linux)

```bash
cd kvxputerzero/app

cmake --preset linux-x86-64
cmake --build --preset linux-x86-64-dbg

./build/linux-x86-64/Debug/kvxputerzero
```

Release build:

```bash
cmake --build --preset linux-x86-64-rel
./build/linux-x86-64/Release/kvxputerzero
```

### macOS

```bash
cmake --preset darwin-arm64    # or darwin-x86-64
cmake --build --preset darwin-arm64-dbg
./build/darwin-arm64/Debug/kvxputerzero
```

### Optional: auto screenshot then exit

```bash
DISPLAY=:0 KVX_SCREENSHOT_PATH=screenshot/linux_screenshot.png \
  ./build/linux-x86-64/Debug/kvxputerzero
```

---

## Install on Cardputer Zero

Cardputer Zero is **aarch64 Linux**. Build the `.deb` on a PC with a cross-compiler — **do not** compile this app on the device (512 MB RAM; easy to OOM).

### 1. Host requirements

- `aarch64-linux-gnu-g++` (Arch: `aarch64-linux-gnu-gcc`; Debian/Ubuntu: `g++-aarch64-linux-gnu`)
- Same CMake / Ninja as above
- Network on first configure (dependencies are fetched into `.cache/`)

If the Release build dies inside `<cmath>` / `bits/mathcalls.h` with `__intmax_t` errors, you are mixing Arch host cross headers with the CM0 BSP. Reconfigure after pulling the toolchain fix in `cmake/toolchains/cp0-aarch64-linux-gnu.cmake` (`rm -rf build/cp0-cross` then rerun the workflow).

### 2. Build the arm64 package

From `kvxputerzero/app`:

```bash
# One-shot: configure, Release build, package → dist/*.deb
cmake --workflow --preset cp0-cross-package
```

Or step by step:

```bash
cmake --preset cp0-cross
cmake --build --preset cp0-cross-rel
cmake --build --preset cp0-cross-rel --target package
```

The Debian package appears as:

```text
dist/kvxputerzero_0.1.0_rev14_arm64.deb
```

### 3. Copy the package to the device

**Option A — helper script** (builds via the workflow, then `scp`):

```bash
REMOTE_USER=pi REMOTE_HOST=192.168.1.42 ./deploy.sh
```

Replace `pi` / IP with your Cardputer Zero SSH user and address. The `.deb` lands in that user’s home directory by default (`REMOTE_DIR` overrides).

**Option B — manual copy**

```bash
scp dist/kvxputerzero_*_arm64.deb pi@CARDPUTER_IP:~/
```

### 4. Install on the Cardputer Zero

SSH in, then:

```bash
ssh pi@CARDPUTER_IP
sudo apt install ./kvxputerzero_*_arm64.deb
```

Or:

```bash
sudo dpkg -i kvxputerzero_*_arm64.deb
sudo apt-get install -f   # only if dpkg reports missing deps
```

### 5. Launch on device

Open **APPLaunch** (the Cardputer Zero launcher) and start **kvxputerzero**.  
Or from a shell:

```bash
kvxputerzero
```

Keyboard input uses the device keypad (evdev). A USB mouse on USB-A works with the Host/Slave switch on **Host** (Slave mode turns USB-A off): move the cursor, left-click, right-click for the Tab menu, wheel to scroll. Hold **Esc** on the channel home to quit.

### SSH / remote CLI

The graphical app needs the framebuffer. Over SSH, quit **kvxputerzero** first (hold Esc on the channel home), then run the TTY front-end:

```bash
kvxputerzero-cli                 # interactive channel → tool menu
kvxputerzero-cli list            # channels
kvxputerzero-cli list wifi       # tools in a channel
kvxputerzero-cli run tools codec b64e hello
kvxputerzero-cli run --yes rf rf_send_test   # confirm destructive / TX actions
```

`kvxputerzero-cli` uses the same `~/.config/kvxputerzero/` tree as the GUI. Keys are a normal terminal (arrows / j/k, Enter, Esc or q, Ctrl-C cancels a live tool). Do not run radio / SPI / BlueZ tools while the graphical app is still open.

### Update / remove

After a Tools feature drop, rebuild the arm64 package and reinstall on device (same package name):

```bash
# On the build host
cmake --workflow --preset cp0-cross-package
# or: ./deploy.sh

# On the Cardputer Zero
sudo apt install ./kvxputerzero_*_arm64.deb

# Remove
sudo apt remove kvxputerzero
```

Re-check the keypad after each install (evdev / tca8418 grab).

---

## App Store publish (optional)

Publishing to the Cardputer Zero Store is separate from installing on your own device. Metadata lives in [`app-builder.json`](app-builder.json). Typical flow uses [AppBuilder](https://github.com/CardputerZero/AppBuilder) / `czdev` after a validated `cp0-cross-package` build. `deploy.sh` only copies a `.deb` to a machine; it does **not** publish to the Store.

---

## Project map (for developers)

| Path | Role |
| --- | --- |
| `src/model/channel_registry.h` | Channel IDs / labels / kinds |
| `src/model/tool_registry.h` | Shared tool ids across channels |
| `src/app/tool_screens.*` | Channel tool menus + every ToolId screen |
| `src/runners/` | Shared tool runners (GUI + `kvxputerzero-cli`) |
| `src/cli/` | SSH/TTY interactive CLI |
| `src/platform/` | net / wifi / ble / tcp / dns / http / audio / i2c / uart helpers |
| `src/view/screens/channel_grid_screen.*` | 3×2 home |
| `src/tools/` | Codec / EngCalc / PDA / … logic |
| `app-builder.json` | Store listing |
| `deploy.sh` | Cross package + `scp` to device |

Channel and tool guide: [`../README.md`](../README.md).
