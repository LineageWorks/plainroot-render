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

bool printable_ascii_source(const char *source, std::size_t length,
                            std::array<bool, 95> *present) {
  if (source == nullptr || present == nullptr || length == 0)
    return false;
  const bool starts_with_ascii_letter =
      (source[0] >= 'A' && source[0] <= 'Z') ||
      (source[0] >= 'a' && source[0] <= 'z');
  if (!starts_with_ascii_letter)
    return false;
  present->fill(false);
  for (std::size_t index = 0; index < length; ++index) {
    const auto value = static_cast<unsigned char>(source[index]);
    if (value < 0x20 || value > 0x7e)
      return false;
    (*present)[value - 0x20] = true;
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

ProgressiveWindowResult shape_progressive_ascii_visual_window(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t document_byte_base, std::size_t anchor_byte_offset,
    std::uint32_t anchor_affinity, float extent_before, float extent_after,
    std::size_t output_budget_bytes, std::size_t paragraph_scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes) {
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

  const auto analysis_started = Clock::now();
  std::array<bool, 95> present{};
  if (!printable_ascii_source(options->utf8, options->utf8_length, &present)) {
    result.status = Status::unsupported_visual_runs;
    return progressive;
  }
  progressive.source_bytes_scanned = options->utf8_length;
  const auto font_index = select_covering_font(context, present);
  progressive.source_analysis_ms =
      std::chrono::duration<double, std::milli>(Clock::now() - analysis_started)
          .count();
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
  progressive = shape_progressive_run_window(
      context, options, document_byte_base, anchor_local, anchor_affinity,
      extent_before, extent_after, run, graphemes, first_byte == 0,
      last_byte == options->utf8_length, output_budget_bytes,
      paragraph_scratch_budget_bytes, shaping_work_budget_bytes, 0, 0, 0);
  progressive.source_bytes_scanned = options->utf8_length;
  progressive.source_analysis_ms = std::chrono::duration<double, std::milli>(
                                       window_started - analysis_started)
                                       .count();
  progressive.used_bounded_ascii_path = true;
  return progressive;
}

} // namespace plainroot::render::prototype
