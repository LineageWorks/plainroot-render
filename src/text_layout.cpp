#include <lattice/render/text.h>

#include "text_internal.hpp"

#include <hb-ot.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

namespace {

using HbFont = std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)>;
using HbBuffer = std::unique_ptr<hb_buffer_t, decltype(&hb_buffer_destroy)>;

/* Validate before handing text to HB, which otherwise replaces invalid UTF-8. */
bool valid_run(const char* text, uint32_t length) {
  if (!text) return length == 0;
  for (uint32_t i = 0; i < length;) {
    const auto first = static_cast<unsigned char>(text[i++]);
    uint32_t codepoint = first;
    unsigned extra = 0;
    uint32_t minimum = 0;
    if (first >= 0xc2 && first <= 0xdf) {
      codepoint &= 0x1f;
      extra = 1;
      minimum = 0x80;
    } else if (first >= 0xe0 && first <= 0xef) {
      codepoint &= 0x0f;
      extra = 2;
      minimum = 0x800;
    } else if (first >= 0xf0 && first <= 0xf4) {
      codepoint &= 0x07;
      extra = 3;
      minimum = 0x10000;
    } else if (first >= 0x80) {
      return false;
    }
    if (extra > length - i) return false;
    for (unsigned j = 0; j < extra; ++j) {
      const auto byte = static_cast<unsigned char>(text[i++]);
      if ((byte & 0xc0) != 0x80) return false;
      codepoint = (codepoint << 6) | (byte & 0x3f);
    }
    if (codepoint < minimum || codepoint > 0x10ffff ||
        (codepoint >= 0xd800 && codepoint <= 0xdfff) || codepoint < 0x20 ||
        (codepoint >= 0x7f && codepoint <= 0x9f) || codepoint == 0x2028 ||
        codepoint == 0x2029)
      return false;
  }
  return true;
}

}  // namespace

extern "C" {

lattice_render_text_layout* lattice_render_text_layout_create_v1(
    const lattice_render_text_context* context,
    const lattice_render_text_layout_options_v1* options) {
  if (context == nullptr || options == nullptr ||
      options->struct_size != sizeof(*options) ||
      options->utf8_length >
          static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
      !std::isfinite(options->font_size) || options->font_size <= 0.0F ||
      options->font_size > 4096.0F ||
      (options->direction != LATTICE_RENDER_TEXT_LTR &&
       options->direction != LATTICE_RENDER_TEXT_RTL) ||
      !valid_run(options->utf8, options->utf8_length))
    return nullptr;

  try {
    auto layout = std::make_unique<lattice_render_text_layout>();
    layout->font = context->font;
    if (options->utf8_length != 0)
      layout->text.assign(options->utf8, options->utf8_length);

    HbFont font(hb_font_create(layout->font->face), hb_font_destroy);
    HbBuffer buffer(hb_buffer_create(), hb_buffer_destroy);
    if (font.get() == hb_font_get_empty() ||
        !hb_buffer_allocation_successful(buffer.get()))
      return nullptr;
    hb_ot_font_set_funcs(font.get());
    if (!layout->font->variations.empty()) {
      std::vector<hb_variation_t> variations;
      variations.reserve(layout->font->variations.size());
      for (const auto& variation : layout->font->variations)
        variations.push_back({variation.axis_tag, variation.value});
      hb_font_set_variations(font.get(), variations.data(),
                             static_cast<unsigned>(variations.size()));
    }

    const auto upem = hb_face_get_upem(layout->font->face);
    hb_font_set_scale(font.get(), static_cast<int>(upem),
                      static_cast<int>(upem));
    hb_buffer_set_direction(
        buffer.get(), options->direction == LATTICE_RENDER_TEXT_LTR
                          ? HB_DIRECTION_LTR
                          : HB_DIRECTION_RTL);
    if (options->script_tag != 0)
      hb_buffer_set_script(
          buffer.get(), hb_script_from_iso15924_tag(options->script_tag));
    // Explicit default avoids the process locale becoming a hidden input.
    hb_buffer_set_language(
        buffer.get(), hb_language_from_string(
                          options->language != nullptr ? options->language
                                                       : "und",
                          -1));
    hb_buffer_set_cluster_level(buffer.get(),
                                HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES);
    hb_buffer_add_utf8(buffer.get(), layout->text.data(),
                       static_cast<int>(layout->text.size()), 0,
                       static_cast<int>(layout->text.size()));
    hb_buffer_guess_segment_properties(buffer.get());
    if (!hb_shape_full(font.get(), buffer.get(), nullptr, 0, nullptr) ||
        !hb_buffer_allocation_successful(buffer.get()))
      return nullptr;

    const double scale = static_cast<double>(options->font_size) / upem;
    auto& metrics = layout->metrics;
    metrics.struct_size = sizeof(metrics);
    metrics.font_size = options->font_size;
    hb_font_extents_t extents{};
    hb_font_get_h_extents(font.get(), &extents);
    metrics.ascent = static_cast<float>(extents.ascender * scale);
    metrics.descent = static_cast<float>(-static_cast<double>(extents.descender) * scale);
    metrics.line_gap = static_cast<float>(extents.line_gap * scale);

    unsigned count = 0;
    const auto* infos = hb_buffer_get_glyph_infos(buffer.get(), &count);
    const auto* positions = hb_buffer_get_glyph_positions(buffer.get(), nullptr);
    layout->glyphs.reserve(count);
    double pen_x = 0.0;
    double pen_y = 0.0;
    double ink_left = 0.0;
    double ink_top = 0.0;
    double ink_right = 0.0;
    double ink_bottom = 0.0;
    bool have_ink = false;
    for (unsigned i = 0; i < count; ++i) {
      lattice_render_text_glyph_v1 glyph{};
      glyph.struct_size = sizeof(glyph);
      glyph.glyph_id = infos[i].codepoint;
      glyph.cluster = infos[i].cluster;
      const double x = pen_x + positions[i].x_offset * scale;
      const double y = pen_y - positions[i].y_offset * scale;
      glyph.x = static_cast<float>(x);
      glyph.y = static_cast<float>(y);
      glyph.advance_x = static_cast<float>(positions[i].x_advance * scale);
      glyph.advance_y = static_cast<float>(
          -static_cast<double>(positions[i].y_advance) * scale);
      layout->glyphs.push_back(glyph);

      hb_glyph_extents_t ink{};
      if (hb_font_get_glyph_extents(font.get(), glyph.glyph_id, &ink) &&
          ink.width != 0 && ink.height != 0) {
        const double x0 = x + ink.x_bearing * scale;
        const double y0 = y - ink.y_bearing * scale;
        const double x1 = x0 + ink.width * scale;
        const double y1 = y0 - ink.height * scale;
        const auto left = std::min(x0, x1);
        const auto right = std::max(x0, x1);
        const auto top = std::min(y0, y1);
        const auto bottom = std::max(y0, y1);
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
      pen_x += positions[i].x_advance * scale;
      pen_y -= positions[i].y_advance * scale;
    }
    // Keep layout metrics in physical-width coordinates for both directions.
    // Glyph positions and advances retain HarfBuzz's RTL direction; consumers
    // use this non-negative width for sizing and anchoring the text run.
    metrics.advance_x = static_cast<float>(std::abs(pen_x));
    metrics.advance_y = static_cast<float>(pen_y);
    metrics.ink_x = static_cast<float>(ink_left);
    metrics.ink_y = static_cast<float>(ink_top);
    metrics.ink_width = static_cast<float>(ink_right - ink_left);
    metrics.ink_height = static_cast<float>(ink_bottom - ink_top);
    return layout.release();
  } catch (...) {
    return nullptr;
  }
}

lattice_render_text_layout* lattice_render_text_layout_retain(
    const lattice_render_text_layout* layout) {
  if (layout != nullptr)
    layout->references.fetch_add(1, std::memory_order_relaxed);
  return const_cast<lattice_render_text_layout*>(layout);
}

void lattice_render_text_layout_destroy(lattice_render_text_layout* layout) {
  if (layout != nullptr &&
      layout->references.fetch_sub(1, std::memory_order_acq_rel) == 1)
    delete layout;
}

int lattice_render_text_layout_metrics_v1(
    const lattice_render_text_layout* layout,
    lattice_render_text_metrics_v1* metrics) {
  if (layout == nullptr || metrics == nullptr ||
      metrics->struct_size != sizeof(*metrics))
    return 0;
  *metrics = layout->metrics;
  return 1;
}

size_t lattice_render_text_layout_glyph_count(
    const lattice_render_text_layout* layout) {
  return layout != nullptr ? layout->glyphs.size() : 0;
}

int lattice_render_text_layout_glyph_v1(
    const lattice_render_text_layout* layout, size_t index,
    lattice_render_text_glyph_v1* glyph) {
  if (layout == nullptr || glyph == nullptr ||
      glyph->struct_size != sizeof(*glyph) || index >= layout->glyphs.size())
    return 0;
  *glyph = layout->glyphs[index];
  return 1;
}

int lattice_render_text_layout_font_v1(
    const lattice_render_text_layout* layout,
    lattice_render_text_font_v1* font) {
  if (layout == nullptr || font == nullptr || font->struct_size != sizeof(*font))
    return 0;
  *font = {sizeof(*font), layout->font->id, layout->font->bytes.data(),
           layout->font->bytes.size(), layout->font->face_index};
  return 1;
}

int lattice_render_text_layout_font_v2(
    const lattice_render_text_layout* layout,
    lattice_render_text_font_v2* font) {
  if (layout == nullptr || font == nullptr || font->struct_size != sizeof(*font))
    return 0;
  *font = {sizeof(*font), layout->font->id, layout->font->bytes.data(),
           layout->font->bytes.size(), layout->font->face_index,
           layout->font->variations.data(), layout->font->variations.size()};
  return 1;
}

const char* lattice_render_text_layout_utf8(
    const lattice_render_text_layout* layout, uint32_t* length) {
  if (length != nullptr)
    *length = layout != nullptr ? static_cast<uint32_t>(layout->text.size()) : 0;
  return layout != nullptr ? layout->text.c_str() : nullptr;
}

}  // extern "C"
