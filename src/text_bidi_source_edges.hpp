#ifndef PLAINROOT_RENDER_TEXT_BIDI_SOURCE_EDGES_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_SOURCE_EDGES_HPP

#include "text_bidi_source.hpp"
#include "text_bidi_source_full_fallback.hpp"
#include "text_bidi_weak_window.hpp"

#include <cstdint>

namespace plainroot::render::prototype::detail {

struct BidiSourceWindowEdges final {
  bool has_preceding_level = false;
  std::uint32_t preceding_resolved_level = 0;
  bool has_following_level = false;
  std::uint32_t following_resolved_level = 0;
  std::uint64_t source_bytes_scanned = 0;
  std::uint64_t source_bytes_read = 0;
};

BidiExplicitWindowStatus resolve_bidi_source_window_edges(
    const BidiParagraphSource& source, const BidiWeakIndex& index,
    const BidiFullFallbackSourceAnalysis* full_fallback,
    std::uint32_t window_start, std::uint32_t window_end,
    BidiSourceWindowEdges* edges);

}  // namespace plainroot::render::prototype::detail

#endif
