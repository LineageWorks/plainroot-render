#ifndef PLAINROOT_RENDER_TEXT_BIDI_WEAK_STATE_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_WEAK_STATE_HPP

#include "text_bidi_explicit_state.hpp"

#include <array>
#include <cstdint>

namespace plainroot::render::prototype::detail {

struct BidiWeakTypePatch final {
  std::uint32_t source_byte_start;
  std::uint32_t source_byte_end;
  std::int8_t type;
};

struct BidiWeakPassState final {
  BidiExplicitState explicit_state{};
  std::int8_t previous_w1 = 0;
  std::int8_t previous_w2_strong = 0;
  std::int8_t previous_w7_strong = 0;
  std::int8_t previous_w4_input_type = 0;
  std::int8_t previous_resolved_type = 0;
  std::int8_t previous_n_strong_type = 0;
  std::uint32_t pending_separator_byte_offset = 0;
  std::uint32_t pending_separator_byte_end = 0;
  std::uint8_t pending_separator_level = 0;
  std::int8_t pending_separator_type = 0;
  std::int8_t pending_separator_previous_type = 0;
  std::uint32_t pending_et_start_byte_offset = 0;
  std::uint8_t pending_et_level = 0;
  std::uint32_t pending_neutral_start_byte_offset = 0;
  std::uint32_t pending_neutral_byte_end = 0;
  std::uint8_t pending_neutral_level = 0;
  std::int8_t pending_neutral_previous_strong = 0;
  std::int8_t pending_neutral_resolved_type = 0;
  bool pending_separator = false;
  bool pending_separator_preceded_by_l = false;
  bool pending_et_run = false;
  bool pending_et_preceded_by_en = false;
  bool pending_et_preceded_by_l = false;
  bool pending_et_resolution_known = false;
  std::int8_t pending_et_resolved_type = 0;
  bool pending_neutral_run = false;
  bool pending_neutral_resolution_known = false;
  bool pending_et_n_applied = false;
};

/* Scratch output. The producer resets counts and flags before use, and only
 * entries below each count are valid. Keep patch arrays uninitialized so a
 * source scan does not clear them for every code point. */
struct BidiWeakStepResult final {
  ExplicitCodepointResult explicit_result{};
  std::array<BidiWeakTypePatch, 8> weak_patches;
  std::uint8_t weak_patch_count;
  std::array<BidiWeakTypePatch, 8> patches;
  std::uint8_t patch_count;
  std::int8_t weak_input_type;
  bool neutral_run_resolved;
  std::uint32_t neutral_run_start_byte_offset;
  std::uint32_t neutral_run_byte_end;
  std::int8_t neutral_run_resolved_type;
};

BidiWeakPassState initial_bidi_weak_state(std::uint8_t paragraph_level);
BidiExplicitWindowStatus process_bidi_weak_codepoint(
    UChar32 codepoint, std::uint32_t source_byte_offset,
    std::uint32_t source_byte_end, BidiWeakPassState *state,
    BidiWeakStepResult *result);
BidiExplicitWindowStatus process_bidi_weak_codepoint(
    UCharDirection original_type, std::uint32_t source_byte_offset,
    std::uint32_t source_byte_end, BidiWeakPassState *state,
    BidiWeakStepResult *result);
void finish_bidi_weak_pass(std::uint32_t paragraph_byte_length,
                           BidiWeakPassState *state,
                           BidiWeakStepResult *result);

}  // namespace plainroot::render::prototype::detail

#endif
