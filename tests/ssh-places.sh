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
# The fakes keep a mount table of their own (MC_TEST_MOUNTS), as the
# kernel would: one line while "mounted".
cat >"$root/bin/sshfs" <<'SCRIPT'
#!/bin/sh
if [ -f "$XDG_RUNTIME_DIR/ssh-slow" ]; then exec /bin/sleep 30; fi
fsname=
for arg do
  case $arg in fsname=*) fsname=${arg#fsname=};; esac
  last=$arg
done
printf 'remote contents\n' > "$last/remote.txt"
escaped=$(printf '%s' "$last" | /bin/sed 's/ /\\040/g')
printf '%s %s fuse.sshfs rw 0 0\n' "$fsname" "$escaped" >> "$MC_TEST_MOUNTS"
SCRIPT
cat >"$root/bin/fusermount3" <<'SCRIPT'
#!/bin/sh
for arg do last=$arg; done
if [ -f "$XDG_RUNTIME_DIR/ssh-busy" ]; then echo "target is busy" >&2; exit 1; fi
/bin/rm "$last/remote.txt"
escaped=$(printf '%s' "$last" | /bin/sed 's/ /\\040/g')
/bin/grep -vF " $escaped " "$MC_TEST_MOUNTS" > "$MC_TEST_MOUNTS.new" || true
/bin/mv "$MC_TEST_MOUNTS.new" "$MC_TEST_MOUNTS"
SCRIPT
chmod +x "$root/bin/sshfs" "$root/bin/fusermount3"
# The PATH holds only the fakes; the image loaders of newer GdkPixbuf
# (glycin) still need their sandbox.
if command -v bwrap >/dev/null 2>&1; then
  ln -s "$(command -v bwrap)" "$root/bin/bwrap"
fi
HOME="$root/home" XDG_CONFIG_HOME="$root/config" XDG_CACHE_HOME="$root/cache" \
: > "$root/mounts"
MC_TEST_MOUNTS="$root/mounts" MC_TEST_ANSWER_TIMEOUT_MS=1000 \
XDG_RUNTIME_DIR="$root/runtime" PATH="$root/bin" GIO_USE_VFS=local \
LC_ALL=C GDK_BACKEND=broadway BROADWAY_DISPLAY=$display G_DEBUG=fatal-criticals "$1"
