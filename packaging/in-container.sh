#!/bin/sh
# The part of build-deb.sh that runs inside the container: compiles, runs
# the tests, and puts the installed files in a .deb under /out.
set -eu

name=manzolo-commander
export DEBIAN_FRONTEND=noninteractive

apt-get update -qq
apt-get install -y -qq --no-install-recommends \
  build-essential meson ninja-build pkg-config libgtk-3-dev \
  libpoppler-glib-dev libarchive-dev libssh2-1-dev libgstreamer1.0-dev dpkg-dev git \
  libncurses-dev tmux >/dev/null

# A copy to work on: the source is mounted read-only.
mkdir /work
tar -C /src --exclude=./build --exclude=./dist --exclude=./.git -cf - . |
  tar -C /work -xf -
cd /work

version=$(sed -n "s/^  version: '\(.*\)',$/\1/p" meson.build)
arch=$(dpkg --print-architecture)
[ -n "$version" ] || { echo "no version in meson.build" >&2; exit 1; }

meson setup /tmp/build --prefix=/usr --buildtype=release -Dstrip=true >/dev/null
meson compile -C /tmp/build
# A package is not made of a program that fails its tests.
meson test -C /tmp/build --print-errorlogs

pkg=/tmp/pkg
DESTDIR=$pkg meson install -C /tmp/build --no-rebuild >/dev/null

install -D -m 644 LICENSE "$pkg/usr/share/doc/$name/copyright"

# The libraries the program and its plugins need, as the packages that
# provide them (the PDF preview brings Poppler, Compress libarchive).
mkdir -p /tmp/shlibs/debian
printf 'Source: %s\n\nPackage: %s\nArchitecture: any\n' "$name" "$name" \
  > /tmp/shlibs/debian/control
depends=$(cd /tmp/shlibs && dpkg-shlibdeps -O "$pkg/usr/bin/$name" \
  "$pkg/usr/bin/mcommander" \
  $(find "$pkg/usr/lib" -name '*.so') |
  sed -n 's/^shlibs:Depends=//p')
[ -n "$depends" ] || { echo "no dependencies found" >&2; exit 1; }
# The icons are SVG (the program's own, and the symbolic ones Adwaita 48
# keeps for actions): GTK draws them only with this loader, which GTK
# merely recommends, and a system installed without recommends lacks.
depends="$depends, librsvg2-common"

mkdir "$pkg/DEBIAN"
cat > "$pkg/DEBIAN/control" <<CONTROL
Package: $name
Version: $version
Architecture: $arch
Maintainer: Manzolo <manzolo@libero.it>
Installed-Size: $(du -sk --exclude=DEBIAN "$pkg" | cut -f1)
Depends: $depends
Recommends: 7zip, git, sshfs, libvte-2.91-0, gvfs-backends, gvfs-fuse, manzolo-notepad, gstreamer1.0-gtk3,
 gstreamer1.0-plugins-base, gstreamer1.0-plugins-good
Section: utils
Priority: optional
Description: light two-panel file manager, extensible with plugins
 A file manager in C and GTK3 in the tradition of Midnight Commander: two
 panels, function keys, copy, move and delete in the background, network
 locations and archives through GVfs, icons for every kind of file, a bar
 of bookmarks, a preview pane (images, text, the first page of PDFs) and
 Compress, for a zip, 7z or tar of the selection, with a password too. Plugins add kinds of location, menu entries and previewers.
 With it comes "mcommander", the same two panels in a terminal.
CONTROL

deb=/out/${name}_${version}_${arch}.deb
dpkg-deb --root-owner-group --build "$pkg" "$deb" >/dev/null
chown "$HOST_UID:$HOST_GID" "$deb"
echo "built $deb"
