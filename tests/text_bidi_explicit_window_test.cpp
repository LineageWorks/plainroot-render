#include "text_bidi_explicit_window.hpp"
#include "text_bidi_weak_window.hpp"

#include <plainroot/render/text.h>

#include <unicode/uchar.h>
#include <unicode/ubidi.h>
#include <unicode/ustring.h>

#include <cstdint>
#include <iostream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using plainroot::render::prototype::BidiExplicitWindow;
using plainroot::render::prototype::BidiExplicitIndex;
using plainroot::render::prototype::BidiExplicitWindowStatus;
using plainroot::render::prototype::BidiWeakIndex;
using plainroot::render::prototype::build_bidi_explicit_index;
using plainroot::render::prototype::build_bidi_weak_index;
using plainroot::render::prototype::resolve_bidi_explicit_window;
using plainroot::render::prototype::resolve_bidi_weak_types_window;

int failures = 0;

void check(bool condition, std::string_view message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  ++failures;
}

std::string utf8(std::u16string_view text) {
  UErrorCode error = U_ZERO_ERROR;
  std::int32_t length = 0;
  u_strToUTF8(nullptr, 0, &length,
              reinterpret_cast<const UChar *>(text.data()),
              static_cast<std::int32_t>(text.size()), &error);
  if (error != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(error)) return {};
  error = U_ZERO_ERROR;
  std::string output(static_cast<std::size_t>(length), '\0');
  u_strToUTF8(output.data(), length, nullptr,
              reinterpret_cast<const UChar *>(text.data()),
              static_cast<std::int32_t>(text.size()), &error);
  if (U_FAILURE(error)) return {};
  return output;
}

std::vector<UBiDiLevel> icu_resolved_levels(std::u16string_view text,
                                            UBiDiLevel paragraph_level) {
  UErrorCode error = U_ZERO_ERROR;
  UBiDi *bidi = ubidi_openSized(static_cast<std::int32_t>(text.size()), 0,
                                &error);
  if (U_FAILURE(error) || bidi == nullptr) return {};
  ubidi_setPara(bidi, reinterpret_cast<const UChar *>(text.data()),
                static_cast<std::int32_t>(text.size()), paragraph_level,
                nullptr, &error);
  const UBiDiLevel *levels = U_FAILURE(error) ? nullptr : ubidi_getLevels(bidi, &error);
  std::vector<UBiDiLevel> output;
  if (U_SUCCESS(error) && levels != nullptr)
    output.assign(levels, levels + text.size());
  ubidi_close(bidi);
  return output;
}

void check_case(std::u16string_view text, std::uint32_t direction,
                std::span<const std::uint8_t> expected_levels,
                std::span<const std::int8_t> expected_types = {}) {
  const std::string input = utf8(text);
  check(!input.empty(), "UTF-16 fixture converts to UTF-8");
  if (input.empty()) return;
  BidiExplicitWindow output;
  const auto status = resolve_bidi_explicit_window(
      input, direction, 0, input.size(), &output);
  check(status == BidiExplicitWindowStatus::ok,
        "well-formed paragraph explicit pass succeeds");
  if (status != BidiExplicitWindowStatus::ok) return;
  check(output.items.size() == text.size(),
        "one retained item is returned per BMP code point");
  check(expected_levels.size() == output.items.size(),
        "fixture provides one expected level per code point");
  if (expected_levels.size() == output.items.size()) {
    for (std::size_t i = 0; i < expected_levels.size(); ++i)
      check(output.items[i].explicit_level == expected_levels[i],
            "explicit embedding level matches X1-X9 expectation");
  }
  if (!expected_types.empty()) {
    check(expected_types.size() == output.items.size(),
          "fixture provides one expected effective class per code point");
    if (expected_types.size() == output.items.size())
      for (std::size_t i = 0; i < expected_types.size(); ++i)
        check(output.items[i].explicit_bidi_type == expected_types[i],
              "effective bidi class matches X1-X9 expectation");
  }
}

void explicit_level_and_class_cases() {
  // A RLE Hebrew LRE B PDF Hebrew PDF A.
  const std::u16string nested = u"A\u202b\u05d0\u202aB\u202c\u05d2\u202cA";
  constexpr std::uint8_t nested_levels[] = {0, 0, 1, 1, 2, 2, 1, 1, 0};
  constexpr std::int8_t nested_types[] = {
      static_cast<std::int8_t>(U_LEFT_TO_RIGHT),
      static_cast<std::int8_t>(U_BOUNDARY_NEUTRAL),
      static_cast<std::int8_t>(U_RIGHT_TO_LEFT),
      static_cast<std::int8_t>(U_BOUNDARY_NEUTRAL),
      static_cast<std::int8_t>(U_LEFT_TO_RIGHT),
      static_cast<std::int8_t>(U_BOUNDARY_NEUTRAL),
      static_cast<std::int8_t>(U_RIGHT_TO_LEFT),
      static_cast<std::int8_t>(U_BOUNDARY_NEUTRAL),
      static_cast<std::int8_t>(U_LEFT_TO_RIGHT),
  };
  check_case(nested, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
             nested_levels, nested_types);
  const std::string nested_utf8 = utf8(nested);
  BidiExplicitWindow full_nested;
  BidiExplicitIndex nested_index;
  check(resolve_bidi_explicit_window(
            nested_utf8, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0,
            nested_utf8.size(), &full_nested) ==
            BidiExplicitWindowStatus::ok,
        "full explicit pass supplies the checkpoint reference");
  check(build_bidi_explicit_index(
            nested_utf8, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
            &nested_index) == BidiExplicitWindowStatus::ok,
        "paragraph explicit-state index builds");
  if (full_nested.items.size() == nested.size() &&
      nested_index.status == BidiExplicitWindowStatus::ok) {
    for (std::size_t i = 0; i < full_nested.items.size(); ++i) {
      const auto& expected = full_nested.items[i];
      const std::size_t next_offset =
          i + 1 == full_nested.items.size()
              ? nested_utf8.size()
              : full_nested.items[i + 1].source_byte_offset;
      BidiExplicitWindow actual;
      check(resolve_bidi_explicit_window(
                nested_index, nested_utf8, expected.source_byte_offset,
                next_offset - expected.source_byte_offset, &actual) ==
                BidiExplicitWindowStatus::ok,
            "checkpoint replay resolves a one-codepoint window");
      if (actual.items.size() == 1)
        check(actual.items.front().explicit_level == expected.explicit_level &&
                  actual.items.front().explicit_bidi_type ==
                      expected.explicit_bidi_type &&
                  actual.items.front().removed_from_implicit ==
                      expected.removed_from_implicit,
              "checkpoint replay matches full explicit state");
    }
  }
  const auto nested_final = icu_resolved_levels(nested, 0);
  check(nested_final.size() == nested.size(),
        "ICU resolves nested explicit-control fixture");
  if (nested_final.size() == nested.size()) {
    constexpr std::size_t strong_positions[] = {0, 2, 4, 6, 8};
    for (const auto position : strong_positions)
      check(nested_final[position] == nested_levels[position],
            "explicit level agrees with ICU resolved level for selected strong text");
  }

  // RLI Hebrew PDI A: P2 skips the isolate contents and keeps an LTR base.
  const std::u16string isolate = u"\u2067\u05d0\u2069A";
  constexpr std::uint8_t isolate_levels[] = {0, 1, 0, 0};
  constexpr std::int8_t isolate_types[] = {
      static_cast<std::int8_t>(U_RIGHT_TO_LEFT),
      static_cast<std::int8_t>(U_RIGHT_TO_LEFT),
      static_cast<std::int8_t>(U_OTHER_NEUTRAL),
      static_cast<std::int8_t>(U_LEFT_TO_RIGHT),
  };
  check_case(isolate, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO,
             isolate_levels, isolate_types);
  const auto isolate_final = icu_resolved_levels(isolate, 0);
  check(isolate_final.size() == isolate.size(),
        "ICU resolves isolate fixture");
  if (isolate_final.size() == isolate.size()) {
    check(isolate_final[1] == isolate_levels[1],
          "isolate content level agrees with ICU");
    check(isolate_final[3] == isolate_levels[3],
          "text after isolate agrees with ICU");
  }

  // Hebrew LRO A PDF Hebrew with an RTL base.
  const std::u16string override = u"\u05d0\u202dA\u202c\u05d2";
  constexpr std::uint8_t override_levels[] = {1, 1, 2, 2, 1};
  constexpr std::int8_t override_types[] = {
      static_cast<std::int8_t>(U_RIGHT_TO_LEFT),
      static_cast<std::int8_t>(U_BOUNDARY_NEUTRAL),
      static_cast<std::int8_t>(U_LEFT_TO_RIGHT),
      static_cast<std::int8_t>(U_BOUNDARY_NEUTRAL),
      static_cast<std::int8_t>(U_RIGHT_TO_LEFT),
  };
  check_case(override, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL,
             override_levels, override_types);
  const auto override_final = icu_resolved_levels(override, 1);
  check(override_final.size() == override.size(),
        "ICU resolves directional-override fixture");
  if (override_final.size() == override.size()) {
    check(override_final[2] == override_levels[2],
          "override text level agrees with ICU");
    check(override_final[4] == override_levels[4],
          "text after override agrees with ICU");
  }

  // Levels beyond 125 are ignored using the UAX #9 overflow embedding count.
  std::u16string overflow(130, u'\u202b');
  overflow += u"A";
  overflow.append(130, u'\u202c');
  const auto overflow_utf8 = utf8(overflow);
  BidiExplicitWindow overflow_result;
  check(resolve_bidi_explicit_window(overflow_utf8, 1, 0,
                                     overflow_utf8.size(), &overflow_result) ==
            BidiExplicitWindowStatus::ok,
        "excess embedding depth is handled with bounded stack state");
  if (overflow_result.items.size() == overflow.size())
    check(overflow_result.items[130].explicit_level == 125,
          "overflow embedding retains the maximum valid level");
}

void rejects_unsupported_and_invalid_inputs() {
  BidiExplicitWindow output;
  check(resolve_bidi_explicit_window(
            "x\xff", PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0, 2,
            &output) ==
            BidiExplicitWindowStatus::invalid_utf8,
        "invalid UTF-8 is rejected");
  check(output.items.empty(), "invalid input does not return partial items");
  check(resolve_bidi_explicit_window(
            "\xc3\xa9x", PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 1,
            1, &output) ==
            BidiExplicitWindowStatus::invalid_request,
        "window offsets must land on UTF-8 boundaries");
  check(resolve_bidi_explicit_window(
            "x", PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0, 0,
            &output) ==
            BidiExplicitWindowStatus::invalid_request,
        "empty requested windows are rejected");
  check(resolve_bidi_explicit_window(
            "x\ny", PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0, 3,
            &output) ==
            BidiExplicitWindowStatus::paragraph_separator,
        "a paragraph window cannot contain a paragraph separator");
  check(resolve_bidi_explicit_window(
            "\xe2\x81\xa8x\xe2\x81\xa9",
            PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0, 7, &output) ==
            BidiExplicitWindowStatus::unsupported_fsi,
        "FSI is reported unsupported instead of guessed");
  BidiExplicitIndex unsupported_index;
  check(build_bidi_explicit_index(
            "\xe2\x81\xa8x\xe2\x81\xa9",
            PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
            &unsupported_index) == BidiExplicitWindowStatus::unsupported_fsi,
        "checkpoint construction rejects unsupported FSI paragraphs");
  check(resolve_bidi_explicit_window(
            "x", PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0, 0x10001,
            &output) == BidiExplicitWindowStatus::invalid_request,
        "window byte limit is enforced");
}

void checkpoints_preserve_open_override_state() {
  constexpr std::size_t stride =
      plainroot::render::prototype::kBidiExplicitCheckpointStrideBytes;
  std::string paragraph = "\xe2\x80\xae";  // RLO
  paragraph.append(stride * 2 + 5, 'A');
  paragraph.append("\xe2\x80\xac");  // PDF
  paragraph.append(stride + 64, 'A');

  BidiExplicitIndex index;
  check(build_bidi_explicit_index(
            paragraph, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
            &index) == BidiExplicitWindowStatus::ok,
        "large explicit paragraph builds checkpoint state");
  if (index.status != BidiExplicitWindowStatus::ok) return;

  BidiExplicitWindow inside_override;
  const std::size_t inside_offset = stride * 2;
  check(resolve_bidi_explicit_window(index, paragraph, inside_offset, 128,
                                     &inside_override) ==
            BidiExplicitWindowStatus::ok,
        "window after checkpoint restores open override state");
  if (!inside_override.items.empty()) {
    check(inside_override.items.front().explicit_level == 1,
          "open RLO keeps its embedding level across the checkpoint");
    check(inside_override.items.front().explicit_bidi_type ==
              static_cast<std::int8_t>(U_RIGHT_TO_LEFT),
          "open RLO keeps its override direction across the checkpoint");
  }

  const std::size_t after_pdf = stride * 2 + 5 + 6;
  BidiExplicitWindow outside_override;
  check(resolve_bidi_explicit_window(index, paragraph, after_pdf, 128,
                                     &outside_override) ==
            BidiExplicitWindowStatus::ok,
        "window after PDF restores the parent state");
  if (!outside_override.items.empty())
    check(outside_override.items.front().explicit_level == 0 &&
              outside_override.items.front().explicit_bidi_type ==
                  static_cast<std::int8_t>(U_LEFT_TO_RIGHT),
          "PDF pops the override before following text");

  std::string same_content = paragraph;
  BidiExplicitWindow mismatched_source;
  check(resolve_bidi_explicit_window(index, same_content, inside_offset, 128,
                                     &mismatched_source) ==
            BidiExplicitWindowStatus::invalid_request,
        "checkpoint index rejects a different source object");

  std::string isolate_paragraph = "\xe2\x81\xa7";  // RLI
  isolate_paragraph.append(stride * 2 + 5, 'A');
  isolate_paragraph.append("\xe2\x81\xa9");  // PDI
  isolate_paragraph.append(stride + 64, 'A');
  BidiExplicitIndex isolate_index;
  check(build_bidi_explicit_index(
            isolate_paragraph,
            PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
            &isolate_index) == BidiExplicitWindowStatus::ok,
        "large isolate paragraph builds checkpoint state");
  if (isolate_index.status != BidiExplicitWindowStatus::ok) return;

  BidiExplicitWindow inside_isolate;
  check(resolve_bidi_explicit_window(isolate_index, isolate_paragraph,
                                     stride * 2, 128, &inside_isolate) ==
            BidiExplicitWindowStatus::ok,
        "window after checkpoint restores open isolate state");
  if (!inside_isolate.items.empty())
    check(inside_isolate.items.front().explicit_level == 1,
          "open RLI keeps its embedding level across the checkpoint");

  BidiExplicitWindow outside_isolate;
  check(resolve_bidi_explicit_window(isolate_index, isolate_paragraph,
                                     stride * 2 + 5 + 6, 128,
                                     &outside_isolate) ==
            BidiExplicitWindowStatus::ok,
        "window after PDI restores the parent isolate state");
  if (!outside_isolate.items.empty())
    check(outside_isolate.items.front().explicit_level == 0,
          "PDI pops the isolate before following text");
}

void large_source_retains_only_the_requested_window() {
  constexpr std::size_t source_size = 16 * 1024 * 1024;
  constexpr std::size_t window_size = 4096;
  const std::string source(source_size, 'a');
  BidiExplicitWindow output;
  const auto status = resolve_bidi_explicit_window(
      source, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
      source_size - window_size, window_size, &output);
  check(status == BidiExplicitWindowStatus::ok,
        "large borrowed source completes bounded explicit analysis");
  if (status != BidiExplicitWindowStatus::ok) return;
  check(output.items.size() == window_size,
        "only requested code points are returned");
  check(output.source_bytes_scanned == source_size,
        "the source is streamed once without a paragraph-sized decoded copy");
  check(output.retained_capacity_bytes <=
            plainroot::render::prototype::kBidiExplicitWindowMaximumBytes *
                sizeof(output.items.front()),
        "retained result capacity is bounded by the configured window");
  check(output.retained_capacity_bytes < source_size / 8,
        "retained analysis storage stays well below the source size");

  BidiExplicitWindow weak_output;
  const auto weak_status = resolve_bidi_weak_types_window(
      source, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
      source_size - window_size, window_size, &weak_output);
  check(weak_status == BidiExplicitWindowStatus::ok,
        "weak bidi pass handles a large borrowed paragraph");
  if (weak_status == BidiExplicitWindowStatus::ok) {
    check(weak_output.items.size() == window_size,
          "large weak bidi pass retains only the requested window");
    check(weak_output.source_bytes_scanned == source_size,
          "weak bidi pass reports its paragraph scan");
    check(weak_output.retained_capacity_bytes < source_size / 8,
          "large weak bidi result capacity stays bounded by the window");
  }

  BidiWeakIndex weak_index;
  const auto weak_index_status = build_bidi_weak_index(
      source, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, &weak_index);
  check(weak_index_status == BidiExplicitWindowStatus::ok,
        "large weak bidi checkpoint index builds");
  if (weak_index_status == BidiExplicitWindowStatus::ok) {
    check(weak_index.source_bytes_scanned == source_size,
          "weak bidi index scans the borrowed paragraph once");
    check(weak_index.retained_capacity_bytes <=
              (source_size / weak_index.checkpoint_stride_bytes + 2) *
                  (sizeof(plainroot::render::prototype::BidiWeakCheckpoint) +
                   sizeof(plainroot::render::prototype::BidiWeakTerminatorRun) +
                   sizeof(plainroot::render::prototype::BidiWeakNeutralRun)),
          "weak bidi index memory is bounded by checkpoints and long runs");
    constexpr std::size_t profile_size = 256 * 1024 * 1024;
    constexpr std::size_t profile_checkpoints =
        profile_size /
            plainroot::render::prototype::kBidiWeakCheckpointStrideBytes +
        2;
    check(profile_checkpoints *
                  (sizeof(plainroot::render::prototype::BidiWeakCheckpoint) +
                   sizeof(plainroot::render::prototype::BidiWeakTerminatorRun) +
                   sizeof(plainroot::render::prototype::BidiWeakNeutralRun)) <
              64 * 1024 * 1024,
          "projected weak checkpoints and long runs fit the scratch budget");

    BidiExplicitWindow weak_replayed;
    check(resolve_bidi_weak_types_window(
              weak_index, source, source_size - window_size, window_size,
              &weak_replayed) == BidiExplicitWindowStatus::ok,
          "weak bidi checkpoint resolves a large paragraph tail window");
    check(weak_replayed.source_bytes_scanned <=
              weak_index.checkpoint_stride_bytes + window_size,
          "ordinary weak viewport replay stays near its checkpoint");
    check(weak_replayed.items.size() == weak_output.items.size(),
          "weak checkpoint returns the same window size as the one-shot pass");
    if (weak_replayed.items.size() == weak_output.items.size())
      for (std::size_t i = 0; i < weak_output.items.size(); ++i)
        check(weak_replayed.items[i].weak_bidi_type ==
                  weak_output.items[i].weak_bidi_type,
              "weak checkpoint classes match the full paragraph scan");
  }

  BidiExplicitIndex index;
  const auto index_status = build_bidi_explicit_index(
      source, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, &index);
  check(index_status == BidiExplicitWindowStatus::ok,
        "large paragraph explicit checkpoints build");
  if (index_status != BidiExplicitWindowStatus::ok) return;
  check(index.source_bytes_scanned == source_size,
        "explicit checkpoint construction scans the borrowed source once");
  const std::size_t maximum_checkpoints =
      source_size / index.checkpoint_stride_bytes + 2;
  check(index.retained_capacity_bytes <=
            maximum_checkpoints *
                sizeof(plainroot::render::prototype::BidiExplicitCheckpoint),
        "checkpoint capacity is bounded by paragraph size and stride");
  constexpr std::size_t profile_size = 256 * 1024 * 1024;
  constexpr std::size_t profile_checkpoints =
      profile_size /
          plainroot::render::prototype::kBidiExplicitCheckpointStrideBytes +
      2;
  check(profile_checkpoints *
                sizeof(plainroot::render::prototype::BidiExplicitCheckpoint) <
            64 * 1024 * 1024,
        "projected checkpoints for the 256 MiB profile fit the scratch budget");

  BidiExplicitWindow replayed;
  check(resolve_bidi_explicit_window(index, source,
                                     source_size - window_size, window_size,
                                     &replayed) ==
            BidiExplicitWindowStatus::ok,
        "tail viewport replays from a nearby explicit-state checkpoint");
  check(replayed.source_bytes_scanned <=
            index.checkpoint_stride_bytes + window_size,
        "tail viewport replay reads at most one stride plus visible bytes");
  check(replayed.items.size() == window_size,
        "checkpointed tail viewport returns only visible code points");
}

void weak_types_resolve_rules_one_through_seven() {
  // W1-W7 weak resolution followed by N1-N2 neutral resolution.
  const std::u16string fixture = u"A\u0301 1.2 \u0627 3 $$4 $A2";
  const std::string paragraph = utf8(fixture);
  BidiExplicitWindow result;
  check(resolve_bidi_weak_types_window(
            paragraph, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0,
            paragraph.size(), &result) == BidiExplicitWindowStatus::ok,
        "weak bidi pass resolves a paragraph without isolates");
  check(result.items.size() == fixture.size(),
        "weak bidi pass retains one item per requested code point");
  constexpr std::int8_t expected[] = {
      U_LEFT_TO_RIGHT, U_LEFT_TO_RIGHT, U_LEFT_TO_RIGHT, U_LEFT_TO_RIGHT,
      U_LEFT_TO_RIGHT, U_LEFT_TO_RIGHT, U_LEFT_TO_RIGHT, U_RIGHT_TO_LEFT,
      U_RIGHT_TO_LEFT, U_ARABIC_NUMBER, U_RIGHT_TO_LEFT, U_RIGHT_TO_LEFT,
      U_RIGHT_TO_LEFT, U_ARABIC_NUMBER, U_LEFT_TO_RIGHT, U_LEFT_TO_RIGHT,
      U_LEFT_TO_RIGHT, U_LEFT_TO_RIGHT,
  };
  check(result.items.size() == std::size(expected),
        "weak bidi fixture provides one expected class per code point");
  if (result.items.size() == std::size(expected)) {
    for (std::size_t i = 0; i < std::size(expected); ++i) {
      check(result.items[i].weak_bidi_type == expected[i],
            "weak/neutral bidi class matches W1-W7 and N1-N2 expectation");
    }
  }

  // The requested slice starts at '1' after A + combining acute + space.
  BidiExplicitWindow slice;
  check(resolve_bidi_weak_types_window(
            paragraph, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 4, 3,
            &slice) == BidiExplicitWindowStatus::ok,
        "weak bidi pass can return a bounded subwindow");
  check(slice.items.size() == 3,
        "weak bidi subwindow retains only its requested code points");
  if (slice.items.size() == 3)
    for (const auto& item : slice.items)
      check(item.weak_bidi_type == U_LEFT_TO_RIGHT,
            "bounded result retains context-resolved weak classes");

  const std::string separator_fixture = utf8(u"\u05d0 1.2");
  BidiExplicitWindow separator_result;
  check(resolve_bidi_weak_types_window(
            separator_fixture, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0,
            separator_fixture.size(),
            &separator_result) == BidiExplicitWindowStatus::ok,
        "weak bidi pass resolves separators in an RTL strong context");
  constexpr std::int8_t separator_expected[] = {
      U_RIGHT_TO_LEFT, U_RIGHT_TO_LEFT, U_EUROPEAN_NUMBER,
      U_EUROPEAN_NUMBER, U_EUROPEAN_NUMBER};
  check(separator_result.items.size() == std::size(separator_expected),
        "separator fixture returns all code points");
  if (separator_result.items.size() == std::size(separator_expected))
    for (std::size_t i = 0; i < std::size(separator_expected); ++i)
      check(separator_result.items[i].weak_bidi_type == separator_expected[i],
            "W4 and N1 resolve the number separator and surrounding space");

  const std::string terminator_fixture = utf8(u"\u05d0 $5");
  BidiExplicitWindow terminator_result;
  check(resolve_bidi_weak_types_window(
            terminator_fixture, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
            0, terminator_fixture.size(),
            &terminator_result) == BidiExplicitWindowStatus::ok,
        "weak bidi pass resolves European terminators in RTL context");
  constexpr std::int8_t terminator_expected[] = {
      U_RIGHT_TO_LEFT, U_RIGHT_TO_LEFT, U_EUROPEAN_NUMBER,
      U_EUROPEAN_NUMBER};
  check(terminator_result.items.size() == std::size(terminator_expected),
        "terminator fixture returns all code points");
  if (terminator_result.items.size() == std::size(terminator_expected))
    for (std::size_t i = 0; i < std::size(terminator_expected); ++i)
      check(terminator_result.items[i].weak_bidi_type == terminator_expected[i],
            "W5 and N1 resolve terminators and surrounding space");

  BidiExplicitWindow isolate;
  const std::string isolated = "\xe2\x81\xa7x\xe2\x81\xa9";
  check(resolve_bidi_weak_types_window(
            isolated, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0,
            isolated.size(),
            &isolate) == BidiExplicitWindowStatus::unsupported_isolates,
        "weak bidi pass rejects isolates pending isolating run sequences");
  check(isolate.items.empty(),
        "unsupported isolate result does not expose partial weak classes");

  const std::string nested = utf8(u"A\u202bB\u202c");
  BidiExplicitWindow nested_result;
  check(resolve_bidi_weak_types_window(
            nested, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0,
            nested.size(), &nested_result) ==
            BidiExplicitWindowStatus::unsupported_embedding_levels,
        "partial weak/neutral analysis rejects nested level runs explicitly");
}

void neutral_rules_resolve_context_and_long_runs() {
  const std::string ltr = utf8(u"A B");
  BidiExplicitWindow ltr_result;
  check(resolve_bidi_weak_types_window(
            ltr, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0,
            ltr.size(), &ltr_result) == BidiExplicitWindowStatus::ok,
        "N1 resolves neutrals between matching L strong characters");
  if (ltr_result.items.size() == 3)
    check(ltr_result.items[1].weak_bidi_type == U_LEFT_TO_RIGHT,
          "matching L context assigns L to the neutral sequence");
  const auto ltr_levels = icu_resolved_levels(u"A B", 0);
  check(ltr_levels.size() == ltr_result.items.size() &&
            !ltr_levels.empty() && (ltr_levels[1] & 1U) == 0,
        "N1 direction agrees with ICU for matching L context");

  const std::string fallback = utf8(u"A \u05d0");
  BidiExplicitWindow fallback_result;
  check(resolve_bidi_weak_types_window(
            fallback, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0,
            fallback.size(), &fallback_result) == BidiExplicitWindowStatus::ok,
        "N2 resolves neutrals between opposing strong directions");
  if (fallback_result.items.size() == 3)
    check(fallback_result.items[1].weak_bidi_type == U_LEFT_TO_RIGHT,
          "conflicting strong context falls back to the L embedding level");
  const auto fallback_levels = icu_resolved_levels(u"A \u05d0", 0);
  check(fallback_levels.size() == fallback_result.items.size() &&
            !fallback_levels.empty() && (fallback_levels[1] & 1U) == 0,
        "N2 fallback direction agrees with ICU");

  const std::string rtl_numbers = utf8(u"\u05d0 12");
  BidiExplicitWindow rtl_numbers_result;
  check(resolve_bidi_weak_types_window(
            rtl_numbers, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0,
            rtl_numbers.size(), &rtl_numbers_result) ==
            BidiExplicitWindowStatus::ok,
        "N1 treats European numbers as R strong context");
  if (rtl_numbers_result.items.size() == 4)
    check(rtl_numbers_result.items[1].weak_bidi_type == U_RIGHT_TO_LEFT,
          "a neutral before EN follows the preceding R strong character");
  const auto rtl_number_levels = icu_resolved_levels(u"\u05d0 12", 0);
  check(rtl_number_levels.size() == rtl_numbers_result.items.size() &&
            !rtl_number_levels.empty() && (rtl_number_levels[1] & 1U) != 0,
        "N1 treats EN as R context as ICU does");

  const std::string trailing = "A ";
  BidiExplicitWindow trailing_result;
  check(resolve_bidi_weak_types_window(
            trailing, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL, 0,
            trailing.size(), &trailing_result) == BidiExplicitWindowStatus::ok,
        "N2 uses paragraph direction when the neutral sequence reaches EOS");
  if (trailing_result.items.size() == 2)
    check(trailing_result.items[1].weak_bidi_type == U_RIGHT_TO_LEFT,
          "trailing neutral falls back to RTL paragraph direction");
  const auto trailing_levels = icu_resolved_levels(u"A ", 1);
  check(trailing_levels.size() == trailing_result.items.size() &&
            trailing_levels.size() == 2 && (trailing_levels[1] & 1U) != 0,
        "N2 end-of-paragraph direction agrees with ICU");

  constexpr std::size_t stride =
      plainroot::render::prototype::kBidiWeakCheckpointStrideBytes;
  const std::string paragraph = "A" + std::string(stride * 4, ' ') + "B";
  BidiWeakIndex index;
  check(build_bidi_weak_index(
            paragraph, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
            &index) == BidiExplicitWindowStatus::ok,
        "large neutral run builds bounded resolution checkpoints");
  if (index.status != BidiExplicitWindowStatus::ok) return;
  check(index.long_neutral_runs.size() == 1,
        "index records a neutral run longer than one checkpoint stride");

  constexpr std::size_t target = stride * 2 + 13;
  BidiExplicitWindow replayed;
  check(resolve_bidi_weak_types_window(index, paragraph, target, 1,
                                       &replayed) ==
            BidiExplicitWindowStatus::ok,
        "long neutral run replay resolves a requested viewport item");
  check(replayed.items.size() == 1 &&
            replayed.items.front().weak_bidi_type == U_LEFT_TO_RIGHT,
        "long neutral sequence replays its cached N1 direction");
  check(replayed.source_bytes_scanned < 128,
        "long neutral query does not scan to the run's far edge");
}

void bounded_paired_brackets_resolve_n0_against_icu() {
  const auto check_paragraph = [](std::u16string_view fixture,
                                  UBiDiLevel paragraph_level,
                                  std::string_view label) -> BidiExplicitWindow {
    const std::string paragraph = utf8(fixture);
    BidiExplicitWindow complete;
    check(resolve_bidi_weak_types_window(
              paragraph,
              paragraph_level == 0
                  ? PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR
                  : PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL,
              0, paragraph.size(), &complete) == BidiExplicitWindowStatus::ok,
          std::string(label) + ": bounded complete paragraph resolves");
    const auto expected = icu_resolved_levels(fixture, paragraph_level);
    check(expected.size() == complete.items.size(),
          std::string(label) + ": ICU returns one level per BMP code point");
    if (expected.size() != complete.items.size()) return {};
    for (std::size_t i = 0; i < expected.size(); ++i)
      check(complete.items[i].resolved_level == expected[i],
            std::string(label) + ": resolved level matches ICU");
    return complete;
  };

  const auto rtl_pair = check_paragraph(u"\u05d0(\u05d1)A", 0,
                                        "R bracket pair in LTR context");
  if (rtl_pair.items.size() == 5) {
    check(rtl_pair.items[1].weak_bidi_type == U_RIGHT_TO_LEFT &&
              rtl_pair.items[3].weak_bidi_type == U_RIGHT_TO_LEFT,
          "N0 resolves both brackets to the matching preceding R direction");
  }

  const auto matching_embedding = check_paragraph(
      u"\u05d0(A)\u05d1", 0, "matching embedding direction inside brackets");
  if (matching_embedding.items.size() == 5)
    check(matching_embedding.items[1].weak_bidi_type == U_LEFT_TO_RIGHT &&
              matching_embedding.items[3].weak_bidi_type == U_LEFT_TO_RIGHT,
          "N0 prefers an enclosed strong type matching the embedding direction");

  const auto rtl_embedding = check_paragraph(
      u"AB(A)\u05d0", 1, "L bracket pair in RTL context");
  if (rtl_embedding.items.size() == 6)
    check(rtl_embedding.items[2].weak_bidi_type == U_LEFT_TO_RIGHT &&
              rtl_embedding.items[4].weak_bidi_type == U_LEFT_TO_RIGHT,
          "N0 uses the preceding opposite strong direction in RTL paragraphs");

  const auto nested = check_paragraph(
      u"\u05d0(\u05d1[A]\u05d2)A", 0,
      "nested bracket pairs are processed in opening order");
  check(nested.items.size() == 9,
        "nested fixture returns all bracket and text code points");

  const auto equivalent = check_paragraph(
      u"\u2329\u05d0\u3009", 0,
      "deprecated and canonical closing brackets match");
  if (equivalent.items.size() == 3)
    check(equivalent.items[0].weak_bidi_type ==
              equivalent.items[2].weak_bidi_type,
          "equivalent closing forms resolve both ends of the bracket pair");

  std::u16string overflow(64, u'(');
  overflow += u"\u05d0";
  overflow.append(64, u')');
  check_paragraph(overflow, 0, "BD16 bracket-stack overflow fallback");

  const std::string partial_text = utf8(u"\u05d0(\u05d1)A");
  BidiExplicitWindow partial;
  check(resolve_bidi_weak_types_window(
            partial_text, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 2, 1,
            &partial) == BidiExplicitWindowStatus::ok,
        "partial viewport uses bounded complete-paragraph N0 context");
  check(partial.items.size() == 1 &&
            partial.items.front().weak_bidi_type == U_RIGHT_TO_LEFT &&
            partial.items.front().resolved_level == 1,
        "partial viewport preserves the paired bracket's resolved direction");

  constexpr std::size_t n0_limit =
      plainroot::render::prototype::kBidiWeakN0MaximumParagraphBytes;
  const std::string alef = utf8(u"\u05d0");
  std::string maximum_paragraph = alef + "(";
  while (maximum_paragraph.size() + alef.size() + 2 <= n0_limit)
    maximum_paragraph += alef;
  maximum_paragraph.append(n0_limit - maximum_paragraph.size() - 2, ' ');
  maximum_paragraph += ")A";
  BidiExplicitWindow maximum_window;
  check(maximum_paragraph.size() == n0_limit &&
            resolve_bidi_weak_types_window(
                maximum_paragraph,
                PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
                n0_limit - 2, 1, &maximum_window) ==
                BidiExplicitWindowStatus::ok,
        "N0 analyzes a maximum-size complete paragraph with a small viewport");
  check(maximum_window.items.size() == 1 &&
            maximum_window.items.front().codepoint == ')' &&
            maximum_window.items.front().weak_bidi_type == U_RIGHT_TO_LEFT,
        "maximum-size analysis preserves bracket context outside the viewport");
}

void weak_checkpoints_replay_long_terminator_runs_with_bounded_reads() {
  constexpr std::size_t stride =
      plainroot::render::prototype::kBidiWeakCheckpointStrideBytes;
  const std::string rtl_prefix = utf8(u"\u05d0");
  const std::size_t terminator_run_length = stride * 3 + 19;
  const std::string paragraph =
      rtl_prefix + std::string(stride - rtl_prefix.size(), ' ') +
      std::string(terminator_run_length, '$') + "5";
  const std::size_t target = stride * 2 + 37;

  BidiWeakIndex index;
  check(build_bidi_weak_index(
            paragraph, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO,
            &index) == BidiExplicitWindowStatus::ok,
        "weak checkpoints index a terminator run spanning multiple blocks");
  if (index.status != BidiExplicitWindowStatus::ok) return;

  BidiExplicitWindow reference;
  check(resolve_bidi_weak_types_window(
            paragraph, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO,
            target, 1, &reference) == BidiExplicitWindowStatus::ok,
        "one-shot analysis resolves a terminator inside the long run");
  BidiExplicitWindow replayed;
  check(resolve_bidi_weak_types_window(index, paragraph, target, 1,
                                       &replayed) ==
            BidiExplicitWindowStatus::ok,
        "checkpoint replay resolves a terminator inside the long run");
  check(reference.items.size() == 1 && replayed.items.size() == 1,
        "both analyses return only the requested terminator");
  if (reference.items.size() == 1 && replayed.items.size() == 1) {
    check(reference.items.front().weak_bidi_type == U_EUROPEAN_NUMBER,
          "terminators adjacent to the following EN resolve to EN");
    check(replayed.items.front().weak_bidi_type ==
              reference.items.front().weak_bidi_type,
          "checkpointed long-run class matches the one-shot result");
  }
  check(replayed.source_bytes_scanned < 128,
        "pre-resolved ET checkpoint avoids scanning the rest of a long run");

  const std::string rtl_suffix = utf8(u"\u05d0");
  const std::string neutral_paragraph =
      rtl_prefix + std::string(stride + 1 - rtl_prefix.size(), ' ') +
      std::string(terminator_run_length, '$') + rtl_suffix;
  BidiWeakIndex neutral_index;
  check(build_bidi_weak_index(
            neutral_paragraph,
            PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO,
            &neutral_index) == BidiExplicitWindowStatus::ok,
        "weak checkpoints index a terminator run resolved by RTL context");
  if (neutral_index.status != BidiExplicitWindowStatus::ok) return;
  check(neutral_index.long_terminator_runs.size() == 1,
        "index records a long terminator run that starts after a checkpoint");

  BidiExplicitWindow neutral_reference;
  BidiExplicitWindow neutral_replayed;
  check(resolve_bidi_weak_types_window(
            neutral_paragraph,
            PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO, target, 1,
            &neutral_reference) == BidiExplicitWindowStatus::ok,
        "one-shot analysis resolves an unbounded terminator run as neutral");
  check(resolve_bidi_weak_types_window(neutral_index, neutral_paragraph,
                                       target, 1, &neutral_replayed) ==
            BidiExplicitWindowStatus::ok,
        "checkpoint replay resolves an unbounded terminator run as neutral");
  check(neutral_reference.items.size() == 1 &&
            neutral_replayed.items.size() == 1,
        "neutral-run analyses return only the requested terminator");
  if (neutral_reference.items.size() == 1 &&
      neutral_replayed.items.size() == 1) {
    check(neutral_reference.items.front().weak_bidi_type ==
              U_RIGHT_TO_LEFT,
          "W6-neutral terminators resolve to R through N1");
    check(neutral_replayed.items.front().weak_bidi_type ==
              neutral_reference.items.front().weak_bidi_type,
          "checkpoint preserves the ET run's cached neutral resolution");
  }
  check(neutral_replayed.source_bytes_scanned < 128,
        "neutral ET replay reads only from the nearby checkpoint");

  const std::size_t run_start = stride + 1;
  BidiExplicitWindow start_reference;
  BidiExplicitWindow start_replayed;
  check(resolve_bidi_weak_types_window(
            neutral_paragraph,
            PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO, run_start, 1,
            &start_reference) == BidiExplicitWindowStatus::ok,
        "one-shot analysis resolves the first terminator in the long run");
  check(resolve_bidi_weak_types_window(neutral_index, neutral_paragraph,
                                       run_start, 1, &start_replayed) ==
            BidiExplicitWindowStatus::ok,
        "checkpoint replay resolves a long run starting just after a block");
  check(start_reference.items.size() == 1 && start_replayed.items.size() == 1,
        "run-start analyses return one terminator");
  if (start_reference.items.size() == 1 && start_replayed.items.size() == 1)
    check(start_replayed.items.front().weak_bidi_type ==
              start_reference.items.front().weak_bidi_type,
          "run-start checkpoint replay matches full analysis");
  check(start_replayed.source_bytes_scanned < 128,
        "long-run metadata bounds replay when the query starts at run start");
}

void weak_checkpoints_preserve_boundary_context() {
  constexpr std::size_t stride =
      plainroot::render::prototype::kBidiWeakCheckpointStrideBytes;
  const auto check_single = [&](const std::string& paragraph,
                                std::uint32_t direction, std::size_t offset,
                                std::size_t length, std::int8_t expected,
                                std::string_view label) {
    BidiWeakIndex index;
    check(build_bidi_weak_index(paragraph, direction, &index) ==
              BidiExplicitWindowStatus::ok,
          std::string(label) + ": checkpoint index builds");
    if (index.status != BidiExplicitWindowStatus::ok) return;

    BidiExplicitWindow reference;
    BidiExplicitWindow replayed;
    check(resolve_bidi_weak_types_window(paragraph, direction, offset, length,
                                         &reference) ==
              BidiExplicitWindowStatus::ok,
          std::string(label) + ": reference window resolves");
    check(resolve_bidi_weak_types_window(index, paragraph, offset, length,
                                         &replayed) ==
              BidiExplicitWindowStatus::ok,
          std::string(label) + ": checkpoint window resolves");
    check(reference.items.size() == 1 && replayed.items.size() == 1,
          std::string(label) + ": each query returns one code point");
    if (reference.items.size() == 1 && replayed.items.size() == 1) {
      check(reference.items.front().weak_bidi_type == expected,
            std::string(label) + ": reference class matches expectation");
      check(replayed.items.front().weak_bidi_type == expected,
            std::string(label) + ": checkpoint preserves boundary state");
    }
  };

  const std::string rtl = utf8(u"\u05d0");
  const std::string combining = utf8(u"\u0301");
  const std::string mark_paragraph =
      rtl + std::string(stride - rtl.size() - 1, ' ') + "A" + combining;
  check_single(mark_paragraph, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO,
               stride, combining.size(), U_LEFT_TO_RIGHT,
               "W1 combining mark across checkpoint");

  const std::string alef = utf8(u"\u0627");
  const std::string arabic_number_paragraph =
      std::string(stride - alef.size(), ' ') + alef + "1";
  check_single(arabic_number_paragraph,
               PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO, stride,
               1, U_ARABIC_NUMBER, "W2 Arabic number across checkpoint");

  const std::string separator_paragraph =
      rtl + std::string(stride - rtl.size() - 1, ' ') + "1.2";
  check_single(separator_paragraph,
               PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO, stride,
               1, U_EUROPEAN_NUMBER,
               "W4 separator sequence across checkpoint");

  const std::string w7_paragraph = std::string(stride - 1, ' ') + "A1";
  check_single(w7_paragraph, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO,
               stride, 1, U_LEFT_TO_RIGHT,
               "W7 prior strong direction across checkpoint");
}

}  // namespace

int main() {
  explicit_level_and_class_cases();
  rejects_unsupported_and_invalid_inputs();
  checkpoints_preserve_open_override_state();
  large_source_retains_only_the_requested_window();
  weak_types_resolve_rules_one_through_seven();
  neutral_rules_resolve_context_and_long_runs();
  bounded_paired_brackets_resolve_n0_against_icu();
  weak_checkpoints_replay_long_terminator_runs_with_bounded_reads();
  weak_checkpoints_preserve_boundary_context();
  return failures == 0 ? 0 : 1;
}
