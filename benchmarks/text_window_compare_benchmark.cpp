#include "text_window_compare_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
using plainroot::render::prototype::Fragment;
using plainroot::render::prototype::Result;
using plainroot::render::prototype::Status;
using namespace plainroot::render::prototype::benchmark;

int compare(const Scenario &scenario, std::size_t source_bytes,
            std::size_t visible_bytes, std::string_view position_name) {
  constexpr std::size_t kMaximumSourceBytes = 1024 * 1024;
  if (source_bytes == 0 || source_bytes > kMaximumSourceBytes ||
      visible_bytes == 0 || visible_bytes > source_bytes ||
      source_bytes % scenario.pattern.size() != 0 ||
      visible_bytes % scenario.pattern.size() != 0) {
    std::cerr << "source and visible byte counts must be nonzero, aligned to "
                 "the scenario pattern, and at most 1048576\n";
    return 2;
  }
  const auto units = source_bytes / scenario.pattern.size();
  const auto visible_units = visible_bytes / scenario.pattern.size();
  std::size_t first_unit = 0;
  if (position_name == "middle")
    first_unit = (units - visible_units) / 2;
  else if (position_name == "tail")
    first_unit = units - visible_units;
  else if (position_name != "head") {
    std::cerr << "position must be head, middle, or tail\n";
    return 2;
  }
  const std::size_t range_start = first_unit * scenario.pattern.size();
  const std::size_t range_end = range_start + visible_bytes;
  constexpr std::uint32_t kDocumentBase = 8192;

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
  source.reserve(source_bytes);
  while (source.size() < source_bytes)
    source.append(scenario.pattern);
  plainroot_render_text_layout_options_v1 options{};
  options.struct_size = sizeof(options);
  options.utf8 = source.data();
  options.utf8_length = static_cast<std::uint32_t>(source.size());
  options.font_size = 16.0F;
  options.direction = scenario.direction;
  options.language = scenario.language;

  const auto reference_started = Clock::now();
  OwnedLayout reference(
      plainroot_render_text_layout_create_v1(context.get(), &options));
  const double reference_ms = std::chrono::duration<double, std::milli>(
                                  Clock::now() - reference_started)
                                  .count();
  if (!reference) {
    std::cerr << "whole-paragraph reference layout failed\n";
    return 1;
  }
  plainroot_render_text_metrics_v1 reference_metrics{};
  reference_metrics.struct_size = sizeof(reference_metrics);
  if (!plainroot_render_text_layout_metrics_v1(reference.get(),
                                               &reference_metrics)) {
    std::cerr << "whole-paragraph metrics unavailable\n";
    return 1;
  }
  // Allow the observed ~0.102-unit clipped-edge drift in mixed-script windows.
  const float position_tolerance =
      std::max(0.125F, coordinate_precision(reference_metrics.advance_x));

  const auto range_input_bytes = range_end - range_start;
  auto output_limit_probe = plainroot::render::prototype::shape_logical_range(
      context.get(), &options, kDocumentBase, range_start, range_end, 1,
      kParagraphScratchBudget);
  if (output_limit_probe.status != Status::resource_limit ||
      !output_limit_probe.fragments.empty()) {
    std::cerr << "output-budget fallback was not enforced\n";
    return 1;
  }

  std::string scratch_fallback = "skipped-large";
  if (source_bytes <= 64 * 1024) {
    const auto scratch_limit_probe =
        plainroot::render::prototype::shape_logical_range(
            context.get(), &options, kDocumentBase, range_start, range_end,
            kOutputBudget, 1);
    if (scratch_limit_probe.status != Status::resource_limit ||
        !scratch_limit_probe.fragments.empty()) {
      std::cerr << "paragraph-scratch fallback was not enforced\n";
      return 1;
    }
    scratch_fallback = "resource-limit";
  }

  Result window = plainroot::render::prototype::shape_logical_range(
      context.get(), &options, kDocumentBase, range_start, range_end,
      kOutputBudget, kParagraphScratchBudget);
  if (window.status != Status::ok) {
    std::cerr << "window prototype failed with status "
              << static_cast<int>(window.status) << '\n';
    return 1;
  }
  std::string caret_output_fallback = "skipped-large";
  if (source_bytes <= 64 * 1024) {
    if (window.output_bytes_estimate <= 1) {
      std::cerr << "window output estimate is unexpectedly empty\n";
      return 1;
    }
    const auto caret_limit_probe =
        plainroot::render::prototype::shape_logical_range(
            context.get(), &options, kDocumentBase, range_start, range_end,
            window.output_bytes_estimate - 1, kParagraphScratchBudget);
    if (caret_limit_probe.status != Status::resource_limit ||
        !caret_limit_probe.fragments.empty()) {
      std::cerr << "caret-output fallback was not enforced\n";
      return 1;
    }
    caret_output_fallback = "resource-limit";
  }

  std::vector<ExpectedGlyph> expected_glyphs;
  std::vector<ActualGlyph> actual_glyphs;
  std::vector<std::vector<ExpectedGlyph>> expected_by_fragment;
  std::vector<std::vector<ActualGlyph>> actual_by_fragment;
  std::vector<float> fragment_x_deltas;
  expected_by_fragment.resize(window.fragments.size());
  actual_by_fragment.resize(window.fragments.size());
  fragment_x_deltas.resize(window.fragments.size(), 0.0F);
  for (std::size_t fragment_index = 0; fragment_index < window.fragments.size();
       ++fragment_index) {
    const Fragment &fragment = window.fragments[fragment_index];
    const auto item_first = static_cast<std::uint32_t>(
        fragment.document_byte_start - kDocumentBase);
    const auto item_last =
        static_cast<std::uint32_t>(fragment.document_byte_end - kDocumentBase);
    if (!collect_glyphs(reference.get(), item_first, item_last,
                        &expected_by_fragment[fragment_index])) {
      std::cerr << "could not read whole-paragraph glyphs\n";
      return 1;
    }
    const auto count =
        plainroot_render_text_layout_glyph_count(fragment.layout.get());
    auto &actual = actual_by_fragment[fragment_index];
    actual.reserve(count);
    for (std::size_t glyph_index = 0; glyph_index < count; ++glyph_index) {
      ActualGlyph item;
      if (!query_glyph(fragment.layout.get(), glyph_index, &item.glyph)) {
        std::cerr << "could not read prototype glyph\n";
        return 1;
      }
      item.paragraph_cluster = item_first + item.glyph.cluster;
      item.glyph.cluster = item.paragraph_cluster;
      actual.push_back(item);
    }
    expected_glyphs.insert(expected_glyphs.end(),
                           expected_by_fragment[fragment_index].begin(),
                           expected_by_fragment[fragment_index].end());
    actual_glyphs.insert(actual_glyphs.end(), actual.begin(), actual.end());
    if (!expected_by_fragment[fragment_index].empty() && !actual.empty())
      fragment_x_deltas[fragment_index] =
          expected_by_fragment[fragment_index].front().glyph.x -
          actual.front().glyph.x;
  }

  bool glyphs_match = expected_glyphs.size() == actual_glyphs.size();
  std::size_t glyph_mismatch = 0;
  if (expected_glyphs.size() == actual_glyphs.size()) {
    std::size_t aggregate_index = 0;
    for (std::size_t fragment_index = 0;
         glyphs_match && fragment_index < window.fragments.size();
         ++fragment_index) {
      const auto &expected = expected_by_fragment[fragment_index];
      const auto &actual = actual_by_fragment[fragment_index];
      if (expected.size() != actual.size()) {
        glyphs_match = false;
        glyph_mismatch = aggregate_index;
        break;
      }
      for (std::size_t glyph_index = 0; glyph_index < actual.size();
           ++glyph_index, ++aggregate_index) {
        if (expected[glyph_index].paragraph_cluster !=
                actual[glyph_index].paragraph_cluster ||
            !same_shape(expected[glyph_index].glyph, actual[glyph_index].glyph,
                        fragment_x_deltas[fragment_index],
                        position_tolerance)) {
          glyphs_match = false;
          glyph_mismatch = aggregate_index;
          const auto &expected_glyph = expected[glyph_index].glyph;
          const auto &actual_glyph = actual[glyph_index].glyph;
          std::cerr << "glyph mismatch expected={id=" << expected_glyph.glyph_id
                    << " cluster=" << expected_glyph.cluster
                    << " x=" << expected_glyph.x
                    << " adv=" << expected_glyph.advance_x
                    << "} actual={id=" << actual_glyph.glyph_id
                    << " cluster=" << actual_glyph.cluster
                    << " x=" << actual_glyph.x
                    << " adv=" << actual_glyph.advance_x
                    << "} x_delta=" << fragment_x_deltas[fragment_index]
                    << '\n';
          break;
        }
      }
    }
  }

  std::vector<Caret> expected_carets;
  std::vector<Caret> actual_carets;
  const auto reference_caret_started = Clock::now();
  if (!caret_stops(reference.get(), 0, static_cast<std::uint32_t>(range_start),
                   static_cast<std::uint32_t>(range_end), 0.0F, false,
                   &expected_carets)) {
    std::cerr << "whole-paragraph caret map failed\n";
    return 1;
  }
  const double reference_carets_ms = std::chrono::duration<double, std::milli>(
                                         Clock::now() - reference_caret_started)
                                         .count();
  const std::size_t anchor_unit = first_unit + visible_units / 2;
  const auto anchor_offset =
      static_cast<std::uint32_t>(anchor_unit * scenario.pattern.size());
  const auto anchor_stop = std::find_if(
      expected_carets.begin(), expected_carets.end(),
      [anchor_offset](const Caret &stop) {
        return stop.offset == anchor_offset &&
               stop.affinity == PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
      });
  if (anchor_stop == expected_carets.end()) {
    std::cerr << "whole-paragraph layout has no leading stop at anchor byte "
              << anchor_offset << '\n';
    return 1;
  }
  bool have_trailing_boundary_anchor = false;
  Caret trailing_boundary_anchor{};
  std::uint64_t nearest_boundary_distance =
      std::numeric_limits<std::uint64_t>::max();
  for (const auto &leading : expected_carets) {
    if (leading.affinity != PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING)
      continue;
    for (const auto &trailing : expected_carets) {
      if (trailing.offset != leading.offset ||
          trailing.affinity != PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING ||
          std::abs(leading.x - trailing.x) <= position_tolerance)
        continue;
      const auto distance = leading.offset > anchor_offset
                                ? leading.offset - anchor_offset
                                : anchor_offset - leading.offset;
      if (distance < nearest_boundary_distance) {
        nearest_boundary_distance = distance;
        trailing_boundary_anchor = trailing;
        have_trailing_boundary_anchor = true;
      }
    }
  }
  const float anchor_x = anchor_stop->x;
  for (auto &stop : expected_carets)
    stop.x -= anchor_x;

  const auto window_caret_started = Clock::now();
  for (std::size_t fragment_index = 0; fragment_index < window.fragments.size();
       ++fragment_index) {
    const Fragment &fragment = window.fragments[fragment_index];
    const auto item_first = static_cast<std::uint32_t>(
        fragment.document_byte_start - kDocumentBase);
    const auto item_last =
        static_cast<std::uint32_t>(fragment.document_byte_end - kDocumentBase);
    if (!caret_stops(fragment.layout.get(), item_first, 0,
                     item_last - item_first, fragment_x_deltas[fragment_index],
                     true, &actual_carets)) {
      std::cerr << "prototype caret map failed\n";
      return 1;
    }
  }
  const double window_caret_query_ms =
      std::chrono::duration<double, std::milli>(Clock::now() -
                                                window_caret_started)
          .count();
  for (auto &stop : actual_carets)
    stop.x -= anchor_x;
  const auto keep_caret = [=](const Caret &stop) {
    if (stop.offset != range_start && stop.offset != range_end)
      return true;
    return stop.offset == anchor_offset &&
           stop.affinity == PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
  };
  std::erase_if(expected_carets,
                [&keep_caret](const Caret &stop) { return !keep_caret(stop); });
  std::erase_if(actual_carets,
                [&keep_caret](const Caret &stop) { return !keep_caret(stop); });
  coalesce_float_duplicate_stops(&expected_carets, position_tolerance);
  coalesce_float_duplicate_stops(&actual_carets, position_tolerance);
  bool carets_match = expected_carets.size() == actual_carets.size();
  std::size_t caret_mismatch = 0;
  if (carets_match) {
    for (std::size_t index = 0; index < expected_carets.size(); ++index) {
      if (expected_carets[index].offset != actual_carets[index].offset ||
          expected_carets[index].affinity != actual_carets[index].affinity ||
          std::abs(static_cast<double>(expected_carets[index].x) -
                   actual_carets[index].x) > position_tolerance) {
        carets_match = false;
        caret_mismatch = index;
        std::cerr << "caret mismatch at index " << index << " expected=["
                  << expected_carets[index].offset << ','
                  << expected_carets[index].affinity << ','
                  << expected_carets[index].x << "] actual=["
                  << actual_carets[index].offset << ','
                  << actual_carets[index].affinity << ','
                  << actual_carets[index].x << "]\n";
        break;
      }
    }
  }
  if (!carets_match) {
    const auto dump = [](std::string_view label,
                         const std::vector<Caret> &stops) {
      std::cerr << label << " caret samples:";
      const std::size_t sample_count = std::min<std::size_t>(8, stops.size());
      for (std::size_t index = 0; index < sample_count; ++index)
        std::cerr << " [" << stops[index].offset << ',' << stops[index].affinity
                  << ',' << stops[index].x << ']';
      if (stops.size() > sample_count) {
        std::cerr << " ...";
        for (std::size_t index = stops.size() - sample_count;
             index < stops.size(); ++index)
          std::cerr << " [" << stops[index].offset << ','
                    << stops[index].affinity << ',' << stops[index].x << ']';
      }
      std::cerr << '\n';
    };
    dump("reference", expected_carets);
    dump("window", actual_carets);
  }

  const bool visual_window_matches = compare_visual_window(
      context.get(), &options, reference.get(), kDocumentBase, anchor_offset,
      PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING, anchor_x, 180.0F, 220.0F,
      position_tolerance, source_bytes, scenario.name, position_name);
  const bool visual_boundary_matches =
      !have_trailing_boundary_anchor ||
      compare_visual_window(
          context.get(), &options, reference.get(), kDocumentBase,
          static_cast<std::uint32_t>(trailing_boundary_anchor.offset),
          PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING,
          trailing_boundary_anchor.x, 100.0F, 100.0F, position_tolerance,
          source_bytes, scenario.name, "bidi-boundary");
  const bool progressive_window_matches = compare_visual_window(
      context.get(), &options, reference.get(), kDocumentBase, anchor_offset,
      PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING, anchor_x, 180.0F, 220.0F,
      position_tolerance, source_bytes, scenario.name, position_name, true);
  const bool progressive_boundary_matches =
      !have_trailing_boundary_anchor ||
      compare_visual_window(
          context.get(), &options, reference.get(), kDocumentBase,
          static_cast<std::uint32_t>(trailing_boundary_anchor.offset),
          PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING,
          trailing_boundary_anchor.x, 100.0F, 100.0F, position_tolerance,
          source_bytes, scenario.name, "progressive-bidi-boundary", true);

  std::cout << "scenario=" << scenario.name << " mode=logical-range-compare"
            << " range_selection=logical-bytes"
            << " fragment_origin=reference-aligned"
            << " source_bytes=" << source_bytes
            << " range_start=" << range_start
            << " range_bytes=" << range_input_bytes
            << " position=" << position_name
            << " document_base=" << kDocumentBase
            << " reference_ms=" << reference_ms
            << " paragraph_decode_ms=" << window.paragraph_decode_ms
            << " bidi_itemization_ms=" << window.bidi_itemization_ms
            << " item_shaping_ms=" << window.item_shaping_ms
            << " window_caret_map_ms=" << window.caret_map_ms
            << " reference_carets_ms=" << reference_carets_ms
            << " window_caret_query_ms=" << window_caret_query_ms
            << " anchor_offset=" << anchor_offset << " anchor_affinity=leading"
            << " paragraph_scratch_bytes_estimate="
            << window.paragraph_scratch_bytes_estimate
            << " output_bytes_estimate=" << window.output_bytes_estimate
            << " coordinate_precision_px=" << position_tolerance
            << " scratch_budget_bytes=" << kParagraphScratchBudget
            << " output_budget_bytes=" << kOutputBudget
            << " input_output_fallback=resource-limit"
            << " caret_output_fallback=" << caret_output_fallback
            << " scratch_fallback=" << scratch_fallback
            << " reference_glyphs=" << expected_glyphs.size()
            << " window_glyphs=" << actual_glyphs.size()
            << " glyph_equivalent=" << (glyphs_match ? "yes" : "no")
            << " glyph_mismatch=" << glyph_mismatch
            << " reference_carets=" << expected_carets.size()
            << " window_carets=" << actual_carets.size()
            << " caret_equivalent=" << (carets_match ? "yes" : "no")
            << " caret_mismatch=" << caret_mismatch << '\n';
  return glyphs_match && carets_match && visual_window_matches &&
                 visual_boundary_matches && progressive_window_matches &&
                 progressive_boundary_matches
             ? 0
             : 1;
}
} // namespace

int main(int argc, char **argv) {
  if (argc != 5) {
    std::cerr << "usage: " << argv[0]
              << " SCENARIO SOURCE_BYTES VISIBLE_BYTES head|middle|tail\n"
                 "scenarios: latin latin-ligature arabic-dense "
                 "arabic-ligature mixed-rtl short-visual-runs "
                 "script-grapheme-boundary mixed-brackets "
                 "bidi-isolates emoji-zwj\n";
    return 2;
  }
  const plainroot::render::prototype::benchmark::Scenario *scenario = nullptr;
  std::size_t source_bytes = 0;
  std::size_t visible_bytes = 0;
  if ((scenario = plainroot::render::prototype::benchmark::find_scenario(
           argv[1])) == nullptr ||
      !plainroot::render::prototype::benchmark::parse_size(argv[2],
                                                           &source_bytes) ||
      !plainroot::render::prototype::benchmark::parse_size(argv[3],
                                                           &visible_bytes)) {
    std::cerr << "invalid scenario or byte count\n";
    return 2;
  }
  return compare(*scenario, source_bytes, visible_bytes, argv[4]);
}
