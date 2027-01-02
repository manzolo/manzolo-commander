# Manzolo Commander

A two-panel file manager for Linux and Windows, after Midnight Commander
but graphical,
written in C with GTK3. Light, with few dependencies, and extensible with
plugins. The interface is in English or in Italian (*Edit › Preferences…*), GTK's
own words included, whatever the language of the system; the programs it
starts get that language back.

This is version 0.42.0: the two panels, the file operations and the plugin
system work and are tested. What is not there yet is listed under
[State and limits](#state-and-limits).

## Screenshots

![Two panels, and the preview box showing a picture](docs/screenshots/preview-box.png)

**Two panels and the preview box (Shift+F9).** The classic two panels with
the function keys at the bottom and bookmarks on top. The preview box,
below both panels, shows the file under the cursor while both stay usable;
drag its edge to make it taller.

![The dark theme and the activity log](docs/screenshots/dark-activity-log.png)

**Dark theme and Activity Log.** In *Edit › Preferences…*, Dark Theme (the
icons of the bar follow it), the colours, and Manzolo Icons (when the
[icon theme](https://github.com/manzolo/manzolo-icons) is installed).
*View › Bars › Activity Log* lists what was copied, moved, deleted, renamed or
compressed, and what failed.

![Find Files: what was found by folder, and the file chosen at the side](docs/screenshots/find.png)

**Find Files (Alt+F7).** It looks while one types, in the names or in what is
written in the files; Enter takes the panel to the one chosen.

![One panel, with the places at its side](docs/screenshots/single-panel.png)

**One panel (Ctrl+P).** For those who want it as an ordinary file manager:
the places at the side, and F5 and F6 that ask where to.

![One panel as large icons, the pictures shown as themselves](docs/screenshots/large-icons.png)

**Large icons (Ctrl+I).** With one panel the list can be a grid: pictures
as themselves, in four sizes.

The plugins have their pictures further down, each in its part of
[The plugins](#the-plugins). All of them come from the program as packaged,
in a container: [`docs/screenshots/make.sh`](docs/screenshots/make.sh) takes
them again.

## What it does

- Two independent panels side by side, each with an editable path bar, a
  detailed list (name, extension, size, date, permissions) and a status
  line that says what is marked out of what there is ("5 bytes / 10 bytes
  in 1 / 3 files, 0 / 1 folder"). Over the path, the room left on the disk
  of the folder, in words and as a meter. A folder says `<DIR>` until it is
  measured; marked rows are red. Every
  file has the icon of its kind (image, PDF, archive, script...); the
  desktop's own folders (home, Desktop, Downloads...) have theirs, and links
  an arrow
- The look is Total Commander's, flat: two square panels with nothing
  wasted around them, thin column titles, close rows, bookmarks and disks as
  flat entries of a strip, and the function keys as one bar as wide as the
  window, their names under the keys where the window is narrow. One colour in several strengths tells the sections apart, with
  hardly a line between them; it is full only in small things: a bar beside
  the row under the cursor and beside the bookmark one is in, and a line
  under the path of the panel where the keyboard is. In the other panel the
  cursor is a thin outline. *Edit › Preferences…* has seven quiet colours
  (indigo, ocean, sage, honey, terracotta, rose, slate) and the accent of
  the desktop's theme. All of it is GTK 3 CSS, in light and dark, with
  desktop or Manzolo icons
- The path is made of buttons: a click on a folder goes there, with the
  cursor on the one you came from; when there is no room the first ones
  become "…". A click beside them, or Ctrl+L, turns the strip into a field to
  type in: it proposes the folders that match (Tab completes, as in a shell)
  and the recent ones that contain the text. The folder button at the end
  (*Go › Choose a Folder…*) opens the system's dialog; the arrow beside it, or
  Alt+Down, lists the last 15 folders seen and the bookmarks; a few letters
  filter it. The recent folders are kept in
  `~/.config/manzolo-commander/recent-folders`, readable by you only, never
  with a password in them; *Go › Clear Recent Folders* deletes them
- *View › Bars › Activity Log* enables a small button below the panels. Click it
  to slide the history open or closed; each new result also appears beside
  the button for five seconds. The setting is `view/activity-log` in
  `settings.ini`, off by default. When off, the whole strip takes no space.
  The last 200 timestamped results stay in memory for this session, including
  while hidden: copy, move, delete, rename, new folder/file, compression,
  failures and cancellations. Skipped files are reported separately.
  History is never saved to disk and starts empty on the next launch
- A bar of icons for the commands used most, drawn as one set (the same as
  Manzolo Notepad's) and coloured with the theme in use, and a bar of
  bookmarks: a name, a location and an icon each, chosen from a grid. Ctrl+D (or the
  last icon) bookmarks the folder of the active panel; the right button on
  a bookmark edits, moves or removes it. They are kept in
  `~/.config/manzolo-commander/bookmarks.ini`; the first time there is one
  for home and each of the desktop's folders
- A preview (F9): the other side shows the file under the cursor, a moment
  after the cursor stops. It is made as a panel: the kind of file, its
  name and a button to close it above, size and date below; pictures and
  pages are drawn again when the window changes size. Images and text are shown by the program itself,
  text also when the name says nothing (`.profile`, `fstab`, `LICENSE`): the
  first 4 KB are looked at, and without zero bytes or control characters
  they are text, Latin-1 included;
  PDFs, archives, songs, videos, fonts and e-books by
  [the plugins of the preview](#the-preview-pdf-archives-songs-and-videos-thumbnails). Archives and pictures are
  read in the background: moving on stops them. Anything else gets a
  card with its icon, kind, size and date. Tab swaps the sides. Plugins can
  add previewers for other kinds of file
- The preview on the whole screen (Shift+F11, a double click on it, or the
  button beside its ×), and back with Esc: a PDF to leaf through, a video
  that goes on from where it was, a picture as large as the screen. The
  keys are in the second table below; those that act on files do nothing there
- A preview box (Shift+F9, *View › Preview Box*) below both panels, which
  stay visible and usable. It follows the active panel's cursor with the
  same previewers. It starts at two fifths of the space; drag the divider
  above the box to resize it: its height and toggle are remembered in
  `settings.ini` (`view/preview-box-size` and `view/preview-box`, off by
  default).
  F9 temporarily hides the box while the side preview is on
- The desktop's icons for files and folders; *View › Manzolo Icons* switches
  to the [Manzolo icon theme](https://github.com/manzolo/manzolo-icons), the dark variant with a dark interface:
  offered when that theme is installed
- Copy, move, delete, rename, new folder, new file. Copy, move and delete
  run in a worker thread, with a dialog to stop them if they take long; a
  copy shows how many bytes are done ("120 MB of 400 MB")
- The wastebasket: F8 moves to it, after asking (Enter says yes; it can be brought
  back, and Ctrl+Z in a panel does it at once: the last move to the
  wastebasket, then the one before, also on Windows); Shift+F8 deletes for good, after asking with a red button.
  *Go › Wastebasket* shows it, with *Restore* and *Empty Wastebasket*, which
  says how much would go before doing it, and is off when there is nothing
  (needs GVfs; without it F8 still works, through the freedesktop.org
  folder under `~/.local/share/Trash`). What cannot go there (a plugin's
  location, a disk without a wastebasket) is offered for deletion for good
- USB sticks, discs and network places after the bookmarks: a click opens
  one (mounting it first, asking for a password if it has one), the right
  button has a menu: open it (here, in a new tab or in the other panel),
  mount, unmount or eject it, and power off a USB disk with all its
  partitions, to unplug it; a panel inside it goes home first. The
  partitions of one disk stand together under the disk's name, in the bar
  and in the column of the one panel, and the menu says the disk and the
  device (`Samsung PSSD T7 · /dev/sdd3`). Each bar
  scrolls sideways with the wheel, or with the ‹ › arrows at its sides that
  show when there is more on that side, and *View › Bars* hides them, as it hides the
  keys at the bottom; the
  disks follow the bookmarks, with no gap when those are hidden
- Each disk with the picture of what it is: USB, NVMe, SSD, hard disk,
  disc, memory card, network place, phone
- *Panels › One Panel, Places at the Side*: the other panel goes, and the
  bookmarks and the disks stand in a column at the left. The row of the
  folder the panel is in is highlighted; the wastebasket is always there under
  the bookmarks, whatever bookmarks were saved, its picture says
  whether it is empty and the right button on it empties it; each disk has a thin bar of how full it is and how
  much room is left, or says that it is not mounted; a disk with several
  partitions is one group: its name on a light band, how many of them are
  mounted and one button that powers the whole disk off (or ejects it),
  after asking; its partitions under it, a step in, one line each. A click
  on the name of the disk hides its partitions, and it is remembered: a
  disk one is not working on takes one line. With the mouse on a mounted
  disk a small button unmounts it. With Ctrl+C, Ctrl+X and Ctrl+V it works like a
  file manager with one panel. The preview (F9) takes the place of the
  other panel; the same item brings the two panels back. Tab goes to the
  column and back: there the arrows go through the places, Enter opens one
  (or closes and opens a disk), the Menu key has what the right button has,
  Esc leaves. With one panel F5
  and F6 are *Copy to…* and *Move to…*: they ask where, with no folder
  proposed but the recent ones at hand (another name and no folder is a
  copy beside the original), and Swap, Same Folder and Compare Folders, which need two
  panels, are off and say so
- *View › Large Icons, with One Panel* (Ctrl+I, and an icon of the bar):
  that one panel as a grid of large icons in place of the list, a picture
  (JPEG, PNG, GIF, WebP, SVG…) drawn as itself. Ctrl with + and -, or with
  the wheel of the mouse, goes through four sizes, 48, 64, 96 and 128
  pixels, and Ctrl+0 is back at 64.
  The cursor, the marks, the keys, the right button and dragging are those
  of the list, and both the view and the size are remembered. With two
  panels the lists stay, and the command is off
- A function key pressed while a name is being looked for by its letters
  ends the search and does its work: F2 renames the file just found
- A folder that may wait on the network (sftp, smb, an sshfs or NFS mount)
  is opened in the background, at start or from the panel: the panel stays
  where it is saying *Connecting…*, and gives up after 15 seconds without
  an answer (a password or a server's key being asked does not count), so
  a server that is off never freezes the window. The folders of last time
  come back the same way. A folder that cannot be opened,
  remote or local, leaves the panel at home and a line in the activity log
- *View › Columns*, or a right click on the headers: Ext, Size, Modified
  and Permissions shown or not, in both panels, remembered; a click on Ext
  sorts by extension. Without the Ext column the names are whole again. Every
  column can be dragged wider or narrower, Name too; a double click on
  the right edge of a title makes its column as wide as what is in it. How
  Modified is written is chosen in *Preferences › Panels › Dates*: in
  numbers (`2025-10-06 16:31`, as ever), with the month in words
  (`6 Oct 2025, 16:31`), or the near days by name (`Today 16:31`,
  `Yesterday 19:14`, `6 Oct, 16:31` within the year, `6 Oct 2025` before)
- The panels follow the folder: a file that another program adds, changes
  or removes shows by itself, and a folder that is deleted leaves the panel
  on the nearest one above. Coming back to the window from another program
  reads both panels again in a worker thread (not from a window of its own,
  such as Properties)
- Drag and drop with other programs, both ways: files dragged to a panel
  are copied there (moved with Shift), onto a folder row into that folder;
  rows dragged out carry their locations, as a file manager's do
- *Open With* in the right button's menu: the programs for the file's
  type, and *Other Application…*, the desktop's chooser
- It can be the desktop's file manager: it opens the folders and files it
  is given (`manzolo-commander FOLDER…`, the `.desktop` file declares
  `inode/directory`), and while it runs it answers
  `org.freedesktop.FileManager1` (*ShowFolders*, *ShowItems*,
  *ShowItemProperties*: "Show in folder" of a browser) if no other file
  manager has the name
- Copy and move ask once what to do with what is already there: folders of
  the same name are merged, files are skipped or overwritten. What is
  overwritten does not go to the wastebasket, and Ctrl+Z does not bring it
  back. A file that was skipped during a move stays where it was. A folder
  never takes the place of a file, nor a file that of a folder
- A cursor and marks, as in Midnight Commander: Insert marks rows, commands
  act on the marked rows or on the one under the cursor
- Sorting by name, size or date (click the column headers), folders first
- Folder sizes (Ctrl+Space, *File › Folder Size*), as in Midnight
  Commander: what the marked folders hold or, with none marked, the folder
  under the cursor, counted in the background. The Size column says "…",
  then the size, and the total of the marked rows includes it. Links are
  counted as links, never followed; folders that cannot be read are left
  out and said so. Kept while the panel stays in that folder
- Find Files (Alt+F7 or Ctrl+Shift+F, the lens of the toolbar, *Tools › Find
  Files…*): a window of its own that looks under the folder of the active
  panel while one types, by name (`report`, or `*.pdf;*.odt`) or by what is
  written in the files, each then with its line. What is found is grouped by
  folder, the letters sought in colour, the file chosen shown at the side.
  Buttons choose the kind (folders, documents, images, music, videos,
  archives), the date and the size. The arrows move in the list while one
  types; Enter takes the panel there, with the cursor on the file, F3 or
  Ctrl+Enter opens it, and opening the window again shows the results as they
  were. Links to folders are not followed. The text is looked for in every
  file as it is (UTF-8 and Latin-1): not inside a PDF, an ODT or an archive
- All the keys in a window (F1, *Help › Keyboard Shortcuts*), with a field to
  look for one by what it does
- Without the mouse: Alt pressed and let go opens the menus, and again closes
  them; the Menu key, or Shift+F10, opens what can be done with the file at
  the cursor, beside it
- A filter (Ctrl+F, *View › Filter Names…*): a field under the list, where typing
  leaves only the names that contain it (`*.pdf;*.odt` for kinds). The arrows
  move the cursor meanwhile, Enter goes to the list, Esc shows every row
  again; so does going to another folder. A marked row that is filtered out
  loses its mark: commands never touch what is not shown
- Rename Many Files (Ctrl+M, *Tools*): new names for the marked files from a
  rule: `[N]` the name, `[C]` a counter (from, by, digits), `[D]` and `[T]`
  the date and the time of the file, `[N1-3]` some of the letters; find and
  replace, with regular expressions too; small letters or capitals. The list
  shows every name as it is and as it will be, and nothing can be done until
  all of them are good. All or nothing: if one fails the others take their
  names back. Ctrl+Z takes back the whole lot, and *File › Undo* says what it
  would take back
- Compare Folders (*Tools*): what is missing or different between the two
  panels, subfolders included, with an arrow for the way each file would go:
  what is only on one side to the other, the newer over the older. A click on
  the arrow (or Space) turns it or leaves the file alone, and the right button
  says it for all the marked rows; a green arrow brings something new, an
  orange one replaces the file that is there, which cannot be brought back.
  What differs with the same date (≠) is left alone until one chooses. Then
  only what is marked is copied, and what is only on one side is never
  deleted; a file that changed after the comparison is not covered. By size
  and date, or by content
- Tabs in each panel: Ctrl+T opens one on the same folder, the middle button
  on a folder one for later; Ctrl+Tab and Ctrl+Shift+Tab (or Ctrl+Page Down
  and Up) go round, Ctrl+W, the × or the middle button close. Each has its
  own Back and Forward, and they are there again next time. The strip shows
  only when there is more than one
- A terminal under the panels (F12, the last key of the row at the bottom, or
  its button in the toolbar): one shell, in the folder of the active panel.
  While the keyboard is in the panels the shell follows them: enter a folder,
  or go to the other panel, and it does a `cd` there (not while a program is
  running in it, and not for an archive or a server). With the keyboard in
  the terminal every key is the shell's, Tab and Ctrl+C included: F12 hides
  it and its shell goes on, Ctrl+Tab goes back to the panels and leaves it
  open, Ctrl+Shift+C and Ctrl+Shift+V copy and paste. F12 from the panels,
  with the terminal open, goes into it. Closing the window while a command is
  running says so first. It is the terminal widget of GNOME (VTE,
  `libvte-2.91-0`), looked for when F12 is pressed: without it, and on
  Windows, F12 opens the terminal of the desktop
- Terminal Here (Shift+F12): a terminal of its own, in the folder of the active panel. In the context menu
  of a folder it is *Terminal in “name”*, and opens in that one. On an SSH server it is a shell of the
  server, already in that folder, opened by `ssh` with the key chosen in SSH
  Places. The desktop's, or
  the one named in *Edit › Preferences…*
- Properties (Alt+Enter, *File › Properties*, the right button): name,
  kind, location, exact size, when it was modified, last read, created
  (where the file system records it) and when its details changed,
  permissions as letters and as the number chmod takes, owner and group,
  and where a link points. A folder's contents are counted in the window;
  on ".." it shows the folder itself. For a file, the *Checksums* tab
  calculates MD5, SHA-1, SHA-256 and SHA-512 in one reading, in the
  background with a progress bar (closing the window stops it); each can be
  selected or copied with its button, and a checksum pasted in *Compare
  with* (in capitals too, or a whole line as `sha256sum` writes it) says
  whether it matches and which one. On Linux the *Permissions* tab changes
  them, with nine boxes or the number, for what is yours: that file or folder
  only, not what a folder holds
- On Windows, *Go › Wastebasket* opens the Recycle Bin, and *Windows
  Properties* in the context menu the window that Explorer shows
- Back to the window, the local folders shown are read again: what other
  programs added, changed or removed appears, with the cursor, the marks
  and the scroll where they were. Nothing moves if nothing changed.
  Network folders wait for Ctrl+R, not to keep the window waiting
- Back and Forward for each panel, as in a browser (Alt+Left, Alt+Right,
  the arrows of the bar, the side buttons of a mouse): back where it was,
  on the row it left, bookmarks included
- F3 (Open) enters a folder, goes up from "..", and opens a file with the
  program the desktop gives its type; a notice at the bottom says which,
  since that program may already be open somewhere else
- Notices: what a command does, or why it cannot, shows for five seconds at
  the bottom of the window (× closes it). Only an operation that stops
  halfway still asks to be read
- Commands that make no sense are off, with the reason in the tooltip of
  their icon and in a notice if their key is pressed all the same: copy and
  move between two panels on the same folder, rename and delete on "..",
  edit on a folder
- Hidden files on request, dark theme, the folders of last time. The theme
  is the program's own choice: with the dark theme off it is light even on
  a dark desktop (the light twin of the desktop's theme, or Adwaita)
- The toolbar has few buttons: going round and finding at the left, what one
  sees at the right. What the function keys do is not there twice, and can be
  added: *View › Bars › Toolbar Buttons…*, or the right button on the
  toolbar, has all of them to choose from, and the way back to the usual ones
- *Edit › Preferences…* (Ctrl+,): colours, dark theme, icons and language;
  what the panels show, and what is around them; the programs of F4 and Shift+F12.
  Each choice takes effect at once
- The language, in the Preferences: English, or Italian. It changes at once, plugins
  included, and is kept (`view/language` in `settings.ini`); English until
  one chooses. Folders, tabs and what Ctrl+Z can take back stay; the activity
  log starts again. Not while a copy is running. The translations are part of
  the program: nothing to install, on Windows neither
- Leaving a server: the plug at the end of the path, there only on a server,
  or *Go › Disconnect from the Server*; the panels on it go home. Changing
  folder does not disconnect. Closing the program does, but only from what it
  connected itself, and never by force: a connection stays if something is
  using it, or if a file of it was opened in another program, which may still
  want to save it
- Network locations, wherever [GVfs](https://wiki.gnome.org/Projects/gvfs)
  is installed: type `sftp://user@host/`, `ftp://host/`, `smb://server/share`
  or `dav://host/` in the path bar. The password, if one is needed, is asked
  by the desktop's own dialog
- Archives, also through GVfs: Enter on a zip, tar, tar.gz, tar.xz, 7z, rar
  or iso goes inside (read-only)
- F4 opens the file in an editor, [manzolo-notepad](https://github.com/manzolo/manzolo-notepad) by
  default
- What the plugins that come with it add, each in its own part of
  [The plugins](#the-plugins): what takes the room in a folder, drawn (Disk
  Usage); archives as folders, and making them (Compress); the preview of
  PDFs, archives, songs and videos, fonts and e-books; the state of a git
  repository beside the names; servers over SSH kept by name; symbolic links

| Keys | Action |
|---|---|
| Tab | The other panel; with one panel, the column of the places and back |
| Enter / Backspace | Open or enter / the folder above |
| Insert, Ctrl+click | Mark the row (Insert moves on to the next) |
| Space | Mark the row and stay on it; it does not open it |
| Shift+Down / Shift+Up | Mark the row and move on, down or up |
| Shift+click | Mark from the cursor to the row clicked |
| Ctrl+A / keypad `*` | Mark all / invert the marks |
| F2 or Shift+F6 | Rename |
| F3 | Open with the default program |
| F4 / Shift+F4 | Edit / new file |
| F5 / F6 | Copy / move to the other panel |
| F7 | New folder |
| F8 or Delete | To the wastebasket, after asking (in it: delete for good) |
| Ctrl+Z | Put back what was last moved to the wastebasket, or renamed all at once |
| Ctrl+P | One panel, with the bookmarks and the disks in a column at its side; again for the two panels |
| Ctrl+I | With one panel: large icons in place of the list, and back. Ctrl with + and -: larger and smaller; Ctrl+0: as at first |
| Ctrl+C / Ctrl+X, Ctrl+V | Copy or cut to the clipboard, and paste in the folder one is in, whichever panel that is; also from and to other file managers |
| Shift+F8 or Shift+Delete | Delete for good, after asking |
| Ctrl+F | Show only the names that contain… (Esc ends it) |
| Ctrl+M | Rename many files |
| Ctrl+T, Ctrl+W | New tab, close it |
| Ctrl+Tab, Ctrl+Shift+Tab | The next tab, the one before |
| F12 | The terminal under the panels: show, go into it, hide |
| Shift+F12 | Terminal here, in a window of its own |
| Alt+F7 or Ctrl+Shift+F | Find files |
| F1 | All the keys |
| Alt | The menus; not in the terminal, where it is for what runs there |
| Menu or Shift+F10 | What can be done with the file at the cursor |
| F10 or Ctrl+Q | Quit |
| Ctrl+H | Hidden files |
| F9 | Preview |
| Shift+F9 | Preview box below both panels |
| F11 | Full screen, and back |
| Shift+F11 | The preview on the whole screen, and back (also Esc) |
| Ctrl+D | Bookmark this folder |
| Ctrl+R | Refresh |
| Ctrl+L | Type a path (Tab completes, Esc leaves) |
| Alt+Down | Recent folders and bookmarks |
| Ctrl+U / Alt+I | Swap the panels / same folder in the other panel |
| Alt+Up / Alt+Home | The folder above / the home folder |
| letters | Jump to the name that starts with them |

With the preview on the whole screen:

| Keys | Action |
|---|---|
| Ctrl+Right / Ctrl+Left | The next file / the one before |
| Right / Left, Page Down / Up | A PDF: the next page / the one before |
| Home / End | A PDF: the first page / the last |
| Down / Up, Space | Scroll; from the end of a page of a PDF, the next one |
| `+` / `-` / `0` | A PDF or a picture: larger, smaller, as it was |
| Space | A song or a video: play and pause |
| Right / Left | A song or a video: five seconds on / back |
| Up / Down | A song or a video: the volume |

Copy, move, rename, new folder and delete ask on a sheet that comes down from
the toolbar, the panels dimmed behind it: Enter does it, Esc or closing the
window takes it back. *To* is a path with the hints of the path bar (Tab
completes, Alt+Down lists the recent folders and the bookmarks, the last
three folders are a click away); *Name*, for a single item, is the name it
will have there. A whole path that ends with a new name works too. What is
wrong is said in the sheet, in red, and it stays open to be corrected.

## The plugins

What follows is not in the program itself. Each is a plugin: a library beside
it, which the packages install and *Help › Loaded Plugins* lists. Without one
of them the program works as before, less that. To write one of your own,
see [Writing a plugin](#writing-a-plugin).

| Plugin | What it adds | Where it is |
|---|---|---|
| [Disk Usage](#disk-usage) | What takes the room in a folder, drawn | *Tools*, and the context menu of a folder |
| [Archives](#archives-as-folders) | Archives are folders; Extract, Check | Enter on an archive; the context menu |
| [Compress](#compress) | The selection into a zip, 7z or tar | The context menu |
| [Previews](#the-preview-pdf-archives-songs-and-videos-thumbnails) | PDFs, archives, songs and videos, fonts, e-books | F9 and Shift+F9 |
| [Git Status](#git-status) | What changed, beside the names | In a repository, by itself |
| [SSH Places](#ssh-places) | Servers over SSH, kept by name | *Go › SSH Places…* |
| [Links](#links) | Symbolic links | The context menu |

### Disk Usage

![Disk Usage as rings: the folder in the middle, what it holds round it](docs/screenshots/disk-usage-rings.png)

*Tools › Disk Usage of This Folder…*, or *Disk Usage…* on a folder in the context menu, opens a
window that shows what takes the room in it. At the left what the folder
holds, the largest first, each with its share; at the right a drawing, as
*Rings* (the folder in the middle, what it holds round it, each ring one
level further in) or as a *Map* (every rectangle as large as what it
stands for, the folders open with theirs inside). A click goes into a
folder, a click in the middle or Backspace comes back. *Show in the
Panel* takes the program there, with the cursor on the file if one was chosen, and brings it to the front; the window, one
of its own, stays open behind with what it counted. It counts the room taken on the disk, as
`du` does: links are never followed, a file with several names is counted
once, folders on another disk are left out and said so, and so are those
that cannot be read. Where that is far from the length the panel shows
(the disk of a virtual machine, a file with holes, takes less than it is
long), both are said: "9.4 GB on the disk, 17.2 GB long". Counting can be stopped: what was counted till then
is shown. Of the files of each folder the 64 largest are drawn one by
one, the others together. Only for the folders of this computer.

![Disk Usage as a map: every rectangle as large as what it stands for](docs/screenshots/disk-usage-map.png)

The same folder as a *Map*. Linux and Windows.

### Archives as folders

![A zip opened with Enter: its folders and files in the panel](docs/screenshots/archive-folder.png)

Enter goes in, F5 and F6 take out and put in,
F7, F2, F8 and Rename Many work in there, and `/home/me/a.zip/folder` can
be typed as a path. zip, tar (plain, gz, bz2, xz, zst) and 7z can be
changed; rar, iso, cpio, jar and any archive that could not be written
again exactly as it was (with a password, with files that share their
contents, with names that lead out of it) are only read, and say why.
A change writes a new archive that takes the place of the old one at the
end: stopped or failed, the old one is untouched, and what F6 was moving
in is still where it was. A file opened from in there (Enter, F3, F4) is a
copy that can only be read.

With a password: going into one it is asked for, and kept in
memory until the program ends, never on the disk. zip (AES-256 and the old
one) by libarchive; 7z, also with the names hidden, by the program `7z`
(package `7zip`), where it is installed. They are only read.

*Extract Here*, *Extract to the Other Panel* and *Check Archive* in the
context menu: an archive with one thing in it gives that thing, any other
a folder with its name; nothing there is written over, and one that would
write elsewhere is refused. The check reads all of it, and says if a part
is damaged.

Built where libarchive is installed; on Windows too.

### Compress

![Compress: the name, the format, how small, a password](docs/screenshots/compress.png)

*Compress…* in the context menu: the selection into a zip, 7z, tar.zst,
tar.xz, tar.gz or tar.bz2 next to it, fast, normal or as small as it gets,
in the background with a progress bar and Cancel. The name is
proposed, and a file already there is never written over. A zip can have a
password (AES-256: the names, and where links lead, can still be read), and so can a 7z where the
program `7z` is installed (names hidden too).

Built where libarchive is installed; on Windows too.

### The preview: PDF, archives, songs and videos, thumbnails

Four plugins give the preview (F9 beside the panel, Shift+F9 below both) the
kinds of file the program does not draw itself.

![The preview of a PDF: its first page](docs/screenshots/pdf-preview.png)

**`pdf-preview`** shows a PDF a page at a time, with its arrows or the
wheel. Built where poppler is installed; on Windows too.

![The preview of a tar.gz: its files and folders](docs/screenshots/archive-preview.png)

**`archive-preview`** shows what an archive holds without unpacking
anything: zip, tar.gz and the other tars, 7z, rar, iso, deb... How many files
and folders, their size unpacked, the first 200 names.

![The preview of a video: a small player, on the first frame](docs/screenshots/video-preview.png)

**`media-preview`** plays songs and videos in a small player (GStreamer):
paused on the first frame until Play, with a bar to move through it, the
time, the volume, and a song's title and cover. On Linux, and only where
`gstreamer1.0-gtk3` is installed, which the package recommends; mp3 and
H.264 need `gstreamer1.0-libav` too.

![The preview of a font: the picture its thumbnailer drew](docs/screenshots/thumbnail-preview.png)

**`thumbnail-preview`** shows fonts, e-books, comics, and videos where there
is no player, by running the thumbnailers the system has (the freedesktop
convention file managers use). A picture the desktop already made is shown
at once, the others are drawn in the background and kept in
`~/.cache/manzolo-commander/thumbnails`. On Linux.

### Git Status

![A git repository: M and ? beside the names, the branch in the status line](docs/screenshots/git-status.png)

In a git repository: a sign beside
what changed (`M` modified, `?` new, `!` in conflict, green what is ready
to be committed, a folder the most serious of those inside), and at the end
of the status line the branch with how far it is from the remote's. git is
only asked, in the background: nothing is written and no program named by
the repository is run.

On Linux.

### SSH Places

![SSH Places: the connections kept, and the form of one](docs/screenshots/ssh-places.png)

*Go › SSH Places…* connects to an SSH folder by host, port, user and remote
folder. Save keeps named connections in `~/.config/manzolo-commander/ssh-places.ini`
(or under `$XDG_CONFIG_HOME`), without passwords. It uses GVfs SFTP when
available and falls back to `sshfs`, mounted under
`$XDG_RUNTIME_DIR/manzolo-commander/ssh/<name>`. Disconnect moves both panels
out before unmounting. Once connected the dialog closes; a connection
already open shows *Open* instead of *Connect*, which only shows it.
Keys and the SSH agent are tried first; GVfs or an
SSH askpass helper handles any password. For sshfs password prompts, install
an askpass helper and set `SSH_ASKPASS` to its executable, or provide
`ssh-askpass` in `PATH`. Removing a saved connection does not disconnect it.
A server seen for the first time asks to accept its key (GVfs's dialog);
with sshfs and no askpass helper the message says to do it once from a
terminal, and a key that changed is told apart from a wrong login.
On Windows the program speaks SFTP itself (libssh2), with nothing to
install: a new server shows its key and asks if it is trusted, the known ones
are in `.ssh\known_hosts`, the same list as `ssh`; one whose key
has changed is refused. The agent of Windows and the keys in `.ssh` without a
password are tried first, then the password is asked for in the window and
kept in memory until Disconnect.
*Private key* chooses one key file, used alone; it is saved with the
connection, its password never. On Linux a connection with a chosen key goes
through `sshfs`, as GVfs cannot be told which key; a key in
`~/.ssh/config` works with both. Keys of PuTTY must be exported for OpenSSH.

### Links

![Create Link: the name, and a relative path or the whole one](docs/screenshots/links.png)

*Create Link in the Other Panel…* in the context menu: symbolic links to what is selected, with the whole path or a
relative one. A name that is taken is never written over. With one panel,
or the same folder on both sides, it is *Create Link Here…*.

On Linux.

## In a terminal: mcommander

`mcommander` is the same program without a window: the two panels in a
terminal, on a server over SSH or on a console with no desktop. It is built
on the same engine (copies, the wastebasket, searches are the code of the
window) with ncurses in front, and it comes in the same package.

```sh
mcommander                  # the folders of the last time
mcommander ~/Documents /mnt # left and right
```

| Key | What it does |
|---|---|
| Arrows, PgUp, PgDn, Home, End | move the cursor; Tab (or Left, Right) changes panel |
| Enter, Backspace | open; the folder above |
| Ins, Space | mark; `+` and `-` mark and unmark by name (`*.jpg`), `*` turns the marks round |
| letters | find a name as it is typed; Down goes to the next, Esc ends |
| `/` | shows only the names with what one types (`report`, or `*.pdf;*.odt`); the arrows, Ins and F3–F8 work on what is left, Esc shows them all again |
| Ctrl+P | finds a command by a piece of its name, in either language, and tells its key |
| Alt+P | the preview, in the place of the other panel; Alt+Up, Down, PgUp, PgDn move in it, Tab gives the panel back |
| F3, F4, Shift+F4 | view (text, or bytes: `h`), edit with `$VISUAL`, `$EDITOR` or nano, a new file |
| F5, F6, F2 | copy, move (to the other panel, or where one types), rename |
| F7, F8 or Del, Shift+F8 | new folder, to the wastebasket, delete for good |
| Ctrl+Z | puts back what went to the wastebasket from here |
| Ctrl+F, Ctrl+Space | find files by name and by what is written in them; the size of folders |
| Ctrl+L, Ctrl+D, `~` | go to a folder typed, to a bookmark or a disk, home |
| Ctrl+S | servers over SSH: those kept, a new one (`user@server:port/folder`), leave the one of the panel |
| Alt+N, E, S, D, Alt+H | the order (again: the other way), hidden files |
| Ctrl+U, Alt+I, Ctrl+R | swap the panels, the same folder in the other, read again |
| Ctrl+O | a shell in the folder; `exit` comes back |
| F9 or Esc, F1, F10 | the menus at the top, with the arrows from one to the next (File, Mark, Go, Panel, Tools, Help: every command with its key), the keys, quit |

The mouse works where the terminal passes it on: a click chooses, two open,
the right button marks, the wheel moves, the bottom row is buttons and the
top one opens the menus. Under the files two rows: the first tells of the
one under the cursor, the second how many there are (or what is marked: a
folder counts for what it was measured to hold, and is named when it was not)
and the room left on the disk. The language and the colour are those chosen
in the window; the bookmarks are the same. What it keeps for itself (the
folders of the two panels, the order, the colours) is in
`~/.config/manzolo-commander/tui.ini`.

A filter never works behind one's back: what is marked and then hidden by it
keeps its mark, is counted apart at the foot of the panel, and is neither
copied nor deleted until it is seen again. When all that is marked is hidden
a command does nothing and says so, instead of taking the file under the
cursor. Another folder starts without a filter.

The preview follows the cursor once it rests: the text of a file (its first
256 KB), the names in a folder or an archive, the kind and size of what is no
text. It reads in another thread, so a slow disk stops nothing; pipes and
devices are not opened, and files on a server are not read unless asked (F3).
Copies still go to the other panel, whose folder is told under the preview.
Below 80 columns it is under the list and not beside it.

The panels are two sheets on the terminal's own background, and all that is
around them (menus, keys, the room between) is one ground of its own; the
accent is on the head of the panel one is in. The colours are made
for a dark one or for a light one, or are only what the terminal itself
calls blue and green, with its own text for all one has to read: *Tools ›
Colours* goes from one to the next. Before one chooses, a terminal that
says it is light (`COLORFGBG`) gets the light ones, any other the dark
ones. The keys at the bottom are written in full where they fit, in shorter
words where they do not.

Two plugins of the window are built into it, the same code without the
windows. **Archives are folders**: Enter on a zip, a tar, a 7z goes in; F5
copies out of it and, where the kind of archive allows it, into it; one closed
by a password asks for it. **Servers over SSH** (Ctrl+S, or `sftp://` typed
with Ctrl+L) go through libssh2, with no GVfs and no desktop: the agent and
the keys of `~/.ssh` first (one closed by a password asks for its own, which
is tried on the key and never sent to the server; left empty, it is not the
key), then the password of the server, asked for in the terminal and never kept; a server never seen shows its key and asks before it is trusted
(`~/.ssh/known_hosts` is the one of `ssh`). The connections kept are those of
SSH Places in the window. Built without libarchive or libssh2 it leaves that
half out: `mcommander --version` says what is there.

Not there: making archives (Compress), the other plugins. Tabs, previews of pictures and PDF, renaming many files and comparing
folders are of the window only.

## Download

A Debian package for Debian 13, Ubuntu 26.04 and newer (amd64) comes with
every [release](https://github.com/manzolo/manzolo-commander/releases/latest):

```sh
sudo apt install ./manzolo-commander_*_amd64.deb
```

Fedora and Arch (and what is made from it: Manjaro, EndeavourOS) have their
own packages in the same release:

```sh
sudo dnf install ./manzolo-commander-*.x86_64.rpm
sudo pacman -U manzolo-commander-*-x86_64.pkg.tar.zst
```

For Windows 10 and 11 (64 bit) the same release has
`manzolo-commander-*-windows-x64.zip`: unzip it anywhere (a USB stick too)
and start `bin\manzolo-commander.exe`. Nothing is installed; settings and
bookmarks are kept in `%LOCALAPPDATA%\manzolo-commander`, and deleting the
folder removes the program. What it lacks there is under
[State and limits](#state-and-limits).

Each one is built and tested by GitHub Actions
(`.github/workflows/release.yml`): every test, the window test too, in a
clean Debian 13, then the package installed and started on Debian 13 and
Ubuntu 26.04; on Windows, the same sources built with MSYS2 and the tests
that hold there, then the zip (`packaging/windows/bundle.sh`).

## Build

You need a C compiler, Meson, Ninja and the GTK3 development files
(GTK 3.22 or later). GModule, which loads the plugins, is part of GLib.

| Distribution | Packages |
|---|---|
| Debian, Ubuntu | `sudo apt install build-essential meson ninja-build libgtk-3-dev` |
| for `mcommander` | `libncurses-dev` (Fedora `ncurses-devel`, Arch `ncurses`): without it only the window is built; `libssh2-1-dev` (`libssh2-devel`, `libssh2`) for its servers over SSH; `tmux` to run its test |
| optional | `libpoppler-glib-dev` (PDF preview), `libarchive-dev` (Compress and the archives), `libssh2-1-dev` and `openssh-server` (only to test the SFTP of Windows), `7zip` when it runs (7z with a password) |
| Fedora | `sudo dnf install gcc meson ninja-build gtk3-devel` |
| Arch | `sudo pacman -S base-devel meson gtk3` |

```sh
meson setup build
meson compile -C build
MANZOLO_COMMANDER_PLUGIN_PATH=build/plugins ./build/manzolo-commander
sudo meson install -C build        # default prefix: /usr/local
```

The `Makefile` wraps the same commands: `make build`, `make run`,
`make test`, `make install`, `make clean` (`make help` lists them).

At run time, network locations need GVfs and its backends
(`gvfs-backends` on Debian and Ubuntu, `gvfs-smb`, `gvfs-mtp`... elsewhere).
Without them, SSH Places can still open SSH folders when `sshfs` is installed.
Other network protocols still need their GVfs backends.

### On Windows

In an [MSYS2](https://www.msys2.org) UCRT64 shell:

```sh
pacman -S zip mingw-w64-ucrt-x86_64-{gcc,meson,ninja,pkgconf,gtk3,librsvg,adwaita-icon-theme,poppler,poppler-data,libarchive,libssh2}
meson setup build
meson compile -C build
meson test -C build --no-suite window --no-suite unix
packaging/windows/bundle.sh build 0.0.0     # dist/manzolo-commander-0.0.0-windows-x64.zip
```

The `window` suite needs Broadway and a session bus, the `unix` one folders
made of symbolic links and file modes: Linux only.

## Writing a plugin

A plugin is a shared library with two symbols, both declared by one macro.
This is a complete one, which adds an entry to the context menu:

```c
#include <mc-plugin.h>

static const McHostApi *host;

static gboolean
hello_applies (const McSelection *selection, gpointer user_data)
{
  return selection->n_entries == 1;       /* offered for one item only */
}

static void
hello_activate (const McSelection *selection, gpointer user_data)
{
  host->show_message (selection->window, "Hello", selection->entries[0]->name);
}

static const McAction hello_action = {
  .id = "hello.greet",
  .label = "Say hello",
  .applies = hello_applies,
  .activate = hello_activate,
};

MC_PLUGIN_DEFINE ("hello", "Says hello", "1.0")
{
  host = host_api;
  host->register_action (&hello_action);
  return TRUE;
}
```

```sh
cc -shared -fPIC hello.c -o hello.so \
   -I/usr/local/include/manzolo-commander $(pkg-config --cflags --libs gtk+-3.0)
mkdir -p ~/.local/lib/manzolo-commander/plugins
cp hello.so ~/.local/lib/manzolo-commander/plugins/
```

*Help › Loaded Plugins* shows what was loaded and from where. The whole
interface is in [`include/mc-plugin.h`](include/mc-plugin.h), which is short
and commented; [`plugins/example/`](plugins/example/example.c) is a real
plugin (the SHA-256 of the selected files), built for the tests and as a
model, but not installed: the checksums are in *Properties*.

**What a plugin can register**

- A `McPreviewer`: what the preview pane shows for some kinds of file. Its
  `applies` gets the entry and its kind (`content_type`, never NULL), its
  `create` returns the widget, sized to fit. Previewers of plugins are asked
  before the program's own. [`plugins/pdf-preview/`](plugins/pdf-preview/pdf-preview.c)
  is a real one, built only where Poppler is installed (`libpoppler-glib-dev`);
  [`plugins/archive-preview/`](plugins/archive-preview/archive-preview.c) and
  [`plugins/thumbnail-preview/`](plugins/thumbnail-preview/thumbnail-preview.c)
  show how a slow preview fills its widget later, from a thread or another
  program, and stops when the widget goes;
  [`plugins/media-preview/`](plugins/media-preview/media-player.c) a widget
  that lives (a GStreamer pipeline, stopped when the widget is destroyed).

- A `McAction`: an entry of the context menu, with an optional `applies` that
  decides for which selections it is shown. External viewers and editors are
  actions that start a program. API 4 also accepts a `McAction` through
  `register_menu_action` for a command under Go, independent of the selection,
  and API 8 through `register_tool_action` for one under Tools; API 9 adds
  `show_item`, which puts the panel's cursor on a file
  ([`plugins/disk-usage/`](plugins/disk-usage/disk-usage.c) has one, and a
  window of its own that counts in a thread).
  `open_location(window, uri)` opens a folder in the active panel;
  `leave_location(window, uri)` moves both panels out before unmounting and
  refuses while a file operation is running. These callbacks run on the main
  thread. The SSH Places plugin uses them without adding another VFS provider.
- A `McDecorator` (API 5): signs beside the files of a folder and a few words
  for the status line. Its `read` runs in a worker thread each time a folder
  of a local disk is shown or read again;
  [`plugins/git-status/`](plugins/git-status/git-status.c) is one.
- A `McVfsBatch` (API 5), beside a `McVfs` where every change costs much: the
  changes of a whole operation are kept aside and written together, or not at
  all. [`plugins/archives/`](plugins/archives/archives.c) has both.
- A `McVfsLock` (API 6), beside a `McVfs` with places that ask for a
  password: whether one is locked, and the password to try.
- A question of its own in the window (API 6), as those of Copy and Move:
  `sheet_new`, what to fill in, the answers, `sheet_run`.
  [`plugins/compress/`](plugins/compress/compress.c) asks so.
- A `McVfs`: a provider of locations named by URI. It lists a folder, opens
  files for reading and, if it can, for writing. A provider without
  `open_write` is read-only, and the program refuses to write to it. With
  `enter` a provider says which files it can open like folders: that is how
  an archive plugin takes over Enter on a `.zip`. Copies between two
  providers go through their streams, so a new protocol works with the
  existing copy, move and delete as soon as it is registered.

`translate(text)` (API 5) gives a text in the language of the interface, if
`po/` has it; the labels of the actions and the description of a plugin go
through it by themselves.

**Where plugins are looked for**, in this order:

1. each folder of `$MANZOLO_COMMANDER_PLUGIN_PATH` (separated by `:`)
2. `~/.local/lib/manzolo-commander/plugins`
3. `<prefix>/lib/.../manzolo-commander/plugins`, where `meson install` puts them

**Rules**

- What a plugin registers must stay valid until the program ends: use
  static data. A loaded plugin is never unloaded.
- The current `MC_PLUGIN_API_VERSION` is 8. Versions 4 to 8 only append
  host callbacks, so API 3 to 7 binaries still load, with the version they
  were made for. Other API versions are refused before their code runs.
  Existing plugins also build unchanged against `include/mc-plugin.h`.
  A second plugin with the same name is refused. API 3's
  `log_activity(parent, message)` callback remains available.
- The functions of a `McVfs` may be called from a worker thread, and must
  report failures through their `GError`.
- `open_write`, `copy_file` and `move` take an `overwrite` flag, and without
  it they must fail (`G_IO_ERROR_EXISTS`) if a file is already there. The
  program looks first and asks the user; the flag is what keeps a file that
  appeared in the meantime from being replaced unasked.
- A plugin whose `mc_plugin_init` returns `FALSE` leaves nothing behind:
  what it had registered is taken back.

## Tests

```sh
meson test -C build        # or: make test
```

None of these needs a display (Compress and the archives need libarchive):

- `test-tui`: the terminal program without a terminal: the list of a panel
  (order, hidden files, marks, the cursor that stays on its file, a folder
  that goes away), names cut to the cells of the screen with wide letters
  and accents, the file read for F3 (line ends, Latin-9, bytes)
- `tui-session.sh`: `mcommander` itself in a terminal nobody sees (tmux):
  keys go in, and the screen and the disk are looked at — copy with Skip
  and Overwrite, move of what is marked, a copy under another name, new
  folder, rename, the wastebasket and Ctrl+Z, delete for good with Enter on
  Cancel, F3, F4, find by name and by text, the size of a folder, the order,
  a shell, a smaller terminal, what is remembered, Italian. Skipped
  without tmux

- `test-operations`: copy, move and delete on a small known tree, including
  merges, links, a provider without short cuts and a read-only one, and the
  requests that must be refused (a folder into itself, a name already taken,
  a job that was stopped)
- `test-vfs`: the built-in provider on a known folder, the order in which
  providers are asked, sorting, the permissions column
- `test-plugin`: the example plugin is loaded and does what it says; a
  plugin for another version, one that fails to start and a library that is
  not a plugin are refused, each for its reason
- `test-settings`: the preferences, including the activity-log default and
  saved toggle
- `test-bookmarks`: bookmark storage and ordering
- `test-archive-store`, `test-archives`: archives of each kind changed and read
  back, alone and through the operations of the program: what is refused, what
  is left when it fails, and that nothing leaves its place too early
- `test-extract`: archives taken out whole and checked, those with a password
  (the 7z ones need `7z`), those made to write elsewhere, damaged ones
- `test-git-status`: the signs, against real repositories
- `test-compress`: archive contents in every format, levels, passwords, that
  a password is in no command line, and failure cleanup
- `ssh-places`: saved connections, validation, URI encoding, backend choice,
  sshfs arguments, askpass fallback, failure cleanup and cancellation using
  fake commands in a temporary `PATH`; no SSH server or FUSE mount is needed
- `ssh-places-dialog`: the Go command, saved form, panel navigation, disconnect
  and cancellation with fake sshfs, on Broadway; skipped if Broadway is missing
  or cannot start
- `test-activity`: timestamps, chronological order, the 200-entry limit,
  session isolation and single-line handling of unusual filenames
- `test-checksums`: the four checksums of known contents (empty, "abc",
  3 MiB, more than one reading) against the values coreutils gives,
  cancelling, a real file and a missing one, matching what is pasted
- `test-preview`: telling text from the first bytes of a file
- `test-dirsize`: a known tree with a loop, a link to a folder and a folder
  that cannot be read
- `ssh-places`: saved connections, the sshfs commands and their arguments,
  wrong logins, unknown and changed server keys, cancellation, a mount
  folder that is not safe to use; fake `sshfs` and `fusermount3`, no network
- `sftp`: the SFTP that Windows uses, against an `sshd` of its own on this
  computer: known and changed keys, copies compared byte by byte, a silent
  server, a lost connection; `sftp-dialog` (on its own Broadway display): the
  dialog, from the question about the key to the password. Skipped where
  `sshd` is missing
- `links`: links made in a known tree, all or none, never over something
- `disk-usage`: a known tree counted to the byte, and the room on the disk
  against what `du` says; a file with two names, a link that would never
  end, a folder that cannot be read, the smaller files together; where the
  pieces of the rings and of the map go, and which one is under the mouse.
  Its window is driven by `gui-tools`
- `ssh-places-dialog` (on its own Broadway display): the real *Go › SSH
  Places…* dialog, save, connect, both panels out on Disconnect
- `media-player` (on its own Broadway display): the player of
  `media-preview` on a song and a video that GStreamer makes for the test,
  a file that is not media and one that is not there
- `test-properties`: the rows of the Properties window for known times,
  permissions and links
- `test-filemanager1`: the FileManager1 methods on a private bus, an empty
  list refused, and the name left alone when someone else has it
- `test-drives`: which disks the bar shows, from fake volumes and mounts
  (the system's root and shadowed mounts left out, a mount with a volume
  once)
- `translations`: every text marked in the sources has its translation, with
  the same values in the same order, and none is left over
- `trash-session`: restoring from and emptying the wastebasket through GVfs,
  in a session of its own; run only where `MC_TEST_TRASH_SESSION=1` (the
  container of `packaging/ci-test.sh`), skipped elsewhere

`tests/gui-snapshot.sh` is a smoke test of the window itself: it opens the
real application on a Broadway display (GTK's own, drawn in memory, so
nothing appears on screen), copies, moves and deletes through the real
questions, runs the plugin's action, checks the files on disk and saves
pictures in `build/snapshots/`. It needs `broadwayd` (`libgtk-3-bin` on
Debian and Ubuntu). It also checks the activity strip hidden and shown,
completed copy/delete ordering, creation, rename, errors and compression,
light/dark styling with both icon choices, the wastebasket (F8, Shift+F8),
folders opened from outside, the disk bar with a fake stick (open, eject),
a panel following its folder, drag and drop, the bytes of a long copy and
*Open With*. The new look snapshots are
`build/snapshots/20-look-light.png`, `build/snapshots/21-look-dark.png` and
`build/snapshots/22-activity-log.png`. To run alongside another window test:

```sh
GUI_DISPLAY=:94 make test
```

## The source

```
include/mc-plugin.h   the interface with the plugins: the only public header
src/main.c            starts the application
tui/preview.c         mcommander: what the file under the cursor holds, read in a thread
tui/main.c            mcommander: the two panels in a terminal, keys and commands
tui/pane.c            one of its lists: order, cursor, marks (no curses: tested)
tui/ui.c, tui/text.c  its small windows; text measured in the cells of a screen
tui/viewer.c          F3 in the terminal
src/app.c             the application: actions, menu bar, shortcuts, settings
src/window.c          the window: the two panels, the commands, the jobs
src/sheet.c           a question asked inside the window, over the panels
src/shellpane.c       the terminal under the panels (VTE, loaded when asked for)
src/pathbar.c, src/pathhints.c     the path to click or type, and its hints
src/panel.c           a panel: path bar, list, marks, sorting
src/preview.c         the preview pane, and the previewers of images and text
src/checksums.c       MD5, SHA-1, SHA-256 and SHA-512 of a file, in one reading
src/dirsize.c         what a folder holds, counted without following links
src/properties.c      the Properties window
src/permissions.c     its Permissions tab
src/winshell.c        the Recycle Bin and the Properties of Windows
src/activity.c        bounded, timestamped session activity (no disk storage)
src/bookmarks.c       the bookmarks: kept, read back, reordered
src/operations.c      copy, move, delete and the wastebasket, on any pair of providers
src/search.c, src/searchdialog.c   finding files, and its window
src/shortcuts.c, src/altmenu.c     the window with the keys, the menus with Alt
src/namematch.c       names chosen by what one types
src/multirename.c, src/renamedialog.c   new names for many files
src/foldersync.c, src/syncdialog.c   comparing two folders
src/untrash.c         Ctrl+Z: reads the wastebasket on the disk, Windows' too
src/drives.c          the disks of the bar, from GIO's volumes and mounts
src/filemanager1.c    org.freedesktop.FileManager1 on the session bus
src/vfs.c             the registry of providers, sorting, formatting
src/vfs-gio.c         the built-in provider, over GIO
src/plugin.c          loading plugins
src/preferences.c     the Preferences window
src/settings.c        what it sets and more, kept in ~/.config/manzolo-commander/
src/i18n.c            the language of the interface, changed while it runs
po/it.po, po/po.py    the Italian, and the script that builds and checks it
plugins/seven-zip.c, plugins/job-dialog.c   the program 7z, and a job with its
                      progress, for the plugins that need them
plugins/sftp/         files of a server over SSH, with libssh2 (Windows)
plugins/links/        Create Link in the Other Panel
plugins/disk-usage/   Disk Usage: the count, the geometry, the window
plugins/example/      a plugin to start from
tests/                the tests, and three libraries that must be refused
```

Another language is a `po/xx.po` like the Italian one, its name in
`meson.build` and a line in `mc_preferences_show()` of `src/preferences.c`.

The core never touches a file directly: panels and operations go through
the provider of each location. That is the line between the core and the
plugins.

## State and limits

- **Entering a folder lists it in the main thread.** On a slow network
  location the window waits for that listing. Reading again (coming back to
  the window, a change seen by the panel) and copy, move and delete run in
  worker threads.
- **No plugins for network protocols yet**: they come from GVfs, which is not
  installed everywhere.
- In an archive: links to folders, and links to nothing, are left out of a
  copy, and counted as skipped; an archive inside another is opened as a
  file; one with a password is only read, and a rar with a password not at
  all; files cannot be dragged from there to other programs.
  *Extract* refuses a 7z with a password that holds a link leading out of it,
  as `7z` does: F5 takes out the rest.
  Changing one file writes the whole archive again, and needs the room for it.
  One that has the same name more than once (a tar added to) is only read
- A copy that replaces a file writes the new one next to it and swaps them
  at the end, so a copy that fails half way leaves the old file whole. That
  needs a provider that can move files: one that cannot is written to
  directly, and there the old file is lost if the copy fails.
- F3 opens the default program: there is no built-in viewer.
- A panel follows its folder only on local disks (GIO's monitors): a
  network place or a plugin's location is read again with Ctrl+R, or on
  coming back to the window.
- The bar of a move inside one disk only pulses: it is a rename, with no
  bytes to count.
- Undo (Ctrl+Z) is for the wastebasket and for many files renamed at once:
  not for copies, moves and the renaming of one. A file overwritten by a copy
  or by Compare Folders is lost.
- Copies to a server that does not take dates do
  not keep them: Compare Folders then sees them as newer, unless by
  content.
- Through GVfs, not tried against real SFTP, FTP or SMB servers: what was tried is a
  location that GVfs has to mount first (an archive).
- On Windows: of the network places only SFTP (the others are GVfs's, that is
  Unix's: a share is reached as `\\server\folder` or through a drive
  letter), the Recycle Bin opens in its own window, no
  thumbnails of the system, no player for songs and videos,
  no 7z with a password, no links to create;
  the Permissions column says little, as Windows has other rules. The zip
  is not signed, so SmartScreen may ask once before the first start; that
  first start is slow while Windows checks the new files (33 s on the
  Windows 11 it was tried on, 4 s from the second on).
- On Windows it was tried on one Windows 11, in a virtual machine: the
  window, F5 on a file (same checksum on the other side), F8 into the
  Recycle Bin, the preview of a text, a PDF and a zip, Enter that opens a
  file in its program, a second start that hands its folder to the first.
  And, for 0.20.0: Compress (its zip opened by Windows), the Recycle Bin,
  Windows Properties, SFTP to a Debian with a password, copies both ways
  (same checksums). For 0.21.0: a chosen key with a password, Terminal Here
  on the server and on a folder. Not with the SSH agent of Windows.
  Not tried there: Windows 10, a network share, a USB stick plugged in
  while it runs, drag and drop.

## License

MIT, see [LICENSE](LICENSE).
