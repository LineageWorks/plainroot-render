#pragma once

#include "text_internal.hpp"

#include <fribidi.h>
#include <hb-ot.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace plainroot::render::text_detail {

using FallbackHbFont =
    std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)>;

inline bool ignorable_for_font_coverage(std::uint32_t value) {
  return value == 0x00ad || value == 0x034f || value == 0x061c ||
         value == 0x115f || value == 0x1160 || value == 0x17b4 ||
         value == 0x17b5 || value == 0x180e ||
         (value >= 0x200b && value <= 0x200f) ||
         (value >= 0x202a && value <= 0x202e) ||
         (value >= 0x2060 && value <= 0x206f) || value == 0x3164 ||
         value == 0xfeff || (value >= 0xfe00 && value <= 0xfe0f) ||
         value == 0xffa0 || (value >= 0xfff0 && value <= 0xfff8) ||
         (value >= 0x1bca0 && value <= 0x1bca3) ||
         (value >= 0x1d173 && value <= 0x1d17a) ||
         (value >= 0xe0000 && value <= 0xe0fff);
}

inline bool font_covers(hb_font_t *hb_font,
                        const std::vector<FriBidiChar> &text,
                        std::size_t begin, std::size_t end);

inline bool font_covers(const plainroot_render_text_font_data &font,
                        const std::vector<FriBidiChar> &text, std::size_t begin,
                        std::size_t end) {
  FallbackHbFont hb_font(hb_font_create(font.face), hb_font_destroy);
  if (hb_font.get() == hb_font_get_empty())
    return false;
  hb_ot_font_set_funcs(hb_font.get());
  return font_covers(hb_font.get(), text, begin, end);
}

inline bool font_covers(hb_font_t *hb_font,
                        const std::vector<FriBidiChar> &text,
                        std::size_t begin, std::size_t end) {
  if (hb_font == nullptr || hb_font == hb_font_get_empty() || begin > end ||
      end > text.size())
    return false;
  for (std::size_t index = begin; index < end; ++index) {
    const auto codepoint = static_cast<std::uint32_t>(text[index]);
    if (ignorable_for_font_coverage(codepoint))
      continue;
    hb_codepoint_t glyph = 0;
    if (!hb_font_get_nominal_glyph(hb_font, codepoint, &glyph) ||
        glyph == 0)
      return false;
  }
  return true;
}

inline bool font_covers_codepoints(const plainroot_render_text_font_data &font,
                                   const std::uint32_t *codepoints,
                                   std::size_t count) {
  using HbFont = std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)>;
  if (codepoints == nullptr || count == 0)
    return false;
  HbFont hb_font(hb_font_create(font.face), hb_font_destroy);
  if (hb_font.get() == hb_font_get_empty())
    return false;
  hb_ot_font_set_funcs(hb_font.get());
  for (std::size_t index = 0; index < count; ++index) {
    const auto codepoint = codepoints[index];
    if (ignorable_for_font_coverage(codepoint))
      continue;
    hb_codepoint_t glyph = 0;
    if (!hb_font_get_nominal_glyph(hb_font.get(), codepoint, &glyph) ||
        glyph == 0)
      return false;
  }
  return true;
}

inline std::size_t
fallback_font_for(const plainroot_render_text_context *context,
                  const std::vector<FriBidiChar> &text, std::size_t begin,
                  std::size_t end) {
  for (std::size_t index = 0; index < context->fonts.size(); ++index)
    if (font_covers(*context->fonts[index], text, begin, end))
      return index;
  return 0;
}

class FontFallbackCache final {
public:
  explicit FontFallbackCache(const plainroot_render_text_context *context)
      : context_(context),
        fonts_(context == nullptr ? 0 : context->fonts.size()) {}

  // Prefer a single face for contextual shaping. Only break a mixed-coverage
  // run at extended grapheme boundaries, and shape adjacent equal faces together.
  template <class Boundary, class Emit>
  void for_each_run(const std::vector<FriBidiChar> &text, std::size_t begin,
                    std::size_t end, Boundary is_boundary, Emit emit) {
    if (begin == end) return;
    if (context_->fonts.size() == 1) {
      emit(begin, end, 0);
      return;
    }
    if (const auto face = covering_face(text, begin, end)) {
      emit(begin, end, *face);
      return;
    }

    std::size_t run_begin = begin;
    std::size_t run_face = 0;
    for (std::size_t first = begin; first < end;) {
      std::size_t next = first + 1;
      while (next < end && !is_boundary(next)) ++next;
      const auto face = covering_face(text, first, next).value_or(0);
      if (first != begin && face != run_face) {
        emit(run_begin, first, run_face);
        run_begin = first;
      }
      run_face = face;
      first = next;
    }
    emit(run_begin, end, run_face);
  }

private:
  std::optional<std::size_t> covering_face(const std::vector<FriBidiChar> &text,
                                           std::size_t begin, std::size_t end) {
    for (std::size_t index = 0; index < context_->fonts.size(); ++index) {
      if (!fonts_[index].has_value()) {
        FallbackHbFont font(hb_font_create(context_->fonts[index]->face),
                            hb_font_destroy);
        if (font.get() == hb_font_get_empty()) continue;
        hb_ot_font_set_funcs(font.get());
        fonts_[index].emplace(std::move(font));
      }
      if (fonts_[index].has_value() &&
          font_covers(fonts_[index]->get(), text, begin, end))
        return index;
    }
    return std::nullopt;
  }

  const plainroot_render_text_context *context_ = nullptr;
  std::vector<std::optional<FallbackHbFont>> fonts_;
};

} // namespace plainroot::render::text_detail
