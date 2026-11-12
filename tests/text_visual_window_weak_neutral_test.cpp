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

Layout create_complete_context_reference(
    plainroot_render_text_context *context, std::string_view paragraph,
    std::string_view item, std::size_t item_offset, const char *language,
    std::uint32_t paragraph_direction) {
  plainroot_render_text_layout_options_v7 options{};
  options.struct_size = sizeof(options);
  options.base.struct_size = sizeof(options.base);
  options.base.base.struct_size = sizeof(options.base.base);
  options.base.base.utf8 = item.data();
  options.base.base.utf8_length = static_cast<std::uint32_t>(item.size());
  options.base.base.font_size = 16.0F;
  options.base.base.direction = PLAINROOT_RENDER_TEXT_LTR;
  options.base.base.language = language;
  options.base.font_weight = 400.0F;
  options.paragraph_utf8 = paragraph.data();
  options.paragraph_utf8_length =
      static_cast<std::uint32_t>(paragraph.size());
  options.item_offset = static_cast<std::uint32_t>(item_offset);
  options.paragraph_direction = paragraph_direction;
  return Layout(plainroot_render_text_layout_create_v7(context, &options));
}

bool get_caret_x(const plainroot_render_text_layout *layout,
                 std::uint32_t byte_offset, std::uint32_t affinity,
                 float *x) {
  if (layout == nullptr || x == nullptr) return false;
  const auto count = plainroot_render_text_layout_caret_stop_count_v1(layout);
  for (std::size_t index = 0; index < count; ++index) {
    plainroot_render_text_caret_stop_v1 stop{};
    stop.struct_size = sizeof(stop);
    if (!plainroot_render_text_layout_caret_stop_v1(layout, index, &stop))
      return false;
    if (stop.utf8_offset == byte_offset && stop.affinity == affinity) {
      *x = stop.x;
      return true;
    }
  }
  return false;
}

bool check_clipped_bidi_caret_affinities(
    plainroot_render_text_context *context) {
  const int failures_before = failures;
  const auto check_boundary = [&](const std::string &paragraph,
                                  std::size_t item_offset,
                                  std::string_view item,
                                  std::uint32_t full_offset,
                                  std::uint32_t local_offset,
                                  const char *edge_name) {
    plainroot_render_text_layout_options_v2 options{};
    options.struct_size = sizeof(options);
    options.base.struct_size = sizeof(options.base);
    options.base.utf8 = paragraph.data();
    options.base.utf8_length = static_cast<std::uint32_t>(paragraph.size());
    options.base.font_size = 18.0F;
    options.base.direction = PLAINROOT_RENDER_TEXT_LTR;
    options.base.language = "he";
    options.font_weight = 400.0F;
    Layout full(plainroot_render_text_layout_create_v2(context, &options));
    Layout bounded = create_complete_context_reference(
        context, paragraph, item, item_offset, "he",
        PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR);
    float leading_x = 0.0F;
    float trailing_x = 0.0F;
    const bool full_has_distinct_affinities =
        get_caret_x(full.get(), full_offset,
                    PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING,
                    &leading_x) &&
        get_caret_x(full.get(), full_offset,
                    PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING,
                    &trailing_x) &&
        std::abs(leading_x - trailing_x) >= 0.001F;
    check(full_has_distinct_affinities,
          edge_name);

    float bounded_leading_x = 0.0F;
    float bounded_trailing_x = 0.0F;
    check(get_caret_x(bounded.get(), local_offset,
                      PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING,
                      &bounded_leading_x) &&
              get_caret_x(bounded.get(), local_offset,
                          PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING,
                          &bounded_trailing_x),
          edge_name);
  };

  const std::string hebrew_alef = "\xd7\x90";
  const std::string before_paragraph = hebrew_alef + "abc";
  check_boundary(before_paragraph, hebrew_alef.size(), "abc",
                 static_cast<std::uint32_t>(hebrew_alef.size()), 0,
                 "clipped left edge keeps both caret affinities at a bidi boundary");

  const std::string after_paragraph = "abc" + hebrew_alef;
  check_boundary(after_paragraph, 0, "abc", 3, 3,
                 "clipped right edge keeps both caret affinities at a bidi boundary");
  return failures == failures_before;
}

bool layouts_match(plainroot_render_text_layout *left,
                  plainroot_render_text_layout *right) {
  if (left == nullptr || right == nullptr) return false;
  std::uint32_t left_length = 0;
  std::uint32_t right_length = 0;
  const char *left_text = plainroot_render_text_layout_utf8(left, &left_length);
  const char *right_text = plainroot_render_text_layout_utf8(right, &right_length);
  if (left_text == nullptr || right_text == nullptr ||
      left_length != right_length ||
      std::string_view(left_text, left_length) !=
          std::string_view(right_text, right_length))
    return false;

  const std::size_t glyph_count =
      plainroot_render_text_layout_glyph_count(left);
  if (glyph_count != plainroot_render_text_layout_glyph_count(right))
    return false;
  for (std::size_t index = 0; index < glyph_count; ++index) {
    plainroot_render_text_glyph_v1 a{};
    a.struct_size = sizeof(a);
    plainroot_render_text_glyph_v1 b{};
    b.struct_size = sizeof(b);
    if (!plainroot_render_text_layout_glyph_v1(left, index, &a) ||
        !plainroot_render_text_layout_glyph_v1(right, index, &b) ||
        a.glyph_id != b.glyph_id || a.cluster != b.cluster ||
        std::abs(a.x - b.x) >= 0.01F ||
        std::abs(a.y - b.y) >= 0.01F ||
        std::abs(a.advance_x - b.advance_x) >= 0.01F ||
        std::abs(a.advance_y - b.advance_y) >= 0.01F)
      return false;
  }

  const std::size_t caret_count =
      plainroot_render_text_layout_caret_stop_count_v1(left);
  if (caret_count != plainroot_render_text_layout_caret_stop_count_v1(right))
    return false;
  for (std::size_t index = 0; index < caret_count; ++index) {
    plainroot_render_text_caret_stop_v1 a{};
    a.struct_size = sizeof(a);
    plainroot_render_text_caret_stop_v1 b{};
    b.struct_size = sizeof(b);
    if (!plainroot_render_text_layout_caret_stop_v1(left, index, &a) ||
        !plainroot_render_text_layout_caret_stop_v1(right, index, &b) ||
        a.utf8_offset != b.utf8_offset || a.affinity != b.affinity ||
        std::abs(a.x - b.x) >= 0.01F)
      return false;
  }
  return true;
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
  (void)check_clipped_bidi_caret_affinities(context.get());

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

  const std::size_t range_start = digits_end - 6 * 1024;
  const std::size_t range_end = digits_end;
  const std::string_view range(paragraph.data() + range_start,
                               range_end - range_start);
  plainroot_render_text_visual_paragraph_range_layout_options_v1 range_options{};
  range_options.struct_size = sizeof(range_options);
  range_options.document_byte_start = document_base + range_start;
  range_options.document_byte_end = document_base + range_end;
  range_options.output_budget_bytes = 1024 * 1024;
  Layout range_layout(
      plainroot_render_text_visual_paragraph_create_range_layout_v1(
          analysis.get(), &range_options));
  Layout range_reference = create_reduced_context_reference(
      context.get(), range, "1", std::string("1") + std::string(suffix));
  check(range_layout != nullptr && range_reference != nullptr &&
            layouts_match(range_layout.get(), range_reference.get()),
        "reusable paragraph analysis shapes a bounded logical slice with full weak/neutral context and caret parity");

  const std::size_t mixed_range_start = digits_end - 8 * 1024;
  const std::size_t mixed_range_end = paragraph.size();
  const std::string_view mixed_range(
      paragraph.data() + mixed_range_start,
      mixed_range_end - mixed_range_start);
  plainroot_render_text_visual_paragraph_range_layout_options_v1
      mixed_range_options{};
  mixed_range_options.struct_size = sizeof(mixed_range_options);
  mixed_range_options.document_byte_start =
      document_base + mixed_range_start;
  mixed_range_options.document_byte_end = document_base + mixed_range_end;
  mixed_range_options.output_budget_bytes = 1024 * 1024;
  Layout full_mixed_range(
      plainroot_render_text_visual_paragraph_create_range_layout_v1(
          analysis.get(), &mixed_range_options));

  const std::string bounded_bidi_context =
      std::string("A") + std::string(alef) + "1" +
      std::string(mixed_range);
  plainroot_render_text_layout_options_v8 bidi_context_options{};
  bidi_context_options.struct_size = sizeof(bidi_context_options);
  bidi_context_options.base.struct_size = sizeof(bidi_context_options.base);
  bidi_context_options.base.base.struct_size =
      sizeof(bidi_context_options.base.base);
  bidi_context_options.base.base.utf8 = mixed_range.data();
  bidi_context_options.base.base.utf8_length =
      static_cast<std::uint32_t>(mixed_range.size());
  bidi_context_options.base.base.font_size = 16.0F;
  bidi_context_options.base.base.direction = PLAINROOT_RENDER_TEXT_LTR;
  bidi_context_options.base.base.language = "he";
  bidi_context_options.base.font_weight = 400.0F;
  bidi_context_options.bidi_context_utf8 = bounded_bidi_context.data();
  bidi_context_options.bidi_context_utf8_length =
      static_cast<std::uint32_t>(bounded_bidi_context.size());
  bidi_context_options.item_offset = 4;
  bidi_context_options.paragraph_direction =
      PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR;
  Layout bounded_context_layout(
      plainroot_render_text_layout_create_v8(context.get(),
                                             &bidi_context_options));
  check(full_mixed_range != nullptr && bounded_context_layout != nullptr &&
            layouts_match(full_mixed_range.get(),
                          bounded_context_layout.get()),
        "bounded bidi context preserves the supplied weak/neutral boundary state");

  plainroot_render_text_visual_paragraph_options_v2 auto_analysis_options{};
  auto_analysis_options.struct_size = sizeof(auto_analysis_options);
  auto_analysis_options.base = analysis_options;
  auto_analysis_options.paragraph_direction =
      PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO;
  Paragraph auto_analysis(plainroot_render_text_visual_paragraph_create_v2(
      context.get(), &auto_analysis_options));
  plainroot_render_text_visual_paragraph_metrics_v1 auto_metrics{};
  auto_metrics.struct_size = sizeof(auto_metrics);
  check(auto_analysis != nullptr &&
            plainroot_render_text_visual_paragraph_get_metrics_v1(
                auto_analysis.get(), &auto_metrics) &&
            auto_metrics.status == PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_OK,
        "creates reusable analysis with automatic paragraph direction");
  Layout auto_range_layout(
      plainroot_render_text_visual_paragraph_create_range_layout_v1(
          auto_analysis.get(), &range_options));
  check(range_layout != nullptr && auto_range_layout != nullptr &&
            layouts_match(range_layout.get(), auto_range_layout.get()),
        "automatic first-strong LTR analysis matches explicit LTR analysis");

  constexpr std::string_view arabic_beh = "\xd8\xa8";
  std::string arabic_paragraph;
  arabic_paragraph.reserve(16 * 1024);
  for (std::size_t index = 0; index < 8 * 1024; ++index)
    arabic_paragraph.append(arabic_beh);
  constexpr std::size_t arabic_range_start = 512;
  constexpr std::size_t arabic_range_end = 12 * 1024;
  const std::string_view arabic_range(
      arabic_paragraph.data() + arabic_range_start,
      arabic_range_end - arabic_range_start);
  plainroot_render_text_layout_options_v1 arabic_options{};
  arabic_options.struct_size = sizeof(arabic_options);
  arabic_options.utf8 = arabic_paragraph.data();
  arabic_options.utf8_length =
      static_cast<std::uint32_t>(arabic_paragraph.size());
  arabic_options.font_size = 16.0F;
  arabic_options.direction = PLAINROOT_RENDER_TEXT_LTR;
  arabic_options.language = "ar";
  plainroot_render_text_visual_paragraph_options_v2 arabic_analysis_options{};
  arabic_analysis_options.struct_size = sizeof(arabic_analysis_options);
  arabic_analysis_options.base.struct_size =
      sizeof(arabic_analysis_options.base);
  arabic_analysis_options.base.paragraph = arabic_options;
  arabic_analysis_options.base.document_byte_base = document_base;
  arabic_analysis_options.base.scratch_budget_bytes = 8 * 1024 * 1024;
  arabic_analysis_options.paragraph_direction =
      PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO;
  Paragraph arabic_analysis(plainroot_render_text_visual_paragraph_create_v2(
      context.get(), &arabic_analysis_options));
  plainroot_render_text_visual_paragraph_range_layout_options_v1 arabic_range_options{};
  arabic_range_options.struct_size = sizeof(arabic_range_options);
  arabic_range_options.document_byte_start =
      document_base + arabic_range_start;
  arabic_range_options.document_byte_end = document_base + arabic_range_end;
  arabic_range_options.output_budget_bytes = 2 * 1024 * 1024;
  Layout arabic_range_layout(
      plainroot_render_text_visual_paragraph_create_range_layout_v1(
          arabic_analysis.get(), &arabic_range_options));
  Layout arabic_reference = create_complete_context_reference(
      context.get(), arabic_paragraph, arabic_range, arabic_range_start, "ar",
      PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO);
  check(arabic_range_layout != nullptr && arabic_reference != nullptr &&
            layouts_match(arabic_range_layout.get(), arabic_reference.get()),
        "automatic RTL analysis preserves Arabic joining and caret parity across a bounded range");
  arabic_range_options.document_byte_start += 1;
  Layout invalid_grapheme_range(
      plainroot_render_text_visual_paragraph_create_range_layout_v1(
          arabic_analysis.get(), &arabic_range_options));
  check(invalid_grapheme_range == nullptr,
        "range layout rejects endpoints inside a UTF-8 grapheme");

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
