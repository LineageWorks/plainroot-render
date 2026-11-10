#include "text_internal.hpp"
#include "text_window_progressive_internal.hpp"

#include <hb-ot.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

namespace plainroot::render::prototype {
namespace {

using Clock = std::chrono::steady_clock;
constexpr std::size_t kMaximumBoundaryWindowBytes = 64 * 1024;

struct HbFontCloser final {
  void operator()(hb_font_t *font) const noexcept {
    if (font != nullptr)
      hb_font_destroy(font);
  }
};
using HbFont = std::unique_ptr<hb_font_t, HbFontCloser>;

bool analyze_printable_ascii_paragraph(
    const char *source, std::size_t length,
    PrintableAsciiParagraphSummary *summary) {
  if (source == nullptr || summary == nullptr || length == 0)
    return false;
  const bool starts_with_ascii_letter =
      (source[0] >= 'A' && source[0] <= 'Z') ||
      (source[0] >= 'a' && source[0] <= 'z');
  if (!starts_with_ascii_letter)
    return false;
  PrintableAsciiParagraphSummary analyzed;
  analyzed.paragraph_byte_length = length;
  analyzed.starts_with_ascii_letter = true;
  for (std::size_t index = 0; index < length; ++index) {
    const auto value = static_cast<unsigned char>(source[index]);
    if (value < 0x20 || value > 0x7e)
      return false;
    const std::size_t bit = value - 0x20;
    analyzed.printable_characters[bit / 64] |=
        std::uint64_t{1} << (bit % 64);
  }
  *summary = analyzed;
  return true;
}

bool summary_character_set(const PrintableAsciiParagraphSummary &summary,
                           std::array<bool, 95> *present) {
  constexpr std::uint64_t kUsedLastWordBits = (std::uint64_t{1} << 31) - 1;
  if (present == nullptr || summary.paragraph_byte_length == 0 ||
      !summary.starts_with_ascii_letter ||
      (summary.printable_characters[1] & ~kUsedLastWordBits) != 0)
    return false;
  present->fill(false);
  bool any_character = false;
  for (std::size_t bit = 0; bit < present->size(); ++bit) {
    (*present)[bit] =
        (summary.printable_characters[bit / 64] &
         (std::uint64_t{1} << (bit % 64))) != 0;
    any_character = any_character || (*present)[bit];
  }
  return any_character;
}

bool printable_ascii_slice(const char *source, std::size_t length,
                           const std::array<bool, 95> &summary_characters) {
  if (source == nullptr || length == 0)
    return false;
  for (std::size_t index = 0; index < length; ++index) {
    const auto value = static_cast<unsigned char>(source[index]);
    if (value < 0x20 || value > 0x7e ||
        !summary_characters[value - 0x20])
      return false;
  }
  return true;
}

std::size_t select_covering_font(const plainroot_render_text_context *context,
                                 const std::array<bool, 95> &present) {
  for (std::size_t index = 0; index < context->fonts.size(); ++index) {
    const auto &font_data = *context->fonts[index];
    HbFont font(hb_font_create(font_data.face));
    if (font == nullptr || font.get() == hb_font_get_empty())
      continue;
    hb_ot_font_set_funcs(font.get());
    bool covers = true;
    for (std::size_t offset = 0; offset < present.size(); ++offset) {
      if (!present[offset])
        continue;
      hb_codepoint_t glyph = 0;
      if (!hb_font_get_nominal_glyph(
              font.get(), static_cast<hb_codepoint_t>(offset + 0x20), &glyph) ||
          glyph == 0) {
        covers = false;
        break;
      }
    }
    if (covers)
      return index;
  }
  return std::numeric_limits<std::size_t>::max();
}

} // namespace

static ProgressiveWindowResult
shape_progressive_ascii_visual_window_from_slice_impl(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t paragraph_byte_base,
    const PrintableAsciiParagraphSummary &summary,
    std::uint64_t source_slice_byte_offset,
    std::uint64_t anchor_byte_offset, std::uint32_t anchor_affinity,
    float extent_before, float extent_after, std::size_t output_budget_bytes,
    std::size_t paragraph_scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes, bool validate_source_slice);

ProgressiveWindowResult shape_progressive_ascii_visual_window(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t document_byte_base, std::size_t anchor_byte_offset,
    std::uint32_t anchor_affinity, float extent_before, float extent_after,
    std::size_t output_budget_bytes, std::size_t paragraph_scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes) {
  ProgressiveWindowResult progressive;
  if (context == nullptr || context->fonts.empty() || options == nullptr ||
      options->struct_size != sizeof(*options) || options->utf8 == nullptr ||
      options->utf8_length == 0 || options->utf8_length > INT_MAX ||
      options->direction != PLAINROOT_RENDER_TEXT_LTR ||
      output_budget_bytes == 0 || paragraph_scratch_budget_bytes == 0 ||
      shaping_work_budget_bytes == 0 ||
      anchor_affinity < PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING ||
      anchor_affinity > PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING ||
      !std::isfinite(extent_before) || !std::isfinite(extent_after) ||
      extent_before < 0.0F || extent_after < 0.0F ||
      !std::isfinite(options->font_size) || options->font_size <= 0.0F ||
      options->font_size > 4096.0F ||
      document_byte_base >
          std::numeric_limits<std::uint64_t>::max() - options->utf8_length ||
      anchor_byte_offset < document_byte_base ||
      anchor_byte_offset > document_byte_base + options->utf8_length)
    return progressive;
  PrintableAsciiParagraphSummary summary;
  const auto analysis_started = Clock::now();
  if (!analyze_printable_ascii_paragraph(options->utf8,
                                         options->utf8_length, &summary)) {
    progressive.window.status = Status::unsupported_visual_runs;
    return progressive;
  }
  const double analysis_ms = std::chrono::duration<double, std::milli>(
                                 Clock::now() - analysis_started)
                                 .count();
  progressive = shape_progressive_ascii_visual_window_from_slice_impl(
      context, options, document_byte_base, summary, 0,
      anchor_byte_offset, anchor_affinity, extent_before, extent_after,
      output_budget_bytes, paragraph_scratch_budget_bytes,
      shaping_work_budget_bytes, false);
  progressive.source_bytes_scanned = options->utf8_length;
  progressive.source_analysis_ms += analysis_ms;
  return progressive;
}

static ProgressiveWindowResult
shape_progressive_ascii_visual_window_from_slice_impl(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t paragraph_byte_base,
    const PrintableAsciiParagraphSummary &summary,
    std::uint64_t source_slice_byte_offset,
    std::uint64_t anchor_byte_offset, std::uint32_t anchor_affinity,
    float extent_before, float extent_after, std::size_t output_budget_bytes,
    std::size_t paragraph_scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes, bool validate_source_slice) {
  ProgressiveWindowResult progressive;
  auto &result = progressive.window;
  result.anchor_document_byte_offset = anchor_byte_offset;
  result.anchor_affinity = anchor_affinity;

  if (context == nullptr || context->fonts.empty() || options == nullptr ||
      options->struct_size != sizeof(*options) || options->utf8 == nullptr ||
      options->utf8_length == 0 || options->utf8_length > INT_MAX ||
      options->direction != PLAINROOT_RENDER_TEXT_LTR ||
      output_budget_bytes == 0 || paragraph_scratch_budget_bytes == 0 ||
      shaping_work_budget_bytes == 0 ||
      anchor_affinity < PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING ||
      anchor_affinity > PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING ||
      !std::isfinite(extent_before) || !std::isfinite(extent_after) ||
      extent_before < 0.0F || extent_after < 0.0F ||
      !std::isfinite(options->font_size) || options->font_size <= 0.0F ||
      options->font_size > 4096.0F ||
      source_slice_byte_offset > summary.paragraph_byte_length ||
      options->utf8_length >
          summary.paragraph_byte_length - source_slice_byte_offset ||
      paragraph_byte_base > std::numeric_limits<std::uint64_t>::max() -
                                summary.paragraph_byte_length ||
      source_slice_byte_offset >
          std::numeric_limits<std::uint64_t>::max() - paragraph_byte_base ||
      source_slice_byte_offset + options->utf8_length >
          std::numeric_limits<std::uint64_t>::max() - paragraph_byte_base)
    return progressive;

  const std::uint64_t document_byte_base =
      paragraph_byte_base + source_slice_byte_offset;
  const std::uint64_t slice_document_end =
      document_byte_base + options->utf8_length;
  if (anchor_byte_offset < document_byte_base ||
      anchor_byte_offset > slice_document_end)
    return progressive;

  const auto analysis_started = Clock::now();
  std::array<bool, 95> present{};
  if (!summary_character_set(summary, &present) ||
      (validate_source_slice &&
       !printable_ascii_slice(options->utf8, options->utf8_length, present))) {
    result.status = Status::unsupported_visual_runs;
    return progressive;
  }
  const auto font_index = select_covering_font(context, present);
  if (font_index == std::numeric_limits<std::size_t>::max()) {
    result.status = Status::unsupported_font_set;
    return progressive;
  }

  const std::size_t anchor_local =
      static_cast<std::size_t>(anchor_byte_offset - document_byte_base);
  constexpr std::size_t kBytesPerBoundary = sizeof(std::uint32_t);
  const std::size_t boundary_capacity =
      std::min(2 * kMaximumBoundaryWindowBytes + 1,
               paragraph_scratch_budget_bytes / kBytesPerBoundary);
  if (boundary_capacity < 18) {
    result.status = Status::resource_limit;
    return progressive;
  }
  const std::size_t left_limit = (boundary_capacity - 1) / 2;
  const std::size_t right_limit = boundary_capacity - left_limit - 1;
  const std::size_t first_byte =
      anchor_local > left_limit ? anchor_local - left_limit : 0;
  const std::size_t last_byte = std::min<std::size_t>(
      options->utf8_length,
      anchor_local + std::min<std::size_t>(options->utf8_length - anchor_local,
                                           right_limit));
  std::vector<std::uint32_t> graphemes;
  try {
    graphemes.reserve(last_byte - first_byte + 1);
    for (std::size_t offset = first_byte; offset <= last_byte; ++offset)
      graphemes.push_back(static_cast<std::uint32_t>(offset));
  } catch (...) {
    result.status = Status::resource_limit;
    return progressive;
  }

  detail::Run run;
  run.first = 0;
  run.end = options->utf8_length;
  run.byte_start = 0;
  run.byte_end = options->utf8_length;
  run.direction = PLAINROOT_RENDER_TEXT_LTR;
  run.script_tag = hb_script_to_iso15924_tag(HB_SCRIPT_LATIN);
  run.font_index = font_index;

  const auto window_started = Clock::now();
  const double preparation_ms =
      std::chrono::duration<double, std::milli>(window_started - analysis_started)
          .count();
  progressive = shape_progressive_run_window(
      context, options, document_byte_base, anchor_local, anchor_affinity,
      extent_before, extent_after, run, graphemes, first_byte == 0,
      last_byte == options->utf8_length, output_budget_bytes,
      paragraph_scratch_budget_bytes, shaping_work_budget_bytes, 0, 0, 0);
  progressive.source_bytes_scanned =
      validate_source_slice ? options->utf8_length : 0;
  progressive.source_analysis_ms = preparation_ms;
  progressive.used_bounded_ascii_path = true;
  return progressive;
}

ProgressiveWindowResult shape_progressive_ascii_visual_window_from_slice(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t paragraph_byte_base,
    const PrintableAsciiParagraphSummary &summary,
    std::uint64_t source_slice_byte_offset,
    std::uint64_t anchor_byte_offset, std::uint32_t anchor_affinity,
    float extent_before, float extent_after, std::size_t output_budget_bytes,
    std::size_t paragraph_scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes) {
  return shape_progressive_ascii_visual_window_from_slice_impl(
      context, options, paragraph_byte_base, summary, source_slice_byte_offset,
      anchor_byte_offset, anchor_affinity, extent_before, extent_after,
      output_budget_bytes, paragraph_scratch_budget_bytes,
      shaping_work_budget_bytes, true);
}

} // namespace plainroot::render::prototype
