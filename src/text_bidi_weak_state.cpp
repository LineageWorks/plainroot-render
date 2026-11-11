#include "text_bidi_weak_state.hpp"

#include <unicode/uchar.h>

namespace plainroot::render::prototype::detail {
namespace {

bool is_isolate_type(UCharDirection type) {
  return type == U_LEFT_TO_RIGHT_ISOLATE || type == U_RIGHT_TO_LEFT_ISOLATE ||
         type == U_FIRST_STRONG_ISOLATE || type == U_POP_DIRECTIONAL_ISOLATE;
}

void append_patch(BidiWeakStepResult *result, std::uint32_t start,
                  std::uint32_t end, std::int8_t type) {
  if (result == nullptr || result->patch_count >= result->patches.size()) return;
  result->patches[result->patch_count++] = {start, end, type};
}

std::int8_t resolve_weak_separator(std::int8_t separator,
                                   std::int8_t previous,
                                   std::int8_t next) {
  if (separator == U_EUROPEAN_NUMBER_SEPARATOR &&
      previous == U_EUROPEAN_NUMBER && next == U_EUROPEAN_NUMBER)
    return static_cast<std::int8_t>(U_EUROPEAN_NUMBER);
  if (separator != U_COMMON_NUMBER_SEPARATOR)
    return static_cast<std::int8_t>(U_OTHER_NEUTRAL);
  if (previous == U_EUROPEAN_NUMBER && next == U_EUROPEAN_NUMBER)
    return static_cast<std::int8_t>(U_EUROPEAN_NUMBER);
  if (previous == U_ARABIC_NUMBER && next == U_ARABIC_NUMBER)
    return static_cast<std::int8_t>(U_ARABIC_NUMBER);
  return static_cast<std::int8_t>(U_OTHER_NEUTRAL);
}

std::int8_t apply_w7(std::int8_t type, bool preceded_by_l) {
  if (type == U_EUROPEAN_NUMBER && preceded_by_l)
    return static_cast<std::int8_t>(U_LEFT_TO_RIGHT);
  return type;
}

}  // namespace

BidiWeakPassState initial_bidi_weak_state(std::uint8_t paragraph_level) {
  BidiWeakPassState state{};
  state.explicit_state.stack[0].level = paragraph_level;
  const auto sos = static_cast<std::int8_t>(
      paragraph_level == 0 ? U_LEFT_TO_RIGHT : U_RIGHT_TO_LEFT);
  state.previous_w1 = sos;
  state.previous_w2_strong = sos;
  state.previous_w7_strong = sos;
  state.previous_w4_input_type = sos;
  state.previous_resolved_type = sos;
  return state;
}

BidiExplicitWindowStatus process_bidi_weak_codepoint(
    UChar32 codepoint, std::uint32_t source_byte_offset,
    std::uint32_t source_byte_end, BidiWeakPassState *state,
    BidiWeakStepResult *result) {
  if (state == nullptr || result == nullptr ||
      source_byte_end <= source_byte_offset)
    return BidiExplicitWindowStatus::invalid_request;
  *result = BidiWeakStepResult{};

  const auto original_type = u_charDirection(codepoint);
  if (is_isolate_type(original_type))
    return BidiExplicitWindowStatus::unsupported_isolates;

  const auto explicit_status = process_explicit_codepoint(
      codepoint, &state->explicit_state, &result->explicit_result);
  if (explicit_status != BidiExplicitWindowStatus::ok) return explicit_status;
  if (result->explicit_result.removed_from_implicit) return explicit_status;

  std::int8_t type = result->explicit_result.effective_type;
  if (type == U_DIR_NON_SPACING_MARK) type = state->previous_w1;
  state->previous_w1 = type;

  if (type == U_EUROPEAN_NUMBER &&
      state->previous_w2_strong == U_RIGHT_TO_LEFT_ARABIC)
    type = static_cast<std::int8_t>(U_ARABIC_NUMBER);
  if (type == U_LEFT_TO_RIGHT || type == U_RIGHT_TO_LEFT ||
      type == U_RIGHT_TO_LEFT_ARABIC)
    state->previous_w2_strong = type;
  if (type == U_RIGHT_TO_LEFT_ARABIC)
    type = static_cast<std::int8_t>(U_RIGHT_TO_LEFT);
  result->weak_input_type = type;

  if (state->pending_separator) {
    state->previous_resolved_type = resolve_weak_separator(
        state->pending_separator_type,
        state->pending_separator_previous_type, type);
    append_patch(result, state->pending_separator_byte_offset,
                 state->pending_separator_byte_end,
                 apply_w7(state->previous_resolved_type,
                          state->pending_separator_preceded_by_l));
    state->pending_separator = false;
  }

  if (state->pending_et_run && type != U_EUROPEAN_NUMBER_TERMINATOR) {
    const bool european_number_run = state->pending_et_resolution_known
                                         ? state->pending_et_resolved_type ==
                                               U_EUROPEAN_NUMBER
                                         : state->pending_et_preceded_by_en ||
                                               type == U_EUROPEAN_NUMBER;
    state->previous_resolved_type = state->pending_et_resolution_known
                                        ? state->pending_et_resolved_type
                                        : static_cast<std::int8_t>(
                                              european_number_run
                                                  ? U_EUROPEAN_NUMBER
                                                  : U_OTHER_NEUTRAL);
    append_patch(result, state->pending_et_start_byte_offset,
                 source_byte_offset,
                 apply_w7(state->previous_resolved_type,
                          european_number_run &&
                              state->pending_et_preceded_by_l));
    state->pending_et_run = false;
    state->pending_et_resolution_known = false;
  }

  if (type == U_EUROPEAN_NUMBER_SEPARATOR ||
      type == U_COMMON_NUMBER_SEPARATOR) {
    state->pending_separator = true;
    state->pending_separator_byte_offset = source_byte_offset;
    state->pending_separator_byte_end = source_byte_end;
    state->pending_separator_type = type;
    state->pending_separator_previous_type = state->previous_w4_input_type;
    state->pending_separator_preceded_by_l =
        state->previous_w7_strong == U_LEFT_TO_RIGHT;
    state->previous_w4_input_type = type;
    return BidiExplicitWindowStatus::ok;
  }

  if (type == U_EUROPEAN_NUMBER_TERMINATOR) {
    if (!state->pending_et_run) {
      state->pending_et_run = true;
      state->pending_et_start_byte_offset = source_byte_offset;
      state->pending_et_preceded_by_en =
          state->previous_resolved_type == U_EUROPEAN_NUMBER;
      state->pending_et_preceded_by_l =
          state->previous_w7_strong == U_LEFT_TO_RIGHT;
    }
    if (state->pending_et_resolution_known)
      append_patch(result, source_byte_offset, source_byte_end,
                   apply_w7(state->pending_et_resolved_type,
                            state->pending_et_preceded_by_l));
    state->previous_w4_input_type = type;
    return BidiExplicitWindowStatus::ok;
  }

  append_patch(result, source_byte_offset, source_byte_end,
               apply_w7(type, state->previous_w7_strong == U_LEFT_TO_RIGHT));
  state->previous_resolved_type = type;
  state->previous_w4_input_type = type;
  if (type == U_LEFT_TO_RIGHT || type == U_RIGHT_TO_LEFT)
    state->previous_w7_strong = type;
  return BidiExplicitWindowStatus::ok;
}

void finish_bidi_weak_pass(std::uint32_t paragraph_byte_length,
                           BidiWeakPassState *state,
                           BidiWeakStepResult *result) {
  if (state == nullptr || result == nullptr) return;
  *result = BidiWeakStepResult{};
  if (state->pending_separator) {
    state->previous_resolved_type = static_cast<std::int8_t>(U_OTHER_NEUTRAL);
    append_patch(result, state->pending_separator_byte_offset,
                 state->pending_separator_byte_end,
                 state->previous_resolved_type);
    state->pending_separator = false;
  }
  if (state->pending_et_run) {
    state->previous_resolved_type = state->pending_et_resolution_known
                                        ? state->pending_et_resolved_type
                                        : static_cast<std::int8_t>(
                                              state->pending_et_preceded_by_en
                                                  ? U_EUROPEAN_NUMBER
                                                  : U_OTHER_NEUTRAL);
    append_patch(result, state->pending_et_start_byte_offset,
                 paragraph_byte_length,
                 apply_w7(state->previous_resolved_type,
                          state->previous_resolved_type == U_EUROPEAN_NUMBER &&
                              state->pending_et_preceded_by_l));
    state->pending_et_run = false;
    state->pending_et_resolution_known = false;
  }
}

}  // namespace plainroot::render::prototype::detail
