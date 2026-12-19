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
