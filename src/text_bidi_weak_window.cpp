#include "text_bidi_weak_window.hpp"

#include "text_bidi_explicit_state.hpp"
#include "text_bidi_implicit_levels.hpp"
#include "text_bidi_n0.hpp"
#include "text_bidi_weak_state.hpp"

#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include <plainroot/render/text.h>
#include <unicode/uchar.h>

namespace plainroot::render::prototype {
namespace {

using detail::BidiWeakPassState;
using detail::BidiWeakStepResult;
using detail::BidiWeakTypePatch;
using detail::find_paragraph_level;
using detail::initial_bidi_weak_state;
using detail::next_codepoint;
using detail::process_bidi_weak_codepoint;

bool valid_paragraph_direction(std::uint32_t direction) {
  return direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO ||
         direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR ||
         direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL;
}

bool valid_window_request(std::string_view paragraph, std::size_t offset,
                          std::size_t length) {
  return !paragraph.empty() &&
         paragraph.size() <= static_cast<std::size_t>(INT32_MAX) &&
         length != 0 && length <= kBidiExplicitWindowMaximumBytes &&
         offset <= paragraph.size() && length <= paragraph.size() - offset &&
         detail::is_utf8_boundary(paragraph, offset) &&
         detail::is_utf8_boundary(paragraph, offset + length);
}

BidiExplicitWindowStatus choose_paragraph_level(
    std::string_view paragraph, std::uint32_t direction,
    std::uint32_t *level, std::uint64_t *bytes_scanned) {
  if (level == nullptr || !valid_paragraph_direction(direction))
    return BidiExplicitWindowStatus::invalid_request;
  if (direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO)
    return find_paragraph_level(paragraph, level, bytes_scanned);
  *level = direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL ? 1 : 0;
  return BidiExplicitWindowStatus::ok;
}

void append_window_item(BidiExplicitWindow *result, std::uint32_t offset,
                        UChar32 codepoint,
                        const detail::ExplicitCodepointResult& explicit_result,
                        std::size_t window_start, std::size_t window_end) {
  if (offset < window_start || offset >= window_end) return;
  result->items.push_back(
      {offset, static_cast<std::uint32_t>(codepoint),
       explicit_result.level, explicit_result.level,
       explicit_result.original_type,
       explicit_result.effective_type, explicit_result.effective_type,
       explicit_result.removed_from_implicit});
  result->items.back().weak_resolved_bidi_type =
      explicit_result.effective_type;
}

void apply_weak_patches(BidiExplicitWindow *result,
                        const BidiWeakStepResult& step) {
  for (std::uint8_t patch_index = 0; patch_index < step.weak_patch_count;
       ++patch_index) {
    const BidiWeakTypePatch& patch = step.weak_patches[patch_index];
    auto item = std::lower_bound(
        result->items.begin(), result->items.end(), patch.source_byte_start,
        [](const BidiExplicitWindowItem& candidate, std::uint32_t offset) {
          return candidate.source_byte_offset < offset;
        });
    while (item != result->items.end() &&
           item->source_byte_offset < patch.source_byte_end) {
      if (!item->removed_from_implicit)
        item->weak_resolved_bidi_type = patch.type;
      ++item;
    }
  }
}

void apply_patches(BidiExplicitWindow *result, const BidiWeakStepResult& step) {
  for (std::uint8_t patch_index = 0; patch_index < step.patch_count;
       ++patch_index) {
    const BidiWeakTypePatch& patch = step.patches[patch_index];
    auto item = std::lower_bound(
        result->items.begin(), result->items.end(), patch.source_byte_start,
        [](const BidiExplicitWindowItem& candidate, std::uint32_t offset) {
          return candidate.source_byte_offset < offset;
        });
    while (item != result->items.end() &&
           item->source_byte_offset < patch.source_byte_end) {
      if (!item->removed_from_implicit) item->weak_bidi_type = patch.type;
      ++item;
    }
  }
}

void finalize_window(BidiExplicitWindow *result) {
  detail::apply_implicit_bidi_levels(result);
  result->retained_capacity_bytes =
      result->items.capacity() * sizeof(BidiExplicitWindowItem);
}

void cache_et_run_resolution(BidiWeakIndex *index, std::uint32_t run_start,
                             std::uint32_t run_end,
                             std::int8_t resolved_type) {
  const auto first = std::upper_bound(
      index->checkpoints.begin(), index->checkpoints.end(), run_start,
      [](std::uint32_t offset, const BidiWeakCheckpoint& checkpoint) {
        return offset < checkpoint.source_byte_offset;
      });
  const auto last = std::upper_bound(
      first, index->checkpoints.end(), run_end,
      [](std::uint32_t offset, const BidiWeakCheckpoint& checkpoint) {
        return offset < checkpoint.source_byte_offset;
      });
  for (auto checkpoint = first; checkpoint != last; ++checkpoint) {
    auto& state = checkpoint->state;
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

BidiWeakTerminatorRun make_long_et_run(std::uint32_t run_start,
                                       std::uint32_t run_end,
                                       std::int8_t resolved_type) {
  return {run_start, run_end, resolved_type};
}

BidiExplicitWindowStatus scan_window_from_state(
    std::string_view paragraph, std::size_t scan_start,
    std::size_t window_start, std::size_t window_end, bool stop_after_window,
    BidiWeakPassState state,
    const std::vector<BidiWeakTerminatorRun> *long_terminator_runs,
    const std::vector<BidiWeakNeutralRun> *long_neutral_runs,
    BidiExplicitWindow *result) {
  if (scan_start > window_start || window_start >= window_end ||
      window_end > paragraph.size() ||
      !detail::is_utf8_boundary(paragraph, scan_start))
    return BidiExplicitWindowStatus::invalid_request;

  bool pending_et_intersects_window = false;
  bool pending_neutral_intersects_window = false;
  std::size_t long_terminator_run_index = 0;
  std::size_t long_neutral_run_index = 0;
  if (long_terminator_runs != nullptr) {
    const auto run = std::lower_bound(
        long_terminator_runs->begin(), long_terminator_runs->end(), scan_start,
        [](const BidiWeakTerminatorRun& candidate, std::size_t offset) {
          return candidate.source_byte_start < offset;
        });
    long_terminator_run_index =
        static_cast<std::size_t>(run - long_terminator_runs->begin());
  }
  if (long_neutral_runs != nullptr) {
    const auto run = std::lower_bound(
        long_neutral_runs->begin(), long_neutral_runs->end(), scan_start,
        [](const BidiWeakNeutralRun &candidate, std::size_t offset) {
          return candidate.source_byte_start < offset;
        });
    long_neutral_run_index =
        static_cast<std::size_t>(run - long_neutral_runs->begin());
  }
  std::size_t offset = scan_start;
  while (offset < paragraph.size()) {
    const std::size_t source_start = offset;
    UChar32 codepoint = 0;
    if (!next_codepoint(paragraph, &offset, &codepoint))
      return BidiExplicitWindowStatus::invalid_utf8;
    result->source_bytes_scanned += offset - source_start;

    if (long_terminator_runs != nullptr &&
        long_terminator_run_index < long_terminator_runs->size() &&
        (*long_terminator_runs)[long_terminator_run_index]
                .source_byte_start == source_start) {
      const auto& long_run =
          (*long_terminator_runs)[long_terminator_run_index];
      state.pending_et_run = true;
      state.pending_et_start_byte_offset =
          long_run.source_byte_start;
      state.pending_et_level = state.explicit_state.stack[0].level;
      state.pending_et_preceded_by_en =
          !state.pending_separator &&
          state.previous_resolved_type == U_EUROPEAN_NUMBER;
      state.pending_et_preceded_by_l =
          state.previous_w7_strong == U_LEFT_TO_RIGHT;
      state.pending_et_resolution_known = true;
      state.pending_et_resolved_type = long_run.resolved_type;
      ++long_terminator_run_index;
    }

    if (long_neutral_runs != nullptr &&
        long_neutral_run_index < long_neutral_runs->size() &&
        (*long_neutral_runs)[long_neutral_run_index].source_byte_start ==
            source_start) {
      const auto &long_run = (*long_neutral_runs)[long_neutral_run_index];
      state.pending_neutral_run = true;
      state.pending_neutral_resolution_known = true;
      state.pending_neutral_start_byte_offset = long_run.source_byte_start;
      state.pending_neutral_byte_end = long_run.source_byte_end;
      state.pending_neutral_level = state.explicit_state.stack[0].level;
      state.pending_neutral_resolved_type = long_run.resolved_type;
      ++long_neutral_run_index;
    }

    BidiWeakStepResult step;
    const bool had_pending_et = state.pending_et_run;
    const bool had_pending_neutral = state.pending_neutral_run;
    const auto status = process_bidi_weak_codepoint(
        codepoint, static_cast<std::uint32_t>(source_start),
        static_cast<std::uint32_t>(offset), &state, &step);
    if (status != BidiExplicitWindowStatus::ok) {
      result->items.clear();
      return status;
    }

    append_window_item(result, static_cast<std::uint32_t>(source_start),
                       codepoint, step.explicit_result, window_start,
                       window_end);
    if (step.weak_input_type == U_EUROPEAN_NUMBER_TERMINATOR &&
        source_start >= window_start && source_start < window_end &&
        !state.pending_et_resolution_known)
      pending_et_intersects_window = true;
    apply_weak_patches(result, step);
    apply_patches(result, step);
    if (had_pending_et && !state.pending_et_run)
      pending_et_intersects_window = false;
    if (state.pending_neutral_run &&
        !state.pending_neutral_resolution_known &&
        state.pending_neutral_start_byte_offset < window_end &&
        state.pending_neutral_byte_end > window_start)
      pending_neutral_intersects_window = true;
    if (had_pending_neutral && !state.pending_neutral_run)
      pending_neutral_intersects_window = false;

    const bool pending_separator_intersects_window =
        state.pending_separator &&
        state.pending_separator_byte_offset >= window_start &&
        state.pending_separator_byte_offset < window_end;
    if (stop_after_window && offset >= window_end &&
        !pending_et_intersects_window && !pending_separator_intersects_window &&
        !pending_neutral_intersects_window)
      break;
  }

  if (offset == paragraph.size()) {
    BidiWeakStepResult final_step;
    detail::finish_bidi_weak_pass(static_cast<std::uint32_t>(paragraph.size()),
                                  &state, &final_step);
    apply_weak_patches(result, final_step);
    apply_patches(result, final_step);
  }

  if (result->items.empty()) return BidiExplicitWindowStatus::invalid_request;
  finalize_window(result);
  return BidiExplicitWindowStatus::ok;
}

BidiExplicitWindowStatus build_weak_index(
    std::string_view paragraph, std::uint32_t paragraph_direction,
    BidiWeakIndex *result) {
  if (paragraph.empty() ||
      paragraph.size() > static_cast<std::size_t>(INT32_MAX) ||
      !valid_paragraph_direction(paragraph_direction))
    return BidiExplicitWindowStatus::invalid_request;

  BidiWeakIndex next;
  next.checkpoint_stride_bytes = kBidiWeakCheckpointStrideBytes;
  std::uint32_t paragraph_level = 0;
  auto status = choose_paragraph_level(paragraph, paragraph_direction,
                                       &paragraph_level,
                                       &next.source_bytes_scanned);
  if (status != BidiExplicitWindowStatus::ok) return status;
  next.paragraph_level = static_cast<std::uint8_t>(paragraph_level);

  const std::size_t maximum_checkpoints =
      paragraph.size() / kBidiWeakCheckpointStrideBytes + 2;
  next.checkpoints.reserve(maximum_checkpoints);
  next.long_terminator_runs.reserve(maximum_checkpoints);
  next.long_neutral_runs.reserve(maximum_checkpoints);
  BidiWeakPassState state = initial_bidi_weak_state(next.paragraph_level);
  next.checkpoints.push_back({0, state});
  std::size_t next_checkpoint_offset = kBidiWeakCheckpointStrideBytes;
  std::size_t offset = 0;
  while (offset < paragraph.size()) {
    if (offset >= next_checkpoint_offset) {
      next.checkpoints.push_back(
          {static_cast<std::uint32_t>(offset), state});
      next_checkpoint_offset += kBidiWeakCheckpointStrideBytes;
    }

    const std::size_t source_start = offset;
    UChar32 codepoint = 0;
    if (!next_codepoint(paragraph, &offset, &codepoint))
      return BidiExplicitWindowStatus::invalid_utf8;
    next.source_bytes_scanned += offset - source_start;
    BidiWeakStepResult ignored;
    const bool had_pending_et = state.pending_et_run;
    const auto pending_et_start = state.pending_et_start_byte_offset;
    const bool pending_et_preceded_by_en = state.pending_et_preceded_by_en;
    const bool pending_et_resolution_known =
        state.pending_et_resolution_known;
    const auto pending_et_resolved_type = state.pending_et_resolved_type;
    status = process_bidi_weak_codepoint(
        codepoint, static_cast<std::uint32_t>(source_start),
        static_cast<std::uint32_t>(offset), &state, &ignored);
    if (status != BidiExplicitWindowStatus::ok) return status;
    if (had_pending_et && !state.pending_et_run) {
      const auto resolved_type = pending_et_resolution_known
                                     ? pending_et_resolved_type
                                     : static_cast<std::int8_t>(
                                           pending_et_preceded_by_en ||
                                                   ignored.weak_input_type ==
                                                       U_EUROPEAN_NUMBER
                                               ? U_EUROPEAN_NUMBER
                                               : U_OTHER_NEUTRAL);
      cache_et_run_resolution(&next, pending_et_start,
                              static_cast<std::uint32_t>(source_start),
                              resolved_type);
      if (source_start - pending_et_start > kBidiWeakCheckpointStrideBytes)
        next.long_terminator_runs.push_back(make_long_et_run(
            pending_et_start, static_cast<std::uint32_t>(source_start),
            resolved_type));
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

  if (state.pending_et_run || state.pending_neutral_run) {
    const bool had_pending_et = state.pending_et_run;
    const auto pending_et_start = state.pending_et_start_byte_offset;
    BidiWeakStepResult final_step;
    detail::finish_bidi_weak_pass(static_cast<std::uint32_t>(paragraph.size()),
                                  &state, &final_step);
    if (had_pending_et && pending_et_start < paragraph.size()) {
      cache_et_run_resolution(&next, pending_et_start,
                              static_cast<std::uint32_t>(paragraph.size()),
                              state.previous_resolved_type);
      if (paragraph.size() - pending_et_start >
          kBidiWeakCheckpointStrideBytes)
        next.long_terminator_runs.push_back(make_long_et_run(
            pending_et_start, static_cast<std::uint32_t>(paragraph.size()),
            state.previous_resolved_type));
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

  next.borrowed_source = paragraph.data();
  next.source_byte_length = paragraph.size();
  next.retained_capacity_bytes =
      next.checkpoints.capacity() * sizeof(BidiWeakCheckpoint) +
      next.long_terminator_runs.capacity() * sizeof(BidiWeakTerminatorRun) +
      next.long_neutral_runs.capacity() * sizeof(BidiWeakNeutralRun);
  next.status = BidiExplicitWindowStatus::ok;
  *result = std::move(next);
  return result->status;
}

}  // namespace

BidiExplicitWindowStatus resolve_bidi_weak_types_window(
    std::string_view paragraph_utf8, std::uint32_t paragraph_direction,
    std::size_t window_byte_offset, std::size_t window_byte_length,
    BidiExplicitWindow *result) noexcept {
  if (result == nullptr) return BidiExplicitWindowStatus::invalid_request;
  *result = BidiExplicitWindow{};
  if (!valid_window_request(paragraph_utf8, window_byte_offset,
                            window_byte_length)) {
    result->status = BidiExplicitWindowStatus::invalid_request;
    return result->status;
  }

  try {
    std::uint32_t paragraph_level = 0;
    std::uint64_t paragraph_level_bytes = 0;
    auto status = choose_paragraph_level(
        paragraph_utf8, paragraph_direction, &paragraph_level,
        &paragraph_level_bytes);
    if (status != BidiExplicitWindowStatus::ok) {
      result->status = status;
      return status;
    }
    result->paragraph_level = static_cast<std::uint8_t>(paragraph_level);

    if (paragraph_utf8.size() <= kBidiWeakN0MaximumParagraphBytes) {
      BidiExplicitWindow complete_paragraph;
      complete_paragraph.paragraph_level = result->paragraph_level;
      complete_paragraph.source_bytes_scanned = paragraph_level_bytes;
      complete_paragraph.items.reserve(paragraph_utf8.size());
      status = scan_window_from_state(
          paragraph_utf8, 0, 0, paragraph_utf8.size(), false,
          initial_bidi_weak_state(result->paragraph_level), nullptr, nullptr,
          &complete_paragraph);
      if (status != BidiExplicitWindowStatus::ok) {
        result->status = status;
        result->source_bytes_scanned = complete_paragraph.source_bytes_scanned;
        return status;
      }

      detail::resolve_bidi_n0_and_neutral_types(&complete_paragraph);
      detail::apply_implicit_bidi_levels(&complete_paragraph);
      result->items.reserve(window_byte_length);
      const std::size_t window_end =
          window_byte_offset + window_byte_length;
      for (const auto &item : complete_paragraph.items) {
        if (item.source_byte_offset >= window_byte_offset &&
            item.source_byte_offset < window_end)
          result->items.push_back(item);
      }
      result->source_bytes_scanned = complete_paragraph.source_bytes_scanned;
      finalize_window(result);
      result->status = BidiExplicitWindowStatus::ok;
      return result->status;
    }

    result->source_bytes_scanned = paragraph_level_bytes;
    result->items.reserve(window_byte_length);
    status = scan_window_from_state(
        paragraph_utf8, 0, window_byte_offset,
        window_byte_offset + window_byte_length, false,
        initial_bidi_weak_state(result->paragraph_level), nullptr, nullptr,
        result);
    result->status = status;
    return status;
  } catch (...) {
    result->items.clear();
    result->status = BidiExplicitWindowStatus::resource_limit;
    return result->status;
  }
}

BidiExplicitWindowStatus build_bidi_weak_index(
    std::string_view paragraph_utf8, std::uint32_t paragraph_direction,
    BidiWeakIndex *result) noexcept {
  if (result == nullptr) return BidiExplicitWindowStatus::invalid_request;
  *result = BidiWeakIndex{};
  try {
    auto status = build_weak_index(paragraph_utf8, paragraph_direction, result);
    if (status == BidiExplicitWindowStatus::ok) return status;
    result->status = status;
    return status;
  } catch (...) {
    result->status = BidiExplicitWindowStatus::resource_limit;
    return result->status;
  }
}

BidiExplicitWindowStatus resolve_bidi_weak_types_window(
    const BidiWeakIndex& index, std::string_view paragraph_utf8,
    std::size_t window_byte_offset, std::size_t window_byte_length,
    BidiExplicitWindow *result) noexcept {
  if (result == nullptr) return BidiExplicitWindowStatus::invalid_request;
  *result = BidiExplicitWindow{};
  if (index.status != BidiExplicitWindowStatus::ok ||
      index.borrowed_source != paragraph_utf8.data() ||
      index.source_byte_length != paragraph_utf8.size() ||
      index.checkpoint_stride_bytes != kBidiWeakCheckpointStrideBytes ||
      index.checkpoints.empty() ||
      !valid_window_request(paragraph_utf8, window_byte_offset,
                            window_byte_length)) {
    result->status = BidiExplicitWindowStatus::invalid_request;
    return result->status;
  }

  try {
    const auto checkpoint_after = std::upper_bound(
        index.checkpoints.begin(), index.checkpoints.end(), window_byte_offset,
        [](std::size_t offset, const BidiWeakCheckpoint& checkpoint) {
          return offset < checkpoint.source_byte_offset;
        });
    if (checkpoint_after == index.checkpoints.begin()) {
      result->status = BidiExplicitWindowStatus::invalid_request;
      return result->status;
    }
    const auto& checkpoint = *(checkpoint_after - 1);
    result->paragraph_level = index.paragraph_level;
    result->items.reserve(window_byte_length);
    const auto status = scan_window_from_state(
        paragraph_utf8, checkpoint.source_byte_offset, window_byte_offset,
        window_byte_offset + window_byte_length, true, checkpoint.state,
        &index.long_terminator_runs, &index.long_neutral_runs, result);
    result->status = status;
    return status;
  } catch (...) {
    result->items.clear();
    result->status = BidiExplicitWindowStatus::resource_limit;
    return result->status;
  }
}

}  // namespace plainroot::render::prototype
