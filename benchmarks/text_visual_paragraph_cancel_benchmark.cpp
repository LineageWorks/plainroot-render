#include <plainroot/render/text.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

constexpr std::size_t kMaximumParagraphBytes = 256u * 1024u;
constexpr std::uint64_t kParagraphScratchBudgetBytes = 32u * 1024u * 1024u;

struct Analysis final {
  std::atomic<std::uint32_t> callback_count = 0;
  std::atomic_bool cancellation_requested = false;
  std::atomic_bool finished = false;
  std::array<Clock::time_point, 8> callback_times{};
  Clock::time_point returned{};
  Clock::time_point cancellation_time{};
  std::uint32_t status = PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_INVALID_REQUEST;
  bool cancellation_was_sent = false;
};

struct Run final {
  std::uint32_t status = PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_INVALID_REQUEST;
  std::uint32_t callback_count = 0;
  double cancel_to_return_ms = -1.0;
  double decode_to_cancel_ms = -1.0;
  double icu_stage_ms = -1.0;
  const char* cancel_phase = "not-cancelled";
  bool cancellation_was_sent = false;
};

std::vector<char> load_font() {
  const char* configured = std::getenv("PLAINROOT_RENDER_TEST_FONT");
  const std::string paths[] = {
      configured == nullptr ? "" : configured,
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/TTF/DejaVuSans.ttf",
      "/usr/local/share/fonts/DejaVuSans.ttf",
  };
  for (const auto& path : paths) {
    if (path.empty()) continue;
    std::ifstream input(path, std::ios::binary);
    if (!input) continue;
    std::vector<char> bytes{std::istreambuf_iterator<char>(input),
                            std::istreambuf_iterator<char>()};
    if (!bytes.empty()) return bytes;
  }
  return {};
}

bool parse_uint(std::string_view text, std::uint32_t* value,
                bool allow_zero = false) {
  if (value == nullptr || text.empty()) return false;
  std::uint32_t parsed_value = 0;
  const auto parsed = std::from_chars(text.data(), text.data() + text.size(),
                                      parsed_value);
  if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() ||
      (!allow_zero && parsed_value == 0))
    return false;
  *value = parsed_value;
  return true;
}

std::string repeat_to_limit(std::string_view seed, std::size_t byte_limit) {
  std::string result;
  result.reserve(byte_limit);
  while (seed.size() <= byte_limit - result.size()) result.append(seed);
  return result;
}

int is_cancelled(void* user_data) {
  auto* analysis = static_cast<Analysis*>(user_data);
  const auto index =
      analysis->callback_count.load(std::memory_order_relaxed);
  if (index < analysis->callback_times.size())
    analysis->callback_times[index] = Clock::now();
  analysis->callback_count.store(index + 1, std::memory_order_release);
  return analysis->cancellation_requested.load(std::memory_order_acquire);
}

plainroot_render_text_visual_paragraph_options_v2 make_options(
    const std::string& paragraph) {
  plainroot_render_text_visual_paragraph_options_v2 options{};
  options.struct_size = sizeof(options);
  options.base.struct_size = sizeof(options.base);
  options.base.paragraph.struct_size = sizeof(options.base.paragraph);
  options.base.paragraph.utf8 = paragraph.data();
  options.base.paragraph.utf8_length =
      static_cast<std::uint32_t>(paragraph.size());
  options.base.paragraph.font_size = 16.0F;
  options.base.paragraph.direction = PLAINROOT_RENDER_TEXT_LTR;
  options.base.scratch_budget_bytes = kParagraphScratchBudgetBytes;
  options.paragraph_direction = PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO;
  return options;
}

Run measure_one(const plainroot_render_text_context* context,
                const std::string& paragraph,
                std::uint32_t cancel_delay_us) {
  Analysis analysis;
  const auto options = make_options(paragraph);
  std::thread analyzer([&] {
    auto* result = plainroot_render_text_visual_paragraph_create_v3(
        context, &options, is_cancelled, &analysis);
    if (result != nullptr) {
      plainroot_render_text_visual_paragraph_metrics_v1 metrics{};
      metrics.struct_size = sizeof(metrics);
      if (plainroot_render_text_visual_paragraph_get_metrics_v1(result,
                                                                &metrics))
        analysis.status = metrics.status;
      plainroot_render_text_visual_paragraph_destroy_v1(result);
    }
    analysis.returned = Clock::now();
    analysis.finished.store(true, std::memory_order_release);
  });

  while (analysis.callback_count.load(std::memory_order_acquire) < 3 &&
         !analysis.finished.load(std::memory_order_acquire))
    std::this_thread::yield();

  if (analysis.callback_count.load(std::memory_order_acquire) >= 3 &&
      !analysis.finished.load(std::memory_order_acquire)) {
    if (cancel_delay_us != 0)
      std::this_thread::sleep_for(std::chrono::microseconds(cancel_delay_us));
    if (!analysis.finished.load(std::memory_order_acquire)) {
      analysis.cancellation_time = Clock::now();
      analysis.cancellation_was_sent = true;
      analysis.cancellation_requested.store(true, std::memory_order_release);
    }
  }
  analyzer.join();

  Run run;
  run.status = analysis.status;
  run.cancellation_was_sent = analysis.cancellation_was_sent;
  run.callback_count =
      analysis.callback_count.load(std::memory_order_acquire);
  if (!analysis.cancellation_was_sent ||
      run.status != PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_CANCELLED)
    return run;

  run.cancel_to_return_ms = std::chrono::duration<double, std::milli>(
                                analysis.returned - analysis.cancellation_time)
                                .count();
  if (run.callback_count >= 3) {
    run.decode_to_cancel_ms = std::chrono::duration<double, std::milli>(
                                  analysis.cancellation_time -
                                  analysis.callback_times[2])
                                  .count();
  }
  if (run.callback_count >= 4) {
    run.icu_stage_ms = std::chrono::duration<double, std::milli>(
                           analysis.callback_times[3] -
                           analysis.callback_times[2])
                           .count();
    run.cancel_phase = analysis.cancellation_time <
                               analysis.callback_times[3]
                           ? "between_decode_and_post_icu_check"
                           : "after_icu_check";
  } else {
    run.cancel_phase = "before_icu_check";
  }
  return run;
}

double percentile(std::vector<double> values, double fraction) {
  if (values.empty()) return std::numeric_limits<double>::quiet_NaN();
  std::sort(values.begin(), values.end());
  const auto rank = static_cast<std::size_t>(
      std::ceil(fraction * static_cast<double>(values.size())));
  return values[std::max<std::size_t>(1, rank) - 1];
}

void profile_workload(const char* workload,
                      const plainroot_render_text_context* context,
                      const std::string& paragraph, std::uint32_t runs,
                      std::uint32_t cancel_delay_us) {
  std::vector<double> cancelled_latencies;
  cancelled_latencies.reserve(runs);
  std::uint32_t cancel_sent = 0;
  std::uint32_t cancelled = 0;
  std::uint32_t cancelled_before_icu_check = 0;

  for (std::uint32_t index = 1; index <= runs; ++index) {
    const auto result = measure_one(context, paragraph, cancel_delay_us);
    cancel_sent += result.cancellation_was_sent ? 1u : 0u;
    cancelled += result.status == PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_CANCELLED
                     ? 1u
                     : 0u;
    cancelled_before_icu_check +=
        std::string_view(result.cancel_phase) ==
                "between_decode_and_post_icu_check"
            ? 1u
            : 0u;
    if (result.cancel_to_return_ms >= 0.0)
      cancelled_latencies.push_back(result.cancel_to_return_ms);

    std::cout << "sample," << workload << ',' << index << ','
              << paragraph.size() << ',' << cancel_delay_us << ','
              << result.status << ',' << result.callback_count << ','
              << result.cancel_phase << ',' << std::fixed
              << std::setprecision(3) << result.decode_to_cancel_ms << ','
              << result.icu_stage_ms << ',' << result.cancel_to_return_ms
              << '\n';
  }

  std::cout << "summary," << workload << ",runs=" << runs
            << ",cancel_sent=" << cancel_sent << ",cancelled=" << cancelled
            << ",cancel_before_icu_check=" << cancelled_before_icu_check
            << ",cancel_to_return_p50_ms="
            << percentile(cancelled_latencies, 0.50)
            << ",cancel_to_return_p95_ms="
            << percentile(cancelled_latencies, 0.95)
            << ",cancel_to_return_p99_ms="
            << percentile(cancelled_latencies, 0.99) << '\n';
}

}  // namespace

int main(int argc, char** argv) {
  std::uint32_t runs = 30;
  std::uint32_t cancel_delay_us = 100;
  if ((argc > 1 && !parse_uint(argv[1], &runs)) || runs > 100 ||
      (argc > 2 && !parse_uint(argv[2], &cancel_delay_us, true)) ||
      cancel_delay_us > 1000000 || argc > 3) {
    std::cerr << "usage: " << argv[0]
              << " [RUNS=30] [CANCEL_DELAY_US=100]\n";
    return 2;
  }

  const auto font = load_font();
  if (font.empty()) {
    std::cerr << "could not load a test font; set PLAINROOT_RENDER_TEST_FONT\n";
    return 1;
  }
  plainroot_render_text_context_options_v1 context_options{};
  context_options.struct_size = sizeof(context_options);
  context_options.font_data = font.data();
  context_options.font_data_size = font.size();
  auto* context = plainroot_render_text_context_create_v1(&context_options);
  if (context == nullptr) {
    std::cerr << "could not create a renderer context\n";
    return 1;
  }

  const std::string ordinary = repeat_to_limit(
      "Plainroot editor paragraphs contain ordinary words, punctuation, and "
      "numbers 12345. ",
      kMaximumParagraphBytes);
  const std::string mixed = repeat_to_limit(
      "abc [123] אבג (45) عربي شَدّة ⁧Latin 67⁩, ",
      kMaximumParagraphBytes);
  std::cout << "sample,workload,run,source_bytes,cancel_delay_us,status,"
               "callback_count,cancel_phase,decode_to_cancel_ms,icu_stage_ms,"
               "cancel_to_return_ms\n";
  profile_workload("ordinary", context, ordinary, runs, cancel_delay_us);
  profile_workload("mixed-bidi", context, mixed, runs, cancel_delay_us);
  plainroot_render_text_context_destroy(context);
  return 0;
}
