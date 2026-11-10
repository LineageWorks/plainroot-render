#pragma once

#include "text_window_prototype.hpp"

#include <fribidi.h>
#include <hb.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace plainroot::render::prototype::detail {

struct Codepoint final {
  std::uint32_t byte_start = 0;
};

struct Run final {
  std::uint32_t first = 0;
  std::uint32_t end = 0;
  std::uint32_t byte_start = 0;
  std::uint32_t byte_end = 0;
  std::uint32_t visual_first = 0;
  std::uint32_t direction = PLAINROOT_RENDER_TEXT_LTR;
  std::uint32_t script_tag = 0;
  std::uint32_t font_index = 0;
};

static_assert(sizeof(Run) == 8 * sizeof(std::uint32_t));

bool decode_utf8(const char *text, std::size_t length,
                 std::size_t codepoint_count,
                 std::vector<Codepoint> *codepoints,
                 std::vector<FriBidiChar> *logical);
bool count_utf8_codepoints(const char *text, std::size_t length,
                           std::size_t *codepoint_count,
                           std::size_t *utf16_unit_count = nullptr);
bool append_script_runs(const std::vector<Codepoint> &codepoints,
                        const std::vector<FriBidiChar> &logical,
                        const std::vector<FriBidiStrIndex> &logical_to_visual,
                        const std::vector<FriBidiLevel> &levels,
                        std::size_t source_byte_length,
                        std::uint32_t fallback_script, std::vector<Run> *runs,
                        std::vector<std::uint32_t> *script_scratch,
                        std::size_t maximum_run_bytes,
                        std::size_t *required_run_bytes);
bool assign_fallback_fonts(const plainroot_render_text_context *context,
                           const std::vector<FriBidiChar> &logical,
                           std::vector<Run> *runs);
Layout shape_item(const plainroot_render_text_context *context,
                  const plainroot_render_text_layout_options_v1 *options,
                  std::size_t item_start, std::size_t item_end,
                  std::uint32_t direction, std::uint32_t script_tag,
                  std::size_t font_index = 0);

} // namespace plainroot::render::prototype::detail
