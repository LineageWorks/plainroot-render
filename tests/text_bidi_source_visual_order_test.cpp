#include <plainroot/render/text_bidi_source_prototype.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

struct Source {
  const std::string* bytes = nullptr;
  std::size_t maximum_read = 64 * 1024;
  std::uint64_t identity = 1;
  std::uint64_t revision = 1;
  bool cancelled = false;
  bool changed = false;
  std::uint64_t logical_byte_length = 0;
  bool repeat_pattern = false;

  std::uint64_t byte_length() const {
    return logical_byte_length == 0 ? bytes->size() : logical_byte_length;
  }
};

std::uint32_t read_at(void* user_data, std::uint64_t identity,
                      std::uint64_t revision, std::uint64_t byte_offset,
                      char* destination, std::size_t requested_bytes,
                      std::size_t* bytes_read) {
  auto* source = static_cast<Source*>(user_data);
  if (bytes_read == nullptr)
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_ERROR;
  *bytes_read = 0;
  if (source == nullptr || source->bytes == nullptr || destination == nullptr)
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_ERROR;
  if (source->cancelled)
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_CANCELLED;
  if (source->changed || identity != source->identity ||
      revision != source->revision)
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_CHANGED;
  const std::uint64_t source_length = source->byte_length();
  if (byte_offset >= source_length)
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_ERROR;

  const std::size_t amount = std::min(
      {requested_bytes, source->maximum_read,
       static_cast<std::size_t>(source_length - byte_offset)});
  if (source->repeat_pattern) {
    std::size_t copied = 0;
    while (copied < amount) {
      const std::size_t pattern_offset =
          static_cast<std::size_t>((byte_offset + copied) % source->bytes->size());
      const std::size_t count =
          std::min(amount - copied, source->bytes->size() - pattern_offset);
      std::memcpy(destination + copied,
                  source->bytes->data() + pattern_offset, count);
      copied += count;
    }
  } else {
    std::memcpy(destination, source->bytes->data() + byte_offset, amount);
  }
  *bytes_read = amount;
  return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_OK;
}

struct AnalysisDeleter {
  void operator()(plainroot_render_text_bidi_source_analysis_v1* value) const {
    plainroot_render_text_bidi_source_analysis_destroy_v1(value);
  }
};
struct WindowDeleter {
  void operator()(plainroot_render_text_bidi_source_window_v1* value) const {
    plainroot_render_text_bidi_source_window_destroy_v1(value);
  }
};
struct IndexDeleter {
  void operator()(plainroot_render_text_bidi_source_visual_index_v1* value)
      const {
    plainroot_render_text_bidi_source_visual_index_destroy_v1(value);
  }
};

using Analysis = std::unique_ptr<plainroot_render_text_bidi_source_analysis_v1,
                                 AnalysisDeleter>;
using Window =
    std::unique_ptr<plainroot_render_text_bidi_source_window_v1, WindowDeleter>;
using Index = std::unique_ptr<plainroot_render_text_bidi_source_visual_index_v1,
                              IndexDeleter>;

int failures = 0;

void check(bool condition, const char* description) {
  if (condition)
    return;
  std::cerr << "FAIL: " << description << '\n';
  ++failures;
}

Analysis analyze(Source& source, std::uint32_t direction =
                                      PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO) {
  plainroot_render_text_bidi_source_options_v1 options{};
  options.struct_size = sizeof(options);
  options.source.struct_size = sizeof(options.source);
  options.source.user_data = &source;
  options.source.read_at = read_at;
  options.source.byte_length = source.byte_length();
  options.source.identity = source.identity;
  options.source.revision = source.revision;
  options.paragraph_direction = direction;
  return Analysis(plainroot_render_text_bidi_source_analysis_create_v1(&options));
}

Analysis analyze_incremental(
    Source& source,
    std::uint32_t direction =
        PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO) {
  plainroot_render_text_bidi_source_options_v1 options{};
  options.struct_size = sizeof(options);
  options.source.struct_size = sizeof(options.source);
  options.source.user_data = &source;
  options.source.read_at = read_at;
  options.source.byte_length = source.byte_length();
  options.source.identity = source.identity;
  options.source.revision = source.revision;
  options.paragraph_direction = direction;
  return Analysis(
      plainroot_render_text_bidi_source_analysis_create_incremental_v1(
          &options));
}

bool complete_analysis(const Analysis& analysis) {
  if (analysis == nullptr)
    return false;
  plainroot_render_text_bidi_source_metrics_v1 metrics{};
  metrics.struct_size = sizeof(metrics);
  if (!plainroot_render_text_bidi_source_analysis_get_metrics_v1(
          analysis.get(), &metrics))
    return false;
  while (metrics.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_IN_PROGRESS) {
    plainroot_render_text_bidi_source_analysis_advance_v1(
        analysis.get(), 1024 * 1024);
    metrics = {};
    metrics.struct_size = sizeof(metrics);
    if (!plainroot_render_text_bidi_source_analysis_get_metrics_v1(
            analysis.get(), &metrics))
      return false;
  }
  return metrics.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK &&
         metrics.n0_status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_COMPLETE;
}

plainroot_render_text_bidi_source_visual_index_metrics_v1 metrics_for(
    const Index& index) {
  plainroot_render_text_bidi_source_visual_index_metrics_v1 metrics{};
  metrics.struct_size = sizeof(metrics);
  check(plainroot_render_text_bidi_source_visual_index_get_metrics_v1(
            index.get(), &metrics) != 0,
        "reads global visual-index metrics");
  return metrics;
}

std::vector<plainroot_render_text_bidi_source_visual_run_v1> window_runs(
    const Window& window) {
  const auto count =
      plainroot_render_text_bidi_source_window_visual_run_count_v1(
          window.get());
  std::vector<plainroot_render_text_bidi_source_visual_run_v1> runs(count);
  for (std::size_t i = 0; i < count; ++i) {
    runs[i].struct_size = sizeof(runs[i]);
    check(plainroot_render_text_bidi_source_window_get_visual_run_v1(
              window.get(), i, &runs[i]) != 0,
          "reads reference visual run");
  }
  return runs;
}

std::vector<plainroot_render_text_bidi_source_global_visual_run_v1> index_runs(
    const Index& index, std::uint64_t identity, std::uint64_t revision) {
  const auto metrics = metrics_for(index);
  std::vector<plainroot_render_text_bidi_source_global_visual_run_v1> runs(
      metrics.visual_run_count);
  for (std::size_t i = 0; i < runs.size(); ++i) {
    runs[i].struct_size = sizeof(runs[i]);
    check(plainroot_render_text_bidi_source_visual_index_get_visual_run_v1(
              index.get(), identity, revision, i, &runs[i]) != 0,
          "reads globally ordered visual run");
    check(runs[i].visual_order == i,
          "global run reports its zero-based visual position");
  }
  return runs;
}

void compare_runs(
    const std::vector<plainroot_render_text_bidi_source_visual_run_v1>& ref,
    const std::vector<plainroot_render_text_bidi_source_global_visual_run_v1>& got,
    const char* message) {
  check(ref.size() == got.size(), message);
  if (ref.size() != got.size())
    return;
  for (std::size_t i = 0; i < ref.size(); ++i) {
    check(ref[i].byte_start == got[i].byte_start &&
              ref[i].byte_end == got[i].byte_end &&
              ref[i].resolved_level == got[i].resolved_level &&
              ref[i].direction == got[i].direction,
          message);
  }
}

void test_small_global_order_and_resume() {
  std::string text = "abc \xd7\x90\xd7\x91\xd7\x92 123 xyz";
  Source source{&text, 7, 101, 9};
  Analysis analysis = analyze(source);
  check(analysis != nullptr, "creates source bidi analysis");
  if (!analysis)
    return;

  plainroot_render_text_bidi_source_metrics_v1 analysis_metrics{};
  analysis_metrics.struct_size = sizeof(analysis_metrics);
  check(plainroot_render_text_bidi_source_analysis_get_metrics_v1(
            analysis.get(), &analysis_metrics) != 0 &&
            analysis_metrics.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK &&
            analysis_metrics.n0_status ==
                PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_COMPLETE,
        "small fixture has a supported complete analysis");

  Window reference(plainroot_render_text_bidi_source_analysis_resolve_window_v1(
      analysis.get(), source.identity, source.revision, 0, text.size()));
  check(reference != nullptr, "resolves the full-paragraph reference window");
  if (!reference)
    return;
  const auto expected = window_runs(reference);

  Index index(plainroot_render_text_bidi_source_visual_index_create_v1(
      analysis.get(), 1024 * 1024));
  check(index != nullptr, "creates global visual run index");
  if (!index)
    return;
  check(plainroot_render_text_bidi_source_visual_index_advance_v1(index.get(),
                                                                  5) ==
            PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_IN_PROGRESS,
        "global index retains progress before a later cancelled read");
  const auto before_cancel = metrics_for(index);
  source.cancelled = true;
  check(plainroot_render_text_bidi_source_visual_index_advance_v1(index.get(),
                                                                  5) ==
            PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_CANCELLED,
        "global index pauses when the source cancels a read");
  auto metrics = metrics_for(index);
  check(metrics.status ==
                PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_IN_PROGRESS &&
            metrics.next_source_byte_offset ==
                before_cancel.next_source_byte_offset,
        "cancellation preserves prior global index progress for resumption");

  source.cancelled = false;
  while (metrics.status ==
         PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_IN_PROGRESS) {
    const auto status =
        plainroot_render_text_bidi_source_visual_index_advance_v1(index.get(),
                                                                  5);
    metrics = metrics_for(index);
    check(status == metrics.status,
          "advance return status matches global index metrics");
  }
  check(metrics.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK,
        "resumed global visual index completes");
  compare_runs(expected,
               index_runs(index, source.identity, source.revision),
               "global visual order matches complete-paragraph run order");

  plainroot_render_text_bidi_source_global_visual_run_v1 stale{};
  stale.struct_size = sizeof(stale);
  check(!plainroot_render_text_bidi_source_visual_index_get_visual_run_v1(
            index.get(), source.identity, source.revision + 1, 0, &stale),
        "global run query rejects a stale document revision");
}

void test_long_run_crossing_window_boundary() {
  std::string text(65534, 'a');
  const std::size_t rtl_start = text.size();
  text += "\xd7\x90\xd7\x91\xd7\x92\xd7\x93\xd7\x94\xd7\x95";
  const std::size_t rtl_end = text.size();
  text += "xyz";
  Source source{&text, 64 * 1024, 202, 3};
  Analysis analysis = analyze(source);
  check(analysis != nullptr, "analyzes source longer than one bidi window");
  if (!analysis)
    return;

  Window left_window(
      plainroot_render_text_bidi_source_analysis_resolve_window_v1(
          analysis.get(), source.identity, source.revision, 0,
          PLAINROOT_RENDER_TEXT_BIDI_SOURCE_WINDOW_MAX_BYTES_V1));
  Window right_window(
      plainroot_render_text_bidi_source_analysis_resolve_window_v1(
          analysis.get(), source.identity, source.revision,
          PLAINROOT_RENDER_TEXT_BIDI_SOURCE_WINDOW_MAX_BYTES_V1,
          text.size() -
              PLAINROOT_RENDER_TEXT_BIDI_SOURCE_WINDOW_MAX_BYTES_V1));
  check(left_window != nullptr && right_window != nullptr,
        "resolves bounded reference windows across the long fixture");
  if (!left_window || !right_window)
    return;
  const auto left_runs = window_runs(left_window);
  const auto right_runs = window_runs(right_window);
  check(left_runs.size() == 2 && right_runs.size() == 2,
        "bounded references expose runs on both sides of the window edge");

  std::vector<plainroot_render_text_bidi_source_visual_run_v1> expected(3);
  expected[0] = {sizeof(expected[0]), 0, 0, rtl_start,
                 PLAINROOT_RENDER_TEXT_LTR};
  expected[1] = {sizeof(expected[1]), 1, rtl_start, rtl_end,
                 PLAINROOT_RENDER_TEXT_RTL};
  expected[2] = {sizeof(expected[2]), 0, rtl_end, text.size(),
                 PLAINROOT_RENDER_TEXT_LTR};
  if (left_runs.size() == 2 && right_runs.size() == 2) {
    check(left_runs[0].byte_start == expected[0].byte_start &&
              left_runs[0].byte_end == expected[0].byte_end &&
              left_runs[0].direction == expected[0].direction,
          "left reference resolves its leading LTR run");
    check(left_runs[1].byte_start == rtl_start &&
              left_runs[1].byte_end ==
                  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_WINDOW_MAX_BYTES_V1 &&
              left_runs[1].direction == PLAINROOT_RENDER_TEXT_RTL,
          "left reference ends inside the continuing RTL run");
    check(right_runs[0].byte_start ==
                  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_WINDOW_MAX_BYTES_V1 &&
              right_runs[0].byte_end == rtl_end &&
              right_runs[0].direction == PLAINROOT_RENDER_TEXT_RTL,
          "right reference resumes the same RTL run");
    check(right_runs[1].byte_start == rtl_end &&
              right_runs[1].byte_end == text.size() &&
              right_runs[1].direction == PLAINROOT_RENDER_TEXT_LTR,
          "right reference resolves its trailing LTR run");
  }
  check(expected[1].byte_start == rtl_start &&
            expected[1].byte_end == rtl_end &&
            expected[1].direction == PLAINROOT_RENDER_TEXT_RTL,
        "merged reference keeps RTL source coordinates across windows");

  Index index(plainroot_render_text_bidi_source_visual_index_create_v1(
      analysis.get(), 1024 * 1024));
  check(index != nullptr, "creates bounded index for the long fixture");
  if (!index)
    return;
  auto metrics = metrics_for(index);
  while (metrics.status ==
         PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_IN_PROGRESS) {
    plainroot_render_text_bidi_source_visual_index_advance_v1(index.get(),
                                                              64 * 1024);
    metrics = metrics_for(index);
  }
  check(metrics.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK,
        "incrementally indexes visual order across bounded windows");
  check(metrics.next_source_byte_offset == text.size(),
        "global visual index accounts for the full paragraph");
  check(metrics.retained_capacity_bytes <= metrics.maximum_retained_bytes,
        "global visual map stays within its retained capacity budget");
  compare_runs(expected,
               index_runs(index, source.identity, source.revision),
               "same-level RTL runs merge across source window boundaries");

  plainroot_render_text_bidi_source_global_visual_run_v1 caret_run{};
  caret_run.struct_size = sizeof(caret_run);
  check(plainroot_render_text_bidi_source_visual_index_get_run_at_caret_v1(
            index.get(), source.identity, source.revision, rtl_start,
            PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING, &caret_run) != 0 &&
            caret_run.byte_start == rtl_start && caret_run.byte_end == rtl_end &&
            caret_run.direction == PLAINROOT_RENDER_TEXT_RTL,
        "leading caret affinity selects the following RTL run");
  caret_run = {};
  caret_run.struct_size = sizeof(caret_run);
  check(plainroot_render_text_bidi_source_visual_index_get_run_at_caret_v1(
            index.get(), source.identity, source.revision, rtl_start,
            PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING, &caret_run) != 0 &&
            caret_run.byte_start == 0 && caret_run.byte_end == rtl_start &&
            caret_run.direction == PLAINROOT_RENDER_TEXT_LTR,
        "trailing caret affinity selects the preceding LTR run");
  caret_run = {};
  caret_run.struct_size = sizeof(caret_run);
  check(plainroot_render_text_bidi_source_visual_index_get_run_at_caret_v1(
            index.get(), source.identity, source.revision, rtl_end,
            PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING, &caret_run) != 0 &&
            caret_run.byte_start == rtl_end && caret_run.byte_end == text.size() &&
            caret_run.direction == PLAINROOT_RENDER_TEXT_LTR,
        "leading affinity at an RTL edge selects the following LTR run");
  caret_run = {};
  caret_run.struct_size = sizeof(caret_run);
  check(plainroot_render_text_bidi_source_visual_index_get_run_at_caret_v1(
            index.get(), source.identity, source.revision, rtl_end,
            PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING, &caret_run) != 0 &&
            caret_run.byte_start == rtl_start && caret_run.byte_end == rtl_end &&
            caret_run.direction == PLAINROOT_RENDER_TEXT_RTL,
        "trailing affinity at an RTL edge selects the preceding RTL run");
}

void test_resource_limit_and_unsupported_fallback() {
  std::string supported_text = "abc \xd7\x90 123";
  Source supported_source{&supported_text, 64 * 1024, 303, 4};
  Analysis supported = analyze(supported_source);
  check(supported != nullptr, "creates analysis for capacity-limit test");
  if (supported) {
    Index tiny(plainroot_render_text_bidi_source_visual_index_create_v1(
        supported.get(), 1));
    check(tiny != nullptr, "creates a tiny-budget visual index");
    if (tiny) {
      check(plainroot_render_text_bidi_source_visual_index_advance_v1(
                tiny.get(), 1024) ==
                PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_RESOURCE_LIMIT,
            "run-map capacity exhaustion is reported explicitly");
      const auto metrics = metrics_for(tiny);
      check(metrics.status ==
                    PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_RESOURCE_LIMIT &&
                metrics.retained_capacity_bytes == 0,
            "capacity failure releases retained run-map storage");
    }

    Index changed(plainroot_render_text_bidi_source_visual_index_create_v1(
        supported.get(), 1024 * 1024));
    check(changed != nullptr, "creates index for source-change test");
    if (changed) {
      supported_source.changed = true;
      check(plainroot_render_text_bidi_source_visual_index_advance_v1(
                changed.get(), 1024) ==
                PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_SOURCE_CHANGED,
            "changed source version terminates the visual index");
      const auto metrics = metrics_for(changed);
      check(metrics.status ==
                PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_SOURCE_CHANGED,
            "source-change status is retained in index metrics");
      supported_source.changed = false;
    }
  }

  std::string fallback_text = "a \xe2\x81\xa7\xd7\x90\xe2\x81\xa9 z";
  Source fallback_source{&fallback_text, 64 * 1024, 404, 2};
  Analysis fallback = analyze(fallback_source);
  check(fallback != nullptr, "creates full-fallback source analysis");
  if (fallback) {
    Index unsupported(plainroot_render_text_bidi_source_visual_index_create_v1(
        fallback.get(), 1024 * 1024));
    check(unsupported != nullptr,
          "creates a status handle for unsupported fallback analysis");
    if (unsupported) {
      const auto metrics = metrics_for(unsupported);
      check(metrics.status ==
                PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_UNSUPPORTED,
            "global map clearly rejects the full-paragraph fallback path");
    }
  }
}

void test_compact_visual_index_for_large_mixed_line() {
  constexpr std::uint64_t kParagraphBytes = 256ULL * 1024 * 1024;
  constexpr std::uint64_t kIndexBudgetBytes = 32ULL * 1024 * 1024;
  std::string pattern = "abc ";
  pattern += "\xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7";
  pattern += " xyz 123";
  pattern.resize(59, ' ');
  std::string block;
  block.reserve((1024 * 1024 / pattern.size()) * pattern.size());
  for (std::size_t repeats = 0; repeats < 1024 * 1024 / pattern.size();
       ++repeats)
    block += pattern;

  Source source{&block, 64 * 1024, 505, 8};
  source.logical_byte_length = kParagraphBytes;
  source.repeat_pattern = true;
  Analysis analysis = analyze_incremental(
      source, PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR);
  check(analysis != nullptr,
        "creates incremental analysis for a virtual 256 MiB mixed line");
  if (!analysis || !complete_analysis(analysis)) {
    check(false, "completes paragraph analysis for a virtual 256 MiB line");
    return;
  }

  Index index(plainroot_render_text_bidi_source_visual_index_create_v1(
      analysis.get(), kIndexBudgetBytes));
  check(index != nullptr, "creates a bounded global index for the large line");
  if (!index)
    return;
  auto metrics = metrics_for(index);
  while (metrics.status ==
         PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_IN_PROGRESS) {
    plainroot_render_text_bidi_source_visual_index_advance_v1(
        index.get(), 256 * 1024);
    metrics = metrics_for(index);
  }
  check(metrics.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK,
        "completes global visual ordering within the configured memory budget");
  check(metrics.source_byte_length == kParagraphBytes &&
            metrics.next_source_byte_offset == kParagraphBytes,
        "indexes every source byte in the large mixed line");
  check(metrics.visual_run_count > 8'000'000,
        "covers the dense mixed-script run count of the large line");
  check(metrics.retained_capacity_bytes <= kIndexBudgetBytes &&
            metrics.retained_capacity_bytes < 24ULL * 1024 * 1024,
        "stores the large visual index compactly below its 32 MiB ceiling");
  if (metrics.status != PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK ||
      metrics.visual_run_count == 0)
    return;

  const std::size_t run_count = metrics.visual_run_count;
  for (std::size_t sample = 0; sample <= 16; ++sample) {
    const std::size_t visual_index =
        sample == 16 ? run_count - 1 : (run_count - 1) * sample / 16;
    plainroot_render_text_bidi_source_global_visual_run_v1 run{};
    run.struct_size = sizeof(run);
    check(plainroot_render_text_bidi_source_visual_index_get_visual_run_v1(
              index.get(), source.identity, source.revision, visual_index,
              &run) != 0,
          "reads a sampled large global visual run");
    check(run.visual_order == visual_index && run.byte_start < run.byte_end,
          "sampled large visual runs preserve identity order and valid ranges");
    if (sample == 0)
      check(run.byte_start == 0,
            "first visual run starts at the paragraph boundary");
    if (sample == 16)
      check(run.byte_end == kParagraphBytes,
            "last visual run ends at the paragraph boundary");
  }

  for (std::uint64_t sample = 1; sample <= 8; ++sample) {
    const std::uint64_t byte_offset = kParagraphBytes * sample / 9;
    plainroot_render_text_bidi_source_global_visual_run_v1 run{};
    run.struct_size = sizeof(run);
    check(plainroot_render_text_bidi_source_visual_index_get_run_at_caret_v1(
              index.get(), source.identity, source.revision, byte_offset,
              PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING, &run) != 0,
          "finds the visual run at a sampled caret in the large line");
    check(run.byte_start <= byte_offset && byte_offset < run.byte_end,
          "large caret lookup returns a run containing the caret");
    plainroot_render_text_bidi_source_global_visual_run_v1 visual_run{};
    visual_run.struct_size = sizeof(visual_run);
    check(plainroot_render_text_bidi_source_visual_index_get_visual_run_v1(
              index.get(), source.identity, source.revision,
              static_cast<std::size_t>(run.visual_order), &visual_run) != 0 &&
              visual_run.byte_start == run.byte_start &&
              visual_run.byte_end == run.byte_end,
          "large caret and visual-order queries resolve the same run");
  }
}

}  // namespace

int main() {
  test_small_global_order_and_resume();
  test_long_run_crossing_window_boundary();
  test_resource_limit_and_unsupported_fallback();
  test_compact_visual_index_for_large_mixed_line();
  if (failures != 0)
    return 1;
  std::cout << "Source-backed global bidi visual-order checks passed\n";
  return 0;
}
