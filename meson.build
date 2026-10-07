project(
  'lattice-render',
  'cpp',
  version: '0.3.0',
  license: 'LGPL-3.0-or-later',
  license_files: ['LICENSE', 'COPYING'],
  meson_version: '>= 1.3.0',
  default_options: [
    'warning_level=3',
    'cpp_std=c++23',
    'default_library=shared',
  ],
)

harfbuzz_dep = dependency('harfbuzz', version: '>= 2.8.2')

render_library = library(
  'lattice-render',
  'src/render.cpp',
  'src/text.cpp',
  'src/text_layout.cpp',
  'src/text_paragraph.cpp',
  dependencies: harfbuzz_dep,
  include_directories: include_directories('include'),
  cpp_args: ['-DLATTICE_RENDER_BUILD', '-fvisibility-inlines-hidden'],
  version: meson.project_version(),
  soversion: '0',
  gnu_symbol_visibility: 'hidden',
  install: true,
)

install_headers('include/lattice/render/render.h',
  'include/lattice/render/text.h',
  subdir: 'lattice/render')

pkg = import('pkgconfig')
pkg.generate(
  render_library,
  name: 'lattice-render',
  description: 'Platform independent render command API for LatticeDesktop',
  version: meson.project_version(),
  subdirs: '.',
)

polygon_tests = executable(
  'lattice-render-polygon-tests',
  'tests/polygon_test.cpp',
  dependencies: declare_dependency(link_with: render_library,
                                   include_directories: include_directories('include')),
)
test('convex polygon command validation', polygon_tests)
