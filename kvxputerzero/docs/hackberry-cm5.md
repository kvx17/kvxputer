# kvxputerzero on the HackberryPi CM5

The same kvxputerzero codebase builds for two devices. The core is shared: tools, AI, networking, models, CLI, and translations. Each device has its own UI size profile and its own package.

| | Cardputer Zero | HackberryPi CM5 |
| --- | --- | --- |
| Package | `kvxputerzero` | `kvxputerzero-hackberry` |
| UI profile | `compact`, 320×170 | `large`, native 720×720 hi‑DPI (2× metrics) |
| Display | SPI framebuffer / DRM | fullscreen SDL window in your X11/Wayland session |
| Input | TCA8418 keypad, optional USB mouse on USB-A (Host mode) | USB keyboard, trackpad, touchscreen |
| Build | `cmake --workflow --preset cp0-cross-package` (on a PC) | `cmake --workflow --preset hackberrycm5` (on the device) |

The two packages conflict because both install `/usr/bin/kvxputerzero`. Install the one that matches your hardware.

## Build and install

On the HackberryPi itself (Parrot / Raspberry Pi OS / Debian trixie, arm64):

```bash
sudo apt install -y cmake ninja-build g++ libsdl2-dev libfreetype-dev libpng-dev \
    libjpeg62-turbo-dev zlib1g-dev libbluetooth-dev libsystemd-dev libfmt-dev python3
cd kvxputerzero/app
cmake --workflow --preset hackberrycm5
sudo apt install -y ./dist/kvxputerzero-hackberry_*_arm64.deb
```

On Parrot with the backports and Raspberry Pi repos enabled, `libsdl2-dev` can fail with "held broken packages". That happens because apt picks `libasound2-dev` / `libdrm-dev` built for older libraries than the ones you already have. Pin the `-dev` packages to your installed versions. Check them with `apt-cache policy libasound2t64 libdrm2`:

```bash
V=$(dpkg-query -W -f='${Version}' libdrm2)
sudo apt install -y libsdl2-dev "libasound2-dev=$(dpkg-query -W -f='${Version}' libasound2t64)" \
    libdrm-dev=$V libdrm-intel1=$V libdrm-radeon1=$V libdrm-nouveau2=$V libdrm-amdgpu1=$V \
    libdrm-freedreno1=$V libdrm-tegra0=$V libdrm-etnaviv1=$V
```

If a dependency is missing, configure stops and prints the `apt install` line you need. For development, use `cmake --preset hackberrycm5` then `cmake --build --preset hackberrycm5-dbg`, and run `./build/hackberrycm5/Debug/kvxputerzero`.

Launch **KVXputer** from the desktop menu, or run `kvxputerzero`. To start it with your session:

```bash
mkdir -p ~/.config/autostart
cp /usr/share/kvxputerzero/autostart/kvxputerzero.desktop ~/.config/autostart/
```

`KVX_WINDOWED=1 kvxputerzero` opens a normal 720×720 window instead of fullscreen.

To work on the large UI from a PC, use the desktop simulator with the same profile: `cmake --preset linux-x86-64-large && cmake --build --preset linux-x86-64-large-dbg`.

## Controls

| Action | Keyboard | Touch / trackpad |
| --- | --- | --- |
| Move | arrow keys | — |
| Open / confirm | Enter | tap a tile, row, or action-bar slot |
| Back | Esc (Backspace deletes text) | tap the back arrow, or swipe right from the left edge |
| Context menu | Tab | right click / two-finger tap |
| Previous / next | PgUp / PgDn | — |
| Scroll | arrow keys in lists | drag; mouse wheel / Caps Lock trackpad scroll |
| Action bar 4–8 | number keys `4`–`8` | tap the slot |
| Help / screenshot | F1 (Help), Print Screen | — |

Alt acts as the Cardputer Fn key, so Fn shortcuts in the README work as Alt+key.

## What is hidden on this device

These channels and tools need Cardputer-only hardware: SPI/I2C Caps, onboard IR, IMU, 1‑Wire, or USB device mode. They don't appear on the home screen, in search, in favorites, or in the CLI:

- **RF** (CC1101), **NRF24**, **FM** (Si4713), **Infrared**, **RFID**, **NFC**
- **LoRa** Cap tools. **Meshtastic** over USB serial stays.
- **USB** gadget apps: HID, BadUSB, mass storage, floppy, CD‑ROM. **BadUSB Hunter** stays.
- **Level / Motion** (IMU), **iButton** (1‑Wire), Cap probe, PaHub scan, Unit Scroll
- AI **Power mode** and RAM note. Those are about the Cardputer's `gpu_mem`; the CM5 has the RAM.

Everything else is included, and hardware that can be plugged in is detected at runtime:

- **Wi‑Fi / Discovery / NetOps / BLE / Ethernet** use the CM5's radios through `nmcli`, `iw` and BlueZ. Plug in a USB adapter for monitor mode.
- **GPS / wardriving**: a USB GPS on `/dev/ttyACM*` or `/dev/ttyUSB*` is picked automatically. Set another path in GPS → Config → NMEA device path.
- **UHF‑RFID** works through a USB‑UART adapter. The default is the first `/dev/ttyUSB*`; change it in UHF → Settings → UART path.
- **Camera** uses libcamera, for a CSI module or a UVC webcam.
- **AI**: llama-server runs on all four cores with a 4096-token context. The model catalog adds 1.5B–3B Q4 models (Qwen3 1.7B, Qwen2.5 1.5B / Coder 1.5B, Llama 3.2 3B).
- **Tools, PDA, Files, Gallery, Clock, Weather, Multimedia, Config, Scripts, PC Connect**

## Battery, backlight, audio

- **Battery**: the MAX17048 gauge is read over `/dev/i2c-*`. The app finds the bus with the chip at 0x36 (`i2c-13` on current images). Your user must be in the `i2c` group (`sudo usermod -aG i2c $USER`). To force a bus, write its number to `~/.config/kvxputerzero/i2c_battery.txt`.
- **Backlight**: the DPI panel's backlight is on/off (`max_brightness` 1). Idle dim keeps it on and blank turns it off. The package ships a udev rule (`/usr/lib/udev/rules.d/99-kvxputerzero-backlight.rules`) so the app can write it without root. Adding yourself to `video` works too.
- **Audio**: playback goes through PipeWire (`pacat`), so the Bluetooth speaker module works once paired.

## How the two UIs share code

- `src/view/ui_profile.h` holds the per-profile metrics. `ui::px(n)` turns a size designed for the 320×170 panel into this profile's pixels; it is the identity on the Cardputer. `KVX_FONT(n)` picks the matching built-in font size, and `AssetManager` scales every FreeType font.
- `src/platform/device_traits.h` describes the hardware of each device: Cap bus, IR, IMU, gadget port, battery gauge, llama-server threads and context. `src/model/hw_profile.h` derives which channels and tools are available from it.
- `scripts/ui_px_codemod.py` is the codemod that rewrote literal layout pixels to `ui::px()`. Re-run it after adding screens; it is idempotent.
- `scripts/ui_sweep.sh` with `scripts/ui_smoke.uiscript` takes a screenshot of the main screens in either profile.
