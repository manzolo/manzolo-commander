#!/bin/sh
# Every test of the program, the window test too (on broadwayd), in a clean
# Debian 13: what the GitHub Action runs. By hand:
#
#   docker run --rm -v "$PWD:/src:ro" -v "$PWD/dist:/out" debian:13 \
#     sh /src/packaging/ci-test.sh
#
# The source is read from $1 (default /src) and not written to; the
# window test's pictures go to /out/snapshots when /out is there.
set -eu

src=${1:-/src}
export DEBIAN_FRONTEND=noninteractive

apt-get update -qq
apt-get install -y -qq --no-install-recommends \
  build-essential meson ninja-build pkg-config libgtk-3-dev libgtk-3-bin libpoppler-glib-dev libarchive-dev \
  dbus bash git fonts-dejavu-core shared-mime-info adwaita-icon-theme \
  librsvg2-common gvfs gvfs-daemons gvfs-backends 7zip libgstreamer1.0-dev gstreamer1.0-gtk3 \
  gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-tools \
  openssh-server libssh2-1-dev procps libncurses-dev tmux >/dev/null

# As a user, not as root: root reads even a file nobody may read, and the
# tests try that.
useradd -m tester
mkdir /tmp/work
tar -C "$src" --exclude=./build --exclude=./dist --exclude=./.git -cf - . |
  tar -C /tmp/work -xf -
chown -R tester /tmp/work

# A server that wants a password, for the SFTP of the program itself: only
# root can start one. The tests get the password wrong on purpose, and OpenSSH
# would shut them out for a while.
useradd -m guest
echo guest:made-up | chpasswd
mkdir -p /run/sshd
/usr/sbin/sshd -p 2222 -o ListenAddress=127.0.0.1 -o PasswordAuthentication=yes \
  -o PerSourcePenalties=no

status=0
# A session bus, as a desktop has (dbus-run-session): GTK asks it for the
# dialog of a disk that wants a password, and fails without one.
# A runtime folder, as a desktop session has: without it GTK looks for
# broadwayd's socket under $HOME, which a test changes.
mkdir -m 700 /tmp/runtime && chown tester /tmp/runtime
su tester -c 'export XDG_RUNTIME_DIR=/tmp/runtime &&
              export MC_TEST_TRASH_SESSION=1 MC_EXPECT_MEDIA=1 MC_EXPECT_SEVEN_ZIP=1 MC_EXPECT_SSHD=1 &&
              export MC_TEST_SFTP_PASSWORD=made-up MC_TEST_SFTP_PASSWORD_URI=sftp://guest@127.0.0.1:2222/ &&
              cd /tmp/work && meson setup build >/dev/null &&
              dbus-run-session -- meson test -C build --print-errorlogs' || status=$?
if [ -d /out ]; then
  mkdir -p /out/snapshots
  cp -r /tmp/work/build/snapshots/. /out/snapshots/ 2>/dev/null || true
fi
exit $status
