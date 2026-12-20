#!/bin/sh
# Runs test-media-player on a Broadway display of its own (GTK's, drawn in
# memory): the player is a GTK widget. Skipped (77) without broadwayd.
set -eu
command -v broadwayd >/dev/null 2>&1 || { echo "broadwayd is missing: skipped" >&2; exit 77; }
display=${MEDIA_DISPLAY:-:97}
broadwayd "$display" >/dev/null 2>&1 &
server=$!
trap 'kill "$server" 2>/dev/null' EXIT
sleep 1
GDK_BACKEND=broadway BROADWAY_DISPLAY=$display G_DEBUG=fatal-criticals "$1"
