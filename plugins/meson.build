# Each plugin is a shared library named after itself, without the "lib".
# The example is a model to start from, used by the tests: not installed
# (its "Compute SHA-256" is in Properties anyway).
example_plugin = shared_module('example', 'example/example.c',
  include_directories: public_inc,
  dependencies: gtk,
  name_prefix: '',
  install: false,
  install_dir: plugin_dir,
)

# The PDF preview, only where Poppler is there to build it against.
poppler = dependency('poppler-glib', required: false)
if poppler.found()
  pdf_preview_plugin = shared_module('pdf-preview',
    'pdf-preview/pdf-preview.c', 'plugin-i18n.c',
    include_directories: public_inc,
    dependencies: [gtk, poppler],
    name_prefix: '',
    install: true,
    install_dir: plugin_dir,
  )
endif

# Compress…: zip, 7z and tar through libarchive, where it is there. The
# folders are walked in a way of each system.
libarchive = dependency('libarchive', required: false)
have_compress = libarchive.found()
if have_compress
  compress_core = static_library('compress-core',
    'compress/compress-core.c',
    on_windows ? 'compress/compress-windows.c' : 'compress/compress-unix.c',
    'seven-zip.c', 'plugin-i18n.c',
    dependencies: [gtk, libarchive],
    pic: true,
  )
  compress_plugin = shared_module('compress',
    'compress/compress.c', 'job-dialog.c',
    include_directories: public_inc,
    link_with: compress_core,
    dependencies: [gtk, libarchive],
    name_prefix: '',
    install: true,
    install_dir: plugin_dir,
  )
  # The archives it makes, read back: no display needed.
  test('compress',
    executable('test-compress',
      '..' / 'tests' / (on_windows ? 'test-compress-windows.c' : 'test-compress.c'),
      include_directories: include_directories('.'),
      link_with: compress_core,
      dependencies: [gtk, libarchive],
    ),
  )
endif

# What only Unix has: the system's thumbnailers, sshfs and the SFTP of GVfs.
unix_plugins = []

if not on_windows
# Videos, covers, fonts, e-books: the system's thumbnailers. Nothing to
# build against: GIO runs them.
thumbnailers_core = static_library('thumbnailers',
  'thumbnail-preview/thumbnailers.c', 'plugin-i18n.c',
  dependencies: gtk,
  pic: true,
)
thumbnail_preview_plugin = shared_module('thumbnail-preview',
  'thumbnail-preview/thumbnail-preview.c',
  include_directories: public_inc,
  link_with: thumbnailers_core,
  dependencies: gtk,
  name_prefix: '',
  install: true,
  install_dir: plugin_dir,
)
test('thumbnailers',
  executable('test-thumbnailers', '..' / 'tests' / 'test-thumbnailers.c',
    include_directories: include_directories('.'),
    link_with: thumbnailers_core,
    dependencies: gtk,
  ),
)
unix_plugins += thumbnail_preview_plugin
endif

# What an archive holds, where libarchive is there.
if libarchive.found()
  archive_list_core = static_library('archive-list',
    'archive-preview/archive-list.c', 'plugin-i18n.c',
    dependencies: [gtk, libarchive],
    pic: true,
  )
  archive_preview_plugin = shared_module('archive-preview',
    'archive-preview/archive-preview.c',
    include_directories: public_inc,
    link_with: archive_list_core,
    dependencies: [gtk, libarchive],
    name_prefix: '',
    install: true,
    install_dir: plugin_dir,
  )
  test('archive-list',
    executable('test-archive-list', '..' / 'tests' / 'test-archive-list.c',
      include_directories: include_directories('.'),
      link_with: archive_list_core,
      dependencies: [gtk, libarchive],
    ),
  )
endif

# Archives as folders, to be changed too, where libarchive is there.
if libarchive.found()
  archive_store_core = static_library('archive-store',
    'archives/archive-store.c', 'archives/archive-extract.c',
    'seven-zip.c', 'plugin-i18n.c',
    dependencies: [gtk, libarchive],
    pic: true,
  )
  archives_plugin = shared_module('archives',
    'archives/archives.c', 'job-dialog.c',
    include_directories: public_inc,
    link_with: archive_store_core,
    dependencies: [gtk, libarchive],
    name_prefix: '',
    install: true,
    install_dir: plugin_dir,
  )
  test('archives',
    executable('test-archives', '..' / 'tests' / 'test-archives.c',
      dependencies: core_dep,
    ),
    env: ['MC_TEST_ARCHIVES_PLUGIN=' + meson.current_build_dir() / 'archives.' + (on_windows ? 'dll' : 'so')],
    depends: archives_plugin,
  )
  test('archive-store',
    executable('test-archive-store', '..' / 'tests' / 'test-archive-store.c',
      include_directories: include_directories('archives'),
      link_with: archive_store_core,
      dependencies: [gtk, libarchive],
    ),
  )
  test('extract',
    executable('test-extract', '..' / 'tests' / 'test-extract.c',
      include_directories: include_directories('.', 'archives'),
      link_with: archive_store_core,
      dependencies: [gtk, libarchive],
    ),
  )
endif

# Songs and videos with a small player, where GStreamer is there to build
# against (its GTK sink is looked for when the program runs).
# (Not on Windows: GStreamer and its plugins would make the folder huge.)
gstreamer = dependency(on_windows ? '' : 'gstreamer-1.0', required: false)
if gstreamer.found()
  media_player_core = static_library('media-player',
    'media-preview/media-player.c', 'plugin-i18n.c',
    dependencies: [gtk, gstreamer],
    pic: true,
  )
  media_preview_plugin = shared_module('media-preview',
    'media-preview/media-preview.c',
    include_directories: public_inc,
    link_with: media_player_core,
    dependencies: [gtk, gstreamer],
    name_prefix: '',
    install: true,
    install_dir: plugin_dir,
  )
  test('media-player', find_program('..' / 'tests' / 'media-player.sh'),
    args: executable('test-media-player', '..' / 'tests' / 'test-media-player.c',
      include_directories: include_directories('media-preview'),
      link_with: media_player_core,
      dependencies: [gtk, gstreamer],
    ),
    timeout: 120,
    suite: 'window',
  )
endif

# Disk Usage…: what a folder holds, drawn as rings or as a map. Only GIO and
# GTK: on every system.
libm = meson.get_compiler('c').find_library('m', required: false)
disk_usage_core = static_library('disk-usage-core',
  'disk-usage/usage-scan.c', 'disk-usage/usage-layout.c', 'plugin-i18n.c',
  dependencies: [gtk, libm],
  pic: true,
)
disk_usage_plugin = shared_module('disk-usage',
  'disk-usage/disk-usage.c',
  include_directories: public_inc,
  link_with: disk_usage_core,
  dependencies: [gtk, libm],
  name_prefix: '',
  install: true,
  install_dir: plugin_dir,
)
test('disk-usage',
  executable('test-disk-usage', '..' / 'tests' / 'test-disk-usage.c',
    include_directories: include_directories('disk-usage'),
    link_with: disk_usage_core,
    dependencies: [gtk, libm],
  ),
)

# The files of a server with no help from the system: part of SSH Places
# on Windows. Elsewhere GVfs or sshfs do it, and this is only tried.
libssh2 = dependency('libssh2', version: '>= 1.11', required: on_windows)
if libssh2.found()
  sftp_core = static_library('sftp-core',
    'sftp/sftp-core.c', 'sftp/known-hosts.c', 'plugin-i18n.c',
    include_directories: public_inc,
    dependencies: [gtk, libssh2],
    pic: true,
  )
  test_sftp = executable('test-sftp', '..' / 'tests' / 'test-sftp.c',
    include_directories: include_directories('sftp'),
    link_with: sftp_core,
    dependencies: [core_dep, libssh2],
  )
  ssh_builtin_sources = files('ssh-places/ssh-places.c',
                              'ssh-places/ssh-places-core.c')
  if on_windows
    ssh_builtin_plugin = shared_module('ssh-places', ssh_builtin_sources,
      include_directories: public_inc,
      c_args: '-DSSH_BUILTIN',
      link_with: sftp_core,
      dependencies: [gtk, libssh2],
      name_prefix: '',
      install: true,
      install_dir: plugin_dir,
    )
    test('sftp', test_sftp)
  else
    test('sftp', find_program('..' / 'tests' / 'sftp.sh'), args: test_sftp)
  endif
endif

if not on_windows
# Symbolic links to the selected items, in the other panel.
links_core = static_library('links-core',
  'links/links-core.c', 'plugin-i18n.c',
  dependencies: gtk,
  pic: true,
)
links_plugin = shared_module('links',
  'links/links.c',
  include_directories: public_inc,
  link_with: links_core,
  dependencies: gtk,
  name_prefix: '',
  install: true,
  install_dir: plugin_dir,
)
test('links',
  executable('test-links', '..' / 'tests' / 'test-links.c',
    include_directories: include_directories('links'),
    link_with: links_core,
    dependencies: gtk,
  ),
)
unix_plugins += links_plugin

# Saved SSH folders, with sshfs where the GIO SFTP backend is missing.
ssh_places_core = static_library('ssh-places-core',
  'ssh-places/ssh-places-core.c', 'ssh-places/ssh-places-sshfs.c',
  'plugin-i18n.c',
  dependencies: gtk,
  pic: true,
)
ssh_places_plugin = shared_module('ssh-places',
  'ssh-places/ssh-places.c',
  include_directories: public_inc,
  link_with: ssh_places_core,
  dependencies: gtk,
  name_prefix: '',
  install: true,
  install_dir: plugin_dir,
)
test('ssh-places',
  executable('test-ssh-places', '..' / 'tests' / 'test-ssh-places.c',
    include_directories: include_directories('ssh-places'),
    link_with: ssh_places_core,
    dependencies: gtk,
  ),
)
test('ssh-places-dialog', find_program('..' / 'tests' / 'ssh-places.sh'),
  args: executable('test-ssh-places-dialog', '..' / 'tests' / 'test-ssh-places-dialog.c',
    dependencies: core_dep,
  ),
  env: ['MC_TEST_SSH_PLUGIN=' + meson.current_build_dir() / 'ssh-places.so'],
  depends: ssh_places_plugin,
  timeout: 60,
  suite: 'window',
)
unix_plugins += ssh_places_plugin

# The state of the files in a git repository: it runs git, where there is one.
git_status_core = static_library('git-status-core',
  'git-status/git-status-core.c', 'plugin-i18n.c',
  include_directories: public_inc,
  dependencies: gtk,
  pic: true,
)
git_status_plugin = shared_module('git-status',
  'git-status/git-status.c',
  include_directories: public_inc,
  link_with: git_status_core,
  dependencies: gtk,
  name_prefix: '',
  install: true,
  install_dir: plugin_dir,
)
test('git-status',
  executable('test-git-status', '..' / 'tests' / 'test-git-status.c',
    include_directories: [public_inc, include_directories('git-status')],
    link_with: git_status_core,
    dependencies: gtk,
  ),
)
unix_plugins += git_status_plugin
endif
