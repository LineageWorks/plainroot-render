#include <plainroot/render/text.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace {

struct ContextDeleter {
  void operator()(plainroot_render_text_context *value) const {
    plainroot_render_text_context_destroy(value);
  }
};

struct ParagraphDeleter {
  void operator()(plainroot_render_text_visual_paragraph_v1 *value) const {
    plainroot_render_text_visual_paragraph_destroy_v1(value);
  }
};

struct LayoutDeleter {
  void operator()(plainroot_render_text_layout *value) const {
    plainroot_render_text_layout_destroy(value);
  }
};

using Context = std::unique_ptr<plainroot_render_text_context, ContextDeleter>;
using Paragraph = std::unique_ptr<plainroot_render_text_visual_paragraph_v1,
                                  ParagraphDeleter>;
using Layout = std::unique_ptr<plainroot_render_text_layout, LayoutDeleter>;

int failures = 0;

void check(bool condition, const char *message) {
  if (condition)
    return;
  std::cerr << "FAIL: " << message << '\n';
  ++failures;
}

std::string load_font() {
  const char *configured = std::getenv("PLAINROOT_RENDER_TEST_FONT");
  const std::string paths[] = {
      configured == nullptr ? "" : configured,
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/TTF/DejaVuSans.ttf",
      "/usr/local/share/fonts/DejaVuSans.ttf",
  };
  for (const auto &path : paths) {
    if (path.empty())
      continue;
    std::ifstream input(path, std::ios::binary);
    if (!input)
      continue;
    std::string bytes{std::istreambuf_iterator<char>(input),
                      std::istreambuf_iterator<char>()};
    if (!bytes.empty())
      return bytes;
  }
  return {};
}

Context create_context(const std::string &font) {
  plainroot_render_text_context_options_v1 options{};
  options.struct_size = sizeof(options);
  options.font_data = font.data();
  options.font_data_size = font.size();
  return Context(plainroot_render_text_context_create_v1(&options));
}

bool layouts_match_range_after_translation(
    plainroot_render_text_layout *range, plainroot_render_text_layout *complete,
    std::uint32_t source_start, std::uint32_t source_end,
    bool include_boundary_carets) {
  if (range == nullptr || complete == nullptr || source_start >= source_end)
    return false;
  std::vector<plainroot_render_text_glyph_v1> range_glyphs;
  std::vector<plainroot_render_text_glyph_v1> complete_glyphs;
  for (std::size_t index = 0;
       index < plainroot_render_text_layout_glyph_count(range); ++index) {
    plainroot_render_text_glyph_v1 glyph{};
    glyph.struct_size = sizeof(glyph);
    if (!plainroot_render_text_layout_glyph_v1(range, index, &glyph))
      return false;
    range_glyphs.push_back(glyph);
  }
  for (std::size_t index = 0;
       index < plainroot_render_text_layout_glyph_count(complete); ++index) {
    plainroot_render_text_glyph_v1 glyph{};
    glyph.struct_size = sizeof(glyph);
    if (!plainroot_render_text_layout_glyph_v1(complete, index, &glyph))
      return false;
    if (glyph.cluster >= source_start && glyph.cluster < source_end)
      complete_glyphs.push_back(glyph);
  }
  if (range_glyphs.empty() || range_glyphs.size() != complete_glyphs.size()) {
    std::cerr << "glyph count differs: " << range_glyphs.size() << "/"
              << complete_glyphs.size() << '\n';
    return false;
  }

  const float translation = range_glyphs.front().x - complete_glyphs.front().x;
  for (std::size_t index = 0; index < range_glyphs.size(); ++index) {
    const auto &a = range_glyphs[index];
    const auto &b = complete_glyphs[index];
    if (a.glyph_id != b.glyph_id || a.cluster != b.cluster - source_start ||
        std::abs(a.x - (b.x + translation)) >= 0.5F ||
        std::abs(a.advance_x - b.advance_x) >= 0.1F) {
      std::cerr << "glyph mismatch at " << index << " cluster=" << a.cluster
                << "/" << b.cluster - source_start << " x=" << a.x << "/"
                << b.x + translation << '\n';
      return false;
    }
  }

  using Caret = std::tuple<std::uint32_t, std::uint32_t, float>;
  std::vector<Caret> range_carets;
  std::vector<Caret> complete_carets;
  for (std::size_t index = 0;
       index < plainroot_render_text_layout_caret_stop_count_v1(range);
       ++index) {
    plainroot_render_text_caret_stop_v1 stop{};
    stop.struct_size = sizeof(stop);
    if (!plainroot_render_text_layout_caret_stop_v1(range, index, &stop))
      return false;
    if (!include_boundary_carets &&
        (stop.utf8_offset == 0 ||
         stop.utf8_offset == source_end - source_start))
      continue;
    range_carets.emplace_back(stop.utf8_offset, stop.affinity, stop.x);
  }
  for (std::size_t index = 0;
       index < plainroot_render_text_layout_caret_stop_count_v1(complete);
       ++index) {
    plainroot_render_text_caret_stop_v1 stop{};
    stop.struct_size = sizeof(stop);
    if (!plainroot_render_text_layout_caret_stop_v1(complete, index, &stop))
      return false;
    const bool selected =
        include_boundary_carets
            ? stop.utf8_offset >= source_start && stop.utf8_offset <= source_end
            : stop.utf8_offset > source_start && stop.utf8_offset < source_end;
    if (selected)
      complete_carets.emplace_back(stop.utf8_offset - source_start,
                                   stop.affinity, stop.x);
  }
  const auto order = [](const Caret &a, const Caret &b) {
    return std::tie(std::get<0>(a), std::get<1>(a), std::get<2>(a)) <
           std::tie(std::get<0>(b), std::get<1>(b), std::get<2>(b));
  };
  std::sort(range_carets.begin(), range_carets.end(), order);
  std::sort(complete_carets.begin(), complete_carets.end(), order);
  if (range_carets.size() != complete_carets.size())
    return false;
  for (std::size_t index = 0; index < range_carets.size(); ++index) {
    if (std::get<0>(range_carets[index]) !=
            std::get<0>(complete_carets[index]) ||
        std::get<1>(range_carets[index]) !=
            std::get<1>(complete_carets[index]) ||
        std::abs(std::get<2>(range_carets[index]) -
                 (std::get<2>(complete_carets[index]) + translation)) >= 0.5F)
      return false;
  }
  return true;
}

} // namespace

int main() {
  const std::string font = load_font();
  if (font.empty()) {
    std::cerr << "SKIP: no test font was found\n";
    return 77;
  }
  Context context = create_context(font);
  check(context != nullptr, "creates a text context");
  if (context == nullptr)
    return 1;

  constexpr std::size_t window_bytes = 6 * 1024;
  constexpr std::string_view alef = "\xd8\xa7";
  constexpr std::string_view prefix = "\xd8\xa8 12.";
  constexpr std::string_view mixed_tail =
      "3% \xd8\xaa 45, \xd8\xab - 67! \xd9\xa6\xd9\xa7 ";
  constexpr std::uint64_t document_base = 128;
  const std::size_t filler_bytes = window_bytes - prefix.size();
  std::string mixed_paragraph;
  mixed_paragraph.reserve(220 * 1024);
  for (std::size_t index = 0; index < filler_bytes / alef.size(); ++index)
    mixed_paragraph.append(alef);
  mixed_paragraph.append(prefix);
  mixed_paragraph.append(mixed_tail);
  while (mixed_paragraph.size() < 220 * 1024)
    mixed_paragraph.append(alef);
  const std::string_view mixed_slice(mixed_paragraph.data(), window_bytes);

  plainroot_render_text_layout_options_v1 mixed_options{};
  mixed_options.struct_size = sizeof(mixed_options);
  mixed_options.utf8 = mixed_paragraph.data();
  mixed_options.utf8_length =
      static_cast<std::uint32_t>(mixed_paragraph.size());
  mixed_options.font_size = 18.0F;
  mixed_options.direction = PLAINROOT_RENDER_TEXT_RTL;
  mixed_options.script_tag = PLAINROOT_RENDER_TEXT_TAG('A', 'r', 'a', 'b');
  mixed_options.language = "ar";
  plainroot_render_text_visual_paragraph_options_v2 analysis_options{};
  analysis_options.struct_size = sizeof(analysis_options);
  analysis_options.base.struct_size = sizeof(analysis_options.base);
  analysis_options.base.paragraph = mixed_options;
  analysis_options.base.document_byte_base = document_base;
  analysis_options.base.scratch_budget_bytes = 64 * 1024 * 1024;
  analysis_options.paragraph_direction =
      PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO;
  Paragraph analysis(plainroot_render_text_visual_paragraph_create_v2(
      context.get(), &analysis_options));

  plainroot_render_text_visual_paragraph_range_layout_options_v2
      range_options{};
  range_options.struct_size = sizeof(range_options);
  range_options.document_byte_start = document_base;
  range_options.document_byte_end = document_base + mixed_slice.size();
  range_options.output_budget_bytes = 4 * 1024 * 1024;
  range_options.additional_shape_input_budget_bytes = 0;
  Layout mixed_under_budget(
      plainroot_render_text_visual_paragraph_create_range_layout_v2(
          analysis.get(), &range_options));
  range_options.additional_shape_input_budget_bytes = 512 * 1024;
  Layout range(plainroot_render_text_visual_paragraph_create_range_layout_v2(
      analysis.get(), &range_options));

  plainroot_render_text_layout_options_v7 complete_options{};
  complete_options.struct_size = sizeof(complete_options);
  complete_options.base.struct_size = sizeof(complete_options.base);
  complete_options.base.base = mixed_options;
  complete_options.base.font_weight = 400.0F;
  complete_options.paragraph_utf8 = mixed_paragraph.data();
  complete_options.paragraph_utf8_length =
      static_cast<std::uint32_t>(mixed_paragraph.size());
  complete_options.paragraph_direction =
      PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO;
  Layout complete(
      plainroot_render_text_layout_create_v7(context.get(), &complete_options));
  check(analysis != nullptr && range != nullptr && complete != nullptr,
        "analyzes and lays out a 6 KiB range from a 220 KiB mixed paragraph");
  check(mixed_under_budget == nullptr, "rejects partial-run shaping when the "
                                       "additional input budget is exhausted");
  check(analysis != nullptr && range != nullptr && complete != nullptr &&
            layouts_match_range_after_translation(
                range.get(), complete.get(), 0,
                static_cast<std::uint32_t>(mixed_slice.size()), false),
        "range preserves mixed-direction glyph gaps and interior caret "
        "positions");

  const std::string nested_paragraph =
      "abc \xd7\x90\xd7\x91 12 [\xd7\x92\xd7\x93] 34 xyz \xd7\x94";
  const std::string_view nested_slice(nested_paragraph.data(), 6);
  auto nested_options = analysis_options;
  nested_options.base.paragraph.utf8 = nested_paragraph.data();
  nested_options.base.paragraph.utf8_length =
      static_cast<std::uint32_t>(nested_paragraph.size());
  nested_options.base.paragraph.direction = PLAINROOT_RENDER_TEXT_LTR;
  nested_options.base.paragraph.script_tag = 0;
  nested_options.base.paragraph.language = "he";
  Paragraph nested_analysis(plainroot_render_text_visual_paragraph_create_v2(
      context.get(), &nested_options));

  range_options.document_byte_start = document_base;
  range_options.document_byte_end = document_base + nested_slice.size();
  range_options.output_budget_bytes = 4096;
  range_options.additional_shape_input_budget_bytes = 0;
  Layout under_budget(
      plainroot_render_text_visual_paragraph_create_range_layout_v2(
          nested_analysis.get(), &range_options));
  range_options.additional_shape_input_budget_bytes = nested_paragraph.size();
  range_options.output_budget_bytes = nested_slice.size();
  Layout output_under_budget(
      plainroot_render_text_visual_paragraph_create_range_layout_v2(
          nested_analysis.get(), &range_options));
  range_options.output_budget_bytes = 4096;
  Layout nested_range(
      plainroot_render_text_visual_paragraph_create_range_layout_v2(
          nested_analysis.get(), &range_options));

  complete_options.base.base = mixed_options;
  complete_options.base.base.utf8 = nested_paragraph.data();
  complete_options.base.base.utf8_length =
      static_cast<std::uint32_t>(nested_paragraph.size());
  complete_options.base.base.direction = PLAINROOT_RENDER_TEXT_LTR;
  complete_options.base.base.script_tag = 0;
  complete_options.base.base.language = "he";
  complete_options.paragraph_utf8 = nested_paragraph.data();
  complete_options.paragraph_utf8_length =
      static_cast<std::uint32_t>(nested_paragraph.size());
  Layout nested_complete(
      plainroot_render_text_layout_create_v7(context.get(), &complete_options));
  check(under_budget == nullptr, "rejects direct full-paragraph work when its "
                                 "additional input budget is exhausted");
  check(output_under_budget == nullptr,
        "rejects retained range output when its output budget is exhausted");
  check(
      nested_range != nullptr && nested_complete != nullptr &&
          layouts_match_range_after_translation(
              nested_range.get(), nested_complete.get(), 0,
              static_cast<std::uint32_t>(nested_slice.size()), true),
      "nested bidi range preserves paragraph positioning and caret affinities");

  return failures == 0 ? 0 : 1;
}
