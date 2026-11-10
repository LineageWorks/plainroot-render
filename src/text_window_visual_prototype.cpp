#include "text_window_internal.hpp"
#include "text_window_visual_internal.hpp"

#include "text_internal.hpp"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace plainroot::render::prototype {
using Clock = std::chrono::steady_clock;
using detail::add_bytes;
using detail::assign_fallback_fonts;
using detail::Codepoint;
using detail::copy_run_carets;
using detail::grapheme_boundaries;
using detail::has_negative_rtl_advances;
using detail::layout_storage_bytes;
using detail::make_run_clusters;
using detail::query_anchor_in_run;
using detail::Run;
using detail::RunProfile;
using detail::SelectedRange;
using detail::vector_capacity_bytes;

VisualWindowResult
shape_visual_window(const plainroot_render_text_context *context,
                    const plainroot_render_text_layout_options_v1 *options,
                    std::uint64_t document_byte_base,
                    std::size_t anchor_byte_offset,
                    std::uint32_t anchor_affinity, float extent_before,
                    float extent_after, std::size_t output_budget_bytes,
                    std::size_t paragraph_scratch_budget_bytes) {
  VisualWindowResult result;
  result.anchor_document_byte_offset = anchor_byte_offset;
  result.anchor_affinity = anchor_affinity;
  try {
    if (context == nullptr || context->fonts.empty() || options == nullptr ||
        options->struct_size != sizeof(*options) || options->utf8 == nullptr ||
        options->utf8_length == 0 || options->utf8_length > INT_MAX ||
        output_budget_bytes == 0 || paragraph_scratch_budget_bytes == 0 ||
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
      return result;
    const auto decode_started = Clock::now();
    std::vector<Codepoint> codepoints;
    std::vector<FriBidiChar> logical;
    std::size_t codepoint_count = 0;
    if (!detail::count_utf8_codepoints(options->utf8, options->utf8_length,
                                       &codepoint_count) ||
        !detail::decode_utf8(options->utf8, options->utf8_length,
                             codepoint_count, &codepoints, &logical)) {
      result.status = Status::bidi_analysis_failed;
      return result;
    }
    std::vector<std::uint32_t> graphemes;
    if (!grapheme_boundaries(
            std::string_view(options->utf8, options->utf8_length),
            &graphemes)) {
      result.status = Status::bidi_analysis_failed;
      return result;
    }
    result.paragraph_decode_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - decode_started)
            .count();

    const std::size_t anchor_local =
        static_cast<std::size_t>(anchor_byte_offset - document_byte_base);
    if (!std::binary_search(graphemes.begin(), graphemes.end(), anchor_local))
      return result;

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
      return result;
    }
    std::vector<Run> runs;
    std::vector<std::uint32_t> script_scratch;
    std::size_t required_run_bytes = 0;
    if (!detail::append_script_runs(
            codepoints, logical, logical_to_visual, levels,
            options->utf8_length, options->script_tag, &runs, &script_scratch,
            std::numeric_limits<std::size_t>::max(), &required_run_bytes)) {
      result.status = Status::bidi_analysis_failed;
      return result;
    }
    if (!assign_fallback_fonts(context, logical, &runs)) {
      result.status = Status::unsupported_font_set;
      return result;
    }
    result.bidi_itemization_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - bidi_started)
            .count();

    std::size_t base_scratch =
        vector_capacity_bytes(codepoints) + vector_capacity_bytes(logical) +
        vector_capacity_bytes(logical_to_visual) +
        vector_capacity_bytes(levels) + vector_capacity_bytes(runs) +
        vector_capacity_bytes(graphemes);
    if (!add_bytes(vector_capacity_bytes(script_scratch), &base_scratch)) {
      result.status = Status::resource_limit;
      return result;
    }
    if (base_scratch > paragraph_scratch_budget_bytes) {
      result.status = Status::resource_limit;
      return result;
    }

    std::vector<RunProfile> profiles;
    profiles.reserve(runs.size());
    std::size_t persistent_profile_bytes = 0;
    float visual_left = 0.0F;
    std::size_t anchor_matches = 0;
    std::size_t anchor_run = 0;
    float anchor_x = 0.0F;
    for (std::size_t run_index = 0; run_index < runs.size(); ++run_index) {
      const auto &run = runs[run_index];
      const auto full_run_started = Clock::now();
      auto full_layout =
          detail::shape_item(context, options, run.byte_start, run.byte_end,
                             run.direction, run.script_tag, run.font_index);
      result.full_run_shaping_ms += std::chrono::duration<double, std::milli>(
                                        Clock::now() - full_run_started)
                                        .count();
      if (!full_layout) {
        result.status = Status::shaping_failed;
        return result;
      }
      const float width = full_layout->metrics.advance_x;
      const bool negative_rtl =
          has_negative_rtl_advances(full_layout.get(), run.direction);
      const float normalization_shift = negative_rtl ? width : 0.0F;
      if (!std::isfinite(width) || width < 0.0F) {
        result.status = Status::shaping_failed;
        return result;
      }

      RunProfile profile;
      profile.run = run;
      profile.visual_left = visual_left;
      profile.width = width;
      profile.normalization_shift = normalization_shift;
      if (!make_run_clusters(full_layout.get(), normalization_shift,
                             run.byte_start, graphemes, &profile.clusters)) {
        result.status = Status::shaping_failed;
        return result;
      }
      if (!copy_run_carets(full_layout.get(), normalization_shift,
                           &profile.carets)) {
        result.status = Status::shaping_failed;
        return result;
      }
      const std::size_t profile_bytes =
          vector_capacity_bytes(profile.clusters) +
          vector_capacity_bytes(profile.carets);
      if (!query_anchor_in_run(full_layout.get(), run, visual_left,
                               normalization_shift, document_byte_base,
                               anchor_byte_offset, anchor_affinity, run_index,
                               &anchor_matches, &anchor_run, &anchor_x)) {
        result.status = Status::invalid_request;
        return result;
      }
      std::size_t temp_bytes = layout_storage_bytes(full_layout.get());
      if (!add_bytes(vector_capacity_bytes(full_layout->caret_stops),
                     &temp_bytes)) {
        result.status = Status::resource_limit;
        return result;
      }
      std::size_t peak_scratch = base_scratch;
      if (!add_bytes(vector_capacity_bytes(profiles), &peak_scratch) ||
          !add_bytes(persistent_profile_bytes, &peak_scratch) ||
          !add_bytes(profile_bytes, &peak_scratch) ||
          !add_bytes(temp_bytes, &peak_scratch)) {
        result.status = Status::resource_limit;
        return result;
      }
      if (peak_scratch > paragraph_scratch_budget_bytes) {
        result.status = Status::resource_limit;
        return result;
      }
      if (!add_bytes(profile_bytes, &persistent_profile_bytes)) {
        result.status = Status::resource_limit;
        return result;
      }
      profiles.push_back(std::move(profile));
      visual_left += width;
      if (!std::isfinite(visual_left)) {
        result.status = Status::resource_limit;
        return result;
      }
    }
    if (anchor_matches == 0 || anchor_matches > 2) {
      result.status = Status::invalid_request;
      return result;
    }
    result.paragraph_scratch_bytes_estimate = base_scratch;
    if (!add_bytes(vector_capacity_bytes(profiles),
                   &result.paragraph_scratch_bytes_estimate) ||
        !add_bytes(persistent_profile_bytes,
                   &result.paragraph_scratch_bytes_estimate)) {
      result.status = Status::resource_limit;
      return result;
    }
    if (result.paragraph_scratch_bytes_estimate >
        paragraph_scratch_budget_bytes) {
      result.status = Status::resource_limit;
      return result;
    }

    const float window_left = anchor_x - extent_before;
    const float window_right = anchor_x + extent_after;
    if (!std::isfinite(window_left) || !std::isfinite(window_right)) {
      result.status = Status::invalid_request;
      return result;
    }
    const auto selection_started = Clock::now();
    std::vector<SelectedRange> selected;
    float actual_left = std::numeric_limits<float>::infinity();
    float actual_right = -std::numeric_limits<float>::infinity();
    for (std::size_t run_index = 0; run_index < profiles.size(); ++run_index) {
      const auto &profile = profiles[run_index];
      std::size_t first = profile.clusters.size();
      std::size_t last = 0;
      for (std::size_t cluster_index = 0;
           cluster_index < profile.clusters.size(); ++cluster_index) {
        const auto &cluster = profile.clusters[cluster_index];
        const float cluster_left = profile.visual_left + cluster.left;
        const float cluster_right = profile.visual_left + cluster.right;
        const bool touches_window =
            cluster_right >= window_left && cluster_left <= window_right;
        if (!touches_window)
          continue;
        first = std::min(first, cluster_index);
        last = std::max(last, cluster_index);
      }
      if (run_index == anchor_run) {
        const auto local_anchor = anchor_local - profile.run.byte_start;
        for (std::size_t cluster_index = 0;
             cluster_index < profile.clusters.size(); ++cluster_index) {
          const auto &cluster = profile.clusters[cluster_index];
          const bool at_anchor =
              local_anchor >= cluster.byte_start &&
              local_anchor <= cluster.byte_end &&
              anchor_x >= profile.visual_left + cluster.left &&
              anchor_x <= profile.visual_left + cluster.right;
          if (at_anchor) {
            first = std::min(first, cluster_index);
            last = std::max(last, cluster_index);
          }
        }
      }
      if (first == profile.clusters.size())
        continue;

      // A pixel interval is contiguous within a direction/script run. If
      // cluster advances overlap, the interval can select an adjacent cluster
      // too, but it must never leave a logical hole inside one run.
      const auto &first_cluster = profile.clusters[first];
      const auto &last_cluster = profile.clusters[last];
      const std::size_t byte_start =
          profile.run.byte_start +
          std::min(first_cluster.byte_start, last_cluster.byte_start);
      const std::size_t byte_end =
          profile.run.byte_start +
          std::max(first_cluster.byte_end, last_cluster.byte_end);
      float selected_left = std::numeric_limits<float>::infinity();
      float selected_right = -std::numeric_limits<float>::infinity();
      for (std::size_t index = first; index <= last; ++index) {
        selected_left = std::min(
            selected_left, profile.visual_left + profile.clusters[index].left);
        selected_right =
            std::max(selected_right,
                     profile.visual_left + profile.clusters[index].right);
      }
      selected.push_back(
          {run_index, byte_start, byte_end, selected_left, selected_right});
      actual_left = std::min(actual_left, selected_left);
      actual_right = std::max(actual_right, selected_right);
    }
    if (selected.empty()) {
      result.status = Status::invalid_request;
      return result;
    }
    if (!add_bytes(vector_capacity_bytes(selected),
                   &result.paragraph_scratch_bytes_estimate) ||
        result.paragraph_scratch_bytes_estimate >
            paragraph_scratch_budget_bytes) {
      result.status = Status::resource_limit;
      return result;
    }
    result.actual_visual_left = actual_left - anchor_x;
    result.actual_visual_right = actual_right - anchor_x;
    result.visual_selection_ms = std::chrono::duration<double, std::milli>(
                                     Clock::now() - selection_started)
                                     .count();

    std::size_t retained = 0;
    for (const auto &range : selected) {
      const auto &profile = profiles[range.run_index];
      const std::size_t item_bytes = range.byte_end - range.byte_start;
      if (item_bytes > output_budget_bytes - retained) {
        result.status = Status::resource_limit;
        result.fragments.clear();
        return result;
      }
      const auto item_started = Clock::now();
      auto layout =
          detail::shape_item(context, options, range.byte_start, range.byte_end,
                             profile.run.direction, profile.run.script_tag,
                             profile.run.font_index);
      result.item_shaping_ms +=
          std::chrono::duration<double, std::milli>(Clock::now() - item_started)
              .count();
      if (!layout) {
        result.status = Status::shaping_failed;
        result.fragments.clear();
        return result;
      }
      const std::size_t glyph_count = layout->glyphs.size();
      constexpr std::size_t glyph_bytes_each =
          sizeof(plainroot_render_text_glyph_v1) + sizeof(std::size_t) +
          sizeof(std::uint32_t);
      if (glyph_count >
          (output_budget_bytes - retained - item_bytes) / glyph_bytes_each) {
        result.status = Status::resource_limit;
        result.fragments.clear();
        return result;
      }
      retained += item_bytes + glyph_count * glyph_bytes_each;

      const auto composition_started = Clock::now();
      const bool negative_rtl =
          has_negative_rtl_advances(layout.get(), profile.run.direction);
      const float normalization_shift =
          negative_rtl ? layout->metrics.advance_x : 0.0F;
      float subset_left = std::numeric_limits<float>::infinity();
      for (const auto &glyph : layout->glyphs) {
        const float x = glyph.x + normalization_shift;
        subset_left = std::min(subset_left, std::min(x, x + glyph.advance_x));
      }
      if (!std::isfinite(subset_left)) {
        result.status = Status::shaping_failed;
        result.fragments.clear();
        return result;
      }
      const float target_left = range.visual_left - anchor_x;
      const float shift = target_left - subset_left;
      for (auto &glyph : layout->glyphs)
        glyph.x += normalization_shift + shift;
      layout->metrics.ink_x += normalization_shift + shift;
      result.composition_ms += std::chrono::duration<double, std::milli>(
                                   Clock::now() - composition_started)
                                   .count();
      const std::size_t order = profile.run.visual_first;
      result.glyph_count += glyph_count;
      result.fragments.push_back({document_byte_base + profile.run.byte_start,
                                  document_byte_base + profile.run.byte_end,
                                  document_byte_base + range.byte_start,
                                  document_byte_base + range.byte_end,
                                  profile.run.direction, profile.run.script_tag,
                                  order, std::move(layout)});
    }

    const auto caret_started = Clock::now();
    constexpr float caret_extent_tolerance = 0.1F;
    for (const auto &profile : profiles) {
      for (const auto &source : profile.carets) {
        const float paragraph_x = profile.visual_left + source.x;
        if (!std::isfinite(paragraph_x)) {
          result.status = Status::shaping_failed;
          result.fragments.clear();
          return result;
        }
        if (paragraph_x < actual_left - caret_extent_tolerance ||
            paragraph_x > actual_right + caret_extent_tolerance)
          continue;
        if (result.carets.size() >=
            (output_budget_bytes - retained) / sizeof(VisualCaret)) {
          result.status = Status::resource_limit;
          result.fragments.clear();
          result.carets.clear();
          return result;
        }
        result.carets.push_back(
            {document_byte_base + profile.run.byte_start + source.utf8_offset,
             source.affinity, paragraph_x - anchor_x});
      }
    }
    std::stable_sort(
        result.carets.begin(), result.carets.end(),
        [](const VisualCaret &left, const VisualCaret &right) {
          if (left.x != right.x)
            return left.x < right.x;
          if (left.document_byte_offset != right.document_byte_offset)
            return left.document_byte_offset < right.document_byte_offset;
          return left.affinity < right.affinity;
        });
    std::vector<VisualCaret> unique_carets;
    unique_carets.reserve(result.carets.size());
    for (const auto &caret : result.carets) {
      if (!std::isfinite(caret.x)) {
        result.status = Status::shaping_failed;
        result.fragments.clear();
        result.carets.clear();
        return result;
      }
      if (!unique_carets.empty() && unique_carets.back().document_byte_offset ==
                                        caret.document_byte_offset) {
        const float magnitude =
            std::max(std::abs(unique_carets.back().x), std::abs(caret.x));
        const float next =
            std::nextafter(magnitude, std::numeric_limits<float>::infinity());
        if (std::abs(unique_carets.back().x - caret.x) <=
            std::max(0.0001F, 2.0F * (next - magnitude))) {
          if (caret.affinity == PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING)
            unique_carets.back().affinity = caret.affinity;
          continue;
        }
      }
      unique_carets.push_back(caret);
    }
    result.carets = std::move(unique_carets);
    result.caret_map_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - caret_started)
            .count();
    result.output_bytes_estimate =
        retained + result.carets.size() * sizeof(VisualCaret);
    result.status = Status::ok;
    return result;
  } catch (...) {
    result.status = Status::resource_limit;
    result.fragments.clear();
    result.carets.clear();
    return result;
  }
}

} // namespace plainroot::render::prototype
