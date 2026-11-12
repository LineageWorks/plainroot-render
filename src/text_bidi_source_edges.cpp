#include "text_bidi_source_edges.hpp"

#include "text_bidi_source_order.hpp"

#include <limits>
#include <vector>

namespace plainroot::render::prototype::detail {
namespace {

struct AdjacentCodepointRange final {
  bool exists = false;
  std::uint32_t byte_offset = 0;
  std::uint32_t byte_length = 0;
};

std::uint64_t saturated_add(std::uint64_t left,
                            std::uint64_t right) noexcept {
  if (right > std::numeric_limits<std::uint64_t>::max() - left)
    return std::numeric_limits<std::uint64_t>::max();
  return left + right;
}

BidiExplicitWindowStatus find_adjacent_codepoint_range(
    const BidiParagraphSource& source, std::uint32_t window_start,
    std::uint32_t window_end, bool preceding, AdjacentCodepointRange* range,
    std::uint64_t* bytes_read) {
  if (range == nullptr || bytes_read == nullptr || window_start > window_end ||
      window_end > source.byte_length)
    return BidiExplicitWindowStatus::invalid_request;
  *range = {};

  if (preceding) {
    for (std::uint32_t distance = 1;
         distance <= 4 && distance <= window_start; ++distance) {
      const std::uint32_t candidate = window_start - distance;
      bool boundary = false;
      const auto status = bidi_source_utf8_boundary(
          source, candidate, &boundary, bytes_read);
      if (status != BidiExplicitWindowStatus::ok) return status;
      if (boundary) {
        range->exists = true;
        range->byte_offset = candidate;
        range->byte_length = distance;
        return BidiExplicitWindowStatus::ok;
      }
    }
    if (window_start != 0) return BidiExplicitWindowStatus::invalid_utf8;
    return BidiExplicitWindowStatus::ok;
  }

  if (window_end == source.byte_length)
    return BidiExplicitWindowStatus::ok;
  for (std::uint32_t length = 1;
       length <= 4 && length <= source.byte_length - window_end; ++length) {
    bool boundary = false;
    const auto status = bidi_source_utf8_boundary(
        source, window_end + length, &boundary, bytes_read);
    if (status != BidiExplicitWindowStatus::ok) return status;
    if (boundary) {
      range->exists = true;
      range->byte_offset = window_end;
      range->byte_length = length;
      return BidiExplicitWindowStatus::ok;
    }
  }
  return BidiExplicitWindowStatus::invalid_utf8;
}

BidiExplicitWindowStatus resolve_adjacent_level(
    const BidiParagraphSource& source, const BidiWeakIndex& index,
    const BidiFullFallbackSourceAnalysis* full_fallback,
    const AdjacentCodepointRange& range, bool* has_level,
    std::uint32_t* resolved_level, BidiSourceWindowEdges* edges) {
  if (has_level == nullptr || resolved_level == nullptr || edges == nullptr)
    return BidiExplicitWindowStatus::invalid_request;
  *has_level = false;
  *resolved_level = 0;
  if (!range.exists) return BidiExplicitWindowStatus::ok;

  std::vector<BidiSourceVisualRun> runs;
  BidiExplicitWindowStatus status = BidiExplicitWindowStatus::ok;
  if (full_fallback != nullptr) {
    status = full_fallback->resolve_window(
        range.byte_offset, range.byte_length, &runs);
  } else {
    BidiExplicitWindow resolved;
    status = resolve_bidi_weak_types_window(
        index, source, range.byte_offset, range.byte_length, &resolved);
    edges->source_bytes_scanned = saturated_add(
        edges->source_bytes_scanned, resolved.source_bytes_scanned);
    edges->source_bytes_read = saturated_add(
        edges->source_bytes_read, resolved.source_bytes_read);
    if (status == BidiExplicitWindowStatus::ok &&
        !build_bidi_source_visual_runs(resolved, source.byte_length, &runs))
      status = BidiExplicitWindowStatus::resource_limit;
  }
  if (status != BidiExplicitWindowStatus::ok) return status;

  const std::uint32_t byte_end = range.byte_offset + range.byte_length;
  for (const auto& run : runs) {
    if (run.byte_start <= range.byte_offset && run.byte_end >= byte_end) {
      *has_level = true;
      *resolved_level = run.level;
      return BidiExplicitWindowStatus::ok;
    }
  }
  /* X9-removed formatting codepoints have no visual run and therefore do not
   * create a caret-affinity boundary by themselves. */
  return BidiExplicitWindowStatus::ok;
}

}  // namespace

BidiExplicitWindowStatus resolve_bidi_source_window_edges(
    const BidiParagraphSource& source, const BidiWeakIndex& index,
    const BidiFullFallbackSourceAnalysis* full_fallback,
    std::uint32_t window_start, std::uint32_t window_end,
    BidiSourceWindowEdges* edges) {
  if (edges == nullptr || window_start >= window_end ||
      window_end > source.byte_length)
    return BidiExplicitWindowStatus::invalid_request;
  *edges = {};
  auto status = validate_bidi_source(source);
  if (status != BidiExplicitWindowStatus::ok) return status;

  bool start_boundary = false;
  bool end_boundary = false;
  status = bidi_source_utf8_boundary(
      source, window_start, &start_boundary, &edges->source_bytes_read);
  if (status == BidiExplicitWindowStatus::ok)
    status = bidi_source_utf8_boundary(
        source, window_end, &end_boundary, &edges->source_bytes_read);
  if (status != BidiExplicitWindowStatus::ok) return status;
  if (!start_boundary || !end_boundary)
    return BidiExplicitWindowStatus::invalid_request;

  AdjacentCodepointRange preceding;
  AdjacentCodepointRange following;
  status = find_adjacent_codepoint_range(
      source, window_start, window_end, true, &preceding,
      &edges->source_bytes_read);
  if (status == BidiExplicitWindowStatus::ok)
    status = find_adjacent_codepoint_range(
        source, window_start, window_end, false, &following,
        &edges->source_bytes_read);

  if (status == BidiExplicitWindowStatus::ok)
    status = resolve_adjacent_level(
        source, index, full_fallback, preceding,
        &edges->has_preceding_level, &edges->preceding_resolved_level, edges);
  if (status == BidiExplicitWindowStatus::ok)
    status = resolve_adjacent_level(
        source, index, full_fallback, following,
        &edges->has_following_level, &edges->following_resolved_level, edges);
  return status;
}

}  // namespace plainroot::render::prototype::detail
