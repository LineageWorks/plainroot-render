#include "text_window_progressive_internal.hpp"

#include <algorithm>
#include <limits>
#include <numeric>

namespace plainroot::render::prototype {
namespace {

using detail::add_bytes;
using detail::vector_capacity_bytes;

bool add_array_bytes(std::size_t count, std::size_t element_size,
                     std::size_t *total) {
  return total != nullptr &&
         (element_size == 0 ||
          (count <= std::numeric_limits<std::size_t>::max() / element_size &&
           add_bytes(count * element_size, total)));
}

bool add_index_capacity(ProgressiveParagraphAnalysis *analysis,
                        std::size_t capacity_bytes,
                        std::size_t scratch_budget_bytes) {
  if (!add_bytes(capacity_bytes, &analysis->retained_scratch_bytes))
    return false;
  analysis->peak_analysis_scratch_bytes = std::max(
      analysis->peak_analysis_scratch_bytes, analysis->retained_scratch_bytes);
  return analysis->peak_analysis_scratch_bytes <= scratch_budget_bytes;
}

void fail(ProgressiveParagraphAnalysis *analysis, Status status) {
  analysis->status = status;
}

}  // namespace

bool build_progressive_run_lookup(
    ProgressiveParagraphAnalysis *analysis,
    std::size_t scratch_budget_bytes) noexcept {
  if (analysis == nullptr) return false;
  try {
    const std::size_t codepoint_count = analysis->codepoints.size();
    if (analysis->runs.empty() || codepoint_count == 0) {
      fail(analysis, Status::bidi_analysis_failed);
      return false;
    }

    if (analysis->runs.size() > codepoint_count / 2) {
      std::size_t map_bytes = 0;
      if (!add_array_bytes(codepoint_count, sizeof(std::uint32_t),
                           &map_bytes) ||
          map_bytes > scratch_budget_bytes -
                          analysis->retained_scratch_bytes) {
        fail(analysis, Status::resource_limit);
        analysis->peak_analysis_scratch_bytes = std::max(
            analysis->peak_analysis_scratch_bytes,
            analysis->retained_scratch_bytes + map_bytes);
        return false;
      }

      analysis->run_index_by_codepoint.reserve(codepoint_count);
      analysis->run_index_by_codepoint.resize(codepoint_count, UINT32_MAX);
      for (std::size_t run_index = 0; run_index < analysis->runs.size();
           ++run_index) {
        const auto &run = analysis->runs[run_index];
        const std::size_t first = run.first_and_direction & 0x7fffffffU;
        const std::size_t end = run.end;
        if (first >= end || end > codepoint_count || run_index > UINT32_MAX) {
          fail(analysis, Status::bidi_analysis_failed);
          return false;
        }
        for (std::size_t index = first; index < end; ++index) {
          auto &mapped_run = analysis->run_index_by_codepoint[index];
          if (mapped_run != UINT32_MAX) {
            fail(analysis, Status::bidi_analysis_failed);
            return false;
          }
          mapped_run = static_cast<std::uint32_t>(run_index);
        }
      }
      if (std::find(analysis->run_index_by_codepoint.begin(),
                    analysis->run_index_by_codepoint.end(), UINT32_MAX) !=
          analysis->run_index_by_codepoint.end()) {
        fail(analysis, Status::bidi_analysis_failed);
        return false;
      }
      if (!add_index_capacity(
              analysis, vector_capacity_bytes(analysis->run_index_by_codepoint),
              scratch_budget_bytes)) {
        fail(analysis, Status::resource_limit);
        return false;
      }
    } else {
      std::size_t index_bytes = 0;
      if (analysis->runs.size() > UINT32_MAX ||
          !add_array_bytes(analysis->runs.size(), sizeof(std::uint32_t),
                           &index_bytes) ||
          index_bytes > scratch_budget_bytes -
                            analysis->retained_scratch_bytes) {
        fail(analysis, Status::resource_limit);
        analysis->peak_analysis_scratch_bytes = std::max(
            analysis->peak_analysis_scratch_bytes,
            analysis->retained_scratch_bytes + index_bytes);
        return false;
      }

      analysis->logical_run_order.resize(analysis->runs.size());
      std::iota(analysis->logical_run_order.begin(),
                analysis->logical_run_order.end(), 0U);
      std::sort(analysis->logical_run_order.begin(),
                analysis->logical_run_order.end(),
                [analysis](std::uint32_t left, std::uint32_t right) {
                  const auto left_first =
                      analysis->runs[left].first_and_direction & 0x7fffffffU;
                  const auto right_first =
                      analysis->runs[right].first_and_direction & 0x7fffffffU;
                  return left_first < right_first;
                });

      std::size_t covered_codepoints = 0;
      for (const auto run_index : analysis->logical_run_order) {
        const auto &run = analysis->runs[run_index];
        const std::size_t first = run.first_and_direction & 0x7fffffffU;
        const std::size_t end = run.end;
        if (first != covered_codepoints || first >= end ||
            end > codepoint_count) {
          fail(analysis, Status::bidi_analysis_failed);
          return false;
        }
        covered_codepoints = end;
      }
      if (covered_codepoints != codepoint_count) {
        fail(analysis, Status::bidi_analysis_failed);
        return false;
      }
      if (!add_index_capacity(
              analysis, vector_capacity_bytes(analysis->logical_run_order),
              scratch_budget_bytes)) {
        fail(analysis, Status::resource_limit);
        return false;
      }
    }
    return true;
  } catch (...) {
    fail(analysis, Status::resource_limit);
    return false;
  }
}

}  // namespace plainroot::render::prototype
