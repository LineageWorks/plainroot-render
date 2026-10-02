#pragma once

#include <lattice/render/text.h>

#include <hb.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

struct lattice_render_text_font_data {
  std::vector<char> bytes;
  std::vector<lattice_render_text_variation_v1> variations;
  hb_face_t* face = nullptr;
  uint32_t face_index = 0;
  uint64_t id = 0;

  ~lattice_render_text_font_data() {
    if (face != nullptr) hb_face_destroy(face);
  }
};

struct lattice_render_text_context {
  std::shared_ptr<const lattice_render_text_font_data> font;
};

struct lattice_render_text_layout {
  mutable std::atomic<size_t> references{1};
  std::shared_ptr<const lattice_render_text_font_data> font;
  std::string text;
  std::vector<lattice_render_text_glyph_v1> glyphs;
  lattice_render_text_metrics_v1 metrics{};
};
