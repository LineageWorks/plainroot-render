#include "text_bidi_weak_source_internal.hpp"

#include "text_bidi_n0_source.hpp"
#include "text_bidi_source.hpp"

#include <algorithm>

namespace plainroot::render::prototype {

using detail::BidiParagraphSource;
using source_impl::apply_source_bidi_n0_window;
using source_impl::build_source_index;
using source_impl::scan_window_from_state;
using source_impl::validate_window_request;

BidiExplicitWindowStatus resolve_bidi_weak_types_window(
    const detail::BidiParagraphSource &paragraph,
    std::uint32_t paragraph_direction, std::uint32_t window_byte_offset,
    std::uint32_t window_byte_length, BidiExplicitWindow *result) noexcept {
  if (result == nullptr)
    return BidiExplicitWindowStatus::invalid_request;
  *result = BidiExplicitWindow{};
  auto status = validate_window_request(paragraph, window_byte_offset,
                                        window_byte_length, result);
  if (status != BidiExplicitWindowStatus::ok) {
    result->status = status;
    return status;
  }
  try {
    BidiWeakIndex index;
    status = build_source_index(paragraph, paragraph_direction, &index);
    if (status != BidiExplicitWindowStatus::ok) {
      result->status = status;
      return status;
    }
    status = resolve_bidi_weak_types_window(
        index, paragraph, window_byte_offset, window_byte_length, result);
    result->source_bytes_scanned += index.source_bytes_scanned;
    result->source_bytes_read += index.source_bytes_read;
    result->status = status;
    return status;
  } catch (...) {
    result->items.clear();
    result->status = BidiExplicitWindowStatus::resource_limit;
    return result->status;
  }
}

BidiExplicitWindowStatus
build_bidi_weak_index(const detail::BidiParagraphSource &paragraph,
                      std::uint32_t paragraph_direction,
                      BidiWeakIndex *result) noexcept {
  if (result == nullptr)
    return BidiExplicitWindowStatus::invalid_request;
  *result = BidiWeakIndex{};
  try {
    const auto status =
        build_source_index(paragraph, paragraph_direction, result);
    if (status == BidiExplicitWindowStatus::ok)
      return status;
    result->status = status;
    return status;
  } catch (...) {
    result->status = BidiExplicitWindowStatus::resource_limit;
    return result->status;
  }
}

BidiExplicitWindowStatus resolve_bidi_weak_types_window(
    const BidiWeakIndex &index, const detail::BidiParagraphSource &paragraph,
    std::uint32_t window_byte_offset, std::uint32_t window_byte_length,
    BidiExplicitWindow *result) noexcept {
  if (result == nullptr)
    return BidiExplicitWindowStatus::invalid_request;
  *result = BidiExplicitWindow{};
  const auto validation = detail::validate_bidi_source(paragraph);
  if (validation != BidiExplicitWindowStatus::ok) {
    result->status = validation;
    return validation;
  }
  if (index.status != BidiExplicitWindowStatus::ok ||
      index.checkpoint_stride_bytes != kBidiWeakCheckpointStrideBytes ||
      index.checkpoints.empty()) {
    result->status = BidiExplicitWindowStatus::invalid_request;
    return result->status;
  }
  if (index.source_identity != paragraph.identity ||
      index.source_revision != paragraph.revision ||
      index.source_byte_length != paragraph.byte_length) {
    result->status = BidiExplicitWindowStatus::stale_source;
    return result->status;
  }
  auto status = validate_window_request(paragraph, window_byte_offset,
                                        window_byte_length, result);
  if (status != BidiExplicitWindowStatus::ok) {
    result->status = status;
    return status;
  }
  try {
    const auto checkpoint_after = std::upper_bound(
        index.checkpoints.begin(), index.checkpoints.end(), window_byte_offset,
        [](std::uint32_t offset, const BidiWeakCheckpoint &checkpoint) {
          return offset < checkpoint.source_byte_offset;
        });
    if (checkpoint_after == index.checkpoints.begin()) {
      result->status = BidiExplicitWindowStatus::invalid_request;
      return result->status;
    }
    const auto &checkpoint = *(checkpoint_after - 1);
    result->paragraph_level = index.paragraph_level;
    result->items.reserve(window_byte_length);
    status = scan_window_from_state(
        paragraph, checkpoint.source_byte_offset, window_byte_offset,
        window_byte_offset + window_byte_length, true, checkpoint.state,
        &index.long_terminator_runs, &index.long_neutral_runs, result);
    if (status == BidiExplicitWindowStatus::ok)
      status = apply_source_bidi_n0_window(index, paragraph, window_byte_offset,
                                           window_byte_length, result);
    result->status = status;
    return status;
  } catch (...) {
    result->items.clear();
    result->status = BidiExplicitWindowStatus::resource_limit;
    return result->status;
  }
}

} // namespace plainroot::render::prototype
