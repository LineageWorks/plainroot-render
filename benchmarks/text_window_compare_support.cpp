#include "text_window_compare_internal.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <limits>
#include <system_error>
#include <utility>

namespace plainroot::render::prototype::benchmark {
namespace {

constexpr Scenario kScenarios[] = {
    {"latin", "The quick brown fox jumps over the lazy dog. ",
     PLAINROOT_RENDER_TEXT_LTR, "en"},
    {"latin-ligature", "office ffi ", PLAINROOT_RENDER_TEXT_LTR, "en"},
    {"arabic-dense", "\xd8\xb4\xd9\x8e\xd9\x91", PLAINROOT_RENDER_TEXT_RTL,
     "ar"},
    {"arabic-ligature",
     "\xd9\x84\xd8\xa7 \xd8\xa5\xd9\x90\xd9\x84\xd9\x8e\xd9\x87\xd9\x8e "
     "\xd8\xa5\xd9\x90\xd9\x84\xd9\x91\xd8\xa7 "
     "\xd8\xa7\xd9\x84\xd9\x84\xd9\x87 ",
     PLAINROOT_RENDER_TEXT_RTL, "ar"},
    {"mixed-rtl",
     "\xd8\xb4\xd9\x8e \xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d "
     "Plainroot 123! ",
     PLAINROOT_RENDER_TEXT_RTL, "ar"},
    {"short-visual-runs",
     "a\xd8\xb4"
     "a\xd7\xa9"
     "a ",
     PLAINROOT_RENDER_TEXT_LTR, "en"},
    {"script-grapheme-boundary", "a\xcc\x81\xd8\xb4\xd9\x8e ",
     PLAINROOT_RENDER_TEXT_RTL, "ar"},
    {"mixed-brackets",
     "\xd8\xa7\xd9\x84\xd8\xb9\xd8\xb1\xd8\xa8\xd9\x8a\xd8\xa9 "
     "(Plainroot [v2]) 123! \xd7\xa2\xd7\x91\xd7\xa8\xd7\x99\xd7\xaa ",
     PLAINROOT_RENDER_TEXT_RTL, "ar"},
    {"bidi-isolates",
     "\xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7 "
     "\xe2\x81\xa6Plainroot 123\xe2\x81\xa9 "
     "\xd8\xa7\xd9\x84\xd8\xb9\xd8\xb1\xd8\xa8\xd9\x8a\xd8\xa9 ",
     PLAINROOT_RENDER_TEXT_RTL, "ar"},
    {"emoji-zwj",
     "\xf0\x9f\x91\xa9\xf0\x9f\x8f\xbd\xe2\x80\x8d"
     "\xf0\x9f\x92\xbb ",
     PLAINROOT_RENDER_TEXT_LTR, "en"},
};

} // namespace

bool parse_size(std::string_view text, std::size_t *value) {
  if (value == nullptr || text.empty())
    return false;
  const auto parsed =
      std::from_chars(text.data(), text.data() + text.size(), *value);
  return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

const Scenario *find_scenario(std::string_view name) {
  for (const auto &scenario : kScenarios)
    if (scenario.name == name)
      return &scenario;
  return nullptr;
}

std::vector<char> load_font() {
  std::vector<std::string> paths;
  if (const char *configured = std::getenv("PLAINROOT_RENDER_TEST_FONT"))
    paths.emplace_back(configured);
  paths.insert(paths.end(), {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                             "/usr/share/fonts/TTF/DejaVuSans.ttf",
                             "/usr/local/share/fonts/DejaVuSans.ttf"});
  for (const auto &path : paths) {
    std::ifstream input(path, std::ios::binary);
    if (!input)
      continue;
    std::vector<char> bytes{std::istreambuf_iterator<char>(input),
                            std::istreambuf_iterator<char>()};
    if (!bytes.empty())
      return bytes;
  }
  return {};
}

Context create_context(const std::vector<char> &font_bytes) {
  plainroot_render_text_context_options_v1 options{};
  options.struct_size = sizeof(options);
  options.font_data = font_bytes.data();
  options.font_data_size = font_bytes.size();
  return Context(plainroot_render_text_context_create_v1(&options));
}

bool query_glyph(const plainroot_render_text_layout *layout, std::size_t index,
                 plainroot_render_text_glyph_v1 *glyph) {
  glyph->struct_size = sizeof(*glyph);
  return plainroot_render_text_layout_glyph_v1(layout, index, glyph) != 0;
}

bool collect_glyphs(const plainroot_render_text_layout *layout,
                    std::uint32_t paragraph_first, std::uint32_t paragraph_last,
                    std::vector<ExpectedGlyph> *glyphs) {
  const auto count = plainroot_render_text_layout_glyph_count(layout);
  glyphs->clear();
  glyphs->reserve(count);
  for (std::size_t index = 0; index < count; ++index) {
    ExpectedGlyph item;
    if (!query_glyph(layout, index, &item.glyph))
      return false;
    item.paragraph_cluster = item.glyph.cluster;
    if (item.paragraph_cluster >= paragraph_first &&
        item.paragraph_cluster < paragraph_last)
      glyphs->push_back(item);
  }
  return true;
}

bool nearly_equal(float left, float right) {
  return std::abs(static_cast<double>(left) - right) <= kFloatTolerance;
}

float coordinate_precision(float width) {
  const float next =
      std::nextafter(width, std::numeric_limits<float>::infinity());
  return std::max(static_cast<float>(kFloatTolerance), 2.0F * (next - width));
}

bool same_shape(const plainroot_render_text_glyph_v1 &expected,
                const plainroot_render_text_glyph_v1 &actual, float x_delta,
                float position_tolerance) {
  return expected.glyph_id == actual.glyph_id &&
         expected.cluster == actual.cluster &&
         std::abs(static_cast<double>(expected.x) -
                  (static_cast<double>(actual.x) + x_delta)) <=
             position_tolerance &&
         nearly_equal(expected.y, actual.y) &&
         nearly_equal(expected.advance_x, actual.advance_x) &&
         nearly_equal(expected.advance_y, actual.advance_y);
}

bool caret_stops(const plainroot_render_text_layout *layout,
                 std::uint32_t byte_base, std::uint32_t first,
                 std::uint32_t last, float x_delta, bool apply_delta,
                 std::vector<Caret> *stops) {
  const std::size_t count =
      plainroot_render_text_layout_caret_stop_count_v1(layout);
  for (std::size_t index = 0; index < count; ++index) {
    plainroot_render_text_caret_stop_v1 stop{};
    stop.struct_size = sizeof(stop);
    if (!plainroot_render_text_layout_caret_stop_v1(layout, index, &stop))
      return false;
    if (stop.utf8_offset < first || stop.utf8_offset > last)
      continue;
    stops->push_back({byte_base + stop.utf8_offset, stop.affinity,
                      stop.x + (apply_delta ? x_delta : 0.0F)});
  }
  return true;
}

bool caret_less(const Caret &left, const Caret &right) {
  if (left.offset != right.offset)
    return left.offset < right.offset;
  if (left.affinity != right.affinity)
    return left.affinity < right.affinity;
  return left.x < right.x;
}

void coalesce_float_duplicate_stops(std::vector<Caret> *stops,
                                    float position_tolerance) {
  std::sort(stops->begin(), stops->end(),
            [](const Caret &left, const Caret &right) {
              if (left.offset != right.offset)
                return left.offset < right.offset;
              if (left.x != right.x)
                return left.x < right.x;
              return left.affinity < right.affinity;
            });
  std::vector<Caret> unique;
  unique.reserve(stops->size());
  for (const auto &stop : *stops) {
    if (!unique.empty() && unique.back().offset == stop.offset &&
        std::abs(unique.back().x - stop.x) <= position_tolerance) {
      if (stop.affinity == PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING)
        unique.back().affinity = stop.affinity;
      continue;
    }
    unique.push_back(stop);
  }
  *stops = std::move(unique);
  std::sort(stops->begin(), stops->end(), caret_less);
}

} // namespace plainroot::render::prototype::benchmark
