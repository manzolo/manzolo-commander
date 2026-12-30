#!/bin/sh
# The pictures of the README, taken from the real program: the newest package
# of dist/ installed in an Ubuntu 26.04 container with the Yaru theme, shown
# on a display nobody sees and driven from outside (see inside.sh).
#
#   docs/screenshots/make.sh [SCENE...]      default: every scene
#
# Needs docker, and a package: make deb.
set -eu

root=$(cd "$(dirname "$0")/../.." && pwd)
deb=$(ls -t "$root"/dist/*.deb | head -n 1)
image=manzolo-commander-shots

docker build -q -t "$image" - >/dev/null <<'DOCKER'
FROM ubuntu:26.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update -qq && apt-get install -y -qq --no-install-recommends \
      xvfb xfwm4 xdotool x11-apps x11-utils x11-xserver-utils imagemagick dbus dbus-x11 \
      yaru-theme-gtk yaru-theme-icon fonts-ubuntu fonts-dejavu-core \
      libglib2.0-bin shared-mime-info librsvg2-bin git zip 7zip \
      gstreamer1.0-tools gstreamer1.0-plugins-base gstreamer1.0-plugins-good \
      gstreamer1.0-gtk3 gnome-font-viewer poppler-utils procps locales \
      >/dev/null && locale-gen en_US.UTF-8 >/dev/null
DOCKER

docker run --rm -e HOST_UID="$(id -u)" -v "$deb:/pkg/$(basename "$deb"):ro" \
  -v "$root/docs/screenshots:/shots" "$image" \
  sh /shots/inside.sh "$@"
