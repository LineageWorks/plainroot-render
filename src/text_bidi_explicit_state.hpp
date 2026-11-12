#ifndef PLAINROOT_RENDER_TEXT_BIDI_EXPLICIT_STATE_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_EXPLICIT_STATE_HPP

#include "text_bidi_explicit_window.hpp"

#include <unicode/uchar.h>

namespace plainroot::render::prototype::detail {

struct ExplicitCodepointResult final {
  std::uint8_t level = 0;
  std::int8_t original_type = 0;
  std::int8_t effective_type = 0;
  bool removed_from_implicit = false;
};

bool next_codepoint(std::string_view text, std::size_t *offset,
                    UChar32 *codepoint);
bool is_utf8_boundary(std::string_view text, std::size_t offset);
BidiExplicitWindowStatus find_paragraph_level(std::string_view text,
                                              std::uint32_t *level,
                                              std::uint64_t *scanned);
BidiExplicitWindowStatus process_explicit_codepoint(
    UChar32 codepoint, BidiExplicitState *state,
    ExplicitCodepointResult *result);
BidiExplicitWindowStatus process_explicit_codepoint(
    UCharDirection original_type, BidiExplicitState *state,
    ExplicitCodepointResult *result);

}  // namespace plainroot::render::prototype::detail

#endif
