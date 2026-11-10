#include "text_window_visual_internal.hpp"

#include "text_internal.hpp"

#include <unicode/ubrk.h>
#include <unicode/utext.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <numeric>
#include <string_view>
#include <utility>
#include <vector>

namespace plainroot::render::prototype::detail {
namespace {

struct GraphemeTextCloser final {
  void operator()(UText *text) const noexcept {
    if (text != nullptr)
      utext_close(text);
  }
};
using GraphemeText = std::unique_ptr<UText, GraphemeTextCloser>;
using BreakIterator = std::unique_ptr<UBreakIterator, decltype(&ubrk_close)>;

} // namespace

bool add_bytes(std::size_t amount, std::size_t *total) {
  if (total == nullptr ||
      amount > std::numeric_limits<std::size_t>::max() - *total)
    return false;
  *total += amount;
  return true;
}

bool grapheme_boundaries(std::string_view utf8,
                         std::vector<std::uint32_t> *boundaries) {
  if (boundaries == nullptr ||
      utf8.size() > static_cast<std::size_t>(INT32_MAX))
    return false;

  UErrorCode status = U_ZERO_ERROR;
  BreakIterator iterator(ubrk_open(UBRK_CHARACTER, "root", nullptr, 0, &status),
                         ubrk_close);
  if (U_FAILURE(status) || iterator == nullptr)
    return false;

  UText initial = UTEXT_INITIALIZER;
  GraphemeText text(utext_openUTF8(
      &initial, utf8.data(), static_cast<std::int64_t>(utf8.size()), &status));
  if (U_FAILURE(status) || text == nullptr)
    return false;
  ubrk_setUText(iterator.get(), text.get(), &status);
  if (U_FAILURE(status))
    return false;

  boundaries->clear();
  try {
    boundaries->reserve(utf8.size() + 1);
    for (std::int32_t offset = ubrk_first(iterator.get()); offset != UBRK_DONE;
         offset = ubrk_next(iterator.get())) {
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

bool has_negative_rtl_advances(const plainroot_render_text_layout *layout,
                               std::uint32_t direction) {
  return direction == PLAINROOT_RENDER_TEXT_RTL &&
         std::any_of(layout->glyphs.begin(), layout->glyphs.end(),
                     [](const auto &glyph) { return glyph.advance_x < 0.0F; });
}

std::size_t layout_storage_bytes(const plainroot_render_text_layout *layout) {
  std::size_t bytes = layout->text.capacity();
  const std::size_t arrays[] = {
      vector_capacity_bytes(layout->glyphs),
      vector_capacity_bytes(layout->glyph_font_indices),
      vector_capacity_bytes(layout->glyph_directions),
      vector_capacity_bytes(layout->fonts),
  };
  for (const auto amount : arrays)
    if (!add_bytes(amount, &bytes))
      return std::numeric_limits<std::size_t>::max();
  return bytes;
}

bool make_run_clusters(const plainroot_render_text_layout *layout,
                       float normalization_shift,
                       std::size_t paragraph_byte_start,
                       const std::vector<std::uint32_t> &graphemes,
                       std::vector<Cluster> *clusters) {
  if (layout == nullptr || clusters == nullptr || layout->glyphs.empty())
    return false;

  std::vector<std::size_t> glyph_order;
  try {
    glyph_order.resize(layout->glyphs.size());
    std::iota(glyph_order.begin(), glyph_order.end(), 0);
    std::stable_sort(glyph_order.begin(), glyph_order.end(),
                     [layout](std::size_t left, std::size_t right) {
                       return layout->glyphs[left].cluster <
                              layout->glyphs[right].cluster;
                     });
    clusters->clear();
    for (std::size_t begin = 0; begin < glyph_order.size();) {
      const auto cluster_start = layout->glyphs[glyph_order[begin]].cluster;
      std::size_t end = begin + 1;
      while (end < glyph_order.size() &&
             layout->glyphs[glyph_order[end]].cluster == cluster_start)
        ++end;
      if (cluster_start >= layout->text.size())
        return false;
      const auto cluster_end =
          end == glyph_order.size()
              ? static_cast<std::uint32_t>(layout->text.size())
              : layout->glyphs[glyph_order[end]].cluster;
      if (cluster_end <= cluster_start ||
          !std::binary_search(graphemes.begin(), graphemes.end(),
                              paragraph_byte_start + cluster_start) ||
          !std::binary_search(graphemes.begin(), graphemes.end(),
                              paragraph_byte_start + cluster_end))
        return false;

      Cluster cluster{cluster_start, cluster_end,
                      std::numeric_limits<float>::infinity(),
                      -std::numeric_limits<float>::infinity()};
      for (std::size_t index = begin; index < end; ++index) {
        const auto &glyph = layout->glyphs[glyph_order[index]];
        const float x = glyph.x + normalization_shift;
        const float advance_end = x + glyph.advance_x;
        if (!std::isfinite(x) || !std::isfinite(advance_end))
          return false;
        cluster.left = std::min(cluster.left, std::min(x, advance_end));
        cluster.right = std::max(cluster.right, std::max(x, advance_end));
      }
      clusters->push_back(cluster);
      begin = end;
    }
  } catch (...) {
    return false;
  }
  return !clusters->empty();
}

bool query_anchor_in_run(const plainroot_render_text_layout *layout,
                         const Run &run, float visual_left,
                         float normalization_shift, std::uint64_t base,
                         std::uint64_t requested_offset,
                         std::uint32_t requested_affinity,
                         std::size_t run_index, std::size_t *matches,
                         std::size_t *anchor_run, float *anchor_x) {
  if (layout == nullptr || matches == nullptr || anchor_run == nullptr ||
      anchor_x == nullptr ||
      base > std::numeric_limits<std::uint64_t>::max() - run.byte_end)
    return false;
  const std::size_t count =
      plainroot_render_text_layout_caret_stop_count_v1(layout);
  if (count == 0)
    return false;
  for (std::size_t index = 0; index < count; ++index) {
    plainroot_render_text_caret_stop_v1 stop{};
    stop.struct_size = sizeof(stop);
    if (!plainroot_render_text_layout_caret_stop_v1(layout, index, &stop))
      return false;
    if (base + run.byte_start + stop.utf8_offset != requested_offset ||
        stop.affinity != requested_affinity)
      continue;
    const float x = visual_left + normalization_shift + stop.x;
    if (!std::isfinite(x))
      return false;
    if (*matches == 0) {
      *anchor_run = run_index;
      *anchor_x = x;
    } else {
      const float magnitude = std::max(std::abs(*anchor_x), std::abs(x));
      const float next =
          std::nextafter(magnitude, std::numeric_limits<float>::infinity());
      if (std::abs(*anchor_x - x) >
          std::max(0.0001F, 2.0F * (next - magnitude)))
        return false;
    }
    ++*matches;
  }
  return true;
}

bool copy_run_carets(
    const plainroot_render_text_layout *layout, float normalization_shift,
    std::vector<plainroot_render_text_caret_stop_data> *carets) {
  if (layout == nullptr || carets == nullptr)
    return false;
  const std::size_t count =
      plainroot_render_text_layout_caret_stop_count_v1(layout);
  if (count == 0)
    return false;
  try {
    carets->clear();
    carets->reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
      plainroot_render_text_caret_stop_v1 stop{};
      stop.struct_size = sizeof(stop);
      if (!plainroot_render_text_layout_caret_stop_v1(layout, index, &stop) ||
          !std::isfinite(stop.x + normalization_shift))
        return false;
      carets->push_back(
          {stop.utf8_offset, stop.affinity, stop.x + normalization_shift});
    }
  } catch (...) {
    return false;
  }
  return true;
}

} // namespace plainroot::render::prototype::detail
