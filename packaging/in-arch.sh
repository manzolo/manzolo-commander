#!/bin/sh
# The part of build-linux.sh that runs inside Arch: makepkg compiles, runs
# the tests that need no display, and makes the .pkg.tar.zst.
set -eu

name=manzolo-commander
pacman -Syu --noconfirm --needed base-devel meson git tmux \
  $(echo "'gtk3' 'librsvg' 'poppler-glib' 'libarchive' 'gstreamer' 'gvfs' 'ncurses' 'libssh2'" | tr -d "'") >/dev/null

# makepkg refuses to run as root.
useradd -m maker
mkdir /work
tar -C /src --exclude=./build --exclude=./dist --exclude=./.git -cf - . |
  tar -C /work -xf -
version=$(sed -n "s/^  version: '\(.*\)',$/\1/p" /work/meson.build)
[ -n "$version" ] || { echo "no version in meson.build" >&2; exit 1; }

mkdir /package
cat > /package/PKGBUILD <<PKGBUILD
pkgname=$name
pkgver=$version
pkgrel=1
pkgdesc='Light two-panel file manager, extensible with plugins'
arch=(x86_64)
url='https://github.com/manzolo/$name'
license=(MIT)
options=(!debug)
depends=('gtk3' 'librsvg' 'poppler-glib' 'libarchive' 'gstreamer' 'gvfs' 'ncurses' 'libssh2')
makedepends=(meson)
optdepends=('7zip: 7z archives and passwords' 'git: the Git column' 'sshfs: SSH folders without GVfs' 'gvfs-smb: Windows shares' 'gst-plugin-gtk: play audio and video' 'gst-plugins-good: play audio and video' 'manzolo-notepad: the editor of F4')

build() {
  meson setup /tmp/build /work --prefix=/usr --buildtype=release
  meson compile -C /tmp/build
}

check() {
  meson test -C /tmp/build --no-suite window --print-errorlogs
}

package() {
  DESTDIR="\$pkgdir" meson install -C /tmp/build --no-rebuild
  install -D -m 644 /work/LICENSE "\$pkgdir/usr/share/licenses/$name/LICENSE"
}
PKGBUILD
chown -R maker /work /package
su maker -c 'cd /package && PACKAGER="Manzolo <manzolo@libero.it>" makepkg --noconfirm'
cp /package/*.pkg.tar.zst /out/
chown "$HOST_UID:$HOST_GID" /out/*.pkg.tar.zst
ls /package/*.pkg.tar.zst
