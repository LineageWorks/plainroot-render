#include "text_window_progressive_internal.hpp"
#include "text_font_fallback.hpp"

#include <unicode/ubidi.h>
#include <unicode/utypes.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

namespace plainroot::render::prototype {
namespace {

using UBiDiPtr = std::unique_ptr<UBiDi, decltype(&ubidi_close)>;

constexpr std::size_t kIcuBytesPerUnitEstimate = 32;
constexpr std::size_t kIcuFixedAllocationEstimate = 64 * 1024;

bool add_size(std::size_t value, std::size_t *total) {
  if (total == nullptr ||
      value > std::numeric_limits<std::size_t>::max() - *total)
    return false;
  *total += value;
  return true;
}

bool add_array(std::size_t count, std::size_t element_size,
               std::size_t *total) {
  return element_size == 0 ||
         (count <= std::numeric_limits<std::size_t>::max() / element_size &&
          add_size(count * element_size, total));
}

IcuBidiStatus status_from_icu(UErrorCode status) {
  return status == U_MEMORY_ALLOCATION_ERROR || status == U_BUFFER_OVERFLOW_ERROR
             ? IcuBidiStatus::resource_limit
             : IcuBidiStatus::failed;
}

std::uint32_t script_tag_for(hb_script_t script) {
  if (script == HB_SCRIPT_COMMON || script == HB_SCRIPT_INHERITED ||
      script == HB_SCRIPT_UNKNOWN)
    return 0;
  return hb_script_to_iso15924_tag(script);
}

std::uint32_t resolved_script(std::uint32_t scalar,
                              std::uint32_t *last_strong,
                              std::uint32_t fallback_script) {
  const auto tag = script_tag_for(hb_unicode_script(
      hb_unicode_funcs_get_default(), static_cast<hb_codepoint_t>(scalar)));
  if (tag != 0) {
    *last_strong = tag;
    return tag;
  }
  return *last_strong == 0 ? fallback_script : *last_strong;
}

bool append_visual_script_run(std::size_t first, std::size_t end,
                              UBiDiDirection direction,
                              std::uint32_t script_tag,
                              std::size_t *next_visual_first,
                              std::vector<ProgressiveRunRef> *runs) {
  if (first >= end || end > INT_MAX || first > INT_MAX ||
      next_visual_first == nullptr ||
      *next_visual_first > UINT32_MAX ||
      end - first > UINT32_MAX - *next_visual_first ||
      (direction != UBIDI_LTR && direction != UBIDI_RTL))
    return false;
  const auto encoded_first = static_cast<std::uint32_t>(first) |
                             (direction == UBIDI_RTL ? 0x80000000U : 0U);
  runs->push_back({encoded_first, static_cast<std::uint32_t>(end),
                   static_cast<std::uint32_t>(*next_visual_first), script_tag});
  *next_visual_first += end - first;
  return true;
}

}  // namespace

IcuBidiStatus build_progressive_runs_icu(
    const plainroot_render_text_context *context,
    const std::vector<std::uint32_t> &graphemes,
    const std::vector<FriBidiChar> &logical,
    const std::vector<detail::Codepoint> &codepoints,
    std::uint32_t direction, std::uint32_t fallback_script,
    std::vector<std::uint32_t> *script_scratch,
    std::vector<ProgressiveRunRef> *runs,
    std::size_t scratch_budget_bytes, std::size_t base_scratch_bytes,
    std::size_t *scratch_bytes_estimate) {
  if (logical.empty() || logical.size() != codepoints.size() ||
      logical.size() > static_cast<std::size_t>(INT_MAX) ||
      script_scratch == nullptr || runs == nullptr ||
      scratch_bytes_estimate == nullptr ||
      (direction != PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO &&
       direction != PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR &&
       direction != PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL))
    return IcuBidiStatus::failed;

  std::size_t utf16_length = 0;
  for (const FriBidiChar scalar : logical) {
    const std::size_t units = scalar > 0xffff ? 2 : 1;
    if (utf16_length > std::numeric_limits<std::size_t>::max() - units)
      return IcuBidiStatus::resource_limit;
    utf16_length += units;
  }
  if (utf16_length == 0 ||
      utf16_length > static_cast<std::size_t>(INT_MAX))
    return IcuBidiStatus::resource_limit;

  std::size_t icu_internal_estimate = 0;
  std::size_t peak = base_scratch_bytes;
  if (!add_array(utf16_length, sizeof(UChar), &peak) ||
      !add_array(utf16_length, sizeof(std::int32_t), &peak) ||
      !add_array(utf16_length, kIcuBytesPerUnitEstimate,
                 &icu_internal_estimate) ||
      !add_size(kIcuFixedAllocationEstimate, &icu_internal_estimate) ||
      !add_size(icu_internal_estimate, &peak))
    return IcuBidiStatus::resource_limit;
  *scratch_bytes_estimate = peak;
  if (peak > scratch_budget_bytes)
    return IcuBidiStatus::resource_limit;

  try {
    std::vector<UChar> utf16;
    std::vector<std::int32_t> unit_to_codepoint;
    utf16.reserve(utf16_length);
    unit_to_codepoint.reserve(utf16_length);
    std::size_t actual_peak = base_scratch_bytes;
    if (!add_array(utf16.capacity(), sizeof(UChar), &actual_peak) ||
        !add_array(unit_to_codepoint.capacity(), sizeof(std::int32_t),
                   &actual_peak) ||
        !add_size(icu_internal_estimate, &actual_peak))
      return IcuBidiStatus::resource_limit;
    *scratch_bytes_estimate = actual_peak;
    if (actual_peak > scratch_budget_bytes)
      return IcuBidiStatus::resource_limit;

    for (std::size_t index = 0; index < logical.size(); ++index) {
      const std::uint32_t scalar = logical[index];
      if (scalar <= 0xffff) {
        utf16.push_back(static_cast<UChar>(scalar));
        unit_to_codepoint.push_back(static_cast<std::int32_t>(index));
      } else {
        const std::uint32_t supplementary = scalar - 0x10000;
        utf16.push_back(static_cast<UChar>(0xd800 + (supplementary >> 10)));
        utf16.push_back(
            static_cast<UChar>(0xdc00 + (supplementary & 0x3ff)));
        unit_to_codepoint.push_back(static_cast<std::int32_t>(index));
        unit_to_codepoint.push_back(static_cast<std::int32_t>(index));
      }
    }

    UErrorCode status = U_ZERO_ERROR;
    // The run count is text-dependent and usually much smaller than the
    // paragraph length. Let ICU grow run storage to avoid reserving one slot
    // per UTF-16 code unit for large paragraphs.
    UBiDiPtr paragraph(
        ubidi_openSized(static_cast<int32_t>(utf16_length),
                        0, &status),
        &ubidi_close);
    if (U_FAILURE(status) || paragraph == nullptr)
      return status_from_icu(status);

    const UBiDiLevel para_level =
        direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO
            ? UBIDI_DEFAULT_LTR
            : direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL
                  ? UBIDI_RTL
                  : UBIDI_LTR;
    ubidi_setPara(paragraph.get(), utf16.data(),
                  static_cast<int32_t>(utf16_length), para_level, nullptr,
                  &status);
    if (U_FAILURE(status)) return status_from_icu(status);

    UBiDiPtr line(ubidi_open(), &ubidi_close);
    if (line == nullptr) return IcuBidiStatus::resource_limit;
    ubidi_setLine(paragraph.get(), 0, static_cast<int32_t>(utf16_length),
                  line.get(), &status);
    if (U_FAILURE(status)) return status_from_icu(status);

    const int32_t bidi_run_count = ubidi_countRuns(line.get(), &status);
    if (U_FAILURE(status)) return status_from_icu(status);
    if (bidi_run_count <= 0) return IcuBidiStatus::failed;

    script_scratch->resize(logical.size());
    text_detail::FontFallbackCache fallback(context);
    const auto is_boundary = [&](std::size_t index) {
      return std::binary_search(graphemes.begin(), graphemes.end(),
                                codepoints[index].byte_start);
    };
    const auto visit_runs = [&](std::size_t first, std::size_t end, auto emit) {
      while (first < end) {
        const auto script = (*script_scratch)[first];
        std::size_t next = first + 1;
        while (next < end && (*script_scratch)[next] == script) ++next;
        fallback.for_each_run(logical, first, next, is_boundary, [&](std::size_t start, std::size_t stop, std::size_t) {
          emit(start, stop, script);
        });
        first = next;
      }
    };
    std::size_t script_run_count = 0;
    for (int32_t bidi_index = 0; bidi_index < bidi_run_count; ++bidi_index) {
      int32_t logical_start = 0;
      int32_t run_length = 0;
      const UBiDiDirection bidi_direction =
          ubidi_getVisualRun(line.get(), bidi_index, &logical_start,
                             &run_length);
      if (logical_start < 0 || run_length <= 0 ||
          static_cast<std::size_t>(logical_start) >= unit_to_codepoint.size() ||
          static_cast<std::size_t>(run_length) >
              unit_to_codepoint.size() -
                  static_cast<std::size_t>(logical_start) ||
          (bidi_direction != UBIDI_LTR && bidi_direction != UBIDI_RTL))
        return IcuBidiStatus::failed;
      const std::size_t unit_end =
          static_cast<std::size_t>(logical_start + run_length - 1);
      const std::size_t first = static_cast<std::size_t>(
          unit_to_codepoint[static_cast<std::size_t>(logical_start)]);
      const std::size_t end = static_cast<std::size_t>(
          unit_to_codepoint[unit_end]) + 1;
      if (first >= end || end > logical.size())
        return IcuBidiStatus::failed;

      std::uint32_t last_strong = 0;
      for (std::size_t index = first; index < end; ++index) {
        const auto tag = resolved_script(logical[index], &last_strong,
                                         fallback_script);
        if (index > first && context->fonts.size() > 1 &&
            tag != (*script_scratch)[index - 1] && !is_boundary(index)) {
          (*script_scratch)[index] = last_strong = (*script_scratch)[index - 1];
        } else {
          (*script_scratch)[index] = tag;
        }
      }
      visit_runs(first, end, [&](std::size_t, std::size_t, std::uint32_t) {
        ++script_run_count;
      });
    }

    std::size_t run_bytes = 0;
    if (!add_array(script_run_count, sizeof(ProgressiveRunRef), &run_bytes) ||
        !add_size(run_bytes, &actual_peak))
      return IcuBidiStatus::resource_limit;
    *scratch_bytes_estimate = actual_peak;
    if (actual_peak > scratch_budget_bytes)
      return IcuBidiStatus::resource_limit;
    runs->reserve(script_run_count);
    actual_peak = base_scratch_bytes;
    if (!add_array(utf16.capacity(), sizeof(UChar), &actual_peak) ||
        !add_array(unit_to_codepoint.capacity(), sizeof(std::int32_t),
                   &actual_peak) ||
        !add_size(icu_internal_estimate, &actual_peak) ||
        !add_array(runs->capacity(), sizeof(ProgressiveRunRef),
                   &actual_peak))
      return IcuBidiStatus::resource_limit;
    *scratch_bytes_estimate = actual_peak;
    if (actual_peak > scratch_budget_bytes)
      return IcuBidiStatus::resource_limit;

    std::size_t next_visual_first = 0;
    for (int32_t bidi_index = 0; bidi_index < bidi_run_count; ++bidi_index) {
      int32_t logical_start = 0;
      int32_t run_length = 0;
      const UBiDiDirection bidi_direction =
          ubidi_getVisualRun(line.get(), bidi_index, &logical_start,
                             &run_length);
      const std::size_t unit_end =
          static_cast<std::size_t>(logical_start + run_length - 1);
      const std::size_t first = static_cast<std::size_t>(
          unit_to_codepoint[static_cast<std::size_t>(logical_start)]);
      const std::size_t end = static_cast<std::size_t>(
          unit_to_codepoint[unit_end]) + 1;
      const auto initial_size = runs->size();
      const auto visual_start = next_visual_first;
      bool valid = true;
      visit_runs(first, end, [&](std::size_t start, std::size_t stop,
                                 std::uint32_t script) {
        valid = valid && append_visual_script_run(start, stop, bidi_direction,
                                                  script, &next_visual_first, runs);
        if (valid && bidi_direction == UBIDI_RTL)
          runs->back().visual_first = static_cast<std::uint32_t>(visual_start + end - stop);
      });
      if (!valid) return IcuBidiStatus::failed;
      if (bidi_direction == UBIDI_RTL)
        std::reverse(runs->begin() + initial_size, runs->end());
    }
    if (runs->size() != script_run_count ||
        next_visual_first != logical.size())
      return IcuBidiStatus::failed;
    std::size_t retained_peak = base_scratch_bytes;
    if (!add_array(runs->capacity(), sizeof(ProgressiveRunRef),
                   &retained_peak))
      return IcuBidiStatus::resource_limit;
    *scratch_bytes_estimate = std::max(actual_peak, retained_peak);
    if (*scratch_bytes_estimate > scratch_budget_bytes)
      return IcuBidiStatus::resource_limit;
  } catch (...) {
    return IcuBidiStatus::resource_limit;
  }
  return IcuBidiStatus::ok;
}

}  // namespace plainroot::render::prototype
