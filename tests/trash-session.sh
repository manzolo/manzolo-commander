#!/bin/sh
# The wastebasket through GVfs (restore, empty), in a session of its own: a
# private D-Bus with its own GVfs, a home made for it. The real wastebasket
# of the person at the keyboard is never touched.
#
#   tests/trash-session.sh BUILD_DIR [window]
#
# With "window", what the window says of it (tests/gui-tools.c, test_trash).
#
# Run only where MC_TEST_TRASH_SESSION=1 says so (packaging/ci-test.sh, in a
# container); skipped (77, for meson) anywhere else, and where dbus-run-session
# or GVfs are missing.
set -eu
build=$1
[ "${MC_TEST_TRASH_SESSION:-}" = 1 ] || {
  echo "the GVfs session test runs in packaging/ci-test.sh only: skipped" >&2
  exit 77
}
command -v dbus-run-session >/dev/null 2>&1 &&
  [ -d /usr/share/dbus-1/services ] &&
  ls /usr/share/dbus-1/services/org.gtk.vfs.Daemon.service >/dev/null 2>&1 || {
  echo "dbus-run-session or GVfs is missing: skipped" >&2
  exit 77
}
home=$(mktemp -d)
trap 'rm -rf "$home"' EXIT
if [ "${2:-}" = window ]; then
  command -v broadwayd >/dev/null 2>&1 || exit 77
  # GVfs sees a wastebasket being made, not the folder it is made in.
  mkdir "$home/data"
  HOME=$home XDG_DATA_HOME=$home/data GUI_HOME=$home GUI_VFS=gvfs \
    GUI_SNAPSHOT_BUILD=$build GUI_PROGRAM=$build/gui-tools GUI_DISPLAY=:96 \
    MC_TEST_TRASH=1 \
    dbus-run-session -- "$(dirname "$0")/gui-snapshot.sh" "$build/snapshots"
  exit
fi
# GVfs's daemons start with the bus, and take its HOME: the test's own.
HOME=$home XDG_DATA_HOME=$home/data MC_TEST_HOME=$home MC_TEST_GVFS=1 \
  dbus-run-session -- "$build/test-operations" -p /operations/restore-and-empty
