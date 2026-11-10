#include <plainroot/render/text.h>

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

struct ContextDeleter {
  void operator()(plainroot_render_text_context *context) const {
    plainroot_render_text_context_destroy(context);
  }
};

struct WindowDeleter {
  void operator()(plainroot_render_text_visual_window_v1 *window) const {
    plainroot_render_text_visual_window_destroy_v1(window);
  }
};

using Context = std::unique_ptr<plainroot_render_text_context, ContextDeleter>;
using Window =
    std::unique_ptr<plainroot_render_text_visual_window_v1, WindowDeleter>;

int failures = 0;

void check(bool condition, const char *description) {
  if (condition) return;
  std::cerr << "FAIL: " << description << '\n';
  ++failures;
}

std::vector<char> load_font() {
  std::vector<std::string> paths;
  if (const char *configured = std::getenv("PLAINROOT_RENDER_TEST_FONT"))
    paths.emplace_back(configured);
  paths.insert(paths.end(), {
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/TTF/DejaVuSans.ttf",
      "/usr/local/share/fonts/DejaVuSans.ttf",
  });
  for (const auto &path : paths) {
    std::ifstream input(path, std::ios::binary);
    if (!input) continue;
    std::vector<char> bytes{std::istreambuf_iterator<char>(input),
                            std::istreambuf_iterator<char>()};
    if (!bytes.empty()) return bytes;
  }
  return {};
}

} // namespace

int main() {
  const auto font = load_font();
  check(!font.empty(), "loads a font with Arabic and Latin coverage");
  if (font.empty()) return 1;

  plainroot_render_text_context_options_v1 context_options{};
  context_options.struct_size = sizeof(context_options);
  context_options.font_data = font.data();
  context_options.font_data_size = font.size();
  Context context(plainroot_render_text_context_create_v1(&context_options));
  check(context != nullptr, "creates a renderer text context");
  if (!context) return 1;

  const std::string paragraph = "مرحبا PlainrootDE 123";
  constexpr std::uint64_t document_base = 4096;
  const std::size_t anchor_local = paragraph.find("PlainrootDE") + 5;
  plainroot_render_text_visual_window_options_v1 options{};
  options.struct_size = sizeof(options);
  options.paragraph.struct_size = sizeof(options.paragraph);
  options.paragraph.utf8 = paragraph.data();
  options.paragraph.utf8_length = static_cast<std::uint32_t>(paragraph.size());
  options.paragraph.font_size = 24.0F;
  options.paragraph.direction = PLAINROOT_RENDER_TEXT_RTL;
  options.paragraph.language = "ar";
  options.document_byte_base = document_base;
  options.anchor_document_byte_offset = document_base + anchor_local;
  options.anchor_affinity = PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
  options.extent_before = 96.0F;
  options.extent_after = 96.0F;
  options.output_budget_bytes = 1024 * 1024;
  options.paragraph_scratch_budget_bytes = 1024 * 1024;
  options.shaping_work_budget_bytes = 1024 * 1024;

  Window window(plainroot_render_text_visual_window_create_v1(
      context.get(), &options));
  check(window != nullptr, "creates a visual-window result");
  if (!window) return 1;

  plainroot_render_text_visual_window_metrics_v1 metrics{};
  metrics.struct_size = sizeof(metrics);
  check(plainroot_render_text_visual_window_get_metrics_v1(window.get(),
                                                           &metrics) != 0,
        "queries visual-window metrics");
  check(metrics.status == PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_OK,
        "reports the public OK status for mixed Arabic and Latin text");
  check(metrics.anchor_document_byte_offset == document_base + anchor_local,
        "preserves the document-absolute anchor");
  check(metrics.source_bytes_scanned == paragraph.size(),
        "reports the full paragraph source span analyzed for bidi layout");
  check(metrics.fragment_count > 0 && metrics.caret_count > 0 &&
            metrics.glyph_count > 0,
        "returns bounded visual fragments, glyphs, and caret stops");
  check(metrics.output_bytes_estimate <= options.output_budget_bytes,
        "keeps tracked output within the requested budget");

  bool found_anchor_at_origin = false;
  bool fragment_ranges_are_valid = true;
  for (std::size_t index = 0; index < metrics.fragment_count; ++index) {
    plainroot_render_text_visual_window_fragment_v1 fragment{};
    fragment.struct_size = sizeof(fragment);
    check(plainroot_render_text_visual_window_get_fragment_v1(
              window.get(), index, &fragment) != 0,
          "queries each visual fragment");
    fragment_ranges_are_valid &= fragment.layout != nullptr &&
        fragment.document_byte_start >= document_base &&
        fragment.document_byte_end <= document_base + paragraph.size() &&
        fragment.document_byte_start <= fragment.document_byte_end &&
        fragment.run_document_byte_start <= fragment.document_byte_start &&
        fragment.document_byte_end <= fragment.run_document_byte_end;
  }
  check(fragment_ranges_are_valid,
        "fragments reference valid absolute paragraph and run ranges");

  for (std::size_t index = 0; index < metrics.caret_count; ++index) {
    plainroot_render_text_visual_window_caret_v1 caret{};
    caret.struct_size = sizeof(caret);
    check(plainroot_render_text_visual_window_get_caret_v1(
              window.get(), index, &caret) != 0,
          "queries each visual caret stop");
    if (caret.document_byte_offset == document_base + anchor_local &&
        caret.affinity == PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING &&
        std::isfinite(caret.x) && std::abs(caret.x) < 0.01F)
      found_anchor_at_origin = true;
  }
  check(found_anchor_at_origin,
        "places the requested offset-and-affinity anchor at x zero");

  options.anchor_affinity = 0;
  Window invalid_affinity(plainroot_render_text_visual_window_create_v1(
      context.get(), &options));
  check(invalid_affinity != nullptr,
        "returns an explicit result for invalid affinity");
  plainroot_render_text_visual_window_metrics_v1 invalid_metrics{};
  invalid_metrics.struct_size = sizeof(invalid_metrics);
  check(plainroot_render_text_visual_window_get_metrics_v1(
            invalid_affinity.get(), &invalid_metrics) != 0 &&
            invalid_metrics.status ==
                PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_INVALID_REQUEST,
        "rejects affinity zero with the documented invalid-request status");

  options.anchor_affinity = PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
  options.paragraph_scratch_budget_bytes = 1;
  Window limited(plainroot_render_text_visual_window_create_v1(
      context.get(), &options));
  plainroot_render_text_visual_window_metrics_v1 limited_metrics{};
  limited_metrics.struct_size = sizeof(limited_metrics);
  check(limited != nullptr &&
            plainroot_render_text_visual_window_get_metrics_v1(
                limited.get(), &limited_metrics) != 0 &&
            limited_metrics.status ==
                PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_RESOURCE_LIMIT &&
            limited_metrics.source_bytes_scanned == 0 &&
            limited_metrics.paragraph_decode_ms == 0.0,
        "rejects a budget smaller than the source before scanning");

  std::string oversized_paragraph(64 * 1024, 'a');
  options.paragraph.utf8 = oversized_paragraph.data();
  options.paragraph.utf8_length =
      static_cast<std::uint32_t>(oversized_paragraph.size());
  options.document_byte_base = 0;
  options.anchor_document_byte_offset = oversized_paragraph.size() / 2;
  options.paragraph_scratch_budget_bytes = 2 * 1024 * 1024;
  Window oversized_limited(plainroot_render_text_visual_window_create_v1(
      context.get(), &options));
  plainroot_render_text_visual_window_metrics_v1 oversized_metrics{};
  oversized_metrics.struct_size = sizeof(oversized_metrics);
  check(oversized_limited != nullptr &&
            plainroot_render_text_visual_window_get_metrics_v1(
                oversized_limited.get(), &oversized_metrics) != 0 &&
            oversized_metrics.status ==
                PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_RESOURCE_LIMIT &&
            oversized_metrics.source_bytes_scanned == oversized_paragraph.size() &&
            oversized_metrics.paragraph_scratch_bytes_estimate >
                options.paragraph_scratch_budget_bytes,
        "preflights the counted paragraph and ICU workspace before decoding");

  std::string alternating_text;
  alternating_text.reserve(192 * 1024);
  for (std::size_t index = 0; index < 64 * 1024; ++index) {
    alternating_text.push_back('A');
    alternating_text.append("\xd7\x90", 2);
  }
  options.paragraph.utf8 = alternating_text.data();
  options.paragraph.utf8_length =
      static_cast<std::uint32_t>(alternating_text.size());
  options.document_byte_base = 0;
  options.anchor_document_byte_offset = alternating_text.size() / 2;
  options.extent_before = 128.0F;
  options.extent_after = 128.0F;
  options.output_budget_bytes = 1024 * 1024;
  options.paragraph_scratch_budget_bytes = 64 * 1024 * 1024;
  options.shaping_work_budget_bytes = 16 * 1024 * 1024;
  Window alternating_window(plainroot_render_text_visual_window_create_v1(
      context.get(), &options));
  plainroot_render_text_visual_window_metrics_v1 alternating_metrics{};
  alternating_metrics.struct_size = sizeof(alternating_metrics);
  const bool alternating_metrics_valid = alternating_window != nullptr &&
      plainroot_render_text_visual_window_get_metrics_v1(
          alternating_window.get(), &alternating_metrics) != 0;
  check(alternating_metrics_valid &&
            alternating_metrics.status ==
                PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_OK,
        "shapes an alternating Latin and Hebrew paragraph within the budget");
  check(alternating_metrics_valid &&
            alternating_metrics.paragraph_scratch_bytes_estimate >
                6 * 1024 * 1024 &&
            alternating_metrics.paragraph_scratch_bytes_estimate <
                12 * 1024 * 1024,
        "accounts for retained arrays and pre-sized ICU bidi workspace");
  check(alternating_metrics_valid &&
            alternating_metrics.source_bytes_scanned == alternating_text.size(),
        "reports the full validated paragraph source span");

  std::string bracketed_text;
  for (std::size_t index = 0; index < 2048; ++index)
    bracketed_text.append("()");
  const std::string plain_comparison_text(bracketed_text.size(), 'a');
  options.paragraph.utf8 = plain_comparison_text.data();
  options.paragraph.utf8_length =
      static_cast<std::uint32_t>(plain_comparison_text.size());
  options.anchor_document_byte_offset = plain_comparison_text.size() / 2;
  options.paragraph_scratch_budget_bytes = 4 * 1024 * 1024;
  Window plain_comparison_window(plainroot_render_text_visual_window_create_v1(
      context.get(), &options));
  plainroot_render_text_visual_window_metrics_v1 plain_comparison_metrics{};
  plain_comparison_metrics.struct_size = sizeof(plain_comparison_metrics);
  const bool plain_comparison_metrics_valid =
      plain_comparison_window != nullptr &&
      plainroot_render_text_visual_window_get_metrics_v1(
          plain_comparison_window.get(), &plain_comparison_metrics) != 0;

  options.paragraph.utf8 = bracketed_text.data();
  options.paragraph.utf8_length =
      static_cast<std::uint32_t>(bracketed_text.size());
  options.anchor_document_byte_offset = bracketed_text.size() / 2;
  options.paragraph_scratch_budget_bytes = 4 * 1024 * 1024;
  Window bracketed_window(plainroot_render_text_visual_window_create_v1(
      context.get(), &options));
  plainroot_render_text_visual_window_metrics_v1 bracketed_metrics{};
  bracketed_metrics.struct_size = sizeof(bracketed_metrics);
  const bool bracketed_metrics_valid = bracketed_window != nullptr &&
      plainroot_render_text_visual_window_get_metrics_v1(
          bracketed_window.get(), &bracketed_metrics) != 0;
  check(bracketed_metrics_valid &&
            bracketed_metrics.status ==
                PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_OK &&
            plain_comparison_metrics_valid &&
            plain_comparison_metrics.status ==
                PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_OK,
        "resolves a long paragraph containing matched bidi brackets");
  check(bracketed_metrics_valid &&
            plain_comparison_metrics_valid &&
            bracketed_metrics.paragraph_scratch_bytes_estimate ==
                plain_comparison_metrics.paragraph_scratch_bytes_estimate,
        "uses bounded ICU storage for matched brackets and plain text");

  const std::vector<std::pair<std::string, std::uint32_t>> unicode_cases = {
      {"A مَرْحَبَا 123 Z", PLAINROOT_RENDER_TEXT_LTR},
      {"A שָׁלוֹם (2026) Z", PLAINROOT_RENDER_TEXT_LTR},
      {"A 👩‍💻 العربية 42", PLAINROOT_RENDER_TEXT_RTL},
      {"A \u2067עברית 123\u2069 Z", PLAINROOT_RENDER_TEXT_LTR},
  };
  for (const auto &[text, direction] : unicode_cases) {
    options.paragraph.utf8 = text.data();
    options.paragraph.utf8_length = static_cast<std::uint32_t>(text.size());
    options.paragraph.direction = direction;
    options.document_byte_base = 8192;
    options.anchor_document_byte_offset = options.document_byte_base;
    options.extent_before = 0.0F;
    options.extent_after = 1000.0F;
    options.paragraph_scratch_budget_bytes = 4 * 1024 * 1024;
    options.shaping_work_budget_bytes = 4 * 1024 * 1024;
    Window unicode_window(plainroot_render_text_visual_window_create_v1(
        context.get(), &options));
    plainroot_render_text_visual_window_metrics_v1 unicode_metrics{};
    unicode_metrics.struct_size = sizeof(unicode_metrics);
    const bool unicode_metrics_valid = unicode_window != nullptr &&
        plainroot_render_text_visual_window_get_metrics_v1(
            unicode_window.get(), &unicode_metrics) != 0;
    check(unicode_metrics_valid &&
              unicode_metrics.status ==
                  PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_OK &&
              unicode_metrics.fragment_count > 0 &&
              unicode_metrics.caret_count > 0,
          "shapes marked, supplementary, and explicitly isolated Unicode");
    bool carets_are_codepoint_boundaries = unicode_metrics_valid;
    for (std::size_t index = 0;
         unicode_metrics_valid && index < unicode_metrics.caret_count;
         ++index) {
      plainroot_render_text_visual_window_caret_v1 caret{};
      caret.struct_size = sizeof(caret);
      if (!plainroot_render_text_visual_window_get_caret_v1(
              unicode_window.get(), index, &caret) ||
          caret.document_byte_offset < options.document_byte_base ||
          caret.document_byte_offset >
              options.document_byte_base + text.size()) {
        carets_are_codepoint_boundaries = false;
        break;
      }
      const std::size_t local = static_cast<std::size_t>(
          caret.document_byte_offset - options.document_byte_base);
      if (local < text.size() &&
          (static_cast<unsigned char>(text[local]) & 0xc0) == 0x80)
        carets_are_codepoint_boundaries = false;
    }
    check(carets_are_codepoint_boundaries,
          "maps ICU UTF-16 positions back to UTF-8 codepoint boundaries");
  }

  return failures == 0 ? 0 : 1;
}
