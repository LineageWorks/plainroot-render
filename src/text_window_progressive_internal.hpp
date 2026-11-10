#ifndef PLAINROOT_RENDER_TEXT_WINDOW_PROGRESSIVE_INTERNAL_HPP
#define PLAINROOT_RENDER_TEXT_WINDOW_PROGRESSIVE_INTERNAL_HPP

#include "text_window_internal.hpp"
#include "text_window_prototype.hpp"
#include "text_window_visual_internal.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace plainroot::render::prototype {

struct ProgressiveRunRef final {
  // The high bit of first_and_direction records RTL; paragraph indices are
  // bounded by INT_MAX, leaving that bit available.
  std::uint32_t first_and_direction = 0;
  std::uint32_t end = 0;
};

static_assert(sizeof(ProgressiveRunRef) == 2 * sizeof(std::uint32_t));

enum class IcuBidiStatus { ok, resource_limit, failed };

IcuBidiStatus build_progressive_runs_icu(
    const std::vector<FriBidiChar> &logical,
    const std::vector<detail::Codepoint> &codepoints,
    std::uint32_t direction, std::uint32_t fallback_script,
    std::vector<std::uint32_t> *script_scratch,
    std::vector<ProgressiveRunRef> *runs,
    std::size_t scratch_budget_bytes, std::size_t base_scratch_bytes,
    std::size_t *scratch_bytes_estimate);

bool progressive_windows_match(const VisualWindowResult &left,
                               const VisualWindowResult &right);

bool make_progressive_candidate_window(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t document_byte_base, std::size_t anchor_local,
    std::uint32_t anchor_affinity, float extent_before, float extent_after,
    std::size_t item_start, std::size_t item_end,
    const detail::Run &paragraph_run,
    const std::vector<std::uint32_t> &graphemes,
    std::size_t output_budget_bytes, std::size_t scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes, std::size_t base_scratch_bytes,
    std::size_t previous_output_bytes, std::size_t *shape_work_bytes,
    double *shape_ms, VisualWindowResult *window, bool *covers_extent,
    bool *full_run, bool *budget_exceeded, bool *anchor_not_found);

ProgressiveWindowResult shape_progressive_run_window(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t document_byte_base, std::size_t anchor_local,
    std::uint32_t anchor_affinity, float extent_before, float extent_after,
    const detail::Run &run, const std::vector<std::uint32_t> &graphemes,
    bool graphemes_reach_run_start, bool graphemes_reach_run_end,
    std::size_t output_budget_bytes, std::size_t scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes, std::size_t base_scratch_bytes,
    std::size_t persistent_output_bytes, std::size_t initial_work_bytes);

ProgressiveWindowResult shape_progressive_visual_runs(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t document_byte_base, std::size_t anchor_local,
    std::uint32_t anchor_affinity, float extent_before, float extent_after,
    const std::vector<ProgressiveRunRef> &runs,
    const std::vector<detail::Codepoint> &codepoints,
    const std::vector<FriBidiChar> &logical,
    const std::vector<std::uint32_t> &script_scratch,
    std::size_t source_byte_length,
    const std::vector<std::uint32_t> &graphemes,
    std::size_t output_budget_bytes, std::size_t scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes, std::size_t base_scratch_bytes);

} // namespace plainroot::render::prototype

#endif
