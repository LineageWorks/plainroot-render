#include "text_bidi_explicit_state.hpp"

#include <unicode/utf8.h>

#include <limits>

namespace plainroot::render::prototype::detail {
namespace {

using BidiExplicitOverride =
    plainroot::render::prototype::BidiExplicitOverride;
using BidiExplicitStackEntry =
    plainroot::render::prototype::BidiExplicitStackEntry;

bool is_isolate_initiator(UCharDirection type) {
  return type == U_LEFT_TO_RIGHT_ISOLATE ||
         type == U_RIGHT_TO_LEFT_ISOLATE ||
         type == U_FIRST_STRONG_ISOLATE;
}

bool is_strong(UCharDirection type) {
  return type == U_LEFT_TO_RIGHT || type == U_RIGHT_TO_LEFT ||
         type == U_RIGHT_TO_LEFT_ARABIC;
}

std::uint8_t next_level(std::uint8_t current, bool right_to_left) {
  std::uint16_t candidate = static_cast<std::uint16_t>(current) + 1;
  if ((candidate & 1u) != static_cast<unsigned>(right_to_left)) ++candidate;
  return candidate <= kBidiExplicitMaximumLevel
             ? static_cast<std::uint8_t>(candidate)
             : 0;
}

void increment_saturating(std::uint32_t *value) {
  if (*value != std::numeric_limits<std::uint32_t>::max()) ++*value;
}

std::int8_t override_type(BidiExplicitOverride value) {
  return static_cast<std::int8_t>(value == BidiExplicitOverride::left_to_right
                                      ? U_LEFT_TO_RIGHT
                                      : U_RIGHT_TO_LEFT);
}

void apply_override(const BidiExplicitStackEntry& entry, std::int8_t *type) {
  if (entry.override != BidiExplicitOverride::neutral)
    *type = override_type(entry.override);
}

}  // namespace

bool next_codepoint(std::string_view text, std::size_t *offset,
                    UChar32 *codepoint) {
  if (offset == nullptr || codepoint == nullptr || *offset >= text.size() ||
      text.size() > static_cast<std::size_t>(INT32_MAX))
    return false;
  auto index = static_cast<std::int32_t>(*offset);
  UChar32 value = 0;
  U8_NEXT(text.data(), index, static_cast<std::int32_t>(text.size()), value);
  if (value < 0 || index <= static_cast<std::int32_t>(*offset)) return false;
  *offset = static_cast<std::size_t>(index);
  *codepoint = value;
  return true;
}

bool is_utf8_boundary(std::string_view text, std::size_t offset) {
  return offset == 0 || offset == text.size() ||
         (static_cast<unsigned char>(text[offset]) & 0xc0u) != 0x80u;
}

BidiExplicitWindowStatus find_paragraph_level(std::string_view text,
                                              std::uint32_t *level,
                                              std::uint64_t *scanned) {
  if (level == nullptr) return BidiExplicitWindowStatus::invalid_request;
  std::size_t offset = 0;
  std::size_t isolate_depth = 0;
  while (offset < text.size()) {
    const std::size_t start = offset;
    UChar32 codepoint = 0;
    if (!next_codepoint(text, &offset, &codepoint))
      return BidiExplicitWindowStatus::invalid_utf8;
    if (scanned != nullptr) *scanned += offset - start;
    const auto type = u_charDirection(codepoint);
    if (type == U_BLOCK_SEPARATOR)
      return BidiExplicitWindowStatus::paragraph_separator;
    if (is_isolate_initiator(type)) {
      if (isolate_depth != std::numeric_limits<std::size_t>::max())
        ++isolate_depth;
      continue;
    }
    if (type == U_POP_DIRECTIONAL_ISOLATE) {
      if (isolate_depth > 0) --isolate_depth;
      continue;
    }
    if (isolate_depth != 0 || !is_strong(type)) continue;
    *level = type == U_LEFT_TO_RIGHT ? 0 : 1;
    return BidiExplicitWindowStatus::ok;
  }
  *level = 0;
  return BidiExplicitWindowStatus::ok;
}

BidiExplicitWindowStatus process_explicit_codepoint(
    UChar32 codepoint, BidiExplicitState *state,
    ExplicitCodepointResult *result) {
  return process_explicit_codepoint(u_charDirection(codepoint), state, result);
}

BidiExplicitWindowStatus process_explicit_codepoint(
    UCharDirection original_type, BidiExplicitState *state,
    ExplicitCodepointResult *result) {
  if (state == nullptr || result == nullptr || state->stack_size == 0 ||
      state->stack_size > state->stack.size())
    return BidiExplicitWindowStatus::invalid_request;

  if (original_type == U_BLOCK_SEPARATOR)
    return BidiExplicitWindowStatus::paragraph_separator;
  if (original_type == U_FIRST_STRONG_ISOLATE)
    return BidiExplicitWindowStatus::unsupported_fsi;

  result->original_type = static_cast<std::int8_t>(original_type);
  result->effective_type = static_cast<std::int8_t>(original_type);
  result->level = state->stack[state->stack_size - 1].level;
  result->removed_from_implicit = false;

  const auto push = [&](std::uint8_t new_level,
                        BidiExplicitOverride new_override, bool isolate) {
    if (new_level > kBidiExplicitMaximumLevel ||
        state->stack_size >= state->stack.size())
      return false;
    state->stack[state->stack_size++] = {new_level, new_override, isolate};
    return true;
  };

  switch (original_type) {
    case U_RIGHT_TO_LEFT_EMBEDDING:
    case U_RIGHT_TO_LEFT_OVERRIDE:
    case U_LEFT_TO_RIGHT_EMBEDDING:
    case U_LEFT_TO_RIGHT_OVERRIDE: {
      result->removed_from_implicit = true;
      result->effective_type = static_cast<std::int8_t>(U_BOUNDARY_NEUTRAL);
      const bool rtl = original_type == U_RIGHT_TO_LEFT_EMBEDDING ||
                       original_type == U_RIGHT_TO_LEFT_OVERRIDE;
      const std::uint8_t new_level = next_level(result->level, rtl);
      if (state->overflow_isolate_count == 0 &&
          state->overflow_embedding_count == 0 && new_level != 0) {
        const BidiExplicitOverride new_override =
            original_type == U_RIGHT_TO_LEFT_OVERRIDE
                ? BidiExplicitOverride::right_to_left
                : original_type == U_LEFT_TO_RIGHT_OVERRIDE
                      ? BidiExplicitOverride::left_to_right
                      : BidiExplicitOverride::neutral;
        if (!push(new_level, new_override, false))
          return BidiExplicitWindowStatus::resource_limit;
      } else if (state->overflow_isolate_count == 0) {
        increment_saturating(&state->overflow_embedding_count);
      }
      break;
    }
    case U_POP_DIRECTIONAL_FORMAT:
      result->removed_from_implicit = true;
      result->effective_type = static_cast<std::int8_t>(U_BOUNDARY_NEUTRAL);
      if (state->overflow_isolate_count > 0) break;
      if (state->overflow_embedding_count > 0) {
        --state->overflow_embedding_count;
      } else if (state->stack_size > 1 &&
                 !state->stack[state->stack_size - 1].isolate) {
        --state->stack_size;
      }
      break;
    case U_RIGHT_TO_LEFT_ISOLATE:
    case U_LEFT_TO_RIGHT_ISOLATE: {
      result->effective_type = static_cast<std::int8_t>(
          original_type == U_RIGHT_TO_LEFT_ISOLATE ? U_RIGHT_TO_LEFT
                                                   : U_LEFT_TO_RIGHT);
      const std::uint8_t new_level =
          next_level(result->level,
                     original_type == U_RIGHT_TO_LEFT_ISOLATE);
      if (new_level != 0 && state->overflow_isolate_count == 0 &&
          state->overflow_embedding_count == 0) {
        if (!push(new_level, BidiExplicitOverride::neutral, true))
          return BidiExplicitWindowStatus::resource_limit;
        increment_saturating(&state->valid_isolate_count);
      } else {
        increment_saturating(&state->overflow_isolate_count);
      }
      break;
    }
    case U_POP_DIRECTIONAL_ISOLATE:
      if (state->overflow_isolate_count > 0) {
        --state->overflow_isolate_count;
      } else if (state->valid_isolate_count > 0) {
        state->overflow_embedding_count = 0;
        while (state->stack_size > 1 &&
               !state->stack[state->stack_size - 1].isolate)
          --state->stack_size;
        if (state->stack_size <= 1)
          return BidiExplicitWindowStatus::resource_limit;
        --state->stack_size;
        --state->valid_isolate_count;
      }
      result->level = state->stack[state->stack_size - 1].level;
      result->effective_type = static_cast<std::int8_t>(U_OTHER_NEUTRAL);
      break;
    case U_BOUNDARY_NEUTRAL:
      result->removed_from_implicit = true;
      break;
    default:
      apply_override(state->stack[state->stack_size - 1],
                     &result->effective_type);
      break;
  }
  return BidiExplicitWindowStatus::ok;
}

}  // namespace plainroot::render::prototype::detail
