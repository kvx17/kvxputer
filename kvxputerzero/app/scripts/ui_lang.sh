#!/usr/bin/env bash
# Screenshot the translated shell in each language, off screen, with throwaway settings.
# Usage: scripts/ui_lang.sh OUT_DIR LANG...      (KVX_BIN overrides the desktop binary)
# LANG "qps" is the test language: anything still in plain English is not translatable yet.
# Text that does not fit is listed in OUT_DIR/LANG.cut.txt.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${KVX_BIN:-$ROOT/build/linux-x86-64/Debug/kvxputerzero}"
OUT="$(mkdir -p "$1" && cd "$1" && pwd)"
shift
cd "$ROOT"

pseudo="$OUT/qps.mo"
if [[ " $* " == *" qps "* ]]; then "$ROOT/scripts/i18n.py" pseudo "$pseudo"; fi

pids=()
for lang in "$@"; do
  for part in home config menus; do
    home="$(mktemp -d)"
    mkdir -p "$home/.config/kvxputerzero"
    printf '[theme]\ndark_mode=yes\nlanguage=%s\n' "$lang" > "$home/.config/kvxputerzero/kvxputerzero.conf"
    script="$home/$part.uiscript"
    { if [[ $lang == qps ]]; then printf '%s\n' "lang $pseudo" "wait 60" "page config" "wait 60"; fi; cat "scripts/ui_lang/$part.uiscript"; } > "$script"
    (
      trap 'rm -rf "$home"' EXIT
      env -u XDG_CONFIG_HOME HOME="$home" SDL_VIDEODRIVER=offscreen KVX_SKIP_BOOT=1 \
        KVX_UI_SCRIPT="$script" KVX_AUDIT_DIR="$OUT/$lang" \
        timeout 120 "$BIN" > "$OUT/$lang-$part.log" 2>&1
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
