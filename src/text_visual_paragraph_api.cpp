#include <plainroot/render/text.h>

#include "text_visual_window_api_internal.hpp"

#include <limits>
#include <memory>
#include <new>

extern "C" {

plainroot_render_text_visual_paragraph_v1 *
plainroot_render_text_visual_paragraph_create_v1(
    const plainroot_render_text_context *context,
    const plainroot_render_text_visual_paragraph_options_v1 *options) {
  try {
    auto paragraph =
        std::make_unique<plainroot_render_text_visual_paragraph_v1>();
    if (options == nullptr || options->struct_size != sizeof(*options) ||
        options->scratch_budget_bytes == 0 ||
        options->scratch_budget_bytes >
            std::numeric_limits<std::size_t>::max())
      return paragraph.release();

    plainroot::render::prototype::analyze_progressive_visual_paragraph(
        context, &options->paragraph, options->paragraph.direction,
        options->document_byte_base,
        static_cast<std::size_t>(options->scratch_budget_bytes),
        &paragraph->analysis);
    return paragraph.release();
  } catch (...) {
    return nullptr;
  }
}

plainroot_render_text_visual_paragraph_v1 *
plainroot_render_text_visual_paragraph_create_v2(
    const plainroot_render_text_context *context,
    const plainroot_render_text_visual_paragraph_options_v2 *options) {
  try {
    auto paragraph =
        std::make_unique<plainroot_render_text_visual_paragraph_v1>();
    if (options == nullptr || options->struct_size != sizeof(*options) ||
        options->reserved != 0 ||
        options->base.struct_size != sizeof(options->base) ||
        options->base.scratch_budget_bytes == 0 ||
        options->base.scratch_budget_bytes >
            std::numeric_limits<std::size_t>::max() ||
        options->paragraph_direction >
            PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL)
      return paragraph.release();

    plainroot::render::prototype::analyze_progressive_visual_paragraph(
        context, &options->base.paragraph, options->paragraph_direction,
        options->base.document_byte_base,
        static_cast<std::size_t>(options->base.scratch_budget_bytes),
        &paragraph->analysis);
    return paragraph.release();
  } catch (...) {
    return nullptr;
  }
}

plainroot_render_text_visual_paragraph_v1 *
plainroot_render_text_visual_paragraph_create_v3(
    const plainroot_render_text_context *context,
    const plainroot_render_text_visual_paragraph_options_v2 *options,
    plainroot_render_text_cancel_requested_fn_v1 cancel_requested,
    void *cancel_user_data) {
  try {
    auto paragraph =
        std::make_unique<plainroot_render_text_visual_paragraph_v1>();
    if (options == nullptr || options->struct_size != sizeof(*options) ||
        options->reserved != 0 ||
        options->base.struct_size != sizeof(options->base) ||
        options->base.scratch_budget_bytes == 0 ||
        options->base.scratch_budget_bytes >
            std::numeric_limits<std::size_t>::max() ||
        options->paragraph_direction >
            PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL)
      return paragraph.release();

    plainroot::render::prototype::analyze_progressive_visual_paragraph(
        context, &options->base.paragraph, options->paragraph_direction,
        options->base.document_byte_base,
        static_cast<std::size_t>(options->base.scratch_budget_bytes),
        &paragraph->analysis, cancel_requested, cancel_user_data);
    return paragraph.release();
  } catch (...) {
    return nullptr;
  }
}

void plainroot_render_text_visual_paragraph_destroy_v1(
    plainroot_render_text_visual_paragraph_v1 *paragraph) {
  delete paragraph;
}

int plainroot_render_text_visual_paragraph_get_metrics_v1(
    const plainroot_render_text_visual_paragraph_v1 *paragraph,
    plainroot_render_text_visual_paragraph_metrics_v1 *metrics) {
  if (paragraph == nullptr || metrics == nullptr ||
      metrics->struct_size != sizeof(*metrics))
    return 0;
  const auto &analysis = paragraph->analysis;
  metrics->status =
      plainroot_render_text_visual_window_status_value(analysis.status);
  metrics->document_byte_base = analysis.document_byte_base;
  metrics->source_byte_length = analysis.source_byte_length;
  metrics->source_bytes_scanned = analysis.source_bytes_scanned;
  metrics->retained_scratch_bytes = analysis.retained_scratch_bytes;
  metrics->peak_analysis_scratch_bytes = analysis.peak_analysis_scratch_bytes;
  metrics->visual_run_count = analysis.runs.size();
  metrics->paragraph_decode_ms = analysis.paragraph_decode_ms;
  metrics->bidi_itemization_ms = analysis.bidi_itemization_ms;
  return 1;
}

plainroot_render_text_visual_window_v1 *
plainroot_render_text_visual_paragraph_create_window_v1(
    const plainroot_render_text_visual_paragraph_v1 *paragraph,
    const plainroot_render_text_visual_paragraph_window_options_v1 *options) {
  try {
    auto window = std::make_unique<plainroot_render_text_visual_window_v1>();
    if (paragraph == nullptr || options == nullptr ||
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
        plainroot::render::prototype::shape_progressive_visual_paragraph_window(
            paragraph->analysis, options->anchor_document_byte_offset,
            options->anchor_affinity, options->extent_before,
            options->extent_after,
            static_cast<std::size_t>(options->output_budget_bytes),
            static_cast<std::size_t>(
                options->paragraph_scratch_budget_bytes),
            static_cast<std::size_t>(options->shaping_work_budget_bytes));
    return window.release();
  } catch (...) {
    return nullptr;
  }
}

}  // extern "C"
