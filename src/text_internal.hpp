#pragma once

#include <plainroot/render/text.h>

#include <hb.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

struct plainroot_render_text_font_data {
  std::vector<char> bytes;
  std::vector<plainroot_render_text_variation_v1> variations;
  hb_face_t* face = nullptr;
  uint32_t face_index = 0;
  uint64_t id = 0;

  ~plainroot_render_text_font_data() {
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

struct plainroot_render_text_layout {
  mutable std::atomic<size_t> references{1};
  std::shared_ptr<const plainroot_render_text_font_data> font;
  std::vector<std::shared_ptr<const plainroot_render_text_font_data>> fonts;
  std::string text;
  std::vector<plainroot_render_text_glyph_v1> glyphs;
  std::vector<size_t> glyph_font_indices;
  plainroot_render_text_metrics_v1 metrics{};
};

struct plainroot_render_text_paragraph_layout {
  struct Fragment {
    size_t run_index = 0;
    size_t source_offset = 0;
    size_t source_length = 0;
    size_t line_index = 0;
    float x = 0.0F;
    float baseline = 0.0F;
    plainroot_render_text_layout* layout = nullptr;
  };
  struct Line {
    float width = 0.0F;
    float height = 0.0F;
    float baseline = 0.0F;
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
