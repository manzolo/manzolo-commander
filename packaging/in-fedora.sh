#!/bin/sh
# The part of build-linux.sh that runs inside Fedora: compiles, runs the
# tests that need no display, and puts the installed files in an .rpm.
set -eu

name=manzolo-commander
dnf -q -y install gcc meson ninja-build pkgconf-pkg-config gtk3-devel \
  poppler-glib-devel libarchive-devel libssh2-devel gstreamer1-devel git-core rpm-build \
  ncurses-devel tmux >/dev/null

# A copy to work on: the source is mounted read-only.
mkdir /work
tar -C /src --exclude=./build --exclude=./dist --exclude=./.git -cf - . |
  tar -C /work -xf -
cd /work
version=$(sed -n "s/^  version: '\(.*\)',$/\1/p" meson.build)
[ -n "$version" ] || { echo "no version in meson.build" >&2; exit 1; }

meson setup /tmp/build --prefix=/usr --buildtype=release -Dstrip=true >/dev/null
meson compile -C /tmp/build
meson test -C /tmp/build --no-suite window --print-errorlogs
DESTDIR=/tmp/files meson install -C /tmp/build --no-rebuild >/dev/null
install -D -m 644 LICENSE "/tmp/files/usr/share/licenses/$name/LICENSE"

# The libraries needed are found by rpm itself. librsvg2 draws the icons,
# all SVG: GTK alone does not ask for it.
cat > /tmp/package.spec <<SPEC
%global debug_package %{nil}
Name: $name
Version: $version
Release: 1%{?dist}
Summary: Light two-panel file manager, extensible with plugins
License: MIT
URL: https://github.com/manzolo/$name
Requires: librsvg2, hicolor-icon-theme
Recommends: 7zip, git-core, vte291, fuse-sshfs, gvfs-fuse, gvfs-smb, gstreamer1-plugins-good-gtk

%description
A file manager in C and GTK3 in the tradition of Midnight Commander and Total
Commander: two panels, function keys, archives, network locations, a preview
pane and plugins.

%install
cp -a /tmp/files/. %{buildroot}/

%files
$(cd /tmp/files && find . \( -type f -o -type l \) | sed 's/^\.//')
SPEC
rpmbuild -bb --define "_rpmdir /tmp/rpms" /tmp/package.spec >/dev/null
cp /tmp/rpms/*/*.rpm /out/
chown "$HOST_UID:$HOST_GID" /out/*.rpm
ls /tmp/rpms/*/*.rpm
