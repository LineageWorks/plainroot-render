#include "text_bidi_source_order.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <vector>

#include <unicode/uchar.h>

namespace plainroot::render::prototype::detail {
namespace {

std::uint32_t utf8_length(std::uint32_t codepoint) noexcept {
  if (codepoint <= 0x7f)
    return 1;
  if (codepoint <= 0x7ff)
    return 2;
  if (codepoint <= 0xffff)
    return 3;
  if (codepoint <= 0x10ffff)
    return 4;
  return 0;
}

bool apply_l1_resets(const BidiExplicitWindow &window,
                     std::uint64_t paragraph_byte_length,
                     std::vector<std::uint8_t> *levels) noexcept {
  if (levels == nullptr || levels->size() != window.items.size())
    return false;

  bool reset_preceding_whitespace =
      !window.items.empty() &&
      static_cast<std::uint64_t>(window.items.back().source_byte_offset) +
              utf8_length(window.items.back().codepoint) ==
          paragraph_byte_length;
  for (std::size_t index = window.items.size(); index > 0; --index) {
    const auto &item = window.items[index - 1];
    const auto type = static_cast<UCharDirection>(item.original_bidi_type);
    if (type == U_BLOCK_SEPARATOR || type == U_SEGMENT_SEPARATOR) {
      (*levels)[index - 1] = window.paragraph_level;
      reset_preceding_whitespace = true;
    } else if (type == U_WHITE_SPACE_NEUTRAL) {
      if (reset_preceding_whitespace)
        (*levels)[index - 1] = window.paragraph_level;
    } else if (!item.removed_from_implicit) {
      reset_preceding_whitespace = false;
    }
  }
  return true;
}

} // namespace

bool build_bidi_source_visual_runs(
    const BidiExplicitWindow &window, std::uint64_t paragraph_byte_length,
    std::vector<BidiSourceVisualRun> *visual_runs) noexcept {
  if (visual_runs == nullptr || window.status != BidiExplicitWindowStatus::ok ||
      (window.paragraph_level != 0 && window.paragraph_level != 1))
    return false;
  visual_runs->clear();

  try {
    std::vector<std::uint8_t> levels;
    levels.reserve(window.items.size());
    std::uint64_t previous_byte_end = 0;
    bool have_previous_item = false;
    for (const auto &item : window.items) {
      const auto item_byte_end =
          static_cast<std::uint64_t>(item.source_byte_offset) +
          utf8_length(item.codepoint);
      if (item.resolved_level > 125 || utf8_length(item.codepoint) == 0 ||
          item.source_byte_offset >= paragraph_byte_length ||
          (have_previous_item &&
           item.source_byte_offset != previous_byte_end) ||
          item_byte_end > paragraph_byte_length)
        return false;
      levels.push_back(item.resolved_level);
      previous_byte_end = item_byte_end;
      have_previous_item = true;
    }
    if (!apply_l1_resets(window, paragraph_byte_length, &levels))
      return false;

    std::vector<BidiSourceVisualRun> logical_runs;
    logical_runs.reserve(window.items.size());
    for (std::size_t index = 0; index < window.items.size(); ++index) {
      const auto &item = window.items[index];
      const auto byte_length = utf8_length(item.codepoint);
      const std::uint32_t byte_end = item.source_byte_offset + byte_length;
      if (byte_end > paragraph_byte_length)
        return false;
      if (item.removed_from_implicit)
        continue;
      if (!logical_runs.empty() &&
          logical_runs.back().level == levels[index]) {
        /* X9-removed controls do not affect run levels. Extending to the next
         * retained item also keeps their source bytes inside the run range. */
        logical_runs.back().byte_end = byte_end;
      } else {
        const auto run_start = logical_runs.empty()
                                   ? window.items.front().source_byte_offset
                                   : logical_runs.back().byte_end;
        logical_runs.push_back(
            {run_start, byte_end, levels[index]});
      }
    }

    if (logical_runs.empty()) {
      if (window.items.empty())
        return false;
      logical_runs.push_back({window.items.front().source_byte_offset,
                              static_cast<std::uint32_t>(previous_byte_end),
                              window.paragraph_level});
    } else {
      /* Controls after the final retained item are part of its source range. */
      logical_runs.back().byte_end =
          static_cast<std::uint32_t>(previous_byte_end);
    }

    std::vector<std::size_t> order(logical_runs.size());
    std::iota(order.begin(), order.end(), 0);
    if (!order.empty()) {
      std::uint8_t maximum_level = 0;
      for (const auto &run : logical_runs) {
        maximum_level = std::max(maximum_level, run.level);
      }
      /* Explicit embedding changes are rejected by the source analysis, so
       * paragraph levels are 0 or 1 and the lowest odd level is always 1.
       * Retain that global threshold even if this bounded window contains no
       * odd-level item; it can be a slice of a paragraph-level reversal. */
      for (int level = maximum_level; level >= 1; --level) {
        std::size_t begin = 0;
        while (begin < order.size()) {
          while (begin < order.size() &&
                 logical_runs[order[begin]].level < level)
            ++begin;
          std::size_t end = begin;
          while (end < order.size() && logical_runs[order[end]].level >= level)
            ++end;
          std::reverse(order.begin() + static_cast<std::ptrdiff_t>(begin),
                       order.begin() + static_cast<std::ptrdiff_t>(end));
          begin = end;
        }
      }
    }

    visual_runs->reserve(order.size());
    for (const auto logical_index : order)
      visual_runs->push_back(logical_runs[logical_index]);
  } catch (...) {
    visual_runs->clear();
    return false;
  }
  return true;
}

} // namespace plainroot::render::prototype::detail
