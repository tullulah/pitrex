#!/bin/sh
# relanzar.sh <host> <card path> -- start a program from the PiTrex's card, from whatever is
# running, with no hand on the power switch.
#
#   tools/wifipush.py --save games/x.img <host> x.img     first, the new build to the card
#   tools/relanzar.sh <host> games/x.img                  then this
#
# A running game answers a launch by going back to the menu (netmon_client.c, netmon_launch:
# the four buttons' gesture); the menu answers the next one by starting the file, the path
# every menu selection takes.
# NOT wifipush.py <host> x.img over a running game: that left the PiTrex black (2026-12-11).
HOST=$1; P=$2
D=$(dirname "$0")
[ -n "$HOST" ] && [ -n "$P" ] || { echo "usage: relanzar.sh <host> <card path>" >&2; exit 2; }
# 1. back to the menu: a game takes any launch as that; the menu itself takes the path "menu"
#    as a file it cannot find and stays where it is
python3 "$D/wifipush.py" --launch menu "$HOST" >/dev/null 2>&1
# 2. the menu starts the file, once its network is up again (a few seconds after a game left)
for i in $(seq 1 30); do
    sleep 2
    out=$(python3 "$D/wifipush.py" --launch "$P" "$HOST" 2>&1) && { echo "$out"; exit 0; }
    case "$out" in *"could not launch"*) echo "$out" >&2; exit 1;; esac
done
echo "relanzar.sh: no menu answered to start $P" >&2
exit 1
