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
using plainroot::render::prototype::build_bidi_explicit_index;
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
    check(weak_output.source_bytes_scanned == source_size * 2,
          "weak bidi pass reports its explicit and weak paragraph scans");
    check(weak_output.retained_capacity_bytes < source_size / 8,
          "large weak bidi result capacity stays bounded by the window");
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
  // W1 NSM inheritance, W2 EN after AL, W3 AL -> R, W4 separator between
  // ENs, W5 ET adjacent to EN, W6 remaining ET -> ON, and W7 EN after L.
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
      U_LEFT_TO_RIGHT,       U_LEFT_TO_RIGHT,       U_WHITE_SPACE_NEUTRAL,
      U_LEFT_TO_RIGHT,       U_LEFT_TO_RIGHT,       U_LEFT_TO_RIGHT,
      U_WHITE_SPACE_NEUTRAL, U_RIGHT_TO_LEFT,       U_WHITE_SPACE_NEUTRAL,
      U_ARABIC_NUMBER,       U_WHITE_SPACE_NEUTRAL, U_OTHER_NEUTRAL,
      U_OTHER_NEUTRAL,       U_ARABIC_NUMBER,       U_WHITE_SPACE_NEUTRAL,
      U_OTHER_NEUTRAL,       U_LEFT_TO_RIGHT,       U_LEFT_TO_RIGHT,
  };
  check(result.items.size() == std::size(expected),
        "weak bidi fixture provides one expected class per code point");
  if (result.items.size() == std::size(expected)) {
    for (std::size_t i = 0; i < std::size(expected); ++i) {
      check(result.items[i].weak_bidi_type == expected[i],
            "weak bidi class matches W1-W7 fixture expectation");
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
      U_RIGHT_TO_LEFT, U_WHITE_SPACE_NEUTRAL, U_EUROPEAN_NUMBER,
      U_EUROPEAN_NUMBER, U_EUROPEAN_NUMBER};
  check(separator_result.items.size() == std::size(separator_expected),
        "separator fixture returns all code points");
  if (separator_result.items.size() == std::size(separator_expected))
    for (std::size_t i = 0; i < std::size(separator_expected); ++i)
      check(separator_result.items[i].weak_bidi_type == separator_expected[i],
            "W4 resolves a separator between European numbers");

  const std::string terminator_fixture = utf8(u"\u05d0 $5");
  BidiExplicitWindow terminator_result;
  check(resolve_bidi_weak_types_window(
            terminator_fixture, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
            0, terminator_fixture.size(),
            &terminator_result) == BidiExplicitWindowStatus::ok,
        "weak bidi pass resolves European terminators in RTL context");
  constexpr std::int8_t terminator_expected[] = {
      U_RIGHT_TO_LEFT, U_WHITE_SPACE_NEUTRAL, U_EUROPEAN_NUMBER,
      U_EUROPEAN_NUMBER};
  check(terminator_result.items.size() == std::size(terminator_expected),
        "terminator fixture returns all code points");
  if (terminator_result.items.size() == std::size(terminator_expected))
    for (std::size_t i = 0; i < std::size(terminator_expected); ++i)
      check(terminator_result.items[i].weak_bidi_type == terminator_expected[i],
            "W5 resolves terminators adjacent to European numbers");

  BidiExplicitWindow isolate;
  const std::string isolated = "\xe2\x81\xa7x\xe2\x81\xa9";
  check(resolve_bidi_weak_types_window(
            isolated, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0,
            isolated.size(),
            &isolate) == BidiExplicitWindowStatus::unsupported_isolates,
        "weak bidi pass rejects isolates pending isolating run sequences");
  check(isolate.items.empty(),
        "unsupported isolate result does not expose partial weak classes");
}

}  // namespace

int main() {
  explicit_level_and_class_cases();
  rejects_unsupported_and_invalid_inputs();
  checkpoints_preserve_open_override_state();
  large_source_retains_only_the_requested_window();
  weak_types_resolve_rules_one_through_seven();
  return failures == 0 ? 0 : 1;
}
