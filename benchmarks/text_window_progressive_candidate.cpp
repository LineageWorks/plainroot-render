#include "text_internal.hpp"
#include "text_window_progressive_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

namespace plainroot::render::prototype {

using Clock = std::chrono::steady_clock;
using detail::add_bytes;
using detail::copy_run_carets;
using detail::has_negative_rtl_advances;
using detail::layout_storage_bytes;
using detail::make_run_clusters;
using detail::query_anchor_in_run;
using detail::Run;
using detail::vector_capacity_bytes;

bool progressive_windows_match(const VisualWindowResult &left,
                               const VisualWindowResult &right) {
  constexpr double tolerance = 0.1;
  if (left.fragments.size() != right.fragments.size() ||
      left.carets.size() != right.carets.size() ||
      left.anchor_document_byte_offset != right.anchor_document_byte_offset ||
      left.anchor_affinity != right.anchor_affinity ||
      std::abs(left.actual_visual_left - right.actual_visual_left) >
          tolerance ||
      std::abs(left.actual_visual_right - right.actual_visual_right) >
          tolerance ||
      left.touches_visual_left_run_edge != right.touches_visual_left_run_edge ||
      left.touches_visual_right_run_edge !=
          right.touches_visual_right_run_edge ||
      std::abs(left.visual_left_run_edge_x - right.visual_left_run_edge_x) >
          tolerance ||
      std::abs(left.visual_right_run_edge_x - right.visual_right_run_edge_x) >
          tolerance)
    return false;

  for (std::size_t index = 0; index < left.fragments.size(); ++index) {
    const auto &a = left.fragments[index];
    const auto &b = right.fragments[index];
    if (a.run_document_byte_start != b.run_document_byte_start ||
        a.run_document_byte_end != b.run_document_byte_end ||
        a.document_byte_start != b.document_byte_start ||
        a.document_byte_end != b.document_byte_end ||
        a.direction != b.direction || a.script_tag != b.script_tag ||
        a.visual_order != b.visual_order)
      return false;
    const auto a_count =
        plainroot_render_text_layout_glyph_count(a.layout.get());
    const auto b_count =
        plainroot_render_text_layout_glyph_count(b.layout.get());
    if (a_count != b_count)
      return false;
    for (std::size_t glyph_index = 0; glyph_index < a_count; ++glyph_index) {
      plainroot_render_text_glyph_v1 a_glyph{};
      plainroot_render_text_glyph_v1 b_glyph{};
      plainroot_render_text_font_v2 a_font{};
      plainroot_render_text_font_v2 b_font{};
      a_glyph.struct_size = sizeof(a_glyph);
      b_glyph.struct_size = sizeof(b_glyph);
      a_font.struct_size = sizeof(a_font);
      b_font.struct_size = sizeof(b_font);
      if (!plainroot_render_text_layout_glyph_v1(a.layout.get(), glyph_index,
                                                 &a_glyph) ||
          !plainroot_render_text_layout_glyph_v1(b.layout.get(), glyph_index,
                                                 &b_glyph) ||
          !plainroot_render_text_layout_glyph_font_v2(a.layout.get(),
                                                      glyph_index, &a_font) ||
          !plainroot_render_text_layout_glyph_font_v2(b.layout.get(),
                                                      glyph_index, &b_font) ||
          a_glyph.glyph_id != b_glyph.glyph_id ||
          a_font.font_id != b_font.font_id ||
          a_glyph.cluster != b_glyph.cluster ||
          std::abs(a_glyph.x - b_glyph.x) > tolerance ||
          std::abs(a_glyph.y - b_glyph.y) > tolerance ||
          std::abs(a_glyph.advance_x - b_glyph.advance_x) > tolerance ||
          std::abs(a_glyph.advance_y - b_glyph.advance_y) > tolerance)
        return false;
    }
  }
  for (std::size_t index = 0; index < left.carets.size(); ++index) {
    const auto &a = left.carets[index];
    const auto &b = right.carets[index];
    if (a.document_byte_offset != b.document_byte_offset ||
        a.affinity != b.affinity || std::abs(a.x - b.x) > tolerance)
      return false;
  }
  return true;
}

bool make_progressive_candidate_window(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t document_byte_base, std::size_t anchor_local,
    std::uint32_t anchor_affinity, float extent_before, float extent_after,
    std::size_t item_start, std::size_t item_end, const Run &paragraph_run,
    const std::vector<std::uint32_t> &graphemes,
    std::size_t output_budget_bytes, std::size_t scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes, std::size_t base_scratch_bytes,
    std::size_t previous_output_bytes, std::size_t *shape_work_bytes,
    double *shape_ms, VisualWindowResult *window, bool *covers_extent,
    bool *full_run, bool *budget_exceeded, bool *anchor_not_found) {
  if (shape_work_bytes == nullptr || shape_ms == nullptr || window == nullptr ||
      covers_extent == nullptr || full_run == nullptr ||
      budget_exceeded == nullptr || anchor_not_found == nullptr ||
      item_start >= item_end)
    return false;
  *budget_exceeded = false;
  *anchor_not_found = false;
  const std::size_t item_bytes = item_end - item_start;
  auto within_work_budget = [&](std::size_t amount) {
    const bool fits = *shape_work_bytes <= shaping_work_budget_bytes &&
                      amount <= shaping_work_budget_bytes - *shape_work_bytes;
    *budget_exceeded = *budget_exceeded || !fits;
    return fits;
  };
  if (!within_work_budget(item_bytes))
    return false;

  const auto shaping_started = Clock::now();
  auto candidate = detail::shape_item(
      context, options, item_start, item_end, paragraph_run.direction,
      paragraph_run.script_tag, paragraph_run.font_index);
  *shape_ms +=
      std::chrono::duration<double, std::milli>(Clock::now() - shaping_started)
          .count();
  if (!candidate)
    return false;
  *shape_work_bytes += item_bytes;

  const bool negative_rtl =
      has_negative_rtl_advances(candidate.get(), paragraph_run.direction);
  const float normalization_shift =
      negative_rtl ? candidate->metrics.advance_x : 0.0F;
  Run item_run = paragraph_run;
  item_run.byte_start = item_start;
  item_run.byte_end = item_end;
  std::size_t anchor_matches = 0;
  std::size_t anchor_run = 0;
  float anchor_x = 0.0F;
  if (!query_anchor_in_run(candidate.get(), item_run, 0.0F, normalization_shift,
                           document_byte_base,
                           document_byte_base + anchor_local, anchor_affinity,
                           0, &anchor_matches, &anchor_run, &anchor_x))
    return false;
  if (anchor_matches == 0) {
    *anchor_not_found = true;
    return false;
  }
  if (anchor_matches > 2)
    return false;

  std::vector<detail::Cluster> clusters;
  if (!make_run_clusters(candidate.get(), normalization_shift, item_start,
                         graphemes, &clusters))
    return false;
  const float wanted_left = anchor_x - extent_before;
  const float wanted_right = anchor_x + extent_after;
  std::size_t first = clusters.size();
  std::size_t last = 0;
  float actual_left = std::numeric_limits<float>::infinity();
  float actual_right = -std::numeric_limits<float>::infinity();
  for (std::size_t index = 0; index < clusters.size(); ++index) {
    const auto &cluster = clusters[index];
    if (cluster.right < wanted_left || cluster.left > wanted_right)
      continue;
    first = std::min(first, index);
    last = std::max(last, index);
  }
  const std::size_t anchor_in_item = anchor_local - item_start;
  for (std::size_t index = 0; index < clusters.size(); ++index) {
    const auto &cluster = clusters[index];
    const bool contains_anchor = anchor_in_item >= cluster.byte_start &&
                                 anchor_in_item <= cluster.byte_end &&
                                 anchor_x >= cluster.left &&
                                 anchor_x <= cluster.right;
    if (contains_anchor) {
      first = std::min(first, index);
      last = std::max(last, index);
    }
  }
  if (first == clusters.size())
    return false;

  const std::size_t selected_start =
      item_start +
      std::min(clusters[first].byte_start, clusters[last].byte_start);
  const std::size_t selected_end =
      item_start + std::max(clusters[first].byte_end, clusters[last].byte_end);
  for (std::size_t index = first; index <= last; ++index) {
    actual_left = std::min(actual_left, clusters[index].left);
    actual_right = std::max(actual_right, clusters[index].right);
  }
  if (!std::isfinite(actual_left) || !std::isfinite(actual_right))
    return false;

  const bool touches_left_edge =
      (paragraph_run.direction == PLAINROOT_RENDER_TEXT_LTR &&
       selected_start == paragraph_run.byte_start) ||
      (paragraph_run.direction == PLAINROOT_RENDER_TEXT_RTL &&
       selected_end == paragraph_run.byte_end);
  const bool touches_right_edge =
      (paragraph_run.direction == PLAINROOT_RENDER_TEXT_LTR &&
       selected_end == paragraph_run.byte_end) ||
      (paragraph_run.direction == PLAINROOT_RENDER_TEXT_RTL &&
       selected_start == paragraph_run.byte_start);
  *covers_extent = (actual_left <= wanted_left || touches_left_edge) &&
                   (actual_right >= wanted_right || touches_right_edge);
  *full_run = item_start == paragraph_run.byte_start &&
              item_end == paragraph_run.byte_end;
  window->anchor_document_byte_offset = document_byte_base + anchor_local;
  window->anchor_affinity = anchor_affinity;
  window->actual_visual_left = actual_left - anchor_x;
  window->actual_visual_right = actual_right - anchor_x;
  window->touches_visual_left_run_edge = touches_left_edge;
  window->touches_visual_right_run_edge = touches_right_edge;

  if (selected_end - selected_start > output_budget_bytes) {
    *budget_exceeded = true;
    return false;
  }
  const std::size_t selected_bytes = selected_end - selected_start;
  if (!within_work_budget(selected_bytes))
    return false;
  const auto selected_started = Clock::now();
  auto output_layout = detail::shape_item(
      context, options, selected_start, selected_end, paragraph_run.direction,
      paragraph_run.script_tag, paragraph_run.font_index);
  *shape_ms +=
      std::chrono::duration<double, std::milli>(Clock::now() - selected_started)
          .count();
  if (!output_layout)
    return false;
  *shape_work_bytes += selected_bytes;

  constexpr std::size_t glyph_bytes_each =
      sizeof(plainroot_render_text_glyph_v1) + sizeof(std::size_t) +
      sizeof(std::uint32_t);
  const std::size_t glyph_count = output_layout->glyphs.size();
  if (selected_bytes > output_budget_bytes ||
      glyph_count > (output_budget_bytes - selected_bytes) / glyph_bytes_each) {
    *budget_exceeded = true;
    return false;
  }

  float subset_left = std::numeric_limits<float>::infinity();
  const bool output_negative_rtl =
      has_negative_rtl_advances(output_layout.get(), paragraph_run.direction);
  const float output_normalization_shift =
      output_negative_rtl ? output_layout->metrics.advance_x : 0.0F;
  for (const auto &glyph : output_layout->glyphs) {
    const float x = glyph.x + output_normalization_shift;
    subset_left = std::min(subset_left, std::min(x, x + glyph.advance_x));
  }
  if (!std::isfinite(subset_left))
    return false;
  const float target_left = actual_left - anchor_x;
  const float output_shift = target_left - subset_left;
  for (auto &glyph : output_layout->glyphs)
    glyph.x += output_normalization_shift + output_shift;
  output_layout->metrics.ink_x += output_normalization_shift + output_shift;
  window->glyph_count = glyph_count;
  window->fragments.push_back(
      {document_byte_base + paragraph_run.byte_start,
       document_byte_base + paragraph_run.byte_end,
       document_byte_base + selected_start, document_byte_base + selected_end,
       paragraph_run.direction, paragraph_run.script_tag,
       static_cast<std::size_t>(paragraph_run.visual_first),
       std::move(output_layout)});

  std::vector<plainroot_render_text_caret_stop_data> candidate_carets;
  if (!copy_run_carets(candidate.get(), normalization_shift, &candidate_carets))
    return false;
  const auto edge_caret_x = [&](bool left_edge, float *edge_x) {
    const std::uint64_t edge_byte =
        left_edge ? (paragraph_run.direction == PLAINROOT_RENDER_TEXT_LTR
                         ? paragraph_run.byte_start
                         : paragraph_run.byte_end)
                  : (paragraph_run.direction == PLAINROOT_RENDER_TEXT_LTR
                         ? paragraph_run.byte_end
                         : paragraph_run.byte_start);
    const std::uint32_t edge_affinity =
        edge_byte == paragraph_run.byte_start
            ? PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING
            : PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING;
    const auto found =
        std::find_if(candidate_carets.begin(), candidate_carets.end(),
                     [item_start, edge_byte, edge_affinity](const auto &caret) {
                       return item_start + caret.utf8_offset == edge_byte &&
                              caret.affinity == edge_affinity;
                     });
    if (found == candidate_carets.end())
      return false;
    *edge_x = found->x - anchor_x;
    return std::isfinite(*edge_x);
  };
  if ((touches_left_edge &&
       !edge_caret_x(true, &window->visual_left_run_edge_x)) ||
      (touches_right_edge &&
       !edge_caret_x(false, &window->visual_right_run_edge_x)))
    return false;
  constexpr float caret_extent_tolerance = 0.1F;
  for (const auto &caret : candidate_carets) {
    const float x = caret.x;
    if (x < actual_left - caret_extent_tolerance ||
        x > actual_right + caret_extent_tolerance)
      continue;
    if (window->carets.size() >= (output_budget_bytes - selected_bytes -
                                  glyph_count * glyph_bytes_each) /
                                     sizeof(VisualCaret)) {
      *budget_exceeded = true;
      return false;
    }
    window->carets.push_back(
        {document_byte_base + item_start + caret.utf8_offset, caret.affinity,
         x - anchor_x});
  }
  std::stable_sort(
      window->carets.begin(), window->carets.end(),
      [](const VisualCaret &left, const VisualCaret &right) {
        if (left.x != right.x)
          return left.x < right.x;
        if (left.document_byte_offset != right.document_byte_offset)
          return left.document_byte_offset < right.document_byte_offset;
        return left.affinity < right.affinity;
      });
  std::vector<VisualCaret> unique;
  unique.reserve(window->carets.size());
  for (const auto &caret : window->carets) {
    if (!unique.empty() &&
        unique.back().document_byte_offset == caret.document_byte_offset &&
        std::abs(unique.back().x - caret.x) <= 0.0001F) {
      if (caret.affinity == PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING)
        unique.back().affinity = caret.affinity;
      continue;
    }
    unique.push_back(caret);
  }
  window->carets = std::move(unique);
  window->output_bytes_estimate = selected_bytes +
                                  glyph_count * glyph_bytes_each +
                                  window->carets.size() * sizeof(VisualCaret);

  std::size_t scratch_bytes = base_scratch_bytes;
  if (!add_bytes(vector_capacity_bytes(graphemes), &scratch_bytes) ||
      !add_bytes(vector_capacity_bytes(clusters), &scratch_bytes) ||
      !add_bytes(layout_storage_bytes(candidate.get()), &scratch_bytes) ||
      !add_bytes(vector_capacity_bytes(candidate->caret_stops),
                 &scratch_bytes) ||
      !add_bytes(vector_capacity_bytes(candidate_carets), &scratch_bytes) ||
      !add_bytes(vector_capacity_bytes(window->carets), &scratch_bytes) ||
      !add_bytes(vector_capacity_bytes(window->fragments), &scratch_bytes) ||
      !add_bytes(previous_output_bytes, &scratch_bytes) ||
      !add_bytes(window->output_bytes_estimate, &scratch_bytes) ||
      scratch_bytes > scratch_budget_bytes) {
    *budget_exceeded = true;
    return false;
  }
  window->paragraph_scratch_bytes_estimate = scratch_bytes;
  window->status = Status::ok;
  return true;
}

} // namespace plainroot::render::prototype
