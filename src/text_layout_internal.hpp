#pragma once

#include <plainroot/render/text.h>

#include <cstdint>

namespace plainroot::render::detail {

plainroot_render_text_layout* create_bidi_context_layout(
    const plainroot_render_text_context* context,
    const plainroot_render_text_layout_options_v2* options,
    const char* bidi_context_utf8, std::uint32_t bidi_context_utf8_length,
    std::uint32_t item_offset, std::uint32_t paragraph_direction);

}  // namespace plainroot::render::detail
