#include "text_bidi_weak_source_internal.hpp"

#include "text_bidi_source.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace plainroot::render::prototype::source_impl {
namespace {

using detail::BidiUtf8Scanner;
using detail::BidiWeakPassState;
using detail::BidiWeakStepResult;
using detail::initial_bidi_weak_state;
using detail::process_bidi_weak_codepoint;

} // namespace

void cache_et_run_resolution(BidiWeakIndex *index, std::uint32_t run_start,
                             std::uint32_t run_end, std::int8_t resolved_type) {
  const auto first = std::upper_bound(
      index->checkpoints.begin(), index->checkpoints.end(), run_start,
      [](std::uint32_t offset, const BidiWeakCheckpoint &checkpoint) {
        return offset < checkpoint.source_byte_offset;
      });
  const auto last = std::upper_bound(
      first, index->checkpoints.end(), run_end,
      [](std::uint32_t offset, const BidiWeakCheckpoint &checkpoint) {
        return offset < checkpoint.source_byte_offset;
      });
  for (auto checkpoint = first; checkpoint != last; ++checkpoint) {
    auto &state = checkpoint->state;
    if (!state.pending_et_run ||
        state.pending_et_start_byte_offset != run_start)
      continue;
    state.pending_et_resolution_known = true;
    state.pending_et_resolved_type = resolved_type;
  }
}

BidiExplicitWindowStatus build_source_index(const BidiParagraphSource &source,
                                            std::uint32_t direction,
                                            BidiWeakIndex *result) {
  auto status = detail::validate_bidi_source(source);
  if (status != BidiExplicitWindowStatus::ok ||
      !valid_paragraph_direction(direction))
    return BidiExplicitWindowStatus::invalid_request;

  BidiWeakIndex next;
  next.checkpoint_stride_bytes = kBidiWeakCheckpointStrideBytes;
  next.source_identity = source.identity;
  next.source_revision = source.revision;
  next.source_byte_length = source.byte_length;
  std::uint32_t paragraph_level = 0;
  status = choose_paragraph_level(source, direction, &paragraph_level,
                                  &next.source_bytes_scanned,
                                  &next.source_bytes_read);
  if (status != BidiExplicitWindowStatus::ok)
    return status;
  next.paragraph_level = static_cast<std::uint8_t>(paragraph_level);

  const std::size_t maximum_checkpoints =
      source.byte_length / kBidiWeakCheckpointStrideBytes + 2;
  next.checkpoints.reserve(maximum_checkpoints);
  next.long_terminator_runs.reserve(maximum_checkpoints);
  BidiWeakPassState state = initial_bidi_weak_state(next.paragraph_level);
  next.checkpoints.push_back({0, state});
  std::uint32_t next_checkpoint_offset = kBidiWeakCheckpointStrideBytes;
  BidiUtf8Scanner scanner(source);
  status = scanner.seek(0);
  if (status != BidiExplicitWindowStatus::ok)
    return status;
  std::uint32_t offset = 0;
  while (offset < source.byte_length) {
    if (offset >= next_checkpoint_offset) {
      next.checkpoints.push_back({offset, state});
      if (next_checkpoint_offset > std::numeric_limits<std::uint32_t>::max() -
                                       kBidiWeakCheckpointStrideBytes)
        next_checkpoint_offset = std::numeric_limits<std::uint32_t>::max();
      else
        next_checkpoint_offset += kBidiWeakCheckpointStrideBytes;
    }

    std::uint32_t source_start = 0;
    std::uint32_t source_end = 0;
    std::uint32_t codepoint = 0;
    bool has_value = false;
    status = scanner.next(&source_start, &source_end, &codepoint, &has_value);
    if (status != BidiExplicitWindowStatus::ok) {
      next.source_bytes_read += scanner.source_bytes_read();
      return status;
    }
    if (!has_value) {
      next.source_bytes_read += scanner.source_bytes_read();
      return BidiExplicitWindowStatus::source_read_failed;
    }
    offset = source_end;
    next.source_bytes_scanned += source_end - source_start;

    BidiWeakStepResult ignored;
    const bool had_pending_et = state.pending_et_run;
    const auto pending_et_start = state.pending_et_start_byte_offset;
    const bool pending_et_preceded_by_en = state.pending_et_preceded_by_en;
    const bool pending_et_resolution_known = state.pending_et_resolution_known;
    const auto pending_et_resolved_type = state.pending_et_resolved_type;
    status =
        process_bidi_weak_codepoint(static_cast<UChar32>(codepoint),
                                    source_start, source_end, &state, &ignored);
    if (status != BidiExplicitWindowStatus::ok) {
      next.source_bytes_read += scanner.source_bytes_read();
      return status;
    }
    if (had_pending_et && !state.pending_et_run) {
      const auto resolved_type =
          pending_et_resolution_known
              ? pending_et_resolved_type
              : static_cast<std::int8_t>(pending_et_preceded_by_en ||
                                                 ignored.weak_input_type ==
                                                     U_EUROPEAN_NUMBER
                                             ? U_EUROPEAN_NUMBER
                                             : U_OTHER_NEUTRAL);
      cache_et_run_resolution(&next, pending_et_start, source_start,
                              resolved_type);
      if (source_start - pending_et_start > kBidiWeakCheckpointStrideBytes)
        next.long_terminator_runs.push_back(
            {pending_et_start, source_start, resolved_type});
    }
  }
  next.source_bytes_read += scanner.source_bytes_read();

  if (state.pending_et_run) {
    const auto pending_et_start = state.pending_et_start_byte_offset;
    BidiWeakStepResult final_step;
    detail::finish_bidi_weak_pass(source.byte_length, &state, &final_step);
    cache_et_run_resolution(&next, pending_et_start, source.byte_length,
                            state.previous_resolved_type);
    if (source.byte_length - pending_et_start > kBidiWeakCheckpointStrideBytes)
      next.long_terminator_runs.push_back(
          {pending_et_start, source.byte_length, state.previous_resolved_type});
  }

  next.retained_capacity_bytes =
      next.checkpoints.capacity() * sizeof(BidiWeakCheckpoint) +
      next.long_terminator_runs.capacity() * sizeof(BidiWeakTerminatorRun);
  next.status = BidiExplicitWindowStatus::ok;
  *result = std::move(next);
  return result->status;
}

} // namespace plainroot::render::prototype::source_impl
