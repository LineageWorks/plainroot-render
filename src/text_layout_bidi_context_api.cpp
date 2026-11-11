#include <plainroot/render/text.h>

#include "text_layout_internal.hpp"

#include <cstring>

extern "C" {

plainroot_render_text_layout* plainroot_render_text_layout_create_v8(
    const plainroot_render_text_context* context,
    const plainroot_render_text_layout_options_v8* options) {
  if (context == nullptr || options == nullptr ||
      options->struct_size != sizeof(*options) ||
      options->base.struct_size != sizeof(options->base) ||
      options->base.base.struct_size != sizeof(options->base.base) ||
      options->bidi_context_utf8 == nullptr ||
      options->bidi_context_utf8_length == 0 ||
      options->bidi_context_utf8_length >
          PLAINROOT_RENDER_TEXT_BIDI_CONTEXT_MAX_BYTES_V1 ||
      std::memchr(options->bidi_context_utf8, '\n',
                  options->bidi_context_utf8_length) != nullptr ||
      std::memchr(options->bidi_context_utf8, '\r',
                  options->bidi_context_utf8_length) != nullptr ||
      options->item_offset > options->bidi_context_utf8_length ||
      options->paragraph_direction >
          PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL)
    return nullptr;

  return plainroot::render::detail::create_bidi_context_layout(
      context, &options->base, options->bidi_context_utf8,
      options->bidi_context_utf8_length, options->item_offset,
      options->paragraph_direction);
}

}  // extern "C"
