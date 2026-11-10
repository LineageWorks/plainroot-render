#include "text_window_prototype.hpp"
#include "text_window_internal.hpp"

#include "text_font_fallback.hpp"
#include "text_internal.hpp"

#include <fribidi.h>
#include <hb-ot.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <utility>

namespace plainroot::render::prototype {
using Clock = std::chrono::steady_clock;
using namespace detail;

Result
shape_logical_range(const plainroot_render_text_context *context,
                    const plainroot_render_text_layout_options_v1 *options,
                    std::uint64_t document_byte_base, std::size_t range_start,
                    std::size_t range_end, std::size_t output_budget_bytes,
                    std::size_t paragraph_scratch_budget_bytes) {
  Result result;
  try {
    if (context == nullptr || options == nullptr ||
        options->struct_size != sizeof(*options) || options->utf8 == nullptr ||
        options->utf8_length > static_cast<std::uint32_t>(INT_MAX) ||
        range_start >= range_end || range_end > options->utf8_length ||
        output_budget_bytes == 0 || paragraph_scratch_budget_bytes == 0 ||
        document_byte_base >
            std::numeric_limits<std::uint64_t>::max() - options->utf8_length ||
        (options->direction != PLAINROOT_RENDER_TEXT_LTR &&
         options->direction != PLAINROOT_RENDER_TEXT_RTL) ||
        !std::isfinite(options->font_size) || options->font_size <= 0.0F ||
        options->font_size > 4096.0F)
      return result;
    if (context->fonts.size() != 1) {
      result.status = Status::unsupported_font_set;
      return result;
    }
    if (range_end - range_start > output_budget_bytes) {
      result.status = Status::resource_limit;
      return result;
    }

    const auto decode_started = Clock::now();
    std::vector<Codepoint> codepoints;
    std::vector<FriBidiChar> logical;
    std::size_t codepoint_count = 0;
    if (!count_utf8_codepoints(options->utf8, options->utf8_length,
                               &codepoint_count) ||
        !decode_utf8(options->utf8, options->utf8_length, codepoint_count,
                     &codepoints, &logical)) {
      result.status = Status::bidi_analysis_failed;
      return result;
    }
    result.paragraph_decode_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - decode_started)
            .count();
    const auto bidi_started = Clock::now();
    const auto is_codepoint_boundary = [&](std::size_t byte_offset) {
      if (byte_offset == options->utf8_length)
        return true;
      const auto found =
          std::lower_bound(codepoints.begin(), codepoints.end(), byte_offset,
                           [](const Codepoint &codepoint, std::size_t offset) {
                             return codepoint.byte_start < offset;
                           });
      return found != codepoints.end() && found->byte_start == byte_offset;
    };
    if (!is_codepoint_boundary(range_start) ||
        !is_codepoint_boundary(range_end))
      return result;
    const auto count = static_cast<FriBidiStrIndex>(logical.size());
    std::vector<FriBidiStrIndex> logical_to_visual;
    std::vector<FriBidiLevel> levels;
    try {
      logical_to_visual.resize(logical.size());
      levels.resize(logical.size());
    } catch (...) {
      result.status = Status::resource_limit;
      return result;
    }
    FriBidiParType base_direction =
        options->direction == PLAINROOT_RENDER_TEXT_RTL ? FRIBIDI_PAR_RTL
                                                        : FRIBIDI_PAR_LTR;
    if (fribidi_log2vis(logical.data(), count, &base_direction, nullptr,
                        logical_to_visual.data(), nullptr,
                        levels.data()) == 0) {
      result.status = Status::bidi_analysis_failed;
      return result;
    }

    std::vector<Run> runs;
    std::vector<std::uint32_t> script_scratch;
    std::size_t required_run_bytes = 0;
    if (!append_script_runs(
            codepoints, logical, logical_to_visual, levels,
            options->utf8_length, options->script_tag, &runs, &script_scratch,
            std::numeric_limits<std::size_t>::max(), &required_run_bytes)) {
      result.status = Status::bidi_analysis_failed;
      return result;
    }
    result.bidi_itemization_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - bidi_started)
            .count();
    result.paragraph_scratch_bytes_estimate =
        codepoints.capacity() * sizeof(Codepoint) +
        logical.capacity() * sizeof(FriBidiChar) +
        logical_to_visual.capacity() * sizeof(FriBidiStrIndex) +
        levels.capacity() * sizeof(FriBidiLevel) +
        runs.capacity() * sizeof(Run) +
        script_scratch.capacity() * sizeof(std::uint32_t);
    if (result.paragraph_scratch_bytes_estimate >
        paragraph_scratch_budget_bytes) {
      result.status = Status::resource_limit;
      return result;
    }

    const auto shape_started = Clock::now();
    std::size_t retained_bytes = 0;
    for (std::size_t index = 0; index < runs.size(); ++index) {
      const auto &run = runs[index];
      const std::size_t item_start =
          std::max(range_start, static_cast<std::size_t>(run.byte_start));
      const std::size_t item_end =
          std::min(range_end, static_cast<std::size_t>(run.byte_end));
      if (item_start >= item_end)
        continue;
      const std::size_t item_bytes = item_end - item_start;
      if (item_bytes > output_budget_bytes - retained_bytes) {
        result.status = Status::resource_limit;
        result.fragments.clear();
        return result;
      }
      auto layout = shape_item(context, options, item_start, item_end,
                               run.direction, run.script_tag);
      if (!layout) {
        result.status = Status::shaping_failed;
        result.fragments.clear();
        return result;
      }
      const std::size_t glyph_count = layout->glyphs.size();
      const std::size_t glyph_bytes =
          glyph_count * (sizeof(plainroot_render_text_glyph_v1) +
                         sizeof(std::size_t) + sizeof(std::uint32_t));
      if (glyph_bytes > output_budget_bytes - retained_bytes - item_bytes) {
        result.status = Status::resource_limit;
        result.fragments.clear();
        return result;
      }
      retained_bytes += item_bytes + glyph_bytes;
      result.glyph_count += glyph_count;
      result.fragments.push_back({document_byte_base + run.byte_start,
                                  document_byte_base + run.byte_end,
                                  document_byte_base + item_start,
                                  document_byte_base + item_end, run.direction,
                                  run.script_tag, index, std::move(layout)});
    }
    result.item_shaping_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - shape_started)
            .count();
    const auto caret_started = Clock::now();
    for (const auto &fragment : result.fragments) {
      const std::size_t caret_count =
          plainroot_render_text_layout_caret_stop_count_v1(
              fragment.layout.get());
      if (caret_count == 0) {
        result.status = Status::shaping_failed;
        result.fragments.clear();
        return result;
      }
      const std::size_t budget_remaining = output_budget_bytes - retained_bytes;
      if (caret_count >
          budget_remaining / sizeof(plainroot_render_text_caret_stop_data)) {
        result.status = Status::resource_limit;
        result.fragments.clear();
        return result;
      }
      retained_bytes +=
          caret_count * sizeof(plainroot_render_text_caret_stop_data);
    }
    result.caret_map_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - caret_started)
            .count();
    result.output_bytes_estimate = retained_bytes;
    result.status =
        result.fragments.empty() ? Status::invalid_request : Status::ok;
    return result;
  } catch (...) {
    result.status = Status::resource_limit;
    result.fragments.clear();
    return result;
  }
}
} // namespace plainroot::render::prototype
