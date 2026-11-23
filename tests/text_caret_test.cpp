#include <plainroot/render/text.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct ContextDeleter {
  void operator()(plainroot_render_text_context* context) const {
    plainroot_render_text_context_destroy(context);
  }
};

struct LayoutDeleter {
  void operator()(plainroot_render_text_layout* layout) const {
    plainroot_render_text_layout_destroy(layout);
  }
};

using Context = std::unique_ptr<plainroot_render_text_context, ContextDeleter>;
using Layout = std::unique_ptr<plainroot_render_text_layout, LayoutDeleter>;
using CaretStop = plainroot_render_text_caret_stop_v1;

int failures = 0;

bool check(bool condition, std::string_view description) {
  if (!condition) {
    std::cerr << "FAIL: " << description << '\n';
    ++failures;
  }
  return condition;
}

std::vector<char> load_font() {
  std::vector<std::string> paths;
  if (const char* configured = std::getenv("PLAINROOT_RENDER_TEST_FONT"))
    paths.emplace_back(configured);
  paths.insert(paths.end(),
               {
                   "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                   "/usr/share/fonts/TTF/DejaVuSans.ttf",
                   "/usr/local/share/fonts/DejaVuSans.ttf",
               });
  for (const auto& path : paths) {
    std::ifstream input(path, std::ios::binary);
    if (!input) continue;
    std::vector<char> bytes{std::istreambuf_iterator<char>(input),
                            std::istreambuf_iterator<char>()};
    if (!bytes.empty()) return bytes;
  }
  return {};
}

Context create_context(const std::vector<char>& font_bytes) {
  plainroot_render_text_context_options_v1 options{};
  options.struct_size = sizeof(options);
  options.font_data = font_bytes.data();
  options.font_data_size = font_bytes.size();
  return Context(plainroot_render_text_context_create_v1(&options));
}

Layout create_layout(plainroot_render_text_context* context,
                     std::string_view text, uint32_t direction,
                     const char* language) {
  plainroot_render_text_layout_options_v1 options{};
  options.struct_size = sizeof(options);
  options.utf8 = text.data();
  options.utf8_length = static_cast<uint32_t>(text.size());
  options.font_size = 24.0F;
  options.direction = direction;
  options.language = language;
  return Layout(plainroot_render_text_layout_create_v1(context, &options));
}

std::vector<CaretStop> caret_stops(const plainroot_render_text_layout* layout) {
  std::vector<CaretStop> stops;
  const std::size_t count =
      plainroot_render_text_layout_caret_stop_count_v1(layout);
  stops.reserve(count);
  for (std::size_t index = 0; index < count; ++index) {
    CaretStop stop{};
    stop.struct_size = sizeof(stop);
    if (!plainroot_render_text_layout_caret_stop_v1(layout, index, &stop))
      return {};
    stops.push_back(stop);
  }
  return stops;
}

bool check_visual_order_and_hit_testing(
    const plainroot_render_text_layout* layout,
    const std::vector<CaretStop>& stops, std::string_view label) {
  bool ok = check(!stops.empty(), std::string(label) + ": caret stops exist");
  for (std::size_t index = 0; index < stops.size(); ++index) {
    ok &= check(std::isfinite(stops[index].x),
                std::string(label) + ": caret x is finite");
    if (index != 0)
      ok &= check(stops[index - 1].x <= stops[index].x,
                  std::string(label) + ": stops are sorted visually");
  }

  for (std::size_t index = 0; index < stops.size();) {
    std::size_t end = index + 1;
    while (end < stops.size() && stops[end].x == stops[index].x) ++end;
    CaretStop hit{};
    hit.struct_size = sizeof(hit);
    const bool hit_ok =
        plainroot_render_text_layout_hit_test_v1(layout, stops[index].x, &hit);
    ok &=
        check(hit_ok != 0, std::string(label) + ": hit-test accepts a caret x");
    if (hit_ok != 0)
      ok &= check(hit.utf8_offset == stops[index].utf8_offset &&
                      hit.affinity == stops[index].affinity,
                  std::string(label) +
                      ": exact-x hit-test chooses the first visual stop");
    index = end;
  }
  return ok;
}

void check_grapheme_boundaries(plainroot_render_text_context* context) {
  constexpr std::string_view sample =
      "A e\xcc\x81 "      // e + combining acute accent
      "\xf0\x9f\x91\xa9"  // woman
      "\xe2\x80\x8d"      // zero-width joiner
      "\xf0\x9f\x92\xbb"  // laptop
      " B";
  const std::vector<std::uint32_t> expected{0, 1, 2, 5, 6, 17, 18, 19};
  auto layout = create_layout(context, sample, PLAINROOT_RENDER_TEXT_LTR, "en");
  check(layout != nullptr,
        "creates a layout with combining and emoji graphemes");
  if (!layout) return;

  const auto stops = caret_stops(layout.get());
  std::vector<std::uint32_t> actual;
  for (const auto& stop : stops) actual.push_back(stop.utf8_offset);
  std::sort(actual.begin(), actual.end());
  actual.erase(std::unique(actual.begin(), actual.end()), actual.end());
  check(actual == expected,
        "caret offsets include only Unicode grapheme boundaries");
  check_visual_order_and_hit_testing(layout.get(), stops,
                                     "combining and emoji graphemes");
}

void check_bidi_affinity(plainroot_render_text_context* context) {
  constexpr std::string_view sample = "אבab";
  auto layout = create_layout(context, sample, PLAINROOT_RENDER_TEXT_RTL, "he");
  check(layout != nullptr, "creates an adjacent Hebrew and Latin layout");
  if (!layout) return;

  const auto stops = caret_stops(layout.get());
  check_visual_order_and_hit_testing(layout.get(), stops,
                                     "adjacent Hebrew and Latin text");

  std::vector<CaretStop> boundary_stops;
  for (const auto& stop : stops) {
    if (stop.utf8_offset == 4) boundary_stops.push_back(stop);
  }
  check(boundary_stops.size() == 2,
        "bidi boundary retains both visual positions for one byte offset");
  if (boundary_stops.size() == 2) {
    check(boundary_stops[0].x != boundary_stops[1].x,
          "bidi-affinity stops have distinct visual positions");
    const bool has_leading = std::any_of(
        boundary_stops.begin(), boundary_stops.end(),
        [](const CaretStop& stop) {
          return stop.affinity == PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
        });
    const bool has_trailing = std::any_of(
        boundary_stops.begin(), boundary_stops.end(),
        [](const CaretStop& stop) {
          return stop.affinity == PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING;
        });
    check(has_leading && has_trailing,
          "bidi boundary identifies leading and trailing affinity");

    for (const auto& expected : boundary_stops) {
      CaretStop hit{};
      hit.struct_size = sizeof(hit);
      const bool hit_ok = plainroot_render_text_layout_hit_test_v1(
          layout.get(), expected.x, &hit);
      check(hit_ok != 0 && hit.utf8_offset == expected.utf8_offset &&
                hit.affinity == expected.affinity,
            "hit-testing preserves affinity at either bidi position");
    }
  }

  CaretStop invalid{};
  invalid.struct_size = sizeof(invalid);
  check(!plainroot_render_text_layout_hit_test_v1(
            layout.get(), std::numeric_limits<float>::quiet_NaN(), &invalid),
        "hit-test rejects non-finite coordinates");
  invalid.struct_size = 0;
  check(!plainroot_render_text_layout_caret_stop_v1(layout.get(), 0, &invalid),
        "caret query rejects an incompatible output structure size");
}

void check_rtl_grapheme_offsets(plainroot_render_text_context* context) {
  constexpr std::string_view sample = "ش\xd9\x8e\xd9\x91 שלוםPlainroot! 12";
  auto layout = create_layout(context, sample, PLAINROOT_RENDER_TEXT_RTL, "ar");
  check(layout != nullptr,
        "creates mixed Arabic, Hebrew, Latin, punctuation, and digit layout");
  if (!layout) return;
  const auto stops = caret_stops(layout.get());
  check_visual_order_and_hit_testing(
      layout.get(), stops, "mixed RTL text with punctuation and digits");
  const std::vector<std::uint32_t> expected{
      0,  6,  7,  9,  11, 13, 15, 16, 17, 18,
      19, 20, 21, 22, 23, 24, 25, 26, 27, 28,
  };
  std::vector<std::uint32_t> actual;
  for (const auto& stop : stops) actual.push_back(stop.utf8_offset);
  std::sort(actual.begin(), actual.end());
  actual.erase(std::unique(actual.begin(), actual.end()), actual.end());
  check(
      actual == expected,
      "mixed RTL carets include only exact Arabic/Hebrew grapheme boundaries");
}

void check_shared_font_storage(plainroot_render_text_context* original,
                               const std::vector<char>& font_bytes) {
  auto copy = font_bytes;
  auto independent = create_context(copy);
  auto first = create_layout(original, "First", PLAINROOT_RENDER_TEXT_LTR, "en");
  auto second = create_layout(independent.get(), "Second", PLAINROOT_RENDER_TEXT_LTR, "en");
  independent.reset();
  std::fill(copy.begin(), copy.end(), '\0');
  plainroot_render_text_font_v1 a{}, b{};
  a.struct_size = sizeof(a);
  b.struct_size = sizeof(b);
  if (!check(plainroot_render_text_layout_font_v1(first.get(), &a) &&
                 plainroot_render_text_layout_font_v1(second.get(), &b),
             "independent layouts retain their rasterization sources"))
    return;
  check(a.data == b.data && a.font_id != b.font_id && b.data_size == font_bytes.size() &&
            std::equal(font_bytes.begin(), font_bytes.end(), static_cast<const char*>(b.data)),
        "contexts share identical immutable font bytes and keep independent font identities");
}

void check_glyph_views(plainroot_render_text_context* context) {
  auto source = create_layout(context, "é abc", PLAINROOT_RENDER_TEXT_LTR, "en");
  if (!check(plainroot_render_text_layout_glyph_count(source.get()) >= 4,
             "shape the glyph view fixture")) return;
  using Glyph = plainroot_render_text_glyph_v1;
  Glyph expected{sizeof(Glyph), 0, 0, 0, 0, 0, 0};
  if (!check(plainroot_render_text_layout_glyph_v1(source.get(), 2, &expected),
             "read the original glyph")) return;
  const auto carets = plainroot_render_text_layout_caret_stop_count_v1(source.get());
  Layout outer(plainroot_render_text_layout_create_glyph_view_v1(source.get(), 1, 3));
  Layout inner(plainroot_render_text_layout_create_glyph_view_v1(outer.get(), 1, 1));
  Layout invalid(plainroot_render_text_layout_create_glyph_view_v1(outer.get(), 2, 2));
  check(!invalid, "reject glyph ranges outside a view");
  source.reset();
  outer.reset();
  plainroot_render_text_font_v2 font{};
  font.struct_size = sizeof(font);
  Glyph actual{sizeof(Glyph), 0, 0, 0, 0, 0, 0};
  check(plainroot_render_text_layout_glyph_count(inner.get()) == 1 &&
            plainroot_render_text_layout_glyph_v1(inner.get(), 0, &actual) &&
            actual.glyph_id == expected.glyph_id && actual.cluster == expected.cluster &&
            actual.x == expected.x && actual.y == expected.y &&
            plainroot_render_text_layout_glyph_font_v2(inner.get(), 0, &font) &&
            font.data_size > 0,
        "a nested glyph view retains the original positioned glyph and font");
  const char* text = plainroot_render_text_layout_utf8(inner.get(), nullptr);
  check(text && std::string_view(text) == "é abc" &&
            carets > 0 && plainroot_render_text_layout_caret_stop_count_v1(inner.get()) == carets,
        "a glyph view retains the complete source and caret map");
}

}  // namespace

int main() {
  const auto font_bytes = load_font();
  check(!font_bytes.empty(),
        "loads DejaVu Sans or PLAINROOT_RENDER_TEST_FONT for script coverage");
  if (font_bytes.empty()) return 1;

  auto context = create_context(font_bytes);
  check(context != nullptr, "creates a text context from the test font");
  if (!context) return 1;

  check_shared_font_storage(context.get(), font_bytes);
  check_glyph_views(context.get());
  check_grapheme_boundaries(context.get());
  check_bidi_affinity(context.get());
  check_rtl_grapheme_offsets(context.get());
  return failures == 0 ? 0 : 1;
}
