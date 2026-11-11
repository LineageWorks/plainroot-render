#ifndef PLAINROOT_RENDER_TEXT_BIDI_NEUTRAL_STATE_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_NEUTRAL_STATE_HPP

#include "text_bidi_weak_state.hpp"

namespace plainroot::render::prototype::detail {

/* Feed a W1-W7-resolved type into the N1/N2 neutral-sequence pass. */
void accept_bidi_neutral_input(std::uint32_t source_byte_start,
                               std::uint32_t source_byte_end,
                               std::int8_t resolved_type, std::uint8_t level,
                               BidiWeakPassState *state,
                               BidiWeakStepResult *result);

void finish_bidi_neutral_sequence(BidiWeakPassState *state,
                                  std::int8_t next_strong,
                                  BidiWeakStepResult *result);

}  // namespace plainroot::render::prototype::detail

#endif
