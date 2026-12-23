#!/bin/sh
# The Windows package: a folder that runs wherever it is put, zipped.
# Runs in an MSYS2 UCRT64 shell (the GitHub Action, or by hand) after
# "meson setup build && meson compile -C build":
#
#   packaging/windows/bundle.sh BUILD_DIR VERSION
#
# Makes dist/manzolo-commander-VERSION-windows-x64.zip with
#   bin/    the program, the DLLs it and its plugins load (read with ldd),
#           gdbus.exe (the session bus that keeps one window per run, as
#           on Linux)
#   lib/    the image loaders of gdk-pixbuf (the SVG icons need them) and
#           the program's plugins
#   share/  GTK's settings schemas (the file dialogs need them), the
#           Adwaita and hicolor icons, the program's own icons
set -eu

build=$1
version=$2
root=$(cd "$(dirname "$0")/../.." && pwd)
prefix=${MINGW_PREFIX:-/ucrt64}
name=manzolo-commander-$version-windows-x64
stage=$root/dist/$name
rm -rf "$stage" "$root/dist/$name.zip"
mkdir -p "$stage/bin" "$stage/share" "$stage/lib"

# Every DLL a file loads that comes from MSYS2 (Windows' own stay out).
dlls() {
    for f in "$@"; do
        ldd "$f" | awk '{print $3}' | grep -i "^$prefix/bin/.*\.dll$" || true
    done | sort -u
}

cp "$build/manzolo-commander.exe" "$stage/bin/"
for helper in gdbus.exe gspawn-win64-helper.exe gspawn-win64-helper-console.exe; do
    [ -f "$prefix/bin/$helper" ] && cp "$prefix/bin/$helper" "$stage/bin/"
done

# gdk-pixbuf's loaders, and their list with paths relative to the folder.
loaders=lib/gdk-pixbuf-2.0/2.10.0
mkdir -p "$stage/$loaders/loaders"
cp "$prefix/$loaders"/loaders/*.dll "$stage/$loaders/loaders/"
(cd "$stage" && GDK_PIXBUF_MODULEDIR="$loaders/loaders" gdk-pixbuf-query-loaders \
    | sed "s|$(cygpath -m "$stage")/||; s|$stage/||" > "$loaders/loaders.cache")

# The plugins that were built (PDF, archives, Compress).
plugins=lib/manzolo-commander/plugins
mkdir -p "$stage/$plugins"
for dll in "$build"/plugins/*.dll; do
    [ "$(basename "$dll")" = example.dll ] || cp "$dll" "$stage/$plugins/"
done

# The DLLs, three times: a DLL can bring another one.
for _ in 1 2 3; do
    for dll in $(dlls "$stage"/bin/*.exe "$stage"/bin/*.dll "$stage/$loaders"/loaders/*.dll "$stage/$plugins"/*.dll 2>/dev/null); do
        cp -n "$dll" "$stage/bin/" 2>/dev/null || true
    done
done

# Settings schemas: only GTK's and GLib's own, compiled.
mkdir -p "$stage/share/glib-2.0/schemas"
cp "$prefix"/share/glib-2.0/schemas/org.gtk.*.xml "$stage/share/glib-2.0/schemas/"
glib-compile-schemas "$stage/share/glib-2.0/schemas"

# Icons: Adwaita (GTK's own theme) without its biggest sizes, hicolor, ours.
mkdir -p "$stage/share/icons"
cp -r "$prefix/share/icons/Adwaita" "$stage/share/icons/"
rm -rf "$stage"/share/icons/Adwaita/256x256 "$stage"/share/icons/Adwaita/512x512 \
       "$stage"/share/icons/Adwaita/cursors
cp -r "$prefix/share/icons/hicolor" "$stage/share/icons/"
mkdir -p "$stage/share/icons/hicolor/scalable/apps" "$stage/share/manzolo-commander/icons"
cp "$root/data/it.manzolo.Commander.svg" "$stage/share/icons/hicolor/scalable/apps/"
cp "$root"/data/icons/*.svg "$stage/share/manzolo-commander/icons/"
mkdir -p "$stage/share/manzolo-commander/icons/toolbar"
cp "$root"/data/toolbar/*.svg "$stage/share/manzolo-commander/icons/toolbar/"
# Only the folders that hold something: hicolor comes with some 690 empty
# ones, and GTK looks into each of them at every start (measured on Windows
# 11 with its antivirus: 8 s to the window with them, 3.7 s without). And no
# icon-theme.cache: unpacking the zip gives the folders the date of that
# moment, newer than the cache, which GTK then takes for outdated and does
# not read; without the empty folders it makes no difference.
rm -f "$stage"/share/icons/*/icon-theme.cache
find "$stage/share/icons" -type d -empty -delete

# What Poppler needs to read the PDFs with fonts of the Far East.
[ -d "$prefix/share/poppler" ] && cp -r "$prefix/share/poppler" "$stage/share/"

cp "$root/LICENSE" "$stage/LICENSE.txt"
cat > "$stage/README.txt" <<EOF
Manzolo Commander $version for Windows (64 bit)

Start it with bin\\manzolo-commander.exe. The folder can live anywhere (a USB
stick too): nothing is installed, and deleting the folder removes it.
Settings and bookmarks are kept in %LOCALAPPDATA%\\manzolo-commander.

https://github.com/manzolo/manzolo-commander
EOF

(cd "$root/dist" && zip -qr9 "$name.zip" "$name")
echo "package: dist/$name.zip, $(du -h "$root/dist/$name.zip" | cut -f1) ($(du -sh "$stage" | cut -f1) unpacked)"
