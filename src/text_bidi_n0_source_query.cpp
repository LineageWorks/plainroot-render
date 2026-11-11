#include "text_bidi_n0_source.hpp"

#include "text_bidi_implicit_levels.hpp"
#include "text_bidi_weak_source_internal.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>

#include <unicode/uchar.h>

namespace plainroot::render::prototype::source_impl {
namespace {

constexpr std::uint32_t kNoOffset = std::numeric_limits<std::uint32_t>::max();

struct StrongCandidate final {
  std::uint32_t offset = kNoOffset;
  std::int8_t type = 0;

  bool found() const { return offset != kNoOffset; }
};

bool is_neutral(std::int8_t type) {
  return type == U_OTHER_NEUTRAL || type == U_WHITE_SPACE_NEUTRAL ||
         type == U_SEGMENT_SEPARATOR || type == U_BLOCK_SEPARATOR;
}

bool strong_direction(std::int8_t type, std::int8_t *direction) {
  if (direction == nullptr)
    return false;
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

std::int8_t embedding_type(std::uint8_t paragraph_level) {
  return static_cast<std::int8_t>(
      (paragraph_level & 1U) == 0 ? U_LEFT_TO_RIGHT : U_RIGHT_TO_LEFT);
}

std::int8_t type_at(const std::vector<BidiExplicitWindowItem> &items,
                    const std::vector<std::int8_t> &types, std::size_t index) {
  return items[index].removed_from_implicit ? 0 : types[index];
}

StrongCandidate last_strong_in_window(const BidiExplicitWindow &window) {
  StrongCandidate candidate;
  for (const auto &item : window.items) {
    if (item.removed_from_implicit)
      continue;
    std::int8_t direction = 0;
    if (strong_direction(item.weak_resolved_bidi_type, &direction))
      candidate = {item.source_byte_offset, direction};
  }
  return candidate;
}

StrongCandidate first_strong_in_window(const BidiExplicitWindow &window) {
  for (const auto &item : window.items) {
    if (item.removed_from_implicit)
      continue;
    std::int8_t direction = 0;
    if (strong_direction(item.weak_resolved_bidi_type, &direction))
      return {item.source_byte_offset, direction};
  }
  return {};
}

BidiExplicitWindowStatus
scan_raw_window(const BidiWeakIndex &index,
                const detail::BidiParagraphSource &source, std::uint32_t start,
                std::uint32_t end, BidiExplicitWindow *output) {
  if (output == nullptr || start >= end || end > source.byte_length)
    return BidiExplicitWindowStatus::invalid_request;
  const auto checkpoint_after = std::upper_bound(
      index.checkpoints.begin(), index.checkpoints.end(), start,
      [](std::uint32_t offset, const BidiWeakCheckpoint &checkpoint) {
        return offset < checkpoint.source_byte_offset;
      });
  if (checkpoint_after == index.checkpoints.begin())
    return BidiExplicitWindowStatus::invalid_request;
  const auto &checkpoint = *(checkpoint_after - 1);
  return scan_window_from_state(
      source, checkpoint.source_byte_offset, start, end, true, checkpoint.state,
      &index.long_terminator_runs, &index.long_neutral_runs, output);
}

StrongCandidate
previous_source_strong(const BidiWeakIndex &index,
                       const detail::BidiParagraphSource &source,
                       std::uint32_t before_offset, BidiExplicitWindow *metrics,
                       BidiExplicitWindowStatus *status) {
  StrongCandidate candidate;
  const auto block_index = before_offset / kBidiWeakCheckpointStrideBytes;
  const auto block_start = block_index * kBidiWeakCheckpointStrideBytes;
  if (block_start < before_offset) {
    BidiExplicitWindow local;
    *status =
        scan_raw_window(index, source, block_start, before_offset, &local);
    metrics->source_bytes_read += local.source_bytes_read;
    metrics->source_bytes_scanned += local.source_bytes_scanned;
    if (*status != BidiExplicitWindowStatus::ok)
      return {};
    candidate = last_strong_in_window(local);
  }

  if (!candidate.found()) {
    std::size_t previous_block = block_index;
    while (previous_block > 0) {
      --previous_block;
      if (previous_block >= index.strong_blocks.size())
        continue;
      const auto &block = index.strong_blocks[previous_block];
      if (block.has_strong) {
        candidate = {block.last_source_byte_offset, block.last_type};
        break;
      }
    }
  }

  const auto bracket_after = std::lower_bound(
      index.resolved_brackets.begin(), index.resolved_brackets.end(),
      before_offset,
      [](const BidiWeakResolvedBracket &bracket, std::uint32_t offset) {
        return bracket.source_byte_offset < offset;
      });
  if (bracket_after != index.resolved_brackets.begin()) {
    const auto &bracket = *(bracket_after - 1);
    if (!candidate.found() || bracket.source_byte_offset > candidate.offset)
      candidate = {bracket.source_byte_offset, bracket.type};
  }
  return candidate;
}

StrongCandidate next_source_strong(const BidiWeakIndex &index,
                                   const detail::BidiParagraphSource &source,
                                   std::uint32_t from_offset,
                                   BidiExplicitWindow *metrics,
                                   BidiExplicitWindowStatus *status) {
  StrongCandidate candidate;
  if (from_offset < source.byte_length) {
    const auto block_index = from_offset / kBidiWeakCheckpointStrideBytes;
    const auto block_end = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(static_cast<std::uint64_t>(block_index + 1) *
                                    kBidiWeakCheckpointStrideBytes,
                                source.byte_length));
    if (from_offset < block_end) {
      BidiExplicitWindow local;
      *status = scan_raw_window(index, source, from_offset, block_end, &local);
      metrics->source_bytes_read += local.source_bytes_read;
      metrics->source_bytes_scanned += local.source_bytes_scanned;
      if (*status != BidiExplicitWindowStatus::ok)
        return {};
      candidate = first_strong_in_window(local);
    }
    if (!candidate.found()) {
      for (std::size_t next_block = static_cast<std::size_t>(block_index) + 1;
           next_block < index.strong_blocks.size(); ++next_block) {
        const auto &block = index.strong_blocks[next_block];
        if (block.has_strong) {
          candidate = {block.first_source_byte_offset, block.first_type};
          break;
        }
      }
    }
  }

  const auto bracket = std::lower_bound(
      index.resolved_brackets.begin(), index.resolved_brackets.end(),
      from_offset,
      [](const BidiWeakResolvedBracket &entry, std::uint32_t offset) {
        return entry.source_byte_offset < offset;
      });
  if (bracket != index.resolved_brackets.end() &&
      (!candidate.found() || bracket->source_byte_offset < candidate.offset))
    candidate = {bracket->source_byte_offset, bracket->type};
  return candidate;
}

} // namespace

BidiExplicitWindowStatus apply_source_bidi_n0_window(
    const BidiWeakIndex &index, const detail::BidiParagraphSource &source,
    std::uint32_t window_byte_offset, std::uint32_t window_byte_length,
    BidiExplicitWindow *window) {
  if (window == nullptr ||
      index.n0_index_status != BidiWeakN0IndexStatus::complete ||
      index.resolved_brackets.empty())
    return BidiExplicitWindowStatus::ok;

  std::vector<std::int8_t> types;
  types.reserve(window->items.size());
  for (const auto &item : window->items)
    types.push_back(item.weak_resolved_bidi_type);

  auto bracket = std::lower_bound(
      index.resolved_brackets.begin(), index.resolved_brackets.end(),
      window_byte_offset,
      [](const BidiWeakResolvedBracket &entry, std::uint32_t offset) {
        return entry.source_byte_offset < offset;
      });
  for (std::size_t i = 0; i < window->items.size(); ++i) {
    const auto offset = window->items[i].source_byte_offset;
    while (bracket != index.resolved_brackets.end() &&
           bracket->source_byte_offset < offset)
      ++bracket;
    if (bracket != index.resolved_brackets.end() &&
        bracket->source_byte_offset == offset)
      types[i] = bracket->type;
  }

  BidiExplicitWindowStatus status = BidiExplicitWindowStatus::ok;
  const auto embedding = embedding_type(window->paragraph_level);
  std::size_t offset = 0;
  while (offset < window->items.size()) {
    if (window->items[offset].removed_from_implicit ||
        !is_neutral(types[offset])) {
      ++offset;
      continue;
    }

    const std::size_t neutral_start = offset;
    std::size_t next_strong_index = offset;
    StrongCandidate next_strong;
    while (next_strong_index < window->items.size()) {
      if (!window->items[next_strong_index].removed_from_implicit &&
          strong_direction(type_at(window->items, types, next_strong_index),
                           &next_strong.type)) {
        next_strong.offset =
            window->items[next_strong_index].source_byte_offset;
        break;
      }
      ++next_strong_index;
    }

    StrongCandidate previous_strong;
    std::size_t previous_index = neutral_start;
    while (previous_index > 0) {
      --previous_index;
      if (!window->items[previous_index].removed_from_implicit &&
          strong_direction(type_at(window->items, types, previous_index),
                           &previous_strong.type)) {
        previous_strong.offset =
            window->items[previous_index].source_byte_offset;
        break;
      }
    }

    if (!previous_strong.found()) {
      previous_strong = previous_source_strong(
          index, source, window->items[neutral_start].source_byte_offset,
          window, &status);
      if (status != BidiExplicitWindowStatus::ok)
        return status;
    }
    if (!next_strong.found()) {
      const std::uint64_t window_end64 =
          static_cast<std::uint64_t>(window_byte_offset) + window_byte_length;
      const auto window_end = static_cast<std::uint32_t>(
          std::min<std::uint64_t>(window_end64, source.byte_length));
      next_strong =
          next_source_strong(index, source, window_end, window, &status);
      if (status != BidiExplicitWindowStatus::ok)
        return status;
    }

    const auto previous_type =
        previous_strong.found() ? previous_strong.type : embedding;
    const auto next_type = next_strong.found() ? next_strong.type : embedding;
    const auto resolved =
        previous_type == next_type ? previous_type : embedding;
    for (std::size_t i = neutral_start; i < next_strong_index; ++i)
      if (!window->items[i].removed_from_implicit && is_neutral(types[i]))
        types[i] = resolved;
    offset = next_strong_index;
    if (offset == neutral_start)
      ++offset;
  }

  for (std::size_t i = 0; i < window->items.size(); ++i)
    if (!window->items[i].removed_from_implicit)
      window->items[i].weak_bidi_type = types[i];
  detail::apply_implicit_bidi_levels(window);
  return BidiExplicitWindowStatus::ok;
}

} // namespace plainroot::render::prototype::source_impl
