#include <plainroot/render/text.h>

#include "text_visual_window_api_internal.hpp"

#include <limits>
#include <memory>
#include <new>

namespace {
using plainroot::render::prototype::Status;

}  // namespace

std::uint32_t plainroot_render_text_visual_window_status_value(
    Status status) noexcept {
  switch (status) {
    case Status::ok:
      return PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_OK;
    case Status::invalid_request:
      return PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_INVALID_REQUEST;
    case Status::unsupported_font_set:
      return PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_UNSUPPORTED_FONT_SET;
    case Status::resource_limit:
      return PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_RESOURCE_LIMIT;
    case Status::bidi_analysis_failed:
      return PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_BIDI_ANALYSIS_FAILED;
    case Status::shaping_failed:
      return PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_SHAPING_FAILED;
    case Status::unsupported_visual_runs:
      return PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_UNSUPPORTED_VISUAL_RUNS;
    case Status::anchor_not_found:
      return PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_ANCHOR_NOT_FOUND;
    case Status::cancelled:
      return PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_CANCELLED;
  }
  return PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_INVALID_REQUEST;
}

extern "C" {

plainroot_render_text_visual_window_v1 *
plainroot_render_text_visual_window_create_v1(
    const plainroot_render_text_context *context,
    const plainroot_render_text_visual_window_options_v1 *options) {
  try {
    auto window =
        std::make_unique<plainroot_render_text_visual_window_v1>();
    if (context == nullptr || options == nullptr ||
        options->struct_size != sizeof(*options) ||
        options->output_budget_bytes == 0 ||
        options->paragraph_scratch_budget_bytes == 0 ||
        options->shaping_work_budget_bytes == 0 ||
        options->output_budget_bytes >
            std::numeric_limits<std::size_t>::max() ||
        options->paragraph_scratch_budget_bytes >
            std::numeric_limits<std::size_t>::max() ||
        options->shaping_work_budget_bytes >
            std::numeric_limits<std::size_t>::max())
      return window.release();

    window->result =
        plainroot::render::prototype::shape_progressive_visual_window(
            context, &options->paragraph, options->document_byte_base,
            options->anchor_document_byte_offset, options->anchor_affinity,
            options->extent_before, options->extent_after,
            static_cast<std::size_t>(options->output_budget_bytes),
            static_cast<std::size_t>(
                options->paragraph_scratch_budget_bytes),
            static_cast<std::size_t>(options->shaping_work_budget_bytes));
    return window.release();
  } catch (...) {
    return nullptr;
  }
}

void plainroot_render_text_visual_window_destroy_v1(
    plainroot_render_text_visual_window_v1 *window) {
  delete window;
}

int plainroot_render_text_visual_window_get_metrics_v1(
    const plainroot_render_text_visual_window_v1 *window,
    plainroot_render_text_visual_window_metrics_v1 *metrics) {
  if (window == nullptr || metrics == nullptr ||
      metrics->struct_size != sizeof(*metrics))
    return 0;
  const auto &result = window->result;
  const auto &visual = result.window;
  metrics->status = plainroot_render_text_visual_window_status_value(
      visual.status);
  metrics->anchor_document_byte_offset =
      visual.anchor_document_byte_offset;
  metrics->anchor_affinity = visual.anchor_affinity;
  metrics->reserved = 0;
  metrics->fragment_count = visual.fragments.size();
  metrics->caret_count = visual.carets.size();
  metrics->glyph_count = visual.glyph_count;
  metrics->shaped_source_bytes = result.shaped_source_bytes;
  metrics->source_bytes_scanned = result.source_bytes_scanned;
  metrics->paragraph_scratch_bytes_estimate =
      visual.paragraph_scratch_bytes_estimate;
  metrics->output_bytes_estimate = visual.output_bytes_estimate;
  metrics->expansion_iterations = result.expansion_iterations;
  metrics->visual_runs_shaped = result.visual_runs_shaped;
  metrics->paragraph_decode_ms = visual.paragraph_decode_ms;
  metrics->bidi_itemization_ms = visual.bidi_itemization_ms;
  metrics->progressive_shaping_ms = result.progressive_shaping_ms;
  metrics->actual_visual_left = visual.actual_visual_left;
  metrics->actual_visual_right = visual.actual_visual_right;
  metrics->touches_visual_left_run_edge =
      visual.touches_visual_left_run_edge ? 1U : 0U;
  metrics->touches_visual_right_run_edge =
      visual.touches_visual_right_run_edge ? 1U : 0U;
  metrics->visual_left_run_edge_x = visual.visual_left_run_edge_x;
  metrics->visual_right_run_edge_x = visual.visual_right_run_edge_x;
  return 1;
}

int plainroot_render_text_visual_window_get_fragment_v1(
    const plainroot_render_text_visual_window_v1 *window, size_t index,
    plainroot_render_text_visual_window_fragment_v1 *fragment) {
  if (window == nullptr || fragment == nullptr ||
      fragment->struct_size != sizeof(*fragment) ||
      index >= window->result.window.fragments.size())
    return 0;
  const auto &source = window->result.window.fragments[index];
  fragment->direction = source.direction;
  fragment->script_tag = source.script_tag;
  fragment->reserved = 0;
  fragment->run_document_byte_start = source.run_document_byte_start;
  fragment->run_document_byte_end = source.run_document_byte_end;
  fragment->document_byte_start = source.document_byte_start;
  fragment->document_byte_end = source.document_byte_end;
  fragment->visual_order = source.visual_order;
  fragment->layout = source.layout.get();
  return 1;
}

int plainroot_render_text_visual_window_get_caret_v1(
    const plainroot_render_text_visual_window_v1 *window, size_t index,
    plainroot_render_text_visual_window_caret_v1 *caret) {
  if (window == nullptr || caret == nullptr ||
      caret->struct_size != sizeof(*caret) ||
      index >= window->result.window.carets.size())
    return 0;
  const auto &source = window->result.window.carets[index];
  caret->affinity = source.affinity;
  caret->document_byte_offset = source.document_byte_offset;
  caret->x = source.x;
  return 1;
}

}  // extern "C"
