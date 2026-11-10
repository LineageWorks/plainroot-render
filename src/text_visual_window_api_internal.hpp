#pragma once

#include "text_window_progressive_internal.hpp"

#include <cstdint>

struct plainroot_render_text_visual_window_v1 {
  plainroot::render::prototype::ProgressiveWindowResult result;
};

struct plainroot_render_text_visual_paragraph_v1 {
  plainroot::render::prototype::ProgressiveParagraphAnalysis analysis;
};

std::uint32_t plainroot_render_text_visual_window_status_value(
    plainroot::render::prototype::Status status) noexcept;
