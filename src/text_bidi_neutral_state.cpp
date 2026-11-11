#include "text_bidi_neutral_state.hpp"

#include <unicode/uchar.h>

namespace plainroot::render::prototype::detail {
namespace {

bool is_neutral_type(std::int8_t type) {
  return type == U_OTHER_NEUTRAL || type == U_WHITE_SPACE_NEUTRAL ||
         type == U_SEGMENT_SEPARATOR || type == U_BLOCK_SEPARATOR;
}

bool neutral_strong_direction(std::int8_t type, std::int8_t *direction) {
  if (direction == nullptr) return false;
  if (type == U_LEFT_TO_RIGHT || type == U_RIGHT_TO_LEFT) {
    *direction = type;
    return true;
  }
  if (type == U_EUROPEAN_NUMBER || type == U_ARABIC_NUMBER) {
    *direction = static_cast<std::int8_t>(U_RIGHT_TO_LEFT);
    return true;
  }
  return false;
}

void append_patch(BidiWeakStepResult *result, std::uint32_t start,
                  std::uint32_t end, std::int8_t type) {
  if (result == nullptr || result->patch_count >= result->patches.size()) return;
  result->patches[result->patch_count++] = {start, end, type};
}

std::int8_t resolve_neutral_direction(const BidiWeakPassState &state,
                                      std::int8_t next_strong) {
  if (state.pending_neutral_resolution_known)
    return state.pending_neutral_resolved_type;
  if (state.pending_neutral_previous_strong == next_strong)
    return next_strong;
  return static_cast<std::int8_t>((state.pending_neutral_level & 1U) == 0
                                      ? U_LEFT_TO_RIGHT
                                      : U_RIGHT_TO_LEFT);
}

}  // namespace

void finish_bidi_neutral_sequence(BidiWeakPassState *state,
                                  std::int8_t next_strong,
                                  BidiWeakStepResult *result) {
  if (state == nullptr || !state->pending_neutral_run) return;
  const auto resolved = resolve_neutral_direction(*state, next_strong);
  if (result != nullptr) {
    result->neutral_run_resolved = true;
    result->neutral_run_start_byte_offset =
        state->pending_neutral_start_byte_offset;
    result->neutral_run_byte_end = state->pending_neutral_byte_end;
    result->neutral_run_resolved_type = resolved;
  }
  append_patch(result, state->pending_neutral_start_byte_offset,
               state->pending_neutral_byte_end, resolved);
  state->previous_n_strong_type = next_strong;
  state->pending_neutral_run = false;
  state->pending_neutral_resolution_known = false;
}

void accept_bidi_neutral_input(std::uint32_t source_byte_start,
                               std::uint32_t source_byte_end,
                               std::int8_t resolved_type, std::uint8_t level,
                               BidiWeakPassState *state,
                               BidiWeakStepResult *result) {
  if (state == nullptr) return;
  std::int8_t strong = 0;
  if (neutral_strong_direction(resolved_type, &strong)) {
    finish_bidi_neutral_sequence(state, strong, result);
    append_patch(result, source_byte_start, source_byte_end, resolved_type);
    state->previous_n_strong_type = strong;
    return;
  }
  if (!is_neutral_type(resolved_type)) {
    append_patch(result, source_byte_start, source_byte_end, resolved_type);
    return;
  }
  if (!state->pending_neutral_run) {
    state->pending_neutral_run = true;
    state->pending_neutral_start_byte_offset = source_byte_start;
    state->pending_neutral_byte_end = source_byte_end;
    state->pending_neutral_level = level;
    state->pending_neutral_previous_strong = state->previous_n_strong_type;
  } else if (!state->pending_neutral_resolution_known) {
    state->pending_neutral_byte_end = source_byte_end;
  }
  if (state->pending_neutral_resolution_known)
    append_patch(result, source_byte_start, source_byte_end,
                 state->pending_neutral_resolved_type);
}

}  // namespace plainroot::render::prototype::detail
