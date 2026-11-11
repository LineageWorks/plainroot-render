#include <plainroot/render/text.h>

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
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

bool check_window_matches_full_paragraph(
    const plainroot_render_text_context *context) {
  constexpr std::string_view paragraph =
      "\xd8\xa8 12.3% \xd8\xaa 45, \xd8\xab - 67! \xd9\xa6\xd9\xa7";
  constexpr std::uint32_t codepoints[] = {
      0x0020, 0x0021, 0x0025, 0x002c, 0x002d, 0x002e, 0x0031,
      0x0032, 0x0033, 0x0034, 0x0035, 0x0036, 0x0037, 0x0628,
      0x062a, 0x062b, 0x0666, 0x0667,
  };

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

  constexpr std::uint32_t item_length = 6;
  plainroot_render_text_layout_options_v5 window_options{};
  window_options.struct_size = sizeof(window_options);
  window_options.base.struct_size = sizeof(window_options.base);
  window_options.base.base = full_options;
  window_options.base.base.base.utf8 = paragraph.data();
  window_options.base.base.base.utf8_length = item_length;
  auto &summary = window_options.base.paragraph_summary;
  summary.struct_size = sizeof(summary);
  summary.kind = PLAINROOT_RENDER_TEXT_UNIFORM_PARAGRAPH_SUMMARY_V1;
  summary.direction = PLAINROOT_RENDER_TEXT_RTL;
  summary.script_tag = PLAINROOT_RENDER_TEXT_TAG('A', 'r', 'a', 'b');
  summary.paragraph_byte_length = paragraph.size();
  summary.source_slice_byte_offset = 0;
  summary.codepoints = codepoints;
  summary.codepoint_count = std::size(codepoints);
  window_options.shaping_context_utf8 = paragraph.data();
  window_options.shaping_context_utf8_length =
      static_cast<std::uint32_t>(paragraph.size());
  window_options.shaping_context_item_offset = 0;

  Layout window(
      plainroot_render_text_layout_create_v5(context, &window_options));
  if (!window)
    return false;

  std::vector<plainroot_render_text_glyph_v1> expected;
  for (std::size_t index = 0;
       index < plainroot_render_text_layout_glyph_count(full.get()); ++index) {
    plainroot_render_text_glyph_v1 glyph{};
    glyph.struct_size = sizeof(glyph);
    if (!plainroot_render_text_layout_glyph_v1(full.get(), index, &glyph))
      return false;
    if (glyph.cluster < item_length)
      expected.push_back(glyph);
  }

  const std::size_t actual_count =
      plainroot_render_text_layout_glyph_count(window.get());
  if (expected.size() != actual_count)
    return false;
  for (std::size_t index = 0; index < actual_count; ++index) {
    plainroot_render_text_glyph_v1 actual{};
    actual.struct_size = sizeof(actual);
    if (!plainroot_render_text_layout_glyph_v1(window.get(), index, &actual) ||
        actual.glyph_id != expected[index].glyph_id ||
        actual.cluster != expected[index].cluster ||
        std::abs(actual.advance_x - expected[index].advance_x) >= 0.1F)
      return false;
  }
  return true;
}

}  // namespace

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
  if (!check_window_matches_full_paragraph(context.get())) {
    std::cerr << "FAIL: a window split inside a decimal sequence preserves "
                 "full-paragraph bidi order when context contains both digits\n";
    return 1;
  }
  return 0;
}
