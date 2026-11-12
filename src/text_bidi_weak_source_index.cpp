#include "text_bidi_weak_source_internal.hpp"

#include "text_bidi_n0_source.hpp"
#include "text_bidi_source.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

#include <unicode/uchar.h>

namespace plainroot::render::prototype::source_impl {
namespace {

using detail::BidiUtf8Scanner;
using detail::BidiWeakPassState;
using detail::BidiWeakStepResult;
using detail::initial_bidi_weak_state;
using detail::process_bidi_weak_codepoint;

class BidiDirectionCache final {
public:
  UCharDirection classify(std::uint32_t codepoint) noexcept {
    const std::size_t slot = codepoint & (kSlotCount - 1);
    if (codepoints_[slot] == codepoint)
      return static_cast<UCharDirection>(directions_[slot]);
    const auto direction = u_charDirection(static_cast<UChar32>(codepoint));
    codepoints_[slot] = codepoint;
    directions_[slot] = static_cast<std::int8_t>(direction);
    return direction;
  }

private:
  static constexpr std::size_t kSlotCount = 512;
  std::array<std::uint32_t, kSlotCount> codepoints_ = [] {
    std::array<std::uint32_t, kSlotCount> values{};
    values.fill(std::numeric_limits<std::uint32_t>::max());
    return values;
  }();
  std::array<std::int8_t, kSlotCount> directions_{};
};

std::size_t first_checkpoint_after(const BidiWeakIndex &index,
                                   std::uint32_t byte_offset) {
  if (index.checkpoint_stride_bytes == 0)
    return index.checkpoints.size();

  // Checkpoints are emitted in stride order, so the byte offset selects the
  // first possible vector slot directly. Account for UTF-8 checkpoints that
  // land a few bytes after the exact stride boundary.
  std::size_t candidate = std::min<std::size_t>(
      byte_offset / index.checkpoint_stride_bytes, index.checkpoints.size());
  while (candidate < index.checkpoints.size() &&
         index.checkpoints[candidate].source_byte_offset <= byte_offset)
    ++candidate;
  return candidate;
}

} // namespace

void cache_et_run_resolution(BidiWeakIndex *index, std::uint32_t run_start,
                             std::uint32_t run_end, std::int8_t resolved_type) {
  const auto first = first_checkpoint_after(*index, run_start);
  for (std::size_t i = first;
       i < index->checkpoints.size() &&
       index->checkpoints[i].source_byte_offset <= run_end;
       ++i) {
    auto &state = index->checkpoints[i].state;
    if (!state.pending_et_run ||
        state.pending_et_start_byte_offset != run_start)
      continue;
    state.pending_et_resolution_known = true;
    state.pending_et_resolved_type = resolved_type;
  }
}

void cache_neutral_run_resolution(BidiWeakIndex *index,
                                  std::uint32_t run_start,
                                  std::uint32_t run_end,
                                  std::int8_t resolved_type) {
  const auto first = first_checkpoint_after(*index, run_start);
  for (std::size_t i = first;
       i < index->checkpoints.size() &&
       index->checkpoints[i].source_byte_offset <= run_end;
       ++i) {
    auto &state = index->checkpoints[i].state;
    if (state.pending_neutral_run &&
        state.pending_neutral_start_byte_offset == run_start) {
      state.pending_neutral_byte_end = run_end;
      state.pending_neutral_resolution_known = true;
      state.pending_neutral_resolved_type = resolved_type;
    } else if (state.pending_et_run &&
               state.pending_et_start_byte_offset == run_start &&
               state.pending_et_resolution_known &&
               state.pending_et_resolved_type == U_OTHER_NEUTRAL) {
      state.pending_neutral_run = true;
      state.pending_neutral_start_byte_offset = run_start;
      state.pending_neutral_byte_end = run_end;
      state.pending_neutral_level = state.pending_et_level;
      state.pending_neutral_previous_strong = state.previous_n_strong_type;
      state.pending_neutral_resolution_known = true;
      state.pending_neutral_resolved_type = resolved_type;
    }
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
  const auto fail_with_metrics = [&](BidiExplicitWindowStatus failure) {
    result->source_bytes_scanned = next.source_bytes_scanned;
    result->source_bytes_read = next.source_bytes_read;
    return failure;
  };
  std::uint32_t paragraph_level = 0;
  status = choose_paragraph_level(source, direction, &paragraph_level,
                                  &next.source_bytes_scanned,
                                  &next.source_bytes_read);
  if (status != BidiExplicitWindowStatus::ok)
    return fail_with_metrics(status);
  next.paragraph_level = static_cast<std::uint8_t>(paragraph_level);

  const std::size_t maximum_checkpoints =
      source.byte_length / kBidiWeakCheckpointStrideBytes + 2;
  next.checkpoints.reserve(maximum_checkpoints);
  next.long_terminator_runs.reserve(maximum_checkpoints);
  next.long_neutral_runs.reserve(maximum_checkpoints);
  BidiWeakPassState state = initial_bidi_weak_state(next.paragraph_level);
  BidiN0SourceBuilder n0_builder(source.byte_length, next.paragraph_level);
  BidiDirectionCache direction_cache;
  next.checkpoints.push_back({0, state});
  std::uint32_t next_checkpoint_offset = kBidiWeakCheckpointStrideBytes;
  BidiUtf8Scanner scanner(source);
  status = scanner.seek(0);
  if (status != BidiExplicitWindowStatus::ok) {
    next.source_bytes_read += scanner.source_bytes_read();
    return fail_with_metrics(status);
  }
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
      return fail_with_metrics(status);
    }
    if (!has_value) {
      next.source_bytes_read += scanner.source_bytes_read();
      return fail_with_metrics(BidiExplicitWindowStatus::source_read_failed);
    }
    offset = source_end;
    next.source_bytes_scanned += source_end - source_start;

    BidiWeakStepResult ignored;
    const detail::BidiN0WeakStateSnapshot state_before{
        state.pending_et_start_byte_offset, state.pending_et_run};
    const bool had_pending_et = state.pending_et_run;
    const auto pending_et_start = state.pending_et_start_byte_offset;
    const bool pending_et_preceded_by_en = state.pending_et_preceded_by_en;
    const bool pending_et_resolution_known = state.pending_et_resolution_known;
    const auto pending_et_resolved_type = state.pending_et_resolved_type;
    status = process_bidi_weak_codepoint(
        direction_cache.classify(codepoint), source_start, source_end, &state,
        &ignored);
    if (status != BidiExplicitWindowStatus::ok) {
      next.source_bytes_read += scanner.source_bytes_read();
      return fail_with_metrics(status);
    }
    n0_builder.consume(codepoint, source_start, source_end, state_before,
                       state.pending_et_run, ignored);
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
    if (ignored.neutral_run_resolved) {
      const auto run_start = ignored.neutral_run_start_byte_offset;
      const auto run_end = ignored.neutral_run_byte_end;
      cache_neutral_run_resolution(&next, run_start, run_end,
                                   ignored.neutral_run_resolved_type);
      if (run_end - run_start > kBidiWeakCheckpointStrideBytes)
        next.long_neutral_runs.push_back(
            {run_start, run_end, ignored.neutral_run_resolved_type});
    }
  }
  next.source_bytes_read += scanner.source_bytes_read();

  if (state.pending_et_run || state.pending_neutral_run) {
    const detail::BidiN0WeakStateSnapshot state_before{
        state.pending_et_start_byte_offset, state.pending_et_run};
    const bool had_pending_et = state.pending_et_run;
    const auto pending_et_start = state.pending_et_start_byte_offset;
    BidiWeakStepResult final_step;
    detail::finish_bidi_weak_pass(source.byte_length, &state, &final_step);
    n0_builder.finish_pending(state_before, final_step);
    if (had_pending_et && pending_et_start < source.byte_length) {
      const auto resolved_et_type = state.previous_resolved_type;
      cache_et_run_resolution(&next, pending_et_start, source.byte_length,
                              resolved_et_type);
      if (source.byte_length - pending_et_start >
          kBidiWeakCheckpointStrideBytes)
        next.long_terminator_runs.push_back(
            {pending_et_start, source.byte_length, resolved_et_type});
    }
    if (final_step.neutral_run_resolved) {
      const auto run_start = final_step.neutral_run_start_byte_offset;
      const auto run_end = final_step.neutral_run_byte_end;
      cache_neutral_run_resolution(&next, run_start, run_end,
                                   final_step.neutral_run_resolved_type);
      if (run_end - run_start > kBidiWeakCheckpointStrideBytes)
        next.long_neutral_runs.push_back(
            {run_start, run_end, final_step.neutral_run_resolved_type});
    }
  }

  n0_builder.finish(&next);

  next.retained_capacity_bytes =
      next.checkpoints.capacity() * sizeof(BidiWeakCheckpoint) +
      next.long_terminator_runs.capacity() * sizeof(BidiWeakTerminatorRun) +
      next.long_neutral_runs.capacity() * sizeof(BidiWeakNeutralRun) +
      next.resolved_brackets.capacity() * sizeof(BidiWeakResolvedBracket) +
      next.strong_blocks.capacity() * sizeof(BidiWeakStrongBlock);
  next.status = BidiExplicitWindowStatus::ok;
  *result = std::move(next);
  return result->status;
}

} // namespace plainroot::render::prototype::source_impl
