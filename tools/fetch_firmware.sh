#!/bin/sh
# fetch_firmware.sh LIST OUT_DIR — the Pi's start-up files and the radio chips' firmware, from
# where Raspberry Pi publishes them, each checked against LIST's sha256. They are not in this
# repository: their licences are their makers' (THIRD_PARTY_NOTICES.md).
set -e
list=$1; out=$2
sum() { if command -v sha256sum >/dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -d' ' -f1; }
grep -v '^#' "$list" | while read -r want to from; do
  f=$out/$to
  [ -f "$f" ] && [ "$(sum "$f")" = "$want" ] && continue
  mkdir -p "$(dirname "$f")"
  curl -fsSL -o "$f.part" "https://raw.githubusercontent.com/$from"
  [ "$(sum "$f.part")" = "$want" ] || { echo "fetch_firmware: $from is not the file expected" >&2; exit 1; }
  mv "$f.part" "$f"
  echo "  $to"
done
