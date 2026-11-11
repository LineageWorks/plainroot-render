#ifndef PLAINROOT_RENDER_TEXT_BIDI_N0_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_N0_HPP

#include "text_bidi_explicit_window.hpp"

namespace plainroot::render::prototype::detail {

/* Apply UAX #9 N0, then recompute N1/N2 from W1-W7 types for a complete
 * paragraph. The caller bounds the paragraph before retaining its items. */
void resolve_bidi_n0_and_neutral_types(BidiExplicitWindow *paragraph);

}  // namespace plainroot::render::prototype::detail

#endif
