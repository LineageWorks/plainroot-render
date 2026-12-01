#include <plainroot/render/text.h>

#include "text_internal.hpp"
#include "text_font_fallback.hpp"
#include "text_layout_internal.hpp"
#include "text_window_visual_internal.hpp"

#include <stdexcept>

#include <fribidi.h>
#include <hb-ot.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using HbBuffer = std::unique_ptr<hb_buffer_t, decltype(&hb_buffer_destroy)>;

bool text_layout_profile_enabled() {
  static const bool enabled = [] {
    const char* value = std::getenv("PLAINROOT_PROFILE_TEXT_LAYOUT");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  return enabled;
}

hb_buffer_t* reusable_shaping_buffer() {
  thread_local HbBuffer buffer(hb_buffer_create(), hb_buffer_destroy);
  if (buffer == nullptr) return nullptr;
  hb_buffer_reset(buffer.get());
  return buffer.get();
}

struct TextProfileMetrics {
  bool enabled = [] {
    const char* value = std::getenv("PLAINROOT_PROFILE_RENDER");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  std::chrono::steady_clock::time_point started =
      std::chrono::steady_clock::now();
  double total_ms = 0.0;
  double maximum_ms = 0.0;
  std::uint64_t samples = 0;
  std::uint64_t utf8_bytes = 0;
  std::uint64_t glyphs = 0;
  std::uint64_t maximum_utf8_bytes = 0;
  std::uint64_t maximum_glyphs = 0;
};

void report_text_shape_profile(bool final);

TextProfileMetrics& text_profile_metrics() {
  static TextProfileMetrics metrics;
  static const bool exit_report_registered =
      std::atexit([] { report_text_shape_profile(true); }) == 0;
  (void)exit_report_registered;
  return metrics;
}

std::mutex& text_profile_mutex() {
  static std::mutex mutex;
  return mutex;
}

void report_text_shape_profile_locked(TextProfileMetrics& metrics, bool final) {
  if (!metrics.enabled || metrics.samples == 0) return;
  const auto now = std::chrono::steady_clock::now();
  const double elapsed =
      std::chrono::duration<double>(now - metrics.started).count();
  if (!final && elapsed < 1.0) return;
  std::fprintf(stderr,
      "plainroot-render-profile final=%u interval_s=%.2f shapes_n=%llu "
      "shape_avg_ms=%.3f shape_max_ms=%.3f utf8_bytes=%llu glyphs=%llu "
      "max_text_bytes=%llu max_glyphs=%llu\n",
      final ? 1U : 0U, elapsed,
      static_cast<unsigned long long>(metrics.samples),
      metrics.samples ? metrics.total_ms / metrics.samples : 0.0,
      metrics.maximum_ms,
      static_cast<unsigned long long>(metrics.utf8_bytes),
      static_cast<unsigned long long>(metrics.glyphs),
      static_cast<unsigned long long>(metrics.maximum_utf8_bytes),
      static_cast<unsigned long long>(metrics.maximum_glyphs));
  metrics.started = now;
  metrics.total_ms = 0.0;
  metrics.maximum_ms = 0.0;
  metrics.samples = 0;
  metrics.utf8_bytes = 0;
  metrics.glyphs = 0;
  metrics.maximum_utf8_bytes = 0;
  metrics.maximum_glyphs = 0;
}

void report_text_shape_profile(bool final) {
  std::lock_guard lock(text_profile_mutex());
  report_text_shape_profile_locked(text_profile_metrics(), final);
}

void record_text_shape(double milliseconds, std::uint32_t utf8_bytes,
                       std::size_t glyphs) {
  std::lock_guard lock(text_profile_mutex());
  auto& metrics = text_profile_metrics();
  if (!metrics.enabled) return;
  metrics.total_ms += milliseconds;
  metrics.maximum_ms = std::max(metrics.maximum_ms, milliseconds);
  ++metrics.samples;
  metrics.utf8_bytes += utf8_bytes;
  metrics.glyphs += static_cast<std::uint64_t>(glyphs);
  metrics.maximum_utf8_bytes = std::max<std::uint64_t>(
      metrics.maximum_utf8_bytes, utf8_bytes);
  metrics.maximum_glyphs = std::max<std::uint64_t>(
      metrics.maximum_glyphs, static_cast<std::uint64_t>(glyphs));
  report_text_shape_profile_locked(metrics, false);
}

class TextShapeProfileScope final {
 public:
  explicit TextShapeProfileScope(std::uint32_t utf8_bytes)
      : enabled_(text_profile_metrics().enabled), utf8_bytes_(utf8_bytes) {
    if (enabled_)
      started_ = std::chrono::steady_clock::now();
  }
  ~TextShapeProfileScope() {
    if (!enabled_) return;
    const double milliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - started_).count();
    record_text_shape(milliseconds, utf8_bytes_, glyphs_);
  }
  void set_glyph_count(std::size_t count) { glyphs_ = count; }

 private:
  bool enabled_;
  std::uint32_t utf8_bytes_;
  std::chrono::steady_clock::time_point started_;
  std::size_t glyphs_ = 0;
};

/* Validate before handing text to HB, which otherwise replaces invalid UTF-8. */
bool valid_run(const char* text, uint32_t length) {
  if (!text) return length == 0;
  for (uint32_t i = 0; i < length;) {
    const auto first = static_cast<unsigned char>(text[i++]);
    uint32_t codepoint = first;
    unsigned extra = 0;
    uint32_t minimum = 0;
    if (first >= 0xc2 && first <= 0xdf) {
      codepoint &= 0x1f;
      extra = 1;
      minimum = 0x80;
    } else if (first >= 0xe0 && first <= 0xef) {
      codepoint &= 0x0f;
      extra = 2;
      minimum = 0x800;
    } else if (first >= 0xf0 && first <= 0xf4) {
      codepoint &= 0x07;
      extra = 3;
      minimum = 0x10000;
    } else if (first >= 0x80) {
      return false;
    }
    if (extra > length - i) return false;
    for (unsigned j = 0; j < extra; ++j) {
      const auto byte = static_cast<unsigned char>(text[i++]);
      if ((byte & 0xc0) != 0x80) return false;
      codepoint = (codepoint << 6) | (byte & 0x3f);
    }
    if (codepoint < minimum || codepoint > 0x10ffff ||
        (codepoint >= 0xd800 && codepoint <= 0xdfff) || codepoint < 0x20 ||
        (codepoint >= 0x7f && codepoint <= 0x9f) || codepoint == 0x2028 ||
        codepoint == 0x2029)
      return false;
  }
  return true;
}

bool valid_shaping_context(
    const char *text, uint32_t length,
    uint32_t maximum_bytes =
        PLAINROOT_RENDER_TEXT_SHAPING_CONTEXT_MAX_BYTES_V1) {
  if (text == nullptr || length == 0 || length > maximum_bytes)
    return false;
  for (uint32_t index = 0; index < length;) {
    const auto first = static_cast<unsigned char>(text[index++]);
    uint32_t codepoint = first;
    unsigned extra = 0;
    uint32_t minimum = 0;
    if (first >= 0xc2 && first <= 0xdf) {
      codepoint &= 0x1f;
      extra = 1;
      minimum = 0x80;
    } else if (first >= 0xe0 && first <= 0xef) {
      codepoint &= 0x0f;
      extra = 2;
      minimum = 0x800;
    } else if (first >= 0xf0 && first <= 0xf4) {
      codepoint &= 0x07;
      extra = 3;
      minimum = 0x10000;
    } else if (first >= 0x80) {
      return false;
    }
    if (extra > length - index) return false;
    for (unsigned continuation = 0; continuation < extra; ++continuation) {
      const auto byte = static_cast<unsigned char>(text[index++]);
      if ((byte & 0xc0) != 0x80) return false;
      codepoint = (codepoint << 6) | (byte & 0x3f);
    }
    if (codepoint < minimum || codepoint > 0x10ffff ||
        (codepoint >= 0xd800 && codepoint <= 0xdfff) || codepoint == 0 ||
        codepoint == '\r' || codepoint == '\n' || codepoint == 0x2028 ||
        codepoint == 0x2029)
      return false;
  }
  return true;
}

}  // namespace

extern "C" {

static plainroot_render_text_layout* create_shaped_layout(
    const std::shared_ptr<const plainroot_render_text_font_data>& selected_font,
    const plainroot_render_text_layout_options_v1* options,
    const char *shaping_context_utf8 = nullptr,
    uint32_t shaping_context_utf8_length = 0,
    uint32_t shaping_context_item_offset = 0) {
  if (selected_font == nullptr || options == nullptr ||
      options->struct_size != sizeof(*options) ||
      options->utf8_length >
          static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
      shaping_context_utf8_length >
          static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
      (shaping_context_utf8 == nullptr &&
       (shaping_context_utf8_length != 0 || shaping_context_item_offset != 0)) ||
      (shaping_context_utf8 != nullptr &&
       (shaping_context_item_offset > shaping_context_utf8_length ||
        options->utf8_length >
            shaping_context_utf8_length - shaping_context_item_offset ||
        std::memcmp(shaping_context_utf8 + shaping_context_item_offset,
                    options->utf8, options->utf8_length) != 0)) ||
      !std::isfinite(options->font_size) || options->font_size <= 0.0F ||
      options->font_size > 4096.0F ||
      (options->direction != PLAINROOT_RENDER_TEXT_LTR &&
       options->direction != PLAINROOT_RENDER_TEXT_RTL) ||
      !valid_run(options->utf8, options->utf8_length))
    return nullptr;

  TextShapeProfileScope profile(options->utf8_length);
  try {
    auto layout = std::make_unique<plainroot_render_text_layout>();
    layout->font = selected_font;
    layout->fonts.push_back(layout->font);
    if (options->utf8_length != 0)
      layout->text.assign(options->utf8, options->utf8_length);

    hb_font_t *font = layout->font->shaping_font;
    hb_buffer_t *buffer = reusable_shaping_buffer();
    if (font == nullptr || font == hb_font_get_empty() || buffer == nullptr ||
        !hb_buffer_allocation_successful(buffer))
      return nullptr;

    const auto upem = hb_face_get_upem(layout->font->face);
    hb_buffer_set_direction(buffer, options->direction == PLAINROOT_RENDER_TEXT_LTR
                                        ? HB_DIRECTION_LTR
                                        : HB_DIRECTION_RTL);
    if (options->script_tag != 0)
      hb_buffer_set_script(buffer,
                           hb_script_from_iso15924_tag(options->script_tag));
    // Explicit default avoids the process locale becoming a hidden input.
    hb_buffer_set_language(buffer, hb_language_from_string(
                                       options->language != nullptr
                                           ? options->language
                                           : "und",
                                       -1));
    hb_buffer_set_cluster_level(buffer, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES);
    const char *shape_text = shaping_context_utf8 != nullptr
                                 ? shaping_context_utf8
                                 : layout->text.data();
    const uint32_t shape_text_length = shaping_context_utf8 != nullptr
                                           ? shaping_context_utf8_length
                                           : static_cast<uint32_t>(
                                                 layout->text.size());
    const uint32_t item_offset = shaping_context_utf8 != nullptr
                                     ? shaping_context_item_offset
                                     : 0;
    hb_buffer_add_utf8(buffer, shape_text,
                       static_cast<int>(shape_text_length),
                       static_cast<int>(item_offset),
                       static_cast<int>(options->utf8_length));
    hb_buffer_guess_segment_properties(buffer);
    if (!hb_shape_full(font, buffer, nullptr, 0, nullptr) ||
        !hb_buffer_allocation_successful(buffer))
      return nullptr;

    const double scale = static_cast<double>(options->font_size) / upem;
    auto& metrics = layout->metrics;
    metrics.struct_size = sizeof(metrics);
    metrics.font_size = options->font_size;
    hb_font_extents_t extents{};
    hb_font_get_h_extents(font, &extents);
    metrics.ascent = static_cast<float>(extents.ascender * scale);
    metrics.descent = static_cast<float>(-static_cast<double>(extents.descender) * scale);
    metrics.line_gap = static_cast<float>(extents.line_gap * scale);

    unsigned count = 0;
    const auto* infos = hb_buffer_get_glyph_infos(buffer, &count);
    const auto* positions = hb_buffer_get_glyph_positions(buffer, nullptr);
    layout->glyphs.reserve(count);
    double pen_x = 0.0;
    double pen_y = 0.0;
    double ink_left = 0.0;
    double ink_top = 0.0;
    double ink_right = 0.0;
    double ink_bottom = 0.0;
    bool have_ink = false;
    for (unsigned i = 0; i < count; ++i) {
      if (infos[i].cluster < item_offset ||
          infos[i].cluster >= item_offset + options->utf8_length)
        return nullptr;
      plainroot_render_text_glyph_v1 glyph{};
      glyph.struct_size = sizeof(glyph);
      glyph.glyph_id = infos[i].codepoint;
      glyph.cluster = infos[i].cluster - item_offset;
      const double x = pen_x + positions[i].x_offset * scale;
      const double y = pen_y - positions[i].y_offset * scale;
      glyph.x = static_cast<float>(x);
      glyph.y = static_cast<float>(y);
      glyph.advance_x = static_cast<float>(positions[i].x_advance * scale);
      glyph.advance_y = static_cast<float>(
          -static_cast<double>(positions[i].y_advance) * scale);
      layout->glyphs.push_back(glyph);
      layout->glyph_font_indices.push_back(0);
      layout->glyph_directions.push_back(options->direction);

      hb_glyph_extents_t ink{};
      if (hb_font_get_glyph_extents(font, glyph.glyph_id, &ink) &&
          ink.width != 0 && ink.height != 0) {
        const double x0 = x + ink.x_bearing * scale;
        const double y0 = y - ink.y_bearing * scale;
        const double x1 = x0 + ink.width * scale;
        const double y1 = y0 - ink.height * scale;
        const auto left = std::min(x0, x1);
        const auto right = std::max(x0, x1);
        const auto top = std::min(y0, y1);
        const auto bottom = std::max(y0, y1);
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
      pen_x += positions[i].x_advance * scale;
      pen_y -= positions[i].y_advance * scale;
    }
    // Keep layout metrics in physical-width coordinates. The public layout
    // path normalizes glyph origins to the visual left edge while preserving
    // HarfBuzz advances, including their direction.
    metrics.advance_x = static_cast<float>(std::abs(pen_x));
    metrics.advance_y = static_cast<float>(pen_y);
    metrics.ink_x = static_cast<float>(ink_left);
    metrics.ink_y = static_cast<float>(ink_top);
    metrics.ink_width = static_cast<float>(ink_right - ink_left);
    metrics.ink_height = static_cast<float>(ink_bottom - ink_top);
    profile.set_glyph_count(layout->glyphs.size());
    return layout.release();
  } catch (...) {
    return nullptr;
  }
}

static plainroot_render_text_layout* create_text_layout_with_context_v1(
    const plainroot_render_text_context* context,
    const plainroot_render_text_layout_options_v1* options,
    const char *shaping_context_utf8,
    uint32_t shaping_context_utf8_length,
    uint32_t shaping_context_item_offset,
    bool resolve_bidi_from_complete_context = false,
    uint32_t paragraph_direction =
        PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO,
    bool shaping_context_prevalidated = false,
    bool bidi_direction_pre_resolved = false,
    plainroot::render::text_detail::FontFallbackCache*
        shared_font_fallback = nullptr) {
  using Clock = std::chrono::steady_clock;
  const bool profile = options != nullptr && options->utf8_length >= 1024 &&
                       text_layout_profile_enabled();
  const auto layout_started = profile ? Clock::now() : Clock::time_point{};
  if (context == nullptr || context->fonts.empty() || options == nullptr ||
      options->struct_size != sizeof(*options) ||
      options->utf8_length >
          static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
      (shaping_context_utf8 == nullptr &&
       (shaping_context_utf8_length != 0 ||
        shaping_context_item_offset != 0)) ||
      (shaping_context_utf8 != nullptr &&
       ((!shaping_context_prevalidated &&
         !valid_shaping_context(
             shaping_context_utf8, shaping_context_utf8_length,
             resolve_bidi_from_complete_context
                 ? PLAINROOT_RENDER_TEXT_COMPLETE_PARAGRAPH_MAX_BYTES_V1
                 : PLAINROOT_RENDER_TEXT_SHAPING_CONTEXT_MAX_BYTES_V1)) ||
        shaping_context_item_offset > shaping_context_utf8_length ||
        options->utf8_length > shaping_context_utf8_length -
                                   shaping_context_item_offset ||
        (options->utf8_length != 0 &&
         std::memcmp(shaping_context_utf8 + shaping_context_item_offset,
                     options->utf8, options->utf8_length) != 0))) ||
      (resolve_bidi_from_complete_context &&
       (shaping_context_utf8 == nullptr ||
        paragraph_direction > PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL)) ||
      !std::isfinite(options->font_size) || options->font_size <= 0.0F ||
      options->font_size > 4096.0F ||
      (options->direction != PLAINROOT_RENDER_TEXT_LTR &&
       options->direction != PLAINROOT_RENDER_TEXT_RTL) ||
      !valid_run(options->utf8, options->utf8_length))
    return nullptr;
  const double validation_ms = profile
      ? std::chrono::duration<double, std::milli>(Clock::now() - layout_started)
            .count()
      : 0.0;

  if (options->utf8_length == 0)
    return create_shaped_layout(context->fonts.front(), options,
                                shaping_context_utf8,
                                shaping_context_utf8_length,
                                shaping_context_item_offset);

  try {
    struct Codepoint {
      FriBidiChar value;
      size_t byte_offset;
      size_t byte_length;
    };
    struct VisualRun {
      size_t first;
      size_t end;
      FriBidiStrIndex visual_first;
      bool rtl;
      uint32_t script_tag;
      size_t font_index;
    };

    const char* paragraph_utf8 = resolve_bidi_from_complete_context
                                     ? shaping_context_utf8
                                     : options->utf8;
    const uint32_t paragraph_utf8_length = resolve_bidi_from_complete_context
                                               ? shaping_context_utf8_length
                                               : options->utf8_length;
    const uint32_t item_offset =
        resolve_bidi_from_complete_context ? shaping_context_item_offset : 0;
    const uint32_t item_end = item_offset + options->utf8_length;

    std::vector<Codepoint> paragraph_codepoints;
    std::vector<FriBidiChar> paragraph_logical;
    for (size_t offset = 0; offset < paragraph_utf8_length;) {
      const size_t start = offset;
      const auto first = static_cast<unsigned char>(paragraph_utf8[offset++]);
      uint32_t value = first;
      size_t extra = 0;
      if (first >= 0xf0) {
        value &= 0x07;
        extra = 3;
      } else if (first >= 0xe0) {
        value &= 0x0f;
        extra = 2;
      } else if (first >= 0xc0) {
        value &= 0x1f;
        extra = 1;
      }
      for (size_t index = 0; index < extra; ++index)
        value = (value << 6) |
                (static_cast<unsigned char>(paragraph_utf8[offset++]) & 0x3f);
      paragraph_codepoints.push_back({static_cast<FriBidiChar>(value), start,
                                      offset - start});
      paragraph_logical.push_back(static_cast<FriBidiChar>(value));
    }
    const double decode_ms = profile
        ? std::chrono::duration<double, std::milli>(Clock::now() - layout_started)
                  .count() - validation_ms
        : 0.0;

    const auto count = static_cast<FriBidiStrIndex>(paragraph_logical.size());
    std::vector<FriBidiStrIndex> paragraph_logical_to_visual(
        paragraph_logical.size());
    std::vector<FriBidiLevel> paragraph_levels(paragraph_logical.size());
    FriBidiParType base_direction = FRIBIDI_PAR_LTR;
    if (resolve_bidi_from_complete_context) {
      switch (paragraph_direction) {
      case PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO:
        base_direction = FRIBIDI_PAR_ON;
        break;
      case PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR:
        base_direction = FRIBIDI_PAR_LTR;
        break;
      case PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL:
        base_direction = FRIBIDI_PAR_RTL;
        break;
      }
    } else {
      base_direction = options->direction == PLAINROOT_RENDER_TEXT_RTL
                           ? FRIBIDI_PAR_RTL
                           : FRIBIDI_PAR_LTR;
    }
    const auto bidi_started = profile ? Clock::now() : Clock::time_point{};
    if (bidi_direction_pre_resolved) {
      const bool rtl = options->direction == PLAINROOT_RENDER_TEXT_RTL;
      base_direction = rtl ? FRIBIDI_PAR_RTL : FRIBIDI_PAR_LTR;
      for (FriBidiStrIndex index = 0; index < count; ++index) {
        paragraph_logical_to_visual[static_cast<size_t>(index)] =
            rtl ? count - index - 1 : index;
        paragraph_levels[static_cast<size_t>(index)] = rtl ? 1 : 0;
      }
    } else if (fribidi_log2vis(
                   paragraph_logical.data(), count, &base_direction, nullptr,
                   paragraph_logical_to_visual.data(), nullptr,
                   paragraph_levels.data()) == 0) {
      return nullptr;
    }
    const double bidi_ms = profile
        ? std::chrono::duration<double, std::milli>(Clock::now() - bidi_started)
              .count()
        : 0.0;

    const auto runs_started = profile ? Clock::now() : Clock::time_point{};
    const uint32_t resolved_direction = base_direction == FRIBIDI_PAR_RTL
                                            ? PLAINROOT_RENDER_TEXT_RTL
                                            : PLAINROOT_RENDER_TEXT_LTR;
    size_t item_first_codepoint = paragraph_codepoints.size();
    size_t item_end_codepoint = paragraph_codepoints.size();
    for (size_t index = 0; index < paragraph_codepoints.size(); ++index) {
      const auto& codepoint = paragraph_codepoints[index];
      if (codepoint.byte_offset == item_offset)
        item_first_codepoint = index;
      if (codepoint.byte_offset + codepoint.byte_length == item_end)
        item_end_codepoint = index + 1;
    }
    if (item_first_codepoint == paragraph_codepoints.size() ||
        item_end_codepoint < item_first_codepoint ||
        (options->utf8_length != 0 &&
         item_end_codepoint == paragraph_codepoints.size() &&
         paragraph_codepoints.back().byte_offset +
                 paragraph_codepoints.back().byte_length !=
             item_end))
      return nullptr;

    const auto has_opposite_direction_neighbor = [&](bool before) {
      if (!resolve_bidi_from_complete_context)
        return false;
      if (before) {
        return item_first_codepoint > 0 &&
               FRIBIDI_LEVEL_IS_RTL(
                   paragraph_levels[item_first_codepoint - 1]) !=
                   FRIBIDI_LEVEL_IS_RTL(
                       paragraph_levels[item_first_codepoint]);
      }
      return item_end_codepoint > 0 &&
             item_end_codepoint < paragraph_codepoints.size() &&
             FRIBIDI_LEVEL_IS_RTL(
                 paragraph_levels[item_end_codepoint - 1]) !=
                 FRIBIDI_LEVEL_IS_RTL(
                     paragraph_levels[item_end_codepoint]);
    };
    const bool has_preceding_opposite_direction =
        has_opposite_direction_neighbor(true);
    const bool has_following_opposite_direction =
        has_opposite_direction_neighbor(false);

    std::vector<Codepoint> codepoints;
    codepoints.reserve(item_end_codepoint - item_first_codepoint);
    for (size_t index = item_first_codepoint; index < item_end_codepoint;
         ++index) {
      const auto& source = paragraph_codepoints[index];
      codepoints.push_back(
          {source.value, source.byte_offset - item_offset, source.byte_length});
    }

    std::optional<plainroot::render::text_detail::FontFallbackCache>
        local_font_fallback;
    if (shared_font_fallback == nullptr) {
      local_font_fallback.emplace(context);
      shared_font_fallback = &*local_font_fallback;
    }
    auto& font_fallback = *shared_font_fallback;
    std::vector<uint32_t> graphemes;
    const auto is_grapheme_boundary = [&](size_t index) {
      if (graphemes.empty() &&
          !plainroot::render::prototype::detail::grapheme_boundaries(
              {paragraph_utf8, paragraph_utf8_length}, &graphemes))
        throw std::runtime_error("grapheme segmentation failed");
      return std::binary_search(graphemes.begin(), graphemes.end(),
                                paragraph_codepoints[index].byte_offset);
    };
    std::vector<VisualRun> runs;
    for (size_t first = 0; first < paragraph_codepoints.size();) {
      const bool rtl = FRIBIDI_LEVEL_IS_RTL(paragraph_levels[first]);
      size_t end = first + 1;
      while (end < paragraph_codepoints.size() &&
             FRIBIDI_LEVEL_IS_RTL(paragraph_levels[end]) == rtl)
        ++end;
      // Preserve fallback selection over the complete script segment because
      // HarfBuzz also consumes neighboring text from the shaping context.
      // Only build runs and test fonts for script segments intersecting the
      // selected item.
      uint32_t last_strong_script = 0;
      for (size_t index = first; index < end; ++index) {
        const auto script = hb_unicode_script(
            hb_unicode_funcs_get_default(), paragraph_codepoints[index].value);
        if (script == HB_SCRIPT_COMMON || script == HB_SCRIPT_INHERITED ||
            script == HB_SCRIPT_UNKNOWN)
          continue;
        last_strong_script = hb_script_to_iso15924_tag(script);
      }

      const auto append_selected_script_segment =
          [&](size_t segment_first, size_t segment_end,
              uint32_t script_tag) {
            if (segment_first >= item_end_codepoint || segment_end <= item_first_codepoint)
              return;
            font_fallback.for_each_run(
                paragraph_logical, segment_first, segment_end, is_grapheme_boundary,
                [&](size_t font_first, size_t font_end, size_t font_index) {
                  const size_t selected_first =
                      std::max(font_first, item_first_codepoint);
                  const size_t selected_end = std::min(font_end, item_end_codepoint);
                  if (selected_first >= selected_end) return;

                  FriBidiStrIndex selected_visual_first =
                      paragraph_logical_to_visual[selected_first];
                  for (size_t index = selected_first + 1; index < selected_end; ++index)
                    selected_visual_first = std::min(
                        selected_visual_first, paragraph_logical_to_visual[index]);
                  runs.push_back({selected_first - item_first_codepoint,
                                  selected_end - item_first_codepoint,
                                  selected_visual_first, rtl, script_tag, font_index});
                });
          };

      uint32_t preceding_strong_script = 0;
      size_t segment_first = first;
      uint32_t segment_script_tag = 0;
      for (size_t index = first; index < end; ++index) {
        const auto script = hb_unicode_script(
            hb_unicode_funcs_get_default(), paragraph_codepoints[index].value);
        uint32_t script_tag = 0;
        if (script != HB_SCRIPT_COMMON && script != HB_SCRIPT_INHERITED &&
            script != HB_SCRIPT_UNKNOWN) {
          script_tag = hb_script_to_iso15924_tag(script);
          preceding_strong_script = script_tag;
        } else if (preceding_strong_script != 0) {
          script_tag = preceding_strong_script;
        } else if (last_strong_script != 0) {
          script_tag = last_strong_script;
        } else {
          script_tag = options->script_tag;
        }

        if (index == first) {
          segment_script_tag = script_tag;
          continue;
        }
        if (script_tag == segment_script_tag) continue;
        if (context->fonts.size() > 1 && !is_grapheme_boundary(index)) {
          preceding_strong_script = segment_script_tag;
          continue;
        }

        append_selected_script_segment(segment_first, index,
                                       segment_script_tag);
        segment_first = index;
        segment_script_tag = script_tag;
      }
      append_selected_script_segment(segment_first, end, segment_script_tag);
      first = end;
    }
    std::sort(runs.begin(), runs.end(), [](const auto& left, const auto& right) {
      return left.visual_first < right.visual_first;
    });
    const double run_selection_ms = profile
        ? std::chrono::duration<double, std::milli>(Clock::now() - runs_started)
              .count()
        : 0.0;

    if (runs.size() == 1 && !runs.front().rtl &&
        resolved_direction == PLAINROOT_RENDER_TEXT_LTR) {
      auto run_options = *options;
      run_options.direction = PLAINROOT_RENDER_TEXT_LTR;
      run_options.script_tag = runs.front().script_tag;
      const auto shaping_started = profile ? Clock::now() : Clock::time_point{};
      auto *layout = create_shaped_layout(
          context->fonts[runs.front().font_index], &run_options,
          shaping_context_utf8, shaping_context_utf8_length,
          shaping_context_item_offset);
      if (profile) {
        const double shaping_ms = std::chrono::duration<double, std::milli>(
                                      Clock::now() - shaping_started)
                                      .count();
        const double total_ms = std::chrono::duration<double, std::milli>(
                                    Clock::now() - layout_started)
                                    .count();
        std::fprintf(stderr,
                     "plainroot-render-profile op=text-layout "
                     "bytes=%u context_bytes=%u codepoints=%zu runs=%zu "
                     "path=single validation_ms=%.3f decode_ms=%.3f "
                     "bidi_ms=%.3f run_selection_ms=%.3f shaping_ms=%.3f "
                     "total_ms=%.3f\n",
                     options->utf8_length, shaping_context_utf8_length,
                     paragraph_codepoints.size(), runs.size(), validation_ms,
                     decode_ms, bidi_ms, run_selection_ms, shaping_ms,
                     total_ms);
      }
      if (layout != nullptr) {
        layout->has_preceding_bidi_boundary =
            has_preceding_opposite_direction;
        layout->has_following_bidi_boundary =
            has_following_opposite_direction;
      }
      return layout;
    }

    auto layout = std::make_unique<plainroot_render_text_layout>();
    layout->font = context->fonts.front();
    layout->fonts = context->fonts;
    layout->has_preceding_bidi_boundary =
        has_preceding_opposite_direction;
    layout->has_following_bidi_boundary =
        has_following_opposite_direction;
    layout->text.assign(options->utf8, options->utf8_length);
    layout->metrics.struct_size = sizeof(layout->metrics);
    layout->metrics.font_size = options->font_size;

    float visual_x = 0.0F;
    float ascent = 0.0F;
    float descent = 0.0F;
    float line_gap = 0.0F;
    float ink_left = 0.0F;
    float ink_top = 0.0F;
    float ink_right = 0.0F;
    float ink_bottom = 0.0F;
    bool have_ink = false;
    const auto shaping_started = profile ? Clock::now() : Clock::time_point{};
    for (const auto& run : runs) {
      const size_t byte_start = codepoints[run.first].byte_offset;
      const size_t byte_end = codepoints[run.end - 1].byte_offset +
                              codepoints[run.end - 1].byte_length;
      plainroot_render_text_layout_options_v1 run_options = *options;
      run_options.utf8 = options->utf8 + byte_start;
      run_options.utf8_length = static_cast<uint32_t>(byte_end - byte_start);
      run_options.direction = run.rtl ? PLAINROOT_RENDER_TEXT_RTL
                                      : PLAINROOT_RENDER_TEXT_LTR;
      run_options.script_tag = run.script_tag;
      std::unique_ptr<plainroot_render_text_layout, decltype(
          &plainroot_render_text_layout_destroy)> shaped(
              create_shaped_layout(context->fonts[run.font_index],
                                   &run_options, shaping_context_utf8,
                                   shaping_context_utf8_length,
                                   shaping_context_utf8 == nullptr
                                       ? 0
                                       : shaping_context_item_offset +
                                             static_cast<uint32_t>(byte_start)),
              plainroot_render_text_layout_destroy);
      if (shaped == nullptr) return nullptr;

      const float run_width = shaped->metrics.advance_x;
      const bool negative_rtl_advances = run.rtl && std::any_of(
          shaped->glyphs.begin(), shaped->glyphs.end(),
          [](const auto& glyph) { return glyph.advance_x < 0.0F; });
      const float run_shift =
          visual_x + (negative_rtl_advances ? run_width : 0.0F);
      for (size_t glyph_index = 0; glyph_index < shaped->glyphs.size();
           ++glyph_index) {
        auto glyph = shaped->glyphs[glyph_index];
        glyph.cluster += static_cast<uint32_t>(byte_start);
        glyph.x += run_shift;
        layout->glyphs.push_back(glyph);
        layout->glyph_font_indices.push_back(run.font_index);
        layout->glyph_directions.push_back(
            shaped->glyph_directions[glyph_index]);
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
    }
    const double shaping_ms = profile
        ? std::chrono::duration<double, std::milli>(Clock::now() - shaping_started)
              .count()
        : 0.0;

    layout->metrics.advance_x = visual_x;
    layout->metrics.ascent = ascent;
    layout->metrics.descent = descent;
    layout->metrics.line_gap = line_gap;
    layout->metrics.ink_x = have_ink ? ink_left : 0.0F;
    layout->metrics.ink_y = have_ink ? ink_top : 0.0F;
    layout->metrics.ink_width = have_ink ? ink_right - ink_left : 0.0F;
    layout->metrics.ink_height = have_ink ? ink_bottom - ink_top : 0.0F;
    if (profile) {
      const double total_ms = std::chrono::duration<double, std::milli>(
                                  Clock::now() - layout_started)
                                  .count();
      std::fprintf(stderr,
                   "plainroot-render-profile op=text-layout "
                   "bytes=%u context_bytes=%u codepoints=%zu runs=%zu "
                   "path=multi validation_ms=%.3f decode_ms=%.3f "
                   "bidi_ms=%.3f run_selection_ms=%.3f shaping_ms=%.3f "
                   "total_ms=%.3f\n",
                   options->utf8_length, shaping_context_utf8_length,
                   paragraph_codepoints.size(), runs.size(), validation_ms,
                   decode_ms, bidi_ms, run_selection_ms, shaping_ms, total_ms);
    }
    return layout.release();
  } catch (...) {
    return nullptr;
  }
}

plainroot_render_text_layout *plainroot_render_text_layout_create_v1(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options) {
  return create_text_layout_with_context_v1(context, options, nullptr, 0, 0);
}

static bool apply_text_layout_options_v2(
    plainroot_render_text_layout *layout,
    const plainroot_render_text_layout_options_v2 *options) {
  if (layout == nullptr || options == nullptr)
    return false;
  try {
    if (options->letter_spacing != 0.0F) {
      struct ClusterBounds {
        float left;
        float right;
        uint32_t id;
        size_t rightmost;
      };
      std::vector<ClusterBounds> clusters;
      clusters.reserve(layout->glyphs.size());
      std::unordered_map<uint32_t, size_t> cluster_indices;
      cluster_indices.reserve(layout->glyphs.size());
      for (size_t glyph_index = 0; glyph_index < layout->glyphs.size();
           ++glyph_index) {
        const auto& glyph = layout->glyphs[glyph_index];
        const auto [found, inserted] =
            cluster_indices.try_emplace(glyph.cluster, clusters.size());
        if (inserted) {
          clusters.push_back({glyph.x, glyph.x, glyph.cluster, glyph_index});
        } else {
          auto& cluster = clusters[found->second];
          if (glyph.x < cluster.left) cluster.left = glyph.x;
          if (glyph.x > cluster.right) {
            cluster.right = glyph.x;
            cluster.rightmost = glyph_index;
          }
        }
      }
      std::sort(clusters.begin(), clusters.end(), [](const auto& left,
                                                     const auto& right) {
        return left.left < right.left;
      });
      if (clusters.size() > 1) {
        cluster_indices.clear();
        for (size_t cluster_index = 0; cluster_index < clusters.size();
             ++cluster_index)
          cluster_indices.emplace(clusters[cluster_index].id, cluster_index);

        std::vector<float> offsets(clusters.size());
        for (size_t i = 0; i < clusters.size(); ++i)
          offsets[i] = options->letter_spacing * static_cast<float>(i);
        for (auto& glyph : layout->glyphs) {
          const auto found = cluster_indices.find(glyph.cluster);
          if (found != cluster_indices.end())
            glyph.x += offsets[found->second];
        }
        for (const auto& cluster : clusters) {
          auto& glyph = layout->glyphs[cluster.rightmost];
          glyph.advance_x += glyph.advance_x >= 0.0F
              ? options->letter_spacing : -options->letter_spacing;
        }
        layout->metrics.advance_x = std::max(
            0.0F, layout->metrics.advance_x +
                      options->letter_spacing *
                          static_cast<float>(clusters.size() - 1));
      }
    }
    if (options->line_height > 0.0F) {
      const float natural = layout->metrics.ascent + layout->metrics.descent;
      layout->metrics.line_gap = options->line_height > natural
          ? options->line_height - natural : layout->metrics.line_gap;
    }
    return true;
  } catch (...) {
    return false;
  }
}

plainroot_render_text_layout* plainroot_render_text_layout_create_v2(
    const plainroot_render_text_context* context,
    const plainroot_render_text_layout_options_v2* options) {
  if (context == nullptr || options == nullptr ||
      options->struct_size != sizeof(*options) ||
      options->base.struct_size != sizeof(options->base) ||
      !std::isfinite(options->font_weight) || options->font_weight < 1.0F ||
      options->font_weight > 1000.0F ||
      !std::isfinite(options->letter_spacing) ||
      std::abs(options->letter_spacing) > 4096.0F ||
      !std::isfinite(options->line_height) || options->line_height < 0.0F ||
      options->line_height > 16384.0F)
    return nullptr;
  try {
    plainroot_render_text_context weighted;
    weighted.fonts.reserve(context->fonts.size());
    for (const auto& font : context->fonts)
      weighted.fonts.push_back(
          plainroot_render_text_font_with_weight(font, options->font_weight));
    auto* layout = create_text_layout_with_context_v1(
        &weighted, &options->base, nullptr, 0, 0);
    if (layout == nullptr) return nullptr;
    if (!apply_text_layout_options_v2(layout, options)) {
      plainroot_render_text_layout_destroy(layout);
      return nullptr;
    }
    return layout;
  } catch (...) {
    return nullptr;
  }
}

plainroot_render_text_layout *plainroot_render_text_layout_create_v6(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v6 *options) {
  if (context == nullptr || options == nullptr ||
      options->struct_size != sizeof(*options) ||
      options->base.struct_size != sizeof(options->base) ||
      options->base.base.struct_size != sizeof(options->base.base) ||
      options->shaping_context_utf8 == nullptr ||
      !valid_shaping_context(options->shaping_context_utf8,
                             options->shaping_context_utf8_length) ||
      options->shaping_context_item_offset >
          options->shaping_context_utf8_length ||
      (options->base.base.utf8_length != 0 &&
       options->base.base.utf8 == nullptr) ||
      options->base.base.utf8_length >
          options->shaping_context_utf8_length -
              options->shaping_context_item_offset ||
      (options->base.base.utf8_length != 0 &&
       std::memcmp(options->shaping_context_utf8 +
                       options->shaping_context_item_offset,
                   options->base.base.utf8,
                   options->base.base.utf8_length) != 0) ||
      !std::isfinite(options->base.font_weight) ||
      options->base.font_weight < 1.0F ||
      options->base.font_weight > 1000.0F ||
      !std::isfinite(options->base.letter_spacing) ||
      std::abs(options->base.letter_spacing) > 4096.0F ||
      !std::isfinite(options->base.line_height) ||
      options->base.line_height < 0.0F ||
      options->base.line_height > 16384.0F)
    return nullptr;
  try {
    plainroot_render_text_context weighted;
    weighted.fonts.reserve(context->fonts.size());
    for (const auto &font : context->fonts)
      weighted.fonts.push_back(
          plainroot_render_text_font_with_weight(font,
                                                 options->base.font_weight));
    auto *layout = create_text_layout_with_context_v1(
        &weighted, &options->base.base,
        options->shaping_context_utf8,
        options->shaping_context_utf8_length,
        options->shaping_context_item_offset);
    if (layout == nullptr) return nullptr;
    if (!apply_text_layout_options_v2(layout, &options->base)) {
      plainroot_render_text_layout_destroy(layout);
      return nullptr;
    }
    return layout;
  } catch (...) {
    return nullptr;
  }
}

plainroot_render_text_layout* plainroot_render_text_layout_create_v7(
    const plainroot_render_text_context* context,
    const plainroot_render_text_layout_options_v7* options) {
  if (context == nullptr || options == nullptr ||
      options->struct_size != sizeof(*options) ||
      options->base.struct_size != sizeof(options->base) ||
      options->base.base.struct_size != sizeof(options->base.base) ||
      options->paragraph_utf8 == nullptr ||
      options->paragraph_utf8_length == 0 ||
      options->paragraph_utf8_length >
          PLAINROOT_RENDER_TEXT_COMPLETE_PARAGRAPH_MAX_BYTES_V1 ||
      std::memchr(options->paragraph_utf8, '\n',
                  options->paragraph_utf8_length) != nullptr ||
      std::memchr(options->paragraph_utf8, '\r',
                  options->paragraph_utf8_length) != nullptr ||
      options->item_offset > options->paragraph_utf8_length ||
      options->base.base.utf8 == nullptr ||
      options->base.base.utf8_length == 0 ||
      options->base.base.utf8_length >
          options->paragraph_utf8_length - options->item_offset ||
      (options->paragraph_direction !=
           PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO &&
       options->paragraph_direction !=
           PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR &&
       options->paragraph_direction !=
           PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL) ||
      !std::isfinite(options->base.font_weight) ||
      options->base.font_weight < 1.0F || options->base.font_weight > 1000.0F ||
      !std::isfinite(options->base.letter_spacing) ||
      std::abs(options->base.letter_spacing) > 4096.0F ||
      !std::isfinite(options->base.line_height) ||
      options->base.line_height < 0.0F || options->base.line_height > 16384.0F)
    return nullptr;
  try {
    plainroot_render_text_context weighted;
    weighted.fonts.reserve(context->fonts.size());
    for (const auto& font : context->fonts)
      weighted.fonts.push_back(plainroot_render_text_font_with_weight(
          font, options->base.font_weight));
    auto* layout = create_text_layout_with_context_v1(
        &weighted, &options->base.base, options->paragraph_utf8,
        options->paragraph_utf8_length, options->item_offset, true,
        options->paragraph_direction);
    if (layout == nullptr)
      return nullptr;
    if (!apply_text_layout_options_v2(layout, &options->base)) {
      plainroot_render_text_layout_destroy(layout);
      return nullptr;
    }
    return layout;
  } catch (...) {
    return nullptr;
  }
}

plainroot_render_text_layout* plainroot_render_text_layout_create_glyph_view_v1(
    const plainroot_render_text_layout* layout, size_t first_glyph, size_t glyph_count) {
  const size_t available = plainroot_render_text_layout_glyph_count(layout);
  if (!glyph_count || first_glyph > available || glyph_count > available - first_glyph)
    return nullptr;
  if (first_glyph == 0 && glyph_count == available)
    return plainroot_render_text_layout_retain(layout);
  auto* view = new (std::nothrow) plainroot_render_text_layout;
  if (!view) return nullptr;
  view->glyph_source = plainroot_render_text_layout_retain(text_layout_source(layout));
  view->first_glyph = layout->first_glyph + first_glyph;
  view->glyph_view_count = glyph_count;
  return view;
}

plainroot_render_text_layout* plainroot_render_text_layout_retain(
    const plainroot_render_text_layout* layout) {
  if (layout != nullptr)
    layout->references.fetch_add(1, std::memory_order_relaxed);
  return const_cast<plainroot_render_text_layout*>(layout);
}

void plainroot_render_text_layout_destroy(plainroot_render_text_layout* layout) {
  if (layout != nullptr &&
      layout->references.fetch_sub(1, std::memory_order_acq_rel) == 1)
    delete layout;
}

int plainroot_render_text_layout_metrics_v1(
    const plainroot_render_text_layout* layout,
    plainroot_render_text_metrics_v1* metrics) {
  if (layout == nullptr || metrics == nullptr ||
      metrics->struct_size != sizeof(*metrics))
    return 0;
  *metrics = text_layout_source(layout)->metrics;
  return 1;
}

size_t plainroot_render_text_layout_glyph_count(
    const plainroot_render_text_layout* layout) {
  if (layout == nullptr) return 0;
  return layout->glyph_source ? layout->glyph_view_count : layout->glyphs.size();
}

int plainroot_render_text_layout_glyph_v1(
    const plainroot_render_text_layout* layout, size_t index,
    plainroot_render_text_glyph_v1* glyph) {
  if (layout == nullptr || glyph == nullptr ||
      glyph->struct_size != sizeof(*glyph) ||
      index >= plainroot_render_text_layout_glyph_count(layout))
    return 0;
  *glyph = text_layout_source(layout)->glyphs[layout->first_glyph + index];
  return 1;
}

int plainroot_render_text_layout_glyph_font_v2(
    const plainroot_render_text_layout* layout, size_t index,
    plainroot_render_text_font_v2* font) {
  if (layout == nullptr || font == nullptr || font->struct_size != sizeof(*font) ||
      index >= plainroot_render_text_layout_glyph_count(layout))
    return 0;
  index += layout->first_glyph;
  layout = text_layout_source(layout);
  if (index >= layout->glyph_font_indices.size()) return 0;
  const size_t font_index = layout->glyph_font_indices[index];
  if (font_index >= layout->fonts.size()) return 0;
  const auto& source = layout->fonts[font_index];
  *font = {sizeof(*font), source->id, source->bytes->data(),
           source->bytes->size(), source->face_index,
           source->variations.data(), source->variations.size()};
  return 1;
}

int plainroot_render_text_layout_font_v1(
    const plainroot_render_text_layout* layout,
    plainroot_render_text_font_v1* font) {
  if (layout == nullptr || font == nullptr || font->struct_size != sizeof(*font))
    return 0;
  layout = text_layout_source(layout);
  *font = {sizeof(*font), layout->font->id, layout->font->bytes->data(),
           layout->font->bytes->size(), layout->font->face_index};
  return 1;
}

int plainroot_render_text_layout_font_v2(
    const plainroot_render_text_layout* layout,
    plainroot_render_text_font_v2* font) {
  if (layout == nullptr || font == nullptr || font->struct_size != sizeof(*font))
    return 0;
  layout = text_layout_source(layout);
  *font = {sizeof(*font), layout->font->id, layout->font->bytes->data(),
           layout->font->bytes->size(), layout->font->face_index,
           layout->font->variations.data(), layout->font->variations.size()};
  return 1;
}

const char* plainroot_render_text_layout_utf8(
    const plainroot_render_text_layout* layout, uint32_t* length) {
  layout = text_layout_source(layout);
  if (length != nullptr)
    *length = layout != nullptr ? static_cast<uint32_t>(layout->text.size()) : 0;
  return layout != nullptr ? layout->text.c_str() : nullptr;
}

}  // extern "C"

namespace plainroot::render::detail {

plainroot_render_text_layout* create_layout_with_shaping_context(
    const plainroot_render_text_context* context,
    const plainroot_render_text_layout_options_v1* options,
    const char* shaping_context_utf8,
    std::uint32_t shaping_context_utf8_length,
    std::uint32_t shaping_context_item_offset) {
  return create_text_layout_with_context_v1(
      context, options, shaping_context_utf8, shaping_context_utf8_length,
      shaping_context_item_offset);
}

plainroot_render_text_layout* create_layout_with_source_bidi_run(
    const plainroot_render_text_context* context,
    const plainroot_render_text_layout_options_v1* options,
    const char* shaping_context_utf8,
    std::uint32_t shaping_context_utf8_length,
    std::uint32_t shaping_context_item_offset,
    plainroot::render::text_detail::FontFallbackCache& font_fallback) {
  return create_text_layout_with_context_v1(
      context, options, shaping_context_utf8, shaping_context_utf8_length,
      shaping_context_item_offset, false,
      PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO, true, true,
      &font_fallback);
}

bool apply_text_layout_typography(
    plainroot_render_text_layout* layout,
    const plainroot_render_text_layout_options_v2* options) {
  return apply_text_layout_options_v2(layout, options);
}

bool is_valid_shaping_context_internal(const char* utf8,
                                      std::uint32_t length) {
  return valid_shaping_context(utf8, length);
}

plainroot_render_text_layout* create_bidi_context_layout(
    const plainroot_render_text_context* context,
    const plainroot_render_text_layout_options_v2* options,
    const char* bidi_context_utf8, std::uint32_t bidi_context_utf8_length,
    std::uint32_t item_offset, std::uint32_t paragraph_direction) {
  if (context == nullptr || options == nullptr ||
      options->struct_size != sizeof(*options))
    return nullptr;
  try {
    plainroot_render_text_context weighted;
    weighted.fonts.reserve(context->fonts.size());
    for (const auto& font : context->fonts)
      weighted.fonts.push_back(
          plainroot_render_text_font_with_weight(font, options->font_weight));
    auto* layout = create_text_layout_with_context_v1(
        &weighted, &options->base, bidi_context_utf8,
        bidi_context_utf8_length, item_offset, true, paragraph_direction);
    if (layout == nullptr) return nullptr;
    if (!apply_text_layout_options_v2(layout, options)) {
      plainroot_render_text_layout_destroy(layout);
      return nullptr;
    }
    return layout;
  } catch (...) {
    return nullptr;
  }
}

}  // namespace plainroot::render::detail

plainroot_render_text_layout *
plainroot_render_text_layout_create_uniform_bidi_context_internal(
    const std::shared_ptr<const plainroot_render_text_font_data> &font,
    const plainroot_render_text_layout_options_v2 *options,
    const char *context_utf8, uint32_t context_utf8_length,
    uint32_t item_offset, uint32_t paragraph_direction) {
  if (font == nullptr || options == nullptr || context_utf8 == nullptr ||
      context_utf8_length == 0 ||
      context_utf8_length > PLAINROOT_RENDER_TEXT_SHAPING_CONTEXT_MAX_BYTES_V1 ||
      options->struct_size != sizeof(*options) ||
      options->base.struct_size != sizeof(options->base) ||
      options->base.utf8 == nullptr || item_offset > context_utf8_length ||
      options->base.utf8_length > context_utf8_length - item_offset ||
      std::memcmp(context_utf8 + item_offset, options->base.utf8,
                  options->base.utf8_length) != 0 ||
      !valid_shaping_context(context_utf8, context_utf8_length) ||
      paragraph_direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO ||
      paragraph_direction > PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL)
    return nullptr;
  try {
    plainroot_render_text_context single_font_context;
    single_font_context.fonts.push_back(font);
    auto *layout = create_text_layout_with_context_v1(
        &single_font_context, &options->base, context_utf8,
        context_utf8_length, item_offset, true, paragraph_direction);
    if (layout == nullptr)
      return nullptr;
    if (!apply_text_layout_options_v2(layout, options)) {
      plainroot_render_text_layout_destroy(layout);
      return nullptr;
    }
    return layout;
  } catch (...) {
    return nullptr;
  }
}

plainroot_render_text_layout *
plainroot_render_text_layout_create_shaped_context_internal(
    const std::shared_ptr<const plainroot_render_text_font_data> &font,
    const plainroot_render_text_layout_options_v2 *options,
    const char *context_utf8, uint32_t context_utf8_length,
    uint32_t item_offset) {
  if (font == nullptr || options == nullptr ||
      options->struct_size != sizeof(*options) ||
      options->base.struct_size != sizeof(options->base) ||
      context_utf8 == nullptr || context_utf8_length == 0 ||
      context_utf8_length > PLAINROOT_RENDER_TEXT_SHAPING_CONTEXT_MAX_BYTES_V1 ||
      item_offset > context_utf8_length ||
      options->base.utf8_length > context_utf8_length - item_offset ||
      options->base.utf8_length == 0 ||
      !std::isfinite(options->font_weight) || options->font_weight < 1.0F ||
      options->font_weight > 1000.0F ||
      !std::isfinite(options->letter_spacing) ||
      std::abs(options->letter_spacing) > 4096.0F ||
      !std::isfinite(options->line_height) || options->line_height < 0.0F ||
      options->line_height > 16384.0F)
    return nullptr;
  try {
    const auto weighted_font =
        plainroot_render_text_font_with_weight(font, options->font_weight);
    auto *layout = create_shaped_layout(
        weighted_font, &options->base, context_utf8,
        context_utf8_length, item_offset);
    if (layout == nullptr)
      return nullptr;
    if (!apply_text_layout_options_v2(layout, options)) {
      plainroot_render_text_layout_destroy(layout);
      return nullptr;
    }
    return layout;
  } catch (...) {
    return nullptr;
  }
}
