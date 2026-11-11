#ifndef PLAINROOT_RENDER_TEXT_BIDI_EXPLICIT_WINDOW_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_EXPLICIT_WINDOW_HPP

#include <cstddef>
#include <cstdint>
#include <array>
#include <string_view>
#include <vector>

namespace plainroot::render::prototype {

inline constexpr std::size_t kBidiExplicitWindowMaximumBytes = 64 * 1024;
inline constexpr std::uint32_t kBidiExplicitCheckpointStrideBytes = 64 * 1024;
inline constexpr std::uint8_t kBidiExplicitMaximumLevel = 125;
inline constexpr std::size_t kBidiExplicitStackCapacity =
    kBidiExplicitMaximumLevel + 1;

enum class BidiExplicitWindowStatus {
  ok,
  invalid_request,
  invalid_utf8,
  paragraph_separator,
  unsupported_fsi,
  unsupported_isolates,
  unsupported_embedding_levels,
  resource_limit,
  source_read_failed,
  cancelled,
  source_changed,
  stale_source,
};

struct BidiExplicitWindowItem final {
  std::uint32_t source_byte_offset = 0;
  std::uint32_t codepoint = 0;
  std::uint8_t explicit_level = 0;
  /* Final after the weak, neutral, and implicit passes. The explicit-only
   * window API leaves this equal to explicit_level. */
  std::uint8_t resolved_level = 0;
  std::int8_t original_bidi_type = 0;
  std::int8_t explicit_bidi_type = 0;
  std::int8_t weak_bidi_type = 0;
  bool removed_from_implicit = false;
  /* W1-W7 result before N0 paired-bracket and N1/N2 neutral resolution. */
  std::int8_t weak_resolved_bidi_type = 0;
};

struct BidiExplicitWindow final {
  BidiExplicitWindowStatus status = BidiExplicitWindowStatus::invalid_request;
  std::uint8_t paragraph_level = 0;
  std::uint64_t source_bytes_scanned = 0;
  std::uint64_t source_bytes_read = 0;
  std::size_t retained_capacity_bytes = 0;
  std::vector<BidiExplicitWindowItem> items;
};

enum class BidiExplicitOverride : std::uint8_t {
  neutral,
  left_to_right,
  right_to_left,
};

struct BidiExplicitStackEntry final {
  std::uint8_t level = 0;
  BidiExplicitOverride override = BidiExplicitOverride::neutral;
  bool isolate = false;
};

struct BidiExplicitState final {
  std::array<BidiExplicitStackEntry, kBidiExplicitStackCapacity> stack{};
  std::uint32_t stack_size = 1;
  std::uint32_t overflow_isolate_count = 0;
  std::uint32_t overflow_embedding_count = 0;
  std::uint32_t valid_isolate_count = 0;
};

struct BidiExplicitCheckpoint final {
  std::uint32_t source_byte_offset = 0;
  BidiExplicitState state{};
};

struct BidiExplicitIndex final {
  BidiExplicitWindowStatus status = BidiExplicitWindowStatus::invalid_request;
  const char* borrowed_source = nullptr;
  std::size_t source_byte_length = 0;
  std::uint8_t paragraph_level = 0;
  std::uint32_t checkpoint_stride_bytes = 0;
  std::uint64_t source_bytes_scanned = 0;
  std::size_t retained_capacity_bytes = 0;
  std::vector<BidiExplicitCheckpoint> checkpoints;
};

/* Prototype of the UAX #9 paragraph-level X1-X9 pass. The paragraph bytes are
 * borrowed and rescanned; only the requested bounded UTF-8 window is retained.
 * FSI is reported as unsupported until its enclosed first-strong direction
 * can be resolved. */
BidiExplicitWindowStatus resolve_bidi_explicit_window(
    std::string_view paragraph_utf8, std::uint32_t paragraph_direction,
    std::size_t window_byte_offset, std::size_t window_byte_length,
    BidiExplicitWindow *result) noexcept;

/* Build bounded explicit-direction checkpoints for a complete paragraph.
 * The borrowed UTF-8 bytes must remain unchanged and at the same address until
 * the index is discarded. Checkpoints are private prototype state, not a
 * complete Unicode bidi summary; FSI is rejected. */
BidiExplicitWindowStatus build_bidi_explicit_index(
    std::string_view paragraph_utf8, std::uint32_t paragraph_direction,
    BidiExplicitIndex *result) noexcept;

/* Resolve one bounded window by replaying explicit state from the nearest
 * checkpoint. The paragraph must match the index's borrowed source identity. */
BidiExplicitWindowStatus resolve_bidi_explicit_window(
    const BidiExplicitIndex& index, std::string_view paragraph_utf8,
    std::size_t window_byte_offset, std::size_t window_byte_length,
    BidiExplicitWindow *result) noexcept;

}  // namespace plainroot::render::prototype

#endif
