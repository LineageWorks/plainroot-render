project(
  'lattice-render',
  'cpp',
  version: '0.1.0',
  meson_version: '>= 1.3.0',
  default_options: [
    'warning_level=3',
    'cpp_std=c++23',
    'default_library=shared',
  ],
)

render_library = library(
  'lattice-render',
  'src/render.cpp',
  include_directories: include_directories('include'),
  cpp_args: ['-DLATTICE_RENDER_BUILD', '-fvisibility-inlines-hidden'],
  version: meson.project_version(),
  soversion: '0',
  gnu_symbol_visibility: 'hidden',
  install: true,
)

install_headers('include/lattice/render/render.h',
  subdir: 'lattice/render')

pkg = import('pkgconfig')
pkg.generate(
  render_library,
  name: 'lattice-render',
  description: 'Platform independent render command API for LatticeDesktop',
  version: meson.project_version(),
  subdirs: '.',
)
