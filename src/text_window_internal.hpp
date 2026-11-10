#pragma once

#include "text_window_prototype.hpp"

#include <fribidi.h>
#include <hb.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace plainroot::render::prototype::detail {

struct Codepoint final {
  FriBidiChar value = 0;
  std::size_t byte_start = 0;
  std::size_t byte_length = 0;
};

struct Run final {
  std::size_t first = 0;
  std::size_t end = 0;
  std::size_t byte_start = 0;
  std::size_t byte_end = 0;
  FriBidiStrIndex visual_first = 0;
  std::uint32_t direction = PLAINROOT_RENDER_TEXT_LTR;
  std::uint32_t script_tag = 0;
  std::size_t font_index = 0;
};

bool decode_utf8(const char *text, std::size_t length,
                 std::vector<Codepoint> *codepoints,
                 std::vector<FriBidiChar> *logical);
bool append_script_runs(const std::vector<Codepoint> &codepoints,
                        const std::vector<FriBidiStrIndex> &logical_to_visual,
                        const std::vector<FriBidiLevel> &levels,
                        std::uint32_t fallback_script, std::vector<Run> *runs,
                        std::vector<std::uint32_t> *script_scratch);
bool assign_fallback_fonts(const plainroot_render_text_context *context,
                           const std::vector<FriBidiChar> &logical,
                           std::vector<Run> *runs);
Layout shape_item(const plainroot_render_text_context *context,
                  const plainroot_render_text_layout_options_v1 *options,
                  std::size_t item_start, std::size_t item_end,
                  std::uint32_t direction, std::uint32_t script_tag,
                  std::size_t font_index = 0);

} // namespace plainroot::render::prototype::detail
