#include "text_internal.hpp"
#include "text_window_progressive_internal.hpp"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

namespace plainroot::render::prototype {

using Clock = std::chrono::steady_clock;
using detail::add_bytes;
using detail::Codepoint;
using detail::grapheme_boundaries;
using detail::vector_capacity_bytes;

namespace {

bool add_array_bytes(std::size_t count, std::size_t element_size,
                     std::size_t *total) {
  return total != nullptr &&
         (element_size == 0 ||
          count <= std::numeric_limits<std::size_t>::max() / element_size) &&
         add_bytes(count * element_size, total);
}

bool paragraph_analysis_scratch_upper_bound(std::size_t codepoint_count,
                                            std::size_t utf16_unit_count,
                                            std::size_t *bytes) {
  if (bytes == nullptr || codepoint_count == 0 || utf16_unit_count == 0 ||
      codepoint_count == std::numeric_limits<std::size_t>::max())
    return false;
  *bytes = 0;
  const std::size_t codepoint_arrays[] = {
      sizeof(Codepoint), sizeof(FriBidiChar), 2 * sizeof(std::uint32_t),
  };
  for (const auto element_size : codepoint_arrays)
    if (!add_array_bytes(codepoint_count, element_size, bytes)) return false;
  if (!add_array_bytes(codepoint_count + 1, sizeof(std::uint32_t), bytes) ||
      !add_array_bytes(utf16_unit_count, sizeof(std::int32_t), bytes) ||
      !add_array_bytes(utf16_unit_count, sizeof(std::uint16_t), bytes) ||
      !add_array_bytes(utf16_unit_count, 32, bytes) ||
      !add_bytes(64 * 1024, bytes))
    return false;
  return true;
}

bool reserve_analysis_storage(
    std::size_t codepoint_count,
    std::vector<Codepoint> *codepoints,
    std::vector<FriBidiChar> *logical, std::vector<std::uint32_t> *graphemes,
    std::vector<std::uint32_t> *script_scratch, std::size_t *capacity_bytes) {
  if (codepoint_count == 0 || codepoints == nullptr || logical == nullptr ||
      graphemes == nullptr || script_scratch == nullptr ||
      capacity_bytes == nullptr)
    return false;
  try {
    codepoints->reserve(codepoint_count);
    logical->reserve(codepoint_count);
    graphemes->reserve(codepoint_count + 1);
    script_scratch->reserve(codepoint_count);
  } catch (...) {
    return false;
  }

  *capacity_bytes = 0;
  const std::size_t capacities[] = {
      vector_capacity_bytes(*codepoints),
      vector_capacity_bytes(*logical),
      vector_capacity_bytes(*graphemes),
      vector_capacity_bytes(*script_scratch),
  };
  for (const auto capacity : capacities)
    if (!add_bytes(capacity, capacity_bytes))
      return false;
  return true;
}

}  // namespace

ProgressiveWindowResult shape_progressive_visual_window(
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
  try {
    if (context == nullptr || context->fonts.empty() || options == nullptr ||
        options->struct_size != sizeof(*options) || options->utf8 == nullptr ||
        options->utf8_length == 0 || options->utf8_length > INT_MAX ||
        output_budget_bytes == 0 || paragraph_scratch_budget_bytes == 0 ||
        shaping_work_budget_bytes == 0 ||
        (anchor_affinity != PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING &&
         anchor_affinity != PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING) ||
        !std::isfinite(extent_before) || !std::isfinite(extent_after) ||
        extent_before < 0.0F || extent_after < 0.0F ||
        (options->direction != PLAINROOT_RENDER_TEXT_LTR &&
         options->direction != PLAINROOT_RENDER_TEXT_RTL) ||
        !std::isfinite(options->font_size) || options->font_size <= 0.0F ||
        options->font_size > 4096.0F ||
        document_byte_base >
            std::numeric_limits<std::uint64_t>::max() - options->utf8_length ||
        anchor_byte_offset < document_byte_base ||
        anchor_byte_offset > document_byte_base + options->utf8_length)
      return progressive;

    if (options->utf8_length > paragraph_scratch_budget_bytes) {
      result.status = Status::resource_limit;
      result.paragraph_scratch_bytes_estimate = options->utf8_length;
      return progressive;
    }

    std::vector<Codepoint> codepoints;
    std::vector<FriBidiChar> logical;
    std::vector<std::uint32_t> graphemes;
    std::vector<ProgressiveRunRef> runs;
    std::vector<std::uint32_t> script_scratch;
    const auto decode_started = Clock::now();
    std::size_t codepoint_count = 0;
    std::size_t utf16_unit_count = 0;
    if (!detail::count_utf8_codepoints(options->utf8, options->utf8_length,
                                       &codepoint_count, &utf16_unit_count)) {
      result.status = Status::bidi_analysis_failed;
      return progressive;
    }
    progressive.source_bytes_scanned = options->utf8_length;
    std::size_t exact_analysis_bound = 0;
    if (!paragraph_analysis_scratch_upper_bound(codepoint_count,
                                                utf16_unit_count,
                                                &exact_analysis_bound) ||
        exact_analysis_bound > paragraph_scratch_budget_bytes) {
      result.status = Status::resource_limit;
      result.paragraph_scratch_bytes_estimate = exact_analysis_bound;
      return progressive;
    }
    std::size_t base_scratch = 0;
    if (!reserve_analysis_storage(codepoint_count, &codepoints, &logical,
                                  &graphemes, &script_scratch,
                                  &base_scratch) ||
        base_scratch > paragraph_scratch_budget_bytes) {
      result.status = Status::resource_limit;
      result.paragraph_scratch_bytes_estimate = base_scratch;
      return progressive;
    }

    if (!detail::decode_utf8(options->utf8, options->utf8_length,
                             codepoint_count, &codepoints, &logical)) {
      result.status = Status::bidi_analysis_failed;
      return progressive;
    }
    if (!grapheme_boundaries(
            std::string_view(options->utf8, options->utf8_length),
            &graphemes)) {
      result.status = Status::bidi_analysis_failed;
      return progressive;
    }
    result.paragraph_decode_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - decode_started)
            .count();

    const std::size_t anchor_local =
        static_cast<std::size_t>(anchor_byte_offset - document_byte_base);
    const auto anchor_boundary =
        std::lower_bound(graphemes.begin(), graphemes.end(), anchor_local);
    if (anchor_boundary == graphemes.end() || *anchor_boundary != anchor_local)
      return progressive;
    const auto bidi_started = Clock::now();
    std::size_t bidi_peak_scratch_bytes = base_scratch;
    const auto bidi_status = build_progressive_runs_icu(
        logical, codepoints, options->direction, options->script_tag,
        &script_scratch, &runs,
        paragraph_scratch_budget_bytes, base_scratch,
        &bidi_peak_scratch_bytes);
    result.paragraph_scratch_bytes_estimate = bidi_peak_scratch_bytes;
    if (bidi_status != IcuBidiStatus::ok) {
      result.status = bidi_status == IcuBidiStatus::resource_limit
                          ? Status::resource_limit
                          : Status::bidi_analysis_failed;
      return progressive;
    }
    result.bidi_itemization_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - bidi_started)
            .count();
    base_scratch = 0;
    const std::size_t capacities[] = {
        vector_capacity_bytes(codepoints),
        vector_capacity_bytes(logical),
        vector_capacity_bytes(graphemes),
        vector_capacity_bytes(runs),
        vector_capacity_bytes(script_scratch),
    };
    bool capacity_overflow = false;
    for (const auto capacity : capacities)
      capacity_overflow |= !add_bytes(capacity, &base_scratch);
    result.paragraph_scratch_bytes_estimate =
        std::max(bidi_peak_scratch_bytes, base_scratch);
    if (capacity_overflow || base_scratch > paragraph_scratch_budget_bytes) {
      result.status = Status::resource_limit;
      return progressive;
    }
    const auto progressive_started = Clock::now();
    auto shaped = shape_progressive_visual_runs(
        context, options, document_byte_base, anchor_local, anchor_affinity,
        extent_before, extent_after, runs, codepoints, logical, script_scratch,
        options->utf8_length, graphemes, output_budget_bytes,
        paragraph_scratch_budget_bytes, shaping_work_budget_bytes, base_scratch);
    shaped.window.paragraph_scratch_bytes_estimate = std::max(
        shaped.window.paragraph_scratch_bytes_estimate,
        bidi_peak_scratch_bytes);
    shaped.source_bytes_scanned = progressive.source_bytes_scanned;
    shaped.window.paragraph_decode_ms = result.paragraph_decode_ms;
    shaped.window.bidi_itemization_ms = result.bidi_itemization_ms;
    shaped.progressive_window_ms = std::chrono::duration<double, std::milli>(
                                       Clock::now() - progressive_started)
                                       .count();
    return shaped;
  } catch (...) {
    result.status = Status::resource_limit;
    result.fragments.clear();
    result.carets.clear();
    return progressive;
  }
}

} // namespace plainroot::render::prototype
