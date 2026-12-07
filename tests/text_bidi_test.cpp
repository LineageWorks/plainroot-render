#include <plainroot/render/text.h>

#include <algorithm>
#include <array>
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

struct GlyphBox {
  float left = 0.0F;
  float right = 0.0F;
  bool found = false;
};

int failures = 0;

void check(bool condition, const char* description) {
  if (condition) return;
  std::cerr << "FAIL: " << description << '\n';
  ++failures;
}

std::vector<char> load_font() {
  std::vector<std::string> paths;
  if (const char* configured = std::getenv("PLAINROOT_RENDER_TEST_FONT"))
    paths.emplace_back(configured);
  paths.insert(paths.end(), {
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
                     const std::string& text, uint32_t direction,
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

Layout create_complete_context_layout(plainroot_render_text_context* context,
                                      std::string_view paragraph,
                                      std::string_view item, size_t item_offset,
                                      uint32_t fallback_direction,
                                      uint32_t paragraph_direction) {
  plainroot_render_text_layout_options_v7 options{};
  options.struct_size = sizeof(options);
  options.base.struct_size = sizeof(options.base);
  options.base.base.struct_size = sizeof(options.base.base);
  options.base.base.utf8 = item.data();
  options.base.base.utf8_length = static_cast<uint32_t>(item.size());
  options.base.base.font_size = 24.0F;
  options.base.base.direction = fallback_direction;
  options.base.base.language = "und";
  options.base.font_weight = 400.0F;
  options.paragraph_utf8 = paragraph.data();
  options.paragraph_utf8_length = static_cast<uint32_t>(paragraph.size());
  options.item_offset = static_cast<uint32_t>(item_offset);
  options.paragraph_direction = paragraph_direction;
  return Layout(plainroot_render_text_layout_create_v7(context, &options));
}

std::vector<plainroot_render_text_glyph_v1> get_glyphs(
    const plainroot_render_text_layout* layout) {
  std::vector<plainroot_render_text_glyph_v1> glyphs;
  const size_t count = plainroot_render_text_layout_glyph_count(layout);
  glyphs.reserve(count);
  for (size_t index = 0; index < count; ++index) {
    plainroot_render_text_glyph_v1 glyph{};
    glyph.struct_size = sizeof(glyph);
    if (!plainroot_render_text_layout_glyph_v1(layout, index, &glyph)) return {};
    glyphs.push_back(glyph);
  }
  return glyphs;
}

GlyphBox cluster_bounds(
    const std::vector<plainroot_render_text_glyph_v1>& glyphs,
    size_t begin, size_t end) {
  GlyphBox bounds{};
  for (const auto& glyph : glyphs) {
    if (glyph.cluster < begin || glyph.cluster >= end) continue;
    const float other_end = glyph.x + glyph.advance_x;
    const float left = std::min(glyph.x, other_end);
    const float right = std::max(glyph.x, other_end);
    if (!bounds.found) {
      bounds.left = left;
      bounds.right = right;
      bounds.found = true;
    } else {
      bounds.left = std::min(bounds.left, left);
      bounds.right = std::max(bounds.right, right);
    }
  }
  return bounds;
}

void check_mixed_direction(plainroot_render_text_context* context,
                           const std::string& sample,
                           const char* language,
                           const char* description) {
  auto layout = create_layout(context, sample, PLAINROOT_RENDER_TEXT_RTL,
                              language);
  check(layout != nullptr, description);
  if (!layout) return;

  plainroot_render_text_metrics_v1 metrics{};
  metrics.struct_size = sizeof(metrics);
  check(plainroot_render_text_layout_metrics_v1(layout.get(), &metrics) != 0 &&
            metrics.advance_x > 0.0F,
        "reports a positive visual width for mixed RTL text");

  const auto glyphs = get_glyphs(layout.get());
  check(!glyphs.empty(), "shapes glyphs for mixed RTL text");
  for (const auto& glyph : glyphs) {
    check(glyph.glyph_id != 0,
          "the test font contains glyphs for the localized text");
    check(glyph.cluster < sample.size(),
          "glyph clusters refer to byte offsets in the original UTF-8 text");
    check(std::isfinite(glyph.x) && std::isfinite(glyph.advance_x),
          "glyph positions and advances are finite");
  }

  const size_t separator = sample.find(' ');
  if (separator == std::string::npos) {
    check(false, "mixed-direction fixture contains a script boundary");
    return;
  }
  const auto rtl_bounds = cluster_bounds(glyphs, 0, separator);
  const auto ltr_bounds = cluster_bounds(glyphs, separator + 1, sample.size());
  check(rtl_bounds.found && ltr_bounds.found,
        "shapes both the RTL phrase and Latin text");
  if (rtl_bounds.found && ltr_bounds.found) {
    check(ltr_bounds.right <= rtl_bounds.left + 0.5F,
          "places the Latin run visually to the left of the RTL phrase");
    check(ltr_bounds.left >= -0.5F &&
              rtl_bounds.right <= metrics.advance_x + 0.5F,
          "keeps both visual runs inside the reported layout width");
  }
}

void check_arabic_joining(plainroot_render_text_context* context) {
  constexpr std::string_view word = "سلام";
  constexpr std::array<size_t, 4> byte_offsets{0, 2, 4, 6};
  std::array<uint32_t, byte_offsets.size()> isolated_glyphs{};
  for (size_t index = 0; index < byte_offsets.size(); ++index) {
    const auto character = std::string(word.substr(byte_offsets[index], 2));
    auto layout = create_layout(context, character, PLAINROOT_RENDER_TEXT_RTL,
                                "ar");
    const auto glyphs = layout ? get_glyphs(layout.get())
                               : std::vector<plainroot_render_text_glyph_v1>{};
    check(glyphs.size() == 1,
          "shapes each isolated Arabic fixture letter as one glyph");
    if (glyphs.size() == 1) isolated_glyphs[index] = glyphs.front().glyph_id;
  }

  auto word_layout = create_layout(context, std::string(word),
                                   PLAINROOT_RENDER_TEXT_RTL, "ar");
  const auto word_glyphs = word_layout ? get_glyphs(word_layout.get())
                                       : std::vector<plainroot_render_text_glyph_v1>{};
  check(!word_glyphs.empty(), "shapes the connected Arabic word");
  bool has_contextual_form = false;
  for (const auto& glyph : word_glyphs) {
    const auto offset = std::find(byte_offsets.begin(), byte_offsets.end(),
                                  static_cast<size_t>(glyph.cluster));
    if (offset == byte_offsets.end()) continue;
    const size_t index = static_cast<size_t>(offset - byte_offsets.begin());
    has_contextual_form |= glyph.glyph_id != isolated_glyphs[index];
  }
  check(has_contextual_form,
        "Arabic word shaping uses contextual joining forms");
}

void check_complete_paragraph_slice(plainroot_render_text_context* context) {
  constexpr std::string_view paragraph =
      "abc (\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d) xyz";
  constexpr std::string_view item = "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d";
  const size_t item_offset = paragraph.find(item);
  check(item_offset != std::string_view::npos,
        "locates a Hebrew item inside its full paragraph");
  if (item_offset == std::string_view::npos)
    return;

  auto reference = create_layout(context, std::string(paragraph),
                                 PLAINROOT_RENDER_TEXT_LTR, "he");
  auto slice = create_complete_context_layout(
      context, paragraph, item, item_offset, PLAINROOT_RENDER_TEXT_LTR,
      PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO);
  auto line_break_context = create_complete_context_layout(
      context, "abc\nxyz", "abc", 0, PLAINROOT_RENDER_TEXT_LTR,
      PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO);
  check(line_break_context == nullptr,
        "rejects line breaks in a complete paragraph context");
  check(reference != nullptr && slice != nullptr,
        "layouts a bounded item with its complete mixed-direction paragraph");
  if (!reference || !slice)
    return;

  const auto reference_glyphs = get_glyphs(reference.get());
  const auto slice_glyphs = get_glyphs(slice.get());
  std::vector<plainroot_render_text_glyph_v1> expected;
  for (const auto& glyph : reference_glyphs) {
    if (glyph.cluster >= item_offset &&
        glyph.cluster < item_offset + item.size())
      expected.push_back(glyph);
  }
  check(!expected.empty() && expected.size() == slice_glyphs.size(),
        "slice and full-paragraph layout contain the same Hebrew glyph count");
  if (expected.size() != slice_glyphs.size())
    return;

  float reference_left = std::numeric_limits<float>::infinity();
  float slice_left = std::numeric_limits<float>::infinity();
  for (const auto& glyph : expected)
    reference_left =
        std::min(reference_left, std::min(glyph.x, glyph.x + glyph.advance_x));
  for (const auto& glyph : slice_glyphs)
    slice_left =
        std::min(slice_left, std::min(glyph.x, glyph.x + glyph.advance_x));
  for (size_t index = 0; index < expected.size(); ++index) {
    check(slice_glyphs[index].glyph_id == expected[index].glyph_id &&
              slice_glyphs[index].cluster + item_offset ==
                  expected[index].cluster,
          "complete-context slice preserves glyph identity and source offset");
    check(std::abs((slice_glyphs[index].x - slice_left) -
                   (expected[index].x - reference_left)) < 0.05F &&
              std::abs(slice_glyphs[index].advance_x -
                       expected[index].advance_x) < 0.05F,
          "complete-context slice preserves local visual positions");
  }

  constexpr std::string_view ltr_paragraph = "Plainroot";
  auto ltr_reference = create_layout(
      context, std::string(ltr_paragraph), PLAINROOT_RENDER_TEXT_LTR, "en");
  auto ltr_auto = create_complete_context_layout(
      context, ltr_paragraph, ltr_paragraph, 0, PLAINROOT_RENDER_TEXT_RTL,
      PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO);
  check(ltr_reference != nullptr && ltr_auto != nullptr,
        "AUTO paragraph direction overrides a different fallback direction");
  if (ltr_reference && ltr_auto) {
    const auto reference_ltr_glyphs = get_glyphs(ltr_reference.get());
    const auto auto_ltr_glyphs = get_glyphs(ltr_auto.get());
    check(reference_ltr_glyphs.size() == auto_ltr_glyphs.size(),
          "AUTO direction preserves LTR glyph count");
    for (size_t index = 0;
         index < std::min(reference_ltr_glyphs.size(), auto_ltr_glyphs.size());
         ++index) {
      check(reference_ltr_glyphs[index].glyph_id ==
                    auto_ltr_glyphs[index].glyph_id &&
                reference_ltr_glyphs[index].cluster ==
                    auto_ltr_glyphs[index].cluster &&
                std::abs(reference_ltr_glyphs[index].x -
                         auto_ltr_glyphs[index].x) < 0.05F,
            "AUTO direction shapes in paragraph-resolved LTR order");
    }
  }
}

void check_large_complete_paragraph_slice(
    plainroot_render_text_context* context) {
  constexpr std::string_view alef = "\xd8\xa7";
  std::string paragraph;
  paragraph.reserve(220 * 1024);
  for (size_t index = 0; index < 112'640; ++index)
    paragraph.append(alef);
  paragraph.append(" \xd8\xa8 12.3% \xd8\xaa");
  constexpr std::string_view item = "12.";
  const size_t item_offset = paragraph.find(item);
  check(item_offset != std::string::npos,
        "locates the item in the large complete paragraph");
  if (item_offset == std::string::npos) return;

  auto reference = create_layout(context, paragraph, PLAINROOT_RENDER_TEXT_RTL,
                                 "ar");
  auto slice = create_complete_context_layout(
      context, paragraph, item, item_offset, PLAINROOT_RENDER_TEXT_RTL,
      PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO);
  check(reference != nullptr && slice != nullptr,
        "layouts a bounded slice with a complete paragraph over 160 KiB");
  if (!reference || !slice) return;

  const auto expected_all = get_glyphs(reference.get());
  const auto actual = get_glyphs(slice.get());
  std::vector<plainroot_render_text_glyph_v1> expected;
  for (const auto& glyph : expected_all) {
    if (glyph.cluster >= item_offset &&
        glyph.cluster < item_offset + item.size())
      expected.push_back(glyph);
  }
  check(actual.size() == expected.size(),
        "large paragraph slice retains the same visible glyphs");
  if (actual.size() != expected.size() || actual.empty()) return;

  float expected_left = expected.front().x;
  for (const auto& glyph : expected)
    expected_left = std::min(expected_left, glyph.x);
  for (size_t index = 0; index < actual.size(); ++index) {
    check(actual[index].glyph_id == expected[index].glyph_id &&
              actual[index].cluster ==
                  expected[index].cluster - item_offset &&
              std::abs(actual[index].advance_x -
                       expected[index].advance_x) < 0.1F &&
              std::abs(actual[index].x -
                       (expected[index].x - expected_left)) < 0.1F,
          "large paragraph window matches full-paragraph bidi glyph data");
  }

  std::string oversized(
      PLAINROOT_RENDER_TEXT_COMPLETE_PARAGRAPH_MAX_BYTES_V1 + 1, 'a');
  check(!create_complete_context_layout(
             context, oversized, std::string_view(oversized).substr(0, 1), 0,
             PLAINROOT_RENDER_TEXT_LTR,
             PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO),
        "rejects complete paragraph context above its explicit byte bound");
}

void check_wrapped_rtl_paragraph(plainroot_render_text_context* context,
                                 std::string_view logical_text,
                                 const std::string& first_line,
                                 const std::string& second_line) {
  auto measure = create_layout(context, first_line, PLAINROOT_RENDER_TEXT_LTR, "en");
  plainroot_render_text_metrics_v1 metrics{};
  metrics.struct_size = sizeof(metrics);
  if (!measure || !plainroot_render_text_layout_metrics_v1(measure.get(), &metrics)) {
    check(false, "measures a line for the paragraph wrap test");
    return;
  }
  plainroot_render_text_paragraph_options_v1 options{};
  options.struct_size = sizeof(options);
  options.max_width = metrics.advance_x + 1;
  options.font_size = 24.0F;
  options.direction = PLAINROOT_RENDER_TEXT_RTL;
  options.language = "en";
  const plainroot_render_text_run_v1 run{sizeof(run), logical_text.data(),
                                         static_cast<uint32_t>(logical_text.size())};
  const std::unique_ptr<plainroot_render_text_paragraph_layout,
      decltype(&plainroot_render_text_paragraph_layout_destroy)> paragraph(
          plainroot_render_text_paragraph_layout_create_v1(context, &options, &run, 1),
          plainroot_render_text_paragraph_layout_destroy);
  plainroot_render_text_paragraph_metrics_v1 paragraph_metrics{};
  paragraph_metrics.struct_size = sizeof(paragraph_metrics);
  if (!paragraph || !plainroot_render_text_paragraph_layout_metrics_v1(paragraph.get(),
          &paragraph_metrics) || paragraph_metrics.line_count != 2) {
    check(false, "the RTL paragraph wraps onto the two expected lines");
    return;
  }
  std::array<std::string, 2> visual_lines;
  for (size_t index = 0; index < paragraph_metrics.fragment_count; ++index) {
    plainroot_render_text_paragraph_fragment_v1 fragment{};
    fragment.struct_size = sizeof(fragment);
    if (!plainroot_render_text_paragraph_layout_fragment_v1(paragraph.get(), index, &fragment) ||
        fragment.run_index != 0 || fragment.source_offset > logical_text.size() ||
        fragment.source_length > logical_text.size() - fragment.source_offset ||
        fragment.line_index >= visual_lines.size() || !fragment.layout) {
      check(false, "each visual fragment identifies its source bytes and line");
      return;
    }
    const auto glyphs = get_glyphs(fragment.layout);
    for (const auto& glyph : glyphs) {
      if (glyph.cluster >= fragment.source_length) {
        check(false, "every fragment glyph cluster is in the fragment's source range");
        return;
      }
      visual_lines[fragment.line_index] += logical_text[fragment.source_offset + glyph.cluster];
    }
  }
  if (visual_lines != std::array{first_line, second_line}) {
    std::cerr << "Visual lines: [" << visual_lines[0] << "] [" << visual_lines[1] << "]\n";
    check(false, "the visual glyph order follows the directional runs across the wrap");
  }
}

void check_content_paragraph_directions(plainroot_render_text_context* context) {
  constexpr std::string_view source = "First.\r\nאבג.\r\n\r\n123.\nمرحبا.\nLast.";
  constexpr std::array expected{PLAINROOT_RENDER_TEXT_LTR, PLAINROOT_RENDER_TEXT_RTL,
      PLAINROOT_RENDER_TEXT_RTL, PLAINROOT_RENDER_TEXT_RTL, PLAINROOT_RENDER_TEXT_RTL,
      PLAINROOT_RENDER_TEXT_LTR};
  plainroot_render_text_paragraph_options_v1 options{};
  options.struct_size = sizeof(options);
  options.max_width = 200;
  options.font_size = 24;
  const plainroot_render_text_run_v1 run{sizeof(run), source.data(),
      static_cast<uint32_t>(source.size())};
  using Paragraph = std::unique_ptr<plainroot_render_text_paragraph_layout,
      decltype(&plainroot_render_text_paragraph_layout_destroy)>;
  for (const uint32_t direction : {static_cast<uint32_t>(PLAINROOT_RENDER_TEXT_PARAGRAPH_DEFAULT_RTL),
                                   static_cast<uint32_t>(PLAINROOT_RENDER_TEXT_RTL)}) {
    options.direction = direction;
    Paragraph paragraph(plainroot_render_text_paragraph_layout_create_v1(context, &options, &run, 1),
                        plainroot_render_text_paragraph_layout_destroy);
    plainroot_render_text_paragraph_metrics_v1 metrics{};
    metrics.struct_size = sizeof(metrics);
    if (!paragraph || !plainroot_render_text_paragraph_layout_metrics_v1(paragraph.get(), &metrics) ||
        metrics.line_count != expected.size()) {
      check(false, "preserves CRLF and blank lines inside the styled text");
      return;
    }
    const bool automatic = direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DEFAULT_RTL;
    for (size_t index = 0; index < expected.size(); ++index) {
      const uint32_t want = automatic ? expected[index] : PLAINROOT_RENDER_TEXT_RTL;
      check(plainroot_render_text_paragraph_layout_line_direction_v1(paragraph.get(), index) == want,
            "resolves the direction of each paragraph and respects a forced direction");
    }
    check(plainroot_render_text_paragraph_layout_line_direction_v1(paragraph.get(), expected.size()) == 0,
          "an out of range line has no direction");
    std::array<float, expected.size()> first_x{};
    first_x.fill(-1.0F);
    std::array<std::string, expected.size()> glyphs;
    for (size_t index = 0; index < metrics.fragment_count; ++index) {
      plainroot_render_text_paragraph_fragment_v1 fragment{};
      fragment.struct_size = sizeof(fragment);
      if (!plainroot_render_text_paragraph_layout_fragment_v1(paragraph.get(), index, &fragment) ||
          fragment.line_index >= expected.size()) {
        check(false, "reads shaped fragments for the expected lines");
        return;
      }
      auto& x = first_x[fragment.line_index];
      if (x < 0) x = fragment.x;
      auto& line = glyphs[fragment.line_index];
      for (size_t glyph_index = 0; glyph_index < plainroot_render_text_layout_glyph_count(fragment.layout);
           ++glyph_index) {
        plainroot_render_text_glyph_v1 glyph{};
        glyph.struct_size = sizeof(glyph);
        if (plainroot_render_text_layout_glyph_v1(fragment.layout, glyph_index, &glyph) &&
            fragment.source_offset + glyph.cluster < source.size())
          line += source[fragment.source_offset + glyph.cluster];
      }
    }
    if (automatic) {
      check(glyphs.front() == "First." && glyphs.back() == "Last." &&
                glyphs[1].starts_with('.') && glyphs[4].starts_with('.') &&
                first_x.front() == 0.0F && first_x[1] > 0.0F,
            "places the period and text origin using the line's content direction");
    } else {
      check(glyphs.front() == ".First" && first_x.front() > 0.0F,
            "maintains existing forced RTL text placement");
    }
  }
}

void check_invalid_paragraph(plainroot_render_text_context* context) {
  plainroot_render_text_paragraph_options_v1 options{};
  options.struct_size = sizeof(options);
  options.font_size = 24.0F;
  options.direction = PLAINROOT_RENDER_TEXT_RTL;
  const plainroot_render_text_run_v1 invalid{sizeof(invalid), "\xc0\x8a", 2};
  auto* paragraph = plainroot_render_text_paragraph_layout_create_v1(context, &options, &invalid, 1);
  check(paragraph == nullptr, "rejects an overlong UTF-8 sequence before processing a line break");
  plainroot_render_text_paragraph_layout_destroy(paragraph);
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

  check_arabic_joining(context.get());
  check_complete_paragraph_slice(context.get());
  check_large_complete_paragraph_slice(context.get());
  check_mixed_direction(context.get(), "مرحبا PlainrootDE 123", "ar",
                        "creates a mixed Arabic and Latin layout");
  check_mixed_direction(context.get(), "שלום PlainrootDE 123", "he",
                        "creates a mixed Hebrew and Latin layout");
  check_wrapped_rtl_paragraph(context.get(), "wide one two three four.",
                              "wide one two", ".three four");
  check_wrapped_rtl_paragraph(context.get(), "one two three ; four six",
                              "one two three ;", "four six");
  check_content_paragraph_directions(context.get());
  check_invalid_paragraph(context.get());
  return failures == 0 ? 0 : 1;
}
