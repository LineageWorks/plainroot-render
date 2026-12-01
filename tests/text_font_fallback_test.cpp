#include <plainroot/render/text.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>

namespace {

std::string read_font(const char *path) {
  std::ifstream stream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(stream), {}};
}

bool check_layout(const plainroot_render_text_layout *layout,
                  const std::string &primary, const std::string &secondary,
                  std::string_view text, bool rtl, unsigned secondary_start,
                  unsigned secondary_end, bool missing_allowed) {
  const auto count = layout ? plainroot_render_text_layout_glyph_count(layout) : 0;
  if (!count) return false;
  unsigned previous = rtl ? text.size() : 0;
  bool saw_primary = false;
  bool saw_secondary = false;
  for (std::size_t i = 0; i < count; ++i) {
    plainroot_render_text_glyph_v1 glyph{};
    plainroot_render_text_font_v2 face{};
    glyph.struct_size = sizeof(glyph);
    face.struct_size = sizeof(face);
    if (!plainroot_render_text_layout_glyph_v1(layout, i, &glyph) ||
        !plainroot_render_text_layout_glyph_font_v2(layout, i, &face))
      return false;
    const bool use_secondary =
        glyph.cluster >= secondary_start && glyph.cluster < secondary_end;
    const auto &expected = use_secondary ? secondary : primary;
    if ((!missing_allowed && !glyph.glyph_id) || glyph.cluster >= text.size() ||
        (rtl ? glyph.cluster > previous : glyph.cluster < previous) ||
        face.data_size != expected.size() ||
        std::memcmp(face.data, expected.data(), expected.size()) != 0) {
      std::cerr << "Unexpected glyph " << glyph.glyph_id << " at byte "
                << glyph.cluster << " of " << text << '\n';
      return false;
    }
    previous = glyph.cluster;
    saw_primary |= !use_secondary;
    saw_secondary |= use_secondary;
  }
  return ((secondary_start == 0 && secondary_end == text.size()) || saw_primary) &&
         (secondary_start == secondary_end || saw_secondary);
}

bool exercise(const plainroot_render_text_context *context,
              const std::string &primary, const std::string &secondary,
              std::string_view text, bool rtl, unsigned secondary_start,
              unsigned secondary_end, bool missing_allowed = false) {
  plainroot_render_text_layout_options_v1 options{
      sizeof(options), text.data(), static_cast<uint32_t>(text.size()), 16,
      rtl ? PLAINROOT_RENDER_TEXT_RTL : PLAINROOT_RENDER_TEXT_LTR, 0, nullptr};
  std::unique_ptr<plainroot_render_text_layout, decltype(&plainroot_render_text_layout_destroy)> direct(plainroot_render_text_layout_create_v1(context, &options),
                         &plainroot_render_text_layout_destroy);
  plainroot_render_text_visual_paragraph_options_v1 analysis{};
  analysis.struct_size = sizeof(analysis);
  analysis.paragraph = options;
  analysis.scratch_budget_bytes = 1024 * 1024;
  std::unique_ptr<plainroot_render_text_visual_paragraph_v1, decltype(&plainroot_render_text_visual_paragraph_destroy_v1)> paragraph(
      plainroot_render_text_visual_paragraph_create_v1(context, &analysis),
      &plainroot_render_text_visual_paragraph_destroy_v1);
  if (!paragraph) return false;
  plainroot_render_text_visual_paragraph_range_layout_options_v1 range{};
  range.struct_size = sizeof(range);
  range.document_byte_end = text.size();
  range.output_budget_bytes = 16 * 1024;
  std::unique_ptr<plainroot_render_text_layout, decltype(&plainroot_render_text_layout_destroy)> selected(
      plainroot_render_text_visual_paragraph_create_range_layout_v1(paragraph.get(), &range),
      &plainroot_render_text_layout_destroy);
  for (auto *layout : {direct.get(), selected.get()})
    if (!check_layout(layout, primary, secondary, text, rtl,
                      secondary_start, secondary_end, missing_allowed)) return false;
  return true;
}

} // namespace

int main(int argc, char **argv) {
  if (argc != 3) return 1;
  // Original rectangle-outline fixtures have complementary Latin, Hebrew and
  // emoji coverage. Only the secondary face covers the acute and sheva marks.
  const auto primary = read_font(argv[1]);
  const auto secondary = read_font(argv[2]);
  plainroot_render_text_font_source_v1 fonts[] = {
      {sizeof(fonts[0]), primary.data(), primary.size(), 0, nullptr, 0},
      {sizeof(fonts[0]), secondary.data(), secondary.size(), 0, nullptr, 0}};
  plainroot_render_text_context_options_v3 options{sizeof(options), fonts, 2};
  std::unique_ptr<plainroot_render_text_context, decltype(&plainroot_render_text_context_destroy)> context(plainroot_render_text_context_create_v3(&options),
                          &plainroot_render_text_context_destroy);
  if (!context) return 1;
  return exercise(context.get(), primary, secondary, "xa\u0301bax", false, 1, 5) &&
         exercise(context.get(), primary, secondary, "xa\u05B0bax", false, 1, 5) &&
         exercise(context.get(), primary, secondary, "ab", false, 0, 2) &&
         exercise(context.get(), primary, secondary, "גאְבאג", true, 2, 8) &&
         exercise(context.get(), primary, secondary, "x👨‍👩x", false, 1, 12, true) &&
         exercise(context.get(), primary, secondary, "xa\u0302b", false, 4, 5, true)
             ? 0 : 1;
}
