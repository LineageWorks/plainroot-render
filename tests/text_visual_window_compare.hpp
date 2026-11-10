#pragma once

#include <plainroot/render/text.h>

#include <cmath>
#include <string>

namespace plainroot_render_test {

inline bool nearly_equal(float left, float right) {
  return std::fabs(left - right) <= 0.001F;
}

inline bool windows_match(const plainroot_render_text_visual_window_v1 *left,
                          const plainroot_render_text_visual_window_v1 *right) {
  plainroot_render_text_visual_window_metrics_v1 left_metrics{};
  left_metrics.struct_size = sizeof(left_metrics);
  plainroot_render_text_visual_window_metrics_v1 right_metrics{};
  right_metrics.struct_size = sizeof(right_metrics);
  if (!plainroot_render_text_visual_window_get_metrics_v1(left,
                                                          &left_metrics) ||
      !plainroot_render_text_visual_window_get_metrics_v1(right,
                                                          &right_metrics)) {
    return false;
  }
  if (left_metrics.status != right_metrics.status ||
      left_metrics.anchor_document_byte_offset !=
          right_metrics.anchor_document_byte_offset ||
      left_metrics.anchor_affinity != right_metrics.anchor_affinity ||
      left_metrics.fragment_count != right_metrics.fragment_count ||
      left_metrics.caret_count != right_metrics.caret_count ||
      left_metrics.glyph_count != right_metrics.glyph_count ||
      left_metrics.shaped_source_bytes != right_metrics.shaped_source_bytes ||
      left_metrics.output_bytes_estimate !=
          right_metrics.output_bytes_estimate ||
      left_metrics.expansion_iterations != right_metrics.expansion_iterations ||
      left_metrics.visual_runs_shaped != right_metrics.visual_runs_shaped ||
      left_metrics.touches_visual_left_run_edge !=
          right_metrics.touches_visual_left_run_edge ||
      left_metrics.touches_visual_right_run_edge !=
          right_metrics.touches_visual_right_run_edge ||
      !nearly_equal(left_metrics.actual_visual_left,
                    right_metrics.actual_visual_left) ||
      !nearly_equal(left_metrics.actual_visual_right,
                    right_metrics.actual_visual_right) ||
      !nearly_equal(left_metrics.visual_left_run_edge_x,
                    right_metrics.visual_left_run_edge_x) ||
      !nearly_equal(left_metrics.visual_right_run_edge_x,
                    right_metrics.visual_right_run_edge_x)) {
    return false;
  }

  for (std::size_t index = 0; index < left_metrics.fragment_count; ++index) {
    plainroot_render_text_visual_window_fragment_v1 left_fragment{};
    left_fragment.struct_size = sizeof(left_fragment);
    plainroot_render_text_visual_window_fragment_v1 right_fragment{};
    right_fragment.struct_size = sizeof(right_fragment);
    if (!plainroot_render_text_visual_window_get_fragment_v1(left, index,
                                                             &left_fragment) ||
        !plainroot_render_text_visual_window_get_fragment_v1(right, index,
                                                             &right_fragment) ||
        left_fragment.direction != right_fragment.direction ||
        left_fragment.script_tag != right_fragment.script_tag ||
        left_fragment.run_document_byte_start !=
            right_fragment.run_document_byte_start ||
        left_fragment.run_document_byte_end !=
            right_fragment.run_document_byte_end ||
        left_fragment.document_byte_start !=
            right_fragment.document_byte_start ||
        left_fragment.document_byte_end != right_fragment.document_byte_end ||
        left_fragment.visual_order != right_fragment.visual_order) {
      return false;
    }

    const auto left_glyph_count =
        plainroot_render_text_layout_glyph_count(left_fragment.layout);
    const auto right_glyph_count =
        plainroot_render_text_layout_glyph_count(right_fragment.layout);
    if (left_glyph_count != right_glyph_count)
      return false;

    uint32_t left_text_length = 0;
    uint32_t right_text_length = 0;
    const char *left_text = plainroot_render_text_layout_utf8(
        left_fragment.layout, &left_text_length);
    const char *right_text = plainroot_render_text_layout_utf8(
        right_fragment.layout, &right_text_length);
    if (left_text_length != right_text_length || left_text == nullptr ||
        right_text == nullptr ||
        std::string(left_text, left_text_length) !=
            std::string(right_text, right_text_length)) {
      return false;
    }

    for (std::size_t glyph_index = 0; glyph_index < left_glyph_count;
         ++glyph_index) {
      plainroot_render_text_glyph_v1 left_glyph{};
      left_glyph.struct_size = sizeof(left_glyph);
      plainroot_render_text_glyph_v1 right_glyph{};
      right_glyph.struct_size = sizeof(right_glyph);
      if (!plainroot_render_text_layout_glyph_v1(left_fragment.layout,
                                                 glyph_index, &left_glyph) ||
          !plainroot_render_text_layout_glyph_v1(right_fragment.layout,
                                                 glyph_index, &right_glyph) ||
          left_glyph.glyph_id != right_glyph.glyph_id ||
          left_glyph.cluster != right_glyph.cluster ||
          !nearly_equal(left_glyph.x, right_glyph.x) ||
          !nearly_equal(left_glyph.y, right_glyph.y) ||
          !nearly_equal(left_glyph.advance_x, right_glyph.advance_x) ||
          !nearly_equal(left_glyph.advance_y, right_glyph.advance_y)) {
        return false;
      }
    }
  }

  for (std::size_t index = 0; index < left_metrics.caret_count; ++index) {
    plainroot_render_text_visual_window_caret_v1 left_caret{};
    left_caret.struct_size = sizeof(left_caret);
    plainroot_render_text_visual_window_caret_v1 right_caret{};
    right_caret.struct_size = sizeof(right_caret);
    if (!plainroot_render_text_visual_window_get_caret_v1(left, index,
                                                          &left_caret) ||
        !plainroot_render_text_visual_window_get_caret_v1(right, index,
                                                          &right_caret) ||
        left_caret.affinity != right_caret.affinity ||
        left_caret.document_byte_offset != right_caret.document_byte_offset ||
        !nearly_equal(left_caret.x, right_caret.x)) {
      return false;
    }
  }
  return true;
}

} // namespace plainroot_render_test
