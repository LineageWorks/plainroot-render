#include "text_bidi_source.hpp"
#include "text_bidi_weak_window.hpp"

#include <plainroot/render/text.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <unicode/ustring.h>
#include <unicode/uchar.h>
#include <unicode/ubidi.h>

namespace {

using plainroot::render::prototype::BidiExplicitWindow;
using plainroot::render::prototype::BidiExplicitWindowStatus;
using plainroot::render::prototype::BidiWeakIndex;
using plainroot::render::prototype::BidiWeakN0IndexStatus;
using plainroot::render::prototype::kBidiExplicitWindowMaximumBytes;
using plainroot::render::prototype::build_bidi_weak_index;
using plainroot::render::prototype::resolve_bidi_weak_types_window;
using plainroot::render::prototype::detail::BidiParagraphSource;
using plainroot::render::prototype::detail::BidiSourceReadStatus;
using plainroot::render::prototype::detail::BidiUtf8Scanner;

int failures = 0;

void check(bool condition, std::string_view message) {
  if (condition)
    return;
  std::cerr << "FAIL: " << message << '\n';
  ++failures;
}

std::string utf8(std::u16string_view text) {
  UErrorCode error = U_ZERO_ERROR;
  std::int32_t length = 0;
  u_strToUTF8(nullptr, 0, &length, reinterpret_cast<const UChar *>(text.data()),
              static_cast<std::int32_t>(text.size()), &error);
  if (error != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(error))
    return {};
  error = U_ZERO_ERROR;
  std::string output(static_cast<std::size_t>(length), '\0');
  u_strToUTF8(output.data(), length, nullptr,
              reinterpret_cast<const UChar *>(text.data()),
              static_cast<std::int32_t>(text.size()), &error);
  if (U_FAILURE(error))
    return {};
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
  const UBiDiLevel *levels =
      U_FAILURE(error) ? nullptr : ubidi_getLevels(bidi, &error);
  std::vector<UBiDiLevel> output;
  if (U_SUCCESS(error) && levels != nullptr)
    output.assign(levels, levels + text.size());
  ubidi_close(bidi);
  return output;
}

struct GeneratedSource final {
  std::string_view bytes;
  std::uint32_t generated_length = 0;
  std::size_t maximum_read = static_cast<std::size_t>(-1);
  std::uint32_t fail_at = std::numeric_limits<std::uint32_t>::max();
  bool changed = false;
  bool cancelled = false;
};

BidiSourceReadStatus
generated_read_at(void *user_data, std::uint32_t byte_offset, char *destination,
                  std::size_t requested_bytes, std::size_t *bytes_read) {
  auto &source = *static_cast<GeneratedSource *>(user_data);
  if (bytes_read == nullptr || destination == nullptr)
    return BidiSourceReadStatus::io_error;
  *bytes_read = 0;
  if (source.cancelled)
    return BidiSourceReadStatus::cancelled;
  if (source.changed)
    return BidiSourceReadStatus::source_changed;
  if (byte_offset >= source.fail_at)
    return BidiSourceReadStatus::io_error;
  const std::size_t length =
      source.bytes.empty() ? source.generated_length : source.bytes.size();
  if (byte_offset > length || requested_bytes > length - byte_offset)
    return BidiSourceReadStatus::io_error;
  const std::size_t available_before_failure = source.fail_at - byte_offset;
  const std::size_t amount = std::min(
      {requested_bytes, source.maximum_read, available_before_failure});
  if (amount == 0)
    return BidiSourceReadStatus::io_error;
  if (source.bytes.empty()) {
    std::memset(destination, 'a', amount);
  } else {
    std::memcpy(destination, source.bytes.data() + byte_offset, amount);
  }
  *bytes_read = amount;
  return BidiSourceReadStatus::ok;
}

BidiParagraphSource make_source(GeneratedSource *storage, std::uint32_t length,
                                std::uint64_t identity,
                                std::uint64_t revision = 1) {
  return {storage, generated_read_at, length, identity, revision};
}

void streamed_bidi_source_handles_boundaries_staleness_and_failures() {
  constexpr std::size_t boundary_offset = 64 * 1024 - 1;
  const std::string paragraph =
      std::string(boundary_offset, 'a') + utf8(u"\u0627") + "5";
  GeneratedSource storage{paragraph, 0, 997};
  auto source = make_source(
      &storage, static_cast<std::uint32_t>(paragraph.size()), 0x1001);

  BidiWeakIndex index;
  check(build_bidi_weak_index(source,
                              PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
                              &index) == BidiExplicitWindowStatus::ok,
        "streamed weak index accepts short reads and a UTF-8 boundary split");
  if (index.status != BidiExplicitWindowStatus::ok)
    return;
  check(index.source_bytes_scanned == paragraph.size(),
        "streamed index scans each source byte once");
  check(index.source_bytes_read == paragraph.size(),
        "short reads are retried until the source range is complete");
  check(index.source_identity == source.identity &&
            index.source_revision == source.revision,
        "streamed index records source identity and revision");

  BidiExplicitWindow output;
  check(resolve_bidi_weak_types_window(index, source, boundary_offset, 2,
                                       &output) == BidiExplicitWindowStatus::ok,
        "checkpoint query decodes a code point crossing an I/O chunk");
  check(output.items.size() == 1 && output.items.front().codepoint == 0x0627,
        "streamed window returns the complete Arabic code point");
  storage.cancelled = true;
  BidiExplicitWindow cancelled_output;
  check(resolve_bidi_weak_types_window(index, source, boundary_offset, 2,
                                       &cancelled_output) ==
            BidiExplicitWindowStatus::cancelled,
        "checkpoint query propagates cooperative source cancellation");
  storage.cancelled = false;
  auto stale_source = source;
  ++stale_source.revision;
  BidiExplicitWindow stale_output;
  check(resolve_bidi_weak_types_window(index, stale_source, boundary_offset, 2,
                                       &stale_output) ==
            BidiExplicitWindowStatus::stale_source,
        "index rejects a source revision changed after indexing");

  storage.changed = true;
  BidiExplicitWindow changed_output;
  check(resolve_bidi_weak_types_window(
            source, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
            boundary_offset, 2,
            &changed_output) == BidiExplicitWindowStatus::source_changed,
        "source change during a range read is reported distinctly");
  storage.changed = false;
  storage.fail_at = static_cast<std::uint32_t>(boundary_offset);
  BidiWeakIndex failed_index;
  check(build_bidi_weak_index(
            source, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
            &failed_index) == BidiExplicitWindowStatus::source_read_failed,
        "I/O failures are propagated instead of producing a partial index");
  storage.fail_at = std::numeric_limits<std::uint32_t>::max();
  storage.cancelled = true;
  BidiWeakIndex cancelled_index;
  check(build_bidi_weak_index(
            source, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
            &cancelled_index) == BidiExplicitWindowStatus::cancelled,
        "file-backed index construction stops when its source is cancelled");
  storage.cancelled = false;

  const std::string invalid_utf8("\xc0\xaf", 2);
  GeneratedSource invalid_storage{invalid_utf8, 0, 1};
  auto invalid_source =
      make_source(&invalid_storage, invalid_utf8.size(), 0x1002);
  BidiWeakIndex invalid_index;
  check(build_bidi_weak_index(
            invalid_source, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
            &invalid_index) == BidiExplicitWindowStatus::invalid_utf8,
        "streamed indexing rejects malformed UTF-8");

  const std::string arabic = utf8(u"\u0627");
  GeneratedSource arabic_storage{arabic, 0, 1};
  auto arabic_source = make_source(&arabic_storage, arabic.size(), 0x1003);
  BidiExplicitWindow split_codepoint;
  check(resolve_bidi_weak_types_window(
            arabic_source, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 1, 1,
            &split_codepoint) == BidiExplicitWindowStatus::invalid_request,
        "streamed range requests cannot split a UTF-8 code point");
}

void streamed_bidi_source_matches_borrowed_memory_results() {
  const std::string paragraph = utf8(u"\u05d0 A\u0301 1.2 \u0627 3 $$4 $A2");
  GeneratedSource storage{paragraph, 0, 5};
  auto source = make_source(
      &storage, static_cast<std::uint32_t>(paragraph.size()), 0x1801);
  BidiExplicitWindow borrowed;
  BidiExplicitWindow streamed;
  check(resolve_bidi_weak_types_window(
            paragraph, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO, 0,
            paragraph.size(), &borrowed) == BidiExplicitWindowStatus::ok,
        "borrowed-memory reference resolves the parity fixture");
  check(resolve_bidi_weak_types_window(
            source, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO, 0,
            static_cast<std::uint32_t>(paragraph.size()),
            &streamed) == BidiExplicitWindowStatus::ok,
        "streaming source resolves the same mixed-direction fixture");
  check(streamed.paragraph_level == borrowed.paragraph_level &&
            streamed.items.size() == borrowed.items.size(),
        "streaming source preserves auto direction and output size");
  if (streamed.items.size() == borrowed.items.size()) {
    for (std::size_t i = 0; i < borrowed.items.size(); ++i) {
      check(streamed.items[i].source_byte_offset ==
                    borrowed.items[i].source_byte_offset &&
                streamed.items[i].codepoint == borrowed.items[i].codepoint &&
                streamed.items[i].explicit_level ==
                    borrowed.items[i].explicit_level &&
                streamed.items[i].weak_bidi_type ==
                    borrowed.items[i].weak_bidi_type,
            "streamed weak analysis matches the borrowed-memory result");
    }
  }

  BidiWeakIndex index;
  check(build_bidi_weak_index(source,
                              PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO,
                              &index) == BidiExplicitWindowStatus::ok,
        "streamed source builds an auto-direction checkpoint index");
  if (index.status != BidiExplicitWindowStatus::ok)
    return;
  const std::uint32_t target = static_cast<std::uint32_t>(paragraph.size() - 1);
  BidiExplicitWindow replayed;
  check(resolve_bidi_weak_types_window(index, source, target, 1, &replayed) ==
            BidiExplicitWindowStatus::ok,
        "streamed source replays a valid final-byte viewport");
  check(replayed.items.size() == 1 && !borrowed.items.empty() &&
            replayed.items.front().weak_bidi_type ==
                borrowed.items.back().weak_bidi_type,
        "streamed checkpoint query matches the full mixed-direction result");
}

void streamed_bidi_index_batches_stable_ascii_number_runs() {
  constexpr std::uint32_t stride =
      plainroot::render::prototype::kBidiWeakCheckpointStrideBytes;
  constexpr std::size_t number_count = 2 * stride + 37;
  const std::array<std::pair<std::string, std::int8_t>, 3> cases{{
      {"A (", static_cast<std::int8_t>(U_LEFT_TO_RIGHT)},
      {utf8(u"\u0627("), static_cast<std::int8_t>(U_ARABIC_NUMBER)},
      {utf8(u"\u05d0("), static_cast<std::int8_t>(U_EUROPEAN_NUMBER)},
  }};

  for (std::size_t case_index = 0; case_index < cases.size(); ++case_index) {
    const auto &[prefix, expected_number_type] = cases[case_index];
    const std::size_t number_start = prefix.size();
    const std::string paragraph =
        prefix + std::string(number_count, '1') + ")Z";
    GeneratedSource storage{paragraph, 0, 1009};
    const auto source = make_source(
        &storage, static_cast<std::uint32_t>(paragraph.size()),
        0x2c10 + case_index);

    BidiWeakIndex index;
    check(build_bidi_weak_index(
              source, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
              &index) == BidiExplicitWindowStatus::ok,
          "streamed index batches a long ASCII number run");
    if (index.status != BidiExplicitWindowStatus::ok)
      continue;

    for (const std::size_t run_index : {0U, 1U, 2U}) {
      const std::size_t target = number_start + run_index * stride + 4;
      const std::size_t window_start = target - 2;
      BidiExplicitWindow window;
      BidiExplicitWindow reference;
      check(resolve_bidi_weak_types_window(
                index, source, static_cast<std::uint32_t>(window_start), 12,
                &window) == BidiExplicitWindowStatus::ok,
            "checkpoint query replays a window inside the batched number run");
      check(resolve_bidi_weak_types_window(
                paragraph, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
                window_start, 12, &reference) == BidiExplicitWindowStatus::ok,
            "borrowed reference resolves the matching bounded number window");
      check(window.items.size() == 12,
            "batched number query returns the complete requested window");
      for (const auto &item : window.items) {
        const auto expected = std::lower_bound(
            reference.items.begin(), reference.items.end(),
            item.source_byte_offset,
            [](const auto &candidate, std::uint32_t source_offset) {
              return candidate.source_byte_offset < source_offset;
            });
        check(expected != reference.items.end() &&
                  expected->source_byte_offset == item.source_byte_offset &&
                  expected->weak_bidi_type == item.weak_bidi_type &&
                  expected->resolved_level == item.resolved_level,
              "batched checkpoint output matches full-paragraph analysis");
      }
    }

    BidiExplicitWindow first_digit;
    check(resolve_bidi_weak_types_window(
              paragraph, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
              number_start, 1, &first_digit) == BidiExplicitWindowStatus::ok &&
              first_digit.items.size() == 1 &&
              first_digit.items.front().weak_bidi_type == expected_number_type,
          "number-run fixture exercises the expected W7 or W2 result");

    for (const std::size_t bracket_offset : {number_start - 1,
                                             number_start + number_count}) {
      BidiExplicitWindow indexed_bracket;
      BidiExplicitWindow reference_bracket;
      check(resolve_bidi_weak_types_window(
                index, source, static_cast<std::uint32_t>(bracket_offset), 1,
                &indexed_bracket) == BidiExplicitWindowStatus::ok,
            "source index resolves a bracket adjacent to a batched number run");
      check(resolve_bidi_weak_types_window(
                paragraph, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
                bracket_offset, 1, &reference_bracket) ==
                BidiExplicitWindowStatus::ok,
            "borrowed reference resolves the matching paired bracket");
      check(indexed_bracket.items.size() == 1 &&
                reference_bracket.items.size() == 1 &&
                indexed_bracket.items.front().weak_bidi_type ==
                    reference_bracket.items.front().weak_bidi_type &&
                indexed_bracket.items.front().resolved_level ==
                    reference_bracket.items.front().resolved_level,
            "batched N0 counts preserve both paired bracket directions");
    }
  }
}

void streamed_bidi_auto_direction_skips_ascii_neutral_prefix() {
  constexpr std::uint32_t neutral_count =
      3 * plainroot::render::prototype::kBidiWeakCheckpointStrideBytes + 11;
  const std::string paragraph = std::string(neutral_count, '7') + "_A";
  GeneratedSource storage{paragraph, 0, 997};
  const auto source = make_source(&storage,
                                 static_cast<std::uint32_t>(paragraph.size()),
                                 0x2c18);

  BidiWeakIndex index;
  check(build_bidi_weak_index(
            source, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO, &index) ==
            BidiExplicitWindowStatus::ok,
        "automatic paragraph direction scans a long neutral ASCII prefix");
  check(index.status == BidiExplicitWindowStatus::ok &&
            index.paragraph_level == 0,
        "ASCII European numbers and punctuation preserve first strong LTR");
  check(index.source_bytes_scanned == 2 * paragraph.size(),
        "automatic direction and indexed bidi passes account for each scan");
}

void bidi_source_scanner_consumes_bounded_ascii_runs() {
  constexpr std::uint32_t digit_count = 2 * 64 * 1024 + 17;
  const std::string paragraph = std::string(digit_count, '7') + "!A \t\n";
  GeneratedSource storage{paragraph, 0, 997};
  const auto source = make_source(&storage,
                                 static_cast<std::uint32_t>(paragraph.size()),
                                 0x2c20);
  BidiUtf8Scanner scanner(source);
  check(scanner.seek(0) == BidiExplicitWindowStatus::ok,
        "ASCII run scanner seeks to the source start");

  std::uint32_t consumed = 0;
  check(scanner.consume_ascii_digits(digit_count + 10, &consumed) ==
                BidiExplicitWindowStatus::ok &&
            consumed == digit_count,
        "ASCII digit scan crosses scanner buffers and short source reads");

  consumed = 0;
  check(scanner.consume_ascii_paragraph_neutrals(10, &consumed) ==
                BidiExplicitWindowStatus::ok &&
            consumed == 1,
        "paragraph-neutral scan stops before the first ASCII strong letter");

  std::uint32_t byte_start = 0;
  std::uint32_t byte_end = 0;
  std::uint32_t codepoint = 0;
  bool has_value = false;
  check(scanner.next(&byte_start, &byte_end, &codepoint, &has_value) ==
                BidiExplicitWindowStatus::ok &&
            has_value && codepoint == 'A',
        "ASCII run scanning leaves the first strong character unconsumed");

  consumed = 0;
  check(scanner.consume_ascii_paragraph_neutrals(10, &consumed) ==
                BidiExplicitWindowStatus::ok &&
            consumed == 1,
        "paragraph-neutral scan accepts printable punctuation and space");
  check(scanner.next(&byte_start, &byte_end, &codepoint, &has_value) ==
                BidiExplicitWindowStatus::ok &&
            has_value && codepoint == '\t',
        "ASCII control whitespace is left to the Unicode bidi path");
}

void implicit_levels_match_icu_for_supported_mixed_paragraphs() {
  const auto check_case = [](std::u16string_view text,
                             std::uint32_t paragraph_direction,
                             UBiDiLevel icu_paragraph_level) {
    const std::string paragraph = utf8(text);
    const auto expected = icu_resolved_levels(text, icu_paragraph_level);
    check(!paragraph.empty() && expected.size() == text.size(),
          "ICU reference is available for the implicit-level fixture");
    if (paragraph.empty() || expected.size() != text.size()) return;

    GeneratedSource storage{paragraph, 0, 3};
    const auto source = make_source(
        &storage, static_cast<std::uint32_t>(paragraph.size()), 0x1a01);
    BidiExplicitWindow borrowed;
    BidiExplicitWindow streamed;
    BidiExplicitWindow indexed;
    BidiWeakIndex index;
    check(resolve_bidi_weak_types_window(
              paragraph, paragraph_direction, 0, paragraph.size(),
              &borrowed) == BidiExplicitWindowStatus::ok,
          "borrowed-memory weak analysis resolves the implicit-level fixture");
    check(resolve_bidi_weak_types_window(
              source, paragraph_direction, 0,
              static_cast<std::uint32_t>(paragraph.size()),
              &streamed) == BidiExplicitWindowStatus::ok,
          "file-backed weak analysis resolves the implicit-level fixture");
    check(build_bidi_weak_index(source, paragraph_direction, &index) ==
              BidiExplicitWindowStatus::ok,
          "file-backed checkpoint index builds for the implicit-level fixture");
    if (index.status == BidiExplicitWindowStatus::ok)
      check(resolve_bidi_weak_types_window(
                index, source, 0, static_cast<std::uint32_t>(paragraph.size()),
                &indexed) == BidiExplicitWindowStatus::ok,
            "indexed file-backed analysis resolves the implicit-level fixture");
    check(borrowed.items.size() == expected.size() &&
              streamed.items.size() == expected.size() &&
              indexed.items.size() == expected.size(),
          "all analysis paths retain one item per BMP code point");
    if (borrowed.items.size() != expected.size() ||
        streamed.items.size() != expected.size() ||
        indexed.items.size() != expected.size())
      return;

    for (std::size_t i = 0; i < expected.size(); ++i) {
      if (borrowed.items[i].resolved_level != expected[i] ||
          streamed.items[i].resolved_level != expected[i]) {
        std::cerr << "level mismatch direction=" << paragraph_direction
                  << " item=" << i << " codepoint="
                  << borrowed.items[i].codepoint << " explicit="
                  << static_cast<unsigned>(borrowed.items[i].explicit_level)
                  << " type=" << static_cast<int>(borrowed.items[i].weak_bidi_type)
                  << " borrowed="
                  << static_cast<unsigned>(borrowed.items[i].resolved_level)
                  << " streamed="
                  << static_cast<unsigned>(streamed.items[i].resolved_level)
                  << " ICU=" << static_cast<unsigned>(expected[i]) << '\n';
      }
      check(borrowed.items[i].resolved_level == expected[i],
            "borrowed-memory implicit level matches ICU");
      check(streamed.items[i].resolved_level == expected[i],
            "file-backed implicit level matches ICU");
      check(indexed.items[i].resolved_level == expected[i],
            "indexed implicit level matches ICU");
    }
  };

  check_case(u"abc \u05d0\u05d1\u05d2 123 DEF",
             PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0);
  check_case(u"\u05d0\u05d1\u05d2 abc 123 \u05d3",
             PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL, 1);
  check_case(u"\u0627\u0628 12 \u0661\u0662 abc",
             PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL, 1);
  check_case(u"abc 1.2 \u05d0\u05d1 34",
             PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0);

  constexpr char16_t alphabet[] = {
      u'a', u'\u05d0', u'\u0627', u'1', u'\u0661', u' ', u'+', u'$',
      u',', u'!', u'\u0301'};
  std::uint32_t random_state = 0x6d2b79f5U;
  for (const auto direction : {
           PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
           PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL}) {
    const UBiDiLevel icu_level =
        direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR ? 0 : 1;
    for (std::size_t sample = 0; sample < 192; ++sample) {
      random_state = random_state * 1664525U + 1013904223U;
      const std::size_t length = 1 + random_state % 64;
      std::u16string text;
      text.reserve(length);
      for (std::size_t index = 0; index < length; ++index) {
        random_state = random_state * 1664525U + 1013904223U;
        text.push_back(alphabet[random_state % std::size(alphabet)]);
      }
      check_case(text, direction, icu_level);
    }
  }
}

void streamed_bidi_index_uses_bounded_memory_for_a_large_paragraph() {
  constexpr std::uint32_t source_size = 16u * 1024u * 1024u;
  constexpr std::uint32_t window_size = 4096;
  GeneratedSource storage{};
  storage.generated_length = source_size;
  storage.maximum_read = 4093;
  auto source = make_source(&storage, source_size, 0x2001);

  BidiWeakIndex index;
  check(build_bidi_weak_index(source,
                              PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
                              &index) == BidiExplicitWindowStatus::ok,
        "large generated paragraph can be indexed without materializing bytes");
  if (index.status != BidiExplicitWindowStatus::ok)
    return;
  check(index.source_bytes_scanned == source_size &&
            index.source_bytes_read == source_size,
        "large stream scan and source I/O are measured independently");
  check(
      index.retained_capacity_bytes < source_size / 8,
      "large streamed index retains bounded checkpoints, not paragraph bytes");

  BidiExplicitWindow output;
  check(resolve_bidi_weak_types_window(index, source, source_size - window_size,
                                       window_size,
                                       &output) == BidiExplicitWindowStatus::ok,
        "large streamed source resolves a tail viewport from checkpoints");
  check(output.items.size() == window_size,
        "large streamed viewport retains only its requested code points");
  check(output.source_bytes_scanned <=
            index.checkpoint_stride_bytes + window_size,
        "large streamed viewport replays from the nearest checkpoint");
  check(output.source_bytes_read <=
            index.checkpoint_stride_bytes + window_size + 64 * 1024 + 2,
        "large streamed viewport performs bounded source reads");
}

void streamed_bidi_checkpoint_levels_match_icu_across_long_mixed_text() {
  constexpr std::size_t repeat_count = 20000;
  constexpr std::size_t repeats_per_window = 4096;
  const std::u16string_view pattern = u"a \u05d0 12 \u0627 3 ";
  const std::string pattern_utf8 = utf8(pattern);
  std::vector<std::size_t> pattern_byte_offsets;
  pattern_byte_offsets.reserve(pattern.size());
  for (std::size_t i = 0; i < pattern.size(); ++i)
    pattern_byte_offsets.push_back(utf8(pattern.substr(0, i)).size());

  std::u16string text;
  text.reserve(pattern.size() * repeat_count);
  for (std::size_t i = 0; i < repeat_count; ++i) text.append(pattern);
  const std::string paragraph = utf8(text);
  const auto expected = icu_resolved_levels(text, 0);
  check(!pattern_utf8.empty() && expected.size() == text.size(),
        "ICU reference is available for the long mixed paragraph");
  if (pattern_utf8.empty() || expected.size() != text.size()) return;

  GeneratedSource storage{paragraph, 0, 997};
  const auto source = make_source(
      &storage, static_cast<std::uint32_t>(paragraph.size()), 0x1b01);
  BidiWeakIndex index;
  check(build_bidi_weak_index(
            source, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
            &index) == BidiExplicitWindowStatus::ok,
        "long mixed paragraph creates a checkpoint index");
  if (index.status != BidiExplicitWindowStatus::ok) return;
  check(index.retained_capacity_bytes < paragraph.size() / 8,
        "long mixed index retains checkpoints rather than paragraph contents");

  const std::size_t window_byte_length =
      pattern_utf8.size() * repeats_per_window;
  check(window_byte_length <= kBidiExplicitWindowMaximumBytes,
        "mixed checkpoint viewport remains within its bounded result size");
  if (window_byte_length > kBidiExplicitWindowMaximumBytes) return;

  for (const std::size_t first_repeat : {4600U, 8800U, 12500U, 15500U}) {
    const auto byte_offset = first_repeat * pattern_utf8.size();
    BidiExplicitWindow window;
    check(resolve_bidi_weak_types_window(
              index, source, static_cast<std::uint32_t>(byte_offset),
              static_cast<std::uint32_t>(window_byte_length),
              &window) == BidiExplicitWindowStatus::ok,
          "mixed checkpoint query resolves a bounded window");
    if (window.status != BidiExplicitWindowStatus::ok) continue;
    check(window.source_bytes_scanned <=
              index.checkpoint_stride_bytes + window_byte_length + 4,
          "mixed viewport replay scans from its nearest checkpoint");
    check(window.source_bytes_read <=
              index.checkpoint_stride_bytes + window_byte_length +
                  64 * 1024 + 4,
          "mixed viewport replay keeps source I/O bounded");
    for (const auto &item : window.items) {
      const auto repeat = item.source_byte_offset / pattern_utf8.size();
      const auto local_byte = item.source_byte_offset % pattern_utf8.size();
      const auto local = std::find(pattern_byte_offsets.begin(),
                                   pattern_byte_offsets.end(), local_byte);
      check(local != pattern_byte_offsets.end(),
            "checkpoint result begins on a known UTF-8 code point");
      if (local == pattern_byte_offsets.end()) continue;
      const auto local_index = static_cast<std::size_t>(
          local - pattern_byte_offsets.begin());
      const auto expected_index = repeat * pattern.size() + local_index;
      check(expected_index < expected.size() &&
                item.resolved_level == expected[expected_index],
            "checkpoint-resolved implicit level matches full-paragraph ICU");
    }
  }
}

void streamed_bidi_index_replays_long_neutral_runs() {
  constexpr std::uint32_t stride =
      plainroot::render::prototype::kBidiWeakCheckpointStrideBytes;
  const std::string paragraph = "A" + std::string(stride * 4, ' ') + "B";
  GeneratedSource storage{paragraph, 0, 503};
  auto source = make_source(&storage,
                           static_cast<std::uint32_t>(paragraph.size()),
                           0x2801);

  BidiWeakIndex index;
  check(build_bidi_weak_index(
            source, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
            &index) == BidiExplicitWindowStatus::ok,
        "file-backed index resolves a neutral run spanning checkpoints");
  if (index.status != BidiExplicitWindowStatus::ok) return;
  check(index.long_neutral_runs.size() == 1,
        "file-backed index records the long neutral run direction");

  constexpr std::uint32_t target = stride * 2 + 29;
  BidiExplicitWindow output;
  check(resolve_bidi_weak_types_window(index, source, target, 1, &output) ==
            BidiExplicitWindowStatus::ok,
        "file-backed checkpoint resolves an item inside a long neutral run");
  check(output.items.size() == 1 &&
            output.items.front().weak_bidi_type == U_LEFT_TO_RIGHT,
        "file-backed replay returns the cached N1 direction");
  check(output.source_bytes_scanned < 128,
        "file-backed replay does not read through the rest of the neutral run");
}

void streamed_n0_indexes_long_bracket_context_with_bounded_storage() {
  const std::string hebrew = utf8(u"\u05d0");
  const std::string paragraph =
      hebrew + "   (" + std::string(300 * 1024, ' ') + hebrew + ")A";
  GeneratedSource storage{paragraph, 0, 4093};
  const auto source = make_source(
      &storage, static_cast<std::uint32_t>(paragraph.size()), 0x2b01);

  BidiWeakIndex index;
  check(build_bidi_weak_index(source,
                              PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
                              &index) == BidiExplicitWindowStatus::ok,
        "file-backed N0 indexes a bracket pair beyond the in-memory limit");
  check(index.n0_index_status == BidiWeakN0IndexStatus::complete,
        "long source has a complete bounded N0 index");
  check(index.resolved_brackets.size() == 2,
        "resolved N0 pair retains only its two source endpoints");
  check(index.retained_capacity_bytes < paragraph.size() / 16,
        "long-paragraph N0 and weak indexes remain sparse");
  if (index.status != BidiExplicitWindowStatus::ok ||
      index.n0_index_status != BidiWeakN0IndexStatus::complete)
    return;

  const auto target = static_cast<std::uint32_t>(hebrew.size());
  BidiExplicitWindow reference_neutral;
  const std::string short_paragraph =
      hebrew + "   (" + std::string(16, ' ') + hebrew + ")A";
  check(resolve_bidi_weak_types_window(
            short_paragraph, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
            target, 4, &reference_neutral) == BidiExplicitWindowStatus::ok,
        "short in-memory reference resolves the same bracket context");

  BidiExplicitWindow output;
  check(resolve_bidi_weak_types_window(index, source, target, 1, &output) ==
            BidiExplicitWindowStatus::ok,
        "N0-aware query resolves a neutral range before the opening bracket");
  check(output.items.size() == 1 &&
            output.items.front().weak_bidi_type == U_RIGHT_TO_LEFT,
        "long-source neutral output uses its enclosing bracket context");

  BidiExplicitWindow matching_neutral;
  check(resolve_bidi_weak_types_window(index, source, target, 4,
                                       &matching_neutral) ==
            BidiExplicitWindowStatus::ok,
        "long-source query resolves neutrals and a paired endpoint together");
  check(matching_neutral.items.size() == reference_neutral.items.size(),
        "long-source and complete-paragraph windows return matching sizes");
  if (matching_neutral.items.size() == reference_neutral.items.size())
    for (std::size_t i = 0; i < matching_neutral.items.size(); ++i)
      check(
          matching_neutral.items[i].weak_bidi_type ==
                  reference_neutral.items[i].weak_bidi_type &&
              matching_neutral.items[i].resolved_level ==
                  reference_neutral.items[i].resolved_level,
          "long-source N0/N1 output matches the complete-paragraph reference");

  const auto open_offset = static_cast<std::uint32_t>(hebrew.size() + 3);
  BidiExplicitWindow open_bracket;
  check(resolve_bidi_weak_types_window(index, source, open_offset, 1,
                                       &open_bracket) ==
            BidiExplicitWindowStatus::ok,
        "viewport query returns a bracket resolved outside the viewport");
  check(open_bracket.items.size() == 1 &&
            open_bracket.items.front().weak_bidi_type == U_RIGHT_TO_LEFT,
        "file-backed N0 applies the pair's resolved direction to its endpoint");
}

void streamed_n0_resolves_nested_and_disjoint_pairs_like_full_paragraph() {
  const std::u16string reference_text =
      u"\u05e9\u05dc\u05d5\u05dd (English (\u05e2\u05d1\u05e8\u05d9\u05ea)) "
      u"and (\u0627\u0644\u0639\u0631\u0628\u064a\u0629)";
  const std::string paragraph = utf8(reference_text);
  GeneratedSource storage{paragraph, 0, 17};
  const auto source = make_source(
      &storage, static_cast<std::uint32_t>(paragraph.size()), 0x2b04);

  BidiWeakIndex index;
  check(build_bidi_weak_index(source,
                              PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
                              &index) == BidiExplicitWindowStatus::ok,
        "source-backed N0 indexes nested and disjoint paired brackets");
  check(index.n0_index_status == BidiWeakN0IndexStatus::complete,
        "nested and disjoint source pairs have complete N0 metadata");

  BidiExplicitWindow expected;
  check(resolve_bidi_weak_types_window(
            paragraph, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0,
            paragraph.size(), &expected) == BidiExplicitWindowStatus::ok,
        "full-paragraph bidi reference resolves nested source pairs");
  BidiExplicitWindow actual;
  check(resolve_bidi_weak_types_window(
            index, source, 0, static_cast<std::uint32_t>(paragraph.size()),
            &actual) == BidiExplicitWindowStatus::ok,
        "source-backed window resolves nested source pairs");
  check(actual.items.size() == expected.items.size(),
        "source-backed and full-paragraph N0 windows have matching sizes");
  if (actual.items.size() == expected.items.size()) {
    for (std::size_t i = 0; i < actual.items.size(); ++i) {
      check(actual.items[i].source_byte_offset ==
                    expected.items[i].source_byte_offset &&
                actual.items[i].weak_bidi_type ==
                    expected.items[i].weak_bidi_type &&
                actual.items[i].resolved_level ==
                    expected.items[i].resolved_level,
            "source-backed nested and disjoint N0 matches the paragraph "
            "resolver");
    }
  }
}

void streamed_n0_keeps_ltr_endpoint_as_preceding_strong() {
  const std::string paragraph =
      std::string("A (x") + utf8(u"\u05d0") + ") (" + utf8(u"\u05d0") + ")";
  GeneratedSource storage{paragraph, 0, 2};
  const auto source = make_source(
      &storage, static_cast<std::uint32_t>(paragraph.size()), 0x2b06);

  BidiWeakIndex index;
  check(build_bidi_weak_index(source,
                              PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
                              &index) == BidiExplicitWindowStatus::ok,
        "source-backed N0 indexes a prior LTR-resolved bracket endpoint");
  check(index.n0_index_status == BidiWeakN0IndexStatus::complete,
        "prior LTR-resolved bracket metadata is complete");

  BidiExplicitWindow expected;
  check(resolve_bidi_weak_types_window(
            paragraph, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR, 0,
            paragraph.size(), &expected) == BidiExplicitWindowStatus::ok,
        "full-paragraph bidi resolves the LTR bracket context");
  BidiExplicitWindow actual;
  check(resolve_bidi_weak_types_window(
            index, source, 0, static_cast<std::uint32_t>(paragraph.size()),
            &actual) == BidiExplicitWindowStatus::ok,
        "source-backed bidi resolves the LTR bracket context");
  check(actual.items.size() == expected.items.size(),
        "source-backed and full-paragraph LTR bracket windows match in size");
  if (actual.items.size() == expected.items.size()) {
    for (std::size_t i = 0; i < actual.items.size(); ++i) {
      check(actual.items[i].source_byte_offset ==
                    expected.items[i].source_byte_offset &&
                actual.items[i].weak_bidi_type ==
                    expected.items[i].weak_bidi_type &&
                actual.items[i].resolved_level ==
                    expected.items[i].resolved_level,
            "source-backed LTR endpoint resolution matches the paragraph "
            "resolver");
    }
  }

  const auto second_open = static_cast<std::uint32_t>(paragraph.rfind('('));
  const auto second_open_item =
      std::find_if(actual.items.begin(), actual.items.end(),
                   [second_open](const auto &item) {
                     return item.source_byte_offset == second_open;
                   });
  check(second_open_item != actual.items.end() &&
            second_open_item->weak_bidi_type == U_LEFT_TO_RIGHT,
        "a resolved LTR close bracket remains the preceding N0 strong type");
}

void streamed_n0_completes_at_its_bounded_pair_capacity() {
  constexpr std::size_t pair_count =
      plainroot::render::prototype::kBidiWeakN0MaximumBracketPairs;
  const std::string strong_pair = std::string("(") + utf8(u"\u05d0") + ")";
  std::string paragraph;
  paragraph.reserve(pair_count * strong_pair.size());
  for (std::size_t i = 0; i < pair_count; ++i)
    paragraph += strong_pair;
  GeneratedSource storage{paragraph, 0, 8191};
  const auto source = make_source(
      &storage, static_cast<std::uint32_t>(paragraph.size()), 0x2b05);

  BidiWeakIndex index;
  check(build_bidi_weak_index(source,
                              PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
                              &index) == BidiExplicitWindowStatus::ok,
        "source-backed N0 builds at the configured pair capacity");
  check(index.n0_index_status == BidiWeakN0IndexStatus::complete,
        "the configured maximum pair count remains fully resolved");
  check(index.resolved_brackets.size() == pair_count * 2,
        "the bounded N0 index retains both endpoints for every pair");
  check(index.retained_capacity_bytes < 20 * 1024 * 1024,
        "the bounded maximum N0 index retains less than 20 MiB");
  if (index.n0_index_status != BidiWeakN0IndexStatus::complete)
    return;

  const auto last_open =
      static_cast<std::uint32_t>(paragraph.size() - strong_pair.size());
  BidiExplicitWindow last_bracket;
  check(resolve_bidi_weak_types_window(index, source, last_open, 1,
                                       &last_bracket) ==
            BidiExplicitWindowStatus::ok,
        "the final bracket pair remains queryable at the capacity boundary");
  check(last_bracket.items.size() == 1 &&
            last_bracket.items.front().codepoint == '(',
        "the capacity-boundary query returns its opening bracket");
}

void streamed_n0_reports_its_bracket_pair_cap() {
  constexpr std::size_t pair_count =
      plainroot::render::prototype::kBidiWeakN0MaximumBracketPairs + 1;
  const std::string strong_pair = std::string("(") + utf8(u"\u05d0") + ")";
  std::string paragraph;
  paragraph.reserve(pair_count * strong_pair.size());
  for (std::size_t i = 0; i < pair_count; ++i)
    paragraph += strong_pair;
  GeneratedSource storage{paragraph, 0, 8191};
  const auto source = make_source(
      &storage, static_cast<std::uint32_t>(paragraph.size()), 0x2b02);

  BidiWeakIndex index;
  check(build_bidi_weak_index(source,
                              PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
                              &index) == BidiExplicitWindowStatus::ok,
        "bracket-heavy sources keep their weak checkpoint index");
  check(index.n0_index_status == BidiWeakN0IndexStatus::pair_limit_reached,
        "bracket-heavy sources explicitly report the N0 metadata cap");
  check(
      index.resolved_brackets.empty(),
      "an incomplete N0 index is discarded instead of exposing partial pairs");
}

void streamed_n0_reports_bracket_stack_fallback() {
  const std::string paragraph =
      std::string(64, '(') + utf8(u"\u05d0") + std::string(64, ')');
  GeneratedSource storage{paragraph, 0, 7};
  const auto source = make_source(
      &storage, static_cast<std::uint32_t>(paragraph.size()), 0x2b03);

  BidiWeakIndex index;
  check(build_bidi_weak_index(source,
                              PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR,
                              &index) == BidiExplicitWindowStatus::ok,
        "over-depth bracket input still gets a weak and neutral index");
  check(index.n0_index_status ==
            BidiWeakN0IndexStatus::bracket_stack_limit_reached,
        "source-backed N0 reports its 63-entry stack fallback");
  check(index.resolved_brackets.empty(),
        "stack overflow never exposes partial bracket resolutions");
}

} // namespace

int main() {
  streamed_bidi_source_handles_boundaries_staleness_and_failures();
  streamed_bidi_source_matches_borrowed_memory_results();
  streamed_bidi_index_batches_stable_ascii_number_runs();
  streamed_bidi_auto_direction_skips_ascii_neutral_prefix();
  bidi_source_scanner_consumes_bounded_ascii_runs();
  implicit_levels_match_icu_for_supported_mixed_paragraphs();
  streamed_bidi_checkpoint_levels_match_icu_across_long_mixed_text();
  streamed_bidi_index_uses_bounded_memory_for_a_large_paragraph();
  streamed_bidi_index_replays_long_neutral_runs();
  streamed_n0_indexes_long_bracket_context_with_bounded_storage();
  streamed_n0_resolves_nested_and_disjoint_pairs_like_full_paragraph();
  streamed_n0_keeps_ltr_endpoint_as_preceding_strong();
  streamed_n0_completes_at_its_bounded_pair_capacity();
  streamed_n0_reports_its_bracket_pair_cap();
  streamed_n0_reports_bracket_stack_fallback();
  return failures == 0 ? 0 : 1;
}
