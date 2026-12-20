#!/bin/sh
# The real connection dialog on its own Broadway display, with fake sshfs.
set -eu
command -v broadwayd >/dev/null 2>&1 || { echo "broadwayd is missing: skipped" >&2; exit 77; }
display=${SSH_PLACES_DISPLAY:-:96}
root=$(mktemp -d)
mkdir -p "$root/runtime"
chmod 700 "$root/runtime"
# Its socket goes in the runtime folder: the same one the test will use.
XDG_RUNTIME_DIR="$root/runtime" broadwayd "$display" >"$root/broadway.log" 2>&1 &
server=$!
trap 'kill "$server" 2>/dev/null || true; rm -rf "$root"' EXIT
sleep 1
kill -0 "$server" 2>/dev/null || { cat "$root/broadway.log"; echo "Broadway cannot start: skipped"; exit 77; }
mkdir -p "$root/bin" "$root/config" "$root/home"
cat >"$root/bin/sshfs" <<'SCRIPT'
#!/bin/sh
if [ -f "$XDG_RUNTIME_DIR/ssh-slow" ]; then exec /bin/sleep 30; fi
for arg do last=$arg; done
printf 'remote contents\n' > "$last/remote.txt"
SCRIPT
cat >"$root/bin/fusermount3" <<'SCRIPT'
#!/bin/sh
for arg do last=$arg; done
/bin/rm "$last/remote.txt"
SCRIPT
chmod +x "$root/bin/sshfs" "$root/bin/fusermount3"
# The PATH holds only the fakes; the image loaders of newer GdkPixbuf
# (glycin) still need their sandbox.
if command -v bwrap >/dev/null 2>&1; then
  ln -s "$(command -v bwrap)" "$root/bin/bwrap"
fi
HOME="$root/home" XDG_CONFIG_HOME="$root/config" XDG_CACHE_HOME="$root/cache" \
XDG_RUNTIME_DIR="$root/runtime" PATH="$root/bin" GIO_USE_VFS=local \
LC_ALL=C GDK_BACKEND=broadway BROADWAY_DISPLAY=$display G_DEBUG=fatal-criticals "$1"
