#include "text_window_prototype.hpp"
#include "text_window_internal.hpp"

#include "text_font_fallback.hpp"
#include "text_internal.hpp"

#include <fribidi.h>
#include <hb-ot.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <utility>

namespace plainroot::render::prototype {
namespace detail {
using Clock = std::chrono::steady_clock;
using HbFont = std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)>;
using HbBuffer = std::unique_ptr<hb_buffer_t, decltype(&hb_buffer_destroy)>;

bool assign_fallback_fonts(const plainroot_render_text_context *context,
                           const std::vector<FriBidiChar> &logical,
                           std::vector<Run> *runs) {
  if (context == nullptr || context->fonts.empty() || runs == nullptr)
    return false;
  for (auto &run : *runs) {
    if (run.first >= run.end || run.end > logical.size())
      return false;
    const auto font_index = text_detail::fallback_font_for(
        context, logical, run.first, run.end);
    if (font_index >= context->fonts.size() || font_index > UINT32_MAX)
      return false;
    run.font_index = static_cast<std::uint32_t>(font_index);
  }
  return true;
}

Layout shape_item(const plainroot_render_text_context *context,
                  const plainroot_render_text_layout_options_v1 *options,
                  std::size_t item_start, std::size_t item_end,
                  std::uint32_t direction, std::uint32_t script_tag,
                  std::size_t font_index) {
  if (context == nullptr || context->fonts.empty() ||
      font_index >= context->fonts.size() || options == nullptr ||
      item_end <= item_start || item_end > options->utf8_length ||
      item_end - item_start > static_cast<std::size_t>(INT_MAX))
    return {};

  const auto &font_data = context->fonts[font_index];
  auto layout = std::make_unique<plainroot_render_text_layout>();
  layout->font = font_data;
  layout->fonts.push_back(font_data);
  layout->text.assign(options->utf8 + item_start, item_end - item_start);

  HbFont font(hb_font_create(font_data->face), hb_font_destroy);
  HbBuffer buffer(hb_buffer_create(), hb_buffer_destroy);
  if (font.get() == hb_font_get_empty() ||
      !hb_buffer_allocation_successful(buffer.get()))
    return {};
  hb_ot_font_set_funcs(font.get());
  if (!font_data->variations.empty()) {
    std::vector<hb_variation_t> variations;
    try {
      variations.reserve(font_data->variations.size());
      for (const auto &variation : font_data->variations)
        variations.push_back({variation.axis_tag, variation.value});
    } catch (...) {
      return {};
    }
    hb_font_set_variations(font.get(), variations.data(),
                           static_cast<unsigned>(variations.size()));
  }

  const unsigned upem = hb_face_get_upem(font_data->face);
  hb_font_set_scale(font.get(), static_cast<int>(upem), static_cast<int>(upem));
  hb_buffer_set_direction(buffer.get(), direction == PLAINROOT_RENDER_TEXT_RTL
                                            ? HB_DIRECTION_RTL
                                            : HB_DIRECTION_LTR);
  if (script_tag != 0)
    hb_buffer_set_script(buffer.get(), hb_script_from_iso15924_tag(script_tag));
  hb_buffer_set_language(
      buffer.get(),
      hb_language_from_string(
          options->language != nullptr ? options->language : "und", -1));
  hb_buffer_set_cluster_level(buffer.get(),
                              HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES);
  hb_buffer_add_utf8(buffer.get(), options->utf8,
                     static_cast<int>(options->utf8_length),
                     static_cast<unsigned>(item_start),
                     static_cast<int>(item_end - item_start));
  hb_buffer_guess_segment_properties(buffer.get());
  if (!hb_shape_full(font.get(), buffer.get(), nullptr, 0, nullptr) ||
      !hb_buffer_allocation_successful(buffer.get()))
    return {};

  const double scale = static_cast<double>(options->font_size) / upem;
  auto &metrics = layout->metrics;
  metrics.struct_size = sizeof(metrics);
  metrics.font_size = options->font_size;
  hb_font_extents_t extents{};
  hb_font_get_h_extents(font.get(), &extents);
  metrics.ascent = static_cast<float>(extents.ascender * scale);
  metrics.descent =
      static_cast<float>(-static_cast<double>(extents.descender) * scale);
  metrics.line_gap = static_cast<float>(extents.line_gap * scale);

  unsigned count = 0;
  const auto *infos = hb_buffer_get_glyph_infos(buffer.get(), &count);
  const auto *positions = hb_buffer_get_glyph_positions(buffer.get(), nullptr);
  try {
    layout->glyphs.reserve(count);
    layout->glyph_font_indices.reserve(count);
    layout->glyph_directions.reserve(count);
  } catch (...) {
    return {};
  }

  double pen_x = 0.0;
  double pen_y = 0.0;
  double ink_left = 0.0;
  double ink_top = 0.0;
  double ink_right = 0.0;
  double ink_bottom = 0.0;
  bool have_ink = false;
  for (unsigned index = 0; index < count; ++index) {
    if (infos[index].cluster < item_start || infos[index].cluster >= item_end)
      return {};
    plainroot_render_text_glyph_v1 glyph{};
    glyph.struct_size = sizeof(glyph);
    glyph.glyph_id = infos[index].codepoint;
    glyph.cluster =
        infos[index].cluster - static_cast<std::uint32_t>(item_start);
    const double x = pen_x + positions[index].x_offset * scale;
    const double y = pen_y - positions[index].y_offset * scale;
    glyph.x = static_cast<float>(x);
    glyph.y = static_cast<float>(y);
    glyph.advance_x = static_cast<float>(positions[index].x_advance * scale);
    glyph.advance_y = static_cast<float>(
        -static_cast<double>(positions[index].y_advance) * scale);
    layout->glyphs.push_back(glyph);
    // Fragment layouts retain only the selected face in layout->fonts.
    // Glyph font indices are local to that list, not the parent context.
    layout->glyph_font_indices.push_back(0);
    layout->glyph_directions.push_back(direction);

    hb_glyph_extents_t ink{};
    if (hb_font_get_glyph_extents(font.get(), glyph.glyph_id, &ink) &&
        ink.width != 0 && ink.height != 0) {
      const double x0 = x + ink.x_bearing * scale;
      const double y0 = y - ink.y_bearing * scale;
      const double x1 = x0 + ink.width * scale;
      const double y1 = y0 - ink.height * scale;
      const double left = std::min(x0, x1);
      const double right = std::max(x0, x1);
      const double top = std::min(y0, y1);
      const double bottom = std::max(y0, y1);
      if (!have_ink) {
        ink_left = left;
        ink_right = right;
        ink_top = top;
        ink_bottom = bottom;
        have_ink = true;
      } else {
        ink_left = std::min(ink_left, left);
        ink_right = std::max(ink_right, right);
        ink_top = std::min(ink_top, top);
        ink_bottom = std::max(ink_bottom, bottom);
      }
    }
    pen_x += positions[index].x_advance * scale;
    pen_y -= positions[index].y_advance * scale;
  }
  metrics.advance_x = static_cast<float>(std::abs(pen_x));
  metrics.advance_y = static_cast<float>(pen_y);
  metrics.ink_x = static_cast<float>(ink_left);
  metrics.ink_y = static_cast<float>(ink_top);
  metrics.ink_width = static_cast<float>(ink_right - ink_left);
  metrics.ink_height = static_cast<float>(ink_bottom - ink_top);
  return Layout(layout.release());
}
} // namespace detail
} // namespace plainroot::render::prototype
