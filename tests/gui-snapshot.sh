#!/bin/sh
# Opens the real window on a Broadway display (GTK's own, drawn in memory:
# nothing appears on screen), drives it through its actions and saves a
# picture of every step.
#
#   tests/gui-snapshot.sh [OUTPUT_DIR]      default: build/snapshots
#
# Needs broadwayd (Debian/Ubuntu: libgtk-3-bin). Exits non-zero if one of
# the checks made along the way fails.
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
out=${1:-$root/build/snapshots}
display=:98

if ! log=$(meson compile -C "$root/build" gui-snapshot example 2>&1); then
  printf '%s\n' "$log" >&2
  exit 1
fi
mkdir -p "$out"

# The settings of the person at the keyboard stay out of it.
config=$(mktemp -d)
broadwayd "$display" >/dev/null 2>&1 &
server=$!
trap 'kill "$server" 2>/dev/null; rm -rf "$config"' EXIT
sleep 1

# A GTK critical is a bug: it stops the run.
# An Italian desktop: the program speaks English all the same, and hands
# Italian back to what it starts.
G_DEBUG=fatal-criticals GDK_BACKEND=broadway BROADWAY_DISPLAY=$display \
  XDG_CONFIG_HOME=$config LANGUAGE=it LANG=it_IT.UTF-8 \
  HOME=$config MANZOLO_COMMANDER_PLUGIN_PATH=$root/build/plugins \
  "$root/build/gui-snapshot" "$out"
