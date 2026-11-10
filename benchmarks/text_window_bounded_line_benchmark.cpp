#include "text_window_compare_internal.hpp"
#include "text_window_progressive_internal.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cmath>
#include <fcntl.h>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

using namespace plainroot::render::prototype;
using namespace plainroot::render::prototype::benchmark;
constexpr std::uint64_t kDocumentBase = 32768;

struct GlyphRecord final {
  std::uint32_t cluster = 0;
  std::uint32_t glyph_id = 0;
  std::uint64_t font_id = 0;
  float x = 0.0F;
  float y = 0.0F;
  float advance_x = 0.0F;
  float advance_y = 0.0F;
};

struct Mapping final {
  int fd = -1;
  const char *data = nullptr;
  std::size_t size = 0;

  ~Mapping() {
    if (data != nullptr)
      munmap(const_cast<char *>(data), size);
    if (fd >= 0)
      close(fd);
  }
};

bool collect_full_glyphs(const plainroot_render_text_layout *layout,
                         float anchor_x, const ProgressiveWindowResult &window,
                         std::uint64_t document_base,
                         std::vector<GlyphRecord> *glyphs) {
  glyphs->clear();
  const auto count = plainroot_render_text_layout_glyph_count(layout);
  glyphs->reserve(count);
  for (std::size_t index = 0; index < count; ++index) {
    plainroot_render_text_glyph_v1 glyph{};
    plainroot_render_text_font_v2 font{};
    glyph.struct_size = sizeof(glyph);
    font.struct_size = sizeof(font);
    if (!plainroot_render_text_layout_glyph_v1(layout, index, &glyph) ||
        !plainroot_render_text_layout_glyph_font_v2(layout, index, &font))
      return false;
    bool selected = false;
    for (const auto &fragment : window.window.fragments) {
      if (fragment.document_byte_start < document_base ||
          fragment.document_byte_end < document_base)
        return false;
      const auto first = static_cast<std::uint32_t>(
          fragment.document_byte_start - document_base);
      const auto last = static_cast<std::uint32_t>(fragment.document_byte_end -
                                                   document_base);
      if (glyph.cluster >= first && glyph.cluster < last) {
        selected = true;
        break;
      }
    }
    if (!selected)
      continue;
    glyphs->push_back({glyph.cluster, glyph.glyph_id, font.font_id,
                       glyph.x - anchor_x, glyph.y, glyph.advance_x,
                       glyph.advance_y});
  }
  return true;
}

bool collect_window_glyphs(const ProgressiveWindowResult &window,
                           std::uint64_t document_base,
                           std::vector<GlyphRecord> *glyphs) {
  glyphs->clear();
  for (const auto &fragment : window.window.fragments) {
    if (fragment.document_byte_start < document_base)
      return false;
    const auto byte_base = static_cast<std::uint32_t>(
        fragment.document_byte_start - document_base);
    const auto count =
        plainroot_render_text_layout_glyph_count(fragment.layout.get());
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
      glyphs->push_back({byte_base + glyph.cluster, glyph.glyph_id,
                         font.font_id, glyph.x, glyph.y, glyph.advance_x,
                         glyph.advance_y});
    }
  }
  return true;
}

bool matches_full_layout(const plainroot_render_text_layout *full,
                         const ProgressiveWindowResult &window,
                         std::uint64_t document_base,
                         std::size_t anchor_local) {
  float anchor_x = 0.0F;
  bool anchor_found = false;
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
      anchor_found = true;
      break;
    }
  }
  if (!anchor_found)
    return false;

  std::vector<GlyphRecord> expected;
  std::vector<GlyphRecord> actual;
  if (!collect_window_glyphs(window, document_base, &actual) ||
      !collect_full_glyphs(full, anchor_x, window, document_base, &expected) ||
      expected.size() != actual.size())
    return false;
  const auto order = [](const GlyphRecord &left, const GlyphRecord &right) {
    return std::tie(left.cluster, left.glyph_id, left.x, left.font_id) <
           std::tie(right.cluster, right.glyph_id, right.x, right.font_id);
  };
  std::sort(expected.begin(), expected.end(), order);
  std::sort(actual.begin(), actual.end(), order);
  for (std::size_t index = 0; index < expected.size(); ++index) {
    const auto &left = expected[index];
    const auto &right = actual[index];
    if (left.cluster != right.cluster || left.glyph_id != right.glyph_id ||
        left.font_id != right.font_id || std::abs(left.x - right.x) > 0.1F ||
        std::abs(left.y - right.y) > 0.1F ||
        std::abs(left.advance_x - right.advance_x) > 0.1F ||
        std::abs(left.advance_y - right.advance_y) > 0.1F)
      return false;
  }
  return true;
}

bool run_ascii_window(const plainroot_render_text_context *context,
                      const char *source, std::size_t source_bytes,
                      std::string_view label, bool require_bounded) {
  if (source_bytes == 0 || source_bytes > INT_MAX ||
      source_bytes > std::numeric_limits<std::uint32_t>::max()) {
    std::cerr << label << ": unsupported source length\n";
    return false;
  }
  plainroot_render_text_layout_options_v1 options{};
  options.struct_size = sizeof(options);
  options.utf8 = source;
  options.utf8_length = static_cast<std::uint32_t>(source_bytes);
  options.font_size = 16.0F;
  options.direction = PLAINROOT_RENDER_TEXT_LTR;
  options.language = "en";
  const auto anchor_local = source_bytes / 2;
  const auto result = shape_progressive_ascii_visual_window(
      context, &options, kDocumentBase, kDocumentBase + anchor_local,
      PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING, 960.0F, 960.0F,
      kOutputBudget, kParagraphScratchBudget, kProgressiveShapingWorkBudget);
  if (result.window.status != Status::ok || !result.used_bounded_ascii_path ||
      result.source_bytes_scanned != source_bytes ||
      result.window.paragraph_scratch_bytes_estimate >
          kParagraphScratchBudget ||
      result.window.fragments.empty() || result.window.carets.empty() ||
      (require_bounded && (result.shaped_full_run ||
                           result.shaped_source_bytes >= source_bytes / 8))) {
    std::cerr << label << ": bounded viewport shaping failed; status="
              << static_cast<int>(result.window.status)
              << " scanned=" << result.source_bytes_scanned
              << " shaped=" << result.shaped_source_bytes
              << " scratch=" << result.window.paragraph_scratch_bytes_estimate
              << '\n';
    return false;
  }

  std::cout << label << " source_bytes=" << source_bytes
            << " source_analysis_ms=" << result.source_analysis_ms
            << " shaped_source_bytes=" << result.shaped_source_bytes
            << " scratch_bytes="
            << result.window.paragraph_scratch_bytes_estimate
            << " output_bytes=" << result.window.output_bytes_estimate
            << " expansion_iterations=" << result.expansion_iterations
            << " stabilized_before_full_run="
            << (result.stabilized_before_full_run ? "yes" : "no") << '\n';
  return true;
}

bool run_parity_check(const plainroot_render_text_context *context) {
  constexpr char pattern[] =
      "Plainroot long-line viewport shaping 0123456789. ";
  std::string source;
  source.reserve(4096);
  while (source.size() < 4096)
    source.append(pattern, std::min(sizeof(pattern) - 1, 4096 - source.size()));
  plainroot_render_text_layout_options_v1 options{};
  options.struct_size = sizeof(options);
  options.utf8 = source.data();
  options.utf8_length = static_cast<std::uint32_t>(source.size());
  options.font_size = 16.0F;
  options.direction = PLAINROOT_RENDER_TEXT_LTR;
  options.language = "en";
  Layout full(plainroot_render_text_layout_create_v1(context, &options));
  if (!full)
    return false;
  const auto anchor_local = source.size() / 2;
  const auto result = shape_progressive_ascii_visual_window(
      context, &options, kDocumentBase, kDocumentBase + anchor_local,
      PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING, 960.0F, 960.0F,
      kOutputBudget, kParagraphScratchBudget, kProgressiveShapingWorkBudget);
  if (result.window.status != Status::ok ||
      !matches_full_layout(full.get(), result, kDocumentBase, anchor_local)) {
    std::cerr << "bounded ASCII output did not match full layout; status="
              << static_cast<int>(result.window.status) << '\n';
    return false;
  }
  std::cout << "bounded_ascii_full_layout_parity=yes source_bytes="
            << source.size() << '\n';
  return true;
}

bool run_cached_summary_parity_check(
    const plainroot_render_text_context *context) {
  constexpr char pattern[] =
      "Plainroot cached paragraph summary parity 0123456789. ";
  std::string source;
  source.reserve(8192);
  while (source.size() < 8192)
    source.append(pattern, std::min(sizeof(pattern) - 1,
                                    8192 - source.size()));
  PrintableAsciiParagraphSummary summary;
  summary.paragraph_byte_length = source.size();
  summary.starts_with_ascii_letter = true;
  for (const unsigned char value : source) {
    const std::size_t bit = value - 0x20;
    summary.printable_characters[bit / 64] |= std::uint64_t{1} << (bit % 64);
  }

  plainroot_render_text_layout_options_v1 full_options{};
  full_options.struct_size = sizeof(full_options);
  full_options.utf8 = source.data();
  full_options.utf8_length = static_cast<std::uint32_t>(source.size());
  full_options.font_size = 16.0F;
  full_options.direction = PLAINROOT_RENDER_TEXT_LTR;
  full_options.language = "en";
  Layout full(plainroot_render_text_layout_create_v1(context, &full_options));
  if (!full)
    return false;

  constexpr std::size_t slice_offset = 1024;
  constexpr std::size_t slice_length = 6144;
  constexpr std::size_t anchor_local = 4096;
  plainroot_render_text_layout_options_v1 slice_options = full_options;
  slice_options.utf8 = source.data() + slice_offset;
  slice_options.utf8_length = static_cast<std::uint32_t>(slice_length);
  const auto result = shape_progressive_ascii_visual_window_from_slice(
      context, &slice_options, kDocumentBase, summary, slice_offset,
      kDocumentBase + anchor_local,
      PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING, 960.0F, 960.0F,
      kOutputBudget, kParagraphScratchBudget,
      kProgressiveShapingWorkBudget);
  if (result.window.status != Status::ok ||
      !result.used_bounded_ascii_path ||
      result.source_bytes_scanned != slice_length ||
      !matches_full_layout(full.get(), result, kDocumentBase, anchor_local)) {
    std::cerr << "cached-summary slice did not match full layout; status="
              << static_cast<int>(result.window.status)
              << " scanned=" << result.source_bytes_scanned << '\n';
    return false;
  }
  std::cout << "cached_summary_slice_parity=yes paragraph_bytes="
            << summary.paragraph_byte_length << " source_bytes_scanned="
            << result.source_bytes_scanned << '\n';
  return true;
}

bool run_cached_summary_windows(const plainroot_render_text_context *context,
                                const char *source,
                                std::size_t source_bytes,
                                std::uint64_t document_byte_base) {
  if (source == nullptr || source_bytes == 0 ||
      source_bytes > std::numeric_limits<std::uint32_t>::max() ||
      ((source[0] < 'A' || source[0] > 'Z') &&
       (source[0] < 'a' || source[0] > 'z'))) {
    std::cerr << "cached-summary source is not an eligible ASCII paragraph\n";
    return false;
  }

  PrintableAsciiParagraphSummary summary;
  summary.paragraph_byte_length = source_bytes;
  summary.starts_with_ascii_letter = true;
  const auto classify_started = std::chrono::steady_clock::now();
  for (std::size_t offset = 0; offset < source_bytes; ++offset) {
    const auto value = static_cast<unsigned char>(source[offset]);
    if (value < 0x20 || value > 0x7e) {
      std::cerr << "cached-summary source contains unsupported bytes\n";
      return false;
    }
    const std::size_t bit = value - 0x20;
    summary.printable_characters[bit / 64] |=
        std::uint64_t{1} << (bit % 64);
  }
  const double classification_ms = std::chrono::duration<double, std::milli>(
                                      std::chrono::steady_clock::now() -
                                      classify_started)
                                      .count();

  constexpr std::size_t kSourceWindowBytes = 32 * 1024;
  const std::size_t window_bytes = std::min(source_bytes, kSourceWindowBytes);
  const std::array<std::size_t, 3> anchor_positions{
      source_bytes / 4, source_bytes / 2, source_bytes - source_bytes / 4};
  double window_total_ms = 0.0;
  for (const auto anchor_local : anchor_positions) {
    const std::size_t window_start =
        anchor_local > window_bytes / 2
            ? std::min(anchor_local - window_bytes / 2,
                       source_bytes - window_bytes)
            : 0;
    plainroot_render_text_layout_options_v1 options{};
    options.struct_size = sizeof(options);
    options.utf8 = source + window_start;
    options.utf8_length = static_cast<std::uint32_t>(window_bytes);
    options.font_size = 16.0F;
    options.direction = PLAINROOT_RENDER_TEXT_LTR;
    options.language = "en";
    const auto started = std::chrono::steady_clock::now();
    const auto result = shape_progressive_ascii_visual_window_from_slice(
        context, &options, document_byte_base, summary, window_start,
        document_byte_base + anchor_local,
        PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING, 960.0F, 960.0F,
        kOutputBudget, kParagraphScratchBudget,
        kProgressiveShapingWorkBudget);
    window_total_ms += std::chrono::duration<double, std::milli>(
                           std::chrono::steady_clock::now() - started)
                           .count();
    if (result.window.status != Status::ok ||
        !result.used_bounded_ascii_path ||
        result.source_bytes_scanned != window_bytes ||
        result.window.fragments.empty() || result.window.carets.empty()) {
      std::cerr << "cached-summary window failed; status="
                << static_cast<int>(result.window.status)
                << " scanned=" << result.source_bytes_scanned
                << " window_bytes=" << window_bytes << '\n';
      return false;
    }
  }
  std::cout << "cached_summary_windows paragraph_bytes=" << source_bytes
            << " classification_ms=" << classification_ms
            << " viewport_bytes_scanned=" << window_bytes
            << " viewport_samples=" << anchor_positions.size()
            << " viewport_avg_ms="
            << window_total_ms / anchor_positions.size() << '\n';
  return true;
}

bool profile_mapped_file(const plainroot_render_text_context *context,
                         const char *path) {
  Mapping mapping;
  mapping.fd = open(path, O_RDONLY | O_CLOEXEC);
  if (mapping.fd < 0) {
    std::cerr << "could not open source file: " << path << '\n';
    return false;
  }
  struct stat status{};
  if (fstat(mapping.fd, &status) != 0 || status.st_size <= 0) {
    std::cerr << "could not stat source file: " << path << '\n';
    return false;
  }
  mapping.size = static_cast<std::size_t>(status.st_size);
  void *mapped =
      mmap(nullptr, mapping.size, PROT_READ, MAP_PRIVATE, mapping.fd, 0);
  if (mapped == MAP_FAILED) {
    mapping.data = nullptr;
    std::cerr << "could not map source file: " << path << '\n';
    return false;
  }
  mapping.data = static_cast<const char *>(mapped);

  std::size_t line_start = 0;
  std::size_t longest_start = 0;
  std::size_t longest_size = 0;
  for (std::size_t offset = 0; offset <= mapping.size; ++offset) {
    if (offset != mapping.size && mapping.data[offset] != '\n')
      continue;
    if (offset - line_start > longest_size) {
      longest_start = line_start;
      longest_size = offset - line_start;
    }
    line_start = offset + 1;
  }
  if (longest_size == 0) {
    std::cerr << "source file has no non-empty line\n";
    return false;
  }
  return run_ascii_window(context, mapping.data + longest_start, longest_size,
                          "mapped_longest_line_full_scan", true) &&
         run_cached_summary_windows(context, mapping.data + longest_start,
                                    longest_size,
                                    kDocumentBase + longest_start);
}

} // namespace

int main(int argc, char **argv) {
  if (argc > 2) {
    std::cerr << "usage: " << argv[0] << " [FILE_WITH_LONG_ASCII_LINE]\n";
    return 2;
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
  if (!run_parity_check(context.get()))
    return 1;
  if (!run_cached_summary_parity_check(context.get()))
    return 1;

  constexpr char pattern[] =
      "Plainroot large-document ASCII profile 0123456789. ";
  std::string one_mib;
  one_mib.reserve(1024 * 1024);
  while (one_mib.size() < 1024 * 1024)
    one_mib.append(pattern,
                   std::min(sizeof(pattern) - 1, 1024 * 1024 - one_mib.size()));
  if (!run_ascii_window(context.get(), one_mib.data(), one_mib.size(),
                        "synthetic_1m_line", true))
    return 1;

  return argc == 2 && !profile_mapped_file(context.get(), argv[1]) ? 1 : 0;
}
