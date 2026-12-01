project(
  'plainroot-render',
  'cpp', 'c',
  version: '0.16.4',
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
fribidi_dep = dependency('fribidi', version: '>= 1.0.0')
icu_dep = dependency('icu-i18n', version: '>= 60.0')
icu_uc_dep = dependency('icu-uc', version: '>= 60.0')

render_library = library(
  'plainroot-render',
  'src/render.cpp',
  'src/text.cpp',
  'src/text_layout.cpp',
  'src/text_layout_bidi_source.cpp',
  'src/text_layout_bidi_context_api.cpp',
  'src/text_layout_ascii_summary.cpp',
  'src/text_layout_uniform_summary.cpp',
  'src/text_caret.cpp',
  'src/text_paragraph.cpp',
  'src/text_visual_window_api.cpp',
  'src/text_visual_paragraph_api.cpp',
  'src/text_visual_paragraph_layout_api.cpp',
  'src/text_visual_paragraph_complete_range.cpp',
  'src/text_window_analysis.cpp',
  'src/text_window_shaping.cpp',
  'src/text_window_progressive_candidate.cpp',
  'src/text_window_progressive_prototype.cpp',
  'src/text_window_progressive_bidi_icu.cpp',
  'src/text_window_progressive_analysis.cpp',
  'src/text_window_progressive_index.cpp',
  'src/text_window_progressive_run_window.cpp',
  'src/text_window_progressive_runs.cpp',
  'src/text_window_visual_analysis.cpp',
  'src/text_window_visual_prototype.cpp',
  'src/text_bidi_explicit_state.cpp',
  'src/text_bidi_source.cpp',
  'src/text_bidi_implicit_levels.cpp',
  'src/text_bidi_weak_state.cpp',
  'src/text_bidi_neutral_state.cpp',
  'src/text_bidi_n0.cpp',
  'src/text_bidi_n0_source_index.cpp',
  'src/text_bidi_n0_source_query.cpp',
  'src/text_bidi_weak_window.cpp',
  'src/text_bidi_weak_source.cpp',
  'src/text_bidi_weak_source_scan.cpp',
  'src/text_bidi_weak_source_index.cpp',
  'src/text_bidi_source_order.cpp',
  'src/text_bidi_source_full_fallback.cpp',
  'src/text_bidi_source_edges.cpp',
  'src/text_bidi_source_visual_order.cpp',
  'src/text_bidi_source_api.cpp',
  dependencies: [harfbuzz_dep, fribidi_dep, icu_dep, icu_uc_dep],
  include_directories: include_directories('include', 'src'),
  cpp_args: ['-DPLAINROOT_RENDER_BUILD', '-fvisibility-inlines-hidden'],
  version: meson.project_version(),
  soversion: '0',
  gnu_symbol_visibility: 'hidden',
  install: true,
)

install_headers('include/plainroot/render/render.h',
  'include/plainroot/render/commands.hpp',
  'include/plainroot/render/canvas.hpp',
  'include/plainroot/render/text.h',
  'include/plainroot/render/text_bidi_source_prototype.h',
  subdir: 'plainroot/render')

pkg = import('pkgconfig')
pkg.generate(
  render_library,
  name: 'plainroot-render',
  description: 'Platform independent render command API for PlainrootDE',
  version: meson.project_version(),
  subdirs: '.',
)

shape_command_tests = executable(
  'plainroot-render-shape-command-tests',
  'tests/shape_commands_test.cpp',
  dependencies: declare_dependency(link_with: render_library,
                                   include_directories: include_directories('include')),
  build_by_default: get_option('build_tests'),
)
test('render shape command validation', shape_command_tests)

path_command_tests = executable(
  'plainroot-render-path-command-tests',
  'tests/path_commands_test.cpp',
  dependencies: declare_dependency(link_with: render_library,
                                   include_directories: include_directories('include')),
  build_by_default: get_option('build_tests'),
)
test('render path command validation and ownership', path_command_tests)

transform_command_tests = executable(
  'plainroot-render-transform-command-tests',
  'tests/transform_commands_test.cpp',
  dependencies: declare_dependency(link_with: render_library,
                                   include_directories: include_directories('include')),
  build_by_default: get_option('build_tests'),
)
test('render affine transform command scopes', transform_command_tests)

canvas_tests = executable(
  'plainroot-render-canvas-tests',
  'tests/canvas_test.cpp',
  dependencies: declare_dependency(
    link_with: render_library,
    include_directories: include_directories('include'),
  ),
  build_by_default: get_option('build_tests'),
)
test('native C++ Canvas command recording, clipping, and scopes', canvas_tests)

text_bidi_tests = executable(
  'plainroot-render-text-bidi-tests',
  'tests/text_bidi_test.cpp',
  dependencies: declare_dependency(
    link_with: render_library,
    include_directories: include_directories('include'),
  ),
  build_by_default: get_option('build_tests'),
)
test('render Arabic shaping and mixed RTL text placement', text_bidi_tests)

font_fallback_tests = executable(
  'plainroot-render-text-font-fallback-tests',
  'tests/text_font_fallback_test.cpp',
  link_with: render_library,
  include_directories: include_directories('include'),
  build_by_default: get_option('build_tests'),
)
test('render grapheme-safe mixed-coverage font fallback', font_fallback_tests,
  args: files('tests/fonts/Primary.ttf', 'tests/fonts/Secondary.ttf'))

text_caret_tests = executable(
  'plainroot-render-text-caret-tests',
  'tests/text_caret_test.cpp',
  dependencies: declare_dependency(
    link_with: render_library,
    include_directories: include_directories('include'),
  ),
  build_by_default: get_option('build_tests'),
)
test('render grapheme caret stops and bidi affinity', text_caret_tests)

text_ascii_summary_tests = executable(
  'plainroot-render-text-ascii-summary-tests',
  'tests/text_ascii_summary_test.cpp',
  dependencies: declare_dependency(
    link_with: render_library,
    include_directories: include_directories('include'),
  ),
  build_by_default: get_option('build_tests'),
)
test('render cached ASCII paragraph summary windows', text_ascii_summary_tests)

text_uniform_summary_tests = executable(
  'plainroot-render-text-uniform-summary-tests',
  'tests/text_uniform_summary_test.cpp',
  dependencies: declare_dependency(
    link_with: render_library,
    include_directories: include_directories('include'),
  ),
  build_by_default: get_option('build_tests'),
)
test('render cached uniform Unicode paragraph summary windows',
     text_uniform_summary_tests)

text_uniform_bidi_context_tests = executable(
  'plainroot-render-text-uniform-bidi-context-tests',
  'tests/text_uniform_bidi_context_test.cpp',
  dependencies: declare_dependency(
    link_with: render_library,
    include_directories: include_directories('include'),
  ),
  build_by_default: get_option('build_tests'),
)
test('render uniform-summary windows with bidi context',
     text_uniform_bidi_context_tests)

text_visual_window_tests = executable(
  'plainroot-render-text-visual-window-tests',
  'tests/text_visual_window_test.cpp',
  dependencies: declare_dependency(
    link_with: render_library,
    include_directories: include_directories('include'),
  ),
  build_by_default: get_option('build_tests'),
)
test('render bounded bidi-aware visual windows', text_visual_window_tests)

text_visual_window_long_paragraph_tests = executable(
  'plainroot-render-text-visual-window-long-paragraph-tests',
  'tests/text_visual_window_long_paragraph_test.cpp',
  dependencies: declare_dependency(
    link_with: render_library,
    include_directories: include_directories('include'),
  ),
  build_by_default: get_option('build_tests'),
)
test('render bounded windows in long mixed-script paragraphs',
     text_visual_window_long_paragraph_tests)

text_visual_window_weak_neutral_tests = executable(
  'plainroot-render-text-visual-window-weak-neutral-tests',
  'tests/text_visual_window_weak_neutral_test.cpp',
  dependencies: declare_dependency(
    link_with: render_library,
    include_directories: include_directories('include'),
  ),
  build_by_default: get_option('build_tests'),
)
test('render weak and neutral context beyond the complete-paragraph bound',
     text_visual_window_weak_neutral_tests,
     timeout: 120)

text_visual_paragraph_range_layout_tests = executable(
  'plainroot-render-text-paragraph-range-layout-tests',
  'tests/text_visual_paragraph_range_layout_test.cpp',
  dependencies: declare_dependency(
    link_with: render_library,
    include_directories: include_directories('include'),
  ),
  build_by_default: get_option('build_tests'),
)
test('render bounded visual paragraph range layout positions',
     text_visual_paragraph_range_layout_tests,
     timeout: 120)

text_visual_paragraph_cancel_tests = executable(
  'plainroot-render-text-visual-paragraph-cancel-tests',
  'tests/text_visual_paragraph_cancel_test.cpp',
  dependencies: declare_dependency(
    link_with: render_library,
    include_directories: include_directories('include'),
  ),
  build_by_default: get_option('build_tests'),
)
test('render cancellable visual paragraph analysis',
     text_visual_paragraph_cancel_tests)

text_bidi_explicit_window_tests = executable(
  'plainroot-render-text-bidi-explicit-window-tests',
  'src/text_bidi_explicit_state.cpp',
  'src/text_bidi_explicit_window.cpp',
  'src/text_bidi_implicit_levels.cpp',
  'src/text_bidi_weak_state.cpp',
  'src/text_bidi_neutral_state.cpp',
  'src/text_bidi_n0.cpp',
  'src/text_bidi_weak_window.cpp',
  'tests/text_bidi_explicit_window_test.cpp',
  dependencies: declare_dependency(
    include_directories: include_directories('include', 'src'),
    dependencies: [icu_dep, icu_uc_dep],
  ),
  build_by_default: get_option('build_tests'),
)
test('bounded explicit bidi analysis windows', text_bidi_explicit_window_tests,
     timeout: 120)

text_bidi_source_tests = executable(
  'plainroot-render-text-bidi-source-tests',
  'src/text_bidi_explicit_state.cpp',
  'src/text_bidi_source.cpp',
  'src/text_bidi_implicit_levels.cpp',
  'src/text_bidi_weak_state.cpp',
  'src/text_bidi_neutral_state.cpp',
  'src/text_bidi_n0.cpp',
  'src/text_bidi_n0_source_index.cpp',
  'src/text_bidi_n0_source_query.cpp',
  'src/text_bidi_weak_window.cpp',
  'src/text_bidi_weak_source.cpp',
  'src/text_bidi_weak_source_scan.cpp',
  'src/text_bidi_weak_source_index.cpp',
  'tests/text_bidi_source_test.cpp',
  dependencies: declare_dependency(
    include_directories: include_directories('include', 'src'),
    dependencies: [icu_dep, icu_uc_dep],
  ),
  build_by_default: get_option('build_tests'),
)
test('file-backed bounded bidi analysis source', text_bidi_source_tests,
     timeout: 120)

text_bidi_source_api_tests = executable(
  'plainroot-render-text-bidi-source-api-tests',
  'tests/text_bidi_source_api_test.c',
  dependencies: declare_dependency(
    link_with: render_library,
    include_directories: include_directories('include'),
  ),
  build_by_default: get_option('build_tests'),
)
test('C ABI for bounded file-backed bidi analysis', text_bidi_source_api_tests,
     timeout: 120)

text_bidi_source_visual_order_tests = executable(
  'plainroot-render-text-bidi-source-visual-order-tests',
  'tests/text_bidi_source_visual_order_test.cpp',
  dependencies: declare_dependency(
    link_with: render_library,
    include_directories: include_directories('include'),
  ),
  build_by_default: get_option('build_tests'),
)
test('source-backed global bidi visual ordering',
     text_bidi_source_visual_order_tests, timeout: 120)

text_bidi_source_layout_tests = executable(
  'plainroot-render-text-bidi-source-layout-tests',
  'tests/text_bidi_source_layout_test.cpp',
  dependencies: declare_dependency(
    link_with: render_library,
    include_directories: include_directories('include'),
  ),
  build_by_default: get_option('build_tests'),
)
test('shape bounded source-backed bidi windows', text_bidi_source_layout_tests,
     timeout: 120)

if get_option('build_text_benchmark')
  executable(
    'plainroot-render-text-benchmark',
    'benchmarks/text_layout_benchmark.cpp',
    dependencies: declare_dependency(
      link_with: render_library,
      include_directories: include_directories('include'),
    ),
    install: false,
  )
  executable(
    'plainroot-render-text-window-benchmark',
    'benchmarks/text_window_benchmark.cpp',
    dependencies: declare_dependency(
      link_with: render_library,
      include_directories: include_directories('include'),
    ),
    install: false,
  )
  executable(
    'plainroot-render-text-window-compare-benchmark',
    'benchmarks/text_window_compare_benchmark.cpp',
    'benchmarks/text_window_compare_support.cpp',
    'benchmarks/text_window_prototype.cpp',
    'src/text_window_analysis.cpp',
    'src/text_window_shaping.cpp',
    'src/text_window_progressive_candidate.cpp',
    'src/text_window_progressive_prototype.cpp',
    'src/text_window_progressive_bidi_icu.cpp',
    'src/text_window_progressive_analysis.cpp',
    'src/text_window_progressive_index.cpp',
    'src/text_window_progressive_runs.cpp',
    'src/text_window_progressive_run_window.cpp',
    'src/text_window_visual_analysis.cpp',
    'benchmarks/text_window_visual_compare.cpp',
    'src/text_window_visual_prototype.cpp',
    dependencies: declare_dependency(
      link_with: render_library,
      dependencies: [harfbuzz_dep, fribidi_dep, icu_dep, icu_uc_dep],
      include_directories: include_directories('include', 'src', 'benchmarks'),
    ),
    install: false,
  )
  executable(
    'plainroot-render-text-window-budget-benchmark',
    'benchmarks/text_window_progressive_budget_benchmark.cpp',
    'benchmarks/text_window_compare_support.cpp',
    'benchmarks/text_window_prototype.cpp',
    'src/text_window_analysis.cpp',
    'src/text_window_shaping.cpp',
    'src/text_window_progressive_candidate.cpp',
    'src/text_window_progressive_prototype.cpp',
    'src/text_window_progressive_bidi_icu.cpp',
    'src/text_window_progressive_analysis.cpp',
    'src/text_window_progressive_index.cpp',
    'src/text_window_progressive_runs.cpp',
    'src/text_window_progressive_run_window.cpp',
    'src/text_window_visual_analysis.cpp',
    'src/text_window_visual_prototype.cpp',
    dependencies: declare_dependency(
      link_with: render_library,
      dependencies: [harfbuzz_dep, fribidi_dep, icu_dep, icu_uc_dep],
      include_directories: include_directories('include', 'src', 'benchmarks'),
    ),
    install: false,
  )
  executable(
    'plainroot-render-text-window-bounded-line-benchmark',
    'benchmarks/text_window_bounded_line_benchmark.cpp',
    'benchmarks/text_window_compare_support.cpp',
    'benchmarks/text_window_prototype.cpp',
    'src/text_window_analysis.cpp',
    'src/text_window_shaping.cpp',
    'benchmarks/text_window_progressive_ascii.cpp',
    'src/text_window_progressive_candidate.cpp',
    'src/text_window_progressive_runs.cpp',
    'src/text_window_progressive_run_window.cpp',
    'src/text_window_visual_analysis.cpp',
    'src/text_window_visual_prototype.cpp',
    dependencies: declare_dependency(
      link_with: render_library,
      dependencies: [harfbuzz_dep, fribidi_dep, icu_dep, icu_uc_dep],
      include_directories: include_directories('include', 'src', 'benchmarks'),
    ),
    install: false,
  )
  executable(
    'plainroot-render-text-visual-paragraph-cancel-benchmark',
    'benchmarks/text_visual_paragraph_cancel_benchmark.cpp',
    dependencies: declare_dependency(
      link_with: render_library,
      dependencies: [dependency('threads')],
      include_directories: include_directories('include'),
    ),
    install: false,
  )
  executable(
    'plainroot-render-text-visual-paragraph-memory-benchmark',
    'benchmarks/text_visual_paragraph_memory_benchmark.cpp',
    dependencies: declare_dependency(
      link_with: render_library,
      include_directories: include_directories('include'),
    ),
    install: false,
  )
endif
