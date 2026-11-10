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
using detail::Run;
using detail::vector_capacity_bytes;

namespace {

bool minimum_decode_scratch_bytes(std::size_t source_bytes,
                                  std::size_t *minimum_bytes) {
  if (minimum_bytes == nullptr) return false;
  constexpr std::size_t bytes_per_source_byte =
      sizeof(Codepoint) + sizeof(FriBidiChar);
  if (source_bytes > std::numeric_limits<std::size_t>::max() /
                         bytes_per_source_byte) {
    *minimum_bytes = std::numeric_limits<std::size_t>::max();
    return false;
  }
  *minimum_bytes = source_bytes * bytes_per_source_byte;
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

    std::size_t minimum_scratch_bytes = 0;
    if (!minimum_decode_scratch_bytes(options->utf8_length,
                                      &minimum_scratch_bytes) ||
        minimum_scratch_bytes > paragraph_scratch_budget_bytes) {
      result.status = Status::resource_limit;
      result.paragraph_scratch_bytes_estimate = minimum_scratch_bytes;
      return progressive;
    }

    const auto decode_started = Clock::now();
    std::vector<Codepoint> codepoints;
    std::vector<FriBidiChar> logical;
    if (!detail::decode_utf8(options->utf8, options->utf8_length, &codepoints,
                             &logical)) {
      result.status = Status::bidi_analysis_failed;
      return progressive;
    }
    progressive.source_bytes_scanned = options->utf8_length;
    std::vector<std::uint32_t> graphemes;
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
    std::vector<FriBidiStrIndex> logical_to_visual(logical.size());
    std::vector<FriBidiLevel> levels(logical.size());
    FriBidiParType base_direction =
        options->direction == PLAINROOT_RENDER_TEXT_RTL ? FRIBIDI_PAR_RTL
                                                        : FRIBIDI_PAR_LTR;
    if (fribidi_log2vis(logical.data(),
                        static_cast<FriBidiStrIndex>(logical.size()),
                        &base_direction, nullptr, logical_to_visual.data(),
                        nullptr, levels.data()) == 0) {
      result.status = Status::bidi_analysis_failed;
      return progressive;
    }
    std::vector<Run> runs;
    std::size_t script_scratch_bytes = 0;
    if (!detail::append_script_runs(codepoints, logical_to_visual, levels,
                                    options->script_tag, &runs,
                                    &script_scratch_bytes)) {
      result.status = Status::bidi_analysis_failed;
      return progressive;
    }
    if (!detail::assign_fallback_fonts(context, logical, &runs)) {
      result.status = Status::shaping_failed;
      return progressive;
    }
    result.bidi_itemization_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - bidi_started)
            .count();
    std::size_t base_scratch =
        vector_capacity_bytes(codepoints) + vector_capacity_bytes(logical) +
        vector_capacity_bytes(logical_to_visual) +
        vector_capacity_bytes(levels) + vector_capacity_bytes(runs);
    if (!add_bytes(script_scratch_bytes, &base_scratch) ||
        base_scratch > paragraph_scratch_budget_bytes) {
      result.status = Status::resource_limit;
      return progressive;
    }
    const auto progressive_started = Clock::now();
    auto shaped = shape_progressive_visual_runs(
        context, options, document_byte_base, anchor_local, anchor_affinity,
        extent_before, extent_after, runs, graphemes, output_budget_bytes,
        paragraph_scratch_budget_bytes, shaping_work_budget_bytes,
        base_scratch);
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
