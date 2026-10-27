#include "text_window_compare_internal.hpp"
#include "text_window_progressive_internal.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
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
  const auto progressive = shape_progressive_visual_window(
      context.get(), &options, fallback_document_base, fallback_document_base,
      PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING, 64.0F, 64.0F, kOutputBudget,
      kParagraphScratchBudget, kProgressiveShapingWorkBudget);
  if (progressive.window.status != Status::unsupported_font_set ||
      !has_no_partial_output(progressive)) {
    std::cerr << "progressive multi-font fallback was not explicit and empty\n";
    return false;
  }
  std::cout << "fallback=multi-font status=unsupported_font_set "
               "full_layout_fallback=yes partial_output=none\n";
  return true;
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
