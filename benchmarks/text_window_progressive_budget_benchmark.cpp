#include "text_window_compare_internal.hpp"
#include "text_window_progressive_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <tuple>
#include <vector>

namespace {

using namespace plainroot::render::prototype;
using namespace plainroot::render::prototype::benchmark;

constexpr std::size_t kSourceBytes = 64 * 1024;
constexpr std::uint64_t kDocumentByteBase = 8192;
constexpr float kExtentBefore = 960.0F;
constexpr float kExtentAfter = 960.0F;
constexpr std::size_t kMinimumRunsBeforeFallback = 2;

std::vector<char> load_fallback_font() {
  std::vector<std::string> paths;
  if (const char *configured =
          std::getenv("PLAINROOT_RENDER_FALLBACK_TEST_FONT"))
    paths.emplace_back(configured);
  paths.emplace_back(
      "/usr/share/fonts/adobe-source-han-sans/SourceHanSansJP-Regular.otf");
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

enum class BudgetKind { shaping_work, output, scratch };

std::size_t budget_value(BudgetKind kind,
                         const ProgressiveWindowResult &result) {
  switch (kind) {
  case BudgetKind::shaping_work:
    return result.shaped_source_bytes;
  case BudgetKind::output:
    return result.window.output_bytes_estimate;
  case BudgetKind::scratch:
    return result.window.paragraph_scratch_bytes_estimate;
  }
  return 0;
}

ProgressiveWindowResult
shape_with_budget(const plainroot_render_text_context *context,
                  const plainroot_render_text_layout_options_v1 *options,
                  std::size_t anchor_local, BudgetKind kind,
                  std::size_t budget) {
  const std::size_t work_budget =
      kind == BudgetKind::shaping_work ? budget : kProgressiveShapingWorkBudget;
  const std::size_t output_budget =
      kind == BudgetKind::output ? budget : kOutputBudget;
  const std::size_t scratch_budget =
      kind == BudgetKind::scratch ? budget : kParagraphScratchBudget;
  return shape_progressive_visual_window(
      context, options, kDocumentByteBase, kDocumentByteBase + anchor_local,
      PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING, kExtentBefore, kExtentAfter,
      output_budget, scratch_budget, work_budget);
}

bool has_no_partial_output(const ProgressiveWindowResult &result) {
  return result.window.fragments.empty() && result.window.carets.empty() &&
         result.window.glyph_count == 0 &&
         result.window.output_bytes_estimate == 0;
}

struct GlyphRecord final {
  std::uint32_t cluster = 0;
  std::uint32_t glyph_id = 0;
  std::uint64_t font_id = 0;
  float x = 0.0F;
  float y = 0.0F;
  float advance_x = 0.0F;
  float advance_y = 0.0F;
};

bool fallback_window_matches_full_layout(
    const plainroot_render_text_layout *full,
    const VisualWindowResult &window, std::uint64_t document_byte_base,
    std::size_t anchor_local) {
  if (full == nullptr || window.status != Status::ok ||
      window.fragments.empty())
    return false;

  float anchor_x = 0.0F;
  bool found_anchor = false;
  const auto caret_count =
      plainroot_render_text_layout_caret_stop_count_v1(full);
  for (std::size_t index = 0; index < caret_count; ++index) {
    plainroot_render_text_caret_stop_v1 caret{};
    caret.struct_size = sizeof(caret);
    if (!plainroot_render_text_layout_caret_stop_v1(full, index, &caret))
      return false;
    if (caret.utf8_offset == anchor_local &&
        caret.affinity == PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING) {
      anchor_x = caret.x;
      found_anchor = true;
      break;
    }
  }
  if (!found_anchor)
    return false;

  std::vector<GlyphRecord> expected;
  std::vector<GlyphRecord> actual;
  const auto full_count = plainroot_render_text_layout_glyph_count(full);
  expected.reserve(full_count);
  for (std::size_t index = 0; index < full_count; ++index) {
    plainroot_render_text_glyph_v1 glyph{};
    plainroot_render_text_font_v2 font{};
    glyph.struct_size = sizeof(glyph);
    font.struct_size = sizeof(font);
    if (!plainroot_render_text_layout_glyph_v1(full, index, &glyph) ||
        !plainroot_render_text_layout_glyph_font_v2(full, index, &font))
      return false;
    expected.push_back({glyph.cluster, glyph.glyph_id, font.font_id,
                        glyph.x - anchor_x, glyph.y, glyph.advance_x,
                        glyph.advance_y});
  }

  for (const auto &fragment : window.fragments) {
    const auto count =
        plainroot_render_text_layout_glyph_count(fragment.layout.get());
    actual.reserve(actual.size() + count);
    if (fragment.document_byte_start < document_byte_base)
      return false;
    const auto fragment_base = static_cast<std::uint32_t>(
        fragment.document_byte_start - document_byte_base);
    for (std::size_t index = 0; index < count; ++index) {
      plainroot_render_text_glyph_v1 glyph{};
      plainroot_render_text_font_v2 font{};
      glyph.struct_size = sizeof(glyph);
      font.struct_size = sizeof(font);
      if (!plainroot_render_text_layout_glyph_v1(fragment.layout.get(), index,
                                                 &glyph) ||
          !plainroot_render_text_layout_glyph_font_v2(fragment.layout.get(),
                                                      index, &font))
        return false;
      actual.push_back({fragment_base + glyph.cluster, glyph.glyph_id,
                        font.font_id, glyph.x, glyph.y, glyph.advance_x,
                        glyph.advance_y});
    }
  }

  const auto order = [](const GlyphRecord &left, const GlyphRecord &right) {
    return std::tie(left.cluster, left.glyph_id, left.x, left.font_id) <
           std::tie(right.cluster, right.glyph_id, right.x, right.font_id);
  };
  std::sort(expected.begin(), expected.end(), order);
  std::sort(actual.begin(), actual.end(), order);
  if (actual.size() != expected.size())
    return false;
  constexpr float tolerance = 0.1F;
  for (std::size_t index = 0; index < expected.size(); ++index) {
    const auto &a = expected[index];
    const auto &b = actual[index];
    if (a.cluster != b.cluster || a.glyph_id != b.glyph_id ||
        a.font_id != b.font_id || std::abs(a.x - b.x) > tolerance ||
        std::abs(a.y - b.y) > tolerance ||
        std::abs(a.advance_x - b.advance_x) > tolerance ||
        std::abs(a.advance_y - b.advance_y) > tolerance)
      return false;
  }
  return true;
}

bool find_partial_work_then_fallback(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options,
    std::size_t anchor_local, BudgetKind kind,
    const ProgressiveWindowResult &complete, const char *label) {
  const std::size_t complete_budget = budget_value(kind, complete);
  if (complete_budget < 2) {
    std::cerr << label << " baseline budget is too small to probe\n";
    return false;
  }

  std::size_t low = 1;
  std::size_t high = complete_budget - 1;
  while (low <= high) {
    const std::size_t budget = low + (high - low) / 2;
    const auto result =
        shape_with_budget(context, options, anchor_local, kind, budget);
    if (result.window.status == Status::resource_limit) {
      if (!has_no_partial_output(result)) {
        std::cerr << label
                  << " resource-limit result retained partial output\n";
        return false;
      }
      if (result.visual_runs_shaped >= kMinimumRunsBeforeFallback) {
        std::cout << "fallback=" << label << " budget=" << budget
                  << " completed_visual_runs=" << result.visual_runs_shaped
                  << " shaped_source_bytes=" << result.shaped_source_bytes
                  << " partial_output=none\n";
        return true;
      }
      low = budget + 1;
      continue;
    }
    if (result.window.status == Status::ok) {
      if (budget == 0)
        break;
      high = budget - 1;
      continue;
    }
    std::cerr << label << " probe failed with status "
              << static_cast<int>(result.window.status) << '\n';
    return false;
  }

  std::cerr << label
            << " could not find a fallback after shaping multiple runs\n";
  return false;
}

bool verify_multi_font_fallback(const std::vector<char> &primary_font_bytes) {
  const auto fallback_font_bytes = load_fallback_font();
  if (fallback_font_bytes.empty()) {
    std::cerr << "could not load Source Han fallback font; set "
                 "PLAINROOT_RENDER_FALLBACK_TEST_FONT\n";
    return false;
  }

  plainroot_render_text_font_source_v1 fonts[2]{};
  fonts[0].struct_size = sizeof(fonts[0]);
  fonts[0].font_data = primary_font_bytes.data();
  fonts[0].font_data_size = primary_font_bytes.size();
  fonts[1].struct_size = sizeof(fonts[1]);
  fonts[1].font_data = fallback_font_bytes.data();
  fonts[1].font_data_size = fallback_font_bytes.size();
  plainroot_render_text_context_options_v3 context_options{};
  context_options.struct_size = sizeof(context_options);
  context_options.fonts = fonts;
  context_options.font_count = 2;
  Context context(plainroot_render_text_context_create_v3(&context_options));
  if (!context) {
    std::cerr << "could not create multi-font text context\n";
    return false;
  }

  constexpr char fallback_text[] = "A \xe6\xbc\xa2";
  plainroot_render_text_layout_options_v1 options{};
  options.struct_size = sizeof(options);
  options.utf8 = fallback_text;
  options.utf8_length = sizeof(fallback_text) - 1;
  options.font_size = 16.0F;
  options.direction = PLAINROOT_RENDER_TEXT_LTR;
  options.language = "en";
  Layout complete(
      plainroot_render_text_layout_create_v1(context.get(), &options));
  if (!complete) {
    std::cerr << "full layout failed with a primary/fallback font set\n";
    return false;
  }

  plainroot_render_text_font_v2 primary{};
  primary.struct_size = sizeof(primary);
  if (!plainroot_render_text_layout_font_v2(complete.get(), &primary)) {
    std::cerr << "could not query the primary font identity\n";
    return false;
  }
  bool used_fallback_font = false;
  for (std::size_t index = 0;
       index < plainroot_render_text_layout_glyph_count(complete.get());
       ++index) {
    plainroot_render_text_glyph_v1 glyph{};
    glyph.struct_size = sizeof(glyph);
    plainroot_render_text_font_v2 font{};
    font.struct_size = sizeof(font);
    if (!plainroot_render_text_layout_glyph_v1(complete.get(), index, &glyph) ||
        !plainroot_render_text_layout_glyph_font_v2(complete.get(), index,
                                                    &font)) {
      std::cerr << "could not inspect fallback glyph ownership\n";
      return false;
    }
    if (glyph.cluster >= 2 && font.font_id != primary.font_id)
      used_fallback_font = true;
  }
  if (!used_fallback_font) {
    std::cerr << "CJK sample did not select the configured fallback face\n";
    return false;
  }

  constexpr std::uint64_t fallback_document_base = 16384;
  const auto verify_window_case = [&](const char *name, const std::string &text,
                                      std::uint32_t direction,
                                      const char *language) {
    options.utf8 = text.data();
    options.utf8_length = static_cast<std::uint32_t>(text.size());
    options.direction = direction;
    options.language = language;
    Layout reference(
        plainroot_render_text_layout_create_v1(context.get(), &options));
    if (!reference) {
      std::cerr << name << " full layout failed\n";
      return false;
    }
    const auto progressive = shape_progressive_visual_window(
        context.get(), &options, fallback_document_base, fallback_document_base,
        PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING, 1024.0F, 1024.0F,
        kOutputBudget, kParagraphScratchBudget, kProgressiveShapingWorkBudget);
    if (progressive.window.status != Status::ok ||
        !fallback_window_matches_full_layout(reference.get(), progressive.window,
                                             fallback_document_base, 0)) {
      std::cerr << name
                << " progressive window differs from full layout; status="
                << static_cast<int>(progressive.window.status) << '\n';
      return false;
    }
    std::cout << "fallback_case=" << name << " full_layout_match=yes\n";

    const auto visual = shape_visual_window(
        context.get(), &options, fallback_document_base, fallback_document_base,
        PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING, 1024.0F, 1024.0F,
        kOutputBudget, kParagraphScratchBudget);
    if (visual.status != Status::ok ||
        !fallback_window_matches_full_layout(reference.get(), visual,
                                             fallback_document_base, 0)) {
      std::cerr << name
                << " visual window differs from full layout; status="
                << static_cast<int>(visual.status) << '\n';
      return false;
    }
    std::cout << "visual_fallback_case=" << name
              << " full_layout_match=yes\n";
    return true;
  };

  return verify_window_case("latin-cjk", "A \xe6\xbc\xa2",
                            PLAINROOT_RENDER_TEXT_LTR, "en") &&
         verify_window_case("arabic",
                            "\xd8\xa7\xd9\x84\xd8\xb9"
                            "\xd8\xb1\xd8\xa8\xd9\x8a\xd8\xa9",
                            PLAINROOT_RENDER_TEXT_RTL, "ar") &&
         verify_window_case("mixed-rtl-ltr",
                            "abc \xd8\xa7\xd9\x84\xd8\xb9\xd8\xb1"
                            "\xd8\xa8\xd9\x8a\xd8\xa9 123",
                            PLAINROOT_RENDER_TEXT_RTL, "ar") &&
         verify_window_case("combining", "Cafe\xcc\x81",
                            PLAINROOT_RENDER_TEXT_LTR, "en") &&
         verify_window_case("emoji-variation",
                            "A \xf0\x9f\x91\x8d\xef\xb8\x8f B",
                            PLAINROOT_RENDER_TEXT_LTR, "en") &&
         verify_window_case("repeated-cjk-fallback",
                            "\xe6\xbc\xa2 A \xe6\xbc\xa2",
                            PLAINROOT_RENDER_TEXT_LTR, "en");
}

} // namespace

int main() {
  const Scenario *scenario = find_scenario("short-visual-runs");
  if (scenario == nullptr || scenario->pattern.empty() ||
      kSourceBytes % scenario->pattern.size() != 0) {
    std::cerr << "short-visual-runs scenario is unavailable or misaligned\n";
    return 1;
  }

  const auto font_bytes = load_font();
  if (font_bytes.empty()) {
    std::cerr << "could not load DejaVu Sans; set PLAINROOT_RENDER_TEST_FONT\n";
    return 1;
  }
  auto context = create_context(font_bytes);
  if (!context) {
    std::cerr << "could not create text context from test font\n";
    return 1;
  }

  std::string source;
  source.reserve(kSourceBytes);
  while (source.size() < kSourceBytes)
    source.append(scenario->pattern);
  plainroot_render_text_layout_options_v1 options{};
  options.struct_size = sizeof(options);
  options.utf8 = source.data();
  options.utf8_length = static_cast<std::uint32_t>(source.size());
  options.font_size = 16.0F;
  options.direction = scenario->direction;
  options.language = scenario->language;

  const std::size_t anchor_local = source.size() / 2;
  if (anchor_local % scenario->pattern.size() != 0) {
    std::cerr << "stress anchor is not on a pattern boundary\n";
    return 1;
  }
  const auto complete = shape_progressive_visual_window(
      context.get(), &options, kDocumentByteBase,
      kDocumentByteBase + anchor_local,
      PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING, kExtentBefore, kExtentAfter,
      kOutputBudget, kParagraphScratchBudget, kProgressiveShapingWorkBudget);
  if (complete.window.status != Status::ok ||
      complete.visual_runs_shaped < 16) {
    std::cerr
        << "short-run baseline failed to shape enough visual runs; status="
        << static_cast<int>(complete.window.status)
        << " shaped_runs=" << complete.visual_runs_shaped << '\n';
    return 1;
  }

  std::cout << "scenario=short-visual-runs source_bytes=" << kSourceBytes
            << " shaped_visual_runs=" << complete.visual_runs_shaped
            << " shaped_source_bytes=" << complete.shaped_source_bytes
            << " paragraph_decode_ms=" << complete.window.paragraph_decode_ms
            << " bidi_itemization_ms=" << complete.window.bidi_itemization_ms
            << " progressive_shaping_ms=" << complete.progressive_shaping_ms
            << " output_bytes=" << complete.window.output_bytes_estimate
            << " scratch_bytes="
            << complete.window.paragraph_scratch_bytes_estimate << '\n';

  return verify_multi_font_fallback(font_bytes) &&
                 find_partial_work_then_fallback(
                     context.get(), &options, anchor_local,
                     BudgetKind::shaping_work, complete, "shaping-work") &&
                 find_partial_work_then_fallback(
                     context.get(), &options, anchor_local, BudgetKind::output,
                     complete, "output") &&
                 find_partial_work_then_fallback(
                     context.get(), &options, anchor_local, BudgetKind::scratch,
                     complete, "scratch")
             ? 0
             : 1;
}
