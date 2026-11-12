#include "text_bidi_weak_state.hpp"
#include "text_bidi_neutral_state.hpp"

#include <unicode/uchar.h>

namespace plainroot::render::prototype::detail {
namespace {

bool is_isolate_type(UCharDirection type) {
  return type == U_LEFT_TO_RIGHT_ISOLATE || type == U_RIGHT_TO_LEFT_ISOLATE ||
         type == U_FIRST_STRONG_ISOLATE || type == U_POP_DIRECTIONAL_ISOLATE;
}

bool has_plain_explicit_state(const BidiExplicitState &state) {
  return state.stack_size == 1 && state.overflow_isolate_count == 0 &&
         state.overflow_embedding_count == 0 &&
         state.valid_isolate_count == 0 &&
         state.stack[0].override == BidiExplicitOverride::neutral &&
         !state.stack[0].isolate;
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

void accept_w7_type(std::uint32_t byte_start, std::uint32_t byte_end,
                    std::int8_t weak_type, std::uint8_t level,
                    bool preceded_by_l, BidiWeakPassState *state,
                    BidiWeakStepResult *result) {
  const auto resolved = apply_w7(weak_type, preceded_by_l);
  if (result != nullptr && result->weak_patch_count < result->weak_patches.size())
    result->weak_patches[result->weak_patch_count++] =
        {byte_start, byte_end, resolved};
  accept_bidi_neutral_input(byte_start, byte_end, resolved, level, state,
                            result);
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
  state.previous_n_strong_type = sos;
  return state;
}

BidiExplicitWindowStatus process_bidi_weak_codepoint(
    UChar32 codepoint, std::uint32_t source_byte_offset,
    std::uint32_t source_byte_end, BidiWeakPassState *state,
    BidiWeakStepResult *result) {
  return process_bidi_weak_codepoint(u_charDirection(codepoint),
                                     source_byte_offset, source_byte_end, state,
                                     result);
}

BidiExplicitWindowStatus process_bidi_weak_codepoint(
    UCharDirection original_type, std::uint32_t source_byte_offset,
    std::uint32_t source_byte_end, BidiWeakPassState *state,
    BidiWeakStepResult *result) {
  if (state == nullptr || result == nullptr ||
      source_byte_end <= source_byte_offset)
    return BidiExplicitWindowStatus::invalid_request;
  result->weak_patch_count = 0;
  result->patch_count = 0;
  result->weak_input_type = 0;
  result->neutral_run_resolved = false;

  const bool plain_strong_type =
      original_type == U_LEFT_TO_RIGHT || original_type == U_RIGHT_TO_LEFT ||
      original_type == U_RIGHT_TO_LEFT_ARABIC;
  if (plain_strong_type &&
      has_plain_explicit_state(state->explicit_state) &&
      !state->pending_separator && !state->pending_et_run &&
      !state->pending_neutral_run) {
    /* In an unmodified paragraph state, these strong classes need no X rules
     * or deferred W/N resolution. Apply their stable state transition directly
     * and retain the same per-codepoint weak and resolved patches. */
    result->explicit_result.original_type =
        static_cast<std::int8_t>(original_type);
    result->explicit_result.effective_type =
        static_cast<std::int8_t>(original_type);
    result->explicit_result.level = state->explicit_state.stack[0].level;
    result->explicit_result.removed_from_implicit = false;

    state->previous_w1 = static_cast<std::int8_t>(original_type);
    state->previous_w2_strong = static_cast<std::int8_t>(original_type);
    auto resolved_type = static_cast<std::int8_t>(original_type);
    if (original_type == U_RIGHT_TO_LEFT_ARABIC)
      resolved_type = static_cast<std::int8_t>(U_RIGHT_TO_LEFT);
    result->weak_input_type = resolved_type;
    const BidiWeakTypePatch patch{source_byte_offset, source_byte_end,
                                  resolved_type};
    result->weak_patches[0] = patch;
    result->weak_patch_count = 1;
    result->patches[0] = patch;
    result->patch_count = 1;
    state->previous_resolved_type = resolved_type;
    state->previous_w4_input_type = resolved_type;
    state->previous_w7_strong = resolved_type;
    state->previous_n_strong_type = resolved_type;
    return BidiExplicitWindowStatus::ok;
  }

  if (original_type == U_WHITE_SPACE_NEUTRAL &&
      has_plain_explicit_state(state->explicit_state) &&
      !state->pending_separator && !state->pending_et_run &&
      !state->pending_neutral_resolution_known) {
    /* A plain WS character only extends a deferred neutral sequence. Avoid
     * running the explicit and weak-rule machinery for the common whitespace
     * case while preserving the sequence checkpoint fields. */
    const auto type = static_cast<std::int8_t>(original_type);
    const auto level = state->explicit_state.stack[0].level;
    result->explicit_result.original_type = type;
    result->explicit_result.effective_type = type;
    result->explicit_result.level = level;
    result->explicit_result.removed_from_implicit = false;
    result->weak_input_type = type;

    state->previous_w1 = type;
    state->previous_resolved_type = type;
    state->previous_w4_input_type = type;
    if (!state->pending_neutral_run) {
      state->pending_neutral_run = true;
      state->pending_neutral_start_byte_offset = source_byte_offset;
      state->pending_neutral_level = level;
      state->pending_neutral_previous_strong = state->previous_n_strong_type;
    }
    state->pending_neutral_byte_end = source_byte_end;
    return BidiExplicitWindowStatus::ok;
  }

  if (is_isolate_type(original_type))
    return BidiExplicitWindowStatus::unsupported_isolates;

  const auto explicit_status = process_explicit_codepoint(
      original_type, &state->explicit_state, &result->explicit_result);
  if (explicit_status != BidiExplicitWindowStatus::ok) return explicit_status;
  if (result->explicit_result.removed_from_implicit) return explicit_status;
  if (result->explicit_result.level != state->explicit_state.stack[0].level)
    return BidiExplicitWindowStatus::unsupported_embedding_levels;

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
    const auto resolved = resolve_weak_separator(
        state->pending_separator_type,
        state->pending_separator_previous_type, type);
    state->previous_resolved_type = resolved;
    accept_w7_type(state->pending_separator_byte_offset,
                   state->pending_separator_byte_end, resolved,
                   state->pending_separator_level,
                   state->pending_separator_preceded_by_l, state, result);
    state->pending_separator = false;
  }

  if (state->pending_et_run && type != U_EUROPEAN_NUMBER_TERMINATOR) {
    const bool european_number_run = state->pending_et_resolution_known
                                         ? state->pending_et_resolved_type ==
                                               U_EUROPEAN_NUMBER
                                         : state->pending_et_preceded_by_en ||
                                               type == U_EUROPEAN_NUMBER;
    const auto resolved = state->pending_et_resolution_known
                              ? state->pending_et_resolved_type
                              : static_cast<std::int8_t>(
                                    european_number_run ? U_EUROPEAN_NUMBER
                                                       : U_OTHER_NEUTRAL);
    state->previous_resolved_type = resolved;
    if (!state->pending_et_n_applied)
      accept_w7_type(state->pending_et_start_byte_offset, source_byte_offset,
                     resolved, state->pending_et_level,
                     european_number_run && state->pending_et_preceded_by_l,
                     state, result);
    state->pending_et_run = false;
    state->pending_et_resolution_known = false;
    state->pending_et_n_applied = false;
  }

  if (type == U_EUROPEAN_NUMBER_SEPARATOR ||
      type == U_COMMON_NUMBER_SEPARATOR) {
    state->pending_separator = true;
    state->pending_separator_byte_offset = source_byte_offset;
    state->pending_separator_byte_end = source_byte_end;
    state->pending_separator_level = result->explicit_result.level;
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
      state->pending_et_level = result->explicit_result.level;
      state->pending_et_preceded_by_en =
          state->previous_resolved_type == U_EUROPEAN_NUMBER;
      state->pending_et_preceded_by_l =
          state->previous_w7_strong == U_LEFT_TO_RIGHT;
    }
    if (state->pending_et_resolution_known) {
      state->pending_et_n_applied = true;
      accept_w7_type(source_byte_offset, source_byte_end,
                     state->pending_et_resolved_type,
                     result->explicit_result.level,
                     state->pending_et_resolved_type == U_EUROPEAN_NUMBER &&
                         state->pending_et_preceded_by_l,
                     state, result);
    }
    state->previous_w4_input_type = type;
    return BidiExplicitWindowStatus::ok;
  }

  accept_w7_type(source_byte_offset, source_byte_end, type,
                 result->explicit_result.level,
                 state->previous_w7_strong == U_LEFT_TO_RIGHT, state, result);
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
  result->weak_patch_count = 0;
  result->patch_count = 0;
  result->weak_input_type = 0;
  result->neutral_run_resolved = false;
  if (state->pending_separator) {
    const auto resolved = static_cast<std::int8_t>(U_OTHER_NEUTRAL);
    state->previous_resolved_type = resolved;
    accept_w7_type(state->pending_separator_byte_offset,
                   state->pending_separator_byte_end, resolved,
                   state->pending_separator_level, false, state, result);
    state->pending_separator = false;
  }
  if (state->pending_et_run) {
    const auto resolved = state->pending_et_resolution_known
                              ? state->pending_et_resolved_type
                              : static_cast<std::int8_t>(
                                    state->pending_et_preceded_by_en
                                        ? U_EUROPEAN_NUMBER
                                        : U_OTHER_NEUTRAL);
    state->previous_resolved_type = resolved;
    if (!state->pending_et_n_applied)
      accept_w7_type(state->pending_et_start_byte_offset, paragraph_byte_length,
                     resolved, state->pending_et_level,
                     resolved == U_EUROPEAN_NUMBER &&
                         state->pending_et_preceded_by_l,
                     state, result);
    state->pending_et_run = false;
    state->pending_et_resolution_known = false;
    state->pending_et_n_applied = false;
  }
  const auto eos = static_cast<std::int8_t>(
      state->explicit_state.stack[0].level == 0 ? U_LEFT_TO_RIGHT
                                                : U_RIGHT_TO_LEFT);
  finish_bidi_neutral_sequence(state, eos, result);
}

}  // namespace plainroot::render::prototype::detail
