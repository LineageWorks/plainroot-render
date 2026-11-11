#ifndef PLAINROOT_RENDER_TEXT_BIDI_WEAK_WINDOW_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_WEAK_WINDOW_HPP

#include "text_bidi_explicit_window.hpp"

namespace plainroot::render::prototype {

/* Apply UAX #9 W1-W7 to one bounded output window. The paragraph is rescanned
 * from its start to keep memory proportional to the requested window. Isolates
 * are rejected until weak resolution follows isolating run sequences. */
BidiExplicitWindowStatus resolve_bidi_weak_types_window(
    std::string_view paragraph_utf8, std::uint32_t paragraph_direction,
    std::size_t window_byte_offset, std::size_t window_byte_length,
    BidiExplicitWindow *result) noexcept;

}  // namespace plainroot::render::prototype

#endif
