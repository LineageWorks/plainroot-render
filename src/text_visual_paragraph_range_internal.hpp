#pragma once

#include "text_visual_window_api_internal.hpp"

#include <cstddef>

namespace plainroot::render::prototype {

bool visual_paragraph_direct_range_applies(
    std::size_t source_byte_length) noexcept;

plainroot_render_text_layout *create_visual_paragraph_direct_range(
    const ProgressiveParagraphAnalysis &analysis, std::size_t range_start,
    std::size_t range_end, std::size_t output_budget_bytes,
    std::size_t additional_shape_input_budget_bytes);

bool modeled_visual_range_layout_bytes(
    const plainroot_render_text_layout &layout, std::size_t grapheme_count,
    std::size_t *bytes);

} // namespace plainroot::render::prototype
