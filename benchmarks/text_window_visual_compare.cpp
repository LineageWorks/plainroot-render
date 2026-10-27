#include "text_window_compare_internal.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace plainroot::render::prototype::benchmark {
using plainroot::render::prototype::Status;

bool compare_visual_window(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    const plainroot_render_text_layout *reference, std::uint64_t document_base,
    std::uint32_t anchor_offset, std::uint32_t anchor_affinity, float anchor_x,
    float extent_before, float extent_after, float position_tolerance,
    std::size_t source_bytes, std::string_view scenario_name,
    std::string_view position_name, bool progressive) {
  const float caret_position_tolerance = position_tolerance;
  plainroot::render::prototype::ProgressiveWindowResult progressive_result;
  plainroot::render::prototype::VisualWindowResult window;
  if (progressive) {
    progressive_result =
        plainroot::render::prototype::shape_progressive_visual_window(
            context, options, document_base,
            static_cast<std::size_t>(document_base + anchor_offset),
            anchor_affinity, extent_before, extent_after, kOutputBudget,
            kParagraphScratchBudget, kProgressiveShapingWorkBudget);
    if (progressive_result.window.status == Status::unsupported_visual_runs) {
      std::cout << "scenario=" << scenario_name
                << " mode=progressive-window-compare"
                << " source_bytes=" << source_bytes
                << " position=" << position_name
                << " fallback=unsupported-visual-runs"
                << " equivalent=not-attempted\n";
      return true;
    }
    window = std::move(progressive_result.window);
  } else {
    window = plainroot::render::prototype::shape_visual_window(
        context, options, document_base, document_base + anchor_offset,
        anchor_affinity, extent_before, extent_after, kOutputBudget,
        kParagraphScratchBudget);
  }
  if (window.status != Status::ok) {
    if (window.status == Status::resource_limit) {
      if (!window.fragments.empty() || !window.carets.empty() ||
          window.glyph_count != 0 || window.output_bytes_estimate != 0) {
        std::cerr << "resource-limit fallback returned partial output\n";
        return false;
      }
      std::cout << "scenario=" << scenario_name << " mode="
                << (progressive ? "progressive-window-compare"
                                : "visual-window-compare")
                << " source_bytes=" << source_bytes
                << " position=" << position_name
                << " fallback=resource-limit equivalent=not-attempted"
                << " scratch_bytes=" << window.paragraph_scratch_bytes_estimate
                << " output_bytes=" << window.output_bytes_estimate << '\n';
      return true;
    }
    std::cerr << "visual-window prototype failed with status "
              << static_cast<int>(window.status)
              << " scratch=" << window.paragraph_scratch_bytes_estimate
              << " output=" << window.output_bytes_estimate
              << " fragments=" << window.fragments.size() << '\n';
    return false;
  }

  const float wanted_left = anchor_x - extent_before;
  const float wanted_right = anchor_x + extent_after;
  std::map<std::uint32_t, std::pair<float, float>> reference_clusters;
  const std::size_t reference_glyph_count =
      plainroot_render_text_layout_glyph_count(reference);
  for (std::size_t index = 0; index < reference_glyph_count; ++index) {
    plainroot_render_text_glyph_v1 glyph{};
    if (!query_glyph(reference, index, &glyph))
      return false;
    const float end = glyph.x + glyph.advance_x;
    const float left = std::min(glyph.x, end);
    const float right = std::max(glyph.x, end);
    auto [entry, inserted] =
        reference_clusters.try_emplace(glyph.cluster, std::pair{left, right});
    if (!inserted) {
      entry->second.first = std::min(entry->second.first, left);
      entry->second.second = std::max(entry->second.second, right);
    }
  }
  std::set<std::uint32_t> expected_clusters;
  for (const auto &[cluster, extent] : reference_clusters)
    if (extent.second >= wanted_left && extent.first <= wanted_right)
      expected_clusters.insert(cluster);

  std::set<std::uint32_t> actual_clusters;
  std::vector<Caret> expected_carets;
  std::vector<Caret> actual_carets;
  std::size_t expected_glyphs = 0;
  std::size_t actual_glyphs = 0;
  bool equivalent = true;
  for (const auto &fragment : window.fragments) {
    const auto first = static_cast<std::uint32_t>(fragment.document_byte_start -
                                                  document_base);
    const auto last =
        static_cast<std::uint32_t>(fragment.document_byte_end - document_base);
    std::vector<ExpectedGlyph> expected;
    if (!collect_glyphs(reference, first, last, &expected)) {
      return false;
    }
    const std::size_t actual_count =
        plainroot_render_text_layout_glyph_count(fragment.layout.get());
    if (expected.size() != actual_count)
      equivalent = false;
    expected_glyphs += expected.size();
    actual_glyphs += actual_count;
    for (const auto &item : expected)
      actual_clusters.insert(item.paragraph_cluster);
    for (std::size_t index = 0; index < actual_count; ++index) {
      plainroot_render_text_glyph_v1 actual{};
      if (!query_glyph(fragment.layout.get(), index, &actual))
        return false;
      const auto document_cluster = static_cast<std::uint32_t>(
          fragment.document_byte_start - document_base + actual.cluster);
      actual_clusters.insert(document_cluster);
      if (index >= expected.size())
        continue;
      const auto &wanted = expected[index].glyph;
      if (wanted.glyph_id != actual.glyph_id ||
          wanted.cluster != document_cluster ||
          std::abs(static_cast<double>(wanted.x - anchor_x) - actual.x) >
              position_tolerance ||
          !nearly_equal(wanted.y, actual.y) ||
          !nearly_equal(wanted.advance_x, actual.advance_x) ||
          !nearly_equal(wanted.advance_y, actual.advance_y))
        equivalent = false;
    }
  }
  equivalent = equivalent && actual_clusters == expected_clusters;
  if (!caret_stops(reference, static_cast<std::uint32_t>(document_base), 0,
                   options->utf8_length, 0.0F, false, &expected_carets))
    return false;
  for (const auto &stop : window.carets)
    actual_carets.push_back({stop.document_byte_offset, stop.affinity, stop.x});
  for (auto &stop : expected_carets)
    stop.x -= anchor_x;
  std::erase_if(expected_carets, [&](const Caret &stop) {
    return stop.x < window.actual_visual_left - caret_position_tolerance ||
           stop.x > window.actual_visual_right + caret_position_tolerance;
  });
  coalesce_float_duplicate_stops(&expected_carets, caret_position_tolerance);
  coalesce_float_duplicate_stops(&actual_carets, caret_position_tolerance);
  if (expected_carets.size() != actual_carets.size()) {
    equivalent = false;
    std::cerr << "visual caret count mismatch expected="
              << expected_carets.size() << " actual=" << actual_carets.size()
              << '\n';
    std::size_t missing_count = 0;
    for (const auto &expected : expected_carets) {
      const auto found = std::find_if(
          actual_carets.begin(), actual_carets.end(), [&](const Caret &actual) {
            return expected.offset == actual.offset &&
                   expected.affinity == actual.affinity &&
                   std::abs(expected.x - actual.x) <= caret_position_tolerance;
          });
      if (found == actual_carets.end()) {
        ++missing_count;
        if (missing_count <= 12)
          std::cerr << "  missing actual for [" << expected.offset << ','
                    << expected.affinity << ',' << expected.x << "]\n";
      }
    }
    if (missing_count > 12)
      std::cerr << "  ... " << (missing_count - 12)
                << " additional missing stops suppressed\n";
    std::size_t unexpected_count = 0;
    for (const auto &actual : actual_carets) {
      const auto found = std::find_if(
          expected_carets.begin(), expected_carets.end(),
          [&](const Caret &expected) {
            return expected.offset == actual.offset &&
                   expected.affinity == actual.affinity &&
                   std::abs(expected.x - actual.x) <= caret_position_tolerance;
          });
      if (found == expected_carets.end()) {
        ++unexpected_count;
        if (unexpected_count <= 12)
          std::cerr << "  unexpected actual [" << actual.offset << ','
                    << actual.affinity << ',' << actual.x << "]\n";
      }
    }
    if (unexpected_count > 12)
      std::cerr << "  ... " << (unexpected_count - 12)
                << " additional unexpected stops suppressed\n";
  } else {
    for (std::size_t index = 0; index < expected_carets.size(); ++index) {
      const auto &expected = expected_carets[index];
      const auto &actual = actual_carets[index];
      if (expected.offset != actual.offset ||
          expected.affinity != actual.affinity ||
          std::abs(static_cast<double>(expected.x) - actual.x) >
              caret_position_tolerance) {
        equivalent = false;
        std::cerr << "visual caret mismatch index=" << index << " expected=["
                  << expected.offset << ',' << expected.affinity << ','
                  << expected.x << "] actual=[" << actual.offset << ','
                  << actual.affinity << ',' << actual.x << "]\n";
        break;
      }
    }
  }
  const auto anchor_found =
      std::find_if(actual_carets.begin(), actual_carets.end(),
                   [document_base, anchor_offset, anchor_affinity,
                    caret_position_tolerance](const Caret &stop) {
                     return stop.offset == document_base + anchor_offset &&
                            stop.affinity == anchor_affinity &&
                            std::abs(stop.x) <= caret_position_tolerance;
                   });
  equivalent = equivalent && anchor_found != actual_carets.end();
  if (anchor_found == actual_carets.end())
    std::cerr << "visual window omitted anchor stop at "
              << document_base + anchor_offset
              << " affinity=" << anchor_affinity << '\n';

  std::cout << "scenario=" << scenario_name << " mode="
            << (progressive ? "progressive-window-compare"
                            : "visual-window-compare")
            << " source_bytes=" << source_bytes << " position=" << position_name
            << " caret_tolerance_px=" << caret_position_tolerance
            << " anchor_offset=" << anchor_offset
            << " anchor_affinity=" << anchor_affinity
            << " requested_before=" << extent_before
            << " requested_after=" << extent_after
            << " paragraph_decode_ms=" << window.paragraph_decode_ms
            << " bidi_itemization_ms=" << window.bidi_itemization_ms
            << " actual_left=" << window.actual_visual_left
            << " actual_right=" << window.actual_visual_right;
  if (progressive) {
    std::cout << " progressive_shaping_ms="
              << progressive_result.progressive_shaping_ms
              << " progressive_window_ms="
              << progressive_result.progressive_window_ms
              << " shaped_source_bytes="
              << progressive_result.shaped_source_bytes
              << " visual_runs_shaped=" << progressive_result.visual_runs_shaped
              << " expansion_iterations="
              << progressive_result.expansion_iterations
              << " stabilized_before_full_run="
              << (progressive_result.stabilized_before_full_run ? "yes" : "no")
              << " shaped_full_run="
              << (progressive_result.shaped_full_run ? "yes" : "no");
  } else {
    std::cout << " full_run_shaping_ms=" << window.full_run_shaping_ms
              << " selection_ms=" << window.visual_selection_ms
              << " subset_shaping_ms=" << window.item_shaping_ms
              << " composition_ms=" << window.composition_ms
              << " caret_map_ms=" << window.caret_map_ms;
  }
  std::cout << " scratch_bytes=" << window.paragraph_scratch_bytes_estimate
            << " output_bytes=" << window.output_bytes_estimate
            << " fragments=" << window.fragments.size()
            << " expected_glyphs=" << expected_glyphs
            << " actual_glyphs=" << actual_glyphs << " clusters_match="
            << (actual_clusters == expected_clusters ? "yes" : "no")
            << " caret_stops=" << actual_carets.size()
            << " equivalent=" << (equivalent ? "yes" : "no") << '\n';
  return equivalent;
}

} // namespace plainroot::render::prototype::benchmark
