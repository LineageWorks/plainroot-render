#pragma once

#include <plainroot/render/text.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace plainroot::render::prototype {

struct LayoutDeleter final {
  void operator()(plainroot_render_text_layout *layout) const {
    plainroot_render_text_layout_destroy(layout);
  }
};

using Layout = std::unique_ptr<plainroot_render_text_layout, LayoutDeleter>;

enum class Status {
  ok,
  invalid_request,
  unsupported_font_set,
  resource_limit,
  bidi_analysis_failed,
  shaping_failed,
  unsupported_visual_runs,
  anchor_not_found,
};

struct Fragment final {
  std::uint64_t run_document_byte_start = 0;
  std::uint64_t run_document_byte_end = 0;
  std::uint64_t document_byte_start = 0;
  std::uint64_t document_byte_end = 0;
  std::uint32_t direction = PLAINROOT_RENDER_TEXT_LTR;
  std::uint32_t script_tag = 0;
  std::size_t visual_order = 0;
  Layout layout;
};

struct VisualCaret final {
  std::uint64_t document_byte_offset = 0;
  std::uint32_t affinity = PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
  float x = 0.0F;
};

struct Result final {
  Status status = Status::invalid_request;
  double paragraph_decode_ms = 0.0;
  double bidi_itemization_ms = 0.0;
  double item_shaping_ms = 0.0;
  double caret_map_ms = 0.0;
  std::size_t paragraph_scratch_bytes_estimate = 0;
  std::size_t output_bytes_estimate = 0;
  std::size_t glyph_count = 0;
  std::vector<Fragment> fragments;
};

struct VisualWindowResult final {
  Status status = Status::invalid_request;
  double paragraph_decode_ms = 0.0;
  double bidi_itemization_ms = 0.0;
  double full_run_shaping_ms = 0.0;
  double visual_selection_ms = 0.0;
  double item_shaping_ms = 0.0;
  double composition_ms = 0.0;
  double caret_map_ms = 0.0;
  std::size_t paragraph_scratch_bytes_estimate = 0;
  std::size_t output_bytes_estimate = 0;
  std::size_t glyph_count = 0;
  std::uint64_t anchor_document_byte_offset = 0;
  std::uint32_t anchor_affinity = PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
  float actual_visual_left = 0.0F;
  float actual_visual_right = 0.0F;
  bool touches_visual_left_run_edge = false;
  bool touches_visual_right_run_edge = false;
  float visual_left_run_edge_x = 0.0F;
  float visual_right_run_edge_x = 0.0F;
  std::vector<Fragment> fragments;
  std::vector<VisualCaret> carets;
};

struct ProgressiveWindowResult final {
  VisualWindowResult window;
  std::size_t shaped_source_bytes = 0;
  std::size_t source_bytes_scanned = 0;
  std::size_t expansion_iterations = 0;
  std::size_t visual_runs_shaped = 0;
  double source_analysis_ms = 0.0;
  double progressive_shaping_ms = 0.0;
  double progressive_window_ms = 0.0;
  bool stabilized_before_full_run = false;
  bool shaped_full_run = false;
  bool used_bounded_ascii_path = false;
};

/* Benchmark-only representation of the editor's cached source facts. This
 * summary is built during document indexing; a viewport request must not scan
 * the complete logical paragraph to recreate it. */
struct PrintableAsciiParagraphSummary final {
  std::uint64_t paragraph_byte_length = 0;
  std::array<std::uint64_t, 2> printable_characters{};
  bool starts_with_ascii_letter = false;
};

/* Benchmark-only prototype: resolve the complete paragraph, then shape the
 * intersections of a logical byte window with its bidi/script runs. Each
 * returned fragment owns only the selected item text and glyphs. This does
 * not define the eventual public viewport-window API. */
Result
shape_logical_range(const plainroot_render_text_context *context,
                    const plainroot_render_text_layout_options_v1 *options,
                    std::uint64_t document_byte_base, std::size_t range_start,
                    std::size_t range_end, std::size_t output_budget_bytes,
                    std::size_t paragraph_scratch_budget_bytes);

/* Benchmark-only visual-window prototype. Full bidi/script runs are shaped
 * one at a time to determine visual extents and the requested offset+affinity
 * anchor. Only complete HarfBuzz clusters intersecting those extents are
 * reshaped and retained. Fragments contain glyph output; the result-level
 * caret map preserves paragraph bidi affinity at clipped fragment edges.
 * Returned glyph and caret x coordinates share a local frame with the
 * requested anchor at x=0. */
VisualWindowResult
shape_visual_window(const plainroot_render_text_context *context,
                    const plainroot_render_text_layout_options_v1 *options,
                    std::uint64_t document_byte_base,
                    std::size_t anchor_byte_offset,
                    std::uint32_t anchor_affinity, float extent_before,
                    float extent_after, std::size_t output_budget_bytes,
                    std::size_t paragraph_scratch_budget_bytes);

/* Benchmark-only prototype. It resolves the complete paragraph into
 * direction/script runs, progressively shapes the anchor run, and walks
 * adjacent visual runs as needed to cover the requested extents. */
ProgressiveWindowResult shape_progressive_visual_window(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t document_byte_base, std::size_t anchor_byte_offset,
    std::uint32_t anchor_affinity, float extent_before, float extent_after,
    std::size_t output_budget_bytes, std::size_t paragraph_scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes);

/* Benchmark-only bounded-analysis path for single-line printable ASCII text
 * with LTR paragraph direction. It scans the source once, builds only a local
 * byte/grapheme window around the anchor, and returns resource_limit when that
 * bounded context cannot produce a stable viewport. */
ProgressiveWindowResult shape_progressive_ascii_visual_window(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t document_byte_base, std::size_t anchor_byte_offset,
    std::uint32_t anchor_affinity, float extent_before, float extent_after,
    std::size_t output_budget_bytes, std::size_t paragraph_scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes);

/* Benchmark-only cached-summary path. options->utf8 is a bounded source
 * slice; paragraph_byte_base and summary describe the complete paragraph.
 * The slice must contain the requested document-absolute anchor. */
ProgressiveWindowResult shape_progressive_ascii_visual_window_from_slice(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t paragraph_byte_base,
    const PrintableAsciiParagraphSummary &summary,
    std::uint64_t source_slice_byte_offset,
    std::uint64_t anchor_byte_offset, std::uint32_t anchor_affinity,
    float extent_before, float extent_after, std::size_t output_budget_bytes,
    std::size_t paragraph_scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes);

} // namespace plainroot::render::prototype
