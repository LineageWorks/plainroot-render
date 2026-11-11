#include "text_bidi_explicit_window.hpp"

#include "text_bidi_explicit_state.hpp"

#include <plainroot/render/text.h>

#include <algorithm>
#include <utility>

namespace plainroot::render::prototype {
namespace {

using detail::ExplicitCodepointResult;
using detail::find_paragraph_level;
using detail::is_utf8_boundary;
using detail::next_codepoint;
using detail::process_explicit_codepoint;

bool valid_paragraph_direction(std::uint32_t direction) {
  return direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO ||
         direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR ||
         direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL;
}

bool valid_window_request(std::string_view paragraph, std::size_t offset,
                          std::size_t length) {
  return !paragraph.empty() &&
         paragraph.size() <= static_cast<std::size_t>(INT32_MAX) &&
         length != 0 && length <= kBidiExplicitWindowMaximumBytes &&
         offset <= paragraph.size() &&
         length <= paragraph.size() - offset &&
         is_utf8_boundary(paragraph, offset) &&
         is_utf8_boundary(paragraph, offset + length);
}

BidiExplicitWindowStatus choose_paragraph_level(
    std::string_view paragraph, std::uint32_t direction,
    std::uint32_t *level, std::uint64_t *source_bytes_scanned) {
  if (!valid_paragraph_direction(direction) || level == nullptr)
    return BidiExplicitWindowStatus::invalid_request;
  if (direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO)
    return find_paragraph_level(paragraph, level, source_bytes_scanned);
  *level = direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL ? 1 : 0;
  return BidiExplicitWindowStatus::ok;
}

void append_window_item(std::vector<BidiExplicitWindowItem> *items,
                        std::size_t source_offset, UChar32 codepoint,
                        const ExplicitCodepointResult& resolved,
                        std::size_t window_start, std::size_t window_end) {
  if (items == nullptr || source_offset < window_start ||
      source_offset >= window_end)
    return;
  items->push_back({static_cast<std::uint32_t>(source_offset),
                    static_cast<std::uint32_t>(codepoint), resolved.level,
                    resolved.level,
                    resolved.original_type, resolved.effective_type,
                    resolved.effective_type,
                    resolved.removed_from_implicit});
}

BidiExplicitWindowStatus scan_window(
    std::string_view paragraph, std::size_t scan_start,
    std::size_t scan_end, std::size_t window_start, std::size_t window_end,
    BidiExplicitState *state, std::vector<BidiExplicitWindowItem> *items,
    std::uint64_t *source_bytes_scanned) {
  if (state == nullptr || items == nullptr || scan_start > window_start ||
      window_start >= window_end || window_end > scan_end ||
      scan_end > paragraph.size() ||
      !is_utf8_boundary(paragraph, scan_start))
    return BidiExplicitWindowStatus::invalid_request;

  std::size_t offset = scan_start;
  while (offset < scan_end) {
    const std::size_t start = offset;
    UChar32 codepoint = 0;
    if (!next_codepoint(paragraph, &offset, &codepoint))
      return BidiExplicitWindowStatus::invalid_utf8;
    if (offset > scan_end)
      return BidiExplicitWindowStatus::invalid_request;
    if (source_bytes_scanned != nullptr)
      *source_bytes_scanned += offset - start;

    ExplicitCodepointResult resolved;
    const auto status = process_explicit_codepoint(codepoint, state, &resolved);
    if (status != BidiExplicitWindowStatus::ok) return status;
    append_window_item(items, start, codepoint, resolved, window_start,
                       window_end);
  }
  return BidiExplicitWindowStatus::ok;
}

void set_window_capacity(BidiExplicitWindow *window) {
  window->retained_capacity_bytes =
      window->items.capacity() * sizeof(BidiExplicitWindowItem);
}

}  // namespace

BidiExplicitWindowStatus resolve_bidi_explicit_window(
    std::string_view paragraph_utf8, std::uint32_t paragraph_direction,
    std::size_t window_byte_offset, std::size_t window_byte_length,
    BidiExplicitWindow *result) noexcept {
  if (result == nullptr) return BidiExplicitWindowStatus::invalid_request;
  *result = BidiExplicitWindow{};
  if (!valid_window_request(paragraph_utf8, window_byte_offset,
                            window_byte_length)) {
    result->status = BidiExplicitWindowStatus::invalid_request;
    return result->status;
  }

  try {
    std::uint32_t paragraph_level = 0;
    auto status = choose_paragraph_level(
        paragraph_utf8, paragraph_direction, &paragraph_level,
        &result->source_bytes_scanned);
    if (status != BidiExplicitWindowStatus::ok) {
      result->status = status;
      return status;
    }
    result->paragraph_level = static_cast<std::uint8_t>(paragraph_level);

    BidiExplicitState state{};
    state.stack[0].level = result->paragraph_level;
    std::vector<BidiExplicitWindowItem> items;
    items.reserve(window_byte_length);
    status = scan_window(
        paragraph_utf8, 0, paragraph_utf8.size(), window_byte_offset,
        window_byte_offset + window_byte_length, &state, &items,
        &result->source_bytes_scanned);
    if (status != BidiExplicitWindowStatus::ok) {
      result->status = status;
      return status;
    }
    if (items.empty()) {
      result->status = BidiExplicitWindowStatus::invalid_request;
      return result->status;
    }
    result->items.swap(items);
    set_window_capacity(result);
    result->status = BidiExplicitWindowStatus::ok;
    return result->status;
  } catch (...) {
    result->status = BidiExplicitWindowStatus::resource_limit;
    return result->status;
  }
}

BidiExplicitWindowStatus build_bidi_explicit_index(
    std::string_view paragraph_utf8, std::uint32_t paragraph_direction,
    BidiExplicitIndex *result) noexcept {
  if (result == nullptr) return BidiExplicitWindowStatus::invalid_request;
  *result = BidiExplicitIndex{};
  if (paragraph_utf8.empty() ||
      paragraph_utf8.size() > static_cast<std::size_t>(INT32_MAX) ||
      !valid_paragraph_direction(paragraph_direction)) {
    result->status = BidiExplicitWindowStatus::invalid_request;
    return result->status;
  }

  try {
    BidiExplicitIndex next;
    next.checkpoint_stride_bytes = kBidiExplicitCheckpointStrideBytes;
    std::uint32_t paragraph_level = 0;
    auto status = choose_paragraph_level(
        paragraph_utf8, paragraph_direction, &paragraph_level,
        &next.source_bytes_scanned);
    if (status != BidiExplicitWindowStatus::ok) {
      result->status = status;
      return status;
    }
    next.paragraph_level = static_cast<std::uint8_t>(paragraph_level);

    const std::size_t maximum_checkpoints =
        paragraph_utf8.size() / kBidiExplicitCheckpointStrideBytes + 2;
    next.checkpoints.reserve(maximum_checkpoints);
    BidiExplicitState state{};
    state.stack[0].level = next.paragraph_level;
    next.checkpoints.push_back({0, state});

    std::size_t next_checkpoint_offset = kBidiExplicitCheckpointStrideBytes;
    std::size_t offset = 0;
    while (offset < paragraph_utf8.size()) {
      if (offset >= next_checkpoint_offset) {
        next.checkpoints.push_back(
            {static_cast<std::uint32_t>(offset), state});
        next_checkpoint_offset += kBidiExplicitCheckpointStrideBytes;
      }

      const std::size_t start = offset;
      UChar32 codepoint = 0;
      if (!next_codepoint(paragraph_utf8, &offset, &codepoint)) {
        result->status = BidiExplicitWindowStatus::invalid_utf8;
        return result->status;
      }
      next.source_bytes_scanned += offset - start;
      ExplicitCodepointResult ignored;
      status = process_explicit_codepoint(codepoint, &state, &ignored);
      if (status != BidiExplicitWindowStatus::ok) {
        result->status = status;
        return status;
      }
    }

    next.borrowed_source = paragraph_utf8.data();
    next.source_byte_length = paragraph_utf8.size();
    next.retained_capacity_bytes =
        next.checkpoints.capacity() * sizeof(BidiExplicitCheckpoint);
    next.status = BidiExplicitWindowStatus::ok;
    *result = std::move(next);
    return result->status;
  } catch (...) {
    result->status = BidiExplicitWindowStatus::resource_limit;
    return result->status;
  }
}

BidiExplicitWindowStatus resolve_bidi_explicit_window(
    const BidiExplicitIndex& index, std::string_view paragraph_utf8,
    std::size_t window_byte_offset, std::size_t window_byte_length,
    BidiExplicitWindow *result) noexcept {
  if (result == nullptr) return BidiExplicitWindowStatus::invalid_request;
  *result = BidiExplicitWindow{};
  if (index.status != BidiExplicitWindowStatus::ok ||
      index.borrowed_source != paragraph_utf8.data() ||
      index.source_byte_length != paragraph_utf8.size() ||
      index.checkpoint_stride_bytes != kBidiExplicitCheckpointStrideBytes ||
      !valid_window_request(paragraph_utf8, window_byte_offset,
                            window_byte_length) ||
      index.checkpoints.empty()) {
    result->status = BidiExplicitWindowStatus::invalid_request;
    return result->status;
  }

  try {
    const auto checkpoint_after = std::upper_bound(
        index.checkpoints.begin(), index.checkpoints.end(), window_byte_offset,
        [](std::size_t offset, const BidiExplicitCheckpoint& checkpoint) {
          return offset < checkpoint.source_byte_offset;
        });
    if (checkpoint_after == index.checkpoints.begin()) {
      result->status = BidiExplicitWindowStatus::invalid_request;
      return result->status;
    }
    const auto& checkpoint = *(checkpoint_after - 1);
    BidiExplicitState state = checkpoint.state;
    std::vector<BidiExplicitWindowItem> items;
    items.reserve(window_byte_length);
    const auto status = scan_window(
        paragraph_utf8, checkpoint.source_byte_offset,
        window_byte_offset + window_byte_length, window_byte_offset,
        window_byte_offset + window_byte_length, &state, &items,
        &result->source_bytes_scanned);
    if (status != BidiExplicitWindowStatus::ok) {
      result->status = status;
      return status;
    }
    if (items.empty()) {
      result->status = BidiExplicitWindowStatus::invalid_request;
      return result->status;
    }
    result->paragraph_level = index.paragraph_level;
    result->items.swap(items);
    set_window_capacity(result);
    result->status = BidiExplicitWindowStatus::ok;
    return result->status;
  } catch (...) {
    result->status = BidiExplicitWindowStatus::resource_limit;
    return result->status;
  }
}

}  // namespace plainroot::render::prototype
