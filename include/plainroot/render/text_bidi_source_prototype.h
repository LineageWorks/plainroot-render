/**
 * @file
 * @brief Experimental bidirectional paragraph layout over caller-supplied text sources.
 *
 * These declarations support a prototype. Review the owning Render package
 * before depending on this surface in a released application.
 */

#ifndef PLAINROOT_RENDER_TEXT_BIDI_SOURCE_PROTOTYPE_H
#define PLAINROOT_RENDER_TEXT_BIDI_SOURCE_PROTOTYPE_H

#include <plainroot/render/text.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PLAINROOT_RENDER_TEXT_BIDI_SOURCE_PROTOTYPE_ABI_VERSION 1u
#define PLAINROOT_RENDER_TEXT_BIDI_SOURCE_WINDOW_MAX_BYTES_V1 (64u * 1024u)

typedef struct plainroot_render_text_bidi_source_analysis_v1
    plainroot_render_text_bidi_source_analysis_v1;
typedef struct plainroot_render_text_bidi_source_window_v1
    plainroot_render_text_bidi_source_window_v1;
typedef struct plainroot_render_text_bidi_source_visual_index_v1
    plainroot_render_text_bidi_source_visual_index_v1;

typedef enum plainroot_render_text_bidi_source_status_v1 {
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_INVALID_REQUEST = 0,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK = 1,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_INVALID_UTF8 = 2,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_PARAGRAPH_SEPARATOR = 3,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_UNSUPPORTED_FSI = 4,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_UNSUPPORTED_ISOLATES = 5,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_UNSUPPORTED_EMBEDDING_LEVELS = 6,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_RESOURCE_LIMIT = 7,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_FAILED = 8,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_CANCELLED = 9,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_CHANGED = 10,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_STALE = 11,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_UNSUPPORTED_SIZE = 12,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_WINDOW_TOO_LARGE = 13,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_IN_PROGRESS = 14,
} plainroot_render_text_bidi_source_status_v1;

typedef enum plainroot_render_text_bidi_source_read_status_v1 {
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_OK = 0,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_CANCELLED = 1,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_CHANGED = 2,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_ERROR = 3,
} plainroot_render_text_bidi_source_read_status_v1;

typedef enum plainroot_render_text_bidi_source_n0_status_v1 {
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_NOT_AVAILABLE = 0,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_COMPLETE = 1,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_PAIR_LIMIT_REACHED = 2,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_BRACKET_STACK_LIMIT_REACHED = 3,
} plainroot_render_text_bidi_source_n0_status_v1;

/** Stable Plainroot bidi classes. They do not expose ICU or FriBidi enums. */
typedef enum plainroot_render_text_bidi_class_v1 {
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_UNKNOWN = 0,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_L = 1,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_R = 2,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_AL = 3,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_EN = 4,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_ES = 5,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_ET = 6,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_AN = 7,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_CS = 8,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_B = 9,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_S = 10,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_WS = 11,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_ON = 12,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_NSM = 13,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_BN = 14,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_LRE = 15,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_LRO = 16,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_RLE = 17,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_RLO = 18,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_PDF = 19,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_LRI = 20,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_RLI = 21,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_FSI = 22,
  PLAINROOT_RENDER_TEXT_BIDI_CLASS_PDI = 23,
} plainroot_render_text_bidi_class_v1;

/** Return OK with a possibly short read; the renderer retries until the
 * requested range is complete. identity and revision identify the immutable
 * byte sequence expected by the caller. Set bytes_read to zero before any
 * early return. The callback must not throw or reenter this API. user_data
 * must remain alive until analysis destruction. */
typedef uint32_t (*plainroot_render_text_bidi_source_read_at_fn_v1)(
    void *user_data, uint64_t identity, uint64_t revision,
    uint64_t byte_offset, char *destination, size_t requested_bytes,
    size_t *bytes_read);

typedef struct plainroot_render_text_bidi_source_v1 {
  uint32_t struct_size;
  void *user_data;
  plainroot_render_text_bidi_source_read_at_fn_v1 read_at;
  uint64_t byte_length;
  uint64_t identity;
  uint64_t revision;
} plainroot_render_text_bidi_source_v1;

typedef struct plainroot_render_text_bidi_source_options_v1 {
  uint32_t struct_size;
  plainroot_render_text_bidi_source_v1 source;
  /** One of plainroot_render_text_paragraph_direction_v1 from text.h. */
  uint32_t paragraph_direction;
  uint32_t reserved;
} plainroot_render_text_bidi_source_options_v1;

typedef struct plainroot_render_text_bidi_source_metrics_v1 {
  uint32_t struct_size;
  uint32_t status;
  uint32_t n0_status;
  uint32_t paragraph_level;
  uint64_t source_identity;
  uint64_t source_revision;
  uint64_t source_byte_length;
  uint64_t source_bytes_scanned;
  uint64_t source_bytes_read;
  uint64_t retained_index_capacity_bytes;
} plainroot_render_text_bidi_source_metrics_v1;

typedef struct plainroot_render_text_bidi_source_window_metrics_v1 {
  uint32_t struct_size;
  uint32_t status;
  uint32_t n0_status;
  uint32_t paragraph_level;
  uint64_t source_byte_offset;
  uint64_t source_byte_length;
  uint64_t source_bytes_scanned;
  uint64_t source_bytes_read;
  uint64_t retained_window_capacity_bytes;
  size_t item_count;
} plainroot_render_text_bidi_source_window_metrics_v1;

/** Resolved logical neighbors immediately outside a bounded source window.
 * This query is independent of the window's visual-run result so clients that
 * do not need caret affinity at clipped bidi boundaries pay no extra reads.
 * A missing edge can mean paragraph boundary, an omitted formatting control,
 * or an unavailable neighbor result. Levels use Plainroot's stable resolved
 * UAX #9 level values. */
typedef struct plainroot_render_text_bidi_source_window_edges_v1 {
  uint32_t struct_size;
  uint32_t status;
  uint32_t has_preceding_level;
  uint32_t preceding_resolved_level;
  uint32_t has_following_level;
  uint32_t following_resolved_level;
  uint64_t source_bytes_scanned;
  uint64_t source_bytes_read;
} plainroot_render_text_bidi_source_window_edges_v1;

typedef struct plainroot_render_text_bidi_source_item_v1 {
  uint32_t struct_size;
  uint32_t codepoint;
  uint64_t source_byte_offset;
  uint32_t original_class;
  uint32_t explicit_class;
  uint32_t weak_class;
  uint32_t weak_resolved_class;
  uint32_t explicit_level;
  uint32_t resolved_level;
  uint32_t removed_from_implicit;
} plainroot_render_text_bidi_source_item_v1;

typedef struct plainroot_render_text_bidi_source_visual_run_v1 {
  uint32_t struct_size;
  uint32_t resolved_level;
  /** Exclusive source-byte range in paragraph coordinates. */
  uint64_t byte_start;
  uint64_t byte_end;
  /** PLAINROOT_RENDER_TEXT_LTR or PLAINROOT_RENDER_TEXT_RTL from text.h. */
  uint32_t direction;
} plainroot_render_text_bidi_source_visual_run_v1;

typedef enum plainroot_render_text_bidi_source_visual_index_status_v1 {
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_INVALID_REQUEST = 0,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_IN_PROGRESS = 1,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK = 2,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_RESOURCE_LIMIT = 3,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_UNSUPPORTED = 4,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_CANCELLED = 5,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_SOURCE_CHANGED = 6,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_READ_FAILED = 7,
  PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_STALE = 8,
} plainroot_render_text_bidi_source_visual_index_status_v1;

/** A run in global left-to-right visual order. byte_start/end remain in
 * paragraph logical-byte coordinates. visual_order is the zero-based index
 * returned by get_visual_run_v1. */
typedef struct plainroot_render_text_bidi_source_global_visual_run_v1 {
  uint32_t struct_size;
  uint32_t resolved_level;
  uint64_t byte_start;
  uint64_t byte_end;
  uint64_t visual_order;
  uint32_t direction;
} plainroot_render_text_bidi_source_global_visual_run_v1;

typedef struct plainroot_render_text_bidi_source_visual_index_metrics_v1 {
  uint32_t struct_size;
  uint32_t status;
  uint64_t source_identity;
  uint64_t source_revision;
  uint64_t source_byte_length;
  uint64_t source_bytes_scanned;
  uint64_t source_bytes_read;
  uint64_t retained_capacity_bytes;
  uint64_t maximum_retained_bytes;
  uint64_t next_source_byte_offset;
  size_t visual_run_count;
} plainroot_render_text_bidi_source_visual_index_metrics_v1;

#define PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_MAX_BYTES_V1 \
  (64u * 1024u * 1024u)

/** Shape one bounded source window using the visual runs returned by the
 * source-backed bidi analyzer. The run list must cover the window exactly,
 * without gaps or overlaps, and every run boundary must be a grapheme
 * boundary. Runs are supplied in visual left-to-right order. The input UTF-8
 * stays in logical order and shaping_context_utf8 may provide bounded
 * same-revision HarfBuzz context around it. The result is an ordinary text
 * layout with window-relative glyph clusters and caret offsets. This prototype
 * rejects windows containing source bytes omitted from the run list (for
 * example, formatting controls removed by the current analyzer); callers can
 * fall back to ordinary bounded-context shaping in that case. */
typedef struct plainroot_render_text_bidi_source_layout_options_v1 {
  uint32_t struct_size;
  plainroot_render_text_layout_options_v2 base;
  uint64_t source_window_byte_offset;
  const plainroot_render_text_bidi_source_visual_run_v1 *visual_runs;
  size_t visual_run_count;
  const char *shaping_context_utf8;
  uint32_t shaping_context_utf8_length;
  uint32_t shaping_context_item_offset;
  uint64_t output_budget_bytes;
} plainroot_render_text_bidi_source_layout_options_v1;

/** V2 optionally supplies the bidi levels immediately outside the source
 * window. The layout adds the missing alternate caret affinity at a clipped
 * edge only when the adjacent resolved level has opposite direction parity
 * from the first or last logical visible run. */
typedef struct plainroot_render_text_bidi_source_layout_options_v2 {
  uint32_t struct_size;
  plainroot_render_text_bidi_source_layout_options_v1 base;
  uint32_t has_preceding_level;
  uint32_t preceding_resolved_level;
  uint32_t has_following_level;
  uint32_t following_resolved_level;
} plainroot_render_text_bidi_source_layout_options_v2;

#define PLAINROOT_RENDER_TEXT_BIDI_SOURCE_LAYOUT_MAX_OUTPUT_BYTES_V1           \
  (16u * 1024u * 1024u)

/** This API is an opt-in prototype. identity and revision must be nonzero.
 * The create entry point runs synchronously; call it and resolve windows from
 * a worker when the source may be large. The incremental create/advance pair
 * processes bounded source-byte batches and can retain progress across source
 * read cancellation. Supported paragraphs use the streaming
 * sparse index. If that path encounters isolates, changed embedding levels, or
 * incomplete paired-bracket metadata, paragraphs up to 256 KiB use a bounded
 * full-paragraph fallback through the renderer's existing bidi resolver.
 * Larger unsupported paragraphs report a resource or unsupported status for
 * caller fallback. Successful windows expose directional runs in visual order
 * for the requested window. Run byte ranges use paragraph coordinates. This
 * does not shape text or provide
 * cross-window visual positions. Full-paragraph fallback windows may report
 * zero per-item diagnostics while still returning complete visual runs. Keep
 * source bytes immutable and source callbacks serialized for the lifetime of an
 * analysis. The streaming path accepts paragraphs up to INT32_MAX bytes;
 * the full-paragraph fallback is capped at 256 KiB. Capacity metrics include
 * retained caller-owned buffers but exclude allocator metadata and
 * callback-owned storage. */
PLAINROOT_RENDER_API plainroot_render_text_bidi_source_analysis_v1 *
plainroot_render_text_bidi_source_analysis_create_v1(
    const plainroot_render_text_bidi_source_options_v1 *options);
/** Create a resumable analysis without scanning the source. Call advance with a
 * nonzero byte budget until metrics report OK or a terminal status. If advance
 * returns CANCELLED, metrics remain IN_PROGRESS and a later advance may resume
 * after the source callback's cancellation condition is cleared. Each advance
 * scans no more than its byte budget plus one UTF-8 code point, though source
 * reads are buffered in bounded 64 KiB chunks. */
PLAINROOT_RENDER_API plainroot_render_text_bidi_source_analysis_v1 *
plainroot_render_text_bidi_source_analysis_create_incremental_v1(
    const plainroot_render_text_bidi_source_options_v1 *options);
PLAINROOT_RENDER_API uint32_t
plainroot_render_text_bidi_source_analysis_advance_v1(
    plainroot_render_text_bidi_source_analysis_v1 *analysis,
    uint32_t max_source_bytes);
PLAINROOT_RENDER_API void plainroot_render_text_bidi_source_analysis_destroy_v1(
    plainroot_render_text_bidi_source_analysis_v1 *analysis);
PLAINROOT_RENDER_API int
plainroot_render_text_bidi_source_analysis_get_metrics_v1(
    const plainroot_render_text_bidi_source_analysis_v1 *analysis,
    plainroot_render_text_bidi_source_metrics_v1 *metrics);
PLAINROOT_RENDER_API plainroot_render_text_bidi_source_window_v1 *
plainroot_render_text_bidi_source_analysis_resolve_window_v1(
    const plainroot_render_text_bidi_source_analysis_v1 *analysis,
    uint64_t expected_identity, uint64_t expected_revision,
    uint64_t byte_offset, uint64_t byte_length);
PLAINROOT_RENDER_API int
plainroot_render_text_bidi_source_analysis_resolve_window_edges_v1(
    const plainroot_render_text_bidi_source_analysis_v1 *analysis,
    uint64_t expected_identity, uint64_t expected_revision,
    uint64_t byte_offset, uint64_t byte_length,
    plainroot_render_text_bidi_source_window_edges_v1 *edges);
/** Build a bounded global visual-order map from a completed source analysis.
 * The source analysis must outlive this handle. The map is built in bounded
 * logical windows by visual_index_advance_v1; max_source_bytes is a target
 * batch size, and one UTF-8 code point may be processed beyond it. The map
 * requires complete N0 bracket analysis and a supported bidi source. If its
 * run map exceeds maximum_retained_bytes, it terminates with RESOURCE_LIMIT.
 * The budget counts retained vector capacity, not allocator metadata. */
PLAINROOT_RENDER_API plainroot_render_text_bidi_source_visual_index_v1 *
plainroot_render_text_bidi_source_visual_index_create_v1(
    const plainroot_render_text_bidi_source_analysis_v1 *analysis,
    uint64_t maximum_retained_bytes);
PLAINROOT_RENDER_API void
plainroot_render_text_bidi_source_visual_index_destroy_v1(
    plainroot_render_text_bidi_source_visual_index_v1 *index);
PLAINROOT_RENDER_API uint32_t
plainroot_render_text_bidi_source_visual_index_advance_v1(
    plainroot_render_text_bidi_source_visual_index_v1 *index,
    uint32_t max_source_bytes);
PLAINROOT_RENDER_API int
plainroot_render_text_bidi_source_visual_index_get_metrics_v1(
    const plainroot_render_text_bidi_source_visual_index_v1 *index,
    plainroot_render_text_bidi_source_visual_index_metrics_v1 *metrics);
PLAINROOT_RENDER_API int
plainroot_render_text_bidi_source_visual_index_get_visual_run_v1(
    const plainroot_render_text_bidi_source_visual_index_v1 *index,
    uint64_t expected_identity, uint64_t expected_revision,
    size_t visual_order,
    plainroot_render_text_bidi_source_global_visual_run_v1 *run);
/** Find the run touching a caret in logical source coordinates. LEADING selects
 * the run of the grapheme beginning at byte_offset; TRAILING selects the run
 * of the grapheme ending there. The caller supplies a grapheme-boundary offset
 * from a caret map produced for the same immutable source revision. */
PLAINROOT_RENDER_API int
plainroot_render_text_bidi_source_visual_index_get_run_at_caret_v1(
    const plainroot_render_text_bidi_source_visual_index_v1 *index,
    uint64_t expected_identity, uint64_t expected_revision,
    uint64_t byte_offset, uint32_t affinity,
    plainroot_render_text_bidi_source_global_visual_run_v1 *run);
PLAINROOT_RENDER_API void plainroot_render_text_bidi_source_window_destroy_v1(
    plainroot_render_text_bidi_source_window_v1 *window);
PLAINROOT_RENDER_API int plainroot_render_text_bidi_source_window_get_metrics_v1(
    const plainroot_render_text_bidi_source_window_v1 *window,
    plainroot_render_text_bidi_source_window_metrics_v1 *metrics);
PLAINROOT_RENDER_API int plainroot_render_text_bidi_source_window_get_item_v1(
    const plainroot_render_text_bidi_source_window_v1 *window, size_t index,
    plainroot_render_text_bidi_source_item_v1 *item);
PLAINROOT_RENDER_API size_t
plainroot_render_text_bidi_source_window_visual_run_count_v1(
    const plainroot_render_text_bidi_source_window_v1 *window);
PLAINROOT_RENDER_API int
plainroot_render_text_bidi_source_window_get_visual_run_v1(
    const plainroot_render_text_bidi_source_window_v1 *window, size_t index,
    plainroot_render_text_bidi_source_visual_run_v1 *run);
PLAINROOT_RENDER_API plainroot_render_text_layout *
plainroot_render_text_layout_create_bidi_source_window_v1(
    const plainroot_render_text_context *context,
    const plainroot_render_text_bidi_source_layout_options_v1 *options);
PLAINROOT_RENDER_API plainroot_render_text_layout *
plainroot_render_text_layout_create_bidi_source_window_v2(
    const plainroot_render_text_context *context,
    const plainroot_render_text_bidi_source_layout_options_v2 *options);

#ifdef __cplusplus
}
#endif

#endif
