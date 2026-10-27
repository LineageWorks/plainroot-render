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
  void operator()(plainroot_render_text_context *context) const {
    plainroot_render_text_context_destroy(context);
  }
};

struct LayoutDeleter {
  void operator()(plainroot_render_text_layout *layout) const {
    plainroot_render_text_layout_destroy(layout);
  }
};

using Context = std::unique_ptr<plainroot_render_text_context, ContextDeleter>;
using Layout = std::unique_ptr<plainroot_render_text_layout, LayoutDeleter>;

struct Scenario final {
  std::string_view name;
  std::string_view pattern;
  std::uint32_t direction;
  const char *language;
};

constexpr Scenario kScenarios[] = {
    {"latin", "The quick brown fox jumps over the lazy dog. ",
     PLAINROOT_RENDER_TEXT_LTR, "en"},
    {"arabic-dense", "\xd8\xb4\xd9\x8e\xd9\x91", PLAINROOT_RENDER_TEXT_RTL,
     "ar"},
    {"mixed-rtl",
     "\xd8\xb4\xd9\x8e \xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d "
     "Plainroot 123! ",
     PLAINROOT_RENDER_TEXT_RTL, "ar"},
};

enum class Position { head, middle, tail };

struct Window final {
  std::string text;
  std::size_t source_line_bytes = 0;
  std::size_t source_start = 0;
  std::size_t visible_start = 0;
  std::size_t visible_end = 0;
  std::size_t source_end = 0;
};

bool parse_size(std::string_view text, std::size_t *value) {
  if (value == nullptr || text.empty())
    return false;
  const auto result =
      std::from_chars(text.data(), text.data() + text.size(), *value);
  return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

const Scenario *find_scenario(std::string_view name) {
  for (const auto &scenario : kScenarios)
    if (scenario.name == name)
      return &scenario;
  return nullptr;
}

bool parse_position(std::string_view name, Position *position) {
  if (position == nullptr)
    return false;
  if (name == "head")
    *position = Position::head;
  else if (name == "middle")
    *position = Position::middle;
  else if (name == "tail")
    *position = Position::tail;
  else
    return false;
  return true;
}

const char *position_name(Position position) {
  switch (position) {
  case Position::head:
    return "head";
  case Position::middle:
    return "middle";
  case Position::tail:
    return "tail";
  }
  return "unknown";
}

std::vector<char> load_font() {
  std::vector<std::string> paths;
  if (const char *configured = std::getenv("PLAINROOT_RENDER_TEST_FONT"))
    paths.emplace_back(configured);
  paths.insert(paths.end(),
               {
                   "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                   "/usr/share/fonts/TTF/DejaVuSans.ttf",
                   "/usr/local/share/fonts/DejaVuSans.ttf",
               });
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

std::uint64_t process_memory_kib(std::string_view metric) {
  std::ifstream status("/proc/self/status");
  std::string line;
  while (std::getline(status, line)) {
    if (line.compare(0, metric.size(), metric) != 0)
      continue;
    const auto value_start = line.find_first_of("0123456789");
    if (value_start == std::string::npos)
      return 0;
    try {
      return std::stoull(line.substr(value_start));
    } catch (...) {
      return 0;
    }
  }
  return 0;
}

Context create_context(const std::vector<char> &font_bytes) {
  plainroot_render_text_context_options_v1 options{};
  options.struct_size = sizeof(options);
  options.font_data = font_bytes.data();
  options.font_data_size = font_bytes.size();
  return Context(plainroot_render_text_context_create_v1(&options));
}

Window make_window(const Scenario &scenario, std::size_t source_bytes,
                   std::size_t visible_bytes, std::size_t context_bytes,
                   Position position) {
  const std::size_t pattern_bytes = scenario.pattern.size();
  const std::size_t source_units = source_bytes / pattern_bytes;
  const std::size_t visible_units = std::min(
      source_units, std::max<std::size_t>(1, visible_bytes / pattern_bytes));
  const std::size_t context_units = context_bytes / pattern_bytes;

  std::size_t visible_first = 0;
  if (position == Position::middle)
    visible_first = (source_units - visible_units) / 2;
  else if (position == Position::tail)
    visible_first = source_units - visible_units;
  const std::size_t visible_last = visible_first + visible_units;
  const std::size_t window_first =
      visible_first > context_units ? visible_first - context_units : 0;
  const std::size_t window_last =
      std::min(source_units, visible_last + context_units);

  Window window;
  window.source_line_bytes = source_units * pattern_bytes;
  window.source_start = window_first * pattern_bytes;
  window.visible_start = visible_first * pattern_bytes;
  window.visible_end = visible_last * pattern_bytes;
  window.source_end = window_last * pattern_bytes;
  window.text.reserve(window.source_end - window.source_start);
  for (std::size_t unit = window_first; unit < window_last; ++unit)
    window.text.append(scenario.pattern);
  return window;
}

int run(const Scenario &scenario, std::size_t source_bytes,
        std::size_t visible_bytes, std::size_t context_bytes,
        std::size_t line_count, Position position) {
  constexpr std::size_t kMaximumLineBytes = 1024 * 1024;
  constexpr std::size_t kMaximumContextBytes = 64 * 1024;
  if (source_bytes < scenario.pattern.size() ||
      source_bytes > kMaximumLineBytes || visible_bytes == 0 ||
      visible_bytes > source_bytes || context_bytes > kMaximumContextBytes ||
      line_count == 0 || line_count > 64) {
    std::cerr << "SOURCE_BYTES must be pattern-size..1048576, VISIBLE_BYTES "
                 "must be 1..SOURCE_BYTES, CONTEXT_BYTES <=65536 and "
                 "LINES 1..64\n";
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

  const Window window = make_window(scenario, source_bytes, visible_bytes,
                                    context_bytes, position);
  std::vector<std::string> lines(line_count, window.text);
  std::vector<Layout> layouts;
  layouts.reserve(line_count);
  const auto rss_before = process_memory_kib("VmRSS:");
  std::uint64_t total_glyphs = 0;
  double shape_total_ms = 0.0;
  double shape_max_line_ms = 0.0;
  for (const auto &text : lines) {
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
      std::cerr << "window layout failed for scenario " << scenario.name
                << '\n';
      return 1;
    }
    const auto glyph_count =
        plainroot_render_text_layout_glyph_count(layout.get());
    if (glyph_count == 0) {
      std::cerr << "window layout produced no glyphs for scenario "
                << scenario.name << '\n';
      return 1;
    }
    total_glyphs += glyph_count;
    shape_total_ms += elapsed;
    shape_max_line_ms = std::max(shape_max_line_ms, elapsed);
    layouts.push_back(std::move(layout));
  }

  const auto caret_started = Clock::now();
  std::uint64_t total_caret_stops = 0;
  for (const auto &layout : layouts) {
    const auto count =
        plainroot_render_text_layout_caret_stop_count_v1(layout.get());
    if (count == 0) {
      std::cerr << "window caret map failed for scenario " << scenario.name
                << '\n';
      return 1;
    }
    total_caret_stops += count;
  }
  const double caret_total_ms =
      std::chrono::duration<double, std::milli>(Clock::now() - caret_started)
          .count();
  const auto rss_after = process_memory_kib("VmRSS:");

  std::cout << "scenario=" << scenario.name << " mode=viewport-window"
            << " source_line_bytes=" << window.source_line_bytes
            << " position=" << position_name(position)
            << " lines=" << line_count << " visible_source_bytes="
            << window.visible_end - window.visible_start
            << " context_before_bytes="
            << window.visible_start - window.source_start
            << " context_after_bytes=" << window.source_end - window.visible_end
            << " shaped_bytes_per_line=" << window.text.size()
            << " total_glyphs=" << total_glyphs
            << " total_caret_stops=" << total_caret_stops
            << " shape_total_ms=" << shape_total_ms
            << " shape_max_line_ms=" << shape_max_line_ms
            << " caret_maps_total_ms=" << caret_total_ms
            << " rss_before_kib=" << rss_before
            << " rss_after_kib=" << rss_after << " rss_delta_kib="
            << (rss_after > rss_before ? rss_after - rss_before : 0)
            << " peak_rss_kib=" << process_memory_kib("VmHWM:") << '\n';
  return 0;
}
} // namespace

int main(int argc, char **argv) {
  if (argc != 7) {
    std::cerr << "usage: " << argv[0]
              << " SCENARIO SOURCE_BYTES VISIBLE_BYTES CONTEXT_BYTES LINES "
                 "head|middle|tail\nscenarios:";
    for (const auto &scenario : kScenarios)
      std::cerr << ' ' << scenario.name;
    std::cerr << '\n';
    return 2;
  }

  std::size_t source_bytes = 0;
  std::size_t visible_bytes = 0;
  std::size_t context_bytes = 0;
  std::size_t line_count = 0;
  Position position{};
  const Scenario *scenario = find_scenario(argv[1]);
  if (scenario == nullptr || !parse_size(argv[2], &source_bytes) ||
      !parse_size(argv[3], &visible_bytes) ||
      !parse_size(argv[4], &context_bytes) ||
      !parse_size(argv[5], &line_count) ||
      !parse_position(argv[6], &position)) {
    std::cerr << "invalid scenario or argument\n";
    return 2;
  }
  return run(*scenario, source_bytes, visible_bytes, context_bytes, line_count,
             position);
}
