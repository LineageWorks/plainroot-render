#include "text_window_internal.hpp"
#include "text_font_fallback.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace plainroot::render::prototype::detail {

bool next_codepoint(const char *text, std::size_t length, std::size_t *offset,
                    std::uint32_t *value) {
  if (text == nullptr || offset == nullptr || value == nullptr ||
      *offset >= length)
    return false;
  std::size_t cursor = *offset;
  const auto first = static_cast<unsigned char>(text[cursor++]);
  std::uint32_t decoded = first;
  std::size_t extra = 0;
  std::uint32_t minimum = 0;
  if (first >= 0xf0 && first <= 0xf4) {
    decoded &= 0x07;
    extra = 3;
    minimum = 0x10000;
  } else if (first >= 0xe0 && first <= 0xef) {
    decoded &= 0x0f;
    extra = 2;
    minimum = 0x800;
  } else if (first >= 0xc2 && first <= 0xdf) {
    decoded &= 0x1f;
    extra = 1;
    minimum = 0x80;
  } else if (first > 0x7f) {
    return false;
  }
  if (extra > length - cursor) return false;
  for (std::size_t index = 0; index < extra; ++index) {
    const auto next = static_cast<unsigned char>(text[cursor++]);
    if ((next & 0xc0) != 0x80) return false;
    decoded = (decoded << 6) | (next & 0x3f);
  }
  if (decoded < minimum || decoded > 0x10ffff ||
      (decoded >= 0xd800 && decoded <= 0xdfff) || decoded < 0x20 ||
      (decoded >= 0x7f && decoded <= 0x9f) || decoded == 0x2028 ||
      decoded == 0x2029)
    return false;
  *offset = cursor;
  *value = decoded;
  return true;
}

bool count_utf8_codepoints(const char *text, std::size_t length,
                           std::size_t *codepoint_count,
                           std::size_t *utf16_unit_count) {
  if (text == nullptr || codepoint_count == nullptr) return false;
  *codepoint_count = 0;
  if (utf16_unit_count != nullptr) *utf16_unit_count = 0;
  try {
    for (std::size_t offset = 0; offset < length;) {
      std::uint32_t value = 0;
      if (!next_codepoint(text, length, &offset, &value)) return false;
      ++*codepoint_count;
      if (utf16_unit_count != nullptr) {
        const std::size_t units = value > 0xffff ? 2 : 1;
        if (*utf16_unit_count >
            std::numeric_limits<std::size_t>::max() - units)
          return false;
        *utf16_unit_count += units;
      }
    }
    return length != 0 && *codepoint_count != 0;
  } catch (...) {
    *codepoint_count = 0;
    return false;
  }
}

bool decode_utf8(const char *text, std::size_t length,
                 std::size_t codepoint_count,
                 std::vector<Codepoint> *codepoints,
                 std::vector<FriBidiChar> *logical) {
  if (text == nullptr || codepoints == nullptr || logical == nullptr ||
      codepoint_count == 0 || length > UINT32_MAX)
    return false;
  try {
    codepoints->reserve(codepoint_count);
    logical->reserve(codepoint_count);
    for (std::size_t offset = 0; offset < length;) {
      const std::size_t start = offset;
      std::uint32_t value = 0;
      if (!next_codepoint(text, length, &offset, &value)) return false;
      codepoints->push_back({static_cast<std::uint32_t>(start)});
      logical->push_back(static_cast<FriBidiChar>(value));
    }
    return codepoints->size() == codepoint_count &&
           logical->size() == codepoint_count;
  } catch (...) {
    return false;
  }
}

static std::uint32_t script_tag_for(hb_script_t script) {
  if (script == HB_SCRIPT_COMMON || script == HB_SCRIPT_INHERITED ||
      script == HB_SCRIPT_UNKNOWN)
    return 0;
  return hb_script_to_iso15924_tag(script);
}

template <typename VisualIndex>
static bool append_script_runs_impl(
    const plainroot_render_text_context *context,
    const std::vector<std::uint32_t> &graphemes,
    const std::vector<Codepoint> &codepoints,
    const std::vector<FriBidiChar> &logical,
    const std::vector<VisualIndex> &logical_to_visual,
    const std::vector<FriBidiLevel> &levels, std::size_t source_byte_length,
    std::uint32_t fallback_script, std::vector<Run> *runs,
    std::vector<std::uint32_t> *script_scratch,
    std::size_t maximum_run_bytes, std::size_t *required_run_bytes) {
  if (runs == nullptr || required_run_bytes == nullptr ||
      codepoints.size() != logical.size() ||
      codepoints.size() != logical_to_visual.size() ||
      (codepoints.empty() ||
       codepoints.back().byte_start >= source_byte_length) ||
      codepoints.size() != levels.size() || script_scratch == nullptr)
    return false;

  try {
    const auto is_boundary = [&](std::size_t index) {
      return std::binary_search(graphemes.begin(), graphemes.end(),
                                codepoints[index].byte_start);
    };
    script_scratch->reserve(codepoints.size());
    script_scratch->resize(codepoints.size());
    for (std::size_t first = 0; first < codepoints.size();) {
      const bool rtl = FRIBIDI_LEVEL_IS_RTL(levels[first]);
      std::size_t end = first + 1;
      while (end < codepoints.size() &&
             FRIBIDI_LEVEL_IS_RTL(levels[end]) == rtl)
        ++end;

      std::fill(script_scratch->begin() + static_cast<std::ptrdiff_t>(first),
                script_scratch->begin() + static_cast<std::ptrdiff_t>(end), 0);
      std::uint32_t last_strong = 0;
      for (std::size_t index = first; index < end; ++index) {
        const auto script = hb_unicode_script(hb_unicode_funcs_get_default(),
                                              logical[index]);
        const auto tag = script_tag_for(script);
        if (tag == 0)
          continue;
        (*script_scratch)[index] = tag;
        last_strong = tag;
      }
      for (std::size_t index = first; index < end; ++index) {
        if (index > first && context->fonts.size() > 1 &&
            (*script_scratch)[index] != (*script_scratch)[index - 1] &&
            !is_boundary(index)) {
          (*script_scratch)[index] = (*script_scratch)[index - 1];
        }
        if ((*script_scratch)[index] != 0)
          continue;
        std::uint32_t inherited = last_strong;
        for (std::size_t previous = index; previous > first; --previous) {
          if ((*script_scratch)[previous - 1] != 0) {
            inherited = (*script_scratch)[previous - 1];
            break;
          }
        }
        if (inherited == 0)
          inherited = fallback_script;
        (*script_scratch)[index] = inherited;
      }
      first = end;
    }

    text_detail::FontFallbackCache fallback(context);
    const auto visit_runs = [&](auto emit) {
      for (std::size_t first = 0; first < codepoints.size();) {
        const bool rtl = FRIBIDI_LEVEL_IS_RTL(levels[first]);
        const auto script = (*script_scratch)[first];
        std::size_t end = first + 1;
        while (end < codepoints.size() &&
               FRIBIDI_LEVEL_IS_RTL(levels[end]) == rtl &&
               (*script_scratch)[end] == script)
          ++end;
        fallback.for_each_run(logical, first, end, is_boundary, [&](std::size_t start, std::size_t stop, std::size_t face) {
          emit(start, stop, rtl, script, face);
        });
        first = end;
      }
    };
    std::size_t run_count = 0;
    visit_runs([&](std::size_t, std::size_t, bool, std::uint32_t, std::size_t) {
      ++run_count;
    });
    if (run_count > std::numeric_limits<std::size_t>::max() / sizeof(Run))
      return false;
    *required_run_bytes = run_count * sizeof(Run);
    if (*required_run_bytes > maximum_run_bytes) return false;
    runs->reserve(run_count);

    bool valid = true;
    visit_runs([&](std::size_t first, std::size_t end, bool rtl,
                   std::uint32_t script, std::size_t face) {
      VisualIndex visual_first = logical_to_visual[first];
      for (std::size_t index = first + 1; index < end; ++index)
        visual_first = std::min(visual_first, logical_to_visual[index]);
      const std::size_t byte_start = codepoints[first].byte_start;
      const std::size_t byte_end = end < codepoints.size()
          ? codepoints[end].byte_start
          : source_byte_length;
      if (first > UINT32_MAX || end > UINT32_MAX ||
          byte_start > UINT32_MAX || byte_end > UINT32_MAX ||
          visual_first < 0 ||
          static_cast<std::uint64_t>(visual_first) > UINT32_MAX || face > UINT32_MAX) {
        valid = false;
        return;
      }
      runs->push_back({static_cast<std::uint32_t>(first),
                       static_cast<std::uint32_t>(end),
                       static_cast<std::uint32_t>(byte_start),
                       static_cast<std::uint32_t>(byte_end),
                       static_cast<std::uint32_t>(visual_first),
                       rtl ? PLAINROOT_RENDER_TEXT_RTL : PLAINROOT_RENDER_TEXT_LTR,
                       script, static_cast<std::uint32_t>(face)});
    });
    if (!valid) return false;
    const auto unset = std::numeric_limits<std::uint32_t>::max();
    std::fill(script_scratch->begin(), script_scratch->end(), unset);
    for (std::size_t index = 0; index < runs->size(); ++index) {
      const auto visual = (*runs)[index].visual_first;
      if (visual >= script_scratch->size() ||
          (*script_scratch)[visual] != unset)
        return false;
      (*script_scratch)[visual] = static_cast<std::uint32_t>(index);
    }

    std::size_t ordered_count = 0;
    for (std::size_t visual = 0; visual < script_scratch->size(); ++visual) {
      const auto run_index = (*script_scratch)[visual];
      if (run_index == unset) continue;
      (*script_scratch)[ordered_count++] = run_index;
    }
    if (ordered_count != runs->size()) return false;

    for (std::size_t first = 0; first < runs->size(); ++first) {
      if ((*script_scratch)[first] == unset) continue;
      const std::uint32_t start = static_cast<std::uint32_t>(first);
      std::uint32_t current = start;
      Run saved = (*runs)[first];
      for (;;) {
        const std::uint32_t source = (*script_scratch)[current];
        (*script_scratch)[current] = unset;
        if (source == start) {
          (*runs)[current] = saved;
          break;
        }
        if (source >= runs->size()) return false;
        (*runs)[current] = (*runs)[source];
        current = source;
      }
    }
  } catch (...) {
    return false;
  }
  return true;
}

bool append_script_runs(const plainroot_render_text_context *context,
                        const std::vector<std::uint32_t> &graphemes,
                        const std::vector<Codepoint> &codepoints,
                        const std::vector<FriBidiChar> &logical,
                        const std::vector<FriBidiStrIndex> &logical_to_visual,
                        const std::vector<FriBidiLevel> &levels,
                        std::size_t source_byte_length,
                        std::uint32_t fallback_script, std::vector<Run> *runs,
                        std::vector<std::uint32_t> *script_scratch,
                        std::size_t maximum_run_bytes,
                        std::size_t *required_run_bytes) {
  return append_script_runs_impl(
      context, graphemes, codepoints, logical, logical_to_visual, levels, source_byte_length,
      fallback_script, runs, script_scratch, maximum_run_bytes,
      required_run_bytes);
}

}  // namespace plainroot::render::prototype::detail
