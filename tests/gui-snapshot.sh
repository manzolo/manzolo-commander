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
# GUI_DISPLAY: another number, for two runs at once.
display=${GUI_DISPLAY:-:98}

# Without broadwayd there is nothing to run on: skipped (77, for meson).
command -v broadwayd >/dev/null 2>&1 || {
  echo "broadwayd is missing: the window test is skipped" >&2
  exit 77
}
# Run by "meson test" (make test), everything is built already; by hand,
# everything is built first, plugins included.
build=${GUI_SNAPSHOT_BUILD:-$root/build}
if [ -z "${GUI_SNAPSHOT_BUILD:-}" ]; then
  if ! log=$( (meson compile -C "$build" &&
               meson compile -C "$build" gui-snapshot) 2>&1); then
    printf '%s\n' "$log" >&2
    exit 1
  fi
  # Where libarchive is, Compress must be there: its steps are not skipped.
  if pkg-config --exists libarchive 2>/dev/null; then
    MC_EXPECT_COMPRESS=1
    export MC_EXPECT_COMPRESS
  fi
fi
mkdir -p "$out"

# The settings of the person at the keyboard stay out of it.
# GUI_HOME: one that is there already, with GVfs of its own (trash-session.sh).
config=${GUI_HOME:-$(mktemp -d)}
broadwayd "$display" >/dev/null 2>&1 &
server=$!
trap 'kill "$server" 2>/dev/null; rm -rf "$config"' EXIT
# A program of its own for text, the default in this config only: F3 must
# find it for a link to a text and for a text without extension too.
mkdir -p "$config/.local/share/applications"
printf '%s\n' '[Desktop Entry]' 'Type=Application' 'Name=Test Viewer' \
  'Exec=true %U' 'MimeType=text/plain;' \
  >"$config/.local/share/applications/mc-test-viewer.desktop"
# ...and another one for text, not the default: Open With offers it.
printf '%s\n' '[Desktop Entry]' 'Type=Application' 'Name=Other Editor' \
  'Exec=true %U' 'MimeType=text/plain;' \
  >"$config/.local/share/applications/mc-test-other.desktop"
# GIO lists a folder's programs by type from its index (what
# update-desktop-database writes), not from the files themselves.
printf '%s\n' '[MIME Cache]' \
  'text/plain=mc-test-viewer.desktop;mc-test-other.desktop;' \
  >"$config/.local/share/applications/mimeinfo.cache"
printf '%s\n' '[Default Applications]' 'text/plain=mc-test-viewer.desktop' \
  >"$config/mimeapps.list"
# A real video of 2 s for the player of the media-preview plugin, where
# GStreamer's tools are there to make it.
if command -v gst-launch-1.0 >/dev/null 2>&1 &&
   gst-launch-1.0 -q videotestsrc num-buffers=30 ! \
     video/x-raw,width=320,height=180,framerate=15/1 ! vp8enc ! webmmux ! \
     filesink location="$config/clip.webm" >/dev/null 2>&1; then
  MC_TEST_MEDIA=$config/clip.webm
  export MC_TEST_MEDIA
fi
sleep 1

# A GTK critical is a bug: it stops the run.
# An Italian desktop: the program speaks English all the same, and hands
# Italian back to what it starts.
# GIO_USE_VFS=local: GVfs of this PC stays out (its wastebasket above all);
# a file sent to the wastebasket goes to the one under HOME.
# GIO_USE_VOLUME_MONITOR=unix: the same for the disks (the bar's are fakes),
# and GVfs's monitors, installed but not running in a container, stay out.
GIO_USE_VOLUME_MONITOR=unix GIO_USE_VFS=${GUI_VFS:-local} G_DEBUG=fatal-criticals GDK_BACKEND=broadway BROADWAY_DISPLAY=$display \
  XDG_CONFIG_HOME=$config LANGUAGE=it LANG=it_IT.UTF-8 \
  HOME=$config MANZOLO_COMMANDER_PLUGIN_PATH=$build/plugins \
  "${GUI_PROGRAM:-$build/gui-snapshot}" "$out"
