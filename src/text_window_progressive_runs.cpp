#include "text_window_progressive_internal.hpp"

#include "text_window_visual_internal.hpp"
#include "text_font_fallback.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <utility>
#include <vector>

namespace plainroot::render::prototype {
namespace {

void fail_without_partial_output(ProgressiveWindowResult *result,
                                 Status status) {
  if (result == nullptr)
    return;
  result->window.status = status;
  result->window.fragments.clear();
  result->window.carets.clear();
  result->window.glyph_count = 0;
  result->window.output_bytes_estimate = 0;
}

void translate_window(VisualWindowResult *window, float translation) {
  for (auto &fragment : window->fragments) {
    for (auto &glyph : fragment.layout->glyphs)
      glyph.x += translation;
    fragment.layout->metrics.ink_x += translation;
  }
  for (auto &caret : window->carets)
    caret.x += translation;
  window->actual_visual_left += translation;
  window->actual_visual_right += translation;
  if (window->touches_visual_left_run_edge)
    window->visual_left_run_edge_x += translation;
  if (window->touches_visual_right_run_edge)
    window->visual_right_run_edge_x += translation;
}

void coalesce_carets(std::vector<VisualCaret> *carets);

bool make_progressive_run(
    const ProgressiveRunRef &reference,
    const std::vector<detail::Codepoint> &codepoints,
    std::size_t source_byte_length, detail::Run *run) {
  if (run == nullptr) return false;
  constexpr std::uint32_t kRtlBit = 0x80000000U;
  const std::size_t first = reference.first_and_direction & ~kRtlBit;
  const std::size_t end = reference.end;
  if (first >= end || end > codepoints.size())
    return false;
  const std::size_t byte_start = codepoints[first].byte_start;
  const std::size_t byte_end = end < codepoints.size()
                                   ? codepoints[end].byte_start
                                   : source_byte_length;
  if (byte_start > UINT32_MAX || byte_end > UINT32_MAX) return false;
  *run = {static_cast<std::uint32_t>(first),
          static_cast<std::uint32_t>(end),
          static_cast<std::uint32_t>(byte_start),
          static_cast<std::uint32_t>(byte_end),
          reference.visual_first,
          (reference.first_and_direction & kRtlBit) != 0
              ? PLAINROOT_RENDER_TEXT_RTL
              : PLAINROOT_RENDER_TEXT_LTR,
          reference.script_tag, 0};
  return true;
}

bool assign_progressive_font(
    const plainroot_render_text_context *context,
    const std::vector<FriBidiChar> &logical, detail::Run *run) {
  if (context == nullptr || run == nullptr || run->first >= run->end ||
      run->end > logical.size())
    return false;
  const std::size_t font_index = text_detail::fallback_font_for(
      context, logical, run->first, run->end);
  if (font_index >= context->fonts.size() || font_index > UINT32_MAX)
    return false;
  run->font_index = static_cast<std::uint32_t>(font_index);
  return true;
}

bool run_visual_edge(const detail::Run &run, bool left_edge,
                     std::uint64_t document_byte_base, std::size_t *byte_offset,
                     std::uint32_t *affinity) {
  if (byte_offset == nullptr || affinity == nullptr ||
      document_byte_base >
          std::numeric_limits<std::uint64_t>::max() - run.byte_end)
    return false;
  const bool rtl = run.direction == PLAINROOT_RENDER_TEXT_RTL;
  const std::size_t logical_edge =
      (left_edge != rtl) ? run.byte_start : run.byte_end;
  *byte_offset = logical_edge;
  *affinity = logical_edge == run.byte_start
                  ? PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING
                  : PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING;
  return true;
}

bool append_window(ProgressiveWindowResult *aggregate,
                   ProgressiveWindowResult segment, float translation,
                   bool prepend, std::size_t output_budget_bytes,
                   std::size_t *retained_output_bytes) {
  if (aggregate == nullptr || retained_output_bytes == nullptr ||
      segment.window.status != Status::ok ||
      *retained_output_bytes > output_budget_bytes ||
      segment.window.output_bytes_estimate >
          output_budget_bytes - *retained_output_bytes)
    return false;

  const std::size_t segment_output = segment.window.output_bytes_estimate;
  *retained_output_bytes += segment_output;
  translate_window(&segment.window, translation);
  auto &target = aggregate->window;
  target.actual_visual_left =
      std::min(target.actual_visual_left, segment.window.actual_visual_left);
  target.actual_visual_right =
      std::max(target.actual_visual_right, segment.window.actual_visual_right);
  if (prepend) {
    target.touches_visual_left_run_edge =
        segment.window.touches_visual_left_run_edge;
    target.visual_left_run_edge_x = segment.window.visual_left_run_edge_x;
    target.fragments.insert(
        target.fragments.begin(),
        std::make_move_iterator(segment.window.fragments.begin()),
        std::make_move_iterator(segment.window.fragments.end()));
  } else {
    target.touches_visual_right_run_edge =
        segment.window.touches_visual_right_run_edge;
    target.visual_right_run_edge_x = segment.window.visual_right_run_edge_x;
    target.fragments.insert(
        target.fragments.end(),
        std::make_move_iterator(segment.window.fragments.begin()),
        std::make_move_iterator(segment.window.fragments.end()));
  }
  target.carets.insert(target.carets.end(),
                       std::make_move_iterator(segment.window.carets.begin()),
                       std::make_move_iterator(segment.window.carets.end()));
  target.glyph_count += segment.window.glyph_count;
  target.output_bytes_estimate = *retained_output_bytes;
  target.paragraph_scratch_bytes_estimate =
      std::max(target.paragraph_scratch_bytes_estimate,
               segment.window.paragraph_scratch_bytes_estimate);
  aggregate->progressive_shaping_ms += segment.progressive_shaping_ms;
  aggregate->expansion_iterations += segment.expansion_iterations;
  aggregate->visual_runs_shaped += segment.visual_runs_shaped;
  aggregate->shaped_source_bytes = segment.shaped_source_bytes;
  aggregate->stabilized_before_full_run =
      aggregate->stabilized_before_full_run &&
      segment.stabilized_before_full_run;
  aggregate->shaped_full_run =
      aggregate->shaped_full_run || segment.shaped_full_run;
  return true;
}

bool append_boundary_carets(VisualWindowResult *target,
                            const VisualWindowResult &segment,
                            float translation, std::size_t output_budget_bytes,
                            std::size_t *retained_output_bytes) {
  if (target == nullptr || retained_output_bytes == nullptr)
    return false;
  const std::size_t old_caret_count = target->carets.size();
  constexpr float extent_tolerance = 0.1F;
  for (const auto &caret : segment.carets) {
    const float x = caret.x + translation;
    if (x < target->actual_visual_left - extent_tolerance ||
        x > target->actual_visual_right + extent_tolerance)
      continue;
    if (*retained_output_bytes > output_budget_bytes ||
        sizeof(VisualCaret) > output_budget_bytes - *retained_output_bytes)
      return false;
    target->carets.push_back({caret.document_byte_offset, caret.affinity, x});
    *retained_output_bytes += sizeof(VisualCaret);
  }
  coalesce_carets(&target->carets);
  const std::size_t new_caret_count = target->carets.size();
  *retained_output_bytes -= old_caret_count * sizeof(VisualCaret);
  *retained_output_bytes += new_caret_count * sizeof(VisualCaret);
  target->output_bytes_estimate = *retained_output_bytes;
  return *retained_output_bytes <= output_budget_bytes;
}

void coalesce_carets(std::vector<VisualCaret> *carets) {
  std::stable_sort(
      carets->begin(), carets->end(),
      [](const VisualCaret &left, const VisualCaret &right) {
        if (left.x != right.x)
          return left.x < right.x;
        if (left.document_byte_offset != right.document_byte_offset)
          return left.document_byte_offset < right.document_byte_offset;
        return left.affinity < right.affinity;
      });
  std::vector<VisualCaret> unique;
  unique.reserve(carets->size());
  for (const auto &caret : *carets) {
    if (!unique.empty() &&
        unique.back().document_byte_offset == caret.document_byte_offset &&
        std::abs(unique.back().x - caret.x) <= 0.0001F) {
      if (caret.affinity == PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING)
        unique.back().affinity = caret.affinity;
      continue;
    }
    unique.push_back(caret);
  }
  *carets = std::move(unique);
}

} // namespace

ProgressiveWindowResult shape_progressive_visual_runs(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t document_byte_base, std::size_t anchor_local,
    std::uint32_t anchor_affinity, float extent_before, float extent_after,
    const std::vector<ProgressiveRunRef> &runs,
    const std::vector<detail::Codepoint> &codepoints,
    const std::vector<FriBidiChar> &logical,
    std::size_t source_byte_length,
    const std::vector<std::uint32_t> &graphemes,
    const std::vector<std::uint32_t> &logical_run_order,
    const std::vector<std::uint32_t> &run_index_by_codepoint,
    std::size_t output_budget_bytes, std::size_t scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes, std::size_t base_scratch_bytes) {
  ProgressiveWindowResult aggregate;
  aggregate.window.anchor_document_byte_offset =
      document_byte_base + anchor_local;
  aggregate.window.anchor_affinity = anchor_affinity;
  aggregate.window.status = Status::invalid_request;
  const bool has_dense_run_index =
      run_index_by_codepoint.size() == codepoints.size();
  const bool has_compact_run_index = logical_run_order.size() == runs.size();
  if (runs.empty() || graphemes.size() < 2 ||
      (!has_dense_run_index && !has_compact_run_index))
    return aggregate;

  std::size_t cumulative_work = 0;
  double accumulated_shaping_ms = 0.0;
  std::size_t accumulated_iterations = 0;
  std::size_t anchor_run_index = runs.size();
  detail::Run anchor_run{};
  ProgressiveWindowResult anchor_window;
  const auto codepoint = std::lower_bound(
      codepoints.begin(), codepoints.end(), anchor_local,
      [](const detail::Codepoint &entry, std::size_t byte_offset) {
        return entry.byte_start < byte_offset;
      });
  const std::size_t codepoint_index =
      static_cast<std::size_t>(codepoint - codepoints.begin());
  if (codepoint_index < codepoints.size() &&
      codepoints[codepoint_index].byte_start != anchor_local) {
    aggregate.window.status = Status::anchor_not_found;
    return aggregate;
  }
  std::array<std::size_t, 2> candidate_indices{runs.size(), runs.size()};
  std::size_t candidate_count = 0;
  if (has_dense_run_index) {
    const auto append_candidate = [&](std::size_t index) {
      if (index < codepoints.size()) {
        const std::size_t run_index = run_index_by_codepoint[index];
        if (run_index < runs.size())
          candidate_indices[candidate_count++] = run_index;
      }
    };
    if (codepoint_index > 0) append_candidate(codepoint_index - 1);
    if (codepoint_index < codepoints.size()) append_candidate(codepoint_index);
  } else {
    const auto logical_run = std::lower_bound(
        logical_run_order.begin(), logical_run_order.end(), codepoint_index,
        [&runs](std::uint32_t run_index, std::size_t index) {
          return (runs[run_index].first_and_direction & 0x7fffffffU) < index;
        });
    const bool begins_run_at_anchor =
        logical_run != logical_run_order.end() &&
        (runs[*logical_run].first_and_direction & 0x7fffffffU) ==
            codepoint_index;
    if (begins_run_at_anchor)
      candidate_indices[candidate_count++] = *logical_run;
    if (logical_run != logical_run_order.begin()) {
      const std::size_t previous_run = *(logical_run - 1);
      if (begins_run_at_anchor || codepoint_index < runs[previous_run].end)
        candidate_indices[candidate_count++] = previous_run;
    }
    if (!begins_run_at_anchor && candidate_count == 0 &&
        logical_run == logical_run_order.end() && codepoint_index > 0)
      candidate_indices[candidate_count++] = logical_run_order.back();
  }
  if (candidate_count == 2 && candidate_indices[1] < candidate_indices[0])
    std::swap(candidate_indices[0], candidate_indices[1]);
  if (candidate_count == 2 && candidate_indices[0] == candidate_indices[1])
    candidate_count = 1;

  for (std::size_t candidate_index = 0;
       candidate_index < candidate_count; ++candidate_index) {
    const std::size_t index = candidate_indices[candidate_index];
    detail::Run run{};
    if (!make_progressive_run(runs[index], codepoints, source_byte_length,
                              &run)) {
      aggregate.window.status = Status::shaping_failed;
      return aggregate;
    }
    if (!assign_progressive_font(context, logical, &run)) {
      aggregate.window.status = Status::shaping_failed;
      return aggregate;
    }
    auto candidate = shape_progressive_run_window(
        context, options, document_byte_base, anchor_local, anchor_affinity,
        extent_before, extent_after, run, graphemes, true, true,
        output_budget_bytes, scratch_budget_bytes, shaping_work_budget_bytes,
        base_scratch_bytes, 0, cumulative_work);
    cumulative_work = candidate.shaped_source_bytes;
    accumulated_shaping_ms += candidate.progressive_shaping_ms;
    accumulated_iterations += candidate.expansion_iterations;
    if (candidate.window.status == Status::anchor_not_found)
      continue;
    if (candidate.window.status != Status::ok) {
      candidate.shaped_source_bytes = cumulative_work;
      candidate.progressive_shaping_ms = accumulated_shaping_ms;
      candidate.expansion_iterations = accumulated_iterations;
      fail_without_partial_output(&candidate, candidate.window.status);
      return candidate;
    }
    anchor_run_index = index;
    anchor_run = run;
    anchor_window = std::move(candidate);
    break;
  }
  if (anchor_run_index == runs.size()) {
    aggregate.window.status = Status::invalid_request;
    aggregate.shaped_source_bytes = cumulative_work;
    return aggregate;
  }

  aggregate.window = std::move(anchor_window.window);
  aggregate.window.anchor_document_byte_offset =
      document_byte_base + anchor_local;
  aggregate.window.anchor_affinity = anchor_affinity;
  aggregate.window.status = Status::ok;
  aggregate.progressive_shaping_ms = accumulated_shaping_ms;
  aggregate.expansion_iterations = accumulated_iterations;
  aggregate.visual_runs_shaped = anchor_window.visual_runs_shaped;
  aggregate.shaped_source_bytes = cumulative_work;
  aggregate.shaped_full_run = anchor_window.shaped_full_run;
  aggregate.stabilized_before_full_run =
      anchor_window.stabilized_before_full_run;
  std::size_t retained_output_bytes = aggregate.window.output_bytes_estimate;

  for (const bool leftward : {true, false}) {
    std::size_t current_run_index = anchor_run_index;
    detail::Run current_run = anchor_run;
    while (true) {
      const float extent_edge = leftward ? -extent_before : extent_after;
      const float current_extent = leftward
                                       ? aggregate.window.actual_visual_left
                                       : aggregate.window.actual_visual_right;
      const bool extent_covered = leftward ? current_extent <= extent_edge
                                           : current_extent >= extent_edge;
      const bool touches_edge =
          leftward ? aggregate.window.touches_visual_left_run_edge
                   : aggregate.window.touches_visual_right_run_edge;
      if (!touches_edge)
        break;
      if ((leftward && current_run_index == 0) ||
          (!leftward && current_run_index + 1 >= runs.size()))
        break;

      const float edge_x = leftward ? aggregate.window.visual_left_run_edge_x
                                    : aggregate.window.visual_right_run_edge_x;
      const float remaining =
          extent_covered
              ? 0.0F
              : (leftward ? edge_x - extent_edge : extent_edge - edge_x);
      if (!std::isfinite(remaining) || (!extent_covered && remaining <= 0.0F))
        break;

      const std::size_t next_run_index =
          leftward ? current_run_index - 1 : current_run_index + 1;
      const auto &next_reference = runs[next_run_index];
      const std::size_t next_first =
          next_reference.first_and_direction & 0x7fffffffU;
      if (next_reference.end <= next_first) {
        fail_without_partial_output(&aggregate, Status::shaping_failed);
        return aggregate;
      }
      const std::size_t next_length = next_reference.end - next_first;
      const std::size_t current_length = current_run.end - current_run.first;
      const bool visual_neighbors_match =
          leftward
              ? next_reference.visual_first + next_length ==
                    current_run.visual_first
              : current_run.visual_first + current_length ==
                    next_reference.visual_first;
      if (!visual_neighbors_match) {
        fail_without_partial_output(&aggregate, Status::shaping_failed);
        return aggregate;
      }
      detail::Run next_run{};
      if (!make_progressive_run(next_reference, codepoints, source_byte_length,
                                &next_run) ||
          !assign_progressive_font(context, logical, &next_run)) {
        fail_without_partial_output(&aggregate, Status::shaping_failed);
        return aggregate;
      }
      std::size_t edge_local = 0;
      std::uint32_t edge_affinity =
          PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
      if (!run_visual_edge(next_run, !leftward, document_byte_base, &edge_local,
                           &edge_affinity)) {
        fail_without_partial_output(&aggregate, Status::shaping_failed);
        return aggregate;
      }

      auto segment = shape_progressive_run_window(
          context, options, document_byte_base, edge_local, edge_affinity,
          leftward ? remaining : 0.0F, leftward ? 0.0F : remaining, next_run,
          graphemes, true, true, output_budget_bytes, scratch_budget_bytes,
          shaping_work_budget_bytes, base_scratch_bytes, retained_output_bytes,
          cumulative_work);
      cumulative_work = segment.shaped_source_bytes;
      if (segment.window.status != Status::ok) {
        const Status status = segment.window.status == Status::anchor_not_found
                                  ? Status::shaping_failed
                                  : segment.window.status;
        fail_without_partial_output(&aggregate, status);
        aggregate.shaped_source_bytes = cumulative_work;
        aggregate.progressive_shaping_ms += segment.progressive_shaping_ms;
        aggregate.expansion_iterations += segment.expansion_iterations;
        return aggregate;
      }
      if (extent_covered) {
        const float segment_outer_edge =
            edge_x + (leftward ? segment.window.actual_visual_left
                               : segment.window.actual_visual_right);
        const float current_outer_edge =
            leftward ? aggregate.window.actual_visual_left
                     : aggregate.window.actual_visual_right;
        const bool extends_window =
            leftward ? segment_outer_edge < current_outer_edge - 0.1F
                     : segment_outer_edge > current_outer_edge + 0.1F;
        if (!append_boundary_carets(&aggregate.window, segment.window, edge_x,
                                    output_budget_bytes,
                                    &retained_output_bytes)) {
          fail_without_partial_output(&aggregate, Status::resource_limit);
          aggregate.shaped_source_bytes = cumulative_work;
          return aggregate;
        }
        aggregate.progressive_shaping_ms += segment.progressive_shaping_ms;
        aggregate.expansion_iterations += segment.expansion_iterations;
        aggregate.visual_runs_shaped += segment.visual_runs_shaped;
        aggregate.shaped_source_bytes = cumulative_work;
        aggregate.window.paragraph_scratch_bytes_estimate =
            std::max(aggregate.window.paragraph_scratch_bytes_estimate,
                     segment.window.paragraph_scratch_bytes_estimate);
        aggregate.shaped_full_run =
            aggregate.shaped_full_run || segment.shaped_full_run;
        aggregate.stabilized_before_full_run =
            aggregate.stabilized_before_full_run &&
            segment.stabilized_before_full_run;
        if (extends_window)
          break;

        const bool segment_touches_edge =
            leftward ? segment.window.touches_visual_left_run_edge
                     : segment.window.touches_visual_right_run_edge;
        if (!segment_touches_edge)
          break;
        if (leftward) {
          aggregate.window.touches_visual_left_run_edge = true;
          aggregate.window.visual_left_run_edge_x = edge_x;
        } else {
          aggregate.window.touches_visual_right_run_edge = true;
          aggregate.window.visual_right_run_edge_x = edge_x;
        }
        current_run_index = next_run_index;
        current_run = next_run;
        continue;
      }
      if (!append_window(&aggregate, std::move(segment), edge_x, leftward,
                         output_budget_bytes, &retained_output_bytes)) {
        fail_without_partial_output(&aggregate, Status::resource_limit);
        aggregate.shaped_source_bytes = cumulative_work;
        return aggregate;
      }
      aggregate.shaped_source_bytes = cumulative_work;
      current_run_index = next_run_index;
      current_run = next_run;
    }
  }

  const std::size_t uncoalesced_carets = aggregate.window.carets.size();
  coalesce_carets(&aggregate.window.carets);
  const std::size_t removed_caret_bytes =
      (uncoalesced_carets - aggregate.window.carets.size()) *
      sizeof(VisualCaret);
  aggregate.window.output_bytes_estimate =
      retained_output_bytes - removed_caret_bytes;
  if (aggregate.window.output_bytes_estimate > output_budget_bytes) {
    fail_without_partial_output(&aggregate, Status::resource_limit);
    return aggregate;
  }
  aggregate.window.status = Status::ok;
  return aggregate;
}

} // namespace plainroot::render::prototype
