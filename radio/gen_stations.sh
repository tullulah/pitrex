#!/bin/sh
# gen_stations.sh <stations.cfg> <header> — the built-in stations as a C string
# (STATIONS_DEFAULT); the header is written again only when it would change.
set -e
mkdir -p "$(dirname "$2")"
awk 'BEGIN { print "#define STATIONS_DEFAULT \\" }
     { gsub(/\\/, "\\\\"); gsub(/"/, "\\\""); print "    \"" $0 "\\n\" \\" }
     END { print "    \"\"" }' "$1" > "$2.new"
if cmp -s "$2.new" "$2"; then rm -f "$2.new"; else mv "$2.new" "$2"; fi
