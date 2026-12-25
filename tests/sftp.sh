#!/bin/sh
# test-sftp against an SSH server of its own, for this user only and on this
# computer only (127.0.0.1), with keys made now. Without sshd, only the parts
# that need no server.
#
#   tests/sftp.sh TEST_PROGRAM [PLUGIN]
#
# With PLUGIN, the program has a window: on a broadwayd of its own. There may
# be a server with a password too: MC_TEST_SFTP_PASSWORD_URI and
# MC_TEST_SFTP_PASSWORD.
set -eu
program=$1
plugin=${2:-}
sshd=$(command -v sshd || ls /usr/sbin/sshd 2>/dev/null || true)
if [ -z "$sshd" ] || ! command -v ssh-keygen >/dev/null 2>&1; then
  [ -z "${MC_EXPECT_SSHD:-}" ] || { echo "sshd is missing" >&2; exit 1; }
  echo "sshd is missing: only what needs no server" >&2
  [ -z "$plugin" ] || exit 77
  exec "$program"
fi
if [ -n "$plugin" ] && ! command -v broadwayd >/dev/null 2>&1; then
  echo "broadwayd is missing: skipped" >&2
  exit 77
fi
root=$(mktemp -d)
server=
broadway=
stop() {
  [ -z "$broadway" ] || kill "$broadway" 2>/dev/null || true
  if [ -n "$server" ]; then
    pkill -CONT -P "$server" 2>/dev/null || true
    pkill -P "$server" 2>/dev/null || true
    kill "$server" 2>/dev/null || true
  fi
  rm -rf "$root"
}
trap stop EXIT
trap 'exit 143' TERM INT HUP
mkdir -m 700 "$root/ssh" "$root/files"
ssh-keygen -q -t ed25519 -N '' -f "$root/ssh/id_ed25519"
ssh-keygen -q -t ed25519 -N '' -f "$root/host_ed25519"
ssh-keygen -q -t rsa -b 2048 -N '' -f "$root/host_rsa"
cp "$root/ssh/id_ed25519.pub" "$root/authorized"
# Keys to be chosen: two with a password, in the two ways they are written,
# and one that the server does not know.
mkdir -m 700 "$root/keys"
ssh-keygen -q -t ed25519 -N 'made up' -f "$root/keys/locked"
ssh-keygen -q -t rsa -b 2048 -m PEM -N 'made up' -f "$root/keys/locked-pem"
ssh-keygen -q -t ed25519 -N '' -f "$root/keys/stranger"
ssh-keygen -q -t ed25519 -N '' -f "$root/keys/open key"
cat "$root/keys/locked.pub" "$root/keys/locked-pem.pub" \
  "$root/keys/open key.pub" >> "$root/authorized"
port=${MC_TEST_SFTP_PORT:-22022}
cat > "$root/config" <<CONFIG
Port $port
ListenAddress 127.0.0.1
HostKey $root/host_ed25519
HostKey $root/host_rsa
PidFile $root/pid
AuthorizedKeysFile $root/authorized
PasswordAuthentication no
KbdInteractiveAuthentication no
UsePAM no
StrictModes no
Subsystem sftp internal-sftp
CONFIG
# A server of these years shuts the door for a while to who gets a password
# wrong, and the tests do that on purpose. An older one does not know the word.
echo "PerSourcePenalties no" >> "$root/config"
"$sshd" -t -f "$root/config" 2>/dev/null || sed -i '/^PerSourcePenalties/d' "$root/config"
"$sshd" -D -e -f "$root/config" 2>"$root/log" &
server=$!
for _ in 1 2 3 4 5 6 7 8 9 10; do
  grep -q "listening" "$root/log" && break
  sleep 0.3
done
kill -0 "$server" 2>/dev/null || { cat "$root/log" >&2; exit 1; }
# The children of the server hold the connections. The first is frozen or cut
# with all that it started.
cat > "$root/children" <<SCRIPT
#!/bin/sh
all() { for p in \$(pgrep -P "\$1"); do echo "\$p"; all "\$p"; done; }
pids=\$(all $server)
[ -n "\$pids" ] && kill "\$1" \$pids
SCRIPT
chmod +x "$root/children"
if [ -n "$plugin" ]; then
  display=:95
  mkdir -m 700 "$root/runtime" "$root/settings" "$root/home"
  XDG_RUNTIME_DIR="$root/runtime" broadwayd "$display" >"$root/broadway.log" 2>&1 &
  broadway=$!
  sleep 1
  kill -0 "$broadway" 2>/dev/null || { cat "$root/broadway.log"; exit 77; }
  export XDG_RUNTIME_DIR="$root/runtime" XDG_CONFIG_HOME="$root/settings" \
    HOME="$root/home" XDG_CACHE_HOME="$root/cache" GDK_BACKEND=broadway \
    BROADWAY_DISPLAY="$display" GIO_USE_VFS=local LC_ALL=C.UTF-8 LANGUAGE=en \
    G_DEBUG=fatal-criticals MC_TEST_SSH_PLUGIN="$plugin" \
    MC_TEST_PICTURES="${MC_TEST_PICTURES:-$root}"
fi
MC_TEST_SFTP="sftp://$(id -un)@127.0.0.1:$port" \
MC_TEST_SFTP_ROOT="$root/files" \
MC_TEST_SFTP_KEYS="$root/keys" \
MC_TEST_SFTP_FINGERPRINT=$(ssh-keygen -lf "$root/host_ed25519.pub" | cut -d' ' -f2) \
MC_TEST_SFTP_FREEZE="$root/children -STOP" \
MC_TEST_SFTP_THAW="$root/children -CONT" \
MC_TEST_SFTP_CUT="$root/children -KILL" \
MC_TEST_SSH_DIR="$root/ssh" SSH_AUTH_SOCK= "$program" || {
  status=$?
  tail -20 "$root/log" >&2
  exit $status
}
