#!/usr/bin/env bash
# Screenshot the translated screens in each language, off screen, with throwaway settings and sample data.
# Usage: scripts/ui_lang.sh OUT_DIR LANG...      (KVX_BIN overrides the desktop binary)
# PARTS="pda weather" limits the run to some scripts of scripts/ui_lang/.
# LANG "qps" is the test language: anything still in plain English is not translatable yet.
# Text that does not fit is listed in OUT_DIR/LANG.cut.txt.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${KVX_BIN:-$ROOT/build/linux-x86-64/Debug/kvxputerzero}"
OUT="$(mkdir -p "$1" && cd "$1" && pwd)"
shift
cd "$ROOT"
PARTS="${PARTS:-$(basename -s .uiscript scripts/ui_lang/*.uiscript | xargs)}"
MAX_JOBS="${MAX_JOBS:-6}"

pseudo="$OUT/qps.mo"
if [[ " $* " == *" qps "* ]]; then "$ROOT/scripts/i18n.py" pseudo "$pseudo"; fi

# Sample data, so that lists are not empty. Weather times count from today.
seed() {
  mkdir -p "$1/.config/kvxputerzero" "$1/kvxputer/pda/"{notes,memos,todo,calendar,contacts,alarms}
  printf '[theme]\ndark_mode=yes\nlanguage=%s\n' "$2" > "$1/.config/kvxputerzero/kvxputerzero.conf"
  printf 'Shopping list\nMilk, bread\n' > "$1/kvxputer/pda/notes/Shopping-list.txt"
  printf 'Call the garage\n' > "$1/kvxputer/pda/memos/memos.txt"
  printf '0|2030-01-31|Pay rent\n1||Water plants\n' > "$1/kvxputer/pda/todo/todo.txt"
  printf 'Ana Lopez|555 0100|Main St 1\n' > "$1/kvxputer/pda/contacts/contacts.txt"
  printf '1|2024-01-05|07:30|Wake up\n0|2099-01-05|07:30|\n' > "$1/kvxputer/pda/alarms/alarms.txt"
  printf 'Name,City\nAna,Lima\nBob,Oslo\n' > "$1/data.csv"
  printf 'unit C\nactive 0\nrefresh 0\ncity -34.6037 -58.3816 Buenos Aires\ncity 51.5074 -0.1278 London\n' \
    > "$1/.config/kvxputerzero/weather.txt"
  printf '{"favorites":[%s,%s],"recents":[]}\n' \
    '{"stationuuid":"1","name":"Jazz FM","countrycode":"GB","codec":"MP3","bitrate":128}' \
    '{"stationuuid":"2","name":"Radio Ciudad del Atlántico y Océano","countrycode":"ES","codec":"AAC","bitrate":64}' \
    > "$1/.config/kvxputerzero/world_radio.json"
  mkdir -p "$1/kvxputer/"{media,mass-storage,floppy}
  truncate -s 64M "$1/kvxputer/mass-storage/drive.img"
  truncate -s 700M "$1/kvxputer/mass-storage/debian-12.iso"
  truncate -s 1474560 "$1/kvxputer/floppy/disk.img"
  mkdir -p "$1/kvxputer-code/hello" "$1/kvxputer-code/lamp" "$1/kvxputer/dictionary/packs"
  printf 'print("Hello")\n' > "$1/kvxputer-code/lamp/hello.py"
  if [[ -d .cache/dict_packs ]]; then # language packs of the developer, if any
    cp .cache/dict_packs/{en,es,sk}-lite.dct2 "$1/kvxputer/dictionary/packs/"
    cp .cache/dict_packs/index.json "$1/kvxputer/dictionary/"
  fi
  mkdir -p "$1/.config/kvxputerzero/"{rf,uhf} "$1/kvxputer/"{nfc,uhf}
  printf 'Filetype: Flipper SubGhz RAW File\nVersion: 1\nFrequency: 433920000\nPreset: FuriHalSubGhzPresetOok650Async\nProtocol: RAW\nRAW_Data: 400 -1200 400 -1200 1200 -400 400 -12000\n' \
    > "$1/.config/kvxputerzero/rf/gate.sub"
  printf 'Filetype: Flipper NFC device\nVersion: 4\nDevice type: NTAG215\nUID: 04 A1 B2 C3 D4 E5 F6\nATQA: 44 00\nSAK: 00\nPages total: 135\nPages read: 1\nPage 0: 04 A1 B2 C3\n' \
    | tee "$1/kvxputer/nfc/last_dump.nfc" > "$1/kvxputer/nfc/badge.nfc"
  printf '[{"epc":"E2801160600002084A5B3C1D","name":"Box 7","notes":"Shelf 2","tid":"E2801160","watch":true}]\n' > "$1/kvxputer/uhf/library.json"
  printf 'region=3\nadvanced=1\nlast_epc=E2801160600002084A5B3C1D\n' > "$1/.config/kvxputerzero/uhf/settings.txt"
  mkdir -p "$1/remotes/Audio" "$1/kvxputer/"{ir,badusb}
  printf 'Filetype: IR signals file\nVersion: 1\n#\nname: Power\ntype: parsed\nprotocol: NEC\naddress: 04 00 00 00\ncommand: 08 00 00 00\n#\nname: Vol_up\ntype: raw\nfrequency: 38000\nduty_cycle: 0.330000\ndata: 9000 4500 560 560 560 1690 560\n' \
    | tee "$1/remotes/amp.ir" "$1/remotes/Audio/amp_two.ir" > "$1/kvxputer/ir/tv.ir"
  printf 'REM sample\nDELAY 300\nSTRING hello\nENTER\n' > "$1/kvxputer/badusb/hello.txt"
  printf 'transport=2\nlast_mode=0\n' > "$1/.config/kvxputerzero/hid_remote.txt"
  mkdir "$1/bin" # Audio Bypass sees an adapter, but the real one stays untouched
  printf '#!/bin/sh\necho /org/bluez/hci0\n' > "$1/bin/busctl"
  # Sample networks and Bluetooth devices, so that nothing is scanned for real.
  cat > "$1/bin/nmcli" <<'SH'
#!/bin/sh
case "$*" in
*CHAN,FREQ*) printf '%s\n' '6:2437 MHz:78:Casa Lopez:50\:C7\:BF\:11\:22\:33:WPA2' \
  '11:2462 MHz:64::AC\:DE\:48\:00\:11\:22:WPA2 WPA3' '36:5180 MHz:40:Cafe Libre:00\:11\:22\:33\:44\:55:' \
  '1:2412 MHz:30:DIRECT-HP-Printer:3C\:52\:82\:01\:02\:03:WPA2' ;;
*DEVICE,TYPE*) echo wlan0:wifi ;;
esac
SH
  cat > "$1/bin/bluetoothctl" <<'SH'
#!/bin/sh
case "$*" in
*scan*) printf '[NEW] Device %s\n' 'F0:18:98:AA:BB:CC Ana' '3C:5A:B4:01:02:03 Buds'; sleep 1 ;;
devices*) printf 'Device %s\n' 'F0:18:98:AA:BB:CC Ana' '3C:5A:B4:01:02:03 Buds' ;;
show*) echo 'Powered: yes' ;;
esac
SH
  chmod +x "$1/bin/"*
  mkdir -p "$1/kvxputer/gps/captures" "$1/kvxputer/maps"
  printf '%s\n' 'WigleWifi-1.6,appRelease=kvxputerzero' \
    'MAC,SSID,AuthMode,FirstSeen,Channel,Frequency,RSSI,CurrentLatitude,CurrentLongitude,AltitudeMeters,AccuracyMeters,RCOIs,MfgrId,Type,PMF' \
    '50:C7:BF:11:22:33,Casa Lopez,WPA2,2026-01-05 10:20:30,6,2437,-52,-34.6037,-58.3816,20,5,,,WIFI,none' \
    '00:11:22:33:44:55,Cafe Libre,Open,2026-01-05 10:21:00,36,5180,-70,-34.6040,-58.3820,20,5,,,WIFI,' \
    'F0:18:98:AA:BB:CC,Ana,BLE,2026-01-05 10:22:00,0,2402,-60,-34.6035,-58.3810,20,5,,4c001007,BLE,' \
    > "$1/kvxputer/gps/captures/wd_001.csv"
  printf '[{"id":"1","name":"Casa","category":"home","notes":"","lat":-34.6037,"lon":-58.3816,"created":1,"updated":1,"pinned":true},%s]\n' \
    '{"id":"2","name":"Cafe","category":"food","notes":"WiFi","lat":-34.61,"lon":-58.39,"created":2,"updated":2,"pinned":false}' \
    > "$1/kvxputer/maps/places.json"
  python3 -I - "$1/.config/kvxputerzero/weather_cache_-34.60_-58.38.json" <<'PY'
import json, sys, time
day = int(time.time()) // 86400 * 86400
hours, days = range(168), range(7)
json.dump({
    "utc_offset_seconds": 0,
    "current": {"temperature_2m": 21, "apparent_temperature": 20, "relative_humidity_2m": 60, "wind_speed_10m": 14,
                "wind_direction_10m": 90, "precipitation": 0, "pressure_msl": 1013, "weather_code": 2, "is_day": 1},
    "hourly": {"time": [day + 3600 * h for h in hours], "temperature_2m": [15 + h % 12 for h in hours],
               "precipitation_probability": [h * 3 % 100 for h in hours], "precipitation": [0 for h in hours],
               "weather_code": [(0, 2, 3, 61, 95)[h % 5] for h in hours], "wind_speed_10m": [5 + h % 20 for h in hours],
               "wind_direction_10m": [90 for h in hours], "pressure_msl": [1005 + h % 15 for h in hours],
               "relative_humidity_2m": [40 + h % 50 for h in hours], "uv_index": [h % 11 for h in hours]},
    "daily": {"time": [day + 86400 * d for d in days], "weather_code": [0, 2, 3, 61, 95, 45, 71],
              "temperature_2m_max": [20 + d for d in days], "temperature_2m_min": [10 + d for d in days],
              "precipitation_probability_max": [10 * d for d in days], "precipitation_sum": [d for d in days],
              "sunrise": [day + 86400 * d + 21600 for d in days], "sunset": [day + 86400 * d + 72000 for d in days],
              "wind_speed_10m_max": [20 + d for d in days], "wind_direction_10m_dominant": [90 for d in days],
              "uv_index_max": [5 + d % 5 for d in days]}}, open(sys.argv[1], "w"))
PY
}

offline=(unshare -cn) # weather shows the sample data, not today's; the map fetches nothing
unshare -cn true 2>/dev/null || offline=()
# These run without network and without this PC's cameras (usb starts a file server, dictionary downloads its index):
# the desktop build would open a real webcam.
private=(unshare -cnm --keep-caps bash -c 'for v in /dev/video*; do [[ ! -e $v ]] || mount --bind /dev/null "$v" || exit 1; done
  exec setpriv --ambient-caps=-all --inh-caps=-all "$@"' _)
hidden='^(ai|analyzer|camera|dictionary|gps|network|others|radio|remotes|sound|tags|tools5|usb)$'
if ! "${private[@]}" true; then
  echo "ai, analyzer, camera, dictionary, gps, network, others, radio, remotes, sound, tags, tools5 and usb skipped: cannot hide the network and cameras of this PC" >&2
  PARTS="$(tr ' ' '\n' <<< "$PARTS" | { grep -vE "$hidden" || true; } | xargs)"
fi

pids=()
for lang in "$@"; do
  for part in $PARTS; do
    while (($(jobs -rp | wc -l) >= MAX_JOBS)); do sleep 0.1; done
    home="$(mktemp -d)"
    seed "$home" "$lang"
    script="$home/$part.uiscript"
    { if [[ $lang == qps ]]; then printf '%s\n' "lang $pseudo" "wait 60" "page config" "wait 60"; fi; sed "s|~|$home|" "scripts/ui_lang/$part.uiscript"; } > "$script"
    net=()
    if [[ $part =~ ^(map|weather)$ ]]; then net=(${offline[@]+"${offline[@]}"}); fi
    if [[ $part =~ $hidden ]]; then net=("${private[@]}"); fi
    (
      trap 'rm -rf "$home"' EXIT
      # No sound, microphone or system services of this PC.
      env -u XDG_CONFIG_HOME HOME="$home" PATH="$home/bin:$PATH" XDG_RUNTIME_DIR="$home" PULSE_SERVER=none \
        ALSA_CONFIG_PATH=/dev/null DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent \
        SDL_AUDIODRIVER=dummy SDL_VIDEODRIVER=offscreen KVX_SKIP_BOOT=1 \
        KVX_UI_SCRIPT="$script" KVX_AUDIT_DIR="$OUT/$lang" \
        timeout 120 ${net[@]+"${net[@]}"} "$BIN" > "$OUT/$lang-$part.log" 2>&1
    ) &
    pids+=($!)
  done
done
status=0
for pid in "${pids[@]}"; do wait "$pid" || status=1; done
for lang in "$@"; do
  sed -n 's/.*ui script cut: //p' "$OUT/$lang"-*.log | sort -u > "$OUT/$lang.cut.txt"
  echo "$lang: $(ls "$OUT/$lang" 2>/dev/null | wc -l) screenshots in $OUT/$lang, $(wc -l < "$OUT/$lang.cut.txt") cut texts"
done
exit $status
