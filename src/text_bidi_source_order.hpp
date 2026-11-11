#ifndef PLAINROOT_RENDER_TEXT_BIDI_SOURCE_ORDER_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_SOURCE_ORDER_HPP

#include "text_bidi_explicit_window.hpp"

#include <cstdint>
#include <vector>

namespace plainroot::render::prototype::detail {

struct BidiSourceVisualRun final {
  std::uint32_t byte_start = 0;
  std::uint32_t byte_end = 0;
  std::uint8_t level = 0;
};

/* Produce visual-order directional runs from resolved items in one bounded
 * source window. */
bool build_bidi_source_visual_runs(
    const BidiExplicitWindow &window, std::uint64_t paragraph_byte_length,
    std::vector<BidiSourceVisualRun> *visual_runs) noexcept;

} // namespace plainroot::render::prototype::detail

#endif
