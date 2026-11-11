#include "text_bidi_explicit_window.hpp"

#include <plainroot/render/text.h>

#include <unicode/uchar.h>
#include <unicode/ubidi.h>
#include <unicode/ustring.h>

#include <cstdint>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using plainroot::render::prototype::BidiExplicitWindow;
using plainroot::render::prototype::BidiExplicitWindowStatus;
using plainroot::render::prototype::resolve_bidi_explicit_window;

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
  check(resolve_bidi_explicit_window(
            "x", PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0, 0x10001,
            &output) == BidiExplicitWindowStatus::invalid_request,
        "window byte limit is enforced");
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
}

}  // namespace

int main() {
  explicit_level_and_class_cases();
  rejects_unsupported_and_invalid_inputs();
  large_source_retains_only_the_requested_window();
  return failures == 0 ? 0 : 1;
}
