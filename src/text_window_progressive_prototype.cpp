#include "text_internal.hpp"
#include "text_window_progressive_internal.hpp"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

namespace plainroot::render::prototype {

using Clock = std::chrono::steady_clock;
using detail::add_bytes;
using detail::Codepoint;
using detail::grapheme_boundaries;
using detail::Run;
using detail::vector_capacity_bytes;

namespace {

bool add_array_bytes(std::size_t count, std::size_t element_size,
                     std::size_t *total) {
  return total != nullptr &&
         (element_size == 0 ||
          count <= std::numeric_limits<std::size_t>::max() / element_size) &&
         add_bytes(count * element_size, total);
}

bool paragraph_analysis_scratch_upper_bound(std::size_t source_bytes,
                                            std::size_t *bytes) {
  if (bytes == nullptr ||
      source_bytes == std::numeric_limits<std::size_t>::max())
    return false;
  *bytes = 0;
  const std::size_t count = source_bytes;
  const std::size_t arrays[] = {
      sizeof(Codepoint), sizeof(FriBidiChar), sizeof(std::uint32_t),
      sizeof(FriBidiCharType), sizeof(FriBidiBracketType),
      sizeof(FriBidiStrIndex), sizeof(FriBidiStrIndex), sizeof(FriBidiLevel),
      sizeof(Run), sizeof(std::uint32_t),
  };
  for (const auto element_size : arrays)
    if (!add_array_bytes(count, element_size, bytes))
      return false;
  return add_array_bytes(count + 1, sizeof(std::uint32_t), bytes);
}

bool reserve_analysis_storage(
    std::size_t source_bytes, std::vector<Codepoint> *codepoints,
    std::vector<FriBidiChar> *logical, std::vector<std::uint32_t> *graphemes,
    std::vector<FriBidiCharType> *bidi_types,
    std::vector<FriBidiBracketType> *bracket_types,
    std::vector<FriBidiStrIndex> *logical_to_visual,
    std::vector<FriBidiStrIndex> *visual_to_logical,
    std::vector<FriBidiLevel> *levels, std::vector<Run> *runs,
    std::vector<std::uint32_t> *script_scratch, std::size_t *capacity_bytes) {
  if (source_bytes == std::numeric_limits<std::size_t>::max() ||
      codepoints == nullptr || logical == nullptr || graphemes == nullptr ||
      bidi_types == nullptr || bracket_types == nullptr ||
      logical_to_visual == nullptr || visual_to_logical == nullptr ||
      levels == nullptr || runs == nullptr || script_scratch == nullptr ||
      capacity_bytes == nullptr)
    return false;
  try {
    codepoints->reserve(source_bytes);
    logical->reserve(source_bytes);
    graphemes->reserve(source_bytes + 1);
    bidi_types->reserve(source_bytes);
    bracket_types->reserve(source_bytes);
    logical_to_visual->reserve(source_bytes);
    visual_to_logical->reserve(source_bytes);
    levels->reserve(source_bytes);
    runs->reserve(source_bytes);
    script_scratch->reserve(source_bytes);
  } catch (...) {
    return false;
  }

  *capacity_bytes = 0;
  const std::size_t capacities[] = {
      vector_capacity_bytes(*codepoints),
      vector_capacity_bytes(*logical),
      vector_capacity_bytes(*graphemes),
      vector_capacity_bytes(*bidi_types),
      vector_capacity_bytes(*bracket_types),
      vector_capacity_bytes(*logical_to_visual),
      vector_capacity_bytes(*visual_to_logical),
      vector_capacity_bytes(*levels),
      vector_capacity_bytes(*runs),
      vector_capacity_bytes(*script_scratch),
  };
  for (const auto capacity : capacities)
    if (!add_bytes(capacity, capacity_bytes))
      return false;
  return true;
}

bool resolve_bidi(const std::vector<FriBidiChar> &logical,
                  FriBidiParType *base_direction,
                  std::vector<FriBidiCharType> *bidi_types,
                  std::vector<FriBidiBracketType> *bracket_types,
                  std::vector<FriBidiStrIndex> *logical_to_visual,
                  std::vector<FriBidiStrIndex> *visual_to_logical,
                  std::vector<FriBidiLevel> *levels) {
  if (logical.empty() || logical.size() > static_cast<std::size_t>(INT_MAX) ||
      base_direction == nullptr || bidi_types == nullptr ||
      bracket_types == nullptr || logical_to_visual == nullptr ||
      visual_to_logical == nullptr || levels == nullptr)
    return false;

  const auto length = static_cast<FriBidiStrIndex>(logical.size());
  bidi_types->resize(logical.size());
  bracket_types->resize(logical.size());
  logical_to_visual->resize(logical.size());
  visual_to_logical->resize(logical.size());
  levels->resize(logical.size());

  fribidi_get_bidi_types(logical.data(), length, bidi_types->data());
  fribidi_get_bracket_types(logical.data(), length, bidi_types->data(),
                            bracket_types->data());
  if (fribidi_get_par_embedding_levels_ex(
          bidi_types->data(), bracket_types->data(), length, base_direction,
          levels->data()) == 0)
    return false;

  for (FriBidiStrIndex index = 0; index < length; ++index)
    (*visual_to_logical)[static_cast<std::size_t>(index)] = index;
  constexpr FriBidiFlags flags =
      static_cast<FriBidiFlags>(FRIBIDI_FLAGS_DEFAULT | FRIBIDI_FLAGS_ARABIC);
  if (fribidi_reorder_line(flags, bidi_types->data(), length, 0,
                           *base_direction, levels->data(), nullptr,
                           visual_to_logical->data()) == 0)
    return false;

  std::fill(logical_to_visual->begin(), logical_to_visual->end(), -1);
  for (FriBidiStrIndex visual = 0; visual < length; ++visual) {
    const FriBidiStrIndex logical_index =
        (*visual_to_logical)[static_cast<std::size_t>(visual)];
    if (logical_index < 0 || logical_index >= length)
      return false;
    (*logical_to_visual)[static_cast<std::size_t>(logical_index)] = visual;
  }
  return true;
}

}  // namespace

ProgressiveWindowResult shape_progressive_visual_window(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::uint64_t document_byte_base, std::size_t anchor_byte_offset,
    std::uint32_t anchor_affinity, float extent_before, float extent_after,
    std::size_t output_budget_bytes, std::size_t paragraph_scratch_budget_bytes,
    std::size_t shaping_work_budget_bytes) {
  ProgressiveWindowResult progressive;
  auto &result = progressive.window;
  result.anchor_document_byte_offset = anchor_byte_offset;
  result.anchor_affinity = anchor_affinity;
  try {
    if (context == nullptr || context->fonts.empty() || options == nullptr ||
        options->struct_size != sizeof(*options) || options->utf8 == nullptr ||
        options->utf8_length == 0 || options->utf8_length > INT_MAX ||
        output_budget_bytes == 0 || paragraph_scratch_budget_bytes == 0 ||
        shaping_work_budget_bytes == 0 ||
        (anchor_affinity != PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING &&
         anchor_affinity != PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING) ||
        !std::isfinite(extent_before) || !std::isfinite(extent_after) ||
        extent_before < 0.0F || extent_after < 0.0F ||
        (options->direction != PLAINROOT_RENDER_TEXT_LTR &&
         options->direction != PLAINROOT_RENDER_TEXT_RTL) ||
        !std::isfinite(options->font_size) || options->font_size <= 0.0F ||
        options->font_size > 4096.0F ||
        document_byte_base >
            std::numeric_limits<std::uint64_t>::max() - options->utf8_length ||
        anchor_byte_offset < document_byte_base ||
        anchor_byte_offset > document_byte_base + options->utf8_length)
      return progressive;

    std::size_t scratch_upper_bound = 0;
    if (!paragraph_analysis_scratch_upper_bound(options->utf8_length,
                                                &scratch_upper_bound) ||
        scratch_upper_bound > paragraph_scratch_budget_bytes) {
      result.status = Status::resource_limit;
      result.paragraph_scratch_bytes_estimate = scratch_upper_bound;
      return progressive;
    }

    std::vector<Codepoint> codepoints;
    std::vector<FriBidiChar> logical;
    std::vector<std::uint32_t> graphemes;
    std::vector<FriBidiCharType> bidi_types;
    std::vector<FriBidiBracketType> bracket_types;
    std::vector<FriBidiStrIndex> logical_to_visual;
    std::vector<FriBidiStrIndex> visual_to_logical;
    std::vector<FriBidiLevel> levels;
    std::vector<Run> runs;
    std::vector<std::uint32_t> script_scratch;
    std::size_t base_scratch = 0;
    if (!reserve_analysis_storage(options->utf8_length, &codepoints, &logical,
                                  &graphemes, &bidi_types, &bracket_types,
                                  &logical_to_visual, &visual_to_logical,
                                  &levels, &runs, &script_scratch,
                                  &base_scratch) ||
        base_scratch > paragraph_scratch_budget_bytes) {
      result.status = Status::resource_limit;
      result.paragraph_scratch_bytes_estimate = base_scratch;
      return progressive;
    }

    const auto decode_started = Clock::now();
    if (!detail::decode_utf8(options->utf8, options->utf8_length, &codepoints,
                             &logical)) {
      result.status = Status::bidi_analysis_failed;
      return progressive;
    }
    progressive.source_bytes_scanned = options->utf8_length;
    if (!grapheme_boundaries(
            std::string_view(options->utf8, options->utf8_length),
            &graphemes)) {
      result.status = Status::bidi_analysis_failed;
      return progressive;
    }
    result.paragraph_decode_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - decode_started)
            .count();

    const std::size_t anchor_local =
        static_cast<std::size_t>(anchor_byte_offset - document_byte_base);
    const auto anchor_boundary =
        std::lower_bound(graphemes.begin(), graphemes.end(), anchor_local);
    if (anchor_boundary == graphemes.end() || *anchor_boundary != anchor_local)
      return progressive;
    const auto bidi_started = Clock::now();
    FriBidiParType base_direction =
        options->direction == PLAINROOT_RENDER_TEXT_RTL ? FRIBIDI_PAR_RTL
                                                        : FRIBIDI_PAR_LTR;
    if (!resolve_bidi(logical, &base_direction, &bidi_types, &bracket_types,
                      &logical_to_visual, &visual_to_logical, &levels)) {
      result.status = Status::bidi_analysis_failed;
      return progressive;
    }
    if (!detail::append_script_runs(codepoints, logical_to_visual, levels,
                                    options->script_tag, &runs,
                                    &script_scratch)) {
      result.status = Status::bidi_analysis_failed;
      return progressive;
    }
    if (!detail::assign_fallback_fonts(context, logical, &runs)) {
      result.status = Status::shaping_failed;
      return progressive;
    }
    result.bidi_itemization_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - bidi_started)
            .count();
    base_scratch = 0;
    const std::size_t capacities[] = {
        vector_capacity_bytes(codepoints),
        vector_capacity_bytes(logical),
        vector_capacity_bytes(graphemes),
        vector_capacity_bytes(bidi_types),
        vector_capacity_bytes(bracket_types),
        vector_capacity_bytes(logical_to_visual),
        vector_capacity_bytes(visual_to_logical),
        vector_capacity_bytes(levels),
        vector_capacity_bytes(runs),
        vector_capacity_bytes(script_scratch),
    };
    bool capacity_overflow = false;
    for (const auto capacity : capacities)
      capacity_overflow |= !add_bytes(capacity, &base_scratch);
    if (capacity_overflow || base_scratch > paragraph_scratch_budget_bytes) {
      result.status = Status::resource_limit;
      return progressive;
    }
    const auto progressive_started = Clock::now();
    auto shaped = shape_progressive_visual_runs(
        context, options, document_byte_base, anchor_local, anchor_affinity,
        extent_before, extent_after, runs, graphemes, output_budget_bytes,
        paragraph_scratch_budget_bytes, shaping_work_budget_bytes,
        base_scratch);
    shaped.source_bytes_scanned = progressive.source_bytes_scanned;
    shaped.window.paragraph_decode_ms = result.paragraph_decode_ms;
    shaped.window.bidi_itemization_ms = result.bidi_itemization_ms;
    shaped.progressive_window_ms = std::chrono::duration<double, std::milli>(
                                       Clock::now() - progressive_started)
                                       .count();
    return shaped;
  } catch (...) {
    result.status = Status::resource_limit;
    result.fragments.clear();
    result.carets.clear();
    return progressive;
  }
}

} // namespace plainroot::render::prototype
