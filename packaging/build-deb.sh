#!/bin/sh
# Builds the Debian package of the program in a clean container, so that it
# does not depend on what is installed on this computer.
#
#   packaging/build-deb.sh            prints the path of the .deb, one line
#
# The container is Debian 13 by default: a program compiled there runs on
# Debian 13 and on what is newer (Ubuntu 26.04), while one compiled on a
# newer system asks for a C library that Debian 13 does not have. Another
# image can be named with DEB_BUILD_IMAGE.
#
# Needs docker. The package goes to dist/; the log goes to stderr. Building
# knows nothing of where packages are published.
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
image=${DEB_BUILD_IMAGE:-debian:13}
out=$root/dist

mkdir -p "$out"
docker run --rm \
  -v "$root:/src:ro" -v "$out:/out" \
  -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" \
  "$image" sh /src/packaging/in-container.sh >&2

# The newest package: the one just built.
ls -t "$out"/*.deb | head -n 1
