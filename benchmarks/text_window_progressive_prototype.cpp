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
        anchor_affinity > PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING ||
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
    if (context->fonts.size() != 1) {
      result.status = Status::unsupported_font_set;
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
    const std::size_t anchor_cluster =
        static_cast<std::size_t>(anchor_boundary - graphemes.begin());
    const std::size_t cluster_count = graphemes.size() - 1;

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
    result.bidi_itemization_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - bidi_started)
            .count();
    if (runs.size() != 1) {
      result.status = Status::unsupported_visual_runs;
      return progressive;
    }

    std::size_t base_scratch =
        vector_capacity_bytes(codepoints) + vector_capacity_bytes(logical) +
        vector_capacity_bytes(logical_to_visual) +
        vector_capacity_bytes(levels) + vector_capacity_bytes(runs);
    if (!add_bytes(script_scratch_bytes, &base_scratch) ||
        base_scratch > paragraph_scratch_budget_bytes) {
      result.status = Status::resource_limit;
      return progressive;
    }

    const Run &run = runs.front();
    std::size_t radius = std::min<std::size_t>(8, cluster_count);
    if (radius == 0)
      radius = 1;
    std::size_t shape_work_bytes = 0;
    std::size_t previous_output_bytes = 0;
    VisualWindowResult previous_window;
    bool have_previous = false;
    const auto progressive_started = Clock::now();
    while (true) {
      const std::size_t first_cluster =
          anchor_cluster > radius ? anchor_cluster - radius : 0;
      const std::size_t last_cluster =
          radius > cluster_count - std::min(anchor_cluster, cluster_count)
              ? cluster_count
              : std::min(cluster_count, anchor_cluster + radius);
      const std::size_t item_start = graphemes[first_cluster];
      const std::size_t item_end = graphemes[last_cluster];
      VisualWindowResult current;
      bool covers_extent = false;
      bool full_run = false;
      bool budget_exceeded = false;
      if (!make_progressive_candidate_window(
              context, options, document_byte_base, anchor_local,
              anchor_affinity, extent_before, extent_after, item_start,
              item_end, run, graphemes, output_budget_bytes,
              paragraph_scratch_budget_bytes, shaping_work_budget_bytes,
              base_scratch, previous_output_bytes, &shape_work_bytes,
              &progressive.progressive_shaping_ms, &current, &covers_extent,
              &full_run, &budget_exceeded)) {
        result.status =
            budget_exceeded ? Status::resource_limit : Status::shaping_failed;
        result.fragments.clear();
        result.carets.clear();
        return progressive;
      }
      if (shape_work_bytes > shaping_work_budget_bytes) {
        result.status = Status::resource_limit;
        result.fragments.clear();
        result.carets.clear();
        return progressive;
      }
      ++progressive.expansion_iterations;
      progressive.shaped_source_bytes = shape_work_bytes;
      const bool stable = have_previous && covers_extent &&
                          progressive_windows_match(previous_window, current);
      if (stable || (full_run && covers_extent)) {
        const double paragraph_decode_ms = result.paragraph_decode_ms;
        const double bidi_itemization_ms = result.bidi_itemization_ms;
        result = std::move(current);
        result.paragraph_decode_ms = paragraph_decode_ms;
        result.bidi_itemization_ms = bidi_itemization_ms;
        progressive.stabilized_before_full_run = stable && !full_run;
        progressive.shaped_full_run = full_run;
        progressive.progressive_window_ms =
            std::chrono::duration<double, std::milli>(Clock::now() -
                                                      progressive_started)
                .count();
        return progressive;
      }
      if (first_cluster == 0 && last_cluster == cluster_count &&
          !(full_run && covers_extent)) {
        result.status = Status::shaping_failed;
        return progressive;
      }
      previous_output_bytes = current.output_bytes_estimate;
      previous_window = std::move(current);
      have_previous = true;
      const std::size_t next_radius =
          radius > cluster_count / 2 ? cluster_count : radius * 2;
      if (next_radius <= radius) {
        result.status = Status::resource_limit;
        return progressive;
      }
      radius = next_radius;
    }
  } catch (...) {
    result.status = Status::resource_limit;
    result.fragments.clear();
    result.carets.clear();
    return progressive;
  }
}

} // namespace plainroot::render::prototype
