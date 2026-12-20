Implemented `plugins/ssh-places/`, available through **Go > SSH Places…**.
The dialog has named saved connections, host, port, user and absolute remote
folder fields, with Save, Remove, Connect and Disconnect. Selecting a saved
connection fills the form. Connecting does not implicitly save it.

Connections are stored in `$XDG_CONFIG_HOME/manzolo-commander/ssh-places.ini`,
which defaults to `~/.config/manzolo-commander/ssh-places.ini`. Writes replace
the file atomically with mode 0600. Only name, host, port, user and folder are
written. Invalid files are reported without overwriting them. Names are
restricted to simple filename characters to keep mount paths predictable.

The plugin prefers GIO's advertised SFTP backend and explicitly mounts with a
GTK mount operation before navigating the active panel. An unsupported-backend
error also permits the sshfs fallback; authentication and network failures do
not silently switch backends. GTK's password-saving choices are removed and
`G_PASSWORD_SAVE_NEVER` is enforced. Existing OpenSSH keys and agent settings
remain available to the backend.

Without GIO SFTP, sshfs runs in a worker, with arguments passed directly and
no shell. Its first attempt uses `BatchMode=yes`; if that fails and an executable
`SSH_ASKPASS` or `ssh-askpass` is available, a second attempt lets SSH use that
helper with `SSH_ASKPASS_REQUIRE=force`. Host-key checking is left to SSH's normal
configuration. Neither a password field nor a password command argument is
introduced. Missing backends and missing prompt/unmount helpers are reported.

Mounts live under `$XDG_RUNTIME_DIR/manzolo-commander/ssh/<name>`. Private parent
directories, safe names, symlink checks, empty mountpoints and per-name locks
protect local files and prevent overlapping mount changes. The mount's fsname
records the escaped SFTP URI, including the port, so an existing mount can be
recognized after an application restart and cannot silently be reused with
changed settings. Disconnect moves both panels out before calling
`fusermount3 -u` or, if absent, `fusermount -u`. A busy or failed unmount is
reported; no lazy or forced unmount is used. Completed mounts remain when the
dialog or application closes. Removing a saved connection leaves its mount
alone.

Cancellation terminates the connecting process group and checks for a mount
that raced cancellation. Subprocess errors use an anonymous Linux memfd rather
than an EOF-based pipe: an SSH child can retain stderr after sshfs daemonizes.
Only the first 16 KiB are displayed, and no diagnostic file is written to disk.

The public API is now version 4. Three callbacks were appended to `McHostApi`:

- `register_menu_action(const McAction *)`: registers a Go menu command during
  plugin initialization, separate from context-menu actions.
- `open_location(GtkWindow *, const gchar *)`: opens the active panel.
- `leave_location(GtkWindow *, const gchar *)`: moves both panels out of a
  location and its descendants; refuses while a file operation is running or
  if a panel cannot leave.

These are main-thread callbacks. Existing structs and callback offsets are
unchanged. API 3 binaries are still accepted and receive an API 3 host prefix
and version; other incompatible versions are refused. Existing plugins build
unchanged. Failed initialization rolls menu registrations back too. Core
changes are limited to the registry, Go menu construction and panel callbacks;
there is no new VFS provider or SSH-specific logic in `src/`.

`packaging/in-container.sh` only gained `sshfs` in Recommends. No other packaging
files were changed. Nothing was committed.

Validation performed:

- `meson setup build-codex` and `meson compile -C build-codex` succeeded.
- The new headless tests pass: known URI encoding and IPv6, invalid inputs,
  private INI round trips and removal, malformed files, stripping password keys,
  backend preference, exact sshfs/unmount arguments, both fusermount names,
  helper retry, failure cleanup, cancellation, occupied/symlink mountpoints,
  and a background child keeping stderr open. All use temporary files and fake
  commands; no SSH server is contacted.
- Plugin tests pass, including the menu registry, rollback and a fixture with a
  frozen API 3 layout that loads and runs an action through the old callbacks.
- `meson test -C build-codex` was run. The full suite reported 14 passing tests,
  3 failures, 1 timeout and 2 skips. The existing thumbnailer test cannot save
  its PNG with the environment's GdkPixbuf/Glycin setup. Existing media and GUI
  tests cannot open Broadway here; the GUI test also reports the PNG failure.
  The existing FileManager1 test times out because its private dbus-daemon
  cannot bind a socket (`Operation not permitted`). The existing trash-session
  test skips because its opt-in environment is absent.
- The new Broadway script builds successfully and skips with exit 77 here:
  broadwayd is installed but the sandbox forbids creating its listening socket.
  On a usable Broadway display, the test exercises the actual Go menu, dialog
  save/reopen, fake connection, panel contents, both-panel disconnect, missing
  backends, cancellation and removal. Its display can be changed with
  `SSH_PLACES_DISPLAY` (default `:96`).

I could not exercise a real GVfs SFTP mount, an actual FUSE mount/unmount, real
key/agent/password authentication, a host-key confirmation, or the GUI test in
this sandbox. The fake tests validate orchestration, not those external
implementations. The latest focused run passed the SSH and plugin suites and
skipped the Broadway test for the reason above.

For follow-up work, I would run the Broadway test and a small live-server matrix
in an unrestricted desktop/CI session, including restart/reuse and cancellation
at the instant FUSE mounts. A mock GIO mount backend would improve automated
coverage of the GVfs password and failure paths. I would also make initial
panel listings asynchronous in the core: the existing synchronous listing can
still pause the UI on a slow remote folder, including an sshfs directory.
Dynamic saved-place buttons in the disks/bookmarks bar could be added later;
the current Go dialog keeps the API extension and core changes small.

Implementation references checked: the upstream
[sshfs manual](https://github.com/libfuse/sshfs/blob/master/sshfs.rst),
[sshfs process lifecycle](https://github.com/libfuse/sshfs/blob/master/sshfs.c),
and GIO's [password-save property](https://docs.gtk.org/gio/property.MountOperation.password-save.html).
