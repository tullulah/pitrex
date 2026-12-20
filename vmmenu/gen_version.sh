#!/bin/sh
# gen/vmm_version.h: the version the menu shows under its list (src/vmm_logo.c). Rewritten only
# when it changes, so a new version rebuilds that one file and nothing else.
#   gen_version.sh VERSION OUT
line="#define VMM_VERSION \"${1:-unknown}\""
mkdir -p "$(dirname "$2")" || exit 1
[ "$(cat "$2" 2>/dev/null)" = "$line" ] || printf '%s\n' "$line" > "$2" || exit 1
echo ok
