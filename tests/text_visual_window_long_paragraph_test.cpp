#include <plainroot/render/text.h>

#include "text_visual_window_compare.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>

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

struct ParagraphDeleter {
  void operator()(
      plainroot_render_text_visual_paragraph_v1 *paragraph) const {
    plainroot_render_text_visual_paragraph_destroy_v1(paragraph);
  }
};

using Context = std::unique_ptr<plainroot_render_text_context, ContextDeleter>;
using Window =
    std::unique_ptr<plainroot_render_text_visual_window_v1, WindowDeleter>;
using Paragraph = std::unique_ptr<plainroot_render_text_visual_paragraph_v1,
                                  ParagraphDeleter>;

int failures = 0;

void check(bool condition, const char *message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  ++failures;
}

std::string load_font() {
  const char *configured = std::getenv("PLAINROOT_RENDER_TEST_FONT");
  const std::string paths[] = {
      configured == nullptr ? "" : configured,
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/TTF/DejaVuSans.ttf",
      "/usr/local/share/fonts/DejaVuSans.ttf",
  };
  for (const auto &path : paths) {
    if (path.empty()) continue;
    std::ifstream input(path, std::ios::binary);
    if (!input) continue;
    std::string bytes{std::istreambuf_iterator<char>(input),
                      std::istreambuf_iterator<char>()};
    if (!bytes.empty()) return bytes;
  }
  return {};
}

bool is_utf8_codepoint_boundary(const std::string &text, std::size_t offset) {
  return offset == text.size() ||
         (offset < text.size() &&
          (static_cast<unsigned char>(text[offset]) & 0xc0U) != 0x80U);
}

}  // namespace

int main() {
  const std::string font = load_font();
  check(!font.empty(), "loads a font with Hebrew and Latin coverage");
  if (font.empty()) return 1;

  plainroot_render_text_context_options_v1 context_options{};
  context_options.struct_size = sizeof(context_options);
  context_options.font_data = font.data();
  context_options.font_data_size = font.size();
  Context context(plainroot_render_text_context_create_v1(&context_options));
  check(context != nullptr, "creates a renderer context");
  if (!context) return 1;

  std::string paragraph;
  paragraph.reserve(900'000);
  for (std::size_t index = 0; index < 300'000; ++index) {
    paragraph.push_back('A');
    paragraph.append("\xd7\x90", 2);
  }

  constexpr std::uint64_t document_base = 16'384;
  const std::size_t anchor_local = paragraph.size() / 2;
  plainroot_render_text_visual_window_options_v1 options{};
  options.struct_size = sizeof(options);
  options.paragraph.struct_size = sizeof(options.paragraph);
  options.paragraph.utf8 = paragraph.data();
  options.paragraph.utf8_length =
      static_cast<std::uint32_t>(paragraph.size());
  options.paragraph.font_size = 16.0F;
  options.paragraph.direction = PLAINROOT_RENDER_TEXT_LTR;
  options.paragraph.language = "he";
  options.document_byte_base = document_base;
  options.anchor_document_byte_offset = document_base + anchor_local;
  options.anchor_affinity = PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
  options.extent_before = 96.0F;
  options.extent_after = 96.0F;
  options.output_budget_bytes = 1024 * 1024;
  options.paragraph_scratch_budget_bytes = 64 * 1024 * 1024;
  options.shaping_work_budget_bytes = 16 * 1024 * 1024;

  Window window(plainroot_render_text_visual_window_create_v1(
      context.get(), &options));
  check(window != nullptr, "returns a bounded result for a long mixed paragraph");
  if (!window) return 1;

  plainroot_render_text_visual_window_metrics_v1 metrics{};
  metrics.struct_size = sizeof(metrics);
  const bool metrics_valid =
      plainroot_render_text_visual_window_get_metrics_v1(window.get(),
                                                        &metrics) != 0;
  check(metrics_valid &&
            metrics.status == PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_OK,
        "shapes a 900,000-byte alternating Latin and Hebrew paragraph");
  check(metrics_valid && metrics.source_bytes_scanned == paragraph.size(),
        "accounts for the complete paragraph analysis");
  check(metrics_valid && metrics.paragraph_scratch_bytes_estimate <=
                             options.paragraph_scratch_budget_bytes,
        "keeps the renderer's modeled paragraph scratch within 64 MiB");
  check(metrics_valid && metrics.fragment_count != 0 &&
            metrics.caret_count != 0 && metrics.glyph_count != 0,
        "returns bounded visible fragments and caret stops");

  bool valid_carets = metrics_valid;
  for (std::size_t index = 0; valid_carets && index < metrics.caret_count;
       ++index) {
    plainroot_render_text_visual_window_caret_v1 caret{};
    caret.struct_size = sizeof(caret);
    if (!plainroot_render_text_visual_window_get_caret_v1(
            window.get(), index, &caret) ||
        caret.document_byte_offset < document_base ||
        caret.document_byte_offset > document_base + paragraph.size()) {
      valid_carets = false;
      break;
    }
    const auto local = static_cast<std::size_t>(
        caret.document_byte_offset - document_base);
    valid_carets = is_utf8_codepoint_boundary(paragraph, local);
  }
  check(valid_carets,
        "returns long-paragraph caret offsets on UTF-8 codepoint boundaries");

  plainroot_render_text_visual_paragraph_options_v1 paragraph_options{};
  paragraph_options.struct_size = sizeof(paragraph_options);
  paragraph_options.paragraph = options.paragraph;
  paragraph_options.document_byte_base = document_base;
  paragraph_options.scratch_budget_bytes =
      options.paragraph_scratch_budget_bytes;
  Paragraph reusable(plainroot_render_text_visual_paragraph_create_v1(
      context.get(), &paragraph_options));
  check(reusable != nullptr, "creates reusable long-paragraph analysis");
  if (!reusable) return 1;

  plainroot_render_text_visual_paragraph_metrics_v1 paragraph_metrics{};
  paragraph_metrics.struct_size = sizeof(paragraph_metrics);
  const bool analysis_metrics_valid =
      plainroot_render_text_visual_paragraph_get_metrics_v1(
          reusable.get(), &paragraph_metrics) != 0;
  check(analysis_metrics_valid &&
            paragraph_metrics.status == PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_OK,
        "analyzes the complete mixed-script paragraph successfully");
  check(analysis_metrics_valid &&
            paragraph_metrics.source_bytes_scanned == paragraph.size() &&
            paragraph_metrics.visual_run_count > 0,
        "records one complete paragraph scan and its visual runs");
  check(analysis_metrics_valid &&
            paragraph_metrics.peak_analysis_scratch_bytes <=
                paragraph_options.scratch_budget_bytes,
        "keeps retained and peak analysis estimates under 64 MiB");

  const std::size_t viewport_anchors[] = {0, paragraph.size() / 2,
                                          paragraph.size()};
  for (const auto local_anchor : viewport_anchors) {
    plainroot_render_text_visual_paragraph_window_options_v1 request{};
    request.struct_size = sizeof(request);
    request.anchor_document_byte_offset = document_base + local_anchor;
    request.anchor_affinity = local_anchor == paragraph.size()
                                  ? PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING
                                  : PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
    request.extent_before = 96.0F;
    request.extent_after = 96.0F;
    request.output_budget_bytes = options.output_budget_bytes;
    request.paragraph_scratch_budget_bytes =
        options.paragraph_scratch_budget_bytes;
    request.shaping_work_budget_bytes = options.shaping_work_budget_bytes;

    Window viewport(plainroot_render_text_visual_paragraph_create_window_v1(
        reusable.get(), &request));
    check(viewport != nullptr, "creates a viewport from cached analysis");
    if (!viewport) continue;

    plainroot_render_text_visual_window_metrics_v1 viewport_metrics{};
    viewport_metrics.struct_size = sizeof(viewport_metrics);
    const bool viewport_metrics_valid =
        plainroot_render_text_visual_window_get_metrics_v1(
            viewport.get(), &viewport_metrics) != 0;
    check(viewport_metrics_valid &&
              viewport_metrics.status == PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_OK,
          "shapes a requested viewport from cached paragraph analysis");
    check(viewport_metrics_valid &&
              viewport_metrics.anchor_document_byte_offset ==
                  document_base + local_anchor,
          "preserves each requested document-absolute viewport anchor");
    check(viewport_metrics_valid &&
              viewport_metrics.source_bytes_scanned == 0 &&
              viewport_metrics.paragraph_decode_ms == 0.0 &&
              viewport_metrics.bidi_itemization_ms == 0.0,
          "does not rescan or reanalyze the paragraph when moving viewport");
    check(viewport_metrics_valid && viewport_metrics.fragment_count > 0 &&
              viewport_metrics.caret_count > 0 &&
              viewport_metrics.glyph_count > 0,
          "returns visible fragments and caret stops after analysis reuse");

    auto one_shot_options = options;
    one_shot_options.anchor_document_byte_offset =
        document_base + local_anchor;
    one_shot_options.anchor_affinity = request.anchor_affinity;
    Window one_shot(plainroot_render_text_visual_window_create_v1(
        context.get(), &one_shot_options));
    check(one_shot != nullptr,
          "creates a one-shot reference for the reusable viewport");
    check(one_shot && plainroot_render_test::windows_match(
                           viewport.get(), one_shot.get()),
          "reusable viewport matches one-shot fragments, glyphs, and carets");
  }

  std::string ascii_paragraph(900'000, 'A');
  auto ascii_options = paragraph_options;
  ascii_options.paragraph.utf8 = ascii_paragraph.data();
  ascii_options.paragraph.utf8_length =
      static_cast<std::uint32_t>(ascii_paragraph.size());
  Paragraph ascii_analysis(plainroot_render_text_visual_paragraph_create_v1(
      context.get(), &ascii_options));
  check(ascii_analysis != nullptr,
        "creates reusable analysis for a long single-script paragraph");
  if (ascii_analysis) {
    plainroot_render_text_visual_paragraph_metrics_v1 ascii_metrics{};
    ascii_metrics.struct_size = sizeof(ascii_metrics);
    const bool ascii_metrics_valid =
        plainroot_render_text_visual_paragraph_get_metrics_v1(
            ascii_analysis.get(), &ascii_metrics) != 0;
    check(ascii_metrics_valid &&
              ascii_metrics.status == PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_OK &&
              ascii_metrics.visual_run_count == 1,
          "indexes a 900,000-byte single-script paragraph as one visual run");
    check(ascii_metrics_valid &&
              ascii_metrics.retained_scratch_bytes < 16 * 1024 * 1024,
          "retains a run-sized lookup index instead of one entry per codepoint");
    if (ascii_metrics_valid)
      std::cout << "single_script_retained_scratch_bytes="
                << ascii_metrics.retained_scratch_bytes << '\n';
  }

  return failures == 0 ? 0 : 1;
}
