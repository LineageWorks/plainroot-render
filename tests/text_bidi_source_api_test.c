#include <plainroot/render/text_bidi_source_prototype.h>

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct test_source {
  const char *bytes;
  size_t length;
  size_t max_read;
  uint64_t identity;
  uint64_t revision;
  int changed;
  int cancelled;
  int generated_ascii;
} test_source;

static int failures;
static int cancelled_read_calls;

static void check(int condition, const char *message) {
  if (condition)
    return;
  fprintf(stderr, "FAIL: %s\n", message);
  ++failures;
}

static uint32_t read_at(void *user_data, uint64_t identity, uint64_t revision,
                        uint64_t byte_offset, char *destination,
                        size_t requested_bytes, size_t *bytes_read) {
  test_source *source = (test_source *)user_data;
  size_t amount;
  if (bytes_read == NULL || destination == NULL || source == NULL)
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_ERROR;
  *bytes_read = 0;
  if (source->cancelled) {
    ++cancelled_read_calls;
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_CANCELLED;
  }
  if (source->changed || identity != source->identity ||
      revision != source->revision)
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_CHANGED;
  if (byte_offset > source->length)
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_ERROR;
  amount = source->length - (size_t)byte_offset;
  if (amount > requested_bytes)
    amount = requested_bytes;
  if (amount > source->max_read)
    amount = source->max_read;
  if (amount == 0)
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_ERROR;
  if (source->generated_ascii)
    memset(destination, 'a', amount);
  else
    memcpy(destination, source->bytes + byte_offset, amount);
  *bytes_read = amount;
  return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_OK;
}

static plainroot_render_text_bidi_source_options_v1
make_options(test_source *storage) {
  plainroot_render_text_bidi_source_options_v1 options = {0};
  options.struct_size = sizeof(options);
  options.source.struct_size = sizeof(options.source);
  options.source.user_data = storage;
  options.source.read_at = read_at;
  options.source.byte_length = storage->length;
  options.source.identity = storage->identity;
  options.source.revision = storage->revision;
  options.paragraph_direction = PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO;
  return options;
}

static plainroot_render_text_bidi_source_metrics_v1
get_metrics(const plainroot_render_text_bidi_source_analysis_v1 *analysis) {
  plainroot_render_text_bidi_source_metrics_v1 metrics = {0};
  metrics.struct_size = sizeof(metrics);
  check(plainroot_render_text_bidi_source_analysis_get_metrics_v1(analysis,
                                                                  &metrics),
        "read source-analysis metrics");
  return metrics;
}

static plainroot_render_text_bidi_source_window_metrics_v1
get_window_metrics(const plainroot_render_text_bidi_source_window_v1 *window) {
  plainroot_render_text_bidi_source_window_metrics_v1 metrics = {0};
  metrics.struct_size = sizeof(metrics);
  check(
      plainroot_render_text_bidi_source_window_get_metrics_v1(window, &metrics),
      "read source-window metrics");
  return metrics;
}

static void check_generated_ascii_window(
    plainroot_render_text_bidi_source_analysis_v1 *analysis,
    const test_source *source, uint32_t byte_offset,
    const char *description) {
  plainroot_render_text_bidi_source_window_v1 *window =
      plainroot_render_text_bidi_source_analysis_resolve_window_v1(
          analysis, source->identity, source->revision, byte_offset, 32);
  check(window != NULL, description);
  if (window == NULL)
    return;

  const plainroot_render_text_bidi_source_window_metrics_v1 metrics =
      get_window_metrics(window);
  check(metrics.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK,
        "resolve a generated strong-run checkpoint window");
  check(metrics.source_byte_offset == byte_offset && metrics.item_count == 32,
        "strong-run checkpoint window retains byte coordinates");
  for (size_t i = 0; i < metrics.item_count; ++i) {
    plainroot_render_text_bidi_source_item_v1 item = {0};
    item.struct_size = sizeof(item);
    check(plainroot_render_text_bidi_source_window_get_item_v1(window, i,
                                                               &item),
          "read a generated strong-run checkpoint item");
    check(item.codepoint == 'a' &&
              item.original_class == PLAINROOT_RENDER_TEXT_BIDI_CLASS_L &&
              item.explicit_level == 0 && item.resolved_level == 0 &&
              item.source_byte_offset == (uint64_t)byte_offset + i,
          "checkpoint restores state inside a batched LTR run");
  }
  plainroot_render_text_bidi_source_window_destroy_v1(window);
}

int main(void) {
  static const char text[] = "abc \xd8\xa7 123 ()";
  test_source storage = {text, sizeof(text) - 1, 3, 41, 7, 0, 0, 0};
  plainroot_render_text_bidi_source_options_v1 options = make_options(&storage);
  plainroot_render_text_bidi_source_analysis_v1 *analysis =
      plainroot_render_text_bidi_source_analysis_create_v1(&options);
  if (analysis == NULL) {
    fprintf(stderr, "FAIL: create source-backed analysis\n");
    return 1;
  }
  const plainroot_render_text_bidi_source_metrics_v1 metrics =
      get_metrics(analysis);
  check(metrics.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK,
        "valid paragraph is indexed");
  check(metrics.n0_status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_COMPLETE,
        "small paragraph has complete paired-bracket metadata");
  check(metrics.source_bytes_scanned >= sizeof(text) - 1,
        "index reports its source scan work");
  check(metrics.source_bytes_read >= sizeof(text) - 1,
        "short reads are retried and reported");
  check(metrics.retained_index_capacity_bytes != 0,
        "analysis reports retained index storage");

  plainroot_render_text_bidi_source_window_v1 *window =
      plainroot_render_text_bidi_source_analysis_resolve_window_v1(
          analysis, storage.identity, storage.revision, 0, sizeof(text) - 1);
  check(window != NULL, "allocate bounded source window");
  if (window != NULL) {
    const plainroot_render_text_bidi_source_window_metrics_v1 window_metrics =
        get_window_metrics(window);
    check(window_metrics.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK,
          "resolve a bounded window");
    check(window_metrics.item_count == 12,
          "window returns all paragraph codepoints");
    check(window_metrics.source_byte_offset == 0 &&
              window_metrics.source_byte_length == sizeof(text) - 1,
          "window metrics preserve requested byte coordinates");

    int found_arabic = 0;
    for (size_t i = 0; i < window_metrics.item_count; ++i) {
      plainroot_render_text_bidi_source_item_v1 item = {0};
      item.struct_size = sizeof(item);
      check(plainroot_render_text_bidi_source_window_get_item_v1(window, i,
                                                                 &item),
            "read resolved source item");
      if (item.codepoint == 0x0627) {
        found_arabic = 1;
        check(item.original_class == PLAINROOT_RENDER_TEXT_BIDI_CLASS_AL,
              "public bidi class does not expose ICU enum values");
        check(item.explicit_level == 0 && item.resolved_level == 1,
              "window reports the resolved RTL level");
        check(item.source_byte_offset == 4,
              "item reports paragraph-relative byte offset");
      }
    }
    check(found_arabic, "window includes its Arabic source item");
    plainroot_render_text_bidi_source_window_destroy_v1(window);
  }

  window = plainroot_render_text_bidi_source_analysis_resolve_window_v1(
      analysis, storage.identity, storage.revision + 1, 0, 4);
  check(window != NULL, "allocate stale-source result");
  if (window != NULL) {
    const plainroot_render_text_bidi_source_window_metrics_v1 stale =
        get_window_metrics(window);
    check(stale.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_STALE,
          "query rejects a mismatched document revision");
    plainroot_render_text_bidi_source_window_destroy_v1(window);
  }

  window = plainroot_render_text_bidi_source_analysis_resolve_window_v1(
      analysis, storage.identity, storage.revision, 0,
      PLAINROOT_RENDER_TEXT_BIDI_SOURCE_WINDOW_MAX_BYTES_V1 + 1u);
  check(window != NULL, "allocate oversized-window result");
  if (window != NULL) {
    const plainroot_render_text_bidi_source_window_metrics_v1 oversized =
        get_window_metrics(window);
    check(oversized.status ==
              PLAINROOT_RENDER_TEXT_BIDI_SOURCE_WINDOW_TOO_LARGE,
          "window size is bounded before source reads");
    plainroot_render_text_bidi_source_window_destroy_v1(window);
  }

  storage.changed = 1;
  window = plainroot_render_text_bidi_source_analysis_resolve_window_v1(
      analysis, storage.identity, storage.revision, 0, 4);
  check(window != NULL, "allocate source-change result");
  if (window != NULL) {
    const plainroot_render_text_bidi_source_window_metrics_v1 changed =
        get_window_metrics(window);
    check(changed.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_CHANGED,
          "source callback changes are reported distinctly");
    plainroot_render_text_bidi_source_window_destroy_v1(window);
  }
  storage.changed = 0;
  plainroot_render_text_bidi_source_analysis_destroy_v1(analysis);

  static const char mixed_direction[] = "\xd7\x90"
                                        "a"
                                        "\xd7\x91";
  test_source mixed_storage = {
      mixed_direction, sizeof(mixed_direction) - 1, 2, 73, 4, 0, 0, 0};
  options = make_options(&mixed_storage);
  options.paragraph_direction = PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL;
  analysis = plainroot_render_text_bidi_source_analysis_create_v1(&options);
  check(analysis != NULL, "create mixed-direction source analysis");
  if (analysis != NULL) {
    window = plainroot_render_text_bidi_source_analysis_resolve_window_v1(
        analysis, mixed_storage.identity, mixed_storage.revision, 0,
        sizeof(mixed_direction) - 1);
    check(window != NULL, "resolve mixed-direction source window");
    if (window != NULL) {
      const plainroot_render_text_bidi_source_window_metrics_v1 mixed_metrics =
          get_window_metrics(window);
      check(mixed_metrics.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK,
            "mixed-direction window resolves");
      check(plainroot_render_text_bidi_source_window_visual_run_count_v1(
                window) == 3,
            "mixed-direction window exposes three visual runs");
      const uint64_t expected_starts[] = {3, 2, 0};
      const uint64_t expected_ends[] = {5, 3, 2};
      const uint32_t expected_levels[] = {1, 2, 1};
      const uint32_t expected_directions[] = {
          PLAINROOT_RENDER_TEXT_RTL,
          PLAINROOT_RENDER_TEXT_LTR,
          PLAINROOT_RENDER_TEXT_RTL,
      };
      for (size_t index = 0; index < 3; ++index) {
        plainroot_render_text_bidi_source_visual_run_v1 run = {0};
        run.struct_size = sizeof(run);
        check(plainroot_render_text_bidi_source_window_get_visual_run_v1(
                  window, index, &run),
              "read visual-order directional run");
        check(run.byte_start == expected_starts[index] &&
                  run.byte_end == expected_ends[index],
              "visual run order maps back to logical byte ranges");
        check(run.resolved_level == expected_levels[index] &&
                  run.direction == expected_directions[index],
              "visual run reports resolved direction and level");
      }
      plainroot_render_text_bidi_source_window_destroy_v1(window);
    }
    plainroot_render_text_bidi_source_analysis_destroy_v1(analysis);
  }

  static const char split_even_runs[] = "\xd7\x90"
                                        "a"
                                        "\xc2\xad"
                                        "b"
                                        "\xd7\x91";
  test_source split_storage = {
      split_even_runs, sizeof(split_even_runs) - 1, 3, 74, 5, 0, 0, 0};
  options = make_options(&split_storage);
  options.paragraph_direction = PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL;
  analysis = plainroot_render_text_bidi_source_analysis_create_v1(&options);
  check(analysis != NULL, "create source with split even-level runs");
  if (analysis != NULL) {
    window = plainroot_render_text_bidi_source_analysis_resolve_window_v1(
        analysis, split_storage.identity, split_storage.revision, 0,
        sizeof(split_even_runs) - 1);
    check(window != NULL, "resolve source with split even-level runs");
    if (window != NULL) {
      check(plainroot_render_text_bidi_source_window_visual_run_count_v1(
                window) == 3,
            "removed bidi controls do not split same-level runs");
      const uint64_t expected_starts[] = {6, 2, 0};
      const uint64_t expected_ends[] = {8, 6, 2};
      for (size_t index = 0; index < 3; ++index) {
        plainroot_render_text_bidi_source_visual_run_v1 run = {0};
        run.struct_size = sizeof(run);
        check(plainroot_render_text_bidi_source_window_get_visual_run_v1(
                  window, index, &run),
              "read reordered split even-level run");
        check(run.byte_start == expected_starts[index] &&
                  run.byte_end == expected_ends[index],
              "lowest odd level is retained from the whole paragraph");
      }
      plainroot_render_text_bidi_source_window_destroy_v1(window);
    }
    plainroot_render_text_bidi_source_analysis_destroy_v1(analysis);
  }

  storage.cancelled = 1;
  options = make_options(&storage);
  analysis = plainroot_render_text_bidi_source_analysis_create_v1(&options);
  check(analysis != NULL, "allocate cancelled-analysis result");
  if (analysis != NULL) {
    const plainroot_render_text_bidi_source_metrics_v1 cancelled =
        get_metrics(analysis);
    check(cancelled.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_CANCELLED,
          "source callback cancellation stops index creation");
    check(cancelled.n0_status ==
              PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_NOT_AVAILABLE,
          "failed analysis does not report paired-bracket completeness");
    window = plainroot_render_text_bidi_source_analysis_resolve_window_v1(
        analysis, storage.identity, storage.revision, 0, 4);
    check(window != NULL, "allocate cancelled-window result");
    if (window != NULL) {
      const plainroot_render_text_bidi_source_window_metrics_v1
          cancelled_window = get_window_metrics(window);
      check(cancelled_window.status ==
                PLAINROOT_RENDER_TEXT_BIDI_SOURCE_CANCELLED,
            "window query preserves analysis failure status");
      plainroot_render_text_bidi_source_window_destroy_v1(window);
    }
    plainroot_render_text_bidi_source_analysis_destroy_v1(analysis);
  }

  test_source generated = {NULL, 1024 * 1024, 64 * 1024, 53, 2, 0, 0, 1};
  options = make_options(&generated);
  analysis = plainroot_render_text_bidi_source_analysis_create_v1(&options);
  check(analysis != NULL, "allocate 1 MiB generated-source analysis");
  if (analysis != NULL) {
    const plainroot_render_text_bidi_source_metrics_v1 large_metrics =
        get_metrics(analysis);
    check(large_metrics.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK,
          "index a 1 MiB source-backed paragraph");
    check(large_metrics.source_bytes_scanned >= generated.length,
          "large-source scan reports its work");
    check(large_metrics.retained_index_capacity_bytes < generated.length / 4,
          "large-source analysis retains a sparse index, not paragraph bytes");
    plainroot_render_text_bidi_source_analysis_destroy_v1(analysis);
  }

  const size_t neutral_run_bytes = 1024 * 1024;
  char *neutral_text = (char *)malloc(neutral_run_bytes + 3);
  check(neutral_text != NULL, "allocate a long neutral-run fixture");
  if (neutral_text != NULL) {
    neutral_text[0] = 'a';
    memset(neutral_text + 1, ' ', neutral_run_bytes);
    neutral_text[neutral_run_bytes + 1] = (char)0xd8;
    neutral_text[neutral_run_bytes + 2] = (char)0xa7;
    test_source neutral_storage = {
        neutral_text, neutral_run_bytes + 3, 64 * 1024, 54, 3, 0, 0, 0};
    options = make_options(&neutral_storage);
    analysis = plainroot_render_text_bidi_source_analysis_create_v1(&options);
    check(analysis != NULL, "analyze a long whitespace-neutral run");
    if (analysis != NULL) {
      const plainroot_render_text_bidi_source_metrics_v1 neutral_metrics =
          get_metrics(analysis);
      check(neutral_metrics.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK,
            "complete long whitespace-neutral analysis");
      window = plainroot_render_text_bidi_source_analysis_resolve_window_v1(
          analysis, neutral_storage.identity, neutral_storage.revision,
          64 * 1024, 32);
      check(window != NULL,
            "resolve a source window from inside a neutral-run checkpoint");
      if (window != NULL) {
        const plainroot_render_text_bidi_source_window_metrics_v1
            neutral_window = get_window_metrics(window);
        check(neutral_window.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK &&
                  neutral_window.item_count == 32,
              "long neutral-run checkpoint resolves a complete window");
        for (size_t index = 0; index < neutral_window.item_count; ++index) {
          plainroot_render_text_bidi_source_item_v1 item = {0};
          item.struct_size = sizeof(item);
          check(plainroot_render_text_bidi_source_window_get_item_v1(
                    window, index, &item),
                "read an item from the long neutral-run window");
          check(item.codepoint == ' ' &&
                    item.original_class ==
                        PLAINROOT_RENDER_TEXT_BIDI_CLASS_WS &&
                    item.weak_resolved_class ==
                        PLAINROOT_RENDER_TEXT_BIDI_CLASS_WS &&
                    item.resolved_level == 0 &&
                    item.source_byte_offset == 64 * 1024 + index,
                "checkpoint retains the resolved whitespace range and offsets");
        }
        plainroot_render_text_bidi_source_window_destroy_v1(window);
      }
      plainroot_render_text_bidi_source_analysis_destroy_v1(analysis);
    }
    free(neutral_text);
  }

  options = make_options(&generated);
  analysis =
      plainroot_render_text_bidi_source_analysis_create_incremental_v1(
          &options);
  check(analysis != NULL, "create resumable source-backed analysis");
  if (analysis != NULL) {
    plainroot_render_text_bidi_source_metrics_v1 incremental_metrics =
        get_metrics(analysis);
    check(incremental_metrics.status ==
              PLAINROOT_RENDER_TEXT_BIDI_SOURCE_IN_PROGRESS,
          "incremental create returns before scanning source bytes");
    check(incremental_metrics.source_bytes_scanned == 0,
          "incremental create retains an empty initial progress state");

    window = plainroot_render_text_bidi_source_analysis_resolve_window_v1(
        analysis, generated.identity, generated.revision, 0, 32);
    check(window != NULL, "query an incomplete source analysis");
    if (window != NULL) {
      const plainroot_render_text_bidi_source_window_metrics_v1 pending =
          get_window_metrics(window);
      check(pending.status ==
                PLAINROOT_RENDER_TEXT_BIDI_SOURCE_IN_PROGRESS,
            "window resolution reports that its analysis is incomplete");
      plainroot_render_text_bidi_source_window_destroy_v1(window);
    }

    const uint32_t batch_bytes = 64 * 1024;
    while (incremental_metrics.status ==
           PLAINROOT_RENDER_TEXT_BIDI_SOURCE_IN_PROGRESS) {
      const uint64_t previous_scanned =
          incremental_metrics.source_bytes_scanned;
      const uint32_t step_status =
          plainroot_render_text_bidi_source_analysis_advance_v1(
              analysis, batch_bytes);
      if (step_status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_CANCELLED) {
        check(0, "uninterrupted incremental scan is not cancelled");
        break;
      }
      incremental_metrics = get_metrics(analysis);
      check(incremental_metrics.source_bytes_scanned - previous_scanned <=
                (uint64_t)batch_bytes + 3,
            "one incremental step scans only its byte budget and one codepoint");
    }
    check(incremental_metrics.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK,
          "bounded advances finish the source analysis");
    check(incremental_metrics.source_bytes_scanned == generated.length + 1,
          "resumable auto-direction analysis matches complete scan accounting");
    if (incremental_metrics.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK) {
      check_generated_ascii_window(analysis, &generated, 0,
                                   "resolve the initial generated window");
      check_generated_ascii_window(analysis, &generated, 64 * 1024,
                                   "resolve a window at an internal checkpoint");
      check_generated_ascii_window(analysis, &generated,
                                   (uint32_t)generated.length - 32,
                                   "resolve a window near the run end");
    }
    plainroot_render_text_bidi_source_analysis_destroy_v1(analysis);
  }

  generated.cancelled = 0;
  options = make_options(&generated);
  options.paragraph_direction = PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR;
  analysis =
      plainroot_render_text_bidi_source_analysis_create_incremental_v1(
          &options);
  check(analysis != NULL, "create analysis for cancellation-resume test");
  if (analysis != NULL) {
    check(plainroot_render_text_bidi_source_analysis_advance_v1(
              analysis, 64 * 1024) ==
              PLAINROOT_RENDER_TEXT_BIDI_SOURCE_IN_PROGRESS,
          "incremental scan makes bounded progress before cancellation");
    const plainroot_render_text_bidi_source_metrics_v1 before_cancel =
        get_metrics(analysis);
    check(before_cancel.source_bytes_scanned > 0 &&
              before_cancel.source_bytes_scanned < generated.length,
          "partial source scan has measurable retained progress");
    generated.cancelled = 1;
    const int previous_cancelled_reads = cancelled_read_calls;
    check(plainroot_render_text_bidi_source_analysis_advance_v1(
              analysis, 64 * 1024) ==
              PLAINROOT_RENDER_TEXT_BIDI_SOURCE_CANCELLED,
          "incremental advance reports cooperative source cancellation");
    check(cancelled_read_calls > previous_cancelled_reads,
          "cancelled incremental step reaches the source callback");
    const plainroot_render_text_bidi_source_metrics_v1 paused =
        get_metrics(analysis);
    check(paused.status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_IN_PROGRESS,
          "cancellation retains the resumable analysis state");
    check(paused.source_bytes_scanned >= before_cancel.source_bytes_scanned &&
              paused.source_bytes_scanned -
                      before_cancel.source_bytes_scanned <=
                  64 * 1024,
          "cancellation retains all progress from its bounded scan slice");
    generated.cancelled = 0;
    while (get_metrics(analysis).status ==
           PLAINROOT_RENDER_TEXT_BIDI_SOURCE_IN_PROGRESS) {
      const uint32_t step_status =
          plainroot_render_text_bidi_source_analysis_advance_v1(
              analysis, 64 * 1024);
      if (step_status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_CANCELLED) {
        check(0, "resumed source callback remains available");
        break;
      }
    }
    check(get_metrics(analysis).status ==
              PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK,
          "incremental analysis resumes and completes after cancellation");
    check(get_metrics(analysis).source_bytes_scanned == generated.length,
          "resumed explicit-direction analysis does not rescan its prefix");
    plainroot_render_text_bidi_source_analysis_destroy_v1(analysis);
  }
  generated.cancelled = 0;

  storage.cancelled = 0;
  options = make_options(&storage);
  options.source.byte_length = (uint64_t)INT32_MAX + 1u;
  analysis = plainroot_render_text_bidi_source_analysis_create_v1(&options);
  check(analysis != NULL, "allocate unsupported-size result");
  if (analysis != NULL) {
    const plainroot_render_text_bidi_source_metrics_v1 too_large =
        get_metrics(analysis);
    check(too_large.status ==
              PLAINROOT_RENDER_TEXT_BIDI_SOURCE_UNSUPPORTED_SIZE,
          "unsupported paragraph size is reported without reading source");
    check(too_large.n0_status ==
              PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_NOT_AVAILABLE,
          "unsupported size does not report paired-bracket completeness");
    plainroot_render_text_bidi_source_analysis_destroy_v1(analysis);
  }

  if (failures != 0)
    return 1;
  puts("C ABI source-backed bidi analysis checks passed");
  return 0;
}
