#include <plainroot/render/text_bidi_source_prototype.h>

#include "text_internal.hpp"
#include "text_font_fallback.hpp"
#include "text_layout_internal.hpp"

#include <unicode/ubrk.h>
#include <unicode/utext.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using ProfileClock = std::chrono::steady_clock;

bool bidi_source_profile_enabled() noexcept {
  const char* value = std::getenv("PLAINROOT_PROFILE_RENDER");
  return value != nullptr && value[0] != '\0' && value[0] != '0';
}

double profile_elapsed_ms(ProfileClock::time_point start,
                          ProfileClock::time_point end) noexcept {
  return std::chrono::duration<double, std::milli>(end - start).count();
}

struct UTextCloser final {
  void operator()(UText* text) const noexcept {
    if (text != nullptr) utext_close(text);
  }
};

bool grapheme_boundaries(std::string_view utf8,
                         std::vector<std::uint32_t>* boundaries) {
  if (boundaries == nullptr || utf8.size() > static_cast<std::size_t>(INT32_MAX))
    return false;
  boundaries->clear();

  UErrorCode status = U_ZERO_ERROR;
  std::unique_ptr<UBreakIterator, decltype(&ubrk_close)> iterator(
      ubrk_open(UBRK_CHARACTER, "root", nullptr, 0, &status), ubrk_close);
  if (U_FAILURE(status) || iterator == nullptr) return false;

  UText initial = UTEXT_INITIALIZER;
  std::unique_ptr<UText, UTextCloser> text(utext_openUTF8(
      &initial, utf8.data(), static_cast<std::int64_t>(utf8.size()), &status));
  if (U_FAILURE(status) || text == nullptr) return false;
  ubrk_setUText(iterator.get(), text.get(), &status);
  if (U_FAILURE(status)) return false;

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

bool checked_add(std::size_t left, std::size_t right,
                 std::size_t* output) noexcept {
  if (output == nullptr || right > std::numeric_limits<std::size_t>::max() - left)
    return false;
  *output = left + right;
  return true;
}

bool checked_multiply(std::size_t left, std::size_t right,
                      std::size_t* output) noexcept {
  if (output == nullptr || (right != 0 &&
      left > std::numeric_limits<std::size_t>::max() / right))
    return false;
  *output = left * right;
  return true;
}

bool retained_bytes(const plainroot_render_text_layout& layout,
                    std::size_t* output) noexcept {
  if (output == nullptr) return false;
  std::size_t total = layout.text.capacity();
  const auto add_vector = [&total](std::size_t capacity,
                                   std::size_t item_size) {
    std::size_t bytes = 0;
    return checked_multiply(capacity, item_size, &bytes) &&
           checked_add(total, bytes, &total);
  };
  if (!add_vector(layout.glyphs.capacity(),
                  sizeof(plainroot_render_text_glyph_v1)) ||
      !add_vector(layout.glyph_font_indices.capacity(), sizeof(std::size_t)) ||
      !add_vector(layout.glyph_directions.capacity(), sizeof(std::uint32_t)) ||
      !add_vector(layout.fonts.capacity(),
                  sizeof(std::shared_ptr<const plainroot_render_text_font_data>)) ||
      !add_vector(layout.caret_stops.capacity(),
                  sizeof(plainroot_render_text_caret_stop_data)))
    return false;
  *output = total;
  return true;
}

}  // namespace

extern "C" {

plainroot_render_text_layout*
plainroot_render_text_layout_create_bidi_source_window_v1(
    const plainroot_render_text_context* context,
    const plainroot_render_text_bidi_source_layout_options_v1* options) {
  const bool profile = bidi_source_profile_enabled();
  const auto profile_started = ProfileClock::now();
  try {
    if (context == nullptr || context->fonts.empty() || options == nullptr ||
        options->struct_size != sizeof(*options) ||
        options->base.struct_size != sizeof(options->base) ||
        options->base.base.struct_size != sizeof(options->base.base) ||
        options->base.base.utf8 == nullptr ||
        options->base.base.utf8_length == 0 ||
        options->base.base.utf8_length >
            PLAINROOT_RENDER_TEXT_BIDI_SOURCE_WINDOW_MAX_BYTES_V1 ||
        options->base.base.script_tag != 0 || options->visual_runs == nullptr ||
        options->visual_run_count == 0 ||
        options->visual_run_count > options->base.base.utf8_length ||
        options->output_budget_bytes == 0 ||
        options->output_budget_bytes >
            PLAINROOT_RENDER_TEXT_BIDI_SOURCE_LAYOUT_MAX_OUTPUT_BYTES_V1 ||
        options->source_window_byte_offset >
            std::numeric_limits<std::uint64_t>::max() -
                options->base.base.utf8_length ||
        !std::isfinite(options->base.font_weight) ||
        options->base.font_weight < 1.0F || options->base.font_weight > 1000.0F ||
        !std::isfinite(options->base.letter_spacing) ||
        std::abs(options->base.letter_spacing) > 4096.0F ||
        !std::isfinite(options->base.line_height) ||
        options->base.line_height < 0.0F || options->base.line_height > 16384.0F)
      return nullptr;

    const auto context_validated_at = ProfileClock::now();

    const char* utf8 = options->base.base.utf8;
    const std::size_t utf8_length = options->base.base.utf8_length;
    const std::uint64_t window_start = options->source_window_byte_offset;
    const std::uint64_t window_end = window_start + utf8_length;
    const bool has_shaping_context = options->shaping_context_utf8 != nullptr;
    if ((!has_shaping_context &&
         (options->shaping_context_utf8_length != 0 ||
          options->shaping_context_item_offset != 0)) ||
        (has_shaping_context &&
         (options->shaping_context_utf8_length == 0 ||
          options->shaping_context_item_offset >
              options->shaping_context_utf8_length ||
          utf8_length > options->shaping_context_utf8_length -
                            options->shaping_context_item_offset ||
          !plainroot::render::detail::is_valid_shaping_context_internal(
              options->shaping_context_utf8,
              options->shaping_context_utf8_length) ||
          std::memcmp(options->shaping_context_utf8 +
                          options->shaping_context_item_offset,
                      utf8, utf8_length) != 0)))
      return nullptr;

    std::vector<std::pair<std::size_t, std::size_t>> logical_ranges;
    logical_ranges.reserve(options->visual_run_count);
    for (std::size_t index = 0; index < options->visual_run_count; ++index) {
      const auto& run = options->visual_runs[index];
      if (run.struct_size != sizeof(run) || run.resolved_level > 125 ||
          (run.direction != PLAINROOT_RENDER_TEXT_LTR &&
           run.direction != PLAINROOT_RENDER_TEXT_RTL) ||
          ((run.resolved_level & 1U) != 0) !=
              (run.direction == PLAINROOT_RENDER_TEXT_RTL) ||
          run.byte_start < window_start || run.byte_end > window_end ||
          run.byte_start >= run.byte_end)
        return nullptr;
      logical_ranges.emplace_back(
          static_cast<std::size_t>(run.byte_start - window_start),
          static_cast<std::size_t>(run.byte_end - window_start));
    }
    std::sort(logical_ranges.begin(), logical_ranges.end());
    std::size_t expected_start = 0;
    for (const auto& range : logical_ranges) {
      if (range.first != expected_start || range.second <= range.first ||
          range.second > utf8_length)
        return nullptr;
      expected_start = range.second;
    }
    if (expected_start != utf8_length) return nullptr;

    const auto runs_validated_at = ProfileClock::now();

    std::vector<std::uint32_t> graphemes;
    if (!grapheme_boundaries(std::string_view(utf8, utf8_length), &graphemes))
      return nullptr;
    for (const auto& range : logical_ranges) {
      if (!std::binary_search(graphemes.begin(), graphemes.end(),
                              static_cast<std::uint32_t>(range.first)) ||
          !std::binary_search(graphemes.begin(), graphemes.end(),
                              static_cast<std::uint32_t>(range.second)))
        return nullptr;
    }

    const auto graphemes_validated_at = ProfileClock::now();

    plainroot_render_text_context weighted;
    weighted.fonts.reserve(context->fonts.size());
    for (const auto& font : context->fonts)
      weighted.fonts.push_back(plainroot_render_text_font_with_weight(
          font, options->base.font_weight));
    plainroot::render::text_detail::FontFallbackCache font_fallback(&weighted);

    auto layout = std::make_unique<plainroot_render_text_layout>();
    layout->font = weighted.fonts.front();
    layout->fonts = weighted.fonts;
    layout->text.assign(utf8, utf8_length);
    layout->metrics.struct_size = sizeof(layout->metrics);
    layout->metrics.font_size = options->base.base.font_size;

    const auto layout_initialized_at = ProfileClock::now();

    float visual_x = 0.0F;
    float ascent = 0.0F;
    float descent = 0.0F;
    float line_gap = 0.0F;
    float ink_left = 0.0F;
    float ink_top = 0.0F;
    float ink_right = 0.0F;
    float ink_bottom = 0.0F;
    bool have_ink = false;
    double run_shape_ms = 0.0;
    double run_assembly_ms = 0.0;
    std::size_t shaped_run_count = 0;
    for (const auto& run : std::span(
             options->visual_runs, options->visual_run_count)) {
      const std::size_t local_start =
          static_cast<std::size_t>(run.byte_start - window_start);
      const std::size_t local_end =
          static_cast<std::size_t>(run.byte_end - window_start);
      auto run_options = options->base.base;
      run_options.utf8 = utf8 + local_start;
      run_options.utf8_length = static_cast<std::uint32_t>(local_end - local_start);
      run_options.direction = run.direction;
      run_options.script_tag = 0;
      const std::uint32_t shaping_item_offset = has_shaping_context
          ? options->shaping_context_item_offset +
                static_cast<std::uint32_t>(local_start)
          : 0;
      const auto run_shape_started =
          profile ? ProfileClock::now() : ProfileClock::time_point{};
      std::unique_ptr<plainroot_render_text_layout,
                      decltype(&plainroot_render_text_layout_destroy)> shaped(
          plainroot::render::detail::create_layout_with_source_bidi_run(
              &weighted, &run_options,
              options->shaping_context_utf8,
              options->shaping_context_utf8_length,
              shaping_item_offset, font_fallback),
          plainroot_render_text_layout_destroy);
      if (profile) {
        run_shape_ms +=
            profile_elapsed_ms(run_shape_started, ProfileClock::now());
        ++shaped_run_count;
      }
      if (shaped == nullptr) return nullptr;

      const auto run_assembly_started =
          profile ? ProfileClock::now() : ProfileClock::time_point{};
      for (std::size_t glyph_index = 0;
           glyph_index < shaped->glyphs.size(); ++glyph_index) {
        auto glyph = shaped->glyphs[glyph_index];
        if (glyph.cluster > local_end - local_start ||
            glyph.cluster > std::numeric_limits<std::uint32_t>::max() -
                                local_start)
          return nullptr;
        glyph.cluster += static_cast<std::uint32_t>(local_start);
        glyph.x += visual_x;
        layout->glyphs.push_back(glyph);
        layout->glyph_font_indices.push_back(
            shaped->glyph_font_indices[glyph_index]);
        layout->glyph_directions.push_back(
            shaped->glyph_directions[glyph_index]);
      }

      if (shaped->metrics.ink_width > 0.0F &&
          shaped->metrics.ink_height > 0.0F) {
        const float left = visual_x + shaped->metrics.ink_x;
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
      visual_x += shaped->metrics.advance_x;

      std::size_t bytes = 0;
      if (!retained_bytes(*layout, &bytes) ||
          bytes > options->output_budget_bytes)
        return nullptr;
      if (profile)
        run_assembly_ms +=
            profile_elapsed_ms(run_assembly_started, ProfileClock::now());
    }

    layout->metrics.advance_x = visual_x;
    layout->metrics.ascent = ascent;
    layout->metrics.descent = descent;
    layout->metrics.line_gap = line_gap;
    layout->metrics.ink_x = have_ink ? ink_left : 0.0F;
    layout->metrics.ink_y = have_ink ? ink_top : 0.0F;
    layout->metrics.ink_width = have_ink ? ink_right - ink_left : 0.0F;
    layout->metrics.ink_height = have_ink ? ink_bottom - ink_top : 0.0F;

    if (!plainroot::render::detail::apply_text_layout_typography(
            layout.get(), &options->base))
      return nullptr;
    std::size_t bytes = 0;
    if (!retained_bytes(*layout, &bytes) ||
        bytes > options->output_budget_bytes)
      return nullptr;
    if (profile && utf8_length >= 1024) {
      const auto profile_finished = ProfileClock::now();
      std::fprintf(
          stderr,
          "plainroot-render-ui-profile op=bidi-source-window bytes=%zu "
          "runs=%zu shaped_runs=%zu context_validation_ms=%.3f "
          "run_validation_ms=%.3f grapheme_validation_ms=%.3f "
          "layout_setup_ms=%.3f run_shape_ms=%.3f run_assembly_ms=%.3f "
          "tail_ms=%.3f total_ms=%.3f glyphs=%zu\n",
          utf8_length, options->visual_run_count, shaped_run_count,
          profile_elapsed_ms(profile_started, context_validated_at),
          profile_elapsed_ms(context_validated_at, runs_validated_at),
          profile_elapsed_ms(runs_validated_at, graphemes_validated_at),
          profile_elapsed_ms(graphemes_validated_at, layout_initialized_at),
          run_shape_ms, run_assembly_ms,
          profile_elapsed_ms(layout_initialized_at, profile_finished) -
              run_shape_ms - run_assembly_ms,
          profile_elapsed_ms(profile_started, profile_finished),
          layout->glyphs.size());
    }
    return layout.release();
  } catch (...) {
    return nullptr;
  }
}

plainroot_render_text_layout*
plainroot_render_text_layout_create_bidi_source_window_v2(
    const plainroot_render_text_context* context,
    const plainroot_render_text_bidi_source_layout_options_v2* options) {
  if (options == nullptr || options->struct_size != sizeof(*options) ||
      options->base.struct_size != sizeof(options->base) ||
      options->has_preceding_level > 1 || options->has_following_level > 1 ||
      (options->has_preceding_level == 0 &&
       options->preceding_resolved_level != 0) ||
      (options->has_following_level == 0 &&
       options->following_resolved_level != 0) ||
      (options->has_preceding_level != 0 &&
       options->preceding_resolved_level > 125) ||
      (options->has_following_level != 0 &&
       options->following_resolved_level > 125))
    return nullptr;

  auto* layout = plainroot_render_text_layout_create_bidi_source_window_v1(
      context, &options->base);
  if (layout == nullptr) return nullptr;

  const auto first_logical_run = std::min_element(
      options->base.visual_runs,
      options->base.visual_runs + options->base.visual_run_count,
      [](const auto& left, const auto& right) {
        return left.byte_start < right.byte_start;
      });
  const auto last_logical_run = std::max_element(
      options->base.visual_runs,
      options->base.visual_runs + options->base.visual_run_count,
      [](const auto& left, const auto& right) {
        return left.byte_end < right.byte_end;
      });
  layout->has_preceding_bidi_boundary =
      options->has_preceding_level != 0 &&
      ((options->preceding_resolved_level ^
        first_logical_run->resolved_level) &
       1U) != 0;
  layout->has_following_bidi_boundary =
      options->has_following_level != 0 &&
      ((options->following_resolved_level ^
        last_logical_run->resolved_level) &
       1U) != 0;
  return layout;
}

}  // extern "C"
