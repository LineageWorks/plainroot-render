#include <lattice/render/text.h>

#include <hb.h>
#include <hb-ot.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace {
struct Font {
  std::vector<char> bytes;
  hb_face_t *face = nullptr;
  uint32_t face_index = 0;
  uint64_t id = 0;
  ~Font() { if (face) hb_face_destroy(face); }
};
std::atomic<uint64_t> next_font_id{1};

/* Validate before handing text to HB, which otherwise replaces invalid UTF-8. */
bool valid_run(const char *text, uint32_t length) {
  if (!text) return length == 0;
  for (uint32_t i = 0; i < length;) {
    const auto first = static_cast<unsigned char>(text[i++]);
    uint32_t cp = first;
    unsigned extra = 0;
    uint32_t minimum = 0;
    if (first >= 0xc2 && first <= 0xdf) {
      cp &= 0x1f; extra = 1; minimum = 0x80;
    } else if (first >= 0xe0 && first <= 0xef) {
      cp &= 0x0f; extra = 2; minimum = 0x800;
    } else if (first >= 0xf0 && first <= 0xf4) {
      cp &= 0x07; extra = 3; minimum = 0x10000;
    } else if (first >= 0x80) return false;
    if (extra > length - i) return false;
    for (unsigned j = 0; j < extra; ++j) {
      const auto byte = static_cast<unsigned char>(text[i++]);
      if ((byte & 0xc0) != 0x80) return false;
      cp = (cp << 6) | (byte & 0x3f);
    }
    if (cp < minimum || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff) ||
        cp < 0x20 || (cp >= 0x7f && cp <= 0x9f) ||
        cp == 0x2028 || cp == 0x2029) return false;
  }
  return true;
}
using HbFont = std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)>;
using HbBuffer = std::unique_ptr<hb_buffer_t, decltype(&hb_buffer_destroy)>;
}  // namespace

struct lattice_render_text_context { std::shared_ptr<const Font> font; };
struct lattice_render_text_layout {
  mutable std::atomic<size_t> references{1};
  std::shared_ptr<const Font> font;
  std::string text;
  std::vector<lattice_render_text_glyph_v1> glyphs;
  lattice_render_text_metrics_v1 metrics{};
};

extern "C" {
lattice_render_text_context *lattice_render_text_context_create_v1(
    const lattice_render_text_context_options_v1 *options) {
  if (!options || options->struct_size != sizeof(*options) ||
      !options->font_data || !options->font_data_size ||
      options->font_data_size > std::numeric_limits<unsigned>::max()) return nullptr;
  try {
    auto font = std::make_shared<Font>();
    const auto *begin = static_cast<const char *>(options->font_data);
    font->bytes.assign(begin, begin + options->font_data_size);
    auto *blob = hb_blob_create_or_fail(font->bytes.data(),
        static_cast<unsigned>(font->bytes.size()), HB_MEMORY_MODE_READONLY,
        nullptr, nullptr);
    if (!blob) return nullptr;
    if (options->face_index >= hb_face_count(blob)) {
      hb_blob_destroy(blob);
      return nullptr;
    }
    font->face = hb_face_create(blob, options->face_index);
    hb_blob_destroy(blob);
    if (!hb_face_get_glyph_count(font->face) || !hb_face_get_upem(font->face))
      return nullptr;
    hb_face_make_immutable(font->face);
    font->face_index = options->face_index;
    // Refuse identities after exhaustion instead of reusing a previous ID.
    auto id = next_font_id.load(std::memory_order_relaxed);
    do {
      if (id == std::numeric_limits<uint64_t>::max()) return nullptr;
    } while (!next_font_id.compare_exchange_weak(id, id + 1,
                                                std::memory_order_relaxed));
    font->id = id;
    return new lattice_render_text_context{std::move(font)};
  } catch (...) { return nullptr; }
}

void lattice_render_text_context_destroy(lattice_render_text_context *context) {
  delete context;
}

lattice_render_text_layout *lattice_render_text_layout_create_v1(
    const lattice_render_text_context *context,
    const lattice_render_text_layout_options_v1 *options) {
  if (!context || !options || options->struct_size != sizeof(*options) ||
      options->utf8_length > static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
      !std::isfinite(options->font_size) || options->font_size <= 0 ||
      options->font_size > 4096 ||
      (options->direction != LATTICE_RENDER_TEXT_LTR &&
       options->direction != LATTICE_RENDER_TEXT_RTL) ||
      !valid_run(options->utf8, options->utf8_length)) return nullptr;
  try {
    auto layout = std::make_unique<lattice_render_text_layout>();
    layout->font = context->font;
    if (options->utf8_length) layout->text.assign(options->utf8, options->utf8_length);
    HbFont font(hb_font_create(layout->font->face), hb_font_destroy);
    HbBuffer buffer(hb_buffer_create(), hb_buffer_destroy);
    if (font.get() == hb_font_get_empty() || !hb_buffer_allocation_successful(buffer.get()))
      return nullptr;
    hb_ot_font_set_funcs(font.get());
    const auto upem = hb_face_get_upem(layout->font->face);
    hb_font_set_scale(font.get(), static_cast<int>(upem), static_cast<int>(upem));
    hb_buffer_set_direction(buffer.get(), options->direction == LATTICE_RENDER_TEXT_LTR
        ? HB_DIRECTION_LTR : HB_DIRECTION_RTL);
    if (options->script_tag)
      hb_buffer_set_script(buffer.get(), hb_script_from_iso15924_tag(options->script_tag));
    // Explicit default avoids the process locale becoming a hidden input.
    hb_buffer_set_language(buffer.get(), hb_language_from_string(
        options->language ? options->language : "und", -1));
    hb_buffer_set_cluster_level(buffer.get(), HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES);
    hb_buffer_add_utf8(buffer.get(), layout->text.data(),
        static_cast<int>(layout->text.size()), 0, static_cast<int>(layout->text.size()));
    hb_buffer_guess_segment_properties(buffer.get());
    if (!hb_shape_full(font.get(), buffer.get(), nullptr, 0, nullptr) ||
        !hb_buffer_allocation_successful(buffer.get())) return nullptr;
    const double scale = static_cast<double>(options->font_size) / upem;
    auto &metrics = layout->metrics;
    metrics.struct_size = sizeof(metrics);
    metrics.font_size = options->font_size;
    hb_font_extents_t extents{};
    hb_font_get_h_extents(font.get(), &extents);
    metrics.ascent = static_cast<float>(extents.ascender * scale);
    metrics.descent = static_cast<float>(-static_cast<double>(extents.descender) * scale);
    metrics.line_gap = static_cast<float>(extents.line_gap * scale);
    unsigned count = 0;
    const auto *infos = hb_buffer_get_glyph_infos(buffer.get(), &count);
    const auto *positions = hb_buffer_get_glyph_positions(buffer.get(), nullptr);
    layout->glyphs.reserve(count);
    double pen_x = 0, pen_y = 0;
    double ink_left = 0, ink_top = 0, ink_right = 0, ink_bottom = 0;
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
      glyph.advance_y = static_cast<float>(-static_cast<double>(positions[i].y_advance) * scale);
      layout->glyphs.push_back(glyph);
      hb_glyph_extents_t ink{};
      if (hb_font_get_glyph_extents(font.get(), glyph.glyph_id, &ink) &&
          ink.width != 0 && ink.height != 0) {
        const double x0 = x + ink.x_bearing * scale;
        const double y0 = y - ink.y_bearing * scale;
        const double x1 = x0 + ink.width * scale;
        const double y1 = y0 - ink.height * scale;
        const auto left = std::min(x0, x1), right = std::max(x0, x1);
        const auto top = std::min(y0, y1), bottom = std::max(y0, y1);
        if (!have_ink) {
          ink_left = left; ink_right = right; ink_top = top; ink_bottom = bottom;
          have_ink = true;
        } else {
          ink_left = std::min(ink_left, left); ink_right = std::max(ink_right, right);
          ink_top = std::min(ink_top, top); ink_bottom = std::max(ink_bottom, bottom);
        }
      }
      pen_x += positions[i].x_advance * scale;
      pen_y -= positions[i].y_advance * scale;
    }
    metrics.advance_x = static_cast<float>(pen_x);
    metrics.advance_y = static_cast<float>(pen_y);
    metrics.ink_x = static_cast<float>(ink_left);
    metrics.ink_y = static_cast<float>(ink_top);
    metrics.ink_width = static_cast<float>(ink_right - ink_left);
    metrics.ink_height = static_cast<float>(ink_bottom - ink_top);
    return layout.release();
  } catch (...) { return nullptr; }
}

lattice_render_text_layout *lattice_render_text_layout_retain(
    const lattice_render_text_layout *layout) {
  if (layout) layout->references.fetch_add(1, std::memory_order_relaxed);
  return const_cast<lattice_render_text_layout *>(layout);
}
void lattice_render_text_layout_destroy(lattice_render_text_layout *layout) {
  if (layout && layout->references.fetch_sub(1, std::memory_order_acq_rel) == 1)
    delete layout;
}
int lattice_render_text_layout_metrics_v1(const lattice_render_text_layout *layout,
    lattice_render_text_metrics_v1 *metrics) {
  if (!layout || !metrics || metrics->struct_size != sizeof(*metrics)) return 0;
  *metrics = layout->metrics;
  return 1;
}
size_t lattice_render_text_layout_glyph_count(const lattice_render_text_layout *layout) {
  return layout ? layout->glyphs.size() : 0;
}
int lattice_render_text_layout_glyph_v1(const lattice_render_text_layout *layout,
    size_t index, lattice_render_text_glyph_v1 *glyph) {
  if (!layout || !glyph || glyph->struct_size != sizeof(*glyph) ||
      index >= layout->glyphs.size()) return 0;
  *glyph = layout->glyphs[index];
  return 1;
}
int lattice_render_text_layout_font_v1(const lattice_render_text_layout *layout,
    lattice_render_text_font_v1 *font) {
  if (!layout || !font || font->struct_size != sizeof(*font)) return 0;
  *font = {sizeof(*font), layout->font->id, layout->font->bytes.data(),
           layout->font->bytes.size(), layout->font->face_index};
  return 1;
}
const char *lattice_render_text_layout_utf8(const lattice_render_text_layout *layout,
    uint32_t *length) {
  if (length) *length = layout ? static_cast<uint32_t>(layout->text.size()) : 0;
  return layout ? layout->text.c_str() : nullptr;
}
}  // extern "C"
