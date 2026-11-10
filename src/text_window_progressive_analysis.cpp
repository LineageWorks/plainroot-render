#include "text_internal.hpp"
#include "text_window_progressive_internal.hpp"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string_view>
#include <vector>

namespace plainroot::render::prototype {
namespace {

using Clock = std::chrono::steady_clock;
using detail::add_bytes;
using detail::Codepoint;
using detail::grapheme_boundaries;
using detail::vector_capacity_bytes;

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
      sizeof(Codepoint), sizeof(FriBidiChar), 3 * sizeof(std::uint32_t),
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
    if (!add_bytes(capacity, capacity_bytes)) return false;
  return true;
}

}  // namespace

void analyze_progressive_visual_paragraph(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t document_byte_base,
    std::size_t paragraph_scratch_budget_bytes,
    ProgressiveParagraphAnalysis *analysis) noexcept {
  if (analysis == nullptr) return;
  *analysis = ProgressiveParagraphAnalysis{};
  try {
    if (context == nullptr || context->fonts.empty() || options == nullptr ||
        options->struct_size != sizeof(*options) || options->utf8 == nullptr ||
        options->utf8_length == 0 || options->utf8_length > INT_MAX ||
        paragraph_scratch_budget_bytes == 0 ||
        (options->direction != PLAINROOT_RENDER_TEXT_LTR &&
         options->direction != PLAINROOT_RENDER_TEXT_RTL) ||
        !std::isfinite(options->font_size) || options->font_size <= 0.0F ||
        options->font_size > 4096.0F ||
        document_byte_base >
            std::numeric_limits<std::uint64_t>::max() - options->utf8_length)
      return;

    analysis->context = context;
    analysis->options = *options;
    analysis->has_language = options->language != nullptr;
    if (analysis->has_language) analysis->language = options->language;
    // The copied C options do not retain the caller's language pointer. A
    // stable pointer is formed locally for each synchronous shaping request.
    analysis->options.language = nullptr;
    analysis->document_byte_base = document_byte_base;
    analysis->source_byte_length = options->utf8_length;

    if (options->utf8_length > paragraph_scratch_budget_bytes) {
      analysis->status = Status::resource_limit;
      analysis->peak_analysis_scratch_bytes = options->utf8_length;
      return;
    }

    const auto decode_started = Clock::now();
    std::size_t codepoint_count = 0;
    std::size_t utf16_unit_count = 0;
    if (!detail::count_utf8_codepoints(options->utf8, options->utf8_length,
                                       &codepoint_count, &utf16_unit_count)) {
      analysis->status = Status::bidi_analysis_failed;
      return;
    }
    analysis->source_bytes_scanned = options->utf8_length;

    std::size_t exact_analysis_bound = 0;
    if (!paragraph_analysis_scratch_upper_bound(codepoint_count,
                                                utf16_unit_count,
                                                &exact_analysis_bound) ||
        exact_analysis_bound > paragraph_scratch_budget_bytes) {
      analysis->status = Status::resource_limit;
      analysis->peak_analysis_scratch_bytes = exact_analysis_bound;
      return;
    }
    if (!reserve_analysis_storage(
            codepoint_count, &analysis->codepoints, &analysis->logical,
            &analysis->graphemes, &analysis->script_scratch,
            &analysis->retained_scratch_bytes) ||
        analysis->retained_scratch_bytes > paragraph_scratch_budget_bytes) {
      analysis->status = Status::resource_limit;
      analysis->peak_analysis_scratch_bytes =
          analysis->retained_scratch_bytes;
      return;
    }

    if (!detail::decode_utf8(options->utf8, options->utf8_length,
                             codepoint_count, &analysis->codepoints,
                             &analysis->logical) ||
        !grapheme_boundaries(
            std::string_view(options->utf8, options->utf8_length),
            &analysis->graphemes)) {
      analysis->status = Status::bidi_analysis_failed;
      return;
    }
    analysis->paragraph_decode_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - decode_started)
            .count();

    const auto bidi_started = Clock::now();
    std::size_t bidi_peak_scratch_bytes = analysis->retained_scratch_bytes;
    const auto bidi_status = build_progressive_runs_icu(
        analysis->logical, analysis->codepoints, options->direction,
        options->script_tag, &analysis->script_scratch, &analysis->runs,
        paragraph_scratch_budget_bytes, analysis->retained_scratch_bytes,
        &bidi_peak_scratch_bytes);
    analysis->peak_analysis_scratch_bytes = bidi_peak_scratch_bytes;
    if (bidi_status != IcuBidiStatus::ok) {
      analysis->status = bidi_status == IcuBidiStatus::resource_limit
                             ? Status::resource_limit
                             : Status::bidi_analysis_failed;
      return;
    }
    analysis->bidi_itemization_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - bidi_started)
            .count();

    analysis->retained_scratch_bytes = 0;
    const std::size_t capacities[] = {
        vector_capacity_bytes(analysis->codepoints),
        vector_capacity_bytes(analysis->logical),
        vector_capacity_bytes(analysis->graphemes),
        vector_capacity_bytes(analysis->runs),
        vector_capacity_bytes(analysis->script_scratch),
    };
    bool capacity_overflow = false;
    for (const auto capacity : capacities)
      capacity_overflow |=
          !add_bytes(capacity, &analysis->retained_scratch_bytes);
    analysis->peak_analysis_scratch_bytes = std::max(
        analysis->peak_analysis_scratch_bytes,
        analysis->retained_scratch_bytes);
    if (capacity_overflow ||
        analysis->peak_analysis_scratch_bytes >
            paragraph_scratch_budget_bytes) {
      analysis->status = Status::resource_limit;
      return;
    }

    std::size_t run_map_bytes = 0;
    if (!add_array_bytes(analysis->codepoints.size(), sizeof(std::uint32_t),
                         &run_map_bytes) ||
        run_map_bytes > paragraph_scratch_budget_bytes -
                            analysis->retained_scratch_bytes) {
      analysis->status = Status::resource_limit;
      analysis->peak_analysis_scratch_bytes = std::max(
          analysis->peak_analysis_scratch_bytes,
          analysis->retained_scratch_bytes + run_map_bytes);
      return;
    }
    analysis->run_index_by_codepoint.reserve(analysis->codepoints.size());
    analysis->run_index_by_codepoint.resize(
        analysis->codepoints.size(), UINT32_MAX);
    for (std::size_t run_index = 0; run_index < analysis->runs.size();
         ++run_index) {
      const auto &run = analysis->runs[run_index];
      const std::size_t first = run.first_and_direction & 0x7fffffffU;
      const std::size_t end = run.end;
      if (first >= end || end > analysis->run_index_by_codepoint.size() ||
          run_index > UINT32_MAX) {
        analysis->status = Status::bidi_analysis_failed;
        return;
      }
      for (std::size_t index = first; index < end; ++index) {
        auto &mapped_run = analysis->run_index_by_codepoint[index];
        if (mapped_run != UINT32_MAX) {
          analysis->status = Status::bidi_analysis_failed;
          return;
        }
        mapped_run = static_cast<std::uint32_t>(run_index);
      }
    }
    if (std::find(analysis->run_index_by_codepoint.begin(),
                  analysis->run_index_by_codepoint.end(), UINT32_MAX) !=
        analysis->run_index_by_codepoint.end()) {
      analysis->status = Status::bidi_analysis_failed;
      return;
    }
    const auto map_capacity_bytes =
        vector_capacity_bytes(analysis->run_index_by_codepoint);
    if (!add_bytes(map_capacity_bytes, &analysis->retained_scratch_bytes)) {
      analysis->status = Status::resource_limit;
      return;
    }
    analysis->peak_analysis_scratch_bytes = std::max(
        analysis->peak_analysis_scratch_bytes,
        analysis->retained_scratch_bytes);
    if (analysis->peak_analysis_scratch_bytes >
        paragraph_scratch_budget_bytes) {
      analysis->status = Status::resource_limit;
      return;
    }
    analysis->status = Status::ok;
  } catch (...) {
    analysis->status = Status::resource_limit;
  }
}

}  // namespace plainroot::render::prototype
