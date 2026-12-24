#!/bin/sh
# Taking down a connection of GVfs, against an SSH server of the test, in a
# session of its own. It writes a key in ~/.ssh, as ssh does not look at
# $HOME: so only where MC_TEST_TRASH_SESSION=1 says that this is a container
# (packaging/ci-test.sh); skipped (77, for meson) anywhere else.
#
#   tests/remote-session.sh TEST_PROGRAM
set -eu
[ "${MC_TEST_TRASH_SESSION:-}" = 1 ] || {
  echo "the GVfs session test runs in packaging/ci-test.sh only: skipped" >&2
  exit 77
}
root=$(mktemp -d)
server=
trap '[ -z "$server" ] || kill "$server" 2>/dev/null || true; rm -rf "$root"' EXIT
mkdir -p -m 700 ~/.ssh
[ -f ~/.ssh/id_ed25519 ] || ssh-keygen -q -t ed25519 -N '' -f ~/.ssh/id_ed25519
ssh-keygen -q -t ed25519 -N '' -f "$root/host"
printf '[127.0.0.1]:22055 %s\n' "$(cut -d' ' -f1,2 "$root/host.pub")" >> ~/.ssh/known_hosts
echo hello > "$root/file.txt"
cat > "$root/config" <<CONFIG
Port 22055
ListenAddress 127.0.0.1
HostKey $root/host
PidFile $root/pid
AuthorizedKeysFile $HOME/.ssh/id_ed25519.pub
PasswordAuthentication no
UsePAM no
StrictModes no
Subsystem sftp internal-sftp
CONFIG
/usr/sbin/sshd -D -e -f "$root/config" 2>"$root/log" &
server=$!
sleep 1
MC_TEST_REMOTE="sftp://$(id -un)@127.0.0.1:22055$root/file.txt" \
  dbus-run-session -- "$1" || { status=$?; tail -20 "$root/log" >&2; exit $status; }
