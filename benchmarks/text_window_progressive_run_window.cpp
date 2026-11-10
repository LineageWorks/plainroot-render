#include "text_window_progressive_internal.hpp"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <limits>
#include <utility>

namespace plainroot::render::prototype {
namespace {

using Clock = std::chrono::steady_clock;
using detail::vector_capacity_bytes;

} // namespace

ProgressiveWindowResult shape_progressive_run_window(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t document_byte_base, std::size_t anchor_local,
    std::uint32_t anchor_affinity, float extent_before, float extent_after,
    const detail::Run &run, const std::vector<std::uint32_t> &graphemes,
    bool graphemes_reach_run_start, bool graphemes_reach_run_end,
    std::size_t output_budget_bytes, std::size_t scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes, std::size_t base_scratch_bytes,
    std::size_t persistent_output_bytes, std::size_t initial_work_bytes) {
  ProgressiveWindowResult progressive;
  auto &result = progressive.window;
  result.anchor_document_byte_offset = document_byte_base + anchor_local;
  result.anchor_affinity = anchor_affinity;

  if (graphemes.size() < 2) {
    result.status = Status::shaping_failed;
    return progressive;
  }

  const auto run_start =
      graphemes_reach_run_start
          ? std::lower_bound(graphemes.begin(), graphemes.end(), run.byte_start)
          : graphemes.begin();
  const auto run_end =
      graphemes_reach_run_end
          ? std::lower_bound(graphemes.begin(), graphemes.end(), run.byte_end)
          : std::prev(graphemes.end());
  const auto anchor =
      std::lower_bound(graphemes.begin(), graphemes.end(), anchor_local);
  if (run_start == graphemes.end() || run_end == graphemes.end() ||
      anchor == graphemes.end() ||
      (graphemes_reach_run_start && *run_start != run.byte_start) ||
      (graphemes_reach_run_end && *run_end != run.byte_end) ||
      anchor_local < run.byte_start || anchor_local > run.byte_end) {
    result.status = Status::shaping_failed;
    return progressive;
  }
  if (*run_start < run.byte_start || *run_end > run.byte_end ||
      *anchor != anchor_local) {
    result.status = Status::shaping_failed;
    return progressive;
  }

  const std::size_t first_run_cluster =
      static_cast<std::size_t>(run_start - graphemes.begin());
  const std::size_t last_run_cluster =
      static_cast<std::size_t>(run_end - graphemes.begin());
  const std::size_t anchor_cluster =
      static_cast<std::size_t>(anchor - graphemes.begin());
  const std::size_t cluster_count = last_run_cluster - first_run_cluster;
  if (cluster_count == 0) {
    result.status = Status::shaping_failed;
    return progressive;
  }

  std::size_t radius = std::min<std::size_t>(8, cluster_count);
  std::size_t shape_work_bytes = initial_work_bytes;
  std::size_t previous_output_bytes = 0;
  VisualWindowResult previous_window;
  bool have_previous = false;
  const auto expansion_started = Clock::now();
  while (true) {
    const std::size_t first_cluster =
        std::max(first_run_cluster,
                 anchor_cluster > radius ? anchor_cluster - radius : 0);
    const std::size_t last_cluster =
        std::min(last_run_cluster, anchor_cluster + radius);
    const std::size_t item_start = graphemes[first_cluster];
    const std::size_t item_end = graphemes[last_cluster];
    std::size_t candidate_previous_output = persistent_output_bytes;
    if (previous_output_bytes >
        std::numeric_limits<std::size_t>::max() - candidate_previous_output) {
      result.status = Status::resource_limit;
      return progressive;
    }
    candidate_previous_output += previous_output_bytes;
    if (persistent_output_bytes > output_budget_bytes) {
      result.status = Status::resource_limit;
      return progressive;
    }

    VisualWindowResult current;
    bool covers_extent = false;
    bool full_run = false;
    bool budget_exceeded = false;
    bool anchor_not_found = false;
    if (!make_progressive_candidate_window(
            context, options, document_byte_base, anchor_local, anchor_affinity,
            extent_before, extent_after, item_start, item_end, run, graphemes,
            output_budget_bytes - persistent_output_bytes, scratch_budget_bytes,
            shaping_work_budget_bytes, base_scratch_bytes,
            candidate_previous_output, &shape_work_bytes,
            &progressive.progressive_shaping_ms, &current, &covers_extent,
            &full_run, &budget_exceeded, &anchor_not_found)) {
      result.status = anchor_not_found
                          ? Status::anchor_not_found
                          : (budget_exceeded ? Status::resource_limit
                                             : Status::shaping_failed);
      progressive.shaped_source_bytes = shape_work_bytes;
      progressive.progressive_window_ms =
          std::chrono::duration<double, std::milli>(Clock::now() -
                                                    expansion_started)
              .count();
      return progressive;
    }

    ++progressive.expansion_iterations;
    progressive.shaped_source_bytes = shape_work_bytes;
    const bool stable = have_previous && covers_extent &&
                        progressive_windows_match(previous_window, current);
    if (full_run || stable) {
      progressive.stabilized_before_full_run = stable && !full_run;
      progressive.shaped_full_run = full_run;
      progressive.visual_runs_shaped = 1;
      progressive.progressive_window_ms =
          std::chrono::duration<double, std::milli>(Clock::now() -
                                                    expansion_started)
              .count();
      progressive.window = std::move(current);
      return progressive;
    }

    previous_output_bytes = current.output_bytes_estimate;
    previous_window = std::move(current);
    have_previous = true;
    const std::size_t next_radius =
        radius > cluster_count / 2 ? cluster_count : radius * 2;
    if (next_radius <= radius) {
      result.status = Status::resource_limit;
      progressive.shaped_source_bytes = shape_work_bytes;
      return progressive;
    }
    radius = next_radius;
  }
}

} // namespace plainroot::render::prototype
