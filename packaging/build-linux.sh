#!/bin/sh
# Builds the package of another Linux, in a clean container of its own:
#
#   packaging/build-linux.sh fedora     an .rpm, for the Fedora of now
#   packaging/build-linux.sh arch       a .pkg.tar.zst, for Arch and its kin
#
# Prints the path of the package. It goes to dist/, the log to stderr. The
# Debian one is build-deb.sh. Needs docker.
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
case ${1:-} in
  fedora) image=fedora:latest ending=rpm ;;
  arch)   image=archlinux:latest ending=pkg.tar.zst ;;
  *) echo "usage: $0 fedora|arch" >&2; exit 2 ;;
esac

mkdir -p "$root/dist"
docker run --rm \
  -v "$root:/src:ro" -v "$root/dist:/out" \
  -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" \
  "$image" sh "/src/packaging/in-$1.sh" >&2

# The newest package: the one just built.
ls -t "$root"/dist/*."$ending" | head -n 1
