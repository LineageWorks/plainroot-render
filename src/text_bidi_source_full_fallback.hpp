#ifndef PLAINROOT_RENDER_TEXT_BIDI_SOURCE_FULL_FALLBACK_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_SOURCE_FULL_FALLBACK_HPP

#include "text_bidi_source.hpp"
#include "text_bidi_source_order.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace plainroot::render::prototype::detail {

class BidiFullFallbackSourceAnalysis final {
public:
  BidiExplicitWindowStatus build(const BidiParagraphSource &source,
                                 std::uint32_t paragraph_direction);
  BidiExplicitWindowStatus
  resolve_window(std::uint32_t byte_offset, std::uint32_t byte_length,
                 std::vector<BidiSourceVisualRun> *visual_runs) const;

  std::uint8_t paragraph_level() const { return paragraph_level_; }
  std::uint64_t source_bytes_scanned() const { return source_bytes_scanned_; }
  std::uint64_t source_bytes_read() const { return source_bytes_read_; }
  std::size_t retained_capacity_bytes() const;

private:
  std::vector<char> utf8_;
  std::vector<BidiSourceVisualRun> visual_runs_;
  std::uint8_t paragraph_level_ = 0;
  std::uint64_t source_bytes_scanned_ = 0;
  std::uint64_t source_bytes_read_ = 0;
};

inline constexpr std::uint32_t kBidiFullFallbackSourceMaximumBytes = 256 * 1024;

} // namespace plainroot::render::prototype::detail

#endif
