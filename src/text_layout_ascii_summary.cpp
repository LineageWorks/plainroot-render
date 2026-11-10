#include <plainroot/render/text.h>

#include "text_font_fallback.hpp"
#include "text_internal.hpp"

#include <bit>
#include <cstdint>
#include <vector>

namespace {

bool read_ascii_summary(
    const plainroot_render_text_ascii_summary_v1 &summary,
    std::vector<FriBidiChar> *characters) {
  constexpr std::uint64_t kUsedLastWordBits =
      (std::uint64_t{1} << 31) - 1;
  if (characters == nullptr ||
      summary.struct_size != sizeof(summary) ||
      summary.kind != PLAINROOT_RENDER_TEXT_ASCII_SUMMARY_SIMPLE_LTR_V1 ||
      summary.paragraph_byte_length == 0 ||
      (summary.printable_ascii_characters[1] & ~kUsedLastWordBits) != 0)
    return false;
  const std::uint64_t distinct_character_count = static_cast<std::uint64_t>(
      std::popcount(summary.printable_ascii_characters[0]) +
      std::popcount(summary.printable_ascii_characters[1]));
  if (distinct_character_count > summary.paragraph_byte_length)
    return false;

  bool has_latin_letter = false;
  for (std::size_t bit = 0; bit < 95; ++bit) {
    const bool present =
        (summary.printable_ascii_characters[bit / 64] &
         (std::uint64_t{1} << (bit % 64))) != 0;
    if (!present)
      continue;
    const auto value = static_cast<std::uint32_t>(bit + 0x20);
    has_latin_letter |= (value >= 'A' && value <= 'Z') ||
                        (value >= 'a' && value <= 'z');
    characters->push_back(static_cast<FriBidiChar>(value));
  }
  return has_latin_letter && !characters->empty();
}

bool slice_matches_summary(
    const plainroot_render_text_layout_options_v2 &options,
    const plainroot_render_text_ascii_summary_v1 &summary) {
  const auto &text = options.base;
  if (text.utf8 == nullptr || text.utf8_length == 0 ||
      summary.source_slice_byte_offset > summary.paragraph_byte_length ||
      text.utf8_length > summary.paragraph_byte_length -
                             summary.source_slice_byte_offset)
    return false;

  if (summary.source_slice_byte_offset == 0) {
    const auto first = static_cast<unsigned char>(text.utf8[0]);
    if (!((first >= 'A' && first <= 'Z') ||
          (first >= 'a' && first <= 'z')))
      return false;
  }

  for (std::size_t index = 0; index < text.utf8_length; ++index) {
    const auto value = static_cast<unsigned char>(text.utf8[index]);
    if (value < 0x20 || value > 0x7e)
      return false;
    const std::size_t bit = value - 0x20;
    if ((summary.printable_ascii_characters[bit / 64] &
         (std::uint64_t{1} << (bit % 64))) == 0)
      return false;
  }
  return true;
}

} // namespace

extern "C" {

plainroot_render_text_layout *plainroot_render_text_layout_create_v3(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v3 *options) {
  if (context == nullptr || context->fonts.empty() || options == nullptr ||
      options->struct_size != sizeof(*options) ||
      options->base.struct_size != sizeof(options->base) ||
      options->base.base.struct_size != sizeof(options->base.base) ||
      options->base.base.direction != PLAINROOT_RENDER_TEXT_LTR ||
      (options->base.base.script_tag != 0 &&
       options->base.base.script_tag != PLAINROOT_RENDER_TEXT_TAG('L', 'a', 't',
                                                                  'n')) ||
      !slice_matches_summary(options->base, options->paragraph_summary))
    return nullptr;

  try {
    std::vector<FriBidiChar> paragraph_characters;
    paragraph_characters.reserve(95);
    if (!read_ascii_summary(options->paragraph_summary,
                            &paragraph_characters))
      return nullptr;

    std::size_t selected_font = context->fonts.size();
    for (std::size_t index = 0; index < context->fonts.size(); ++index) {
      if (plainroot::render::text_detail::font_covers(
              *context->fonts[index], paragraph_characters, 0,
              paragraph_characters.size())) {
        selected_font = index;
        break;
      }
    }
    if (selected_font == context->fonts.size())
      return nullptr;

    plainroot_render_text_context single_font_context;
    single_font_context.fonts.push_back(context->fonts[selected_font]);
    return plainroot_render_text_layout_create_v2(
        &single_font_context, &options->base);
  } catch (...) {
    return nullptr;
  }
}

} // extern "C"
