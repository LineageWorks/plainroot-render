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

plainroot_render_text_ascii_summary_v1 summarize_ascii(std::string_view text) {
  plainroot_render_text_ascii_summary_v1 summary{};
  summary.struct_size = sizeof(summary);
  summary.kind = PLAINROOT_RENDER_TEXT_ASCII_SUMMARY_SIMPLE_LTR_V1;
  summary.paragraph_byte_length = text.size();
  for (const unsigned char value : text) {
    const std::size_t bit = value - 0x20;
    summary.printable_ascii_characters[bit / 64] |=
        std::uint64_t{1} << (bit % 64);
  }
  return summary;
}

bool parity_check(const plainroot_render_text_context *context) {
  constexpr std::string_view pattern =
      "Plainroot summary-aware long-line shaping 0123456789. ";
  std::string source;
  source.reserve(8192);
  while (source.size() < 8192)
    source.append(pattern.substr(0, std::min(pattern.size(),
                                             8192 - source.size())));

  plainroot_render_text_layout_options_v2 full_options{};
  full_options.struct_size = sizeof(full_options);
  full_options.base.struct_size = sizeof(full_options.base);
  full_options.base.utf8 = source.data();
  full_options.base.utf8_length = static_cast<std::uint32_t>(source.size());
  full_options.base.font_size = 18.0F;
  full_options.base.direction = PLAINROOT_RENDER_TEXT_LTR;
  full_options.base.language = "en";
  full_options.font_weight = 400.0F;
  Layout full(plainroot_render_text_layout_create_v2(context, &full_options));
  if (!full)
    return false;

  constexpr std::size_t slice_offset = 1024;
  constexpr std::size_t slice_length = 6144;
  auto window_options = full_options;
  window_options.base.utf8 = source.data() + slice_offset;
  window_options.base.utf8_length = slice_length;
  plainroot_render_text_layout_options_v3 options{};
  options.struct_size = sizeof(options);
  options.base = window_options;
  options.paragraph_summary = summarize_ascii(source);
  options.paragraph_summary.source_slice_byte_offset = slice_offset;
  Layout window(plainroot_render_text_layout_create_v3(context, &options));
  if (!window)
    return false;

  float slice_origin_x = 0.0F;
  bool found_origin = false;
  for (std::size_t index = 0;
       index < plainroot_render_text_layout_caret_stop_count_v1(full.get());
       ++index) {
    plainroot_render_text_caret_stop_v1 stop{};
    stop.struct_size = sizeof(stop);
    if (!plainroot_render_text_layout_caret_stop_v1(full.get(), index, &stop))
      return false;
    if (stop.utf8_offset == slice_offset &&
        stop.affinity == PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING) {
      slice_origin_x = stop.x;
      found_origin = true;
      break;
    }
  }
  if (!found_origin)
    return false;

  std::size_t expected_count = 0;
  const auto full_count = plainroot_render_text_layout_glyph_count(full.get());
  for (std::size_t index = 0; index < full_count; ++index) {
    plainroot_render_text_glyph_v1 expected{};
    expected.struct_size = sizeof(expected);
    if (!plainroot_render_text_layout_glyph_v1(full.get(), index, &expected))
      return false;
    if (expected.cluster < slice_offset ||
        expected.cluster >= slice_offset + slice_length)
      continue;
    plainroot_render_text_glyph_v1 actual{};
    actual.struct_size = sizeof(actual);
    if (!plainroot_render_text_layout_glyph_v1(window.get(), expected_count,
                                               &actual))
      return false;
    check(actual.glyph_id == expected.glyph_id &&
              actual.cluster == expected.cluster - slice_offset &&
              std::abs(actual.x - (expected.x - slice_origin_x)) < 0.1F &&
              std::abs(actual.y - expected.y) < 0.1F &&
              std::abs(actual.advance_x - expected.advance_x) < 0.1F,
          "bounded slice glyphs match the whole-paragraph layout");
    ++expected_count;
  }
  check(expected_count == plainroot_render_text_layout_glyph_count(window.get()),
        "bounded slice returns exactly its paragraph glyphs");
  return failures == 0;
}

void invalid_inputs_rejected(const plainroot_render_text_context *context) {
  constexpr std::string_view paragraph = "Plainroot simple ASCII paragraph";
  auto options_v2 = plainroot_render_text_layout_options_v2{};
  options_v2.struct_size = sizeof(options_v2);
  options_v2.base.struct_size = sizeof(options_v2.base);
  options_v2.base.utf8 = paragraph.data() + 8;
  options_v2.base.utf8_length = 6;
  options_v2.base.font_size = 16.0F;
  options_v2.base.direction = PLAINROOT_RENDER_TEXT_LTR;
  options_v2.font_weight = 400.0F;

  plainroot_render_text_layout_options_v3 options{};
  options.struct_size = sizeof(options);
  options.base = options_v2;
  options.paragraph_summary = summarize_ascii(paragraph);
  options.paragraph_summary.source_slice_byte_offset = 8;

  auto mismatched = options;
  const std::size_t missing_i_bit = 'i' - 0x20;
  mismatched.paragraph_summary.printable_ascii_characters[
      missing_i_bit / 64] &=
      ~(std::uint64_t{1} << (missing_i_bit % 64));
  check(plainroot_render_text_layout_create_v3(context, &mismatched) == nullptr,
        "slice characters absent from the cached summary are rejected");

  auto impossible = options;
  impossible.paragraph_summary.printable_ascii_characters[0] = UINT64_MAX;
  impossible.paragraph_summary.printable_ascii_characters[1] = 0;
  check(plainroot_render_text_layout_create_v3(context, &impossible) == nullptr,
        "summaries cannot report more distinct bytes than the paragraph has");

  auto out_of_range = options;
  out_of_range.paragraph_summary.source_slice_byte_offset =
      out_of_range.paragraph_summary.paragraph_byte_length;
  check(plainroot_render_text_layout_create_v3(context, &out_of_range) ==
            nullptr,
        "slice ranges beyond the paragraph are rejected");

  auto non_ascii = options;
  constexpr char utf8[] = "\xc3\xa9";
  non_ascii.base.base.utf8 = utf8;
  non_ascii.base.base.utf8_length = sizeof(utf8) - 1;
  check(plainroot_render_text_layout_create_v3(context, &non_ascii) == nullptr,
        "non-ASCII text is rejected by the ASCII-only contract");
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
  if (!parity_check(context.get()))
    check(false, "bounded summary layout completes with glyph parity");
  invalid_inputs_rejected(context.get());
  return failures == 0 ? 0 : 1;
}
