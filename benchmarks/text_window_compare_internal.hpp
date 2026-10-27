#ifndef PLAINROOT_RENDER_TEXT_WINDOW_COMPARE_INTERNAL_HPP
#define PLAINROOT_RENDER_TEXT_WINDOW_COMPARE_INTERNAL_HPP

#include "text_window_prototype.hpp"

#include <plainroot/render/text.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace plainroot::render::prototype::benchmark {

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
using OwnedLayout =
    std::unique_ptr<plainroot_render_text_layout, LayoutDeleter>;

struct Scenario final {
  std::string_view name;
  std::string_view pattern;
  std::uint32_t direction;
  const char *language;
};

struct ExpectedGlyph final {
  plainroot_render_text_glyph_v1 glyph{};
  std::uint32_t paragraph_cluster = 0;
};

struct ActualGlyph final {
  plainroot_render_text_glyph_v1 glyph{};
  std::uint32_t paragraph_cluster = 0;
};

struct Caret final {
  std::uint64_t offset = 0;
  std::uint32_t affinity = 0;
  float x = 0.0F;
};

inline constexpr std::size_t kOutputBudget = 1024 * 1024;
inline constexpr std::size_t kParagraphScratchBudget = 64 * 1024 * 1024;
inline constexpr std::size_t kProgressiveShapingWorkBudget = 8 * 1024 * 1024;
inline constexpr double kFloatTolerance = 0.1;

bool parse_size(std::string_view text, std::size_t *value);
const Scenario *find_scenario(std::string_view name);
std::vector<char> load_font();
Context create_context(const std::vector<char> &font_bytes);
bool query_glyph(const plainroot_render_text_layout *layout, std::size_t index,
                 plainroot_render_text_glyph_v1 *glyph);
bool collect_glyphs(const plainroot_render_text_layout *layout,
                    std::uint32_t paragraph_first, std::uint32_t paragraph_last,
                    std::vector<ExpectedGlyph> *glyphs);
bool nearly_equal(float left, float right);
float coordinate_precision(float width);
bool same_shape(const plainroot_render_text_glyph_v1 &expected,
                const plainroot_render_text_glyph_v1 &actual, float x_delta,
                float position_tolerance);
bool caret_stops(const plainroot_render_text_layout *layout,
                 std::uint32_t byte_base, std::uint32_t first,
                 std::uint32_t last, float x_delta, bool apply_delta,
                 std::vector<Caret> *stops);
bool caret_less(const Caret &left, const Caret &right);
void coalesce_float_duplicate_stops(std::vector<Caret> *stops,
                                    float position_tolerance);

bool compare_visual_window(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    const plainroot_render_text_layout *reference, std::uint64_t document_base,
    std::uint32_t anchor_offset, std::uint32_t anchor_affinity, float anchor_x,
    float extent_before, float extent_after, float position_tolerance,
    std::size_t source_bytes, std::string_view scenario_name,
    std::string_view position_name, bool progressive = false);

} // namespace plainroot::render::prototype::benchmark

#endif
