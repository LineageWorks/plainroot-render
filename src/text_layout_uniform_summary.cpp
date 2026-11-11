#include <plainroot/render/text.h>

#include "text_font_fallback.hpp"
#include "text_internal.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <unicode/uchar.h>

namespace {

bool valid_scalar(std::uint32_t value) {
  return value <= 0x10ffff && !(value >= 0xd800 && value <= 0xdfff);
}

bool valid_summary(
    const plainroot_render_text_uniform_paragraph_summary_v1 &summary) {
  constexpr std::size_t kUnicodeScalarLimit = 0x110000;
  if (summary.struct_size != sizeof(summary) ||
      summary.kind != PLAINROOT_RENDER_TEXT_UNIFORM_PARAGRAPH_SUMMARY_V1 ||
      (summary.direction != PLAINROOT_RENDER_TEXT_LTR &&
       summary.direction != PLAINROOT_RENDER_TEXT_RTL) ||
      summary.script_tag == 0 || summary.paragraph_byte_length == 0 ||
      summary.codepoints == nullptr || summary.codepoint_count == 0 ||
      summary.codepoint_count > summary.paragraph_byte_length ||
      summary.codepoint_count > kUnicodeScalarLimit)
    return false;

  std::uint32_t previous = 0;
  bool has_strong_direction = false;
  bool has_strong_script = false;
  for (std::size_t index = 0; index < summary.codepoint_count; ++index) {
    const std::uint32_t codepoint = summary.codepoints[index];
    if (!valid_scalar(codepoint) || (index > 0 && codepoint <= previous))
      return false;
    if (u_hasBinaryProperty(static_cast<UChar32>(codepoint),
                            UCHAR_BIDI_CONTROL))
      return false;
    const UCharDirection bidi =
        u_charDirection(static_cast<UChar32>(codepoint));
    if ((bidi == U_LEFT_TO_RIGHT &&
         summary.direction != PLAINROOT_RENDER_TEXT_LTR) ||
        ((bidi == U_RIGHT_TO_LEFT || bidi == U_RIGHT_TO_LEFT_ARABIC) &&
         summary.direction != PLAINROOT_RENDER_TEXT_RTL))
      return false;
    has_strong_direction |= bidi == U_LEFT_TO_RIGHT ||
                            bidi == U_RIGHT_TO_LEFT ||
                            bidi == U_RIGHT_TO_LEFT_ARABIC;
    const hb_script_t script =
        hb_unicode_script(hb_unicode_funcs_get_default(), codepoint);
    if (script != HB_SCRIPT_COMMON && script != HB_SCRIPT_INHERITED &&
        script != HB_SCRIPT_UNKNOWN &&
        hb_script_to_iso15924_tag(script) != summary.script_tag)
      return false;
    has_strong_script |= script != HB_SCRIPT_COMMON &&
                         script != HB_SCRIPT_INHERITED &&
                         script != HB_SCRIPT_UNKNOWN;
    previous = codepoint;
  }
  return has_strong_direction && has_strong_script;
}

bool decode_next(const char *text, std::size_t length, std::size_t *offset,
                 std::uint32_t *value) {
  if (text == nullptr || offset == nullptr || value == nullptr ||
      *offset >= length)
    return false;
  const auto first = static_cast<unsigned char>(text[(*offset)++]);
  std::size_t extra = 0;
  std::uint32_t codepoint = first;
  std::uint32_t minimum = 0;
  if (first >= 0xf0 && first <= 0xf4) {
    codepoint &= 0x07;
    extra = 3;
    minimum = 0x10000;
  } else if (first >= 0xe0 && first <= 0xef) {
    codepoint &= 0x0f;
    extra = 2;
    minimum = 0x800;
  } else if (first >= 0xc2 && first <= 0xdf) {
    codepoint &= 0x1f;
    extra = 1;
    minimum = 0x80;
  } else if (first >= 0x80) {
    return false;
  }
  if (extra > length - *offset)
    return false;
  for (std::size_t index = 0; index < extra; ++index) {
    const auto next = static_cast<unsigned char>(text[(*offset)++]);
    if ((next & 0xc0U) != 0x80U)
      return false;
    codepoint = (codepoint << 6) | (next & 0x3fU);
  }
  if (codepoint < minimum || !valid_scalar(codepoint) || codepoint < 0x20 ||
      (codepoint >= 0x7f && codepoint <= 0x9f) || codepoint == 0x2028 ||
      codepoint == 0x2029)
    return false;
  *value = codepoint;
  return true;
}

bool slice_matches_summary(
    const plainroot_render_text_layout_options_v2 &options,
    const plainroot_render_text_uniform_paragraph_summary_v1 &summary) {
  const auto &text = options.base;
  if (text.utf8 == nullptr || text.utf8_length == 0 ||
      summary.source_slice_byte_offset > summary.paragraph_byte_length ||
      text.utf8_length >
          summary.paragraph_byte_length - summary.source_slice_byte_offset)
    return false;

  std::size_t offset = 0;
  while (offset < text.utf8_length) {
    std::uint32_t codepoint = 0;
    if (!decode_next(text.utf8, text.utf8_length, &offset, &codepoint) ||
        !std::binary_search(summary.codepoints,
                            summary.codepoints + summary.codepoint_count,
                            codepoint) ||
        u_hasBinaryProperty(static_cast<UChar32>(codepoint),
                            UCHAR_BIDI_CONTROL))
      return false;

    const UCharDirection bidi =
        u_charDirection(static_cast<UChar32>(codepoint));
    if (bidi == U_LEFT_TO_RIGHT &&
        summary.direction != PLAINROOT_RENDER_TEXT_LTR)
      return false;
    if ((bidi == U_RIGHT_TO_LEFT || bidi == U_RIGHT_TO_LEFT_ARABIC) &&
        summary.direction != PLAINROOT_RENDER_TEXT_RTL)
      return false;

    const hb_script_t script =
        hb_unicode_script(hb_unicode_funcs_get_default(), codepoint);
    if (script != HB_SCRIPT_COMMON && script != HB_SCRIPT_INHERITED &&
        script != HB_SCRIPT_UNKNOWN &&
        hb_script_to_iso15924_tag(script) != summary.script_tag)
      return false;
  }
  return true;
}

} // namespace

extern "C" {

plainroot_render_text_layout *plainroot_render_text_layout_create_v4(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v4 *options) {
  if (context == nullptr || context->fonts.empty() || options == nullptr ||
      options->struct_size != sizeof(*options) ||
      options->base.struct_size != sizeof(options->base) ||
      options->base.base.struct_size != sizeof(options->base.base) ||
      !valid_summary(options->paragraph_summary) ||
      options->base.base.direction != options->paragraph_summary.direction ||
      (options->base.base.script_tag != 0 &&
       options->base.base.script_tag !=
           options->paragraph_summary.script_tag) ||
      options->paragraph_summary.source_slice_byte_offset >
          UINT64_MAX - options->base.base.utf8_length ||
      !slice_matches_summary(options->base, options->paragraph_summary))
    return nullptr;

  try {
    std::size_t selected_font = context->fonts.size();
    for (std::size_t index = 0; index < context->fonts.size(); ++index) {
      if (plainroot::render::text_detail::font_covers_codepoints(
              *context->fonts[index], options->paragraph_summary.codepoints,
              options->paragraph_summary.codepoint_count)) {
        selected_font = index;
        break;
      }
    }
    if (selected_font == context->fonts.size())
      return nullptr;

    plainroot_render_text_context single_font_context;
    single_font_context.fonts.push_back(context->fonts[selected_font]);
    auto layout_options = options->base;
    layout_options.base.direction = options->paragraph_summary.direction;
    layout_options.base.script_tag = options->paragraph_summary.script_tag;
    return plainroot_render_text_layout_create_v2(&single_font_context,
                                                  &layout_options);
  } catch (...) {
    return nullptr;
  }
}

plainroot_render_text_layout *plainroot_render_text_layout_create_v5(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v5 *options) {
  if (context == nullptr || context->fonts.empty() || options == nullptr ||
      options->struct_size != sizeof(*options) ||
      options->base.struct_size != sizeof(options->base) ||
      options->base.base.struct_size != sizeof(options->base.base) ||
      options->base.base.base.struct_size !=
          sizeof(options->base.base.base) ||
      !valid_summary(options->base.paragraph_summary) ||
      options->base.base.base.direction !=
          options->base.paragraph_summary.direction ||
      (options->base.base.base.script_tag != 0 &&
       options->base.base.base.script_tag !=
           options->base.paragraph_summary.script_tag) ||
      !slice_matches_summary(options->base.base,
                             options->base.paragraph_summary) ||
      options->shaping_context_utf8 == nullptr ||
      options->shaping_context_utf8_length == 0 ||
      options->shaping_context_utf8_length >
          PLAINROOT_RENDER_TEXT_SHAPING_CONTEXT_MAX_BYTES_V1 ||
      options->shaping_context_item_offset >
          options->shaping_context_utf8_length ||
      options->base.base.base.utf8_length >
          options->shaping_context_utf8_length -
              options->shaping_context_item_offset ||
      options->shaping_context_item_offset >
          options->base.paragraph_summary.source_slice_byte_offset ||
      options->base.base.base.utf8_length >
          options->base.paragraph_summary.paragraph_byte_length -
              options->base.paragraph_summary.source_slice_byte_offset ||
      options->shaping_context_utf8_length -
              options->shaping_context_item_offset -
              options->base.base.base.utf8_length >
          options->base.paragraph_summary.paragraph_byte_length -
              options->base.paragraph_summary.source_slice_byte_offset -
              options->base.base.base.utf8_length ||
      std::memcmp(options->shaping_context_utf8 +
                      options->shaping_context_item_offset,
                  options->base.base.base.utf8,
                  options->base.base.base.utf8_length) != 0)
    return nullptr;

  auto context_summary = options->base.paragraph_summary;
  context_summary.source_slice_byte_offset -=
      options->shaping_context_item_offset;
  auto context_options = options->base.base;
  context_options.base.utf8 = options->shaping_context_utf8;
  context_options.base.utf8_length = options->shaping_context_utf8_length;
  if (!slice_matches_summary(context_options, context_summary))
    return nullptr;

  try {
    std::size_t selected_font = context->fonts.size();
    for (std::size_t index = 0; index < context->fonts.size(); ++index) {
      if (plainroot::render::text_detail::font_covers_codepoints(
              *context->fonts[index],
              options->base.paragraph_summary.codepoints,
              options->base.paragraph_summary.codepoint_count)) {
        selected_font = index;
        break;
      }
    }
    if (selected_font == context->fonts.size())
      return nullptr;
    auto layout_options = options->base.base;
    layout_options.base.direction = options->base.paragraph_summary.direction;
    layout_options.base.script_tag = options->base.paragraph_summary.script_tag;
    const uint32_t paragraph_direction =
        options->base.paragraph_summary.direction == PLAINROOT_RENDER_TEXT_RTL
            ? PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL
            : PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR;
    return plainroot_render_text_layout_create_uniform_bidi_context_internal(
        context->fonts[selected_font], &layout_options,
        options->shaping_context_utf8, options->shaping_context_utf8_length,
        options->shaping_context_item_offset, paragraph_direction);
  } catch (...) {
    return nullptr;
  }
}

} // extern "C"
