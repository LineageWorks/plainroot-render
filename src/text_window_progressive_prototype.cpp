#include "text_window_progressive_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace plainroot::render::prototype {

ProgressiveWindowResult shape_progressive_visual_paragraph_window(
    const ProgressiveParagraphAnalysis &paragraph,
    std::uint64_t anchor_document_byte_offset,
    std::uint32_t anchor_affinity, float extent_before, float extent_after,
    std::size_t output_budget_bytes, std::size_t scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes) {
  ProgressiveWindowResult progressive;
  auto &window = progressive.window;
  window.anchor_document_byte_offset = anchor_document_byte_offset;
  window.anchor_affinity = anchor_affinity;
  window.paragraph_scratch_bytes_estimate =
      paragraph.peak_analysis_scratch_bytes;

  if (paragraph.status != Status::ok) {
    window.status = paragraph.status;
    return progressive;
  }
  if (paragraph.context == nullptr ||
      (anchor_affinity != PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING &&
       anchor_affinity != PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING) ||
      !std::isfinite(extent_before) || !std::isfinite(extent_after) ||
      extent_before < 0.0F || extent_after < 0.0F ||
      output_budget_bytes == 0 || scratch_budget_bytes == 0 ||
      shaping_work_budget_bytes == 0 ||
      anchor_document_byte_offset < paragraph.document_byte_base ||
      anchor_document_byte_offset >
          paragraph.document_byte_base + paragraph.source_byte_length)
    return progressive;

  const std::size_t anchor_local = static_cast<std::size_t>(
      anchor_document_byte_offset - paragraph.document_byte_base);
  const auto anchor_boundary =
      std::lower_bound(paragraph.graphemes.begin(), paragraph.graphemes.end(),
                       anchor_local);
  if (anchor_boundary == paragraph.graphemes.end() ||
      *anchor_boundary != anchor_local) {
    window.status = Status::anchor_not_found;
    return progressive;
  }
  if (paragraph.retained_scratch_bytes > scratch_budget_bytes) {
    window.status = Status::resource_limit;
    return progressive;
  }

  auto options = paragraph.options;
  options.language = paragraph.has_language ? paragraph.language.c_str()
                                             : nullptr;
  const auto shaping_started = std::chrono::steady_clock::now();
  progressive = shape_progressive_visual_runs(
      paragraph.context, &options, paragraph.document_byte_base, anchor_local,
      anchor_affinity, extent_before, extent_after, paragraph.runs,
      paragraph.codepoints, paragraph.logical, paragraph.source_byte_length,
      paragraph.graphemes,
      paragraph.logical_run_order, paragraph.run_index_by_codepoint,
      output_budget_bytes,
      scratch_budget_bytes, shaping_work_budget_bytes,
      paragraph.retained_scratch_bytes);
  progressive.progressive_window_ms =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - shaping_started)
          .count();
  progressive.window.paragraph_scratch_bytes_estimate = std::max(
      progressive.window.paragraph_scratch_bytes_estimate,
      paragraph.peak_analysis_scratch_bytes);
  // This operation reuses retained paragraph analysis and does not inspect
  // the caller's complete UTF-8 paragraph again.
  progressive.source_bytes_scanned = 0;
  return progressive;
}

ProgressiveWindowResult shape_progressive_visual_window(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t document_byte_base, std::size_t anchor_byte_offset,
    std::uint32_t anchor_affinity, float extent_before, float extent_after,
    std::size_t output_budget_bytes, std::size_t paragraph_scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes) {
  ProgressiveParagraphAnalysis paragraph;
  analyze_progressive_visual_paragraph(
      context, options, options != nullptr ? options->direction
                                           : static_cast<std::uint32_t>(
                                                 PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO),
      document_byte_base, paragraph_scratch_budget_bytes, &paragraph);
  auto result = shape_progressive_visual_paragraph_window(
      paragraph, anchor_byte_offset, anchor_affinity, extent_before,
      extent_after, output_budget_bytes, paragraph_scratch_budget_bytes,
      shaping_work_budget_bytes);
  result.source_bytes_scanned = paragraph.source_bytes_scanned;
  result.window.paragraph_decode_ms = paragraph.paragraph_decode_ms;
  result.window.bidi_itemization_ms = paragraph.bidi_itemization_ms;
  return result;
}

}  // namespace plainroot::render::prototype
