# Libraries that must be refused when loaded as plugins.
broken_plugins = []
foreach name : ['bad-version', 'failing-init', 'not-a-plugin']
  broken_plugins += shared_module(name, name + '.c',
    include_directories: public_inc,
    dependencies: gtk,
    name_prefix: '',
  )
endforeach
