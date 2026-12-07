#pragma once

#include <plainroot/render/text.h>

#include <hb.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct plainroot_render_text_caret_stop_data {
  uint32_t utf8_offset = 0;
  uint32_t affinity = PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
  float x = 0.0F;
};

struct plainroot_render_text_font_data {
  std::shared_ptr<const std::vector<char>> bytes;
  std::vector<plainroot_render_text_variation_v1> variations;
  hb_face_t* face = nullptr;
  hb_font_t* shaping_font = nullptr;
  uint32_t face_index = 0;
  uint64_t id = 0;

  ~plainroot_render_text_font_data() {
    if (shaping_font != nullptr) hb_font_destroy(shaping_font);
    if (face != nullptr) hb_face_destroy(face);
  }
};

struct plainroot_render_text_context {
  std::vector<std::shared_ptr<const plainroot_render_text_font_data>> fonts;
};

std::shared_ptr<const plainroot_render_text_font_data>
plainroot_render_text_font_with_weight(
    const std::shared_ptr<const plainroot_render_text_font_data>& font,
    float weight);

plainroot_render_text_layout *
plainroot_render_text_layout_create_shaped_context_internal(
    const std::shared_ptr<const plainroot_render_text_font_data> &font,
    const plainroot_render_text_layout_options_v2 *options,
    const char *context_utf8, uint32_t context_utf8_length,
    uint32_t item_offset);

plainroot_render_text_layout *
plainroot_render_text_layout_create_uniform_bidi_context_internal(
    const std::shared_ptr<const plainroot_render_text_font_data> &font,
    const plainroot_render_text_layout_options_v2 *options,
    const char *context_utf8, uint32_t context_utf8_length,
    uint32_t item_offset, uint32_t paragraph_direction);

struct plainroot_render_text_layout {
  mutable std::atomic<size_t> references{1};
  std::shared_ptr<const plainroot_render_text_font_data> font;
  std::vector<std::shared_ptr<const plainroot_render_text_font_data>> fonts;
  std::string text;
  std::vector<plainroot_render_text_glyph_v1> glyphs;
  std::vector<size_t> glyph_font_indices;
  std::vector<uint32_t> glyph_directions;
  /* Preserve the alternate affinity where a clipped item meets an opposite-
   * direction neighbor in its complete paragraph context. */
  bool has_preceding_bidi_boundary = false;
  bool has_following_bidi_boundary = false;
  plainroot_render_text_metrics_v1 metrics{};
  mutable std::once_flag caret_map_once;
  mutable bool caret_map_ready = false;
  mutable std::vector<plainroot_render_text_caret_stop_data> caret_stops;
  plainroot_render_text_layout* glyph_source = nullptr;
  size_t first_glyph = 0;
  size_t glyph_view_count = 0;

  ~plainroot_render_text_layout() {
    plainroot_render_text_layout_destroy(glyph_source);
  }
};

inline const plainroot_render_text_layout* text_layout_source(
    const plainroot_render_text_layout* layout) {
  return layout && layout->glyph_source ? layout->glyph_source : layout;
}

struct plainroot_render_text_paragraph_layout {
  struct Fragment {
    size_t run_index = 0;
    size_t source_offset = 0;
    size_t source_length = 0;
    size_t line_index = 0;
    float x = 0.0F;
    float baseline = 0.0F;
    plainroot_render_text_layout* layout = nullptr;
    float object_width = 0.0F;
    float object_height = 0.0F;
  };
  struct Line {
    float width = 0.0F;
    float height = 0.0F;
    float baseline = 0.0F;
    uint32_t direction = PLAINROOT_RENDER_TEXT_LTR;
  };

  std::vector<Fragment> fragments;
  std::vector<Line> lines;
  float width = 0.0F;
  float height = 0.0F;

  ~plainroot_render_text_paragraph_layout() {
    for (auto& fragment : fragments)
      plainroot_render_text_layout_destroy(fragment.layout);
  }
};

bool plainroot_render_text_ensure_caret_map(
    const plainroot_render_text_layout *layout) noexcept;
