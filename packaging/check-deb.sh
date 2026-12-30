#!/bin/sh
# Installs the package in a clean container, as a user would, and starts
# the program there on a display nobody sees.
#
#   packaging/check-deb.sh FILE.deb [IMAGE]       default image: debian:13
#
# It passes if apt installs the package with its dependencies, the files a
# desktop needs are in their place (program, menu entry, icon) and the
# program is still running, with a window open, after three seconds.
set -eu

deb=$(readlink -f "$1")
image=${2:-debian:13}

docker run --rm -i -v "$deb:/tmp/package.deb:ro" "$image" sh -s <<'INSIDE'
set -eu
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends /tmp/package.deb libgtk-3-bin \
  >/dev/null

test -x /usr/bin/manzolo-commander
# The one for the terminal: it starts, and says which version it is.
mcommander --version | grep -q '^mcommander [0-9.]* archives ssh' ||
  { echo "mcommander does not start" >&2; exit 1; }
# Installed without recommends, as a minimal system is: the SVG loader
# comes all the same, or the icons would be GTK's "missing" sign.
dpkg -s librsvg2-common >/dev/null 2>&1 ||
  { echo "librsvg2-common did not come with the package" >&2; exit 1; }
test -f /usr/share/applications/it.manzolo.Commander.desktop
test -f /usr/share/icons/hicolor/scalable/apps/it.manzolo.Commander.svg
test -f /usr/share/doc/manzolo-commander/copyright
# The example plugin is a model for the source, not installed.
! ls /usr/lib/*/manzolo-commander/plugins/example.so >/dev/null 2>&1 ||
  { echo "the example plugin was installed" >&2; exit 1; }
ls /usr/lib/*/manzolo-commander/plugins/pdf-preview.so \
   /usr/lib/*/manzolo-commander/plugins/media-preview.so \
   /usr/lib/*/manzolo-commander/plugins/disk-usage.so >/dev/null

broadwayd :5 >/dev/null 2>&1 &
sleep 1
status=0
GDK_BACKEND=broadway BROADWAY_DISPLAY=:5 \
  timeout 3 manzolo-commander 2>/tmp/errors || status=$?
# 124: still running when the time was up, which is what a healthy file manager
# with a window open does.
if [ "$status" -ne 124 ]; then
  echo "the program ended by itself (status $status)" >&2
  cat /tmp/errors >&2
  exit 1
fi
# Every plugin installed must load: a missing library would show here.
if grep -E 'CRITICAL|cannot open display|error|not a loadable' /tmp/errors >&2; then
  exit 1
fi
. /etc/os-release
echo "ok: manzolo-commander $(dpkg-query -W -f='${Version}' manzolo-commander) installs and starts on $PRETTY_NAME"
INSIDE
