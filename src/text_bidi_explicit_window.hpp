#ifndef PLAINROOT_RENDER_TEXT_BIDI_EXPLICIT_WINDOW_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_EXPLICIT_WINDOW_HPP

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace plainroot::render::prototype {

inline constexpr std::size_t kBidiExplicitWindowMaximumBytes = 64 * 1024;

enum class BidiExplicitWindowStatus {
  ok,
  invalid_request,
  invalid_utf8,
  paragraph_separator,
  unsupported_fsi,
  resource_limit,
};

struct BidiExplicitWindowItem final {
  std::uint32_t source_byte_offset = 0;
  std::uint32_t codepoint = 0;
  std::uint8_t explicit_level = 0;
  std::int8_t original_bidi_type = 0;
  std::int8_t explicit_bidi_type = 0;
  bool removed_from_implicit = false;
};

struct BidiExplicitWindow final {
  BidiExplicitWindowStatus status = BidiExplicitWindowStatus::invalid_request;
  std::uint8_t paragraph_level = 0;
  std::uint64_t source_bytes_scanned = 0;
  std::size_t retained_capacity_bytes = 0;
  std::vector<BidiExplicitWindowItem> items;
};

/* Prototype of the UAX #9 paragraph-level X1-X9 pass. The paragraph bytes are
 * borrowed and rescanned; only the requested bounded UTF-8 window is retained.
 * FSI is reported as unsupported until its first-strong direction can be
 * indexed without rescanning overlapping suffixes. */
BidiExplicitWindowStatus resolve_bidi_explicit_window(
    std::string_view paragraph_utf8, std::uint32_t paragraph_direction,
    std::size_t window_byte_offset, std::size_t window_byte_length,
    BidiExplicitWindow *result) noexcept;

}  // namespace plainroot::render::prototype

#endif
