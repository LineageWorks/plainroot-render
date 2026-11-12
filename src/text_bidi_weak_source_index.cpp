#include "text_bidi_weak_source_internal.hpp"

#include "text_bidi_n0_source.hpp"
#include "text_bidi_source.hpp"

#include <plainroot/render/text.h>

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

struct BidiWeakSourceIndexBuilder::Impl final {
  Impl(const BidiParagraphSource &source_value, std::uint32_t direction_value,
       BidiWeakIndex *result_value)
      : source(source_value), direction(direction_value), result(result_value) {
    status = detail::validate_bidi_source(source);
    if (status != BidiExplicitWindowStatus::ok || result == nullptr ||
        !valid_paragraph_direction(direction)) {
      status = BidiExplicitWindowStatus::invalid_request;
      complete = true;
      return;
    }

    next.checkpoint_stride_bytes = kBidiWeakCheckpointStrideBytes;
    next.source_identity = source.identity;
    next.source_revision = source.revision;
    next.source_byte_length = source.byte_length;
    if (direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO) {
      direction_scanner = std::make_unique<BidiUtf8Scanner>(source);
      status = direction_scanner->seek(0);
      if (status != BidiExplicitWindowStatus::ok)
        complete = true;
    } else {
      const std::uint32_t level =
          direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL ? 1 : 0;
      status = initialize_index(level);
      if (status != BidiExplicitWindowStatus::ok)
        complete = true;
    }
  }

  BidiExplicitWindowStatus initialize_index(std::uint32_t level) {
    next.paragraph_level = static_cast<std::uint8_t>(level);
    const std::size_t maximum_checkpoints =
        source.byte_length / kBidiWeakCheckpointStrideBytes + 2;
    next.checkpoints.reserve(maximum_checkpoints);
    next.long_terminator_runs.reserve(maximum_checkpoints);
    next.long_neutral_runs.reserve(maximum_checkpoints);
    state = initial_bidi_weak_state(next.paragraph_level);
    n0_builder = std::make_unique<BidiN0SourceBuilder>(
        source.byte_length, next.paragraph_level);
    next.checkpoints.push_back({0, state});
    index_scanner = std::make_unique<BidiUtf8Scanner>(source);
    status = index_scanner->seek(0);
    if (status != BidiExplicitWindowStatus::ok)
      return status;
    stage = Stage::index;
    return BidiExplicitWindowStatus::ok;
  }

  void update_retained_capacity() noexcept {
    next.retained_capacity_bytes =
        next.checkpoints.capacity() * sizeof(BidiWeakCheckpoint) +
        next.long_terminator_runs.capacity() * sizeof(BidiWeakTerminatorRun) +
        next.long_neutral_runs.capacity() * sizeof(BidiWeakNeutralRun) +
        next.resolved_brackets.capacity() * sizeof(BidiWeakResolvedBracket) +
        next.strong_blocks.capacity() * sizeof(BidiWeakStrongBlock);
  }

  void collect_scanner_reads(const std::unique_ptr<BidiUtf8Scanner> &scanner,
                             std::uint64_t *collected) noexcept {
    if (scanner == nullptr)
      return;
    const std::uint64_t current = scanner->source_bytes_read();
    if (current >= *collected)
      next.source_bytes_read += current - *collected;
    *collected = current;
  }

  void checkpoint_before(std::uint32_t source_offset) {
    while (source_offset >= next_checkpoint_offset) {
      next.checkpoints.push_back({source_offset, state});
      if (next_checkpoint_offset >
          std::numeric_limits<std::uint32_t>::max() -
              kBidiWeakCheckpointStrideBytes)
        next_checkpoint_offset = std::numeric_limits<std::uint32_t>::max();
      else
        next_checkpoint_offset += kBidiWeakCheckpointStrideBytes;
    }
  }

  bool can_batch_strong_direction(UCharDirection type) const {
    if (type != U_LEFT_TO_RIGHT && type != U_RIGHT_TO_LEFT &&
        type != U_RIGHT_TO_LEFT_ARABIC)
      return false;
    const auto &explicit_state = state.explicit_state;
    return explicit_state.stack_size == 1 &&
           explicit_state.overflow_isolate_count == 0 &&
           explicit_state.overflow_embedding_count == 0 &&
           explicit_state.valid_isolate_count == 0 &&
           explicit_state.stack[0].override ==
               BidiExplicitOverride::neutral &&
           !explicit_state.stack[0].isolate && !state.pending_separator &&
           !state.pending_et_run && !state.pending_neutral_run;
  }

  bool can_batch_european_number_tail() const {
    const auto &explicit_state = state.explicit_state;
    return state.previous_w1 == U_EUROPEAN_NUMBER &&
           explicit_state.stack_size == 1 &&
           explicit_state.overflow_isolate_count == 0 &&
           explicit_state.overflow_embedding_count == 0 &&
           explicit_state.valid_isolate_count == 0 &&
           explicit_state.stack[0].override ==
               BidiExplicitOverride::neutral &&
           !explicit_state.stack[0].isolate && !state.pending_separator &&
           !state.pending_et_run && !state.pending_neutral_run;
  }

  BidiExplicitWindowStatus advance_direction(std::uint32_t *processed) {
    while (*processed < source_budget && !direction_complete) {
      std::uint32_t byte_start = 0;
      std::uint32_t byte_end = 0;
      std::uint32_t codepoint = 0;
      bool has_value = false;
      status = direction_scanner->next(&byte_start, &byte_end, &codepoint,
                                       &has_value);
      collect_scanner_reads(direction_scanner, &direction_reads_collected);
      if (status != BidiExplicitWindowStatus::ok)
        return status;
      if (!has_value) {
        direction_level = 0;
        direction_complete = true;
        break;
      }

      const std::uint32_t byte_count = byte_end - byte_start;
      next.source_bytes_scanned += byte_count;
      *processed += byte_count;
      const auto type = static_cast<UCharDirection>(
          u_charDirection(static_cast<UChar32>(codepoint)));
      if (type == U_BLOCK_SEPARATOR)
        return BidiExplicitWindowStatus::paragraph_separator;
      if (type == U_LEFT_TO_RIGHT_ISOLATE ||
          type == U_RIGHT_TO_LEFT_ISOLATE || type == U_FIRST_STRONG_ISOLATE) {
        if (isolate_depth != std::numeric_limits<std::uint32_t>::max())
          ++isolate_depth;
        continue;
      }
      if (type == U_POP_DIRECTIONAL_ISOLATE) {
        if (isolate_depth > 0)
          --isolate_depth;
        continue;
      }
      if (isolate_depth != 0)
        continue;
      if (type == U_LEFT_TO_RIGHT) {
        direction_level = 0;
        direction_complete = true;
      } else if (type == U_RIGHT_TO_LEFT || type == U_RIGHT_TO_LEFT_ARABIC) {
        direction_level = 1;
        direction_complete = true;
      }
    }

    if (direction_complete)
      return initialize_index(direction_level);
    return BidiExplicitWindowStatus::ok;
  }

  BidiExplicitWindowStatus finish_index() {
    if (state.pending_et_run || state.pending_neutral_run) {
      const detail::BidiN0WeakStateSnapshot state_before{
          state.pending_et_start_byte_offset, state.pending_et_run};
      const bool had_pending_et = state.pending_et_run;
      const auto pending_et_start = state.pending_et_start_byte_offset;
      BidiWeakStepResult final_step;
      detail::finish_bidi_weak_pass(source.byte_length, &state, &final_step);
      n0_builder->finish_pending(state_before, final_step);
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

    n0_builder->finish(&next);
    update_retained_capacity();
    next.status = BidiExplicitWindowStatus::ok;
    *result = std::move(next);
    status = BidiExplicitWindowStatus::ok;
    complete = true;
    return status;
  }

  BidiExplicitWindowStatus advance_index(std::uint32_t *processed) {
    while (*processed < source_budget && offset < source.byte_length) {
      checkpoint_before(offset);

      std::uint32_t source_start = 0;
      std::uint32_t source_end = 0;
      std::uint32_t codepoint = 0;
      bool has_value = false;
      if (has_pending_index_codepoint) {
        source_start = pending_index_source_start;
        source_end = pending_index_source_end;
        codepoint = pending_index_codepoint;
        has_value = true;
        has_pending_index_codepoint = false;
        status = BidiExplicitWindowStatus::ok;
      } else {
        status = index_scanner->next(&source_start, &source_end, &codepoint,
                                     &has_value);
      }
      collect_scanner_reads(index_scanner, &index_reads_collected);
      if (status != BidiExplicitWindowStatus::ok)
        return status;
      if (!has_value)
        return BidiExplicitWindowStatus::source_read_failed;
      offset = source_end;
      const std::uint32_t byte_count = source_end - source_start;
      next.source_bytes_scanned += byte_count;
      *processed += byte_count;

      BidiWeakStepResult ignored;
      const detail::BidiN0WeakStateSnapshot state_before{
          state.pending_et_start_byte_offset, state.pending_et_run};
      const bool had_pending_et = state.pending_et_run;
      const auto pending_et_start = state.pending_et_start_byte_offset;
      const bool pending_et_preceded_by_en = state.pending_et_preceded_by_en;
      const bool pending_et_resolution_known =
          state.pending_et_resolution_known;
      const auto pending_et_resolved_type = state.pending_et_resolved_type;
      const auto input_type = direction_cache.classify(codepoint);
      status = process_bidi_weak_codepoint(input_type, source_start, source_end,
                                           &state, &ignored);
      if (status != BidiExplicitWindowStatus::ok)
        return status;
      const bool n0_ignores_whitespace =
          ignored.explicit_result.original_type == U_WHITE_SPACE_NEUTRAL &&
          ignored.weak_patch_count == 0 && ignored.patch_count == 0 &&
          !state_before.pending_et_run && !state.pending_et_run;
      if (!n0_ignores_whitespace)
        n0_builder->consume(codepoint, source_start, source_end, state_before,
                            state.pending_et_run, ignored);
      if (had_pending_et && !state.pending_et_run) {
        const auto resolved_type =
            pending_et_resolution_known
                ? pending_et_resolved_type
                : static_cast<std::int8_t>(
                      pending_et_preceded_by_en ||
                              ignored.weak_input_type == U_EUROPEAN_NUMBER
                          ? U_EUROPEAN_NUMBER
                          : U_OTHER_NEUTRAL);
        cache_et_run_resolution(&next, pending_et_start, source_start,
                                resolved_type);
        if (source_start - pending_et_start >
            kBidiWeakCheckpointStrideBytes)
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

      const auto original_type =
          static_cast<UCharDirection>(ignored.explicit_result.original_type);

      /* In the plain implicit state, one ASCII European number establishes a
       * stable W1-W7/N1/N2 state for the rest of a consecutive digit run. The
       * viewport query still resolves requested characters individually; the
       * index only needs this repeated state and the aggregate N0 direction
       * range. Preserve each checkpoint boundary while skipping redundant
       * weak-state transitions. */
      if (codepoint >= '0' && codepoint <= '9' &&
          input_type == U_EUROPEAN_NUMBER &&
          ignored.explicit_result.effective_type == U_EUROPEAN_NUMBER &&
          !ignored.explicit_result.removed_from_implicit &&
          can_batch_european_number_tail()) {
        std::int8_t repeated_resolved_type = 0;
        bool found_current_patch = false;
        for (std::uint8_t i = 0; i < ignored.weak_patch_count; ++i) {
          const auto &patch = ignored.weak_patches[i];
          if (patch.source_byte_start == source_start &&
              patch.source_byte_end == source_end) {
            repeated_resolved_type = patch.type;
            found_current_patch = true;
            break;
          }
        }
        if (found_current_patch) {
          std::uint32_t run_end = source_end;
          std::uint32_t run_codepoint_count = 0;
          while (*processed < source_budget) {
            std::uint32_t next_start = 0;
            std::uint32_t next_end = 0;
            std::uint32_t next_codepoint = 0;
            bool next_has_value = false;
            status = index_scanner->next(&next_start, &next_end,
                                         &next_codepoint, &next_has_value);
            collect_scanner_reads(index_scanner, &index_reads_collected);
            if (status != BidiExplicitWindowStatus::ok)
              break;
            if (!next_has_value)
              break;
            if (next_codepoint < '0' || next_codepoint > '9') {
              pending_index_source_start = next_start;
              pending_index_source_end = next_end;
              pending_index_codepoint = next_codepoint;
              has_pending_index_codepoint = true;
              break;
            }

            checkpoint_before(next_start);
            const std::uint32_t next_byte_count = next_end - next_start;
            offset = next_end;
            next.source_bytes_scanned += next_byte_count;
            *processed += next_byte_count;
            ++run_codepoint_count;
            run_end = next_end;
          }
          if (run_codepoint_count != 0)
            n0_builder->consume_strong_run(
                source_end, run_end, repeated_resolved_type,
                run_codepoint_count);
          if (status != BidiExplicitWindowStatus::ok)
            return status;
          continue;
        }
      }

      if (!can_batch_strong_direction(original_type))
        continue;

      const std::uint32_t run_start = source_end;
      std::uint32_t run_end = run_start;
      std::uint32_t run_codepoint_count = 0;
      while (*processed < source_budget) {
        std::uint32_t next_start = 0;
        std::uint32_t next_end = 0;
        std::uint32_t next_codepoint = 0;
        bool next_has_value = false;
        status = index_scanner->next(&next_start, &next_end, &next_codepoint,
                                     &next_has_value);
        collect_scanner_reads(index_scanner, &index_reads_collected);
        if (status != BidiExplicitWindowStatus::ok)
          break;
        if (!next_has_value)
          break;
        if (direction_cache.classify(next_codepoint) != original_type) {
          pending_index_source_start = next_start;
          pending_index_source_end = next_end;
          pending_index_codepoint = next_codepoint;
          has_pending_index_codepoint = true;
          break;
        }

        checkpoint_before(next_start);
        const std::uint32_t next_byte_count = next_end - next_start;
        offset = next_end;
        next.source_bytes_scanned += next_byte_count;
        *processed += next_byte_count;
        ++run_codepoint_count;
        run_end = next_end;
      }
      if (run_codepoint_count != 0) {
        const std::int8_t resolved_type =
            original_type == U_RIGHT_TO_LEFT_ARABIC
                ? static_cast<std::int8_t>(U_RIGHT_TO_LEFT)
                : static_cast<std::int8_t>(original_type);
        n0_builder->consume_strong_run(run_start, run_end, resolved_type,
                                       run_codepoint_count);
      }
      if (status != BidiExplicitWindowStatus::ok)
        return status;
    }
    update_retained_capacity();
    if (offset == source.byte_length)
      return finish_index();
    return BidiExplicitWindowStatus::ok;
  }

  BidiExplicitWindowStatus advance(std::uint32_t max_source_bytes,
                                   bool *is_complete) {
    if (is_complete != nullptr)
      *is_complete = complete;
    if (max_source_bytes == 0 || is_complete == nullptr)
      return BidiExplicitWindowStatus::invalid_request;
    if (complete)
      return status;

    source_budget = max_source_bytes;
    std::uint32_t processed = 0;
    if (direction_scanner != nullptr && !direction_complete) {
      status = advance_direction(&processed);
      if (status != BidiExplicitWindowStatus::ok) {
        update_retained_capacity();
        if (status != BidiExplicitWindowStatus::cancelled)
          complete = true;
        *is_complete = complete;
        return status;
      }
    }
    if (stage == Stage::index) {
      status = advance_index(&processed);
      if (status != BidiExplicitWindowStatus::ok) {
        update_retained_capacity();
        if (status != BidiExplicitWindowStatus::cancelled)
          complete = true;
      }
    }
    *is_complete = complete;
    return status;
  }

  enum class Stage { direction, index };
  BidiParagraphSource source{};
  std::uint32_t direction = 0;
  BidiWeakIndex *result = nullptr;
  BidiWeakIndex next;
  std::unique_ptr<BidiUtf8Scanner> direction_scanner;
  std::unique_ptr<BidiUtf8Scanner> index_scanner;
  std::unique_ptr<BidiN0SourceBuilder> n0_builder;
  BidiDirectionCache direction_cache;
  BidiWeakPassState state{};
  Stage stage = Stage::direction;
  BidiExplicitWindowStatus status = BidiExplicitWindowStatus::invalid_request;
  std::uint32_t source_budget = 0;
  std::uint32_t direction_level = 0;
  std::uint32_t isolate_depth = 0;
  std::uint32_t offset = 0;
  std::uint32_t next_checkpoint_offset = kBidiWeakCheckpointStrideBytes;
  std::uint32_t pending_index_source_start = 0;
  std::uint32_t pending_index_source_end = 0;
  std::uint32_t pending_index_codepoint = 0;
  std::uint64_t direction_reads_collected = 0;
  std::uint64_t index_reads_collected = 0;
  bool direction_complete = false;
  bool has_pending_index_codepoint = false;
  bool complete = false;
};

BidiWeakSourceIndexBuilder::BidiWeakSourceIndexBuilder(
    const BidiParagraphSource &source, std::uint32_t direction,
    BidiWeakIndex *result)
    : impl_(std::make_unique<Impl>(source, direction, result)) {}

BidiWeakSourceIndexBuilder::~BidiWeakSourceIndexBuilder() = default;

BidiExplicitWindowStatus BidiWeakSourceIndexBuilder::advance(
    std::uint32_t max_source_bytes, bool *complete) {
  return impl_->advance(max_source_bytes, complete);
}

BidiExplicitWindowStatus BidiWeakSourceIndexBuilder::status() const noexcept {
  return impl_->status;
}

std::uint64_t BidiWeakSourceIndexBuilder::source_bytes_scanned() const noexcept {
  return impl_->next.source_bytes_scanned;
}

std::uint64_t BidiWeakSourceIndexBuilder::source_bytes_read() const noexcept {
  return impl_->next.source_bytes_read;
}

std::size_t BidiWeakSourceIndexBuilder::retained_capacity_bytes() const noexcept {
  return impl_->next.retained_capacity_bytes;
}

std::uint32_t BidiWeakSourceIndexBuilder::paragraph_level() const noexcept {
  return impl_->next.paragraph_level;
}

BidiExplicitWindowStatus build_source_index(const BidiParagraphSource &source,
                                            std::uint32_t direction,
                                            BidiWeakIndex *result) {
  if (result == nullptr)
    return BidiExplicitWindowStatus::invalid_request;
  BidiWeakSourceIndexBuilder builder(source, direction, result);
  bool complete = false;
  while (!complete) {
    const auto status = builder.advance(
        std::numeric_limits<std::uint32_t>::max(), &complete);
    if (status != BidiExplicitWindowStatus::ok) {
      result->source_bytes_scanned = builder.source_bytes_scanned();
      result->source_bytes_read = builder.source_bytes_read();
      return status;
    }
  }
  return builder.status();
}

} // namespace plainroot::render::prototype::source_impl
