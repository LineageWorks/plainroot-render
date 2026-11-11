#include "text_bidi_n0.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include <unicode/uchar.h>

namespace plainroot::render::prototype::detail {
namespace {

constexpr std::size_t kBracketStackCapacity = 63;
constexpr std::uint8_t kLeftMask = 1U;
constexpr std::uint8_t kRightMask = 2U;
constexpr std::size_t kNoIndex = std::numeric_limits<std::size_t>::max();

struct OpenBracket final {
  std::size_t item_index = 0;
  UChar32 expected_close = 0;
};

struct BracketPair final {
  std::size_t open_index = 0;
  std::size_t close_index = 0;
};

UChar32 normalize_closing_bracket(UChar32 codepoint) {
  // UAX #9 BD16 treats these two deprecated closing forms as equivalent.
  return codepoint == 0x232A ? 0x3009 : codepoint;
}

std::uint8_t strong_mask(std::int8_t type) {
  if (type == U_LEFT_TO_RIGHT) return kLeftMask;
  if (type == U_RIGHT_TO_LEFT || type == U_EUROPEAN_NUMBER ||
      type == U_ARABIC_NUMBER)
    return kRightMask;
  return 0;
}

bool is_neutral(std::int8_t type) {
  return type == U_OTHER_NEUTRAL || type == U_WHITE_SPACE_NEUTRAL ||
         type == U_SEGMENT_SEPARATOR || type == U_BLOCK_SEPARATOR;
}

class StrongDirectionTree final {
 public:
  explicit StrongDirectionTree(const std::vector<std::int8_t> &types) {
    while (leaf_count_ < types.size()) leaf_count_ *= 2;
    tree_.assign(leaf_count_ * 2, 0);
    for (std::size_t i = 0; i < types.size(); ++i)
      tree_[leaf_count_ + i] = strong_mask(types[i]);
    for (std::size_t i = leaf_count_ - 1; i != 0; --i)
      tree_[i] = static_cast<std::uint8_t>(tree_[i * 2] | tree_[i * 2 + 1]);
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

  std::uint8_t range_mask(std::size_t begin, std::size_t end) const {
    std::uint8_t mask = 0;
    begin += leaf_count_;
    end += leaf_count_;
    while (begin < end) {
      if ((begin & 1U) != 0) mask = static_cast<std::uint8_t>(mask | tree_[begin++]);
      if ((end & 1U) != 0) mask = static_cast<std::uint8_t>(mask | tree_[--end]);
      begin /= 2;
      end /= 2;
    }
    return mask;
  }

  std::size_t rightmost_strong_before(std::size_t end) const {
    return rightmost_strong_before(1, 0, leaf_count_, end);
  }

 private:
  std::size_t rightmost_strong_before(std::size_t node, std::size_t begin,
                                     std::size_t end,
                                     std::size_t limit) const {
    if (begin >= limit || tree_[node] == 0) return kNoIndex;
    if (end - begin == 1) return begin;
    const std::size_t middle = begin + (end - begin) / 2;
    const std::size_t from_right =
        rightmost_strong_before(node * 2 + 1, middle, end, limit);
    if (from_right != kNoIndex) return from_right;
    return rightmost_strong_before(node * 2, begin, middle, limit);
  }

  std::size_t leaf_count_ = 1;
  std::vector<std::uint8_t> tree_;
};

std::vector<BracketPair> find_bracket_pairs(
    const BidiExplicitWindow &paragraph) {
  std::array<OpenBracket, kBracketStackCapacity> stack{};
  std::size_t stack_size = 0;
  std::vector<BracketPair> pairs;
  pairs.reserve(paragraph.items.size() / 8);

  for (std::size_t i = 0; i < paragraph.items.size(); ++i) {
    const auto &item = paragraph.items[i];
    if (item.removed_from_implicit ||
        item.weak_resolved_bidi_type != U_OTHER_NEUTRAL)
      continue;

    const auto bracket_type = static_cast<UBidiPairedBracketType>(
        u_getIntPropertyValue(static_cast<UChar32>(item.codepoint),
                              UCHAR_BIDI_PAIRED_BRACKET_TYPE));
    if (bracket_type == U_BPT_OPEN) {
      if (stack_size == stack.size()) {
        // BD16 discards all pairs for the run when the 63-entry stack overflows.
        pairs.clear();
        return pairs;
      }
      stack[stack_size++] = {
          i, u_getBidiPairedBracket(static_cast<UChar32>(item.codepoint))};
      continue;
    }
    if (bracket_type != U_BPT_CLOSE) continue;

    const UChar32 closing = normalize_closing_bracket(
        static_cast<UChar32>(item.codepoint));
    std::size_t matching = kNoIndex;
    for (std::size_t candidate = stack_size; candidate > 0; --candidate) {
      if (normalize_closing_bracket(stack[candidate - 1].expected_close) ==
          closing) {
        matching = candidate - 1;
        break;
      }
    }
    if (matching == kNoIndex) continue;
    pairs.push_back({stack[matching].item_index, i});
    stack_size = matching;
  }

  std::sort(pairs.begin(), pairs.end(),
            [](const BracketPair &left, const BracketPair &right) {
              return left.open_index < right.open_index;
            });
  return pairs;
}

void resolve_bracket_pairs_n0(const BidiExplicitWindow &paragraph,
                              std::uint8_t embedding_level,
                              std::vector<std::int8_t> *types) {
  if (types == nullptr || types->size() != paragraph.items.size()) return;
  auto pairs = find_bracket_pairs(paragraph);
  StrongDirectionTree directions(*types);
  const std::uint8_t embedding =
      (embedding_level & 1U) == 0 ? kLeftMask : kRightMask;
  const std::uint8_t opposite =
      embedding == kLeftMask ? kRightMask : kLeftMask;
  const std::int8_t embedding_type =
      embedding == kLeftMask ? static_cast<std::int8_t>(U_LEFT_TO_RIGHT)
                             : static_cast<std::int8_t>(U_RIGHT_TO_LEFT);
  const std::int8_t opposite_type =
      opposite == kLeftMask ? static_cast<std::int8_t>(U_LEFT_TO_RIGHT)
                            : static_cast<std::int8_t>(U_RIGHT_TO_LEFT);

  for (const auto &pair : pairs) {
    const std::uint8_t enclosed =
        directions.range_mask(pair.open_index + 1, pair.close_index);
    std::int8_t resolved = 0;
    bool has_resolution = false;
    if ((enclosed & embedding) != 0) {
      resolved = embedding_type;
      has_resolution = true;
    } else if ((enclosed & opposite) != 0) {
      const std::size_t preceding =
          directions.rightmost_strong_before(pair.open_index);
      const std::uint8_t preceding_direction =
          preceding == kNoIndex
              ? embedding
              : strong_mask((*types)[preceding]);
      resolved = preceding_direction == opposite ? opposite_type
                                                  : embedding_type;
      has_resolution = true;
    }
    if (!has_resolution) continue;

    (*types)[pair.open_index] = resolved;
    (*types)[pair.close_index] = resolved;
    directions.update(pair.open_index, resolved);
    directions.update(pair.close_index, resolved);
  }
}

void resolve_neutral_sequences(const BidiExplicitWindow &paragraph,
                               std::uint8_t embedding_level,
                               std::vector<std::int8_t> *types) {
  if (types == nullptr || types->size() != paragraph.items.size()) return;
  const std::int8_t embedding = static_cast<std::int8_t>(
      (embedding_level & 1U) == 0 ? U_LEFT_TO_RIGHT : U_RIGHT_TO_LEFT);
  std::int8_t previous_strong = embedding;

  std::size_t offset = 0;
  while (offset < paragraph.items.size()) {
    const auto &item = paragraph.items[offset];
    if (item.removed_from_implicit) {
      ++offset;
      continue;
    }
    const auto type = (*types)[offset];
    if (!is_neutral(type)) {
      const auto mask = strong_mask(type);
      if (mask != 0)
        previous_strong = static_cast<std::int8_t>(
            mask == kLeftMask ? U_LEFT_TO_RIGHT : U_RIGHT_TO_LEFT);
      ++offset;
      continue;
    }

    const std::size_t neutral_start = offset;
    std::size_t next_strong_index = offset;
    std::int8_t next_strong = embedding;
    while (next_strong_index < paragraph.items.size()) {
      const auto &candidate = paragraph.items[next_strong_index];
      if (!candidate.removed_from_implicit) {
        const auto mask = strong_mask((*types)[next_strong_index]);
        if (mask != 0) {
          next_strong = static_cast<std::int8_t>(
              mask == kLeftMask ? U_LEFT_TO_RIGHT : U_RIGHT_TO_LEFT);
          break;
        }
      }
      ++next_strong_index;
    }

    const std::int8_t resolved = previous_strong == next_strong
                                     ? previous_strong
                                     : embedding;
    for (std::size_t i = neutral_start; i < next_strong_index; ++i) {
      if (!paragraph.items[i].removed_from_implicit &&
          is_neutral((*types)[i]))
        (*types)[i] = resolved;
    }
    offset = next_strong_index;
  }
}

}  // namespace

void resolve_bidi_n0_and_neutral_types(BidiExplicitWindow *paragraph) {
  if (paragraph == nullptr || paragraph->items.empty()) return;
  std::vector<std::int8_t> types;
  types.reserve(paragraph->items.size());
  for (const auto &item : paragraph->items)
    types.push_back(item.weak_resolved_bidi_type);

  resolve_bracket_pairs_n0(*paragraph, paragraph->paragraph_level, &types);
  resolve_neutral_sequences(*paragraph, paragraph->paragraph_level, &types);
  for (std::size_t i = 0; i < paragraph->items.size(); ++i) {
    if (!paragraph->items[i].removed_from_implicit)
      paragraph->items[i].weak_bidi_type = types[i];
  }
}

}  // namespace plainroot::render::prototype::detail
