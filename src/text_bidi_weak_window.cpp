#include "text_bidi_weak_window.hpp"

#include "text_bidi_explicit_state.hpp"

#include <unicode/uchar.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace plainroot::render::prototype {
namespace {

using detail::ExplicitCodepointResult;
using detail::next_codepoint;
using detail::process_explicit_codepoint;

constexpr std::size_t kNoWindowItem = std::numeric_limits<std::size_t>::max();

bool is_isolate_type(UCharDirection type) {
  return type == U_LEFT_TO_RIGHT_ISOLATE || type == U_RIGHT_TO_LEFT_ISOLATE ||
         type == U_FIRST_STRONG_ISOLATE || type == U_POP_DIRECTIONAL_ISOLATE;
}

std::int8_t resolve_weak_separator(std::int8_t separator, std::int8_t previous,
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

void set_window_type(BidiExplicitWindow *result, std::size_t index,
                     std::int8_t type) {
  if (index != kNoWindowItem && index < result->items.size())
    result->items[index].weak_bidi_type = type;
}

}  // namespace

BidiExplicitWindowStatus resolve_bidi_weak_types_window(
    std::string_view paragraph_utf8, std::uint32_t paragraph_direction,
    std::size_t window_byte_offset, std::size_t window_byte_length,
    BidiExplicitWindow *result) noexcept {
  if (result == nullptr)
    return BidiExplicitWindowStatus::invalid_request;
  const auto explicit_status = resolve_bidi_explicit_window(
      paragraph_utf8, paragraph_direction, window_byte_offset,
      window_byte_length, result);
  if (explicit_status != BidiExplicitWindowStatus::ok)
    return explicit_status;

  try {
    BidiExplicitState state{};
    state.stack[0].level = result->paragraph_level;
    std::int8_t previous_w1 = static_cast<std::int8_t>(
        result->paragraph_level == 0 ? U_LEFT_TO_RIGHT : U_RIGHT_TO_LEFT);
    std::int8_t previous_w2_strong = previous_w1;
    std::int8_t previous_w7_strong = previous_w1;
    std::int8_t previous_w4_input_type = previous_w1;
    std::int8_t previous_resolved_type = previous_w1;

    bool pending_separator = false;
    std::int8_t pending_separator_type = 0;
    std::int8_t pending_separator_previous_type = 0;
    bool pending_separator_preceded_by_l = false;
    std::size_t pending_separator_index = kNoWindowItem;
    std::vector<std::size_t> pending_et_indices;
    bool pending_et_run = false;
    bool pending_et_preceded_by_en = false;
    bool pending_et_preceded_by_l = false;

    std::size_t item_index = 0;
    std::size_t offset = 0;
    while (offset < paragraph_utf8.size()) {
      const std::size_t source_offset = offset;
      UChar32 codepoint = 0;
      if (!next_codepoint(paragraph_utf8, &offset, &codepoint)) {
        result->items.clear();
        result->status = BidiExplicitWindowStatus::invalid_utf8;
        return result->status;
      }
      result->source_bytes_scanned += offset - source_offset;

      const auto original_type = u_charDirection(codepoint);
      if (is_isolate_type(original_type)) {
        result->items.clear();
        result->status = BidiExplicitWindowStatus::unsupported_isolates;
        return result->status;
      }

      std::size_t visible_index = kNoWindowItem;
      while (item_index < result->items.size() &&
             result->items[item_index].source_byte_offset < source_offset)
        ++item_index;
      if (item_index < result->items.size() &&
          result->items[item_index].source_byte_offset == source_offset)
        visible_index = item_index++;

      ExplicitCodepointResult explicit_result;
      const auto explicit_codepoint_status =
          process_explicit_codepoint(codepoint, &state, &explicit_result);
      if (explicit_codepoint_status != BidiExplicitWindowStatus::ok) {
        result->items.clear();
        result->status = explicit_codepoint_status;
        return result->status;
      }
      if (explicit_result.removed_from_implicit)
        continue;

      std::int8_t type = explicit_result.effective_type;
      if (type == U_DIR_NON_SPACING_MARK)
        type = previous_w1;
      previous_w1 = type;

      if (type == U_EUROPEAN_NUMBER &&
          previous_w2_strong == U_RIGHT_TO_LEFT_ARABIC)
        type = static_cast<std::int8_t>(U_ARABIC_NUMBER);
      if (type == U_LEFT_TO_RIGHT || type == U_RIGHT_TO_LEFT ||
          type == U_RIGHT_TO_LEFT_ARABIC)
        previous_w2_strong = type;
      if (type == U_RIGHT_TO_LEFT_ARABIC)
        type = static_cast<std::int8_t>(U_RIGHT_TO_LEFT);

      if (pending_separator) {
        previous_resolved_type = resolve_weak_separator(
            pending_separator_type, pending_separator_previous_type, type);
        const std::int8_t visible_type =
            previous_resolved_type == U_EUROPEAN_NUMBER &&
                    pending_separator_preceded_by_l
                ? static_cast<std::int8_t>(U_LEFT_TO_RIGHT)
                : previous_resolved_type;
        set_window_type(result, pending_separator_index, visible_type);
        pending_separator = false;
        pending_separator_index = kNoWindowItem;
      }

      if (pending_et_run && type != U_EUROPEAN_NUMBER_TERMINATOR) {
        const bool european_number_run =
            pending_et_preceded_by_en || type == U_EUROPEAN_NUMBER;
        const std::int8_t et_type = static_cast<std::int8_t>(
            european_number_run ? U_EUROPEAN_NUMBER : U_OTHER_NEUTRAL);
        const std::int8_t visible_et_type =
            european_number_run && pending_et_preceded_by_l
                ? static_cast<std::int8_t>(U_LEFT_TO_RIGHT)
                : et_type;
        for (const std::size_t index : pending_et_indices)
          set_window_type(result, index, visible_et_type);
        previous_resolved_type = et_type;
        pending_et_indices.clear();
        pending_et_run = false;
      }

      if (type == U_EUROPEAN_NUMBER_SEPARATOR ||
          type == U_COMMON_NUMBER_SEPARATOR) {
        pending_separator = true;
        pending_separator_type = type;
        pending_separator_previous_type = previous_w4_input_type;
        pending_separator_preceded_by_l = previous_w7_strong == U_LEFT_TO_RIGHT;
        pending_separator_index = visible_index;
        previous_w4_input_type = type;
        continue;
      }

      if (type == U_EUROPEAN_NUMBER_TERMINATOR) {
        if (!pending_et_run) {
          pending_et_run = true;
          pending_et_preceded_by_en =
              previous_resolved_type == U_EUROPEAN_NUMBER;
          pending_et_preceded_by_l = previous_w7_strong == U_LEFT_TO_RIGHT;
        }
        if (visible_index != kNoWindowItem)
          pending_et_indices.push_back(visible_index);
        previous_w4_input_type = type;
        continue;
      }

      std::int8_t resolved_type = type;
      if (resolved_type == U_EUROPEAN_NUMBER &&
          previous_w7_strong == U_LEFT_TO_RIGHT)
        resolved_type = static_cast<std::int8_t>(U_LEFT_TO_RIGHT);
      set_window_type(result, visible_index, resolved_type);
      previous_resolved_type = type;
      previous_w4_input_type = type;
      if (type == U_LEFT_TO_RIGHT || type == U_RIGHT_TO_LEFT)
        previous_w7_strong = type;
    }

    if (pending_separator) {
      previous_resolved_type = static_cast<std::int8_t>(U_OTHER_NEUTRAL);
      set_window_type(result, pending_separator_index, previous_resolved_type);
    }
    if (pending_et_run) {
      const std::int8_t et_type = static_cast<std::int8_t>(
          pending_et_preceded_by_en ? U_EUROPEAN_NUMBER : U_OTHER_NEUTRAL);
      const std::int8_t visible_et_type =
          pending_et_preceded_by_en && pending_et_preceded_by_l
              ? static_cast<std::int8_t>(U_LEFT_TO_RIGHT)
              : et_type;
      for (const std::size_t index : pending_et_indices)
        set_window_type(result, index, visible_et_type);
    }

    result->status = BidiExplicitWindowStatus::ok;
    return result->status;
  } catch (...) {
    result->items.clear();
    result->status = BidiExplicitWindowStatus::resource_limit;
    return result->status;
  }
}

}  // namespace plainroot::render::prototype
