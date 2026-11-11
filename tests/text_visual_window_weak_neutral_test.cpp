#include <plainroot/render/text.h>

#include "text_visual_window_compare.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>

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

struct LayoutDeleter {
  void operator()(plainroot_render_text_layout *layout) const {
    plainroot_render_text_layout_destroy(layout);
  }
};

using Context = std::unique_ptr<plainroot_render_text_context, ContextDeleter>;
using Window = std::unique_ptr<plainroot_render_text_visual_window_v1,
                               WindowDeleter>;
using Paragraph = std::unique_ptr<plainroot_render_text_visual_paragraph_v1,
                                  ParagraphDeleter>;
using Layout = std::unique_ptr<plainroot_render_text_layout, LayoutDeleter>;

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

Context create_context(const std::string &font) {
  plainroot_render_text_context_options_v1 options{};
  options.struct_size = sizeof(options);
  options.font_data = font.data();
  options.font_data_size = font.size();
  return Context(plainroot_render_text_context_create_v1(&options));
}

Layout create_reduced_context_reference(
    plainroot_render_text_context *context, std::string_view item,
    std::string_view before, std::string_view after) {
  const std::string reduced_paragraph =
      std::string("A\xd7\x90") + std::string(before) + std::string(item) +
      std::string(after);
  const std::size_t item_offset = 3 + before.size();

  plainroot_render_text_layout_options_v7 options{};
  options.struct_size = sizeof(options);
  options.base.struct_size = sizeof(options.base);
  options.base.base.struct_size = sizeof(options.base.base);
  options.base.base.utf8 = item.data();
  options.base.base.utf8_length = static_cast<std::uint32_t>(item.size());
  options.base.base.font_size = 16.0F;
  options.base.base.direction = PLAINROOT_RENDER_TEXT_LTR;
  options.base.base.language = "he";
  options.base.font_weight = 400.0F;
  options.paragraph_utf8 = reduced_paragraph.data();
  options.paragraph_utf8_length =
      static_cast<std::uint32_t>(reduced_paragraph.size());
  options.item_offset = static_cast<std::uint32_t>(item_offset);
  options.paragraph_direction =
      PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO;
  return Layout(plainroot_render_text_layout_create_v7(context, &options));
}

bool fragment_matches_reduced_reference(
    plainroot_render_text_context *context, const std::string &paragraph,
    std::size_t digits_start, std::size_t digits_end,
    std::uint64_t document_base,
    const plainroot_render_text_visual_window_fragment_v1 &fragment) {
  if (fragment.layout == nullptr ||
      fragment.document_byte_start < document_base ||
      fragment.document_byte_end < fragment.document_byte_start ||
      fragment.document_byte_end > document_base + paragraph.size())
    return false;

  const std::size_t item_start = static_cast<std::size_t>(
      fragment.document_byte_start - document_base);
  const std::size_t item_end = static_cast<std::size_t>(
      fragment.document_byte_end - document_base);
  const std::string_view source_item(paragraph.data() + item_start,
                                     item_end - item_start);
  std::uint32_t actual_item_length = 0;
  const char *actual_item =
      plainroot_render_text_layout_utf8(fragment.layout, &actual_item_length);
  if (actual_item == nullptr ||
      std::string_view(actual_item, actual_item_length) != source_item)
    return false;

  // Repeated LTR and European-number runs are collapsed to one representative
  // code point. This keeps the distant strong types and the local neutral
  // sequence that determine UAX #9 resolution, while making a full-context
  // V7 oracle cheap enough to shape only the visible fragment.
  std::string before;
  if (item_start > digits_start) {
    before.push_back('1');
    if (item_start > digits_end)
      before.append(paragraph, digits_end, item_start - digits_end);
  }
  std::string after;
  if (item_end < digits_end) after.push_back('1');
  if (item_end < paragraph.size())
    after.append(paragraph, std::max(item_end, digits_end),
                 paragraph.size() - std::max(item_end, digits_end));

  Layout reference = create_reduced_context_reference(
      context, source_item, before, after);
  if (!reference) return false;
  const std::size_t actual_count =
      plainroot_render_text_layout_glyph_count(fragment.layout);
  if (actual_count != plainroot_render_text_layout_glyph_count(reference.get()))
    return false;

  for (std::size_t index = 0; index < actual_count; ++index) {
    plainroot_render_text_glyph_v1 actual{};
    actual.struct_size = sizeof(actual);
    plainroot_render_text_glyph_v1 expected{};
    expected.struct_size = sizeof(expected);
    if (!plainroot_render_text_layout_glyph_v1(fragment.layout, index,
                                               &actual) ||
        !plainroot_render_text_layout_glyph_v1(reference.get(), index,
                                                &expected) ||
        actual.glyph_id != expected.glyph_id ||
        actual.cluster != expected.cluster ||
        std::abs(actual.advance_x - expected.advance_x) >= 0.01F ||
        std::abs(actual.advance_y - expected.advance_y) >= 0.01F)
      return false;
  }
  return true;
}

}  // namespace

int main() {
  const std::string font = load_font();
  check(!font.empty(), "loads a font with Latin and Hebrew coverage");
  if (font.empty()) return 1;
  Context context = create_context(font);
  check(context != nullptr, "creates a renderer context");
  if (!context) return 1;

  constexpr std::size_t ltr_prefix_bytes = 80 * 1024;
  constexpr std::size_t digit_run_bytes = 180 * 1024;
  constexpr std::string_view alef = "\xd7\x90";
  constexpr std::string_view suffix = " (\xd7\x91) \xd7\x92";
  std::string paragraph(ltr_prefix_bytes, 'A');
  paragraph.append(alef);
  const std::size_t digits_start = paragraph.size();
  paragraph.append(digit_run_bytes, '1');
  const std::size_t digits_end = paragraph.size();
  paragraph.append(suffix);
  check(paragraph.size() >
            PLAINROOT_RENDER_TEXT_COMPLETE_PARAGRAPH_MAX_BYTES_V1,
        "fixture exceeds the complete-paragraph V7 bound");

  constexpr std::uint64_t document_base = 32 * 1024;
  plainroot_render_text_layout_options_v1 paragraph_options{};
  paragraph_options.struct_size = sizeof(paragraph_options);
  paragraph_options.utf8 = paragraph.data();
  paragraph_options.utf8_length =
      static_cast<std::uint32_t>(paragraph.size());
  paragraph_options.font_size = 16.0F;
  paragraph_options.direction = PLAINROOT_RENDER_TEXT_LTR;
  paragraph_options.language = "he";

  plainroot_render_text_visual_paragraph_options_v1 analysis_options{};
  analysis_options.struct_size = sizeof(analysis_options);
  analysis_options.paragraph = paragraph_options;
  analysis_options.document_byte_base = document_base;
  analysis_options.scratch_budget_bytes = 64 * 1024 * 1024;
  Paragraph analysis(plainroot_render_text_visual_paragraph_create_v1(
      context.get(), &analysis_options));
  check(analysis != nullptr, "creates a reusable analysis of the long line");
  if (!analysis) return 1;

  plainroot_render_text_visual_paragraph_metrics_v1 analysis_metrics{};
  analysis_metrics.struct_size = sizeof(analysis_metrics);
  check(plainroot_render_text_visual_paragraph_get_metrics_v1(
            analysis.get(), &analysis_metrics) &&
            analysis_metrics.status == PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_OK &&
            analysis_metrics.source_bytes_scanned == paragraph.size() &&
            analysis_metrics.peak_analysis_scratch_bytes <=
                analysis_options.scratch_budget_bytes,
        "indexes the full mixed-direction line within the modeled 64 MiB budget");

  plainroot_render_text_visual_paragraph_window_options_v1 request{};
  request.struct_size = sizeof(request);
  request.anchor_document_byte_offset = document_base + digits_end;
  request.anchor_affinity = PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
  request.extent_before = 96.0F;
  request.extent_after = 192.0F;
  request.output_budget_bytes = 1024 * 1024;
  request.paragraph_scratch_budget_bytes = 64 * 1024 * 1024;
  request.shaping_work_budget_bytes = 16 * 1024 * 1024;
  Window reusable(plainroot_render_text_visual_paragraph_create_window_v1(
      analysis.get(), &request));
  check(reusable != nullptr, "creates a bounded reusable viewport");
  if (!reusable) return 1;

  plainroot_render_text_visual_window_metrics_v1 metrics{};
  metrics.struct_size = sizeof(metrics);
  const bool metrics_valid =
      plainroot_render_text_visual_window_get_metrics_v1(reusable.get(),
                                                         &metrics) != 0;
  check(metrics_valid &&
            metrics.status == PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_OK &&
            metrics.source_bytes_scanned == 0 && metrics.fragment_count != 0 &&
            metrics.glyph_count != 0,
        "resolves the weak/neutral viewport from cached analysis");

  plainroot_render_text_visual_window_options_v1 one_shot_options{};
  one_shot_options.struct_size = sizeof(one_shot_options);
  one_shot_options.paragraph = paragraph_options;
  one_shot_options.document_byte_base = document_base;
  one_shot_options.anchor_document_byte_offset =
      request.anchor_document_byte_offset;
  one_shot_options.anchor_affinity = request.anchor_affinity;
  one_shot_options.extent_before = request.extent_before;
  one_shot_options.extent_after = request.extent_after;
  one_shot_options.output_budget_bytes = request.output_budget_bytes;
  one_shot_options.paragraph_scratch_budget_bytes =
      request.paragraph_scratch_budget_bytes;
  one_shot_options.shaping_work_budget_bytes =
      request.shaping_work_budget_bytes;
  Window one_shot(plainroot_render_text_visual_window_create_v1(
      context.get(), &one_shot_options));
  check(one_shot != nullptr &&
            plainroot_render_test::windows_match(reusable.get(),
                                                 one_shot.get()),
        "reusable mixed weak/neutral viewport matches one-shot analysis");

  bool saw_ltr = false;
  bool saw_rtl = false;
  bool fragments_match = metrics_valid;
  for (std::size_t index = 0; fragments_match &&
                              index < metrics.fragment_count; ++index) {
    plainroot_render_text_visual_window_fragment_v1 fragment{};
    fragment.struct_size = sizeof(fragment);
    if (!plainroot_render_text_visual_window_get_fragment_v1(
            reusable.get(), index, &fragment)) {
      fragments_match = false;
      break;
    }
    saw_ltr |= fragment.direction == PLAINROOT_RENDER_TEXT_LTR;
    saw_rtl |= fragment.direction == PLAINROOT_RENDER_TEXT_RTL;
    fragments_match = fragment_matches_reduced_reference(
        context.get(), paragraph, digits_start, digits_end, document_base,
        fragment);
  }
  check(saw_ltr && saw_rtl,
        "viewport includes both digit/neutral and Hebrew visual runs");
  check(fragments_match,
        "visible glyphs match complete-context V7 on the reduced UAX #9 state");

  std::cout << std::fixed << std::setprecision(3)
            << "weak_neutral_bytes=" << paragraph.size()
            << " modeled_peak_scratch_bytes="
            << analysis_metrics.peak_analysis_scratch_bytes
            << " retained_scratch_bytes="
            << analysis_metrics.retained_scratch_bytes
            << " paragraph_decode_ms=" << analysis_metrics.paragraph_decode_ms
            << " bidi_itemization_ms=" << analysis_metrics.bidi_itemization_ms
            << " viewport_shaping_ms=" << metrics.progressive_shaping_ms
            << '\n';
  return failures == 0 ? 0 : 1;
}
