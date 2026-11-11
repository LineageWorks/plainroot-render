#include <plainroot/render/text.h>

#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

std::vector<char> load_font() {
  const char *configured = std::getenv("PLAINROOT_RENDER_TEST_FONT");
  const std::string paths[] = {
      configured == nullptr ? "" : configured,
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/TTF/DejaVuSans.ttf",
      "/usr/local/share/fonts/DejaVuSans.ttf",
  };
  for (const auto &path : paths) {
    if (path.empty())
      continue;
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

bool parse_bytes(std::string_view argument, std::size_t *bytes) {
  if (bytes == nullptr)
    return false;
  std::uint64_t value = 0;
  const auto parsed = std::from_chars(argument.data(),
                                      argument.data() + argument.size(), value);
  if (parsed.ec != std::errc{} ||
      parsed.ptr != argument.data() + argument.size() || value < 3 ||
      value > INT32_MAX || value % 3 != 0)
    return false;
  *bytes = static_cast<std::size_t>(value);
  return true;
}

std::uint64_t peak_rss_kib() {
  rusage usage{};
  return getrusage(RUSAGE_SELF, &usage) == 0
             ? static_cast<std::uint64_t>(usage.ru_maxrss)
             : 0;
}

} // namespace

int main(int argc, char **argv) {
  std::size_t byte_count = 0;
  if (argc != 2 || !parse_bytes(argv[1], &byte_count)) {
    std::cerr << "usage: " << argv[0]
              << " BYTES  # multiple of 3; alternating Latin and Hebrew\n";
    return 2;
  }

  const auto font = load_font();
  if (font.empty()) {
    std::cerr << "could not load DejaVu Sans; set PLAINROOT_RENDER_TEST_FONT\n";
    return 1;
  }
  plainroot_render_text_context_options_v1 context_options{};
  context_options.struct_size = sizeof(context_options);
  context_options.font_data = font.data();
  context_options.font_data_size = font.size();
  auto *context = plainroot_render_text_context_create_v1(&context_options);
  if (context == nullptr) {
    std::cerr << "could not create renderer context\n";
    return 1;
  }

  std::string paragraph;
  try {
    paragraph.reserve(byte_count);
    for (std::size_t index = 0; index < byte_count / 3; ++index) {
      paragraph.push_back('A');
      paragraph.append("\xd7\x90", 2);
    }
  } catch (...) {
    plainroot_render_text_context_destroy(context);
    std::cerr << "could not allocate source paragraph\n";
    return 1;
  }

  plainroot_render_text_visual_window_options_v1 options{};
  options.struct_size = sizeof(options);
  options.paragraph.struct_size = sizeof(options.paragraph);
  options.paragraph.utf8 = paragraph.data();
  options.paragraph.utf8_length = static_cast<std::uint32_t>(paragraph.size());
  options.paragraph.font_size = 16.0F;
  options.paragraph.direction = PLAINROOT_RENDER_TEXT_LTR;
  options.paragraph.language = "he";
  options.anchor_document_byte_offset = paragraph.size() / 2;
  options.anchor_affinity = PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
  options.extent_before = 320.0F;
  options.extent_after = 320.0F;
  options.output_budget_bytes = 1024 * 1024;
  options.paragraph_scratch_budget_bytes = 64 * 1024 * 1024;
  options.shaping_work_budget_bytes = 16 * 1024 * 1024;

  const auto rss_before_kib = peak_rss_kib();
  const auto started = Clock::now();
  auto *window =
      plainroot_render_text_visual_window_create_v1(context, &options);
  const double elapsed_ms =
      std::chrono::duration<double, std::milli>(Clock::now() - started).count();
  const auto rss_after_kib = peak_rss_kib();
  if (window == nullptr) {
    plainroot_render_text_context_destroy(context);
    std::cerr << "renderer returned null\n";
    return 1;
  }

  plainroot_render_text_visual_window_metrics_v1 metrics{};
  metrics.struct_size = sizeof(metrics);
  const bool metrics_valid =
      plainroot_render_text_visual_window_get_metrics_v1(window, &metrics) != 0;
  if (!metrics_valid) {
    plainroot_render_text_visual_window_destroy_v1(window);
    plainroot_render_text_context_destroy(context);
    std::cerr << "renderer metrics unavailable\n";
    return 1;
  }

  std::cout
      << "paragraph_bytes=" << paragraph.size() << " status=" << metrics.status
      << " source_bytes_scanned=" << metrics.source_bytes_scanned
      << " modeled_scratch_bytes=" << metrics.paragraph_scratch_bytes_estimate
      << " additional_peak_rss_kib="
      << (rss_after_kib > rss_before_kib ? rss_after_kib - rss_before_kib : 0)
      << " elapsed_ms=" << elapsed_ms << " fragments=" << metrics.fragment_count
      << " carets=" << metrics.caret_count << '\n';

  plainroot_render_text_visual_window_destroy_v1(window);
  plainroot_render_text_context_destroy(context);
  return 0;
}
