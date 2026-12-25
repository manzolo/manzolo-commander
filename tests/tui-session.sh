#!/usr/bin/env bash
# tui-session.sh - mcommander driven in a terminal nobody sees (tmux): keys
# go in, and what is on the screen and on the disk is looked at.
#
#   tests/tui-session.sh build/mcommander
#
# Skipped (77) without tmux.
set -u

program=$(realpath "$1")
command -v tmux > /dev/null || { echo "no tmux: skipped"; exit 77; }

work=$(mktemp -d)
socket="mc-tui-$$"
failures=0
t() { tmux -L "$socket" -f /dev/null "$@"; }
cleanup() { t kill-server 2> /dev/null; rm -rf "$work"; }
trap cleanup EXIT

mkdir -p "$work/home" "$work/config" "$work/data" "$work/left/dir1" "$work/right"
printf 'alpha\n' > "$work/left/alpha.txt"
printf 'beta\n' > "$work/left/beta.txt"
printf 'gamma, the first line\nsecond line\n' > "$work/left/gamma.pdf"
printf 'inside\n' > "$work/left/dir1/inside.txt"
# An "editor" that leaves its mark and goes away.
printf '#!/bin/sh\necho edited >> "$1"\n' > "$work/editor"
printf '#!/bin/sh\npwd > "%s/shell-was-here"\n' "$work" > "$work/shell"
chmod +x "$work/editor" "$work/shell"
chmod 644 "$work"/left/*.* "$work/left/dir1/inside.txt"

start() {   # start [language]
    rm -f "$work/config/manzolo-commander/tui.ini"
    if [ -n "${1:-}" ]; then
        mkdir -p "$work/config/manzolo-commander"
        printf '[view]\nlanguage=%s\n' "$1" > "$work/config/manzolo-commander/tui.ini"
    fi
    t new-session -d -x 100 -y 30 \
        "env HOME='$work/home' XDG_CONFIG_HOME='$work/config' XDG_DATA_HOME='$work/data' \
             LANG=C.UTF-8 LC_ALL=C.UTF-8 SHELL='$work/shell' EDITOR='$work/editor' VISUAL= DISPLAY= WAYLAND_DISPLAY= \
             '$program' '$work/left' '$work/right'"
    t set-option -g escape-time 0 > /dev/null 2>&1
    wait_screen "1"
}
key() { for k in "$@"; do t send-keys "$k"; sleep 0.25; done; }
type_text() { t send-keys -l "$1"; sleep 0.25; }
screen() { t capture-pane -p 2> /dev/null; }
# Waits up to 5 seconds for the text to be on the screen.
wait_screen() {
    for _ in $(seq 50); do
        screen | grep -qF -- "$1" && return 0
        sleep 0.1
    done
    return 1
}
fail() { echo "FAIL: $1"; failures=$((failures + 1)); }
on_screen() { wait_screen "$1" || { fail "not on the screen: $1"; screen | sed 's/^/    | /'; }; }
not_on_screen() { sleep 0.3; if screen | grep -qF -- "$1"; then fail "on the screen, and should not be: $1"; fi; }
is_file() { [ -e "$1" ] || fail "missing: ${1#"$work"/}"; }
no_file() { [ ! -e "$1" ] || fail "still there: ${1#"$work"/}"; }
same() { cmp -s "$1" "$2" || fail "differ: ${1#"$work"/} ${2#"$work"/}"; }

start
on_screen "alpha.txt"
on_screen "dir1/"
on_screen "F10 Quit"
# The check itself: what is not there must not be found.
if wait_screen "no-such-text-anywhere" 2> /dev/null; then fail "the check finds what is not there"; fi

echo "- typing a name finds it, F5 copies it"
type_text "ga"
on_screen "Name: ga"
key Escape
on_screen "rw-r--r--  gamma.pdf"
key F5
on_screen "Copy “gamma.pdf” to:"
key Enter
wait_screen "Copied: 1"
is_file "$work/right/gamma.pdf"
same "$work/left/gamma.pdf" "$work/right/gamma.pdf"

echo "- a file that is already there: Skip leaves it, Overwrite replaces it"
printf 'other\n' > "$work/right/gamma.pdf"
key F5; on_screen "to:"; key Enter
on_screen "1 item is already in the destination"
key Enter
on_screen "already there"
[ "$(cat "$work/right/gamma.pdf")" = other ] || fail "Skip replaced the file"
key F5; on_screen "to:"; key Enter
on_screen "1 item is already in the destination"
key Right Enter
wait_screen "Copied: 1"
same "$work/left/gamma.pdf" "$work/right/gamma.pdf"

echo "- + marks by name, F6 moves what is marked"
type_text "+"
on_screen "Names ("
type_text "*.txt"
key Enter
on_screen "2 marked, 11 B"
key F6
on_screen "Move 2 items to:"
key Enter
wait_screen "Moved: 2"
is_file "$work/right/alpha.txt"; is_file "$work/right/beta.txt"
no_file "$work/left/alpha.txt"; no_file "$work/left/beta.txt"

echo "- copy under another name, typed"
key End          # gamma.pdf, the last
key F5; on_screen "to:"
type_text "$work/right/copy of gamma.pdf"
key Enter
wait_screen "Copied: 1"
same "$work/left/gamma.pdf" "$work/right/copy of gamma.pdf"
key F5; on_screen "to:"
type_text "$work/no/such/place/"
key Enter
on_screen "The destination is not an existing folder"
key Enter

echo "- F7 makes a folder, F2 renames"
key F7
on_screen "Name of the new folder:"
type_text "new folder"
key Enter
on_screen "new folder/"
[ -d "$work/left/new folder" ] || fail "the folder was not made"
key F2
on_screen "New name:"
type_text "renamed"
key Enter
on_screen "renamed/"
[ -d "$work/left/renamed" ] || fail "the folder was not renamed"
no_file "$work/left/new folder"

echo "- F8 moves to the wastebasket, Ctrl+Z puts back"
key Home Down    # dir1, the first after ".."
on_screen "  dir1"
key F8
on_screen "Move the folder “dir1” and everything in it to the wastebasket?"
key Enter
on_screen "In the wastebasket: 1"
no_file "$work/left/dir1"
is_file "$work/data/Trash/files/dir1/inside.txt"
key C-z
on_screen "Put back from the wastebasket: 1"
is_file "$work/left/dir1/inside.txt"
no_file "$work/data/Trash/files/dir1"

echo "- Esc on the question deletes nothing; Shift+F8 is for good and Enter is on Cancel"
key F8; on_screen "to the wastebasket?"; key Escape
is_file "$work/left/dir1/inside.txt"
key F9
on_screen "Delete for Good"
type_text "D"     # the next that begins with D
key Enter
on_screen "Delete the folder “dir1” and everything in it for good?"
key Enter
is_file "$work/left/dir1/inside.txt"
# Without the function keys: Esc opens the menus, the arrows go from one to
# the next, Esc closes them.
on_screen "Esc: menus   Ctrl+P: find a command"
key Escape; on_screen "Put back from the wastebasket"
key Right; on_screen "Mark by name"; not_on_screen "Put back from the wastebasket"
key Left; on_screen "Put back from the wastebasket"
key Escape; not_on_screen "Put back from the wastebasket"
key F9; on_screen "Put back from the wastebasket"; type_text "D"; key Enter
on_screen "for good?"
key Left Enter
sleep 0.5
no_file "$work/left/dir1"
no_file "$work/data/Trash/files/dir1"

echo "- F3 shows the file, F4 gives it to the editor"
type_text "gam"
key Escape F3
on_screen "gamma, the first line"
on_screen "second line"
key Escape
on_screen "F10 Quit"
key F4
sleep 0.5
[ "$(tail -n 1 "$work/left/gamma.pdf")" = edited ] || fail "the editor was not run on the file"
on_screen "F10 Quit"

echo "- Enter goes into a folder, Backspace comes back onto it"
key Home Down Enter
on_screen "left/renamed "
key BSpace
on_screen "  renamed"

echo "- hidden files, the order, the size of a folder"
mkdir -p "$work/left/renamed/deep"
printf 'haystack\n' > "$work/left/renamed/deep/needle.txt"
printf 'secret\n' > "$work/left/.secret"
head -c 3000 /dev/zero > "$work/left/big.bin"
key C-r
on_screen "big.bin"
not_on_screen ".secret"
key M-h
on_screen ".secret"
key M-h
not_on_screen ".secret"
before() { [ "$(screen | grep -nF -- "$1" | head -n 1 | cut -d: -f1)" -lt "$(screen | grep -nF -- "$2" | head -n 1 | cut -d: -f1)" ] || fail "$1 is not before $2"; }
before "big.bin" "gamma.pdf"
key M-s          # by size, the biggest first
sleep 0.3; before "big.bin" "gamma.pdf"
key M-s          # the same again: the other way
sleep 0.3; before "gamma.pdf" "big.bin"
key M-n
key Home Down C-Space
on_screen "9 B"

echo "- Ctrl+F finds by name and by what is written"
key C-f
on_screen "Names to look for"
type_text "needle"; key Enter
on_screen "Text written in the files"
key Enter
on_screen "Found: 1"
on_screen "renamed/deep/needle.txt"
key Enter
on_screen "left/renamed/deep "
on_screen "r--  needle.txt"
key BSpace BSpace
key C-f; on_screen "Names to look for"; key Enter
on_screen "Text written"; type_text "HAYSTACK"; key Enter
on_screen "Found: 1"
key Escape
key C-f; on_screen "Names to look for"; key Enter
on_screen "Text written"; type_text "nothing-like-this"; key Enter
on_screen "Nothing found"

echo "- a new file goes to the editor; Ctrl+O gives a shell in the folder"
key F9; on_screen "Put back from the wastebasket"; type_text "N"; key Enter
on_screen "Name of the new file:"
type_text "note.txt"; key Enter
sleep 0.5
[ "$(cat "$work/left/note.txt" 2> /dev/null)" = edited ] || fail "the new file was not made and edited"
on_screen "note.txt"
key C-o
sleep 0.7
[ "$(cat "$work/shell-was-here" 2> /dev/null)" = "$work/left" ] || fail "the shell was not started in the folder"
on_screen "F10 Quit"

echo "- Ctrl+L goes where one types; a smaller terminal is drawn again"
key C-l
on_screen "Folder:"
type_text "$work/left/renamed"; key Enter
on_screen "left/renamed "
t resize-window -x 60 -y 16
on_screen "10Quit"
on_screen "deep/"
t resize-window -x 100 -y 30
on_screen "left/renamed "

if "$program" --version | grep -q archives && command -v python3 > /dev/null; then
    echo "- an archive is a folder: in, out, and a file put inside"
    mkdir -p "$work/zip/inner"
    printf 'hello from the zip\n' > "$work/zip/inner/hello.txt"
    (cd "$work/zip" && python3 -c "import zipfile; z = zipfile.ZipFile('$work/left/pack.zip', 'w'); z.write('inner/hello.txt'); z.close()")
    key C-l; on_screen "Folder:"; type_text "$work/left"; key Enter
    type_text "pack"; key Escape Enter
    on_screen "left/pack.zip/ "
    on_screen "inner/"
    key Down Enter
    on_screen "hello.txt"
    key Down F3
    on_screen "hello from the zip"
    key Escape
    key F5; on_screen "to:"; key Enter
    wait_screen "Copied: 1"
    [ "$(cat "$work/right/hello.txt" 2> /dev/null)" = "hello from the zip" ] || fail "the file did not come out of the archive"
    key Tab
    type_text "alpha"; key Escape
    key F5; on_screen "to:"; key Enter
    wait_screen "Copied: 1"
    python3 -c "import zipfile, sys; sys.exit(0 if 'inner/alpha.txt' in zipfile.ZipFile('$work/left/pack.zip').namelist() else 1)" || fail "the file did not go into the archive"
    key Tab BSpace BSpace
    on_screen "pack.zip"
    if command -v 7z > /dev/null; then
        echo "- an archive with a password asks for it, and refuses a wrong one"
        printf 'kept secret\n' > "$work/zip/secret.txt"
        (cd "$work/zip" && 7z a -tzip -pright-one "$work/left/closed.zip" secret.txt > /dev/null)
        key C-r
        type_text "closed"; key Escape Enter
        on_screen "asks for a password"
        type_text "wrong-one"; key Enter
        on_screen "[ OK ]"
        key Enter
        on_screen "asks for a password"
        type_text "right-one"; key Enter
        on_screen "secret.txt"
        key Down F3
        on_screen "kept secret"
        key Escape BSpace
    fi
fi

if "$program" --version | grep -q ssh && [ -n "${MC_TEST_SFTP_PASSWORD_URI:-}" ]; then
    echo "- a server over SSH: its key, a wrong password, a file put there and deleted"
    server=${MC_TEST_SFTP_PASSWORD_URI#sftp://}; server=${server%/}
    if command -v ssh-keygen > /dev/null; then
        mkdir -p "$work/home/.ssh"
        ssh-keygen -q -t ed25519 -N 'of the key' -f "$work/home/.ssh/id_ed25519"
    fi
    key C-s
    on_screen "New connection"
    key Enter
    on_screen "as for ssh"
    type_text "$server"; key Enter
    on_screen "is a server never seen before"
    key Enter                 # Enter is on Cancel
    on_screen "F10 Quit"
    not_on_screen "asks for a password"
    key C-s; on_screen "New connection"; key Enter; on_screen "as for ssh"
    type_text "$server"; key Enter
    on_screen "is a server never seen before"
    key Right Enter
    on_screen "asks for a password"
    if [ -f "$work/home/.ssh/id_ed25519" ]; then
        # The key of ~/.ssh is closed by a password, and that is asked for
        # first. What is typed there never goes to the server: not even the
        # password of the server itself gets in from this question.
        on_screen "The key “id_ed25519” asks for its password"
        type_text "$MC_TEST_SFTP_PASSWORD"; key Enter
        on_screen "That is not the password of the key"
        key Enter             # nothing typed: not the key
        on_screen "The server asks for a password"
    fi
    type_text "not-this"; key Enter
    on_screen "The password is not right"
    type_text "$MC_TEST_SFTP_PASSWORD"; key Enter
    on_screen "Keep this connection"
    key Enter                 # No
    on_screen "$server"
    on_screen "home/"
    key C-l; on_screen "Folder:"; type_text "sftp://$server/tmp"; key Enter
    on_screen "$server/tmp "
    key Tab
    type_text "gamma.pdf"; key Escape
    key F5; on_screen "to:"; key Enter
    wait_screen "Copied: 1"
    cmp -s "$work/right/gamma.pdf" /tmp/gamma.pdf || fail "the file did not reach the server"
    key Tab
    type_text "gamma.pdf"; key Escape
    key F8
    on_screen "to the wastebasket?"
    key Enter
    on_screen "cannot go to the wastebasket. Delete it for good?"
    key Left Enter
    sleep 0.7
    [ ! -e /tmp/gamma.pdf ] || fail "the file is still on the server"
    key C-s
    on_screen "Disconnect from the server"
    key End Enter
    on_screen "Disconnected from $server"
fi

echo "- marked folders are not counted as nothing; an empty folder says so; F3; the colours"
mkdir "$work/hollow"
key C-l; on_screen "Folder:"; type_text "$work"; key Enter
on_screen "hollow/"
on_screen "Folders: 7 · Files: 3"
type_text "hollow"; key Escape; key IC
on_screen "Marked folders: 1"
type_text "editor"; key Escape; key IC
on_screen "2 marked, 30 B without the folders (1)"
type_text "-"; on_screen "Names ("; type_text "*"; key Enter
not_on_screen "marked"
type_text "editor"; key Escape; key F3
on_screen "echo edited"
on_screen "Esc close"
type_text "/"; on_screen "Text to look for:"; type_text "EDITED"; key Enter
on_screen "echo edited"
key Escape
on_screen "F10 Quit"
type_text "hollow"; key Escape; key Enter
on_screen "Nothing to show"
on_screen "Alt+H shows the hidden files"
key M-h
on_screen "This folder is empty"
key M-h
key F9
for _ in 1 2 3 4 5 6; do
    if screen | grep -qF "Language: English"; then break; fi
    key Right
done
type_text "C"; key Enter
on_screen "Colours for a light terminal"
key C-l; on_screen "Folder:"; type_text "$work/left"; key Enter
on_screen "left "

echo "- the filter: / shows only what matches, and nothing hidden is touched"
mkdir "$work/many"
for n in 1 2; do seq -f "report $n, line %g." 60 > "$work/many/report-$n.txt"; done
echo "a note" > "$work/many/notes.txt"
printf '\0\1\2' > "$work/many/raw.bin"
key C-l; on_screen "Folder:"; type_text "$work/many"; key Enter
on_screen "Files: 4"
type_text "/"; on_screen "Filter:"; on_screen "4/4"
type_text "REP"
on_screen "2/4"
on_screen "report-1.txt"
not_on_screen "notes.txt"
key IC IC                 # both marked
on_screen "2 marked"
key BSpace BSpace BSpace; type_text "note"
on_screen "1/4"
on_screen "marked behind the filter: 2"
key F8                    # the cursor is on notes.txt, which is not marked
on_screen "What is marked is hidden by the filter"
not_on_screen "wastebasket?"
is_file "$work/many/notes.txt"
type_text "zz"; on_screen "No name like this here"
key Enter; on_screen "0/4"        # and not ".."
key Escape
on_screen "2 marked"
on_screen "raw.bin"
type_text "*"; type_text "*"; type_text "-"; on_screen "Names ("; type_text "*"; key Enter

echo "- the preview follows the cursor, and says where copies go"
key M-p
on_screen "F5 and F6 to:"
type_text "report-1"; key Escape
on_screen "report 1, line 1."
on_screen "of 60"
key M-Down M-Down
on_screen " 3–"
not_on_screen "report 1, line 2."
key Down
on_screen "report 2, line 1."
type_text "raw"; key Escape
on_screen "Not a text."
t resize-window -x 70 -y 30 2> /dev/null && {
    on_screen "Not a text."; on_screen "notes.txt"; t resize-window -x 100 -y 30; }
key Tab
not_on_screen "F5 and F6 to:"
key Tab

echo "- Ctrl+P finds a command"
key C-p
on_screen "Find a command"
type_text "hidden"
on_screen "Alt+H"
not_on_screen "Shift+F8"
key C-u; type_text "copy"
on_screen "On: raw.bin → "
key Enter
on_screen "Copy “raw.bin” to:"
key Escape
key C-p; type_text "no such thing"; on_screen "No command like this"
key Enter Escape
on_screen "F10 Quit"
key C-l; on_screen "Folder:"; type_text "$work/left"; key Enter
on_screen "left "

echo "- F10 quits and the folders are remembered"
key Tab F10
for _ in $(seq 30); do t has-session 2> /dev/null || break; sleep 0.1; done
t has-session 2> /dev/null && fail "F10 did not end the program"
grep -q "^right=file://$work/right$" "$work/config/manzolo-commander/tui.ini" || fail "the right folder was not saved"
grep -q "^active=1$" "$work/config/manzolo-commander/tui.ini" || fail "the panel one was in was not saved"
grep -q "^colours=light$" "$work/config/manzolo-commander/tui.ini" || fail "the colours chosen were not saved"

echo "- in Italian"
start it
on_screen "F1 Aiuto"
on_screen "F10 Esci"
key Down F8
on_screen "Spostare nel cestino la cartella “renamed”"
key Escape F10

if [ "$failures" -gt 0 ]; then echo "$failures failed"; exit 1; fi
echo "all passed"
