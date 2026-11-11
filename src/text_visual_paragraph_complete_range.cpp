#include "text_visual_paragraph_range_internal.hpp"

#include "text_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

namespace plainroot::render::prototype {
namespace {

constexpr std::size_t kDirectCompleteParagraphRangeBytes = 8u * 1024u;

bool add_bytes(std::size_t amount, std::size_t *total) {
  if (total == nullptr ||
      amount > std::numeric_limits<std::size_t>::max() - *total)
    return false;
  *total += amount;
  return true;
}

bool add_array_bytes(std::size_t count, std::size_t element_size,
                     std::size_t *total) {
  return element_size == 0 ||
         (count <= std::numeric_limits<std::size_t>::max() / element_size &&
          add_bytes(count * element_size, total));
}

} // namespace

bool visual_paragraph_direct_range_applies(
    std::size_t source_byte_length) noexcept {
  return source_byte_length <= kDirectCompleteParagraphRangeBytes;
}

bool modeled_visual_range_layout_bytes(
    const plainroot_render_text_layout &layout, std::size_t grapheme_count,
    std::size_t *bytes) {
  if (bytes == nullptr)
    return false;
  std::size_t total = sizeof(layout);
  if (!add_bytes(layout.text.capacity(), &total) ||
      !add_array_bytes(layout.glyphs.capacity(),
                       sizeof(plainroot_render_text_glyph_v1), &total) ||
      !add_array_bytes(layout.glyph_font_indices.capacity(),
                       sizeof(std::size_t), &total) ||
      !add_array_bytes(layout.glyph_directions.capacity(),
                       sizeof(std::uint32_t), &total) ||
      !add_array_bytes(
          layout.fonts.capacity(),
          sizeof(std::shared_ptr<const plainroot_render_text_font_data>),
          &total) ||
      grapheme_count >= std::numeric_limits<std::size_t>::max() / 2 - 1)
    return false;
  const std::size_t modeled_caret_capacity =
      std::max(layout.caret_stops.capacity(), (grapheme_count + 1) * 2);
  if (!add_array_bytes(modeled_caret_capacity,
                       sizeof(plainroot_render_text_caret_stop_data), &total))
    return false;
  *bytes = total;
  return true;
}

plainroot_render_text_layout *create_visual_paragraph_direct_range(
    const ProgressiveParagraphAnalysis &analysis, std::size_t range_start,
    std::size_t range_end, std::size_t output_budget_bytes,
    std::size_t additional_shape_input_budget_bytes) {
  const std::size_t range_bytes = range_end - range_start;
  if (!visual_paragraph_direct_range_applies(analysis.source_byte_length) ||
      analysis.source_byte_length - range_bytes >
          additional_shape_input_budget_bytes)
    return nullptr;

  auto paragraph_options = analysis.options;
  paragraph_options.language =
      analysis.has_language ? analysis.language.c_str() : nullptr;
  plainroot_render_text_layout_options_v7 options{};
  options.struct_size = sizeof(options);
  options.base.struct_size = sizeof(options.base);
  options.base.base = paragraph_options;
  options.base.font_weight = 400.0F;
  options.paragraph_utf8 = analysis.options.utf8;
  options.paragraph_utf8_length =
      static_cast<std::uint32_t>(analysis.source_byte_length);
  options.paragraph_direction = analysis.paragraph_direction;
  std::unique_ptr<plainroot_render_text_layout,
                  decltype(&plainroot_render_text_layout_destroy)>
      complete(
          plainroot_render_text_layout_create_v7(analysis.context, &options),
          &plainroot_render_text_layout_destroy);
  if (complete == nullptr)
    return nullptr;

  std::vector<plainroot_render_text_glyph_v1> selected_glyphs;
  std::vector<std::size_t> selected_font_indices;
  std::vector<std::uint32_t> selected_directions;
  float visual_left = std::numeric_limits<float>::infinity();
  float visual_right = -std::numeric_limits<float>::infinity();
  for (std::size_t index = 0; index < complete->glyphs.size(); ++index) {
    const auto &glyph = complete->glyphs[index];
    if (glyph.cluster < range_start || glyph.cluster >= range_end)
      continue;
    selected_glyphs.push_back(glyph);
    selected_font_indices.push_back(complete->glyph_font_indices[index]);
    selected_directions.push_back(complete->glyph_directions[index]);
    visual_left =
        std::min(visual_left, std::min(glyph.x, glyph.x + glyph.advance_x));
    visual_right =
        std::max(visual_right, std::max(glyph.x, glyph.x + glyph.advance_x));
  }
  if (selected_glyphs.empty())
    return nullptr;

  std::vector<plainroot_render_text_caret_stop_data> selected_carets;
  const auto first_grapheme =
      std::lower_bound(analysis.graphemes.begin(), analysis.graphemes.end(),
                       static_cast<std::uint32_t>(range_start));
  const auto end_grapheme =
      std::lower_bound(first_grapheme, analysis.graphemes.end(),
                       static_cast<std::uint32_t>(range_end));
  const std::size_t grapheme_count =
      static_cast<std::size_t>(end_grapheme - first_grapheme);
  if (grapheme_count >= std::numeric_limits<std::size_t>::max() / 2 - 1)
    return nullptr;
  const std::size_t caret_count =
      plainroot_render_text_layout_caret_stop_count_v1(complete.get());
  selected_carets.reserve(std::min(caret_count, (grapheme_count + 1) * 2));
  for (std::size_t index = 0; index < caret_count; ++index) {
    plainroot_render_text_caret_stop_v1 stop{};
    stop.struct_size = sizeof(stop);
    if (!plainroot_render_text_layout_caret_stop_v1(complete.get(), index,
                                                    &stop))
      return nullptr;
    if (stop.utf8_offset < range_start || stop.utf8_offset > range_end)
      continue;
    selected_carets.push_back(
        {stop.utf8_offset - static_cast<std::uint32_t>(range_start),
         stop.affinity, stop.x});
    visual_left = std::min(visual_left, stop.x);
    visual_right = std::max(visual_right, stop.x);
  }
  if (!std::isfinite(visual_left) || !std::isfinite(visual_right))
    return nullptr;

  auto layout = std::make_unique<plainroot_render_text_layout>();
  layout->font = complete->font;
  layout->fonts = complete->fonts;
  layout->text.assign(analysis.options.utf8 + range_start, range_bytes);
  layout->glyphs = std::move(selected_glyphs);
  layout->glyph_font_indices = std::move(selected_font_indices);
  layout->glyph_directions = std::move(selected_directions);
  std::call_once(layout->caret_map_once, [] {});
  layout->caret_stops = std::move(selected_carets);
  layout->caret_map_ready = true;
  for (auto &glyph : layout->glyphs) {
    glyph.cluster -= static_cast<std::uint32_t>(range_start);
    glyph.x -= visual_left;
  }
  for (auto &caret : layout->caret_stops)
    caret.x -= visual_left;

  layout->metrics = complete->metrics;
  layout->metrics.advance_x = visual_right - visual_left;
  layout->metrics.ink_x = 0.0F;
  layout->metrics.ink_width = layout->metrics.advance_x;
  std::size_t estimated_output_bytes = 0;
  if (!modeled_visual_range_layout_bytes(*layout, grapheme_count,
                                         &estimated_output_bytes) ||
      estimated_output_bytes > output_budget_bytes)
    return nullptr;
  return layout.release();
}

} // namespace plainroot::render::prototype
