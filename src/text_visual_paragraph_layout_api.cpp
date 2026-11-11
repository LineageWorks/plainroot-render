#include <plainroot/render/text.h>

#include "text_font_fallback.hpp"
#include "text_internal.hpp"
#include "text_visual_paragraph_range_internal.hpp"
#include "text_visual_window_api_internal.hpp"
#include "text_window_internal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

namespace {

using plainroot::render::prototype::ProgressiveParagraphAnalysis;
using plainroot::render::prototype::ProgressiveRunRef;
using plainroot::render::prototype::Status;

constexpr std::uint32_t kRtlBit = 0x80000000U;

bool range_is_grapheme_aligned(const ProgressiveParagraphAnalysis &analysis,
                               std::size_t start, std::size_t end) {
  return std::binary_search(analysis.graphemes.begin(),
                            analysis.graphemes.end(),
                            static_cast<std::uint32_t>(start)) &&
         std::binary_search(analysis.graphemes.begin(),
                            analysis.graphemes.end(),
                            static_cast<std::uint32_t>(end));
}

bool run_byte_range(const ProgressiveParagraphAnalysis &analysis,
                    const ProgressiveRunRef &run, std::size_t *start,
                    std::size_t *end) {
  const std::size_t first = run.first_and_direction & ~kRtlBit;
  const std::size_t last = run.end;
  if (start == nullptr || end == nullptr || first >= last ||
      last > analysis.codepoints.size())
    return false;
  *start = analysis.codepoints[first].byte_start;
  *end = last < analysis.codepoints.size()
             ? analysis.codepoints[last].byte_start
             : analysis.source_byte_length;
  return *start < *end;
}

plainroot_render_text_layout *create_range_layout(
    const ProgressiveParagraphAnalysis &analysis,
    std::size_t range_start, std::size_t range_end,
    std::size_t output_budget_bytes,
    std::size_t additional_shape_input_budget_bytes,
    bool preserve_paragraph_visual_positions) {
  if (analysis.status != Status::ok || analysis.context == nullptr ||
      analysis.context->fonts.empty() || analysis.options.utf8 == nullptr ||
      range_start >= range_end || range_end > analysis.source_byte_length ||
      range_end - range_start >
          PLAINROOT_RENDER_TEXT_VISUAL_PARAGRAPH_RANGE_MAX_BYTES_V1 ||
      output_budget_bytes < range_end - range_start ||
      !range_is_grapheme_aligned(analysis, range_start, range_end))
    return nullptr;
  if (preserve_paragraph_visual_positions &&
      plainroot::render::prototype::visual_paragraph_direct_range_applies(
          analysis.source_byte_length)) {
    try {
      return plainroot::render::prototype::create_visual_paragraph_direct_range(
          analysis, range_start, range_end, output_budget_bytes,
          additional_shape_input_budget_bytes);
    } catch (...) {
      return nullptr;
    }
  }

  try {
    auto layout = std::make_unique<plainroot_render_text_layout>();
    layout->font = analysis.context->fonts.front();
    layout->fonts = analysis.context->fonts;
    layout->text.assign(analysis.options.utf8 + range_start,
                        range_end - range_start);
    layout->metrics.struct_size = sizeof(layout->metrics);
    layout->metrics.font_size = analysis.options.font_size;

    auto options = analysis.options;
    options.language = analysis.has_language ? analysis.language.c_str() : nullptr;

    float visual_x = 0.0F;
    float ascent = 0.0F;
    float descent = 0.0F;
    float line_gap = 0.0F;
    float ink_left = 0.0F;
    float ink_top = 0.0F;
    float ink_right = 0.0F;
    float ink_bottom = 0.0F;
    bool have_ink = false;
    std::size_t first_selected_run = analysis.runs.size();
    std::size_t last_selected_run = 0;
    if (preserve_paragraph_visual_positions) {
      for (std::size_t index = 0; index < analysis.runs.size(); ++index) {
        std::size_t run_start = 0;
        std::size_t run_end = 0;
        if (!run_byte_range(analysis, analysis.runs[index], &run_start,
                            &run_end))
          return nullptr;
        if (std::max(run_start, range_start) >=
            std::min(run_end, range_end))
          continue;
        first_selected_run = std::min(first_selected_run, index);
        last_selected_run = index;
      }
      if (first_selected_run == analysis.runs.size()) return nullptr;
    }
    std::size_t additional_shape_input_used = 0;

    for (std::size_t index = 0; index < analysis.runs.size(); ++index) {
      const auto &run = analysis.runs[index];
      std::size_t run_start = 0;
      std::size_t run_end = 0;
      if (!run_byte_range(analysis, run, &run_start, &run_end))
        return nullptr;
      const std::size_t selected_start = std::max(run_start, range_start);
      const std::size_t selected_end = std::min(run_end, range_end);
      const std::size_t full_run_first =
          run.first_and_direction & ~kRtlBit;
      const std::size_t font_index =
          plainroot::render::text_detail::fallback_font_for(
              analysis.context, analysis.logical, full_run_first, run.end);
      if (font_index >= analysis.context->fonts.size()) return nullptr;

      const std::uint32_t direction = (run.first_and_direction & kRtlBit) != 0
                                          ? PLAINROOT_RENDER_TEXT_RTL
                                          : PLAINROOT_RENDER_TEXT_LTR;

      if (selected_start >= selected_end) {
        if (preserve_paragraph_visual_positions &&
            index > first_selected_run && index < last_selected_run) {
          const std::size_t input_bytes = run_end - run_start;
          if (input_bytes > additional_shape_input_budget_bytes ||
              additional_shape_input_used >
                  additional_shape_input_budget_bytes - input_bytes)
            return nullptr;
          auto omitted = plainroot::render::prototype::detail::shape_item(
              analysis.context, &options, run_start, run_end, direction,
              run.script_tag, font_index);
          if (!omitted || !std::isfinite(omitted->metrics.advance_x))
            return nullptr;
          additional_shape_input_used += input_bytes;
          visual_x += omitted->metrics.advance_x;
          if (!std::isfinite(visual_x)) return nullptr;
        }
        continue;
      }

      const bool shape_full_run =
          preserve_paragraph_visual_positions &&
          (selected_start != run_start || selected_end != run_end);
      const std::size_t shape_start = shape_full_run ? run_start : selected_start;
      const std::size_t shape_end = shape_full_run ? run_end : selected_end;
      if (shape_full_run) {
        const std::size_t input_bytes = run_end - run_start;
        if (input_bytes > additional_shape_input_budget_bytes ||
            additional_shape_input_used >
                additional_shape_input_budget_bytes - input_bytes)
          return nullptr;
        additional_shape_input_used += input_bytes;
      }
      auto shaped = plainroot::render::prototype::detail::shape_item(
          analysis.context, &options, shape_start, shape_end, direction,
          run.script_tag, font_index);
      if (!shaped) return nullptr;

      const float run_width = shaped->metrics.advance_x;
      const bool negative_rtl_advances =
          direction == PLAINROOT_RENDER_TEXT_RTL &&
          std::any_of(shaped->glyphs.begin(), shaped->glyphs.end(),
                      [](const auto &glyph) { return glyph.advance_x < 0.0F; });
      const float run_shift =
          visual_x + (negative_rtl_advances ? run_width : 0.0F);
      if (!std::isfinite(run_width) || !std::isfinite(run_shift))
        return nullptr;

      const std::size_t cluster_shift = selected_start - range_start;
      for (std::size_t index = 0; index < shaped->glyphs.size(); ++index) {
        auto glyph = shaped->glyphs[index];
        if (shape_full_run) {
          if (glyph.cluster >
              std::numeric_limits<std::size_t>::max() - shape_start)
            return nullptr;
          const std::size_t source_cluster = shape_start + glyph.cluster;
          if (source_cluster < selected_start || source_cluster >= selected_end)
            continue;
          const std::size_t local_cluster = source_cluster - range_start;
          if (local_cluster > std::numeric_limits<std::uint32_t>::max())
            return nullptr;
          glyph.cluster = static_cast<std::uint32_t>(local_cluster);
        } else {
          if (glyph.cluster >
              std::numeric_limits<std::uint32_t>::max() - cluster_shift)
            return nullptr;
          glyph.cluster += static_cast<std::uint32_t>(cluster_shift);
        }
        glyph.x += run_shift;
        if (!std::isfinite(glyph.x)) return nullptr;
        layout->glyphs.push_back(glyph);
        layout->glyph_font_indices.push_back(font_index);
        layout->glyph_directions.push_back(direction);
      }

      if (shaped->metrics.ink_width > 0.0F &&
          shaped->metrics.ink_height > 0.0F) {
        const float left = run_shift + shaped->metrics.ink_x;
        const float right = left + shaped->metrics.ink_width;
        const float top = shaped->metrics.ink_y;
        const float bottom = top + shaped->metrics.ink_height;
        if (!have_ink) {
          ink_left = left;
          ink_right = right;
          ink_top = top;
          ink_bottom = bottom;
          have_ink = true;
        } else {
          ink_left = std::min(ink_left, left);
          ink_right = std::max(ink_right, right);
          ink_top = std::min(ink_top, top);
          ink_bottom = std::max(ink_bottom, bottom);
        }
      }
      ascent = std::max(ascent, shaped->metrics.ascent);
      descent = std::max(descent, shaped->metrics.descent);
      line_gap = std::max(line_gap, shaped->metrics.line_gap);
      visual_x += run_width;
      if (!std::isfinite(visual_x)) return nullptr;
    }

    layout->metrics.advance_x = visual_x;
    layout->metrics.ascent = ascent;
    layout->metrics.descent = descent;
    layout->metrics.line_gap = line_gap;
    layout->metrics.ink_x = have_ink ? ink_left : 0.0F;
    layout->metrics.ink_y = have_ink ? ink_top : 0.0F;
    layout->metrics.ink_width = have_ink ? ink_right - ink_left : 0.0F;
    layout->metrics.ink_height = have_ink ? ink_bottom - ink_top : 0.0F;

    const auto first_grapheme = std::lower_bound(
        analysis.graphemes.begin(), analysis.graphemes.end(),
        static_cast<std::uint32_t>(range_start));
    const auto end_grapheme = std::lower_bound(
        first_grapheme, analysis.graphemes.end(),
        static_cast<std::uint32_t>(range_end));
    const std::size_t grapheme_count = static_cast<std::size_t>(
        end_grapheme - first_grapheme);
    std::size_t estimated_output_bytes = 0;
    if (!plainroot::render::prototype::modeled_visual_range_layout_bytes(
            *layout, grapheme_count, &estimated_output_bytes) ||
        estimated_output_bytes > output_budget_bytes)
      return nullptr;

    return layout.release();
  } catch (...) {
    return nullptr;
  }
}

}  // namespace

extern "C" plainroot_render_text_layout *
plainroot_render_text_visual_paragraph_create_range_layout_v1(
    const plainroot_render_text_visual_paragraph_v1 *paragraph,
    const plainroot_render_text_visual_paragraph_range_layout_options_v1 *options) {
  if (paragraph == nullptr || options == nullptr ||
      options->struct_size != sizeof(*options) || options->reserved != 0 ||
      options->output_budget_bytes == 0 ||
      options->output_budget_bytes >
          std::numeric_limits<std::size_t>::max() ||
      options->document_byte_start < paragraph->analysis.document_byte_base ||
      options->document_byte_end < options->document_byte_start ||
      options->document_byte_end - paragraph->analysis.document_byte_base >
          paragraph->analysis.source_byte_length)
    return nullptr;

  const std::size_t start = static_cast<std::size_t>(
      options->document_byte_start - paragraph->analysis.document_byte_base);
  const std::size_t end = static_cast<std::size_t>(
      options->document_byte_end - paragraph->analysis.document_byte_base);
  return create_range_layout(
      paragraph->analysis, start, end,
      static_cast<std::size_t>(options->output_budget_bytes), 0, false);
}

extern "C" plainroot_render_text_layout *
plainroot_render_text_visual_paragraph_create_range_layout_v2(
    const plainroot_render_text_visual_paragraph_v1 *paragraph,
    const plainroot_render_text_visual_paragraph_range_layout_options_v2 *options) {
  if (paragraph == nullptr || options == nullptr ||
      options->struct_size != sizeof(*options) || options->reserved != 0 ||
      options->output_budget_bytes == 0 ||
      options->output_budget_bytes >
          std::numeric_limits<std::size_t>::max() ||
      options->additional_shape_input_budget_bytes >
          std::numeric_limits<std::size_t>::max() ||
      options->document_byte_start < paragraph->analysis.document_byte_base ||
      options->document_byte_end < options->document_byte_start ||
      options->document_byte_end - paragraph->analysis.document_byte_base >
          paragraph->analysis.source_byte_length)
    return nullptr;

  const std::size_t start = static_cast<std::size_t>(
      options->document_byte_start - paragraph->analysis.document_byte_base);
  const std::size_t end = static_cast<std::size_t>(
      options->document_byte_end - paragraph->analysis.document_byte_base);
  return create_range_layout(
      paragraph->analysis, start, end,
      static_cast<std::size_t>(options->output_budget_bytes),
      static_cast<std::size_t>(
          options->additional_shape_input_budget_bytes),
      true);
}
