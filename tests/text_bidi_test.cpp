#include <plainroot/render/text.h>

#include <algorithm>
#include <array>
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
  check_mixed_direction(context.get(), "مرحبا PlainrootDE 123", "ar",
                        "creates a mixed Arabic and Latin layout");
  check_mixed_direction(context.get(), "שלום PlainrootDE 123", "he",
                        "creates a mixed Hebrew and Latin layout");
  return failures == 0 ? 0 : 1;
}
