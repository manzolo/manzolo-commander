# Each plugin is a shared library named after itself, without the "lib".
example_plugin = shared_module('example', 'example/example.c',
  include_directories: public_inc,
  dependencies: gtk,
  name_prefix: '',
  install: true,
  install_dir: plugin_dir,
)
