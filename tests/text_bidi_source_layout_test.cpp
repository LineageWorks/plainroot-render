#include <plainroot/render/text_bidi_source_prototype.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace {

struct ContextDeleter {
  void operator()(plainroot_render_text_context* value) const {
    plainroot_render_text_context_destroy(value);
  }
};
struct AnalysisDeleter {
  void operator()(plainroot_render_text_bidi_source_analysis_v1* value) const {
    plainroot_render_text_bidi_source_analysis_destroy_v1(value);
  }
};
struct WindowDeleter {
  void operator()(plainroot_render_text_bidi_source_window_v1* value) const {
    plainroot_render_text_bidi_source_window_destroy_v1(value);
  }
};
struct LayoutDeleter {
  void operator()(plainroot_render_text_layout* value) const {
    plainroot_render_text_layout_destroy(value);
  }
};

using Context = std::unique_ptr<plainroot_render_text_context, ContextDeleter>;
using Analysis = std::unique_ptr<plainroot_render_text_bidi_source_analysis_v1,
                                 AnalysisDeleter>;
using Window =
    std::unique_ptr<plainroot_render_text_bidi_source_window_v1, WindowDeleter>;
using Layout = std::unique_ptr<plainroot_render_text_layout, LayoutDeleter>;

int failures = 0;

void check(bool condition, const char *description) {
  if (condition)
    return;
  std::cerr << "FAIL: " << description << '\n';
  ++failures;
}

std::vector<char> load_font() {
  std::vector<std::string> paths;
  if (const char *configured = std::getenv("PLAINROOT_RENDER_TEST_FONT"))
    paths.emplace_back(configured);
  paths.insert(paths.end(),
               {
                   "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                   "/usr/share/fonts/TTF/DejaVuSans.ttf",
                   "/usr/local/share/fonts/DejaVuSans.ttf",
               });
  for (const auto &path : paths) {
    std::ifstream input(path, std::ios::binary);
    if (!input)
      continue;
    std::vector<char> bytes{std::istreambuf_iterator<char>(input),
                            std::istreambuf_iterator<char>()};
    if (!bytes.empty())
      return bytes;
  }
  return {};
}

struct Source {
  std::string_view text;
  std::size_t max_read = 7;
  std::uint64_t identity = 19;
  std::uint64_t revision = 4;
  std::uint64_t bytes_read_total = 0;
};

std::uint32_t read_at(void* user_data, std::uint64_t identity,
                      std::uint64_t revision, std::uint64_t offset,
                      char* destination, std::size_t requested,
                      std::size_t* bytes_read) {
  auto* source = static_cast<Source*>(user_data);
  if (bytes_read == nullptr) return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_ERROR;
  *bytes_read = 0;
  if (source == nullptr || destination == nullptr ||
      identity != source->identity || revision != source->revision ||
      offset >= source->text.size())
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_ERROR;
  const auto amount = std::min({requested, source->max_read,
                                source->text.size() -
                                    static_cast<std::size_t>(offset)});
  std::memcpy(destination, source->text.data() + offset, amount);
  *bytes_read = amount;
  source->bytes_read_total += amount;
  return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_OK;
}

std::vector<char> load_source_font() { return load_font(); }

std::vector<plainroot_render_text_bidi_source_visual_run_v1> get_runs(
    const plainroot_render_text_bidi_source_window_v1* window) {
  const std::size_t count =
      plainroot_render_text_bidi_source_window_visual_run_count_v1(window);
  std::vector<plainroot_render_text_bidi_source_visual_run_v1> runs(count);
  for (std::size_t index = 0; index < count; ++index) {
    runs[index].struct_size = sizeof(runs[index]);
    check(plainroot_render_text_bidi_source_window_get_visual_run_v1(
              window, index, &runs[index]) != 0,
          "reads source visual run");
  }
  return runs;
}

std::vector<std::tuple<std::uint32_t, std::uint32_t, float>> get_carets(
    const plainroot_render_text_layout* layout) {
  std::vector<std::tuple<std::uint32_t, std::uint32_t, float>> carets;
  const auto count = plainroot_render_text_layout_caret_stop_count_v1(layout);
  carets.reserve(count);
  for (std::size_t index = 0; index < count; ++index) {
    plainroot_render_text_caret_stop_v1 caret{};
    caret.struct_size = sizeof(caret);
    check(plainroot_render_text_layout_caret_stop_v1(layout, index, &caret) != 0,
          "reads composed caret stop");
    carets.emplace_back(caret.utf8_offset, caret.affinity, caret.x);
  }
  return carets;
}

plainroot_render_text_bidi_source_analysis_v1* make_analysis(Source* source) {
  plainroot_render_text_bidi_source_options_v1 options{};
  options.struct_size = sizeof(options);
  options.source.struct_size = sizeof(options.source);
  options.source.user_data = source;
  options.source.read_at = read_at;
  options.source.byte_length = source->text.size();
  options.source.identity = source->identity;
  options.source.revision = source->revision;
  options.paragraph_direction = PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO;
  return plainroot_render_text_bidi_source_analysis_create_v1(&options);
}

void check_full_fallback_source_layout(plainroot_render_text_context *context,
                                       const std::string &paragraph,
                                       const char *description,
                                       std::size_t minimum_visual_run_count = 0) {
  Source source{paragraph};
  Analysis analysis(make_analysis(&source));
  check(analysis != nullptr, "creates bounded full-fallback analysis");
  if (!analysis)
    return;

  plainroot_render_text_bidi_source_metrics_v1 analysis_metrics{};
  analysis_metrics.struct_size = sizeof(analysis_metrics);
  check(plainroot_render_text_bidi_source_analysis_get_metrics_v1(
            analysis.get(), &analysis_metrics) != 0 &&
            analysis_metrics.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK &&
            analysis_metrics.n0_status ==
                PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_COMPLETE &&
            analysis_metrics.source_bytes_scanned >= paragraph.size() &&
            analysis_metrics.source_bytes_read == source.bytes_read_total &&
            analysis_metrics.source_bytes_read > paragraph.size(),
        description);
  if (analysis_metrics.status != PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK)
    return;

  Window window(plainroot_render_text_bidi_source_analysis_resolve_window_v1(
      analysis.get(), source.identity, source.revision, 0, paragraph.size()));
  check(window != nullptr, "resolves full-fallback source window");
  if (!window)
    return;
  auto runs = get_runs(window.get());
  check(!runs.empty(), "full fallback returns visual directional runs");
  if (minimum_visual_run_count != 0)
    check(runs.size() >= minimum_visual_run_count,
          "full fallback preserves the requested directional run count");

  auto ordered_ranges = runs;
  std::sort(ordered_ranges.begin(), ordered_ranges.end(),
            [](const auto &left, const auto &right) {
              return left.byte_start < right.byte_start;
            });
  std::uint64_t covered = 0;
  for (const auto &run : ordered_ranges) {
    check(run.byte_start == covered && run.byte_end > run.byte_start,
          "fallback visual runs cover the logical source without gaps");
    covered = run.byte_end;
  }
  check(covered == paragraph.size(),
        "fallback visual runs cover formatting controls and all source bytes");

  constexpr std::uint32_t partial_start = 5;
  const auto partial_length = static_cast<std::uint32_t>(paragraph.size() - 10);
  Window partial_window(
      plainroot_render_text_bidi_source_analysis_resolve_window_v1(
          analysis.get(), source.identity, source.revision, partial_start,
          partial_length));
  check(partial_window != nullptr,
        "resolves an interior fallback window using paragraph context");
  if (!partial_window)
    return;
  auto partial_runs = get_runs(partial_window.get());
  auto partial_logical_ranges = partial_runs;
  std::sort(partial_logical_ranges.begin(), partial_logical_ranges.end(),
            [](const auto &left, const auto &right) {
              return left.byte_start < right.byte_start;
            });
  std::uint64_t partial_covered = partial_start;
  for (const auto &run : partial_logical_ranges) {
    check(run.byte_start == partial_covered && run.byte_end > run.byte_start,
          "interior fallback runs cover the requested source bytes");
    partial_covered = run.byte_end;
  }
  check(partial_covered == partial_start + partial_length,
        "interior fallback runs end at the requested source boundary");

  plainroot_render_text_bidi_source_layout_options_v1 source_options{};
  source_options.struct_size = sizeof(source_options);
  source_options.base.struct_size = sizeof(source_options.base);
  source_options.base.base.struct_size = sizeof(source_options.base.base);
  source_options.base.base.utf8 = paragraph.data();
  source_options.base.base.utf8_length =
      static_cast<std::uint32_t>(paragraph.size());
  source_options.base.base.font_size = 24.0F;
  source_options.base.base.direction = PLAINROOT_RENDER_TEXT_LTR;
  source_options.base.base.language = "ar";
  source_options.base.font_weight = 400.0F;
  source_options.source_window_byte_offset = 0;
  source_options.visual_runs = runs.data();
  source_options.visual_run_count = runs.size();
  source_options.shaping_context_utf8 = paragraph.data();
  source_options.shaping_context_utf8_length =
      static_cast<std::uint32_t>(paragraph.size());
  source_options.output_budget_bytes = 2 * 1024 * 1024;
  Layout composed(plainroot_render_text_layout_create_bidi_source_window_v1(
      context, &source_options));
  check(composed != nullptr,
        "shapes the full-fallback visual runs through the source layout API");
  if (!composed)
    return;

  auto reference_options = source_options.base;
  Layout reference(
      plainroot_render_text_layout_create_v2(context, &reference_options));
  check(reference != nullptr, "creates a full-paragraph layout reference");
  if (!reference)
    return;

  plainroot_render_text_metrics_v1 composed_metrics{};
  composed_metrics.struct_size = sizeof(composed_metrics);
  plainroot_render_text_metrics_v1 reference_metrics{};
  reference_metrics.struct_size = sizeof(reference_metrics);
  check(plainroot_render_text_layout_metrics_v1(composed.get(),
                                                &composed_metrics) != 0 &&
            plainroot_render_text_layout_metrics_v1(reference.get(),
                                                    &reference_metrics) != 0,
        "queries full-fallback and reference layout metrics");
  check(std::abs(composed_metrics.advance_x - reference_metrics.advance_x) <
            0.05F,
        "full-fallback source layout preserves paragraph advance");

  const auto composed_carets = get_carets(composed.get());
  const auto reference_carets = get_carets(reference.get());
  check(composed_carets.size() == reference_carets.size(),
        "full-fallback source layout preserves the caret count");
  if (composed_carets.size() == reference_carets.size()) {
    for (std::size_t index = 0; index < composed_carets.size(); ++index) {
      const bool equal = std::get<0>(composed_carets[index]) ==
                             std::get<0>(reference_carets[index]) &&
                         std::get<1>(composed_carets[index]) ==
                             std::get<1>(reference_carets[index]) &&
                         std::abs(std::get<2>(composed_carets[index]) -
                                  std::get<2>(reference_carets[index])) < 0.05F;
      if (!equal) {
        std::cerr << "FAIL: " << description << " caret=" << index
                  << " composed=(" << std::get<0>(composed_carets[index]) << ','
                  << std::get<1>(composed_carets[index]) << ','
                  << std::get<2>(composed_carets[index]) << ") reference=("
                  << std::get<0>(reference_carets[index]) << ','
                  << std::get<1>(reference_carets[index]) << ','
                  << std::get<2>(reference_carets[index]) << ")\n";
        ++failures;
      }
    }
  }
}

} // namespace

int main() {
  const auto font = load_source_font();
  check(!font.empty(), "loads a font with Arabic, Hebrew, and Latin coverage");
  if (font.empty()) return 1;

  plainroot_render_text_context_options_v1 context_options{};
  context_options.struct_size = sizeof(context_options);
  context_options.font_data = font.data();
  context_options.font_data_size = font.size();
  Context context(plainroot_render_text_context_create_v1(&context_options));
  check(context != nullptr, "creates the text context");
  if (!context) return 1;

  const auto check_streaming_clipped_edge =
      [&](std::string paragraph, std::uint64_t window_offset,
          bool preceding_edge) {
        Source edge_source{paragraph};
        edge_source.max_read = 64 * 1024;
        Analysis edge_analysis(make_analysis(&edge_source));
        check(edge_analysis != nullptr,
              "creates a large source-backed bidi analysis");
        if (!edge_analysis) return;

        constexpr std::uint32_t visible_length = 3;
        Window edge_window(
            plainroot_render_text_bidi_source_analysis_resolve_window_v1(
                edge_analysis.get(), edge_source.identity,
                edge_source.revision, window_offset, visible_length));
        check(edge_window != nullptr, "resolves a clipped streaming window");
        if (!edge_window) return;
        const auto edge_runs = get_runs(edge_window.get());
        check(!edge_runs.empty(), "clipped streaming window has visual runs");
        if (edge_runs.empty()) return;

        plainroot_render_text_bidi_source_window_edges_v1 edges{};
        edges.struct_size = sizeof(edges);
        check(plainroot_render_text_bidi_source_analysis_resolve_window_edges_v1(
                  edge_analysis.get(), edge_source.identity,
                  edge_source.revision, window_offset, visible_length,
                  &edges) != 0 &&
                  edges.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK,
              "resolves adjacent levels for a streaming source window");
        check(edges.source_bytes_scanned <= 2 * 64 * 1024 + 8 &&
                  edges.source_bytes_read <= 2 * 64 * 1024 + 64,
              "keeps adjacent-level rescans within two bidi checkpoints");
        const auto& edge_run = *std::min_element(
            edge_runs.begin(), edge_runs.end(),
            [&](const auto& left, const auto& right) {
              return preceding_edge ? left.byte_start < right.byte_start
                                    : left.byte_end > right.byte_end;
            });
        const std::uint32_t adjacent_level = preceding_edge
            ? edges.preceding_resolved_level
            : edges.following_resolved_level;
        check((preceding_edge ? edges.has_preceding_level
                              : edges.has_following_level) != 0 &&
                  ((adjacent_level ^ edge_run.resolved_level) & 1U) != 0,
              "streaming edge metadata reports the opposite direction");

        plainroot_render_text_bidi_source_window_metrics_v1 window_metrics{};
        window_metrics.struct_size = sizeof(window_metrics);
        check(plainroot_render_text_bidi_source_window_get_metrics_v1(
                  edge_window.get(), &window_metrics) != 0,
              "reads clipped source-window metrics");
        const char* visible_text = paragraph.data() + window_offset;
        const std::string shaping_context = preceding_edge ? "אabc" : "abcא";
        const auto direction = window_metrics.paragraph_level == 0
            ? PLAINROOT_RENDER_TEXT_LTR
            : PLAINROOT_RENDER_TEXT_RTL;
        plainroot_render_text_bidi_source_layout_options_v1 base{};
        base.struct_size = sizeof(base);
        base.base.struct_size = sizeof(base.base);
        base.base.base.struct_size = sizeof(base.base.base);
        base.base.base.utf8 = visible_text;
        base.base.base.utf8_length = visible_length;
        base.base.base.font_size = 20.0F;
        base.base.base.direction = direction;
        base.base.base.language = "en";
        base.base.font_weight = 400.0F;
        base.source_window_byte_offset = window_offset;
        base.visual_runs = edge_runs.data();
        base.visual_run_count = edge_runs.size();
        base.shaping_context_utf8 = shaping_context.data();
        base.shaping_context_utf8_length =
            static_cast<std::uint32_t>(shaping_context.size());
        base.shaping_context_item_offset =
            preceding_edge ? 2U : 0U;
        base.output_budget_bytes = 1024 * 1024;
        Layout legacy(plainroot_render_text_layout_create_bidi_source_window_v1(
            context.get(), &base));
        check(legacy != nullptr,
              "creates legacy source layout without edge metadata");
        if (!legacy) return;

        plainroot_render_text_bidi_source_layout_options_v2 extended{};
        extended.struct_size = sizeof(extended);
        extended.base = base;
        if (preceding_edge) {
          extended.has_preceding_level = edges.has_preceding_level;
          extended.preceding_resolved_level = edges.preceding_resolved_level;
        } else {
          extended.has_following_level = edges.has_following_level;
          extended.following_resolved_level = edges.following_resolved_level;
        }
        Layout layout(plainroot_render_text_layout_create_bidi_source_window_v2(
            context.get(), &extended));
        check(layout != nullptr,
              "creates source layout with adjacent bidi levels");
        if (!layout) return;

        const std::uint32_t boundary_offset =
            preceding_edge ? 0 : visible_length;
        const std::uint32_t expected_affinity = preceding_edge
            ? PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING
            : PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
        const auto legacy_carets = get_carets(legacy.get());
        const auto extended_carets = get_carets(layout.get());
        const auto has_affinity = [=](const auto& carets,
                                      std::uint32_t affinity) {
          return std::any_of(
              carets.begin(), carets.end(), [&](const auto& caret) {
                return std::get<0>(caret) == boundary_offset &&
                       std::get<1>(caret) == affinity;
              });
        };
        const std::uint32_t existing_affinity = preceding_edge
            ? PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING
            : PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING;
        check(has_affinity(legacy_carets, existing_affinity) &&
                  !has_affinity(legacy_carets, expected_affinity),
              "legacy source layout has only the visible edge affinity");
        check(has_affinity(extended_carets, existing_affinity) &&
                  has_affinity(extended_carets, expected_affinity),
              "source layout preserves both affinities at a clipped bidi edge");
      };

  const std::string large_suffix(256 * 1024, 'x');
  check_streaming_clipped_edge(std::string("א") + "abc" + large_suffix, 2,
                               true);
  check_streaming_clipped_edge(std::string("abc") + "א" + large_suffix, 0,
                               false);
  const std::size_t near_checkpoint_prefix = 64 * 1024 - 512;
  check_streaming_clipped_edge(
      std::string(near_checkpoint_prefix, 'x') + "אabc" + large_suffix,
      near_checkpoint_prefix + 2, true);

  {
    /* The preceding space is neutral, but resolves LTR from both surrounding
     * Latin strong characters even though the paragraph base direction is
     * RTL. Edge lookup must retain that paragraph context instead of assigning
     * the paragraph base level to an isolated one-codepoint query. */
    const std::string contextual_paragraph =
        std::string("א a abc") + large_suffix;
    Source contextual_source{contextual_paragraph};
    contextual_source.max_read = 64 * 1024;
    Analysis contextual_analysis(make_analysis(&contextual_source));
    check(contextual_analysis != nullptr,
          "creates a large source with contextual neutral bidi edges");
    if (contextual_analysis != nullptr) {
      constexpr std::uint64_t visible_offset = 5;
      constexpr std::uint32_t visible_length = 3;
      Window contextual_window(
          plainroot_render_text_bidi_source_analysis_resolve_window_v1(
              contextual_analysis.get(), contextual_source.identity,
              contextual_source.revision, visible_offset, visible_length));
      check(contextual_window != nullptr,
            "resolves a window beside a contextual neutral");
      if (contextual_window != nullptr) {
        const auto contextual_runs = get_runs(contextual_window.get());
        plainroot_render_text_bidi_source_window_edges_v1 contextual_edges{};
        contextual_edges.struct_size = sizeof(contextual_edges);
        const bool resolved_edges =
            plainroot_render_text_bidi_source_analysis_resolve_window_edges_v1(
                contextual_analysis.get(), contextual_source.identity,
                contextual_source.revision, visible_offset, visible_length,
                &contextual_edges) != 0 &&
            contextual_edges.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK &&
            contextual_edges.has_preceding_level != 0;
        const auto first_run = std::min_element(
            contextual_runs.begin(), contextual_runs.end(),
            [](const auto& left, const auto& right) {
              return left.byte_start < right.byte_start;
            });
        check(!contextual_runs.empty() && resolved_edges &&
                  ((contextual_edges.preceding_resolved_level ^
                    first_run->resolved_level) &
                   1U) == 0,
              "resolves a clipped neutral from its surrounding strong context");
      }
    }
  }

  const std::string paragraph = "header (مرحبا) PlainrootDE 123 tail";
  Source source{paragraph};
  Analysis analysis(make_analysis(&source));
  check(analysis != nullptr, "creates source-backed bidi analysis");
  if (!analysis) return 1;
  plainroot_render_text_bidi_source_metrics_v1 analysis_metrics{};
  analysis_metrics.struct_size = sizeof(analysis_metrics);
  check(plainroot_render_text_bidi_source_analysis_get_metrics_v1(
            analysis.get(), &analysis_metrics) != 0 &&
            analysis_metrics.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK,
        "indexes the mixed-script paragraph");

  Window window(plainroot_render_text_bidi_source_analysis_resolve_window_v1(
      analysis.get(), source.identity, source.revision, 0, paragraph.size()));
  check(window != nullptr, "resolves the complete bounded line window");
  if (!window) return 1;
  auto runs = get_runs(window.get());
  check(runs.size() >= 3,
        "source analysis returns multiple visual-direction runs");

  plainroot_render_text_bidi_source_layout_options_v1 source_layout_options{};
  source_layout_options.struct_size = sizeof(source_layout_options);
  source_layout_options.base.struct_size = sizeof(source_layout_options.base);
  source_layout_options.base.base.struct_size =
      sizeof(source_layout_options.base.base);
  source_layout_options.base.base.utf8 = paragraph.data();
  source_layout_options.base.base.utf8_length =
      static_cast<std::uint32_t>(paragraph.size());
  source_layout_options.base.base.font_size = 24.0F;
  source_layout_options.base.base.direction = PLAINROOT_RENDER_TEXT_LTR;
  source_layout_options.base.base.language = "ar";
  source_layout_options.base.font_weight = 400.0F;
  source_layout_options.base.letter_spacing = 0.0F;
  source_layout_options.source_window_byte_offset = 0;
  source_layout_options.visual_runs = runs.data();
  source_layout_options.visual_run_count = runs.size();
  source_layout_options.shaping_context_utf8 = paragraph.data();
  source_layout_options.shaping_context_utf8_length =
      static_cast<std::uint32_t>(paragraph.size());
  source_layout_options.output_budget_bytes = 2 * 1024 * 1024;

  Layout composed(plainroot_render_text_layout_create_bidi_source_window_v1(
      context.get(), &source_layout_options));
  check(composed != nullptr,
        "shapes source-resolved visual runs into a normal text layout");
  if (!composed) return 1;

  auto reference_options = source_layout_options.base;
  reference_options.base.direction = PLAINROOT_RENDER_TEXT_LTR;
  Layout reference(plainroot_render_text_layout_create_v2(
      context.get(), &reference_options));
  check(reference != nullptr, "creates the full-paragraph reference layout");
  if (!reference) return 1;

  plainroot_render_text_metrics_v1 composed_metrics{};
  composed_metrics.struct_size = sizeof(composed_metrics);
  plainroot_render_text_metrics_v1 reference_metrics{};
  reference_metrics.struct_size = sizeof(reference_metrics);
  check(plainroot_render_text_layout_metrics_v1(composed.get(),
                                                &composed_metrics) != 0 &&
            plainroot_render_text_layout_metrics_v1(reference.get(),
                                                   &reference_metrics) != 0,
        "queries both layout metrics");
  check(std::abs(composed_metrics.advance_x - reference_metrics.advance_x) <
            0.05F,
        "composed visual runs preserve full-paragraph advance");

  const auto composed_carets = get_carets(composed.get());
  const auto reference_carets = get_carets(reference.get());
  check(composed_carets.size() == reference_carets.size(),
        "composed layout retains the full grapheme caret set");
  if (composed_carets.size() == reference_carets.size()) {
    for (std::size_t index = 0; index < composed_carets.size(); ++index) {
      check(std::get<0>(composed_carets[index]) ==
                    std::get<0>(reference_carets[index]) &&
                std::get<1>(composed_carets[index]) ==
                    std::get<1>(reference_carets[index]) &&
                std::abs(std::get<2>(composed_carets[index]) -
                         std::get<2>(reference_carets[index])) < 0.05F,
            "composed layout preserves caret offsets, affinity, and x");
    }
  }

  auto invalid_options = source_layout_options;
  invalid_options.visual_runs = runs.data() + 1;
  invalid_options.visual_run_count = runs.size() - 1;
  Layout incomplete(plainroot_render_text_layout_create_bidi_source_window_v1(
      context.get(), &invalid_options));
  check(incomplete == nullptr,
        "rejects source runs that omit bytes instead of silently shaping them");

  const auto arabic_start = paragraph.find("مرحبا");
  const auto arabic_length = std::string("مرحبا").size();
  Window arabic_window(
      plainroot_render_text_bidi_source_analysis_resolve_window_v1(
          analysis.get(), source.identity, source.revision, arabic_start,
          arabic_length));
  check(arabic_window != nullptr, "resolves a partial Arabic source window");
  if (arabic_window != nullptr) {
    auto arabic_runs = get_runs(arabic_window.get());
    auto partial_options = source_layout_options;
    partial_options.base.base.utf8 = paragraph.data() + arabic_start;
    partial_options.base.base.utf8_length =
        static_cast<std::uint32_t>(arabic_length);
    partial_options.source_window_byte_offset = arabic_start;
    partial_options.visual_runs = arabic_runs.data();
    partial_options.visual_run_count = arabic_runs.size();
    partial_options.shaping_context_item_offset =
        static_cast<std::uint32_t>(arabic_start);
    Layout partial(plainroot_render_text_layout_create_bidi_source_window_v1(
        context.get(), &partial_options));
    check(partial != nullptr,
          "shapes a partial window with paragraph bidi and shaping context");
    if (partial) {
      check(plainroot_render_text_layout_glyph_count(partial.get()) > 0 &&
                plainroot_render_text_layout_caret_stop_count_v1(
                    partial.get()) > 1,
            "partial source window exposes glyphs and local carets");
    }
  }

  const std::string stray_pdf_paragraph =
      std::string("אבג") + "\xe2\x80\xac" + " abc";
  Source stray_pdf_source{stray_pdf_paragraph};
  Analysis stray_pdf_analysis(make_analysis(&stray_pdf_source));
  check(stray_pdf_analysis != nullptr,
        "creates source analysis for an unmatched PDF control");
  if (stray_pdf_analysis != nullptr) {
    plainroot_render_text_bidi_source_metrics_v1 stray_pdf_metrics{};
    stray_pdf_metrics.struct_size = sizeof(stray_pdf_metrics);
    check(plainroot_render_text_bidi_source_analysis_get_metrics_v1(
              stray_pdf_analysis.get(), &stray_pdf_metrics) != 0 &&
              stray_pdf_metrics.status ==
                  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK,
          "analyzes a paragraph containing an unmatched PDF control");
    Window stray_pdf_window(
        plainroot_render_text_bidi_source_analysis_resolve_window_v1(
            stray_pdf_analysis.get(), stray_pdf_source.identity,
            stray_pdf_source.revision, 0, stray_pdf_paragraph.size()));
    check(stray_pdf_window != nullptr,
          "resolves the unmatched-PDF source window");
    if (stray_pdf_window != nullptr) {
      auto stray_pdf_runs = get_runs(stray_pdf_window.get());
      auto logical_runs = stray_pdf_runs;
      std::sort(logical_runs.begin(), logical_runs.end(),
                [](const auto& left, const auto& right) {
                  return left.byte_start < right.byte_start;
                });
      std::uint64_t covered = 0;
      for (const auto& run : logical_runs) {
        check(run.byte_start == covered && run.byte_end > run.byte_start,
              "source runs cover formatting-control bytes without gaps");
        covered = run.byte_end;
      }
      check(covered == stray_pdf_paragraph.size(),
            "source runs cover the complete unmatched-PDF paragraph");

      auto pdf_options = source_layout_options;
      pdf_options.base.base.utf8 = stray_pdf_paragraph.data();
      pdf_options.base.base.utf8_length =
          static_cast<std::uint32_t>(stray_pdf_paragraph.size());
      pdf_options.base.base.direction = PLAINROOT_RENDER_TEXT_RTL;
      pdf_options.visual_runs = stray_pdf_runs.data();
      pdf_options.visual_run_count = stray_pdf_runs.size();
      pdf_options.shaping_context_utf8 = stray_pdf_paragraph.data();
      pdf_options.shaping_context_utf8_length =
          static_cast<std::uint32_t>(stray_pdf_paragraph.size());
      Layout pdf_composed(
          plainroot_render_text_layout_create_bidi_source_window_v1(
              context.get(), &pdf_options));
      check(pdf_composed != nullptr,
            "shapes source-resolved runs containing an unmatched PDF");
      if (pdf_composed != nullptr) {
        auto pdf_reference_options = pdf_options.base;
        Layout pdf_reference(plainroot_render_text_layout_create_v2(
            context.get(), &pdf_reference_options));
        check(pdf_reference != nullptr,
              "creates the unmatched-PDF reference layout");
        if (pdf_reference != nullptr) {
          plainroot_render_text_metrics_v1 pdf_composed_metrics{};
          pdf_composed_metrics.struct_size = sizeof(pdf_composed_metrics);
          plainroot_render_text_metrics_v1 pdf_reference_metrics{};
          pdf_reference_metrics.struct_size = sizeof(pdf_reference_metrics);
          check(plainroot_render_text_layout_metrics_v1(
                    pdf_composed.get(), &pdf_composed_metrics) != 0 &&
                    plainroot_render_text_layout_metrics_v1(
                        pdf_reference.get(), &pdf_reference_metrics) != 0 &&
                    std::abs(pdf_composed_metrics.advance_x -
                             pdf_reference_metrics.advance_x) < 0.05F,
                "source layout preserves advance around an unmatched PDF");
          const auto pdf_composed_carets = get_carets(pdf_composed.get());
          const auto pdf_reference_carets = get_carets(pdf_reference.get());
          check(pdf_composed_carets.size() == pdf_reference_carets.size(),
                "source layout preserves carets around an unmatched PDF");
          if (pdf_composed_carets.size() == pdf_reference_carets.size()) {
            for (std::size_t index = 0; index < pdf_composed_carets.size();
                 ++index) {
              check(std::get<0>(pdf_composed_carets[index]) ==
                            std::get<0>(pdf_reference_carets[index]) &&
                        std::get<1>(pdf_composed_carets[index]) ==
                            std::get<1>(pdf_reference_carets[index]) &&
                        std::abs(std::get<2>(pdf_composed_carets[index]) -
                                 std::get<2>(pdf_reference_carets[index])) <
                            0.05F,
                    "source layout preserves caret positions around PDF");
            }
          }
        }
      }
    }
  }

  std::string large_pdf_paragraph(300 * 1024, 'a');
  large_pdf_paragraph += "\xd7\x90\xd7\x91\xd7\x92";
  const std::uint64_t large_pdf_offset = large_pdf_paragraph.size() - 4;
  large_pdf_paragraph += "\xe2\x80\xac" "tail";
  large_pdf_paragraph.append(300 * 1024, 'b');
  Source large_pdf_source{large_pdf_paragraph};
  large_pdf_source.max_read = 64 * 1024;
  Analysis large_pdf_analysis(make_analysis(&large_pdf_source));
  check(large_pdf_analysis != nullptr,
        "creates streaming analysis for a large paragraph with PDF");
  if (large_pdf_analysis != nullptr) {
    Window large_pdf_window(
        plainroot_render_text_bidi_source_analysis_resolve_window_v1(
            large_pdf_analysis.get(), large_pdf_source.identity,
            large_pdf_source.revision, large_pdf_offset, 14));
    check(large_pdf_window != nullptr,
          "resolves a window through a PDF in a large paragraph");
    if (large_pdf_window != nullptr) {
      auto large_pdf_runs = get_runs(large_pdf_window.get());
      auto logical_runs = large_pdf_runs;
      std::sort(logical_runs.begin(), logical_runs.end(),
                [](const auto& left, const auto& right) {
                  return left.byte_start < right.byte_start;
                });
      std::uint64_t covered = large_pdf_offset;
      for (const auto& run : logical_runs) {
        check(run.byte_start == covered && run.byte_end > run.byte_start,
              "large source runs retain the PDF byte without a gap");
        covered = run.byte_end;
      }
      check(covered == large_pdf_offset + 14,
            "large source runs cover the requested PDF window");
    }
  }

  check_full_fallback_source_layout(
      context.get(),
      std::string("left ") + "\xe2\x81\xa8" + "אבג (123)" + "\xe2\x81\xa9" +
          " right 45",
      "resolves an FSI isolate using the bounded full fallback");
  check_full_fallback_source_layout(
      context.get(),
      std::string("left ") + "\xe2\x80\xab" + "مرحبا " + "\xe2\x80\xaa" +
          "abc 123" + "\xe2\x80\xac" + " שלום" + "\xe2\x80\xac" + " tail",
      "resolves nested embeddings using the bounded full fallback");
  check_full_fallback_source_layout(
      context.get(),
      std::string("left ") + "\xe2\x81\xa7" + "(אבג 123)" + "\xe2\x81\xa9" +
          " right",
      "resolves isolate-local brackets using the bounded full fallback");

  std::string many_direction_runs;
  many_direction_runs.reserve(6149);
  const std::string mixed_script_block =
      "abcdefghijklmnop" "\xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7"
      "\xd8\xa8\xd9\x83\xd9\x85";
  for (std::size_t index = 0; index < 192; ++index)
    many_direction_runs += mixed_script_block;
  many_direction_runs += "12345";
  check_full_fallback_source_layout(
      context.get(), many_direction_runs,
      "shapes a window with hundreds of alternating resolved source runs",
      385);

  constexpr std::size_t kNeutralBracketPairCount = 256 * 1024 + 1;
  std::string neutral_bracket_pairs;
  neutral_bracket_pairs.reserve(kNeutralBracketPairCount * 2);
  for (std::size_t index = 0; index < kNeutralBracketPairCount; ++index)
    neutral_bracket_pairs += "()";
  Source neutral_pair_source{neutral_bracket_pairs};
  neutral_pair_source.max_read = 64 * 1024;
  Analysis neutral_pair_analysis(make_analysis(&neutral_pair_source));
  check(neutral_pair_analysis != nullptr,
        "creates analysis for a large paragraph with many neutral pairs");
  if (neutral_pair_analysis != nullptr) {
    plainroot_render_text_bidi_source_metrics_v1 neutral_pair_metrics{};
    neutral_pair_metrics.struct_size = sizeof(neutral_pair_metrics);
    check(plainroot_render_text_bidi_source_analysis_get_metrics_v1(
              neutral_pair_analysis.get(), &neutral_pair_metrics) != 0 &&
              neutral_pair_metrics.status ==
                  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK &&
              neutral_pair_metrics.n0_status ==
                  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_COMPLETE &&
              neutral_pair_metrics.source_bytes_scanned >=
                  neutral_bracket_pairs.size() &&
              neutral_pair_metrics.retained_index_capacity_bytes < 128 * 1024,
          "keeps N0 complete with bounded index space for neutral pairs");

    const auto window_start = static_cast<std::uint32_t>(
        neutral_bracket_pairs.size() - 8);
    Window neutral_pair_window(
        plainroot_render_text_bidi_source_analysis_resolve_window_v1(
            neutral_pair_analysis.get(), neutral_pair_source.identity,
            neutral_pair_source.revision, window_start, 8));
    check(neutral_pair_window != nullptr,
          "resolves a bounded window in the large neutral-pair paragraph");
    if (neutral_pair_window != nullptr) {
      auto neutral_pair_runs = get_runs(neutral_pair_window.get());
      std::uint64_t covered = window_start;
      for (const auto &run : neutral_pair_runs) {
        check(run.byte_start == covered && run.byte_end > run.byte_start &&
                  run.resolved_level == 0,
              "neutral bracket window remains one LTR directional run");
        covered = run.byte_end;
      }
      check(covered == window_start + 8,
            "neutral bracket runs cover the requested source bytes");
    }
  }

  return failures == 0 ? 0 : 1;
}
