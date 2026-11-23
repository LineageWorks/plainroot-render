#include "text_internal.hpp"

#include <hb-ot.h>

#include <unicode/ubrk.h>
#include <unicode/utext.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <numeric>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using HbFont = std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)>;
using BreakIterator =
    std::unique_ptr<UBreakIterator, decltype(&ubrk_close)>;

struct UTextCloser final {
  void operator()(UText *text) const noexcept {
    if (text != nullptr)
      utext_close(text);
  }
};
using TextView = std::unique_ptr<UText, UTextCloser>;

struct GlyphCluster final {
  std::uint32_t begin = 0;
  std::uint32_t end = 0;
  std::size_t glyph_begin = 0;
  std::size_t glyph_end = 0;
  std::size_t font_index = 0;
  std::uint32_t direction = PLAINROOT_RENDER_TEXT_LTR;
  float left = 0.0F;
  float right = 0.0F;
};

using CaretStop = plainroot_render_text_caret_stop_data;

float caret_position_tolerance(float left, float right) {
  const float magnitude = std::max(std::abs(left), std::abs(right));
  const float next = std::nextafter(magnitude,
                                    std::numeric_limits<float>::infinity());
  return std::max(0.0001F, 2.0F * (next - magnitude));
}

bool grapheme_boundaries(std::string_view utf8,
                         std::vector<std::uint32_t> *boundaries) {
  if (boundaries == nullptr || utf8.size() >
                                   static_cast<std::size_t>(INT32_MAX))
    return false;
  boundaries->clear();

  UErrorCode status = U_ZERO_ERROR;
  BreakIterator iterator(ubrk_open(UBRK_CHARACTER, "root", nullptr, 0,
                                    &status),
                        ubrk_close);
  if (U_FAILURE(status) || iterator == nullptr)
    return false;

  UText initial = UTEXT_INITIALIZER;
  TextView text(utext_openUTF8(&initial, utf8.data(),
                               static_cast<std::int64_t>(utf8.size()),
                               &status));
  if (U_FAILURE(status) || text == nullptr)
    return false;
  ubrk_setUText(iterator.get(), text.get(), &status);
  if (U_FAILURE(status))
    return false;

  try {
    for (std::int32_t offset = ubrk_first(iterator.get());
         offset != UBRK_DONE; offset = ubrk_next(iterator.get())) {
      if (offset < 0 || static_cast<std::size_t>(offset) > utf8.size())
        return false;
      boundaries->push_back(static_cast<std::uint32_t>(offset));
    }
  } catch (...) {
    return false;
  }
  return !boundaries->empty() && boundaries->front() == 0 &&
         boundaries->back() == utf8.size();
}

HbFont create_harfbuzz_font(
    const plainroot_render_text_font_data &source, float font_size,
    float *scale) {
  if (source.face == nullptr || scale == nullptr)
    return HbFont(nullptr, hb_font_destroy);
  HbFont font(hb_font_create(source.face), hb_font_destroy);
  if (font.get() == hb_font_get_empty())
    return HbFont(nullptr, hb_font_destroy);
  hb_ot_font_set_funcs(font.get());
  const unsigned upem = hb_face_get_upem(source.face);
  if (upem == 0 || upem > static_cast<unsigned>(INT32_MAX))
    return HbFont(nullptr, hb_font_destroy);
  hb_font_set_scale(font.get(), static_cast<int>(upem), static_cast<int>(upem));
  if (!source.variations.empty()) {
    std::vector<hb_variation_t> variations;
    try {
      variations.reserve(source.variations.size());
      for (const auto &variation : source.variations)
        variations.push_back({variation.axis_tag, variation.value});
    } catch (...) {
      return HbFont(nullptr, hb_font_destroy);
    }
    hb_font_set_variations(font.get(), variations.data(),
                           static_cast<unsigned>(variations.size()));
  }
  *scale = font_size / static_cast<float>(upem);
  return font;
}

bool ligature_caret_positions(
    const plainroot_render_text_layout *layout,
    const std::vector<std::size_t> &glyph_order,
    const GlyphCluster &cluster, std::size_t internal_count,
    std::vector<float> *positions) {
  if (positions == nullptr || internal_count == 0 || internal_count > 64 ||
      cluster.glyph_end - cluster.glyph_begin == 0 ||
      cluster.font_index >= layout->fonts.size())
    return false;

  const auto glyph_index = glyph_order[cluster.glyph_begin];
  const auto &glyph = layout->glyphs[glyph_index];
  const auto &font_data = *layout->fonts[cluster.font_index];
  float scale = 0.0F;
  auto font = create_harfbuzz_font(font_data, layout->metrics.font_size, &scale);
  if (font == nullptr || !std::isfinite(scale) || scale <= 0.0F)
    return false;

  std::vector<hb_position_t> font_positions;
  try {
    font_positions.resize(internal_count);
  } catch (...) {
    return false;
  }
  unsigned int available = static_cast<unsigned int>(font_positions.size());
  const auto direction = cluster.direction == PLAINROOT_RENDER_TEXT_RTL
                             ? HB_DIRECTION_RTL
                             : HB_DIRECTION_LTR;
  const unsigned int total = hb_ot_layout_get_ligature_carets(
      font.get(), direction, glyph.glyph_id, 0, &available,
      font_positions.data());
  if (total < internal_count || available < internal_count)
    return false;

  try {
    positions->clear();
    positions->reserve(internal_count);
    for (std::size_t index = 0; index < internal_count; ++index) {
      const float x = glyph.x + static_cast<float>(font_positions[index]) * scale;
      if (!std::isfinite(x) || x < cluster.left - 0.5F ||
          x > cluster.right + 0.5F)
        return false;
      positions->push_back(std::clamp(x, cluster.left, cluster.right));
    }
  } catch (...) {
    return false;
  }
  std::sort(positions->begin(), positions->end());
  return std::adjacent_find(positions->begin(), positions->end(),
                            [](float left, float right) {
                              return std::abs(left - right) < 0.001F;
                            }) == positions->end();
}

bool append_cluster_stops(const plainroot_render_text_layout *layout,
                          const std::vector<std::uint32_t> &boundaries,
                          const std::vector<std::size_t> &glyph_order,
                          const GlyphCluster &cluster,
                          std::vector<CaretStop> *stops) {
  if (stops == nullptr)
    return false;
  const auto first = std::lower_bound(boundaries.begin(), boundaries.end(),
                                      cluster.begin);
  const auto last = std::lower_bound(boundaries.begin(), boundaries.end(),
                                     cluster.end);
  if (first == boundaries.end() || last == boundaries.end() ||
      *first != cluster.begin || *last != cluster.end || first > last)
    return false;

  const std::size_t boundary_count =
      static_cast<std::size_t>(last - first) + 1;
  std::vector<float> positions;
  try {
    positions.resize(boundary_count);
  } catch (...) {
    return false;
  }
  positions.front() = cluster.direction == PLAINROOT_RENDER_TEXT_RTL
                          ? cluster.right
                          : cluster.left;
  positions.back() = cluster.direction == PLAINROOT_RENDER_TEXT_RTL
                         ? cluster.left
                         : cluster.right;

  const std::size_t internal_count = boundary_count > 2
                                         ? boundary_count - 2
                                         : 0;
  if (internal_count != 0) {
    std::vector<float> ligature_positions;
    const bool have_ligature_positions = ligature_caret_positions(
        layout, glyph_order, cluster, internal_count, &ligature_positions);
    for (std::size_t index = 0; index < internal_count; ++index) {
      const std::size_t boundary_index = index + 1;
      if (have_ligature_positions) {
        positions[boundary_index] =
            cluster.direction == PLAINROOT_RENDER_TEXT_RTL
                ? ligature_positions[internal_count - index - 1]
                : ligature_positions[index];
      } else {
        const float fraction = static_cast<float>(boundary_index) /
                               static_cast<float>(boundary_count - 1);
        positions[boundary_index] = cluster.direction ==
                                            PLAINROOT_RENDER_TEXT_RTL
                                        ? cluster.right -
                                              (cluster.right - cluster.left) *
                                                  fraction
                                        : cluster.left +
                                              (cluster.right - cluster.left) *
                                                  fraction;
      }
    }
  }

  try {
    for (std::size_t step = 0; step < boundary_count; ++step) {
      const std::size_t index = cluster.direction == PLAINROOT_RENDER_TEXT_RTL
                                    ? boundary_count - step - 1
                                    : step;
      const std::uint32_t affinity = index + 1 == boundary_count
                                         ? PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING
                                         : PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
      stops->push_back({*(first + static_cast<std::ptrdiff_t>(index)),
                        affinity, positions[index]});
    }
  } catch (...) {
    return false;
  }
  return true;
}

bool build_caret_map(const plainroot_render_text_layout *layout,
                     std::vector<CaretStop> *stops) {
  if (layout == nullptr || stops == nullptr ||
      layout->glyph_font_indices.size() != layout->glyphs.size() ||
      layout->glyph_directions.size() != layout->glyphs.size())
    return false;

  std::vector<std::uint32_t> boundaries;
  if (!grapheme_boundaries(layout->text, &boundaries))
    return false;

  if (layout->glyphs.empty()) {
    try {
      stops->clear();
      for (std::size_t index = 0; index < boundaries.size(); ++index) {
        const std::uint32_t affinity = index + 1 == boundaries.size()
                                           ? PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING
                                           : PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
        stops->push_back({boundaries[index], affinity, 0.0F});
      }
    } catch (...) {
      return false;
    }
    return !stops->empty();
  }

  std::vector<std::size_t> glyph_order;
  std::vector<GlyphCluster> clusters;
  try {
    glyph_order.resize(layout->glyphs.size());
    std::iota(glyph_order.begin(), glyph_order.end(), 0);
    std::stable_sort(glyph_order.begin(), glyph_order.end(),
                     [&](std::size_t left, std::size_t right) {
                       return layout->glyphs[left].cluster <
                              layout->glyphs[right].cluster;
                     });

    for (std::size_t begin = 0; begin < glyph_order.size();) {
      std::size_t end = begin + 1;
      const auto first_glyph = glyph_order[begin];
      const std::uint32_t cluster_start =
          layout->glyphs[first_glyph].cluster;
      const std::size_t font_index = layout->glyph_font_indices[first_glyph];
      const std::uint32_t direction = layout->glyph_directions[first_glyph];
      if (font_index >= layout->fonts.size() ||
          (direction != PLAINROOT_RENDER_TEXT_LTR &&
           direction != PLAINROOT_RENDER_TEXT_RTL) ||
          cluster_start >= layout->text.size())
        return false;

      float left = std::numeric_limits<float>::infinity();
      float right = -std::numeric_limits<float>::infinity();
      for (; end <= glyph_order.size(); ++end) {
        if (end == glyph_order.size() ||
            layout->glyphs[glyph_order[end]].cluster != cluster_start)
          break;
        const auto glyph_index = glyph_order[end];
        if (layout->glyph_font_indices[glyph_index] != font_index ||
            layout->glyph_directions[glyph_index] != direction)
          return false;
      }
      for (std::size_t index = begin; index < end; ++index) {
        const auto &glyph = layout->glyphs[glyph_order[index]];
        const float advance_end = glyph.x + glyph.advance_x;
        if (!std::isfinite(glyph.x) || !std::isfinite(advance_end))
          return false;
        left = std::min(left, std::min(glyph.x, advance_end));
        right = std::max(right, std::max(glyph.x, advance_end));
      }
      clusters.push_back({cluster_start, 0, begin, end, font_index, direction,
                          left, right});
      begin = end;
    }
    for (std::size_t index = 0; index < clusters.size(); ++index)
      clusters[index].end = index + 1 == clusters.size()
                                ? static_cast<std::uint32_t>(layout->text.size())
                                : clusters[index + 1].begin;
  } catch (...) {
    return false;
  }

  if (clusters.empty())
    return false;

  stops->clear();
  const auto first_boundary = std::lower_bound(
      boundaries.begin(), boundaries.end(), clusters.front().begin);
  if (first_boundary == boundaries.end() ||
      *first_boundary != clusters.front().begin)
    return false;
  if (clusters.front().begin != 0) {
    const float x = clusters.front().direction == PLAINROOT_RENDER_TEXT_RTL
                        ? clusters.front().right
                        : clusters.front().left;
    try {
      for (auto boundary = boundaries.begin(); boundary != first_boundary;
           ++boundary)
        stops->push_back(
            {*boundary, PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING, x});
    } catch (...) {
      return false;
    }
  }

  std::vector<std::size_t> visual_cluster_order;
  try {
    visual_cluster_order.resize(clusters.size());
    std::iota(visual_cluster_order.begin(), visual_cluster_order.end(), 0);
    std::stable_sort(visual_cluster_order.begin(), visual_cluster_order.end(),
                     [&](std::size_t left, std::size_t right) {
                       return clusters[left].left < clusters[right].left;
                     });
  } catch (...) {
    return false;
  }
  for (const auto index : visual_cluster_order) {
    if (clusters[index].end <= clusters[index].begin ||
        !append_cluster_stops(layout, boundaries, glyph_order, clusters[index],
                              stops))
      return false;
  }

  std::stable_sort(stops->begin(), stops->end(),
                   [](const CaretStop &left, const CaretStop &right) {
                     if (left.x != right.x)
                       return left.x < right.x;
                     if (left.utf8_offset != right.utf8_offset)
                       return left.utf8_offset < right.utf8_offset;
                     return left.affinity < right.affinity;
                   });

  std::vector<CaretStop> unique_stops;
  try {
    unique_stops.reserve(stops->size());
    for (const auto &stop : *stops) {
      if (!std::isfinite(stop.x))
        return false;
      if (!unique_stops.empty() &&
          unique_stops.back().utf8_offset == stop.utf8_offset &&
          std::abs(unique_stops.back().x - stop.x) <=
              caret_position_tolerance(unique_stops.back().x, stop.x)) {
        if (stop.affinity == PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING)
          unique_stops.back().affinity = stop.affinity;
        continue;
      }
      unique_stops.push_back(stop);
    }
  } catch (...) {
    return false;
  }

  /* A clipped layout has only the caret stop contributed by the visible
   * grapheme at each edge. Paragraph context proves that an adjacent grapheme
   * exists offscreen, so expose its opposite affinity at the same local edge
   * position. The editor can then carry the document boundary affinity when
   * it replaces one bounded window with the next. */
  try {
    if (!layout->text.empty()) {
      const auto append_edge_affinity = [&](std::uint32_t offset,
                                            std::uint32_t existing_affinity,
                                            std::uint32_t added_affinity) {
        const auto edge = std::find_if(
            unique_stops.begin(), unique_stops.end(),
            [=](const CaretStop &stop) {
              return stop.utf8_offset == offset &&
                     stop.affinity == existing_affinity;
            });
        if (edge == unique_stops.end())
          return false;
        const float edge_x = edge->x;
        const auto duplicate = std::find_if(
            unique_stops.begin(), unique_stops.end(),
            [=](const CaretStop &stop) {
              return stop.utf8_offset == offset &&
                     stop.affinity == added_affinity &&
                     std::abs(stop.x - edge_x) <=
                         caret_position_tolerance(stop.x, edge_x);
            });
        if (duplicate != unique_stops.end())
          return false;
        unique_stops.push_back({offset, added_affinity, edge_x});
        return true;
      };
      bool added_affinity = false;
      if (layout->has_preceding_bidi_boundary)
        added_affinity |= append_edge_affinity(
            0, PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING,
            PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING);
      if (layout->has_following_bidi_boundary)
        added_affinity |= append_edge_affinity(
            static_cast<std::uint32_t>(layout->text.size()),
            PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING,
            PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING);
      if (added_affinity)
        std::stable_sort(unique_stops.begin(), unique_stops.end(),
                         [](const CaretStop &left, const CaretStop &right) {
                           if (left.x != right.x)
                             return left.x < right.x;
                           if (left.utf8_offset != right.utf8_offset)
                             return left.utf8_offset < right.utf8_offset;
                           return left.affinity < right.affinity;
                         });
    }
  } catch (...) {
    return false;
  }
  *stops = std::move(unique_stops);
  return !stops->empty();
}

} // namespace

bool plainroot_render_text_ensure_caret_map(
    const plainroot_render_text_layout *layout) noexcept {
  if (layout == nullptr)
    return false;
  try {
    std::call_once(layout->caret_map_once, [layout] {
      layout->caret_map_ready =
          build_caret_map(layout, &layout->caret_stops);
    });
  } catch (...) {
    return false;
  }
  return layout->caret_map_ready;
}

extern "C" {

size_t plainroot_render_text_layout_caret_stop_count_v1(
    const plainroot_render_text_layout *layout) {
  layout = text_layout_source(layout);
  return plainroot_render_text_ensure_caret_map(layout)
             ? layout->caret_stops.size()
             : 0;
}

int plainroot_render_text_layout_caret_stop_v1(
    const plainroot_render_text_layout *layout, size_t index,
    plainroot_render_text_caret_stop_v1 *stop) {
  layout = text_layout_source(layout);
  if (!plainroot_render_text_ensure_caret_map(layout) || stop == nullptr ||
      stop->struct_size != sizeof(*stop) || index >= layout->caret_stops.size())
    return 0;
  const auto &source = layout->caret_stops[index];
  *stop = {sizeof(*stop), source.utf8_offset, source.affinity, source.x};
  return 1;
}

int plainroot_render_text_layout_hit_test_v1(
    const plainroot_render_text_layout *layout, float x,
    plainroot_render_text_caret_stop_v1 *stop) {
  layout = text_layout_source(layout);
  if (!plainroot_render_text_ensure_caret_map(layout) || stop == nullptr ||
      stop->struct_size != sizeof(*stop) || !std::isfinite(x) ||
      layout->caret_stops.empty())
    return 0;
  const auto after = std::lower_bound(
      layout->caret_stops.begin(), layout->caret_stops.end(), x,
      [](const CaretStop &candidate, float target) {
        return candidate.x < target;
      });
  const CaretStop *best = nullptr;
  if (after == layout->caret_stops.begin()) {
    best = &*after;
  } else if (after == layout->caret_stops.end()) {
    best = &layout->caret_stops.back();
  } else {
    const auto &right = *after;
    const auto &left = *(after - 1);
    best = x - left.x <= right.x - x ? &left : &right;
  }
  *stop = {sizeof(*stop), best->utf8_offset, best->affinity, best->x};
  return 1;
}

} // extern "C"
