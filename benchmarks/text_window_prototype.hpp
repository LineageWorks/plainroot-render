#pragma once

#include <plainroot/render/text.h>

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

} // namespace plainroot::render::prototype
