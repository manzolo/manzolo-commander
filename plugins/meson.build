# Each plugin is a shared library named after itself, without the "lib".
example_plugin = shared_module('example', 'example/example.c',
  include_directories: public_inc,
  dependencies: gtk,
  name_prefix: '',
  install: true,
  install_dir: plugin_dir,
)

# The PDF preview, only where Poppler is there to build it against.
poppler = dependency('poppler-glib', required: false)
if poppler.found()
  pdf_preview_plugin = shared_module('pdf-preview',
    'pdf-preview/pdf-preview.c',
    include_directories: public_inc,
    dependencies: [gtk, poppler],
    name_prefix: '',
    install: true,
    install_dir: plugin_dir,
  )
endif

# Compress…: zip and tar.gz through libarchive, where it is there.
libarchive = dependency('libarchive', required: false)
if libarchive.found()
  compress_core = static_library('compress-core',
    'compress/compress-core.c',
    dependencies: [gtk, libarchive],
    pic: true,
  )
  compress_plugin = shared_module('compress',
    'compress/compress.c',
    include_directories: public_inc,
    link_with: compress_core,
    dependencies: [gtk, libarchive],
    name_prefix: '',
    install: true,
    install_dir: plugin_dir,
  )
  # The archives it makes, read back: no display needed.
  test('compress',
    executable('test-compress', '..' / 'tests' / 'test-compress.c',
      include_directories: include_directories('.'),
      link_with: compress_core,
      dependencies: [gtk, libarchive],
    ),
  )
endif
