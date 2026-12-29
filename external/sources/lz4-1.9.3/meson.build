project('lz4', 'c')

lz4_include = include_directories('.')

lz4_lib = static_library('lz4',
  'lz4.c',
  'lz4hc.c',
  include_directories: lz4_include,
  c_args: ['-O2'])

lz4_dep = declare_dependency(link_with: lz4_lib, include_directories: lz4_include)

meson.override_dependency('lz4', lz4_dep)
