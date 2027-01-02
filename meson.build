project('manzolo-commander', 'c',
  version: '0.42.0',
  license: 'MIT',
  meson_version: '>= 0.56',
  default_options: [
    'c_std=gnu11',
    'warning_level=2',
    'buildtype=release',
  ],
)

app_id = 'it.manzolo.Commander'

# The same sources build on Windows (MSYS2); what only Unix has stays out.
on_windows = host_machine.system() == 'windows'

# GTK3 brings GLib and GIO; GModule (part of GLib) loads the plugins.
gtk = dependency('gtk+-3.0', version: '>= 3.22')
gmodule = dependency('gmodule-2.0')
# The windows of Windows itself: the Recycle Bin, Properties.
shell_libs = []
if on_windows
  foreach name : ['shell32', 'ole32', 'uuid']
    shell_libs += meson.get_compiler('c').find_library(name)
  endforeach
endif

plugin_dir = get_option('prefix') / get_option('libdir') / 'manzolo-commander' / 'plugins'

icons_dir = get_option('prefix') / get_option('datadir') / 'manzolo-commander' / 'icons'

add_project_arguments(
  '-DAPP_ID="@0@"'.format(app_id),
  '-DICONS_DIR="@0@"'.format(icons_dir),
  '-DSOURCE_ICONS_DIR="@0@"'.format(meson.current_source_dir() / 'data' / 'icons'),
  '-DTOOLBAR_ICONS_DIR="@0@"'.format(icons_dir / 'toolbar'),
  '-DSOURCE_TOOLBAR_ICONS_DIR="@0@"'.format(meson.current_source_dir() / 'data' / 'toolbar'),
  '-DAPP_VERSION="@0@"'.format(meson.project_version()),
  '-DPLUGIN_DIR="@0@"'.format(plugin_dir),
  # GTK callbacks rarely use all of their arguments.
  '-Wno-unused-parameter',
  # The tables of actions and providers leave fields empty on purpose.
  '-Wno-missing-field-initializers',
  language: 'c',
)

# include/ is what plugins see; src/ is the program's own.
public_inc = include_directories('include')

# The languages besides English, as tables of the program itself.
python = import('python').find_installation()
translations = custom_target('translations',
  input: ['po/it.po'],
  output: 'translations.c',
  command: [python, files('po/po.py'), 'c', '@OUTPUT@', '@INPUT@'],
  depend_files: files('po/po.py'),
)

# What does the work and knows no window: files, copies, the wastebasket,
# searches, settings. Built without GTK, which proves it needs none; the
# window and the terminal program (tui/) both stand on it.
gio = [dependency('gio-2.0', version: '>= 2.56')]
if not on_windows
  gio += dependency('gio-unix-2.0')
endif
engine = static_library('commander-engine',
  translations,
  'src/accents.c',
  'src/activity.c',
  'src/bookmarks.c',
  'src/checksums.c',
  'src/dates.c',
  'src/dirsize.c',
  'src/drives.c',
  'src/foldersync.c',
  'src/i18n.c',
  'src/localcopy.c',
  'src/multirename.c',
  'src/namematch.c',
  'src/operations.c',
  'src/pathhints.c',
  'src/remote.c',
  'src/search.c',
  'src/settings.c',
  'src/terminal.c',
  'src/untrash.c',
  'src/vfs.c',
  'src/vfs-gio.c',
  (on_windows ? ['src/winshell.c'] : []),
  include_directories: [public_inc, include_directories('src')],
  c_args: '-DMC_NO_GTK',
  dependencies: gio + [gmodule] + shell_libs,
)
engine_dep = declare_dependency(
  link_with: engine,
  include_directories: [public_inc, include_directories('src')],
  dependencies: gio + [gmodule] + shell_libs,
)

# Everything else but main() is a library too, so that the tests can link it.
core = static_library('commander-core',
  'src/altmenu.c',
  'src/app.c',
  'src/preferences.c',
  'src/toolitems.c',
  'src/filemanager1.c',
  'src/panel.c',
  'src/pathbar.c',
  'src/permissions.c',
  'src/plugin.c',
  'src/preview.c',
  'src/properties.c',
  'src/renamedialog.c',
  'src/searchdialog.c',
  'src/shortcuts.c',
  'src/sheet.c',
  'src/shellpane.c',
  'src/syncdialog.c',
  'src/window.c',
  include_directories: [public_inc, include_directories('src')],
  link_with: engine,
  dependencies: [gtk, gmodule] + shell_libs,
)
core_dep = declare_dependency(
  link_with: [core, engine],
  include_directories: [public_inc, include_directories('src')],
  dependencies: [gtk, gmodule] + shell_libs,
)

# The same in a terminal: "mcommander", where there is ncurses. What the
# tests drive without a terminal is a library of its own.
ncurses = dependency('ncursesw', required: false)
if ncurses.found() and not on_windows
  tui_core = static_library('commander-tui',
    'tui/pane.c', 'tui/preview.c', 'tui/text.c', 'tui/viewer.c', 'tui/ui.c',
    c_args: '-DMC_NO_GTK',
    dependencies: [engine_dep, ncurses],
  )
  tui_dep = declare_dependency(
    link_with: tui_core,
    include_directories: include_directories('tui'),
    dependencies: [engine_dep, ncurses],
  )
  # Archives as folders and the files of a server over SSH: the providers
  # of the plugins, without their windows, built in where their libraries
  # are there.
  tui_args = ['-DMC_NO_GTK']
  tui_more = []
  tui_libarchive = dependency('libarchive', required: false)
  if tui_libarchive.found()
    tui_args += '-DTUI_ARCHIVES'
    tui_more += declare_dependency(
      link_with: static_library('tui-archives',
        'plugins/archives/archives.c', 'plugins/archives/archive-store.c',
        'plugins/archives/archive-extract.c', 'plugins/seven-zip.c',
        c_args: ['-DMC_NO_GTK', '-DMC_ARCHIVES_VFS_ONLY'],
        include_directories: public_inc,
        dependencies: gio + [tui_libarchive],
      ),
      dependencies: tui_libarchive,
    )
  endif
  tui_libssh2 = dependency('libssh2', version: '>= 1.11', required: false)
  if tui_libssh2.found()
    tui_args += '-DTUI_SSH'
    tui_more += declare_dependency(
      link_with: static_library('tui-ssh',
        'plugins/sftp/sftp-core.c', 'plugins/sftp/known-hosts.c',
        'plugins/ssh-places/ssh-places-core.c',
        c_args: '-DMC_NO_GTK',
        include_directories: public_inc,
        dependencies: gio + [tui_libssh2],
      ),
      dependencies: tui_libssh2,
    )
  endif
  mcommander = executable('mcommander', 'tui/main.c', 'tui/places.c',
    'plugins/plugin-i18n.c',
    c_args: tui_args,
    include_directories: include_directories('plugins'),
    dependencies: [tui_dep] + tui_more,
    install: true,
  )
  test('tui',
    executable('test-tui', 'tests/test-tui.c',
      c_args: '-DMC_NO_GTK',
      dependencies: tui_dep,
    ),
    suite: 'core',
  )
  # The program itself, in a terminal that nobody sees (tmux): skipped
  # where there is none.
  test('tui-session', find_program('tests' / 'tui-session.sh'),
    args: [mcommander],
    timeout: 240,
    suite: 'core',
  )
endif

# On Windows: the icon inside the .exe, and no console window behind it.
commander_sources = ['src/main.c']
if on_windows
  commander_sources += import('windows').compile_resources(
    'data' / 'windows' / 'manzolo-commander.rc',
    depend_files: 'data' / 'windows' / 'manzolo-commander.ico',
  )
endif

executable('manzolo-commander', commander_sources,
  dependencies: core_dep,
  win_subsystem: 'windows',
  install: true,
)

install_headers('include/mc-plugin.h', subdir: 'manzolo-commander')
install_data('data' / app_id + '.desktop',
  install_dir: get_option('datadir') / 'applications',
)
install_data('data' / app_id + '.svg',
  install_dir: get_option('datadir') / 'icons' / 'hicolor' / 'scalable' / 'apps',
)

subdir('plugins')
subdir('tests/plugins')
legacy_plugin = shared_module('legacy-v3', 'tests/plugins/legacy-v3.c',
  dependencies: gtk,
  name_prefix: '',
)

# SSH Places as it is on Windows: only tried here, and not beside the other
# one, which would be loaded with it.
if libssh2.found() and not on_windows
  ssh_builtin_plugin = shared_module('ssh-places-builtin', ssh_builtin_sources,
    include_directories: public_inc,
    c_args: '-DSSH_BUILTIN',
    link_with: sftp_core,
    dependencies: [gtk, libssh2],
    name_prefix: '',
  )
  test('sftp-dialog', find_program('tests' / 'sftp.sh'),
    args: [executable('test-sftp-dialog', 'tests' / 'test-sftp-dialog.c',
             dependencies: core_dep), ssh_builtin_plugin],
    env: ['MC_TEST_SFTP_PORT=22023'],
    timeout: 60,
    suite: 'window',
  )
endif

# Every plugin built here: "meson test" builds only what the tests depend
# on, and the tests count and use them all.
optional_plugins = (unix_plugins + [disk_usage_plugin] +
  (have_compress ? [compress_plugin] : []) +
  (libarchive.found() ? [archive_preview_plugin] : []) +
  (poppler.found() ? [pdf_preview_plugin] : []) +
  (gstreamer.found() ? [media_preview_plugin] : []))

# None of the tests needs a display.
test_env = environment()
test_env.set('MC_TEST_EXAMPLE_DIR', meson.current_build_dir() / 'plugins')
test_env.set('MC_TEST_LEGACY_PLUGIN', legacy_plugin.full_path())
test_env.set('MC_TEST_BROKEN_DIR', meson.current_build_dir() / 'tests' / 'plugins')

# The suite "window" holds the tests that need a display or a session bus,
# "unix" those whose folders are made of symbolic links and file modes: on
# Windows both are left out (meson test --no-suite window --no-suite unix)
# and the latter are not even built.
unix_tests = ['vfs', 'dirsize']
suite_of = {'filemanager1': 'window', 'vfs': 'unix', 'dirsize': 'unix'}
foreach name : ['operations', 'vfs', 'plugin', 'settings', 'bookmarks', 'pathhints', 'activity',
             'dirsize', 'properties', 'preview',
             'checksums', 'dates', 'filemanager1', 'drives', 'search', 'multirename', 'foldersync', 'terminal',
             'remote']
  if on_windows and name in unix_tests
    continue
  endif
  test(name,
    executable('test-' + name, 'tests' / 'test-' + name + '.c',
      dependencies: [core_dep, meson.get_compiler('c').find_library('m', required: false)],
    ),
    env: test_env,
    depends: [example_plugin, broken_plugins, legacy_plugin] + optional_plugins,
    suite: suite_of.get(name, 'core'),
  )
endforeach

# Every text of the interface in every language, with the same values in it.
test('translations', python,
  args: [files('po/po.py'), 'check', meson.current_source_dir()],
)

# The wastebasket through GVfs, in a session of its own (CI only).
test('trash-session', find_program('tests' / 'trash-session.sh'),
  args: [meson.current_build_dir()],
  depends: [example_plugin, broken_plugins],
  suite: 'window',
)

# The same, for a connection to a server.
if not on_windows
  test('remote-session', find_program('tests' / 'remote-session.sh'),
    args: [executable('test-remote-session', 'tests' / 'test-remote.c',
      dependencies: core_dep,
    )],
    suite: 'window',
  )
endif

# Not a test: opens the real window on a display that nobody sees and saves
# pictures of it. See tests/gui-snapshot.sh.
gui_snapshot = executable('gui-snapshot', 'tests' / 'gui-snapshot.c',
  dependencies: core_dep,
  build_by_default: false,
)
# ...and run by "meson test" too, so that a green "make test" covers the
# window, Compress included where it is built: skipped without broadwayd.
gui_env = environment()
gui_env.set('GUI_SNAPSHOT_BUILD', meson.current_build_dir())
if have_compress
  gui_env.set('MC_EXPECT_COMPRESS', '1')
endif
test('gui', find_program('tests' / 'gui-snapshot.sh'),
  args: [meson.current_build_dir() / 'snapshots'],
  env: gui_env,
  depends: [gui_snapshot, example_plugin] + optional_plugins,
  timeout: 600,
  is_parallel: false,
  suite: 'window',
)

# The windows of the Tools menu, on a display of their own.
gui_tools = executable('gui-tools', 'tests' / 'gui-tools.c',
  dependencies: core_dep,
  build_by_default: false,
)
gui_tools_env = environment()        # its own: one object given to two tests is one
gui_tools_env.set('GUI_SNAPSHOT_BUILD', meson.current_build_dir())
gui_tools_env.set('GUI_PROGRAM', gui_tools.full_path())
gui_tools_env.set('GUI_DISPLAY', ':97')
test('gui-tools', find_program('tests' / 'gui-snapshot.sh'),
  args: [meson.current_build_dir() / 'snapshots'],
  env: gui_tools_env,
  depends: [gui_tools, example_plugin] + optional_plugins,
  timeout: 300,
  is_parallel: false,
  suite: 'window',
)

# Icons the standard themes lack: the program's own, looked at last.
install_data(
  'data' / 'icons' / 'edit-move.svg',
  'data' / 'icons' / 'edit-rename.svg',
  'data' / 'icons' / 'emblem-favorite.svg',
  'data' / 'icons' / 'folder-cloud.svg',
  'data' / 'icons' / 'folder-code.svg',
  'data' / 'icons' / 'folder-games.svg',
  'data' / 'icons' / 'folder-root.svg',
  'data' / 'icons' / 'mc-drive-card-symbolic.svg',
  'data' / 'icons' / 'mc-drive-hdd-symbolic.svg',
  'data' / 'icons' / 'mc-drive-network-symbolic.svg',
  'data' / 'icons' / 'mc-drive-nvme-symbolic.svg',
  'data' / 'icons' / 'mc-drive-optical-symbolic.svg',
  'data' / 'icons' / 'mc-drive-phone-symbolic.svg',
  'data' / 'icons' / 'mc-drive-ssd-symbolic.svg',
  'data' / 'icons' / 'mc-drive-usb-symbolic.svg',
  'data' / 'icons' / 'mc-folder-up-symbolic.svg',
  'data' / 'icons' / 'network-disconnect-symbolic.svg',
  'data' / 'icons' / 'view-preview.svg',
  'data' / 'icons' / 'view-preview-box.svg',
  install_dir: icons_dir,
)

# The icons of the toolbar: one set, drawn for it.
install_data(
  'data' / 'toolbar' / 'back.svg',
  'data' / 'toolbar' / 'bookmark.svg',
  'data' / 'toolbar' / 'compress.svg',
  'data' / 'toolbar' / 'copy.svg',
  'data' / 'toolbar' / 'delete.svg',
  'data' / 'toolbar' / 'edit.svg',
  'data' / 'toolbar' / 'extract.svg',
  'data' / 'toolbar' / 'find.svg',
  'data' / 'toolbar' / 'forward.svg',
  'data' / 'toolbar' / 'hidden.svg',
  'data' / 'toolbar' / 'home.svg',
  'data' / 'toolbar' / 'large-icons.svg',
  'data' / 'toolbar' / 'link.svg',
  'data' / 'toolbar' / 'lock.svg',
  'data' / 'toolbar' / 'move.svg',
  'data' / 'toolbar' / 'new-folder.svg',
  'data' / 'toolbar' / 'open.svg',
  'data' / 'toolbar' / 'preview-side.svg',
  'data' / 'toolbar' / 'single-panel.svg',
  'data' / 'toolbar' / 'refresh.svg',
  'data' / 'toolbar' / 'rename.svg',
  'data' / 'toolbar' / 'swap.svg',
  'data' / 'toolbar' / 'terminal.svg',
  'data' / 'toolbar' / 'up.svg',
  install_dir: icons_dir / 'toolbar',
)

# The wastebasket in the window, in a session of its own (CI only).
test('trash-window', find_program('tests' / 'trash-session.sh'),
  args: [meson.current_build_dir(), 'window'],
  depends: [gui_tools, example_plugin] + optional_plugins,
  suite: 'window',
)
