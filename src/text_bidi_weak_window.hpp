#ifndef PLAINROOT_RENDER_TEXT_BIDI_WEAK_WINDOW_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_WEAK_WINDOW_HPP

#include "text_bidi_explicit_window.hpp"
#include "text_bidi_source.hpp"
#include "text_bidi_weak_state.hpp"

#include <vector>

namespace plainroot::render::prototype {

inline constexpr std::uint32_t kBidiWeakCheckpointStrideBytes = 64 * 1024;
inline constexpr std::size_t kBidiWeakN0MaximumParagraphBytes = 256 * 1024;
/* Only matched pairs with a strong type inside need retained N0 metadata.
 * Pairs containing no strong type remain for ordinary neutral resolution. */
inline constexpr std::size_t kBidiWeakN0MaximumBracketPairs = 1024 * 1024;

enum class BidiWeakN0IndexStatus {
  complete,
  pair_limit_reached,
  bracket_stack_limit_reached,
};

struct BidiWeakResolvedBracket final {
  std::uint32_t source_byte_offset = 0;
  std::int8_t type = 0;
};

struct BidiWeakStrongBlock final {
  std::uint32_t first_source_byte_offset = 0;
  std::uint32_t last_source_byte_offset = 0;
  std::int8_t first_type = 0;
  std::int8_t last_type = 0;
  bool has_strong = false;
};

struct BidiWeakCheckpoint final {
  std::uint32_t source_byte_offset = 0;
  detail::BidiWeakPassState state{};
};

struct BidiWeakTerminatorRun final {
  std::uint32_t source_byte_start = 0;
  std::uint32_t source_byte_end = 0;
  std::int8_t resolved_type = 0;
};

struct BidiWeakNeutralRun final {
  std::uint32_t source_byte_start = 0;
  std::uint32_t source_byte_end = 0;
  std::int8_t resolved_type = 0;
};

struct BidiWeakIndex final {
  BidiExplicitWindowStatus status = BidiExplicitWindowStatus::invalid_request;
  const char* borrowed_source = nullptr;
  std::size_t source_byte_length = 0;
  std::uint64_t source_identity = 0;
  std::uint64_t source_revision = 0;
  std::uint8_t paragraph_level = 0;
  std::uint32_t checkpoint_stride_bytes = 0;
  std::uint64_t source_bytes_scanned = 0;
  std::uint64_t source_bytes_read = 0;
  std::size_t retained_capacity_bytes = 0;
  BidiWeakN0IndexStatus n0_index_status = BidiWeakN0IndexStatus::complete;
  std::vector<BidiWeakCheckpoint> checkpoints;
  std::vector<BidiWeakTerminatorRun> long_terminator_runs;
  std::vector<BidiWeakNeutralRun> long_neutral_runs;
  std::vector<BidiWeakResolvedBracket> resolved_brackets;
  std::vector<BidiWeakStrongBlock> strong_blocks;
};

/* Apply W1-W7 and supported neutral resolution to one bounded output window.
 * Complete paragraphs up to kBidiWeakN0MaximumParagraphBytes also receive N0
 * paired-bracket processing before N1/N2. File-backed indexes retain bounded
 * paired-bracket metadata up to kBidiWeakN0MaximumBracketPairs; if this limit
 * or the UAX #9 bracket-stack limit is reached, the index reports that N0 was
 * skipped and still provides its W/N checkpoint behavior. Isolates and changed
 * explicit levels are rejected; visual ordering and shaping remain outside
 * this prototype. */
BidiExplicitWindowStatus resolve_bidi_weak_types_window(
    std::string_view paragraph_utf8, std::uint32_t paragraph_direction,
    std::size_t window_byte_offset, std::size_t window_byte_length,
    BidiExplicitWindow *result) noexcept;

/* Build weak and neutral-rule checkpoints over an immutable borrowed
 * paragraph. Isolates and changed explicit levels remain unsupported. */
BidiExplicitWindowStatus build_bidi_weak_index(
    std::string_view paragraph_utf8, std::uint32_t paragraph_direction,
    BidiWeakIndex *result) noexcept;

/* Resolve a bounded window from the nearest weak-state checkpoint. A query may
 * scan beyond its end to finish a weak sequence that intersects the window. */
BidiExplicitWindowStatus resolve_bidi_weak_types_window(
    const BidiWeakIndex& index, std::string_view paragraph_utf8,
    std::size_t window_byte_offset, std::size_t window_byte_length,
    BidiExplicitWindow *result) noexcept;

/* Analyze a caller-owned immutable byte source through bounded random reads.
 * identity and revision must remain stable for the entire call. The source
 * callback must report source_changed when the bytes cease to match them. */
BidiExplicitWindowStatus resolve_bidi_weak_types_window(
    const detail::BidiParagraphSource& paragraph,
    std::uint32_t paragraph_direction, std::uint32_t window_byte_offset,
    std::uint32_t window_byte_length, BidiExplicitWindow *result) noexcept;

/* Build a checkpoint index without materializing the paragraph. The returned
 * index is valid only for the source's identity, revision, and byte length. */
BidiExplicitWindowStatus build_bidi_weak_index(
    const detail::BidiParagraphSource& paragraph,
    std::uint32_t paragraph_direction, BidiWeakIndex *result) noexcept;

/* Resolve a bounded range from a checkpoint, rejecting stale source versions.
 */
BidiExplicitWindowStatus resolve_bidi_weak_types_window(
    const BidiWeakIndex& index, const detail::BidiParagraphSource& paragraph,
    std::uint32_t window_byte_offset, std::uint32_t window_byte_length,
    BidiExplicitWindow *result) noexcept;

}  // namespace plainroot::render::prototype

#endif
