#include <plainroot/render/text.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;

struct ContextDeleter {
  void operator()(plainroot_render_text_context* context) const {
    plainroot_render_text_context_destroy(context);
  }
};

struct LayoutDeleter {
  void operator()(plainroot_render_text_layout* layout) const {
    plainroot_render_text_layout_destroy(layout);
  }
};

using Context = std::unique_ptr<plainroot_render_text_context, ContextDeleter>;
using Layout = std::unique_ptr<plainroot_render_text_layout, LayoutDeleter>;

struct Scenario final {
  std::string_view name;
  std::string_view pattern;
  std::uint32_t direction;
  const char* language;
};

constexpr Scenario kScenarios[] = {
    {"latin", "The quick brown fox jumps over the lazy dog. ",
     PLAINROOT_RENDER_TEXT_LTR, "en"},
    {"combining", "e\xcc\x81", PLAINROOT_RENDER_TEXT_LTR, "en"},
    {"arabic-dense", "\xd8\xb4\xd9\x8e\xd9\x91", PLAINROOT_RENDER_TEXT_RTL,
     "ar"},
    {"mixed-rtl",
     "\xd8\xb4\xd9\x8e "
     "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d Plainroot 123! ",
     PLAINROOT_RENDER_TEXT_RTL, "ar"},
};

bool parse_size(std::string_view text, std::size_t* value) {
  if (value == nullptr || text.empty()) return false;
  const auto result =
      std::from_chars(text.data(), text.data() + text.size(), *value);
  return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

const Scenario* find_scenario(std::string_view name) {
  for (const auto& scenario : kScenarios)
    if (scenario.name == name) return &scenario;
  return nullptr;
}

std::vector<char> load_font() {
  std::vector<std::string> paths;
  if (const char* configured = std::getenv("PLAINROOT_RENDER_TEST_FONT"))
    paths.emplace_back(configured);
  paths.insert(paths.end(),
               {
                   "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                   "/usr/share/fonts/TTF/DejaVuSans.ttf",
                   "/usr/local/share/fonts/DejaVuSans.ttf",
               });
  for (const auto& path : paths) {
    std::ifstream input(path, std::ios::binary);
    if (!input) continue;
    std::vector<char> bytes{std::istreambuf_iterator<char>(input),
                            std::istreambuf_iterator<char>()};
    if (!bytes.empty()) return bytes;
  }
  return {};
}

std::uint64_t current_rss_bytes() {
  std::ifstream status("/proc/self/statm");
  std::uint64_t virtual_pages = 0;
  std::uint64_t resident_pages = 0;
  if (!(status >> virtual_pages >> resident_pages)) return 0;
  (void)virtual_pages;
  const long page_size = sysconf(_SC_PAGESIZE);
  return page_size > 0 ? resident_pages * static_cast<std::uint64_t>(page_size)
                       : 0;
}

std::uint64_t peak_rss_bytes() {
  std::ifstream status("/proc/self/status");
  std::string line;
  while (std::getline(status, line)) {
    if (line.compare(0, 6, "VmHWM:") != 0) continue;
    const auto value_start = line.find_first_of("0123456789");
    if (value_start == std::string::npos) return 0;
    try {
      return std::stoull(line.substr(value_start)) * 1024;
    } catch (...) {
      return 0;
    }
  }
  return 0;
}

Context create_context(const std::vector<char>& font_bytes) {
  plainroot_render_text_context_options_v1 options{};
  options.struct_size = sizeof(options);
  options.font_data = font_bytes.data();
  options.font_data_size = font_bytes.size();
  return Context(plainroot_render_text_context_create_v1(&options));
}

std::string make_line(const Scenario& scenario, std::size_t byte_count) {
  std::string text;
  text.reserve(byte_count);
  while (text.size() + scenario.pattern.size() <= byte_count)
    text.append(scenario.pattern);
  text.append(byte_count - text.size(), 'x');
  return text;
}

int run(const Scenario& scenario, std::size_t line_bytes,
        std::size_t line_count) {
  if (line_bytes < scenario.pattern.size() || line_bytes > 1024 * 1024 ||
      line_count == 0 || line_count > 64) {
    std::cerr << "LINE_BYTES must be pattern size..1048576 and LINES 1..64\n";
    return 2;
  }

  const auto font_bytes = load_font();
  if (font_bytes.empty()) {
    std::cerr << "could not load DejaVu Sans; set PLAINROOT_RENDER_TEST_FONT\n";
    return 1;
  }
  auto context = create_context(font_bytes);
  if (!context) {
    std::cerr << "could not create a text context from the test font\n";
    return 1;
  }

  std::vector<std::string> lines;
  lines.reserve(line_count);
  const std::string line = make_line(scenario, line_bytes);
  for (std::size_t index = 0; index < line_count; ++index)
    lines.push_back(line);

  const std::uint64_t rss_before = current_rss_bytes();
  std::vector<Layout> layouts;
  layouts.reserve(line_count);
  std::uint64_t total_glyphs = 0;
  double shape_ms = 0.0;
  double shape_max_ms = 0.0;
  for (const auto& text : lines) {
    plainroot_render_text_layout_options_v1 options{};
    options.struct_size = sizeof(options);
    options.utf8 = text.data();
    options.utf8_length = static_cast<std::uint32_t>(text.size());
    options.font_size = 16.0F;
    options.direction = scenario.direction;
    options.language = scenario.language;

    const auto started = Clock::now();
    Layout layout(
        plainroot_render_text_layout_create_v1(context.get(), &options));
    const double elapsed =
        std::chrono::duration<double, std::milli>(Clock::now() - started)
            .count();
    if (!layout) {
      std::cerr << "layout failed for scenario " << scenario.name << '\n';
      return 1;
    }
    const auto glyph_count =
        plainroot_render_text_layout_glyph_count(layout.get());
    if (glyph_count == 0) {
      std::cerr << "layout produced no glyphs for scenario " << scenario.name
                << '\n';
      return 1;
    }
    total_glyphs += glyph_count;
    shape_ms += elapsed;
    shape_max_ms = std::max(shape_max_ms, elapsed);
    layouts.push_back(std::move(layout));
  }

  const auto caret_started = Clock::now();
  std::uint64_t total_caret_stops = 0;
  std::size_t maximum_caret_stops = 0;
  for (const auto& layout : layouts) {
    const std::size_t count =
        plainroot_render_text_layout_caret_stop_count_v1(layout.get());
    if (count == 0) {
      std::cerr << "caret map failed for scenario " << scenario.name << '\n';
      return 1;
    }
    total_caret_stops += count;
    maximum_caret_stops = std::max(maximum_caret_stops, count);
  }
  const double caret_ms =
      std::chrono::duration<double, std::milli>(Clock::now() - caret_started)
          .count();
  const std::uint64_t rss_after = current_rss_bytes();

  std::cout << "scenario=" << scenario.name << " line_bytes=" << line_bytes
            << " lines=" << line_count << " total_glyphs=" << total_glyphs
            << " total_caret_stops=" << total_caret_stops
            << " max_caret_stops_per_line=" << maximum_caret_stops
            << " shape_total_ms=" << shape_ms
            << " shape_max_line_ms=" << shape_max_ms
            << " caret_maps_total_ms=" << caret_ms
            << " rss_before_bytes=" << rss_before
            << " rss_after_bytes=" << rss_after << " rss_delta_bytes="
            << (rss_after > rss_before ? rss_after - rss_before : 0)
            << " peak_rss_bytes=" << peak_rss_bytes() << '\n';
  return 0;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 4) {
    std::cerr << "usage: " << argv[0]
              << " SCENARIO LINE_BYTES LINES\nscenarios:";
    for (const auto& scenario : kScenarios) std::cerr << ' ' << scenario.name;
    std::cerr << '\n';
    return 2;
  }

  std::size_t line_bytes = 0;
  std::size_t line_count = 0;
  const Scenario* scenario = find_scenario(argv[1]);
  if (scenario == nullptr || !parse_size(argv[2], &line_bytes) ||
      !parse_size(argv[3], &line_count)) {
    std::cerr << "invalid scenario or numeric argument\n";
    return 2;
  }
  return run(*scenario, line_bytes, line_count);
}
