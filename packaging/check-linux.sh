#!/bin/sh
# Installs an .rpm or a .pkg.tar.zst in a clean container, as a user would,
# and starts the program there on a display nobody sees.
#
#   packaging/check-linux.sh FILE
#
# It passes if the package installs with its dependencies, the files a
# desktop needs are in their place and the program is still running, with a
# window open, after three seconds. The Debian one is check-deb.sh.
set -eu

file=$(readlink -f "$1")
case $file in
  *.rpm) image=fedora:latest install='dnf -q -y --setopt=install_weak_deps=False install /tmp/package.rpm /usr/bin/broadwayd' ;;
  *.pkg.tar.zst) image=archlinux:latest install='pacman -Sy >/dev/null && pacman -U --noconfirm /tmp/package.pkg.tar.zst' ;;
  *) echo "$0: not an .rpm or a .pkg.tar.zst: $file" >&2; exit 2 ;;
esac
case $file in *.rpm) inside=/tmp/package.rpm ;; *) inside=/tmp/package.pkg.tar.zst ;; esac

docker run --rm -i -v "$file:$inside:ro" -e INSTALL="$install" "$image" sh -s <<'INSIDE'
set -eu
sh -c "$INSTALL" >/tmp/install.log 2>&1 || { tail -n 20 /tmp/install.log >&2; exit 1; }

test -x /usr/bin/manzolo-commander
mcommander --version | grep -q '^mcommander [0-9.]* archives ssh' ||
  { echo "mcommander does not start" >&2; exit 1; }
test -f /usr/share/applications/it.manzolo.Commander.desktop
test -f /usr/share/icons/hicolor/scalable/apps/it.manzolo.Commander.svg
test -f /usr/share/licenses/manzolo-commander/LICENSE
ls /usr/lib*/manzolo-commander/plugins/pdf-preview.so \
   /usr/lib*/manzolo-commander/plugins/media-preview.so \
   /usr/lib*/manzolo-commander/plugins/compress.so \
   /usr/lib*/manzolo-commander/plugins/disk-usage.so >/dev/null

broadwayd :5 >/dev/null 2>&1 &
sleep 1
status=0
GDK_BACKEND=broadway BROADWAY_DISPLAY=:5 \
  timeout 3 manzolo-commander 2>/tmp/errors || status=$?
# 124: still running when the time was up, as a healthy window does.
if [ "$status" -ne 124 ]; then
  echo "the program ended by itself (status $status)" >&2
  cat /tmp/errors >&2
  exit 1
fi
if grep -E 'CRITICAL|cannot open display|error|not a loadable' /tmp/errors >&2; then
  exit 1
fi
. /etc/os-release
echo "ok: manzolo-commander installs and starts on $PRETTY_NAME"
INSIDE
