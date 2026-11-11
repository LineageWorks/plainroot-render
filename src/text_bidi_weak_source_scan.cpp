#include "text_bidi_weak_source_internal.hpp"

#include "text_bidi_explicit_state.hpp"
#include "text_bidi_implicit_levels.hpp"
#include "text_bidi_source.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>

#include <plainroot/render/text.h>
#include <unicode/uchar.h>

namespace plainroot::render::prototype::source_impl {
namespace {

using detail::BidiUtf8Scanner;
using detail::BidiWeakStepResult;
using detail::BidiWeakTypePatch;
using detail::initial_bidi_weak_state;
using detail::process_bidi_weak_codepoint;

} // namespace

bool valid_paragraph_direction(std::uint32_t direction) {
  return direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO ||
         direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR ||
         direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL;
}

BidiExplicitWindowStatus
choose_paragraph_level(const BidiParagraphSource &source,
                       std::uint32_t direction, std::uint32_t *level,
                       std::uint64_t *bytes_scanned,
                       std::uint64_t *bytes_read) {
  if (level == nullptr || !valid_paragraph_direction(direction))
    return BidiExplicitWindowStatus::invalid_request;
  if (direction != PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO) {
    *level = direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL ? 1 : 0;
    return BidiExplicitWindowStatus::ok;
  }

  BidiUtf8Scanner scanner(source);
  auto status = scanner.seek(0);
  if (status != BidiExplicitWindowStatus::ok)
    return status;
  std::uint32_t isolate_depth = 0;
  while (true) {
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    std::uint32_t codepoint = 0;
    bool has_value = false;
    status = scanner.next(&start, &end, &codepoint, &has_value);
    if (status != BidiExplicitWindowStatus::ok) {
      *bytes_read += scanner.source_bytes_read();
      return status;
    }
    if (!has_value)
      break;
    *bytes_scanned += end - start;
    const auto type = u_charDirection(static_cast<UChar32>(codepoint));
    if (type == U_BLOCK_SEPARATOR) {
      *bytes_read += scanner.source_bytes_read();
      return BidiExplicitWindowStatus::paragraph_separator;
    }
    if (type == U_LEFT_TO_RIGHT_ISOLATE || type == U_RIGHT_TO_LEFT_ISOLATE ||
        type == U_FIRST_STRONG_ISOLATE) {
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
      *level = 0;
      *bytes_read += scanner.source_bytes_read();
      return BidiExplicitWindowStatus::ok;
    }
    if (type == U_RIGHT_TO_LEFT || type == U_RIGHT_TO_LEFT_ARABIC) {
      *level = 1;
      *bytes_read += scanner.source_bytes_read();
      return BidiExplicitWindowStatus::ok;
    }
  }
  *level = 0;
  *bytes_read += scanner.source_bytes_read();
  return BidiExplicitWindowStatus::ok;
}

BidiExplicitWindowStatus
validate_window_request(const BidiParagraphSource &source, std::uint32_t offset,
                        std::uint32_t length, BidiExplicitWindow *result) {
  auto status = detail::validate_bidi_source(source);
  if (status != BidiExplicitWindowStatus::ok)
    return status;
  if (length == 0 || length > kBidiExplicitWindowMaximumBytes ||
      offset > source.byte_length || length > source.byte_length - offset)
    return BidiExplicitWindowStatus::invalid_request;

  bool boundary = false;
  status = detail::bidi_source_utf8_boundary(source, offset, &boundary,
                                             &result->source_bytes_read);
  if (status != BidiExplicitWindowStatus::ok)
    return status;
  if (!boundary)
    return BidiExplicitWindowStatus::invalid_request;
  status = detail::bidi_source_utf8_boundary(source, offset + length, &boundary,
                                             &result->source_bytes_read);
  if (status != BidiExplicitWindowStatus::ok)
    return status;
  if (!boundary)
    return BidiExplicitWindowStatus::invalid_request;
  return BidiExplicitWindowStatus::ok;
}

void append_window_item(BidiExplicitWindow *result, std::uint32_t offset,
                        std::uint32_t codepoint,
                        const detail::ExplicitCodepointResult &explicit_result,
                        std::uint32_t window_start, std::uint32_t window_end) {
  if (offset < window_start || offset >= window_end)
    return;
  result->items.push_back(
      {offset, codepoint, explicit_result.level, explicit_result.level,
       explicit_result.original_type,
       explicit_result.effective_type, explicit_result.effective_type,
       explicit_result.removed_from_implicit});
  result->items.back().weak_resolved_bidi_type =
      explicit_result.effective_type;
}

void apply_weak_patches(BidiExplicitWindow *result,
                        const BidiWeakStepResult &step) {
  for (std::uint8_t patch_index = 0; patch_index < step.weak_patch_count;
       ++patch_index) {
    const BidiWeakTypePatch &patch = step.weak_patches[patch_index];
    auto item = std::lower_bound(
        result->items.begin(), result->items.end(), patch.source_byte_start,
        [](const BidiExplicitWindowItem &candidate, std::uint32_t offset) {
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

void apply_patches(BidiExplicitWindow *result, const BidiWeakStepResult &step) {
  for (std::uint8_t patch_index = 0; patch_index < step.patch_count;
       ++patch_index) {
    const BidiWeakTypePatch &patch = step.patches[patch_index];
    auto item = std::lower_bound(
        result->items.begin(), result->items.end(), patch.source_byte_start,
        [](const BidiExplicitWindowItem &candidate, std::uint32_t offset) {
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

BidiExplicitWindowStatus scan_window_from_state(
    const BidiParagraphSource &source, std::uint32_t scan_start,
    std::uint32_t window_start, std::uint32_t window_end,
    bool stop_after_window, BidiWeakPassState state,
    const std::vector<BidiWeakTerminatorRun> *long_terminator_runs,
    const std::vector<BidiWeakNeutralRun> *long_neutral_runs,
    BidiExplicitWindow *result) {
  if (scan_start > window_start || window_start >= window_end ||
      window_end > source.byte_length)
    return BidiExplicitWindowStatus::invalid_request;
  bool boundary = false;
  auto status = detail::bidi_source_utf8_boundary(source, scan_start, &boundary,
                                                  &result->source_bytes_read);
  if (status != BidiExplicitWindowStatus::ok)
    return status;
  if (!boundary)
    return BidiExplicitWindowStatus::invalid_request;

  bool pending_et_intersects_window = false;
  bool pending_neutral_intersects_window = false;
  std::size_t long_terminator_run_index = 0;
  std::size_t long_neutral_run_index = 0;
  if (long_terminator_runs != nullptr) {
    const auto run = std::lower_bound(
        long_terminator_runs->begin(), long_terminator_runs->end(), scan_start,
        [](const BidiWeakTerminatorRun &candidate, std::uint32_t offset) {
          return candidate.source_byte_start < offset;
        });
    long_terminator_run_index =
        static_cast<std::size_t>(run - long_terminator_runs->begin());
  }
  if (long_neutral_runs != nullptr) {
    const auto run = std::lower_bound(
        long_neutral_runs->begin(), long_neutral_runs->end(), scan_start,
        [](const BidiWeakNeutralRun &candidate, std::uint32_t offset) {
          return candidate.source_byte_start < offset;
        });
    long_neutral_run_index =
        static_cast<std::size_t>(run - long_neutral_runs->begin());
  }

  BidiUtf8Scanner scanner(source);
  status = scanner.seek(scan_start);
  if (status != BidiExplicitWindowStatus::ok)
    return status;
  std::uint32_t offset = scan_start;
  while (offset < source.byte_length) {
    std::uint32_t source_start = 0;
    std::uint32_t source_end = 0;
    std::uint32_t codepoint = 0;
    bool has_value = false;
    status = scanner.next(&source_start, &source_end, &codepoint, &has_value);
    if (status != BidiExplicitWindowStatus::ok) {
      result->items.clear();
      result->source_bytes_read += scanner.source_bytes_read();
      return status;
    }
    if (!has_value) {
      result->items.clear();
      result->source_bytes_read += scanner.source_bytes_read();
      return BidiExplicitWindowStatus::source_read_failed;
    }
    offset = source_end;
    result->source_bytes_scanned += source_end - source_start;

    if (long_terminator_runs != nullptr &&
        long_terminator_run_index < long_terminator_runs->size() &&
        (*long_terminator_runs)[long_terminator_run_index].source_byte_start ==
            source_start) {
      const auto &long_run = (*long_terminator_runs)[long_terminator_run_index];
      state.pending_et_run = true;
      state.pending_et_start_byte_offset = long_run.source_byte_start;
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
    status =
        process_bidi_weak_codepoint(static_cast<UChar32>(codepoint),
                                    source_start, source_end, &state, &step);
    if (status != BidiExplicitWindowStatus::ok) {
      result->items.clear();
      result->source_bytes_read += scanner.source_bytes_read();
      return status;
    }
    append_window_item(result, source_start, codepoint, step.explicit_result,
                       window_start, window_end);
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

  result->source_bytes_read += scanner.source_bytes_read();
  if (offset == source.byte_length) {
    BidiWeakStepResult final_step;
    detail::finish_bidi_weak_pass(source.byte_length, &state, &final_step);
    apply_weak_patches(result, final_step);
    apply_patches(result, final_step);
  }
  if (result->items.empty())
    return BidiExplicitWindowStatus::invalid_request;
  finalize_window(result);
  return BidiExplicitWindowStatus::ok;
}

} // namespace plainroot::render::prototype::source_impl
