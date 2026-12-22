project('manzolo-commander', 'c',
  version: '0.13.1',
  license: 'MIT',
  meson_version: '>= 0.56',
  default_options: [
    'c_std=gnu11',
    'warning_level=2',
    'buildtype=release',
  ],
)

app_id = 'it.manzolo.Commander'

# GTK3 brings GLib and GIO; GModule (part of GLib) loads the plugins.
gtk = dependency('gtk+-3.0', version: '>= 3.22')
gmodule = dependency('gmodule-2.0')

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

# Everything but main() is a library, so that the tests can link it.
core = static_library('commander-core',
  'src/app.c',
  'src/activity.c',
  'src/bookmarks.c',
  'src/checksums.c',
  'src/dirsize.c',
  'src/drives.c',
  'src/filemanager1.c',
  'src/operations.c',
  'src/panel.c',
  'src/plugin.c',
  'src/preview.c',
  'src/properties.c',
  'src/settings.c',
  'src/vfs.c',
  'src/vfs-gio.c',
  'src/window.c',
  include_directories: public_inc,
  dependencies: [gtk, gmodule],
)
core_dep = declare_dependency(
  link_with: core,
  include_directories: [public_inc, include_directories('src')],
  dependencies: [gtk, gmodule],
)

executable('manzolo-commander', 'src/main.c',
  dependencies: core_dep,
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

# Every plugin built here: "meson test" builds only what the tests depend
# on, and the tests count and use them all.
optional_plugins = ([thumbnail_preview_plugin, ssh_places_plugin] +
  (libarchive.found() ? [compress_plugin, archive_preview_plugin] : []) +
  (poppler.found() ? [pdf_preview_plugin] : []) +
  (gstreamer.found() ? [media_preview_plugin] : []))

# None of the tests needs a display.
test_env = environment()
test_env.set('MC_TEST_EXAMPLE_DIR', meson.current_build_dir() / 'plugins')
test_env.set('MC_TEST_LEGACY_PLUGIN', meson.current_build_dir() / 'legacy-v3.so')
test_env.set('MC_TEST_BROKEN_DIR', meson.current_build_dir() / 'tests' / 'plugins')

foreach name : ['operations', 'vfs', 'plugin', 'settings', 'bookmarks', 'activity',
             'dirsize', 'properties', 'preview',
             'checksums', 'filemanager1', 'drives']
  test(name,
    executable('test-' + name, 'tests' / 'test-' + name + '.c',
      dependencies: core_dep,
    ),
    env: test_env,
    depends: [example_plugin, broken_plugins, legacy_plugin] + optional_plugins,
  )
endforeach

# The wastebasket through GVfs, in a session of its own (CI only).
test('trash-session', find_program('tests' / 'trash-session.sh'),
  args: [meson.current_build_dir()],
  depends: [example_plugin, broken_plugins],
)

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
if libarchive.found()
  gui_env.set('MC_EXPECT_COMPRESS', '1')
endif
test('gui', find_program('tests' / 'gui-snapshot.sh'),
  args: [meson.current_build_dir() / 'snapshots'],
  env: gui_env,
  depends: [gui_snapshot, example_plugin] + optional_plugins,
  timeout: 600,
  is_parallel: false,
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
  'data' / 'icons' / 'view-preview.svg',
  'data' / 'icons' / 'view-preview-box.svg',
  install_dir: icons_dir,
)

# The icons of the toolbar: one set, drawn for it.
install_data(
  'data' / 'toolbar' / 'back.svg',
  'data' / 'toolbar' / 'bookmark.svg',
  'data' / 'toolbar' / 'copy.svg',
  'data' / 'toolbar' / 'delete.svg',
  'data' / 'toolbar' / 'edit.svg',
  'data' / 'toolbar' / 'forward.svg',
  'data' / 'toolbar' / 'hidden.svg',
  'data' / 'toolbar' / 'home.svg',
  'data' / 'toolbar' / 'move.svg',
  'data' / 'toolbar' / 'new-folder.svg',
  'data' / 'toolbar' / 'open.svg',
  'data' / 'toolbar' / 'preview-below.svg',
  'data' / 'toolbar' / 'preview-side.svg',
  'data' / 'toolbar' / 'refresh.svg',
  'data' / 'toolbar' / 'rename.svg',
  'data' / 'toolbar' / 'swap.svg',
  'data' / 'toolbar' / 'up.svg',
  install_dir: icons_dir / 'toolbar',
)
