#include "text_bidi_n0_source.hpp"

#include "text_bidi_weak_state.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

#include <unicode/uchar.h>

namespace plainroot::render::prototype::source_impl {
namespace {

constexpr std::size_t kBracketStackCapacity = 63;
constexpr std::uint8_t kLeftMask = 1U;
constexpr std::uint8_t kRightMask = 2U;
constexpr std::size_t kNoIndex = std::numeric_limits<std::size_t>::max();

struct OpenBracket final {
  std::uint32_t byte_offset = 0;
  UChar32 expected_close = 0;
  std::uint32_t prefix_left = 0;
  std::uint32_t prefix_right = 0;
  std::uint32_t preceding_raw_strong_offset = 0;
  std::int8_t preceding_raw_strong_type = 0;
  bool has_preceding_raw_strong = false;
};

struct BracketPair final {
  std::uint32_t open_offset = 0;
  std::uint32_t close_offset = 0;
  std::uint32_t preceding_raw_strong_offset = 0;
  std::uint8_t enclosed_strong_mask = 0;
  std::int8_t preceding_raw_strong_type = 0;
  bool has_preceding_raw_strong = false;
};

UChar32 normalized_close(UChar32 codepoint) {
  return codepoint == 0x232A ? 0x3009 : codepoint;
}

UBidiPairedBracketType paired_bracket_type(UChar32 codepoint) {
  switch (codepoint) {
  case U'(':
  case U'[':
  case U'{':
    return U_BPT_OPEN;
  case U')':
  case U']':
  case U'}':
    return U_BPT_CLOSE;
  default:
    if (codepoint <= 0x7f)
      return U_BPT_NONE;
    return static_cast<UBidiPairedBracketType>(u_getIntPropertyValue(
        codepoint, UCHAR_BIDI_PAIRED_BRACKET_TYPE));
  }
}

std::uint8_t strong_mask(std::int8_t type) {
  if (type == U_LEFT_TO_RIGHT)
    return kLeftMask;
  if (type == U_RIGHT_TO_LEFT || type == U_EUROPEAN_NUMBER ||
      type == U_ARABIC_NUMBER)
    return kRightMask;
  return 0;
}

std::int8_t mask_type(std::uint8_t mask) {
  return mask == kLeftMask ? static_cast<std::int8_t>(U_LEFT_TO_RIGHT)
                           : static_cast<std::int8_t>(U_RIGHT_TO_LEFT);
}

class StrongBracketTree final {
public:
  explicit StrongBracketTree(std::size_t endpoint_count) {
    while (leaf_count_ < endpoint_count)
      leaf_count_ *= 2;
    tree_.assign(leaf_count_ * 2, 0);
  }

  void update(std::size_t index, std::int8_t type) {
    std::size_t node = leaf_count_ + index;
    tree_[node] = strong_mask(type);
    while (node > 1) {
      node /= 2;
      tree_[node] =
          static_cast<std::uint8_t>(tree_[node * 2] | tree_[node * 2 + 1]);
    }
  }

  std::size_t rightmost_strong_before(std::size_t end) const {
    return rightmost_strong_before(1, 0, leaf_count_, end);
  }

  std::int8_t type_at(std::size_t index) const {
    if (index >= leaf_count_)
      return 0;
    return mask_type(tree_[leaf_count_ + index]);
  }

private:
  std::size_t rightmost_strong_before(std::size_t node, std::size_t begin,
                                      std::size_t end,
                                      std::size_t limit) const {
    if (begin >= limit || tree_[node] == 0)
      return kNoIndex;
    if (end - begin == 1)
      return begin;
    const std::size_t middle = begin + (end - begin) / 2;
    const auto right =
        rightmost_strong_before(node * 2 + 1, middle, end, limit);
    return right != kNoIndex
               ? right
               : rightmost_strong_before(node * 2, begin, middle, limit);
  }

  std::size_t leaf_count_ = 1;
  std::vector<std::uint8_t> tree_;
};

} // namespace

struct BidiN0SourceBuilder::Impl final {
  explicit Impl(std::uint32_t byte_length, std::uint8_t level)
      : paragraph_level(level),
        strong_blocks(static_cast<std::size_t>(byte_length /
                                               kBidiWeakCheckpointStrideBytes) +
                      1) {}

  void add_strong_range(std::uint32_t start, std::uint32_t end,
                        std::int8_t type) {
    const auto direction = strong_mask(type);
    if (direction == 0 || start >= end)
      return;
    const auto resolved_direction = mask_type(direction);
    const std::uint32_t first_block = start / kBidiWeakCheckpointStrideBytes;
    const std::uint32_t last_block = (end - 1) / kBidiWeakCheckpointStrideBytes;
    for (std::uint32_t block_index = first_block; block_index <= last_block;
         ++block_index) {
      auto &block = strong_blocks[block_index];
      const std::uint32_t block_start =
          block_index * kBidiWeakCheckpointStrideBytes;
      const auto block_end = static_cast<std::uint32_t>(
          std::min<std::uint64_t>(static_cast<std::uint64_t>(block_start) +
                                      kBidiWeakCheckpointStrideBytes,
                                  std::numeric_limits<std::uint32_t>::max()));
      const std::uint32_t range_start = std::max(start, block_start);
      const std::uint32_t range_end = std::min(end, block_end);
      if (!block.has_strong) {
        block.first_source_byte_offset = range_start;
        block.first_type = resolved_direction;
        block.has_strong = true;
      }
      block.last_source_byte_offset = range_end - 1;
      block.last_type = resolved_direction;
    }
  }

  void add_weak_patch(const detail::BidiWeakTypePatch &patch,
                      std::uint32_t codepoint_count) {
    if (codepoint_count == 0)
      return;
    const auto direction = strong_mask(patch.type);
    if (strong_range_tracking_enabled) {
      add_strong_range(patch.source_byte_start, patch.source_byte_end,
                       patch.type);
      if (direction == kLeftMask)
        prefix_left += codepoint_count;
      else if (direction == kRightMask)
        prefix_right += codepoint_count;
    }
    if (direction != 0) {
      raw_previous_strong_offset = patch.source_byte_end - 1;
      raw_previous_strong_type = mask_type(direction);
      has_raw_previous_strong = true;
    }
  }

  void disable(BidiWeakN0IndexStatus reason) {
    status = reason;
    disabled = true;
    pairs.clear();
    open_stack_size = 0;
  }

  void consume(std::uint32_t codepoint, std::uint32_t byte_start,
               detail::BidiN0WeakStateSnapshot state_before,
               bool pending_et_after,
               const detail::BidiWeakStepResult &step) {
    if (disabled)
      return;

    std::uint32_t et_count = pending_et_codepoint_count;
    if (state_before.pending_et_run && !pending_et_after)
      pending_et_codepoint_count = 0;

    for (std::uint8_t i = 0; i < step.weak_patch_count; ++i) {
      const auto &patch = step.weak_patches[i];
      const std::uint32_t codepoint_count =
          state_before.pending_et_run &&
                  patch.source_byte_start ==
                      state_before.pending_et_start_byte_offset
              ? et_count
              : 1;
      add_weak_patch(patch, codepoint_count);
    }

    if (step.weak_input_type == U_EUROPEAN_NUMBER_TERMINATOR &&
        pending_et_after) {
      if (!state_before.pending_et_run)
        pending_et_codepoint_count = 0;
      ++pending_et_codepoint_count;
    }

    if (step.explicit_result.removed_from_implicit ||
        step.explicit_result.original_type != U_OTHER_NEUTRAL ||
        step.explicit_result.effective_type != U_OTHER_NEUTRAL)
      return;

    const auto bracket_type =
        paired_bracket_type(static_cast<UChar32>(codepoint));
    if (bracket_type == U_BPT_OPEN) {
      /* The per-block strong-direction index is only used to resolve matched
       * bracket pairs. Before the first opener, keep just the preceding strong
       * type needed by N0's fallback rule. Prefix counts start at the first
       * opener because only directions between an opener and its matching
       * closer contribute to the enclosed-direction check. */
      strong_range_tracking_enabled = true;
      if (open_stack_size == open_stack.size()) {
        disable(BidiWeakN0IndexStatus::bracket_stack_limit_reached);
        return;
      }
      open_stack[open_stack_size++] = {
          byte_start,
          u_getBidiPairedBracket(static_cast<UChar32>(codepoint)),
          prefix_left,
          prefix_right,
          raw_previous_strong_offset,
          raw_previous_strong_type,
          has_raw_previous_strong};
      return;
    }
    if (bracket_type != U_BPT_CLOSE)
      return;

    const UChar32 close = normalized_close(static_cast<UChar32>(codepoint));
    std::size_t matching = kNoIndex;
    for (std::size_t i = open_stack_size; i > 0; --i) {
      if (normalized_close(open_stack[i - 1].expected_close) == close) {
        matching = i - 1;
        break;
      }
    }
    if (matching == kNoIndex)
      return;
    if (pairs.size() == kBidiWeakN0MaximumBracketPairs) {
      disable(BidiWeakN0IndexStatus::pair_limit_reached);
      return;
    }

    const auto &open = open_stack[matching];
    std::uint8_t enclosed = 0;
    if (prefix_left > open.prefix_left)
      enclosed |= kLeftMask;
    if (prefix_right > open.prefix_right)
      enclosed |= kRightMask;
    /* N0 leaves a pair unchanged when its contents contain no strong type.
     * The surrounding neutral-resolution pass handles both brackets in that
     * case, so retaining every such pair only grows the index without
     * changing the result. This matters for long punctuation-heavy lines. */
    if (enclosed == 0) {
      open_stack_size = matching;
      return;
    }
    pairs.push_back({open.byte_offset, byte_start,
                     open.preceding_raw_strong_offset, enclosed,
                     open.preceding_raw_strong_type,
                     open.has_preceding_raw_strong});
    open_stack_size = matching;
  }

  void consume_strong_run(std::uint32_t source_byte_start,
                          std::uint32_t source_byte_end,
                          std::int8_t resolved_type,
                          std::uint32_t codepoint_count) {
    if (disabled || source_byte_start >= source_byte_end ||
        codepoint_count == 0)
      return;

    const auto direction = strong_mask(resolved_type);
    if (strong_range_tracking_enabled) {
      add_strong_range(source_byte_start, source_byte_end, resolved_type);
      if (direction == kLeftMask)
        prefix_left += codepoint_count;
      else if (direction == kRightMask)
        prefix_right += codepoint_count;
    }
    if (direction != 0) {
      raw_previous_strong_offset = source_byte_end - 1;
      raw_previous_strong_type = mask_type(direction);
      has_raw_previous_strong = true;
    }
  }

  void finish_pending(detail::BidiN0WeakStateSnapshot state_before,
                      const detail::BidiWeakStepResult &step) {
    if (disabled)
      return;
    for (std::uint8_t i = 0; i < step.weak_patch_count; ++i) {
      const auto &patch = step.weak_patches[i];
      const std::uint32_t count =
          state_before.pending_et_run &&
                  patch.source_byte_start ==
                      state_before.pending_et_start_byte_offset
              ? pending_et_codepoint_count
              : 1;
      add_weak_patch(patch, count);
    }
    pending_et_codepoint_count = 0;
  }

  void finish(BidiWeakIndex *index) {
    if (index == nullptr)
      return;
    index->n0_index_status = status;
    index->resolved_brackets.clear();
    index->strong_blocks.clear();
    if (disabled || pairs.empty())
      return;

    std::sort(pairs.begin(), pairs.end(),
              [](const BracketPair &left, const BracketPair &right) {
                return left.open_offset < right.open_offset;
              });
    std::vector<std::uint32_t> endpoints;
    endpoints.reserve(pairs.size() * 2);
    for (const auto &pair : pairs) {
      endpoints.push_back(pair.open_offset);
      endpoints.push_back(pair.close_offset);
    }
    std::sort(endpoints.begin(), endpoints.end());
    StrongBracketTree directions(endpoints.size());
    const std::uint8_t embedding =
        (paragraph_level & 1U) == 0 ? kLeftMask : kRightMask;
    const std::uint8_t opposite =
        embedding == kLeftMask ? kRightMask : kLeftMask;
    const std::int8_t embedding_type = mask_type(embedding);
    const std::int8_t opposite_type = mask_type(opposite);
    index->resolved_brackets.reserve(pairs.size() * 2);

    for (const auto &pair : pairs) {
      const auto open_it = std::lower_bound(endpoints.begin(), endpoints.end(),
                                            pair.open_offset);
      const auto close_it = std::lower_bound(endpoints.begin(), endpoints.end(),
                                             pair.close_offset);
      if (open_it == endpoints.end() || close_it == endpoints.end())
        continue;
      const auto open_index =
          static_cast<std::size_t>(open_it - endpoints.begin());
      const auto close_index =
          static_cast<std::size_t>(close_it - endpoints.begin());

      std::int8_t resolved = 0;
      bool has_resolution = false;
      if ((pair.enclosed_strong_mask & embedding) != 0) {
        resolved = embedding_type;
        has_resolution = true;
      } else if ((pair.enclosed_strong_mask & opposite) != 0) {
        const auto preceding_index =
            directions.rightmost_strong_before(open_index);
        std::uint32_t preceding_offset = 0;
        std::int8_t preceding_type = embedding_type;
        bool has_preceding = false;
        if (preceding_index != kNoIndex) {
          preceding_offset = endpoints[preceding_index];
          preceding_type = directions.type_at(preceding_index);
          has_preceding = true;
        }
        if (pair.has_preceding_raw_strong &&
            (!has_preceding ||
             pair.preceding_raw_strong_offset > preceding_offset)) {
          preceding_offset = pair.preceding_raw_strong_offset;
          preceding_type = pair.preceding_raw_strong_type;
          has_preceding = true;
        }
        const auto preceding_direction =
            has_preceding ? strong_mask(preceding_type) : embedding;
        resolved =
            preceding_direction == opposite ? opposite_type : embedding_type;
        has_resolution = true;
      }
      if (!has_resolution)
        continue;

      directions.update(open_index, resolved);
      directions.update(close_index, resolved);
      index->resolved_brackets.push_back({pair.open_offset, resolved});
      index->resolved_brackets.push_back({pair.close_offset, resolved});
    }

    std::sort(index->resolved_brackets.begin(), index->resolved_brackets.end(),
              [](const BidiWeakResolvedBracket &left,
                 const BidiWeakResolvedBracket &right) {
                return left.source_byte_offset < right.source_byte_offset;
              });
    if (!index->resolved_brackets.empty()) {
      index->strong_blocks = std::move(strong_blocks);
    } else {
      std::vector<BidiWeakResolvedBracket>().swap(index->resolved_brackets);
    }
  }

  std::uint8_t paragraph_level = 0;
  std::array<OpenBracket, kBracketStackCapacity> open_stack{};
  std::size_t open_stack_size = 0;
  std::vector<BracketPair> pairs;
  std::vector<BidiWeakStrongBlock> strong_blocks;
  std::uint32_t prefix_left = 0;
  std::uint32_t prefix_right = 0;
  std::uint32_t raw_previous_strong_offset = 0;
  std::int8_t raw_previous_strong_type = 0;
  std::uint32_t pending_et_codepoint_count = 0;
  bool strong_range_tracking_enabled = false;
  bool has_raw_previous_strong = false;
  bool disabled = false;
  BidiWeakN0IndexStatus status = BidiWeakN0IndexStatus::complete;
};

BidiN0SourceBuilder::BidiN0SourceBuilder(std::uint32_t source_byte_length,
                                         std::uint8_t paragraph_level)
    : impl_(std::make_unique<Impl>(source_byte_length, paragraph_level)) {}
BidiN0SourceBuilder::~BidiN0SourceBuilder() = default;
BidiN0SourceBuilder::BidiN0SourceBuilder(BidiN0SourceBuilder &&) noexcept =
    default;
BidiN0SourceBuilder &
BidiN0SourceBuilder::operator=(BidiN0SourceBuilder &&) noexcept = default;

void BidiN0SourceBuilder::consume(std::uint32_t codepoint,
                                  std::uint32_t source_byte_start,
                                  std::uint32_t,
                                  detail::BidiN0WeakStateSnapshot state_before,
                                  bool pending_et_after,
                                  const detail::BidiWeakStepResult &step) {
  impl_->consume(codepoint, source_byte_start, state_before, pending_et_after,
                 step);
}

void BidiN0SourceBuilder::consume_strong_run(
    std::uint32_t source_byte_start, std::uint32_t source_byte_end,
    std::int8_t resolved_type, std::uint32_t codepoint_count) {
  impl_->consume_strong_run(source_byte_start, source_byte_end, resolved_type,
                            codepoint_count);
}

void BidiN0SourceBuilder::finish_pending(
    detail::BidiN0WeakStateSnapshot state_before,
    const detail::BidiWeakStepResult &step) {
  impl_->finish_pending(state_before, step);
}

void BidiN0SourceBuilder::finish(BidiWeakIndex *index) { impl_->finish(index); }

} // namespace plainroot::render::prototype::source_impl
