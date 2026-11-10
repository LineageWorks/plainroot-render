#include "text_window_prototype.hpp"
#include "text_window_internal.hpp"

#include "text_font_fallback.hpp"
#include "text_internal.hpp"

#include <fribidi.h>
#include <hb-ot.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <utility>

namespace plainroot::render::prototype {
namespace detail {
using Clock = std::chrono::steady_clock;
using HbFont = std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)>;
using HbBuffer = std::unique_ptr<hb_buffer_t, decltype(&hb_buffer_destroy)>;

bool decode_utf8(const char *text, std::size_t length,
                 std::vector<Codepoint> *codepoints,
                 std::vector<FriBidiChar> *logical) {
  if (text == nullptr || codepoints == nullptr || logical == nullptr)
    return false;
  try {
    codepoints->reserve(length);
    logical->reserve(length);
    for (std::size_t offset = 0; offset < length;) {
      const std::size_t start = offset;
      const auto first = static_cast<unsigned char>(text[offset++]);
      std::uint32_t value = first;
      std::size_t extra = 0;
      std::uint32_t minimum = 0;
      if (first >= 0xf0 && first <= 0xf4) {
        value &= 0x07;
        extra = 3;
        minimum = 0x10000;
      } else if (first >= 0xe0 && first <= 0xef) {
        value &= 0x0f;
        extra = 2;
        minimum = 0x800;
      } else if (first >= 0xc2 && first <= 0xdf) {
        value &= 0x1f;
        extra = 1;
        minimum = 0x80;
      } else if (first > 0x7f) {
        return false;
      }
      if (extra > length - offset)
        return false;
      for (std::size_t i = 0; i < extra; ++i) {
        const auto next = static_cast<unsigned char>(text[offset++]);
        if ((next & 0xc0) != 0x80)
          return false;
        value = (value << 6) | (next & 0x3f);
      }
      if (value < minimum || value > 0x10ffff ||
          (value >= 0xd800 && value <= 0xdfff) || value < 0x20 ||
          (value >= 0x7f && value <= 0x9f) || value == 0x2028 ||
          value == 0x2029)
        return false;
      codepoints->push_back(
          {static_cast<FriBidiChar>(value), start, offset - start});
      logical->push_back(static_cast<FriBidiChar>(value));
    }
  } catch (...) {
    return false;
  }
  return true;
}

static std::uint32_t script_tag_for(hb_script_t script) {
  if (script == HB_SCRIPT_COMMON || script == HB_SCRIPT_INHERITED ||
      script == HB_SCRIPT_UNKNOWN)
    return 0;
  return hb_script_to_iso15924_tag(script);
}

bool append_script_runs(const std::vector<Codepoint> &codepoints,
                        const std::vector<FriBidiStrIndex> &logical_to_visual,
                        const std::vector<FriBidiLevel> &levels,
                        std::uint32_t fallback_script, std::vector<Run> *runs,
                        std::size_t *script_scratch_bytes) {
  if (runs == nullptr || codepoints.size() != logical_to_visual.size() ||
      codepoints.size() != levels.size())
    return false;

  try {
    for (std::size_t first = 0; first < codepoints.size();) {
      const bool rtl = FRIBIDI_LEVEL_IS_RTL(levels[first]);
      std::size_t end = first + 1;
      while (end < codepoints.size() &&
             FRIBIDI_LEVEL_IS_RTL(levels[end]) == rtl)
        ++end;

      std::vector<std::uint32_t> scripts(end - first, 0);
      if (script_scratch_bytes != nullptr)
        *script_scratch_bytes = std::max(
            *script_scratch_bytes, scripts.capacity() * sizeof(scripts[0]));
      std::uint32_t last_strong = 0;
      for (std::size_t index = first; index < end; ++index) {
        const auto script = hb_unicode_script(hb_unicode_funcs_get_default(),
                                              codepoints[index].value);
        const auto tag = script_tag_for(script);
        if (tag == 0)
          continue;
        scripts[index - first] = tag;
        last_strong = tag;
      }
      for (std::size_t index = first; index < end; ++index) {
        if (scripts[index - first] != 0)
          continue;
        std::uint32_t inherited = last_strong;
        for (std::size_t previous = index; previous > first; --previous) {
          if (scripts[previous - first - 1] != 0) {
            inherited = scripts[previous - first - 1];
            break;
          }
        }
        if (inherited == 0)
          inherited = fallback_script;
        scripts[index - first] = inherited;
      }

      for (std::size_t segment_first = first; segment_first < end;) {
        const std::uint32_t script = scripts[segment_first - first];
        std::size_t segment_end = segment_first + 1;
        while (segment_end < end && scripts[segment_end - first] == script)
          ++segment_end;
        FriBidiStrIndex visual_first = logical_to_visual[segment_first];
        for (std::size_t index = segment_first + 1; index < segment_end;
             ++index)
          visual_first = std::min(visual_first, logical_to_visual[index]);
        const std::size_t byte_start = codepoints[segment_first].byte_start;
        const std::size_t byte_end = codepoints[segment_end - 1].byte_start +
                                     codepoints[segment_end - 1].byte_length;
        runs->push_back(
            {segment_first, segment_end, byte_start, byte_end, visual_first,
             rtl ? PLAINROOT_RENDER_TEXT_RTL : PLAINROOT_RENDER_TEXT_LTR,
             script});
        segment_first = segment_end;
      }
      first = end;
    }
    std::sort(runs->begin(), runs->end(),
              [](const Run &left, const Run &right) {
                return left.visual_first < right.visual_first;
              });
  } catch (...) {
    return false;
  }
  return true;
}

bool assign_fallback_fonts(const plainroot_render_text_context *context,
                           const std::vector<FriBidiChar> &logical,
                           std::vector<Run> *runs) {
  if (context == nullptr || context->fonts.empty() || runs == nullptr)
    return false;
  for (auto &run : *runs) {
    if (run.first >= run.end || run.end > logical.size())
      return false;
    run.font_index =
        text_detail::fallback_font_for(context, logical, run.first, run.end);
  }
  return true;
}

Layout shape_item(const plainroot_render_text_context *context,
                  const plainroot_render_text_layout_options_v1 *options,
                  std::size_t item_start, std::size_t item_end,
                  std::uint32_t direction, std::uint32_t script_tag,
                  std::size_t font_index) {
  if (context == nullptr || context->fonts.empty() ||
      font_index >= context->fonts.size() || options == nullptr ||
      item_end <= item_start || item_end > options->utf8_length ||
      item_end - item_start > static_cast<std::size_t>(INT_MAX))
    return {};

  const auto &font_data = context->fonts[font_index];
  auto layout = std::make_unique<plainroot_render_text_layout>();
  layout->font = font_data;
  layout->fonts.push_back(font_data);
  layout->text.assign(options->utf8 + item_start, item_end - item_start);

  HbFont font(hb_font_create(font_data->face), hb_font_destroy);
  HbBuffer buffer(hb_buffer_create(), hb_buffer_destroy);
  if (font.get() == hb_font_get_empty() ||
      !hb_buffer_allocation_successful(buffer.get()))
    return {};
  hb_ot_font_set_funcs(font.get());
  if (!font_data->variations.empty()) {
    std::vector<hb_variation_t> variations;
    try {
      variations.reserve(font_data->variations.size());
      for (const auto &variation : font_data->variations)
        variations.push_back({variation.axis_tag, variation.value});
    } catch (...) {
      return {};
    }
    hb_font_set_variations(font.get(), variations.data(),
                           static_cast<unsigned>(variations.size()));
  }

  const unsigned upem = hb_face_get_upem(font_data->face);
  hb_font_set_scale(font.get(), static_cast<int>(upem), static_cast<int>(upem));
  hb_buffer_set_direction(buffer.get(), direction == PLAINROOT_RENDER_TEXT_RTL
                                            ? HB_DIRECTION_RTL
                                            : HB_DIRECTION_LTR);
  if (script_tag != 0)
    hb_buffer_set_script(buffer.get(), hb_script_from_iso15924_tag(script_tag));
  hb_buffer_set_language(
      buffer.get(),
      hb_language_from_string(
          options->language != nullptr ? options->language : "und", -1));
  hb_buffer_set_cluster_level(buffer.get(),
                              HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES);
  hb_buffer_add_utf8(buffer.get(), options->utf8,
                     static_cast<int>(options->utf8_length),
                     static_cast<unsigned>(item_start),
                     static_cast<int>(item_end - item_start));
  hb_buffer_guess_segment_properties(buffer.get());
  if (!hb_shape_full(font.get(), buffer.get(), nullptr, 0, nullptr) ||
      !hb_buffer_allocation_successful(buffer.get()))
    return {};

  const double scale = static_cast<double>(options->font_size) / upem;
  auto &metrics = layout->metrics;
  metrics.struct_size = sizeof(metrics);
  metrics.font_size = options->font_size;
  hb_font_extents_t extents{};
  hb_font_get_h_extents(font.get(), &extents);
  metrics.ascent = static_cast<float>(extents.ascender * scale);
  metrics.descent =
      static_cast<float>(-static_cast<double>(extents.descender) * scale);
  metrics.line_gap = static_cast<float>(extents.line_gap * scale);

  unsigned count = 0;
  const auto *infos = hb_buffer_get_glyph_infos(buffer.get(), &count);
  const auto *positions = hb_buffer_get_glyph_positions(buffer.get(), nullptr);
  try {
    layout->glyphs.reserve(count);
    layout->glyph_font_indices.reserve(count);
    layout->glyph_directions.reserve(count);
  } catch (...) {
    return {};
  }

  double pen_x = 0.0;
  double pen_y = 0.0;
  double ink_left = 0.0;
  double ink_top = 0.0;
  double ink_right = 0.0;
  double ink_bottom = 0.0;
  bool have_ink = false;
  for (unsigned index = 0; index < count; ++index) {
    if (infos[index].cluster < item_start || infos[index].cluster >= item_end)
      return {};
    plainroot_render_text_glyph_v1 glyph{};
    glyph.struct_size = sizeof(glyph);
    glyph.glyph_id = infos[index].codepoint;
    glyph.cluster =
        infos[index].cluster - static_cast<std::uint32_t>(item_start);
    const double x = pen_x + positions[index].x_offset * scale;
    const double y = pen_y - positions[index].y_offset * scale;
    glyph.x = static_cast<float>(x);
    glyph.y = static_cast<float>(y);
    glyph.advance_x = static_cast<float>(positions[index].x_advance * scale);
    glyph.advance_y = static_cast<float>(
        -static_cast<double>(positions[index].y_advance) * scale);
    layout->glyphs.push_back(glyph);
    // Fragment layouts retain only the selected face in layout->fonts.
    // Glyph font indices are local to that list, not the parent context.
    layout->glyph_font_indices.push_back(0);
    layout->glyph_directions.push_back(direction);

    hb_glyph_extents_t ink{};
    if (hb_font_get_glyph_extents(font.get(), glyph.glyph_id, &ink) &&
        ink.width != 0 && ink.height != 0) {
      const double x0 = x + ink.x_bearing * scale;
      const double y0 = y - ink.y_bearing * scale;
      const double x1 = x0 + ink.width * scale;
      const double y1 = y0 - ink.height * scale;
      const double left = std::min(x0, x1);
      const double right = std::max(x0, x1);
      const double top = std::min(y0, y1);
      const double bottom = std::max(y0, y1);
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
    pen_x += positions[index].x_advance * scale;
    pen_y -= positions[index].y_advance * scale;
  }
  metrics.advance_x = static_cast<float>(std::abs(pen_x));
  metrics.advance_y = static_cast<float>(pen_y);
  metrics.ink_x = static_cast<float>(ink_left);
  metrics.ink_y = static_cast<float>(ink_top);
  metrics.ink_width = static_cast<float>(ink_right - ink_left);
  metrics.ink_height = static_cast<float>(ink_bottom - ink_top);
  return Layout(layout.release());
}
} // namespace detail
using namespace detail;

Result
shape_logical_range(const plainroot_render_text_context *context,
                    const plainroot_render_text_layout_options_v1 *options,
                    std::uint64_t document_byte_base, std::size_t range_start,
                    std::size_t range_end, std::size_t output_budget_bytes,
                    std::size_t paragraph_scratch_budget_bytes) {
  Result result;
  try {
    if (context == nullptr || options == nullptr ||
        options->struct_size != sizeof(*options) || options->utf8 == nullptr ||
        options->utf8_length > static_cast<std::uint32_t>(INT_MAX) ||
        range_start >= range_end || range_end > options->utf8_length ||
        output_budget_bytes == 0 || paragraph_scratch_budget_bytes == 0 ||
        document_byte_base >
            std::numeric_limits<std::uint64_t>::max() - options->utf8_length ||
        (options->direction != PLAINROOT_RENDER_TEXT_LTR &&
         options->direction != PLAINROOT_RENDER_TEXT_RTL) ||
        !std::isfinite(options->font_size) || options->font_size <= 0.0F ||
        options->font_size > 4096.0F)
      return result;
    if (context->fonts.size() != 1) {
      result.status = Status::unsupported_font_set;
      return result;
    }
    if (range_end - range_start > output_budget_bytes) {
      result.status = Status::resource_limit;
      return result;
    }

    const auto decode_started = Clock::now();
    std::vector<Codepoint> codepoints;
    std::vector<FriBidiChar> logical;
    if (!decode_utf8(options->utf8, options->utf8_length, &codepoints,
                     &logical)) {
      result.status = Status::bidi_analysis_failed;
      return result;
    }
    result.paragraph_decode_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - decode_started)
            .count();
    const auto bidi_started = Clock::now();
    const auto is_codepoint_boundary = [&](std::size_t byte_offset) {
      if (byte_offset == options->utf8_length)
        return true;
      const auto found =
          std::lower_bound(codepoints.begin(), codepoints.end(), byte_offset,
                           [](const Codepoint &codepoint, std::size_t offset) {
                             return codepoint.byte_start < offset;
                           });
      return found != codepoints.end() && found->byte_start == byte_offset;
    };
    if (!is_codepoint_boundary(range_start) ||
        !is_codepoint_boundary(range_end))
      return result;
    const auto count = static_cast<FriBidiStrIndex>(logical.size());
    std::vector<FriBidiStrIndex> logical_to_visual;
    std::vector<FriBidiLevel> levels;
    try {
      logical_to_visual.resize(logical.size());
      levels.resize(logical.size());
    } catch (...) {
      result.status = Status::resource_limit;
      return result;
    }
    FriBidiParType base_direction =
        options->direction == PLAINROOT_RENDER_TEXT_RTL ? FRIBIDI_PAR_RTL
                                                        : FRIBIDI_PAR_LTR;
    if (fribidi_log2vis(logical.data(), count, &base_direction, nullptr,
                        logical_to_visual.data(), nullptr,
                        levels.data()) == 0) {
      result.status = Status::bidi_analysis_failed;
      return result;
    }

    std::vector<Run> runs;
    std::size_t script_scratch_bytes = 0;
    if (!append_script_runs(codepoints, logical_to_visual, levels,
                            options->script_tag, &runs,
                            &script_scratch_bytes)) {
      result.status = Status::bidi_analysis_failed;
      return result;
    }
    result.bidi_itemization_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - bidi_started)
            .count();
    result.paragraph_scratch_bytes_estimate =
        codepoints.capacity() * sizeof(Codepoint) +
        logical.capacity() * sizeof(FriBidiChar) +
        logical_to_visual.capacity() * sizeof(FriBidiStrIndex) +
        levels.capacity() * sizeof(FriBidiLevel) +
        runs.capacity() * sizeof(Run) + script_scratch_bytes;
    if (result.paragraph_scratch_bytes_estimate >
        paragraph_scratch_budget_bytes) {
      result.status = Status::resource_limit;
      return result;
    }

    const auto shape_started = Clock::now();
    std::size_t retained_bytes = 0;
    for (std::size_t index = 0; index < runs.size(); ++index) {
      const auto &run = runs[index];
      const std::size_t item_start = std::max(range_start, run.byte_start);
      const std::size_t item_end = std::min(range_end, run.byte_end);
      if (item_start >= item_end)
        continue;
      const std::size_t item_bytes = item_end - item_start;
      if (item_bytes > output_budget_bytes - retained_bytes) {
        result.status = Status::resource_limit;
        result.fragments.clear();
        return result;
      }
      auto layout = shape_item(context, options, item_start, item_end,
                               run.direction, run.script_tag);
      if (!layout) {
        result.status = Status::shaping_failed;
        result.fragments.clear();
        return result;
      }
      const std::size_t glyph_count = layout->glyphs.size();
      const std::size_t glyph_bytes =
          glyph_count * (sizeof(plainroot_render_text_glyph_v1) +
                         sizeof(std::size_t) + sizeof(std::uint32_t));
      if (glyph_bytes > output_budget_bytes - retained_bytes - item_bytes) {
        result.status = Status::resource_limit;
        result.fragments.clear();
        return result;
      }
      retained_bytes += item_bytes + glyph_bytes;
      result.glyph_count += glyph_count;
      result.fragments.push_back({document_byte_base + run.byte_start,
                                  document_byte_base + run.byte_end,
                                  document_byte_base + item_start,
                                  document_byte_base + item_end, run.direction,
                                  run.script_tag, index, std::move(layout)});
    }
    result.item_shaping_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - shape_started)
            .count();
    const auto caret_started = Clock::now();
    for (const auto &fragment : result.fragments) {
      const std::size_t caret_count =
          plainroot_render_text_layout_caret_stop_count_v1(
              fragment.layout.get());
      if (caret_count == 0) {
        result.status = Status::shaping_failed;
        result.fragments.clear();
        return result;
      }
      const std::size_t budget_remaining = output_budget_bytes - retained_bytes;
      if (caret_count >
          budget_remaining / sizeof(plainroot_render_text_caret_stop_data)) {
        result.status = Status::resource_limit;
        result.fragments.clear();
        return result;
      }
      retained_bytes +=
          caret_count * sizeof(plainroot_render_text_caret_stop_data);
    }
    result.caret_map_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - caret_started)
            .count();
    result.output_bytes_estimate = retained_bytes;
    result.status =
        result.fragments.empty() ? Status::invalid_request : Status::ok;
    return result;
  } catch (...) {
    result.status = Status::resource_limit;
    result.fragments.clear();
    return result;
  }
}
} // namespace plainroot::render::prototype
