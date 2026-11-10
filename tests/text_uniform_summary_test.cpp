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

struct ContextDeleter final {
  void operator()(plainroot_render_text_context *context) const {
    plainroot_render_text_context_destroy(context);
  }
};

struct LayoutDeleter final {
  void operator()(plainroot_render_text_layout *layout) const {
    plainroot_render_text_layout_destroy(layout);
  }
};

using Context = std::unique_ptr<plainroot_render_text_context, ContextDeleter>;
using Layout = std::unique_ptr<plainroot_render_text_layout, LayoutDeleter>;

int failures = 0;

void check(bool condition, std::string_view message) {
  if (condition)
    return;
  std::cerr << "FAIL: " << message << '\n';
  ++failures;
}

std::vector<char> load_font() {
  std::vector<std::string> paths;
  if (const char *configured = std::getenv("PLAINROOT_RENDER_TEST_FONT"))
    paths.emplace_back(configured);
  paths.emplace_back("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
  paths.emplace_back("/usr/share/fonts/TTF/DejaVuSans.ttf");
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

bool arabic_window_parity(const plainroot_render_text_context *context) {
  constexpr std::string_view pattern =
      "\xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7 "
      "\xd8\xa8\xd8\xa7\xd9\x84\xd8\xb9\xd8\xa7\xd9\x84\xd9\x85 "
      "123 ";
  std::string paragraph;
  paragraph.reserve(pattern.size() * 16);
  for (int index = 0; index < 16; ++index)
    paragraph.append(pattern);

  plainroot_render_text_layout_options_v2 full_options{};
  full_options.struct_size = sizeof(full_options);
  full_options.base.struct_size = sizeof(full_options.base);
  full_options.base.utf8 = paragraph.data();
  full_options.base.utf8_length = static_cast<std::uint32_t>(paragraph.size());
  full_options.base.font_size = 18.0F;
  full_options.base.direction = PLAINROOT_RENDER_TEXT_RTL;
  full_options.base.script_tag = PLAINROOT_RENDER_TEXT_TAG('A', 'r', 'a', 'b');
  full_options.base.language = "ar";
  full_options.font_weight = 400.0F;
  Layout full(plainroot_render_text_layout_create_v2(context, &full_options));
  if (!full)
    return false;

  constexpr std::size_t repetitions_before_slice = 4;
  constexpr std::size_t slice_repetitions = 8;
  const std::size_t slice_offset = pattern.size() * repetitions_before_slice;
  const std::size_t slice_length = pattern.size() * slice_repetitions;
  auto window_base = full_options;
  window_base.base.utf8 = paragraph.data() + slice_offset;
  window_base.base.utf8_length = static_cast<std::uint32_t>(slice_length);
  const std::uint32_t codepoints[] = {
      0x20,   0x31,   0x32,   0x33,   0x0627, 0x0628,
      0x062d, 0x0631, 0x0639, 0x0644, 0x0645,
  };
  plainroot_render_text_layout_options_v4 window_options{};
  window_options.struct_size = sizeof(window_options);
  window_options.base = window_base;
  window_options.paragraph_summary.struct_size =
      sizeof(window_options.paragraph_summary);
  window_options.paragraph_summary.kind =
      PLAINROOT_RENDER_TEXT_UNIFORM_PARAGRAPH_SUMMARY_V1;
  window_options.paragraph_summary.direction = PLAINROOT_RENDER_TEXT_RTL;
  window_options.paragraph_summary.script_tag =
      PLAINROOT_RENDER_TEXT_TAG('A', 'r', 'a', 'b');
  window_options.paragraph_summary.paragraph_byte_length = paragraph.size();
  window_options.paragraph_summary.source_slice_byte_offset = slice_offset;
  window_options.paragraph_summary.codepoints = codepoints;
  window_options.paragraph_summary.codepoint_count =
      sizeof(codepoints) / sizeof(codepoints[0]);
  Layout window(
      plainroot_render_text_layout_create_v4(context, &window_options));
  if (!window)
    return false;

  std::vector<plainroot_render_text_glyph_v1> expected;
  std::vector<std::uint64_t> expected_fonts;
  const std::size_t slice_end = slice_offset + slice_length;
  for (std::size_t index = 0;
       index < plainroot_render_text_layout_glyph_count(full.get()); ++index) {
    plainroot_render_text_glyph_v1 glyph{};
    plainroot_render_text_font_v2 font{};
    glyph.struct_size = sizeof(glyph);
    font.struct_size = sizeof(font);
    if (!plainroot_render_text_layout_glyph_v1(full.get(), index, &glyph) ||
        !plainroot_render_text_layout_glyph_font_v2(full.get(), index, &font))
      return false;
    if (glyph.cluster < slice_offset || glyph.cluster >= slice_end)
      continue;
    expected.push_back(glyph);
    expected_fonts.push_back(font.font_id);
  }

  const auto actual_count =
      plainroot_render_text_layout_glyph_count(window.get());
  check(expected.size() == actual_count,
        "uniform-summary window returns exactly the selected paragraph glyphs");
  if (expected.size() != actual_count)
    return false;

  float expected_left = std::numeric_limits<float>::infinity();
  for (const auto &glyph : expected)
    expected_left = std::min(expected_left, glyph.x);
  for (std::size_t index = 0; index < actual_count; ++index) {
    plainroot_render_text_glyph_v1 glyph{};
    plainroot_render_text_font_v2 font{};
    glyph.struct_size = sizeof(glyph);
    font.struct_size = sizeof(font);
    if (!plainroot_render_text_layout_glyph_v1(window.get(), index, &glyph) ||
        !plainroot_render_text_layout_glyph_font_v2(window.get(), index, &font))
      return false;
    check(glyph.glyph_id == expected[index].glyph_id &&
              glyph.cluster == expected[index].cluster - slice_offset &&
              font.font_id == expected_fonts[index],
          "uniform-summary slice preserves Arabic glyph identity and font");
  }

  std::vector<plainroot_render_text_glyph_v1> actual(actual_count);
  for (std::size_t index = 0; index < actual_count; ++index) {
    actual[index].struct_size = sizeof(actual[index]);
    if (!plainroot_render_text_layout_glyph_v1(window.get(), index,
                                               &actual[index]))
      return false;
  }
  float actual_left = actual.empty() ? 0.0F : actual.front().x;
  for (const auto &glyph : actual)
    actual_left = std::min(actual_left, glyph.x);
  for (std::size_t index = 0; index < actual_count; ++index) {
    const auto &got = actual[index];
    const auto &want = expected[index];
    check(std::abs((got.x - actual_left) - (want.x - expected_left)) < 0.1F &&
              std::abs(got.y - want.y) < 0.1F &&
              std::abs(got.advance_x - want.advance_x) < 0.1F &&
              std::abs(got.advance_y - want.advance_y) < 0.1F,
          "uniform-summary Arabic glyph geometry matches full layout");
  }
  return failures == 0;
}

bool arabic_shaping_context_parity(
    const plainroot_render_text_context *context) {
  constexpr std::string_view word =
      "\xd8\xa8\xd8\xaa\xd8\xab";  // beh, teh, theh
  constexpr std::uint32_t middle_offset = 2;
  constexpr std::uint32_t middle_length = 2;
  const std::uint32_t codepoints[] = {0x0628, 0x062a, 0x062b};

  plainroot_render_text_layout_options_v2 full_options{};
  full_options.struct_size = sizeof(full_options);
  full_options.base.struct_size = sizeof(full_options.base);
  full_options.base.utf8 = word.data();
  full_options.base.utf8_length = static_cast<std::uint32_t>(word.size());
  full_options.base.font_size = 18.0F;
  full_options.base.direction = PLAINROOT_RENDER_TEXT_RTL;
  full_options.base.script_tag = PLAINROOT_RENDER_TEXT_TAG('A', 'r', 'a', 'b');
  full_options.base.language = "ar";
  full_options.font_weight = 400.0F;
  Layout full(plainroot_render_text_layout_create_v2(context, &full_options));
  if (!full)
    return false;

  plainroot_render_text_layout_options_v5 window_options{};
  window_options.struct_size = sizeof(window_options);
  window_options.base.struct_size = sizeof(window_options.base);
  window_options.base.base = full_options;
  window_options.base.base.base.utf8 = word.data() + middle_offset;
  window_options.base.base.base.utf8_length = middle_length;
  auto &summary = window_options.base.paragraph_summary;
  summary.struct_size = sizeof(summary);
  summary.kind = PLAINROOT_RENDER_TEXT_UNIFORM_PARAGRAPH_SUMMARY_V1;
  summary.direction = PLAINROOT_RENDER_TEXT_RTL;
  summary.script_tag = PLAINROOT_RENDER_TEXT_TAG('A', 'r', 'a', 'b');
  summary.paragraph_byte_length = word.size();
  summary.source_slice_byte_offset = middle_offset;
  summary.codepoints = codepoints;
  summary.codepoint_count = std::size(codepoints);
  window_options.shaping_context_utf8 = word.data();
  window_options.shaping_context_utf8_length =
      static_cast<std::uint32_t>(word.size());
  window_options.shaping_context_item_offset = middle_offset;

  Layout window(
      plainroot_render_text_layout_create_v5(context, &window_options));
  if (!window)
    return false;
  if (plainroot_render_text_layout_glyph_count(window.get()) != 1) {
    check(false,
          "contextual Arabic slice returns only the selected item glyph");
    return false;
  }

  plainroot_render_text_glyph_v1 expected{};
  bool found_expected = false;
  for (std::size_t index = 0;
       index < plainroot_render_text_layout_glyph_count(full.get()); ++index) {
    plainroot_render_text_glyph_v1 glyph{};
    glyph.struct_size = sizeof(glyph);
    if (!plainroot_render_text_layout_glyph_v1(full.get(), index, &glyph))
      return false;
    if (glyph.cluster == middle_offset) {
      expected = glyph;
      found_expected = true;
      break;
    }
  }
  plainroot_render_text_glyph_v1 actual{};
  actual.struct_size = sizeof(actual);
  if (!found_expected ||
      !plainroot_render_text_layout_glyph_v1(window.get(), 0, &actual))
    return false;
  const bool parity = actual.cluster == 0 &&
                      actual.glyph_id == expected.glyph_id &&
                      std::abs(actual.advance_x - expected.advance_x) < 0.1F &&
                      std::abs(actual.advance_y - expected.advance_y) < 0.1F;
  check(parity,
        "Arabic joining form matches the complete word at a slice edge");
  return parity;
}

void invalid_inputs_rejected(const plainroot_render_text_context *context) {
  constexpr char arabic[] = "\xd8\xa8";
  std::uint32_t codepoints[] = {0x0628};
  plainroot_render_text_layout_options_v4 options{};
  options.struct_size = sizeof(options);
  options.base.struct_size = sizeof(options.base);
  options.base.base.struct_size = sizeof(options.base.base);
  options.base.base.utf8 = arabic;
  options.base.base.utf8_length = sizeof(arabic) - 1;
  options.base.base.font_size = 16.0F;
  options.base.base.direction = PLAINROOT_RENDER_TEXT_RTL;
  options.base.font_weight = 400.0F;
  options.paragraph_summary.struct_size = sizeof(options.paragraph_summary);
  options.paragraph_summary.kind =
      PLAINROOT_RENDER_TEXT_UNIFORM_PARAGRAPH_SUMMARY_V1;
  options.paragraph_summary.direction = PLAINROOT_RENDER_TEXT_RTL;
  options.paragraph_summary.script_tag =
      PLAINROOT_RENDER_TEXT_TAG('A', 'r', 'a', 'b');
  options.paragraph_summary.paragraph_byte_length = sizeof(arabic) - 1;
  options.paragraph_summary.codepoints = codepoints;
  options.paragraph_summary.codepoint_count = 1;

  auto mismatched = options;
  mismatched.base.base.utf8 = "abc";
  mismatched.base.base.utf8_length = 3;
  mismatched.paragraph_summary.paragraph_byte_length = 3;
  std::uint32_t latin_codepoints[] = {'a', 'b', 'c'};
  mismatched.paragraph_summary.codepoints = latin_codepoints;
  mismatched.paragraph_summary.codepoint_count = 3;
  check(plainroot_render_text_layout_create_v4(context, &mismatched) == nullptr,
        "a slice with strong direction or script mismatch is rejected");

  auto missing_codepoint = options;
  std::uint32_t wrong_codepoints[] = {0x0627};
  missing_codepoint.paragraph_summary.codepoints = wrong_codepoints;
  check(plainroot_render_text_layout_create_v4(context, &missing_codepoint) ==
            nullptr,
        "slice scalars missing from the summary are rejected");

  auto unsorted = options;
  std::uint32_t unsorted_codepoints[] = {0x0628, 0x20};
  unsorted.paragraph_summary.paragraph_byte_length = 3;
  unsorted.paragraph_summary.codepoints = unsorted_codepoints;
  unsorted.paragraph_summary.codepoint_count = 2;
  check(plainroot_render_text_layout_create_v4(context, &unsorted) == nullptr,
        "summary scalar sets must be sorted and unique");
}

} // namespace

int main() {
  const auto font = load_font();
  if (font.empty()) {
    std::cerr << "could not load DejaVu Sans; set PLAINROOT_RENDER_TEST_FONT\n";
    return 1;
  }
  const auto context = create_context(font);
  if (!context) {
    std::cerr << "could not create text context\n";
    return 1;
  }
  if (!arabic_window_parity(context.get()))
    check(false, "uniform-summary Arabic window layout completes");
  if (!arabic_shaping_context_parity(context.get()))
    check(false, "bounded Arabic shaping context preserves joining at window edges");
  invalid_inputs_rejected(context.get());
  return failures == 0 ? 0 : 1;
}
