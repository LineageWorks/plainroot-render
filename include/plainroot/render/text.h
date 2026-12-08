/**
 * @file
 * @brief Font and paragraph layout, text shaping, hit testing, and text rendering data.
 *
 * Pass explicit UTF-8 byte lengths and font information to shape text. Check
 * the layout or run version for cluster, positioning, and ownership details
 * before reusing glyph data.
 */

#ifndef PLAINROOT_RENDER_TEXT_H
#define PLAINROOT_RENDER_TEXT_H

#include <plainroot/render/render.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PLAINROOT_RENDER_TEXT_ABI_VERSION 1u
#define PLAINROOT_RENDER_TEXT_TAG(a, b, c, d) \
  (((uint32_t)(uint8_t)(a) << 24) | ((uint32_t)(uint8_t)(b) << 16) | \
   ((uint32_t)(uint8_t)(c) << 8) | (uint32_t)(uint8_t)(d))

typedef struct plainroot_render_text_context plainroot_render_text_context;
typedef struct plainroot_render_text_layout plainroot_render_text_layout;
typedef struct plainroot_render_text_paragraph_layout
    plainroot_render_text_paragraph_layout;
typedef struct plainroot_render_text_visual_window_v1
    plainroot_render_text_visual_window_v1;
typedef struct plainroot_render_text_visual_paragraph_v1
    plainroot_render_text_visual_paragraph_v1;

typedef enum plainroot_render_text_direction_v1 {
  PLAINROOT_RENDER_TEXT_LTR = 1,
  PLAINROOT_RENDER_TEXT_RTL = 2,
} plainroot_render_text_direction_v1;

/** V1/V2 are immutable single-font contexts. V3 accepts an ordered set of
 * faces. Font bytes are copied on creation. face_index selects a face of an
 * OpenType collection, not a variable-font named instance. Version 1 uses the
 * font's default variation coordinates. */
typedef struct plainroot_render_text_context_options_v1 {
  uint32_t struct_size;
  const void *font_data;
  size_t font_data_size;
  uint32_t face_index;
} plainroot_render_text_context_options_v1;

/** OpenType variation coordinate in user design units, such as 650 for `wght`.
 * Tags use the OpenType four-byte, most-significant-byte-first encoding. */
typedef struct plainroot_render_text_variation_v1 {
  uint32_t axis_tag;
  float value;
} plainroot_render_text_variation_v1;

/** Additive context options. Each axis may appear once; coordinates must be
 * finite and within the font axis range. Unspecified axes use font defaults. */
typedef struct plainroot_render_text_context_options_v2 {
  uint32_t struct_size;
  const void *font_data;
  size_t font_data_size;
  uint32_t face_index;
  const plainroot_render_text_variation_v1 *variations;
  size_t variation_count;
} plainroot_render_text_context_options_v2;

/** One ordered face in a fallback set. The renderer copies bytes and
 * variations; face zero is preferred, later faces are fallback candidates. */
typedef struct plainroot_render_text_font_source_v1 {
  uint32_t struct_size;
  const void *font_data;
  size_t font_data_size;
  uint32_t face_index;
  const plainroot_render_text_variation_v1 *variations;
  size_t variation_count;
} plainroot_render_text_font_source_v1;

typedef struct plainroot_render_text_context_options_v3 {
  uint32_t struct_size;
  const plainroot_render_text_font_source_v1 *fonts;
  size_t font_count;
} plainroot_render_text_context_options_v3;

/** One horizontal UTF-8 run. Direction changes within the run are resolved
 * with the Unicode Bidirectional Algorithm. A V3 context selects an ordered
 * face covering the bidi/script run, or selects a face per extended grapheme
 * cluster when no face covers the run. The caller handles line breaking, tabs, and
 * wrapping. Invalid UTF-8, control characters, and line separators are
 * rejected. Empty runs are valid.
 * script_tag is an ISO 15924 tag packed most-significant byte first (e.g.
 * 'Latn' = 0x4c61746e), or zero to infer; language is a BCP 47 tag or NULL.
 * All distances use logical units; there is no output scale or pixel hinting.
 * font_size must be finite, greater than zero and at most 4096. */
typedef struct plainroot_render_text_layout_options_v1 {
  uint32_t struct_size;
  const char *utf8;
  uint32_t utf8_length;
  float font_size;
  uint32_t direction;
  uint32_t script_tag;
  const char *language;
} plainroot_render_text_layout_options_v1;

/** V2 adds typographic metrics without changing the V1 contract. font_weight
 * is a CSS/OpenType-like value in [1, 1000]; variable fonts with a `wght`
 * axis use the nearest supported coordinate. Static faces retain their
 * inherent weight. letter_spacing is added between shaped grapheme clusters.
 * A zero line_height uses the face's natural line advance; otherwise the
 * requested baseline advance is used when it is at least ascent + descent. */
typedef struct plainroot_render_text_layout_options_v2 {
  uint32_t struct_size;
  plainroot_render_text_layout_options_v1 base;
  float font_weight;
  float letter_spacing;
  float line_height;
} plainroot_render_text_layout_options_v2;

/** Exact facts about a complete, simple LTR paragraph whose bytes are all
 * printable ASCII and whose first character is a Latin letter. The caller
 * builds this summary while indexing the paragraph and keeps it associated
 * with that source revision. It lets a bounded paragraph slice retain full-
 * paragraph font fallback without rescanning the complete paragraph. */
typedef struct plainroot_render_text_ascii_summary_v1 {
  uint32_t struct_size;
  uint32_t kind;
  uint64_t paragraph_byte_length;
  uint64_t source_slice_byte_offset;
  uint64_t printable_ascii_characters[2];
} plainroot_render_text_ascii_summary_v1;

#define PLAINROOT_RENDER_TEXT_ASCII_SUMMARY_SIMPLE_LTR_V1 1u

/** V3 adds an exact whole-paragraph ASCII summary for the bounded UTF-8 slice
 * in base.base. Slice offsets and layout coordinates remain caller-owned and
 * local to the supplied slice. Unsupported or inconsistent summaries fail
 * layout creation instead of silently using a different fallback font. */
typedef struct plainroot_render_text_layout_options_v3 {
  uint32_t struct_size;
  plainroot_render_text_layout_options_v2 base;
  plainroot_render_text_ascii_summary_v1 paragraph_summary;
} plainroot_render_text_layout_options_v3;

/** Exact whole-paragraph facts for a bounded slice of a uniformly directed,
 * single-script UTF-8 paragraph. codepoints is a sorted, unique list of every
 * Unicode scalar value in the complete paragraph. The caller keeps it tied to
 * the same document revision as the slice. */
typedef struct plainroot_render_text_uniform_paragraph_summary_v1 {
  uint32_t struct_size;
  uint32_t kind;
  uint32_t direction;
  uint32_t script_tag;
  uint64_t paragraph_byte_length;
  uint64_t source_slice_byte_offset;
  const uint32_t *codepoints;
  size_t codepoint_count;
} plainroot_render_text_uniform_paragraph_summary_v1;

#define PLAINROOT_RENDER_TEXT_UNIFORM_PARAGRAPH_SUMMARY_V1 1u

/** V4 uses cached paragraph direction, script, and scalar facts to shape a
 * bounded slice with one face that covers the paragraph. Bidi resolution is
 * performed on the supplied slice, so weak-type sequences or bracket pairs
 * split at its boundaries can differ from full-paragraph layout. Use V5 with
 * sufficient context or V7 with the complete paragraph for paragraph-aware
 * bidi layout. Mixed-direction or mixed-script summaries are rejected. */
typedef struct plainroot_render_text_layout_options_v4 {
  uint32_t struct_size;
  plainroot_render_text_layout_options_v2 base;
  plainroot_render_text_uniform_paragraph_summary_v1 paragraph_summary;
} plainroot_render_text_layout_options_v4;

/** V5 additionally provides bounded UTF-8 context around the item in base.
 * shaping_context_utf8 contains prefix + item + suffix, and
 * shaping_context_item_offset points to the exact item bytes. FriBidi resolves
 * bidi in that context using the summary direction, while HarfBuzz shapes only
 * the item using adjacent script context. The returned layout owns only
 * base.base.base.utf8 and has clusters relative to that item. Context must be
 * from the same paragraph revision and agree with its uniform summary. For
 * exact parity, it must contain every bidi-sensitive sequence affecting the
 * item; a pair or sequence crossing the context boundary can still differ
 * from full-paragraph layout. Use V7 with the complete paragraph when that
 * context cannot be guaranteed. */
typedef struct plainroot_render_text_layout_options_v5 {
  uint32_t struct_size;
  plainroot_render_text_layout_options_v4 base;
  const char *shaping_context_utf8;
  uint32_t shaping_context_utf8_length;
  uint32_t shaping_context_item_offset;
} plainroot_render_text_layout_options_v5;

#define PLAINROOT_RENDER_TEXT_SHAPING_CONTEXT_MAX_BYTES_V1 (160u * 1024u)

/* Maximum logical source range accepted by the reusable paragraph range
 * layout API. The paragraph itself may be larger, subject to its analysis
 * scratch budget. */
#define PLAINROOT_RENDER_TEXT_VISUAL_PARAGRAPH_RANGE_MAX_BYTES_V1 (64u * 1024u)

/* Complete paragraphs have their own larger bound because the renderer
 * resolves bidi across the whole paragraph while retaining only the requested
 * item. This does not change the V5/V6 partial-context limit above. */
#define PLAINROOT_RENDER_TEXT_COMPLETE_PARAGRAPH_MAX_BYTES_V1 (256u * 1024u)

/** V6 applies bounded HarfBuzz context to ordinary mixed-script layout. The
 * renderer resolves bidi and fallback runs for base.base.utf8; each run is
 * shaped with its matching range in shaping_context_utf8. The caller supplies
 * the paragraph base direction and keeps context from the same source
 * revision. This does not resolve bidi against text outside base.base.utf8. */
typedef struct plainroot_render_text_layout_options_v6 {
  uint32_t struct_size;
  plainroot_render_text_layout_options_v2 base;
  const char *shaping_context_utf8;
  uint32_t shaping_context_utf8_length;
  uint32_t shaping_context_item_offset;
} plainroot_render_text_layout_options_v6;

/** AUTO uses the Unicode paragraph algorithm's default first-strong base
 * direction. LTR and RTL force a paragraph base direction. */
typedef enum plainroot_render_text_paragraph_direction_v1 {
  PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO = 0,
  PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR = 1,
  PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL = 2,
} plainroot_render_text_paragraph_direction_v1;

/** V7 uses a complete paragraph snapshot (at most
 * PLAINROOT_RENDER_TEXT_COMPLETE_PARAGRAPH_MAX_BYTES_V1 bytes) for bidi
 * resolution and HarfBuzz shaping context, while shaping and retaining only
 * the item in base. paragraph_utf8 must contain one complete paragraph
 * without CR/LF line breaks; item_offset identifies base.base.utf8 inside
 * that paragraph. */
typedef struct plainroot_render_text_layout_options_v7 {
  uint32_t struct_size;
  plainroot_render_text_layout_options_v2 base;
  const char* paragraph_utf8;
  uint32_t paragraph_utf8_length;
  uint32_t item_offset;
  uint32_t paragraph_direction;
} plainroot_render_text_layout_options_v7;

/** V8 resolves bidi using a bounded context window around the item. The window
 * is treated as a paragraph with the supplied base direction; it may omit
 * earlier or later source text. This improves window layout when the relevant
 * bidi state is present in the supplied context, but does not claim full
 * paragraph equivalence when required UAX #9 state lies outside it. For exact
 * whole-paragraph resolution use V7 when the complete paragraph fits its
 * bound. The returned layout retains only base.base.utf8. */
typedef struct plainroot_render_text_layout_options_v8 {
  uint32_t struct_size;
  plainroot_render_text_layout_options_v2 base;
  const char* bidi_context_utf8;
  uint32_t bidi_context_utf8_length;
  uint32_t item_offset;
  uint32_t paragraph_direction;
} plainroot_render_text_layout_options_v8;

#define PLAINROOT_RENDER_TEXT_BIDI_CONTEXT_MAX_BYTES_V1 (160u * 1024u)

/** Positioned glyph origin relative to the run's baseline origin (0,0), with
 * +x right, +y down. Glyph x positions use the run's visual left edge as the
 * origin for both directions; glyph advances retain the shaper's direction.
 * Glyphs are in drawing order, not UTF-8 order. cluster is a UTF-8 byte offset
 * into the owned run; several glyphs may share a grapheme cluster. Clusters
 * are not caret positions. glyph_id 0 is the font's missing-glyph outline. */
typedef struct plainroot_render_text_glyph_v1 {
  uint32_t struct_size;
  uint32_t glyph_id;
  uint32_t cluster;
  float x;
  float y;
  float advance_x;
  float advance_y;
} plainroot_render_text_glyph_v1;

typedef struct plainroot_render_text_metrics_v1 {
  uint32_t struct_size;
  float font_size;
  /** Physical run width; non-negative for both text directions. */
  float advance_x;
  float advance_y;
  float ascent;
  float descent;
  /** Font line advance is ascent + descent + line_gap. */
  float line_gap;
  /** Union of unhinted glyph ink bounds; zero for a run without ink. */
  float ink_x;
  float ink_y;
  float ink_width;
  float ink_height;
} plainroot_render_text_metrics_v1;

/** A logical UTF-8 grapheme boundary at a visual x coordinate. LEADING is the
 * side before the grapheme beginning at utf8_offset; TRAILING is the side
 * after the grapheme ending there. At a bidirectional boundary, both stops
 * are retained when the same byte offset has two visual positions. */
typedef enum plainroot_render_text_caret_affinity_v1 {
  PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING = 1,
  PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING = 2,
} plainroot_render_text_caret_affinity_v1;

typedef struct plainroot_render_text_caret_stop_v1 {
  uint32_t struct_size;
  uint32_t utf8_offset;
  uint32_t affinity;
  float x;
} plainroot_render_text_caret_stop_v1;

typedef enum plainroot_render_text_visual_window_status_v1 {
  PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_INVALID_REQUEST = 0,
  PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_OK = 1,
  PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_UNSUPPORTED_FONT_SET = 2,
  PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_RESOURCE_LIMIT = 3,
  PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_BIDI_ANALYSIS_FAILED = 4,
  PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_SHAPING_FAILED = 5,
  PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_UNSUPPORTED_VISUAL_RUNS = 6,
  PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_ANCHOR_NOT_FOUND = 7,
  PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_CANCELLED = 8,
} plainroot_render_text_visual_window_status_v1;

/** Return nonzero when a paragraph analysis should stop. This synchronous
 * callback runs on the calling thread, must not throw or reenter the renderer,
 * and its user_data must remain valid until the call returns. Analysis checks
 * between bounded stages; ICU work already in progress cannot be interrupted. */
typedef int (*plainroot_render_text_cancel_requested_fn_v1)(void *user_data);

/** Resolve one immutable paragraph once so callers can request many bounded
 * visual windows without repeating UTF-8 decoding, grapheme segmentation, or
 * paragraph bidi/script itemization. The UTF-8 bytes and text context are
 * borrowed and must remain alive and unchanged until the paragraph handle is
 * destroyed. scratch_budget_bytes covers paragraph analysis storage and its
 * estimated temporary resolver peak; it is a modeled budget, not a strict
 * process-memory cap. */
typedef struct plainroot_render_text_visual_paragraph_options_v1 {
  uint32_t struct_size;
  plainroot_render_text_layout_options_v1 paragraph;
  uint64_t document_byte_base;
  uint64_t scratch_budget_bytes;
} plainroot_render_text_visual_paragraph_options_v1;

/** V2 separates the paragraph's AUTO/LTR/RTL base direction from the shaping
 * options' required fallback direction. This preserves first-strong paragraph
 * resolution while keeping the shaping contract explicit. */
typedef struct plainroot_render_text_visual_paragraph_options_v2 {
  uint32_t struct_size;
  plainroot_render_text_visual_paragraph_options_v1 base;
  uint32_t paragraph_direction;
  uint32_t reserved;
} plainroot_render_text_visual_paragraph_options_v2;

typedef struct plainroot_render_text_visual_paragraph_metrics_v1 {
  uint32_t struct_size;
  uint32_t status;
  uint64_t document_byte_base;
  uint64_t source_byte_length;
  uint64_t source_bytes_scanned;
  uint64_t retained_scratch_bytes;
  uint64_t peak_analysis_scratch_bytes;
  uint64_t visual_run_count;
  double paragraph_decode_ms;
  double bidi_itemization_ms;
} plainroot_render_text_visual_paragraph_metrics_v1;

/** A per-viewport request against reusable paragraph analysis. The scratch
 * budget includes the retained paragraph index plus temporary shaping work.
 * source_bytes_scanned and paragraph analysis timings in the returned window
 * metrics are zero because this request reuses the paragraph handle. */
typedef struct plainroot_render_text_visual_paragraph_window_options_v1 {
  uint32_t struct_size;
  uint64_t anchor_document_byte_offset;
  uint32_t anchor_affinity;
  uint32_t reserved;
  float extent_before;
  float extent_after;
  uint64_t output_budget_bytes;
  uint64_t paragraph_scratch_budget_bytes;
  uint64_t shaping_work_budget_bytes;
} plainroot_render_text_visual_paragraph_window_options_v1;

/** Shape a bounded logical byte range from a reusable paragraph analysis.
 * document_byte_start/end are absolute offsets in the paragraph's document
 * coordinate space and must fall on grapheme boundaries. The returned normal
 * text layout owns the range text and exposes ordinary glyph and caret APIs.
 * output_budget_bytes bounds the modeled retained layout output; it does not
 * include allocator or shaper transient overhead. */
typedef struct plainroot_render_text_visual_paragraph_range_layout_options_v1 {
  uint32_t struct_size;
  uint32_t reserved;
  uint64_t document_byte_start;
  uint64_t document_byte_end;
  uint64_t output_budget_bytes;
} plainroot_render_text_visual_paragraph_range_layout_options_v1;

/** V2 keeps the V1 absolute offsets, grapheme-aligned endpoints, and 64 KiB
 * range maximum. It preserves paragraph-relative visual positions when
 * selected logical bytes occupy discontiguous visual ranges. It shapes omitted
 * runs and full runs partially intersected by the selection, retaining only
 * selected glyphs. The additional input-byte budget bounds that work; it does
 * not bound allocator or shaper overhead. */
typedef struct plainroot_render_text_visual_paragraph_range_layout_options_v2 {
  uint32_t struct_size;
  uint32_t reserved;
  uint64_t document_byte_start;
  uint64_t document_byte_end;
  uint64_t output_budget_bytes;
  uint64_t additional_shape_input_budget_bytes;
} plainroot_render_text_visual_paragraph_range_layout_options_v2;

/** A bounded visual viewport over one complete logical paragraph. The input
 * bytes remain caller-owned for the call. The renderer resolves paragraph
 * bidi/script/fallback, then retains only complete glyph clusters around the
 * document-absolute anchor. The returned x coordinates place that anchor at
 * zero. A conservative fixed-array budget check runs before input scanning.
 * After UTF-8 validation, fixed capacities are sized by decoded code points;
 * FriBidi's bidi-type run count is checked before paragraph resolution, and
 * script-run storage is sized from the resulting runs. The scratch estimate
 * includes tracked renderer capacities and a conservative model of FriBidi
 * run-list and bracket-pair allocations. ICU, other FriBidi paths, HarfBuzz,
 * allocator, and implementation overhead may add to these estimates; the
 * budget is not a strict process-memory cap. */
typedef struct plainroot_render_text_visual_window_options_v1 {
  uint32_t struct_size;
  plainroot_render_text_layout_options_v1 paragraph;
  uint64_t document_byte_base;
  uint64_t anchor_document_byte_offset;
  uint32_t anchor_affinity;
  float extent_before;
  float extent_after;
  uint64_t output_budget_bytes;
  uint64_t paragraph_scratch_budget_bytes;
  uint64_t shaping_work_budget_bytes;
} plainroot_render_text_visual_window_options_v1;

typedef struct plainroot_render_text_visual_window_metrics_v1 {
  uint32_t struct_size;
  uint32_t status;
  uint64_t anchor_document_byte_offset;
  uint32_t anchor_affinity;
  uint32_t reserved;
  size_t fragment_count;
  size_t caret_count;
  size_t glyph_count;
  uint64_t shaped_source_bytes;
  /** Sum of unique source spans analyzed; repeated internal passes are not
   * counted again. */
  uint64_t source_bytes_scanned;
  /** Peak paragraph scratch estimate across the bidi and shaping phases. */
  uint64_t paragraph_scratch_bytes_estimate;
  uint64_t output_bytes_estimate;
  uint64_t expansion_iterations;
  uint64_t visual_runs_shaped;
  double paragraph_decode_ms;
  double bidi_itemization_ms;
  double progressive_shaping_ms;
  float actual_visual_left;
  float actual_visual_right;
  uint32_t touches_visual_left_run_edge;
  uint32_t touches_visual_right_run_edge;
  float visual_left_run_edge_x;
  float visual_right_run_edge_x;
} plainroot_render_text_visual_window_metrics_v1;

typedef struct plainroot_render_text_visual_window_fragment_v1 {
  uint32_t struct_size;
  uint32_t direction;
  uint32_t script_tag;
  uint32_t reserved;
  uint64_t run_document_byte_start;
  uint64_t run_document_byte_end;
  uint64_t document_byte_start;
  uint64_t document_byte_end;
  size_t visual_order;
  const plainroot_render_text_layout *layout;
} plainroot_render_text_visual_window_fragment_v1;

typedef struct plainroot_render_text_visual_window_caret_v1 {
  uint32_t struct_size;
  uint32_t affinity;
  uint64_t document_byte_offset;
  float x;
} plainroot_render_text_visual_window_caret_v1;

/** One source run in a paragraph. Runs are shaped independently, so callers
 * can apply styles and links to run boundaries without leaking those concepts
 * into the renderer. The paragraph layout places their shaped fragments on
 * shared lines and provides source byte ranges for selection and hit-testing. */
typedef struct plainroot_render_text_run_v1 {
  uint32_t struct_size;
  const char *utf8;
  uint32_t utf8_length;
} plainroot_render_text_run_v1;

/** Overrides apply only to this run. A null context and zero weight inherit
 * the paragraph defaults. The override context is borrowed during creation. */
typedef struct plainroot_render_text_run_v2 {
  uint32_t struct_size;
  plainroot_render_text_run_v1 base;
  const plainroot_render_text_context *context;
  float font_weight;
} plainroot_render_text_run_v2;

/** Two positive object dimensions lay out an unbreakable inline object.
 * Its bottom edge sits at the baseline. It scales down proportionally when
 * wider than the paragraph. The source range identifies the object for
 * selection. An object uses neutral bidi direction independent of its text. */
typedef struct plainroot_render_text_run_v3 {
  uint32_t struct_size;
  plainroot_render_text_run_v2 base;
  float object_width;
  float object_height;
} plainroot_render_text_run_v3;

/** Additional direction values for styled paragraph layout only. The first
 * strong character determines the base of each hard-break-delimited
 * paragraph. The selected default applies to paragraphs with no strong text. */
typedef enum plainroot_render_text_paragraph_default_direction_v1 {
  PLAINROOT_RENDER_TEXT_PARAGRAPH_DEFAULT_LTR = 3,
  PLAINROOT_RENDER_TEXT_PARAGRAPH_DEFAULT_RTL = 4,
} plainroot_render_text_paragraph_default_direction_v1;

typedef struct plainroot_render_text_paragraph_options_v1 {
  uint32_t struct_size;
  float max_width; /**< Zero disables wrapping. */
  float font_size;
  float line_spacing; /**< Additional logical units between lines. */
  uint32_t direction;
  uint32_t script_tag;
  const char *language;
} plainroot_render_text_paragraph_options_v1;

/** V2 adds the same run typography controls as text layout V2. line_height is
 * the minimum baseline advance; line_spacing remains additive. */
typedef struct plainroot_render_text_paragraph_options_v2 {
  uint32_t struct_size;
  plainroot_render_text_paragraph_options_v1 base;
  float font_weight;
  float letter_spacing;
  float line_height;
} plainroot_render_text_paragraph_options_v2;

typedef struct plainroot_render_text_paragraph_line_v1 {
  uint32_t struct_size;
  float width;
  float height;
  float baseline;
} plainroot_render_text_paragraph_line_v1;

/** Fragment positions are relative to the paragraph's top-left. The layout is
 * borrowed from the paragraph and remains valid until it is destroyed. Source
 * offsets and lengths are UTF-8 byte ranges within the corresponding input
 * run. Whitespace omitted at a soft-wrap boundary has no fragment. */
typedef struct plainroot_render_text_paragraph_fragment_v1 {
  uint32_t struct_size;
  size_t run_index;
  size_t source_offset;
  size_t source_length;
  size_t line_index;
  float x;
  float baseline;
  plainroot_render_text_layout *layout;
} plainroot_render_text_paragraph_fragment_v1;

/** Inline objects have positive dimensions and a null base.layout. */
typedef struct plainroot_render_text_paragraph_fragment_v2 {
  uint32_t struct_size;
  plainroot_render_text_paragraph_fragment_v1 base;
  float object_width;
  float object_height;
} plainroot_render_text_paragraph_fragment_v2;

typedef struct plainroot_render_text_paragraph_metrics_v1 {
  uint32_t struct_size;
  float width;
  float height;
  size_t line_count;
  size_t fragment_count;
} plainroot_render_text_paragraph_metrics_v1;

/** Exact copied source for backend rasterization. font_id is a process-local,
 * nonzero identity shared by layouts made with the same context. It is not a
 * persistent identifier. The borrowed bytes live as long as this layout. */
typedef struct plainroot_render_text_font_v1 {
  uint32_t struct_size;
  uint64_t font_id;
  const void *data;
  size_t data_size;
  uint32_t face_index;
} plainroot_render_text_font_v1;

/** V2 font information includes the context's copied variation coordinates.
 * The variation pointer is borrowed for as long as the layout is alive. */
typedef struct plainroot_render_text_font_v2 {
  uint32_t struct_size;
  uint64_t font_id;
  const void *data;
  size_t data_size;
  uint32_t face_index;
  const plainroot_render_text_variation_v1 *variations;
  size_t variation_count;
} plainroot_render_text_font_v2;

/** Creation returns NULL on invalid input, unsupported font or allocation
 * failure. Queries return 1 on success and 0 on invalid arguments. Initialize
 * query structs with struct_size = sizeof(struct). No exceptions cross C ABI.
 * Contexts and layouts are immutable and may be read/used concurrently;
 * destruction must not race any call using that same handle. A layout retains
 * its font and text independently of the context and all caller buffers. */
PLAINROOT_RENDER_API plainroot_render_text_context *
plainroot_render_text_context_create_v1(
    const plainroot_render_text_context_options_v1 *options);
PLAINROOT_RENDER_API plainroot_render_text_context *
plainroot_render_text_context_create_v2(
    const plainroot_render_text_context_options_v2 *options);
PLAINROOT_RENDER_API plainroot_render_text_context *
plainroot_render_text_context_create_v3(
    const plainroot_render_text_context_options_v3 *options);
PLAINROOT_RENDER_API void plainroot_render_text_context_destroy(
    plainroot_render_text_context *context);
PLAINROOT_RENDER_API plainroot_render_text_layout *
plainroot_render_text_layout_create_v1(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v1 *options);
PLAINROOT_RENDER_API plainroot_render_text_layout *
plainroot_render_text_layout_create_v2(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v2 *options);
PLAINROOT_RENDER_API plainroot_render_text_layout *
plainroot_render_text_layout_create_v3(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v3 *options);
PLAINROOT_RENDER_API plainroot_render_text_layout *
plainroot_render_text_layout_create_v4(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v4 *options);
PLAINROOT_RENDER_API plainroot_render_text_layout *
plainroot_render_text_layout_create_v5(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v5 *options);
PLAINROOT_RENDER_API plainroot_render_text_layout *
plainroot_render_text_layout_create_v6(
    const plainroot_render_text_context *context,
    const plainroot_render_text_layout_options_v6 *options);
PLAINROOT_RENDER_API plainroot_render_text_layout*
plainroot_render_text_layout_create_v7(
    const plainroot_render_text_context* context,
    const plainroot_render_text_layout_options_v7* options);
PLAINROOT_RENDER_API plainroot_render_text_layout*
plainroot_render_text_layout_create_v8(
    const plainroot_render_text_context* context,
    const plainroot_render_text_layout_options_v8* options);
/** Create an independently retained view for drawing consecutive glyphs in
 * their original positions. The view shares source text, metrics, caret stops,
 * and fonts. Only glyph enumeration is restricted. Indices are relative to
 * the supplied layout, including when it is already a view. Returns NULL
 * for an empty or out-of-bounds range, or on allocation failure. */
PLAINROOT_RENDER_API plainroot_render_text_layout *
plainroot_render_text_layout_create_glyph_view_v1(
    const plainroot_render_text_layout *layout,
    size_t first_glyph, size_t glyph_count);
/** Retain returns the same immutable layout; release one reference with destroy.
 * This enables command lists and submitted frames to own layout references. */
PLAINROOT_RENDER_API plainroot_render_text_layout *plainroot_render_text_layout_retain(
    const plainroot_render_text_layout *layout);
PLAINROOT_RENDER_API void plainroot_render_text_layout_destroy(
    plainroot_render_text_layout *layout);
PLAINROOT_RENDER_API int plainroot_render_text_layout_metrics_v1(
    const plainroot_render_text_layout *layout,
    plainroot_render_text_metrics_v1 *metrics);
PLAINROOT_RENDER_API size_t plainroot_render_text_layout_glyph_count(
    const plainroot_render_text_layout *layout);
PLAINROOT_RENDER_API int plainroot_render_text_layout_glyph_v1(
    const plainroot_render_text_layout *layout, size_t index,
    plainroot_render_text_glyph_v1 *glyph);
/** Returns the copied font used for this glyph. The returned bytes and
 * variations are borrowed from the immutable layout. */
PLAINROOT_RENDER_API int plainroot_render_text_layout_glyph_font_v2(
    const plainroot_render_text_layout *layout, size_t index,
    plainroot_render_text_font_v2 *font);
PLAINROOT_RENDER_API int plainroot_render_text_layout_font_v1(
    const plainroot_render_text_layout *layout,
    plainroot_render_text_font_v1 *font);
PLAINROOT_RENDER_API int plainroot_render_text_layout_font_v2(
    const plainroot_render_text_layout *layout,
    plainroot_render_text_font_v2 *font);
/** Returns borrowed text (also NUL terminated), optionally setting byte length. */
PLAINROOT_RENDER_API const char *plainroot_render_text_layout_utf8(
    const plainroot_render_text_layout *layout, uint32_t *length);
/** Caret stops are ordered visually from left to right. Ligature-internal
 * positions use OpenType caret data when available and proportional positions
 * otherwise. Hit-testing chooses the nearest stop; exact ties choose the first
 * stop in visual order. */
PLAINROOT_RENDER_API size_t
plainroot_render_text_layout_caret_stop_count_v1(
    const plainroot_render_text_layout *layout);
PLAINROOT_RENDER_API int plainroot_render_text_layout_caret_stop_v1(
    const plainroot_render_text_layout *layout, size_t index,
    plainroot_render_text_caret_stop_v1 *stop);
PLAINROOT_RENDER_API int plainroot_render_text_layout_hit_test_v1(
    const plainroot_render_text_layout *layout, float x,
    plainroot_render_text_caret_stop_v1 *stop);

/** The result owns its fragments and caret map. Fragment layouts are borrowed
 * until the visual-window result is destroyed. Invalid request data still
 * returns a result with an explicit status; NULL indicates allocation failure. */
PLAINROOT_RENDER_API plainroot_render_text_visual_window_v1 *
plainroot_render_text_visual_window_create_v1(
    const plainroot_render_text_context *context,
    const plainroot_render_text_visual_window_options_v1 *options);
PLAINROOT_RENDER_API void plainroot_render_text_visual_window_destroy_v1(
    plainroot_render_text_visual_window_v1 *window);
PLAINROOT_RENDER_API int plainroot_render_text_visual_window_get_metrics_v1(
    const plainroot_render_text_visual_window_v1 *window,
    plainroot_render_text_visual_window_metrics_v1 *metrics);
PLAINROOT_RENDER_API int plainroot_render_text_visual_window_get_fragment_v1(
    const plainroot_render_text_visual_window_v1 *window, size_t index,
    plainroot_render_text_visual_window_fragment_v1 *fragment);
PLAINROOT_RENDER_API int plainroot_render_text_visual_window_get_caret_v1(
    const plainroot_render_text_visual_window_v1 *window, size_t index,
    plainroot_render_text_visual_window_caret_v1 *caret);

PLAINROOT_RENDER_API plainroot_render_text_visual_paragraph_v1 *
plainroot_render_text_visual_paragraph_create_v1(
    const plainroot_render_text_context *context,
    const plainroot_render_text_visual_paragraph_options_v1 *options);
PLAINROOT_RENDER_API plainroot_render_text_visual_paragraph_v1 *
plainroot_render_text_visual_paragraph_create_v2(
    const plainroot_render_text_context *context,
    const plainroot_render_text_visual_paragraph_options_v2 *options);
/** V3 adds cooperative cancellation for callers running analysis on a worker.
 * A cancelled call returns a paragraph handle whose metrics status is
 * PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_CANCELLED. */
PLAINROOT_RENDER_API plainroot_render_text_visual_paragraph_v1 *
plainroot_render_text_visual_paragraph_create_v3(
    const plainroot_render_text_context *context,
    const plainroot_render_text_visual_paragraph_options_v2 *options,
    plainroot_render_text_cancel_requested_fn_v1 cancel_requested,
    void *cancel_user_data);
PLAINROOT_RENDER_API void plainroot_render_text_visual_paragraph_destroy_v1(
    plainroot_render_text_visual_paragraph_v1 *paragraph);
PLAINROOT_RENDER_API int
plainroot_render_text_visual_paragraph_get_metrics_v1(
    const plainroot_render_text_visual_paragraph_v1 *paragraph,
    plainroot_render_text_visual_paragraph_metrics_v1 *metrics);
PLAINROOT_RENDER_API plainroot_render_text_visual_window_v1 *
plainroot_render_text_visual_paragraph_create_window_v1(
    const plainroot_render_text_visual_paragraph_v1 *paragraph,
    const plainroot_render_text_visual_paragraph_window_options_v1 *options);
PLAINROOT_RENDER_API plainroot_render_text_layout *
plainroot_render_text_visual_paragraph_create_range_layout_v1(
    const plainroot_render_text_visual_paragraph_v1 *paragraph,
    const plainroot_render_text_visual_paragraph_range_layout_options_v1 *options);
PLAINROOT_RENDER_API plainroot_render_text_layout *
plainroot_render_text_visual_paragraph_create_range_layout_v2(
    const plainroot_render_text_visual_paragraph_v1 *paragraph,
    const plainroot_render_text_visual_paragraph_range_layout_options_v2 *options);

/** Paragraphs wrap shaped runs together at Unicode whitespace boundaries and
 * explicit line feeds, then resolve visual fragment order with the Unicode
 * Bidirectional Algorithm. Long words remain intact and may exceed max_width.
 * Each fragment owns a normal immutable text layout. No HarfBuzz or renderer
 * types cross this interface. */
PLAINROOT_RENDER_API plainroot_render_text_paragraph_layout *
plainroot_render_text_paragraph_layout_create_v1(
    const plainroot_render_text_context *context,
    const plainroot_render_text_paragraph_options_v1 *options,
    const plainroot_render_text_run_v1 *runs, size_t run_count);
PLAINROOT_RENDER_API plainroot_render_text_paragraph_layout *
plainroot_render_text_paragraph_layout_create_v2(
    const plainroot_render_text_context *context,
    const plainroot_render_text_paragraph_options_v2 *options,
    const plainroot_render_text_run_v1 *runs, size_t run_count);
PLAINROOT_RENDER_API plainroot_render_text_paragraph_layout *
plainroot_render_text_paragraph_layout_create_v3(
    const plainroot_render_text_context *context,
    const plainroot_render_text_paragraph_options_v2 *options,
    const plainroot_render_text_run_v2 *runs, size_t run_count);
PLAINROOT_RENDER_API plainroot_render_text_paragraph_layout *
plainroot_render_text_paragraph_layout_create_v4(
    const plainroot_render_text_context *context,
    const plainroot_render_text_paragraph_options_v2 *options,
    const plainroot_render_text_run_v3 *runs, size_t run_count);
PLAINROOT_RENDER_API void plainroot_render_text_paragraph_layout_destroy(
    plainroot_render_text_paragraph_layout *paragraph);
PLAINROOT_RENDER_API int plainroot_render_text_paragraph_layout_metrics_v1(
    const plainroot_render_text_paragraph_layout *paragraph,
    plainroot_render_text_paragraph_metrics_v1 *metrics);
PLAINROOT_RENDER_API int plainroot_render_text_paragraph_layout_line_v1(
    const plainroot_render_text_paragraph_layout *paragraph, size_t index,
    plainroot_render_text_paragraph_line_v1 *line);
/** Returns LTR or RTL for the paragraph containing this wrapped line, or
 * zero for an invalid index or layout. */
PLAINROOT_RENDER_API uint32_t plainroot_render_text_paragraph_layout_line_direction_v1(
    const plainroot_render_text_paragraph_layout *paragraph, size_t index);
PLAINROOT_RENDER_API int plainroot_render_text_paragraph_layout_fragment_v1(
    const plainroot_render_text_paragraph_layout *paragraph, size_t index,
    plainroot_render_text_paragraph_fragment_v1 *fragment);
PLAINROOT_RENDER_API int plainroot_render_text_paragraph_layout_fragment_v2(
    const plainroot_render_text_paragraph_layout *paragraph, size_t index,
    plainroot_render_text_paragraph_fragment_v2 *fragment);

#ifdef __cplusplus
}
#endif
#endif
