#pragma once

#include <plainroot/render/text.h>

#include <cstdint>

namespace plainroot::render::text_detail {
class FontFallbackCache;
}

namespace plainroot::render::detail {
plainroot_render_text_layout* create_layout_with_shaping_context(
    const plainroot_render_text_context* context,
    const plainroot_render_text_layout_options_v1* options,
    const char* shaping_context_utf8,
    std::uint32_t shaping_context_utf8_length,
    std::uint32_t shaping_context_item_offset);

/* The source-window API validates the full context and resolved run metadata
 * before it calls this helper. Keep this fast path private to that caller. */
plainroot_render_text_layout* create_layout_with_source_bidi_run(
    const plainroot_render_text_context* context,
    const plainroot_render_text_layout_options_v1* options,
    const char* shaping_context_utf8,
    std::uint32_t shaping_context_utf8_length,
    std::uint32_t shaping_context_item_offset,
    plainroot::render::text_detail::FontFallbackCache& font_fallback);

bool apply_text_layout_typography(
    plainroot_render_text_layout* layout,
    const plainroot_render_text_layout_options_v2* options);

bool is_valid_shaping_context_internal(const char* utf8,
                                      std::uint32_t length);

plainroot_render_text_layout* create_bidi_context_layout(
    const plainroot_render_text_context* context,
    const plainroot_render_text_layout_options_v2* options,
    const char* bidi_context_utf8, std::uint32_t bidi_context_utf8_length,
    std::uint32_t item_offset, std::uint32_t paragraph_direction);

}  // namespace plainroot::render::detail
