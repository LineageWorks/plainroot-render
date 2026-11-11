#include "text_bidi_explicit_window.hpp"

#include <plainroot/render/text.h>

#include <unicode/uchar.h>
#include <unicode/utf8.h>

#include <array>
#include <limits>

namespace plainroot::render::prototype {
namespace {

constexpr std::uint8_t kMaximumExplicitLevel = 125;
constexpr std::size_t kStatusStackCapacity = kMaximumExplicitLevel + 2;

enum class Override : std::uint8_t { neutral, left_to_right, right_to_left };

struct Status final {
  std::uint8_t level = 0;
  Override override = Override::neutral;
  bool isolate = false;
};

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

bool is_boundary(std::string_view text, std::size_t offset) {
  return offset == 0 || offset == text.size() ||
         (static_cast<unsigned char>(text[offset]) & 0xc0u) != 0x80u;
}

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
  return candidate <= kMaximumExplicitLevel
             ? static_cast<std::uint8_t>(candidate)
             : 0;
}

void increment_saturating(std::size_t *value) {
  if (*value != std::numeric_limits<std::size_t>::max()) ++*value;
}

BidiExplicitWindowStatus find_paragraph_level(std::string_view text,
                                              std::uint8_t *level,
                                              std::uint64_t *scanned) {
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
      increment_saturating(&isolate_depth);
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

std::int8_t override_type(Override value) {
  return static_cast<std::int8_t>(value == Override::left_to_right
                                      ? U_LEFT_TO_RIGHT
                                      : U_RIGHT_TO_LEFT);
}

void apply_override(const Status &status, std::int8_t *type) {
  if (status.override != Override::neutral)
    *type = override_type(status.override);
}

}  // namespace

BidiExplicitWindowStatus resolve_bidi_explicit_window(
    std::string_view paragraph_utf8, std::uint32_t paragraph_direction,
    std::size_t window_byte_offset, std::size_t window_byte_length,
    BidiExplicitWindow *result) noexcept {
  if (result == nullptr) return BidiExplicitWindowStatus::invalid_request;
  *result = BidiExplicitWindow{};

  if (paragraph_utf8.empty() ||
      paragraph_utf8.size() > static_cast<std::size_t>(INT32_MAX) ||
      window_byte_length == 0 ||
      window_byte_length > kBidiExplicitWindowMaximumBytes ||
      window_byte_offset > paragraph_utf8.size() ||
      window_byte_length > paragraph_utf8.size() - window_byte_offset ||
      !is_boundary(paragraph_utf8, window_byte_offset) ||
      !is_boundary(paragraph_utf8, window_byte_offset + window_byte_length) ||
      (paragraph_direction !=
           PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO &&
       paragraph_direction != PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR &&
       paragraph_direction != PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL)) {
    result->status = BidiExplicitWindowStatus::invalid_request;
    return result->status;
  }

  try {
    if (paragraph_direction ==
        PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO) {
      const auto status = find_paragraph_level(
          paragraph_utf8, &result->paragraph_level,
          &result->source_bytes_scanned);
      if (status != BidiExplicitWindowStatus::ok) {
        result->status = status;
        return status;
      }
    } else {
      result->paragraph_level =
          paragraph_direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL
              ? 1
              : 0;
    }

    std::array<Status, kStatusStackCapacity> stack{};
    stack[0].level = result->paragraph_level;
    std::size_t stack_size = 1;
    std::size_t overflow_isolate_count = 0;
    std::size_t overflow_embedding_count = 0;
    std::size_t valid_isolate_count = 0;
    const std::size_t window_end = window_byte_offset + window_byte_length;
    std::vector<BidiExplicitWindowItem> items;
    items.reserve(window_byte_length);

    std::size_t offset = 0;
    while (offset < paragraph_utf8.size()) {
      const std::size_t start = offset;
      UChar32 codepoint = 0;
      if (!next_codepoint(paragraph_utf8, &offset, &codepoint)) {
        result->status = BidiExplicitWindowStatus::invalid_utf8;
        return result->status;
      }
      result->source_bytes_scanned += offset - start;

      const auto original_type = u_charDirection(codepoint);
      if (original_type == U_BLOCK_SEPARATOR) {
        result->status = BidiExplicitWindowStatus::paragraph_separator;
        return result->status;
      }
      if (original_type == U_FIRST_STRONG_ISOLATE) {
        result->status = BidiExplicitWindowStatus::unsupported_fsi;
        return result->status;
      }

      bool removed = false;
      std::int8_t effective_type =
          static_cast<std::int8_t>(original_type);
      std::uint8_t level = stack[stack_size - 1].level;
      const auto push = [&](std::uint8_t new_level, Override new_override,
                            bool isolate) {
        if (new_level > kMaximumExplicitLevel ||
            stack_size >= stack.size())
          return false;
        stack[stack_size++] = {new_level, new_override, isolate};
        return true;
      };

      switch (original_type) {
        case U_RIGHT_TO_LEFT_EMBEDDING:
        case U_RIGHT_TO_LEFT_OVERRIDE:
        case U_LEFT_TO_RIGHT_EMBEDDING:
        case U_LEFT_TO_RIGHT_OVERRIDE: {
          removed = true;
          effective_type = static_cast<std::int8_t>(U_BOUNDARY_NEUTRAL);
          const bool rtl = original_type == U_RIGHT_TO_LEFT_EMBEDDING ||
                           original_type == U_RIGHT_TO_LEFT_OVERRIDE;
          const std::uint8_t new_level = next_level(level, rtl);
          if (overflow_isolate_count == 0 &&
              overflow_embedding_count == 0 && new_level != 0) {
            const Override new_override =
                original_type == U_RIGHT_TO_LEFT_OVERRIDE
                    ? Override::right_to_left
                    : original_type == U_LEFT_TO_RIGHT_OVERRIDE
                          ? Override::left_to_right
                          : Override::neutral;
            if (!push(new_level, new_override, false)) {
              result->status = BidiExplicitWindowStatus::resource_limit;
              return result->status;
            }
          } else if (overflow_isolate_count == 0) {
            increment_saturating(&overflow_embedding_count);
          }
          break;
        }
        case U_POP_DIRECTIONAL_FORMAT:
          removed = true;
          effective_type = static_cast<std::int8_t>(U_BOUNDARY_NEUTRAL);
          if (overflow_isolate_count > 0) {
            break;
          }
          if (overflow_embedding_count > 0) {
            --overflow_embedding_count;
          } else if (stack_size > 1 && !stack[stack_size - 1].isolate) {
            --stack_size;
          }
          break;
        case U_RIGHT_TO_LEFT_ISOLATE:
        case U_LEFT_TO_RIGHT_ISOLATE: {
          effective_type = static_cast<std::int8_t>(
              original_type == U_RIGHT_TO_LEFT_ISOLATE ? U_RIGHT_TO_LEFT
                                                       : U_LEFT_TO_RIGHT);
          const std::uint8_t new_level =
              next_level(level, original_type == U_RIGHT_TO_LEFT_ISOLATE);
          if (new_level != 0 && overflow_isolate_count == 0 &&
              overflow_embedding_count == 0) {
            if (!push(new_level, Override::neutral, true)) {
              result->status = BidiExplicitWindowStatus::resource_limit;
              return result->status;
            }
            increment_saturating(&valid_isolate_count);
          } else {
            increment_saturating(&overflow_isolate_count);
          }
          break;
        }
        case U_POP_DIRECTIONAL_ISOLATE:
          if (overflow_isolate_count > 0) {
            --overflow_isolate_count;
          } else if (valid_isolate_count > 0) {
            overflow_embedding_count = 0;
            while (stack_size > 1 && !stack[stack_size - 1].isolate)
              --stack_size;
            if (stack_size <= 1) {
              result->status = BidiExplicitWindowStatus::resource_limit;
              return result->status;
            }
            --stack_size;
            --valid_isolate_count;
          }
          level = stack[stack_size - 1].level;
          effective_type = static_cast<std::int8_t>(U_OTHER_NEUTRAL);
          break;
        case U_BOUNDARY_NEUTRAL:
          removed = true;
          level = stack[stack_size - 1].level;
          break;
        default:
          apply_override(stack[stack_size - 1], &effective_type);
          break;
      }

      if (start >= window_byte_offset && start < window_end) {
        if (offset > window_end ||
            start > std::numeric_limits<std::uint32_t>::max()) {
          result->status = BidiExplicitWindowStatus::invalid_request;
          return result->status;
        }
        items.push_back({
            static_cast<std::uint32_t>(start),
            static_cast<std::uint32_t>(codepoint), level,
            static_cast<std::int8_t>(original_type), effective_type, removed});
      }
    }

    if (items.empty()) {
      result->status = BidiExplicitWindowStatus::invalid_request;
      return result->status;
    }
    result->items.swap(items);
    result->retained_capacity_bytes =
        result->items.capacity() * sizeof(BidiExplicitWindowItem);
    result->status = BidiExplicitWindowStatus::ok;
    return result->status;
  } catch (...) {
    result->status = BidiExplicitWindowStatus::resource_limit;
    result->retained_capacity_bytes = 0;
    return result->status;
  }
}

}  // namespace plainroot::render::prototype
