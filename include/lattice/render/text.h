#ifndef LATTICE_RENDER_TEXT_H
#define LATTICE_RENDER_TEXT_H

#include <lattice/render/render.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LATTICE_RENDER_TEXT_ABI_VERSION 1u
#define LATTICE_RENDER_TEXT_TAG(a, b, c, d) \
  (((uint32_t)(uint8_t)(a) << 24) | ((uint32_t)(uint8_t)(b) << 16) | \
   ((uint32_t)(uint8_t)(c) << 8) | (uint32_t)(uint8_t)(d))

typedef struct lattice_render_text_context lattice_render_text_context;
typedef struct lattice_render_text_layout lattice_render_text_layout;
typedef struct lattice_render_text_paragraph_layout
    lattice_render_text_paragraph_layout;

typedef enum lattice_render_text_direction_v1 {
  LATTICE_RENDER_TEXT_LTR = 1,
  LATTICE_RENDER_TEXT_RTL = 2,
} lattice_render_text_direction_v1;

/* An immutable single-font context. Font bytes are copied on creation.
 * face_index selects a face of an OpenType collection, not a variable-font
 * named instance. Version 1 uses the font's default variation coordinates. */
typedef struct lattice_render_text_context_options_v1 {
  uint32_t struct_size;
  const void *font_data;
  size_t font_data_size;
  uint32_t face_index;
} lattice_render_text_context_options_v1;

/* OpenType variation coordinate in user design units, such as 650 for `wght`.
 * Tags use the OpenType four-byte, most-significant-byte-first encoding. */
typedef struct lattice_render_text_variation_v1 {
  uint32_t axis_tag;
  float value;
} lattice_render_text_variation_v1;

/* Additive context options. Each axis may appear once; coordinates must be
 * finite and within the font axis range. Unspecified axes use font defaults. */
typedef struct lattice_render_text_context_options_v2 {
  uint32_t struct_size;
  const void *font_data;
  size_t font_data_size;
  uint32_t face_index;
  const lattice_render_text_variation_v1 *variations;
  size_t variation_count;
} lattice_render_text_context_options_v2;

/* One horizontal, single-font UTF-8 run. Direction changes within the run are
 * resolved with the Unicode Bidirectional Algorithm; the caller resolves
 * font fallback, line breaking, tabs, and wrapping. Invalid UTF-8, control
 * characters, and line separators are rejected. Empty runs are valid.
 * script_tag is an ISO 15924 tag packed most-significant byte first (e.g.
 * 'Latn' = 0x4c61746e), or zero to infer; language is a BCP 47 tag or NULL.
 * All distances use logical units; there is no output scale or pixel hinting.
 * font_size must be finite, greater than zero and at most 4096. */
typedef struct lattice_render_text_layout_options_v1 {
  uint32_t struct_size;
  const char *utf8;
  uint32_t utf8_length;
  float font_size;
  uint32_t direction;
  uint32_t script_tag;
  const char *language;
} lattice_render_text_layout_options_v1;

/* Positioned glyph origin relative to the run's baseline origin (0,0), with
 * +x right, +y down. Glyph x positions use the run's visual left edge as the
 * origin for both directions; glyph advances retain the shaper's direction.
 * Glyphs are in drawing order, not UTF-8 order. cluster is a UTF-8 byte offset
 * into the owned run; several glyphs may share a grapheme cluster. Clusters
 * are not caret positions. glyph_id 0 is the font's missing-glyph outline. */
typedef struct lattice_render_text_glyph_v1 {
  uint32_t struct_size;
  uint32_t glyph_id;
  uint32_t cluster;
  float x;
  float y;
  float advance_x;
  float advance_y;
} lattice_render_text_glyph_v1;

typedef struct lattice_render_text_metrics_v1 {
  uint32_t struct_size;
  float font_size;
  /* Physical run width; non-negative for both text directions. */
  float advance_x;
  float advance_y;
  float ascent;
  float descent;
  /* Font line advance is ascent + descent + line_gap. */
  float line_gap;
  /* Union of unhinted glyph ink bounds; zero for a run without ink. */
  float ink_x;
  float ink_y;
  float ink_width;
  float ink_height;
} lattice_render_text_metrics_v1;

/* One source run in a paragraph. Runs are shaped independently, so callers
 * can apply styles and links to run boundaries without leaking those concepts
 * into the renderer. The paragraph layout places their shaped fragments on
 * shared lines and provides source byte ranges for selection and hit-testing. */
typedef struct lattice_render_text_run_v1 {
  uint32_t struct_size;
  const char *utf8;
  uint32_t utf8_length;
} lattice_render_text_run_v1;

typedef struct lattice_render_text_paragraph_options_v1 {
  uint32_t struct_size;
  float max_width; /* Zero disables wrapping. */
  float font_size;
  float line_spacing; /* Additional logical units between lines. */
  uint32_t direction;
  uint32_t script_tag;
  const char *language;
} lattice_render_text_paragraph_options_v1;

typedef struct lattice_render_text_paragraph_line_v1 {
  uint32_t struct_size;
  float width;
  float height;
  float baseline;
} lattice_render_text_paragraph_line_v1;

/* Fragment positions are relative to the paragraph's top-left. The layout is
 * borrowed from the paragraph and remains valid until it is destroyed. Source
 * offsets and lengths are UTF-8 byte ranges within the corresponding input
 * run. Whitespace omitted at a soft-wrap boundary has no fragment. */
typedef struct lattice_render_text_paragraph_fragment_v1 {
  uint32_t struct_size;
  size_t run_index;
  size_t source_offset;
  size_t source_length;
  size_t line_index;
  float x;
  float baseline;
  lattice_render_text_layout *layout;
} lattice_render_text_paragraph_fragment_v1;

typedef struct lattice_render_text_paragraph_metrics_v1 {
  uint32_t struct_size;
  float width;
  float height;
  size_t line_count;
  size_t fragment_count;
} lattice_render_text_paragraph_metrics_v1;

/* Exact copied source for backend rasterization. font_id is a process-local,
 * nonzero identity shared by layouts made with the same context. It is not a
 * persistent identifier. The borrowed bytes live as long as this layout. */
typedef struct lattice_render_text_font_v1 {
  uint32_t struct_size;
  uint64_t font_id;
  const void *data;
  size_t data_size;
  uint32_t face_index;
} lattice_render_text_font_v1;

/* V2 font information includes the context's copied variation coordinates.
 * The variation pointer is borrowed for as long as the layout is alive. */
typedef struct lattice_render_text_font_v2 {
  uint32_t struct_size;
  uint64_t font_id;
  const void *data;
  size_t data_size;
  uint32_t face_index;
  const lattice_render_text_variation_v1 *variations;
  size_t variation_count;
} lattice_render_text_font_v2;

/* Creation returns NULL on invalid input, unsupported font or allocation
 * failure. Queries return 1 on success and 0 on invalid arguments. Initialize
 * query structs with struct_size = sizeof(struct). No exceptions cross C ABI.
 * Contexts and layouts are immutable and may be read/used concurrently;
 * destruction must not race any call using that same handle. A layout retains
 * its font and text independently of the context and all caller buffers. */
LATTICE_RENDER_API lattice_render_text_context *
lattice_render_text_context_create_v1(
    const lattice_render_text_context_options_v1 *options);
LATTICE_RENDER_API lattice_render_text_context *
lattice_render_text_context_create_v2(
    const lattice_render_text_context_options_v2 *options);
LATTICE_RENDER_API void lattice_render_text_context_destroy(
    lattice_render_text_context *context);
LATTICE_RENDER_API lattice_render_text_layout *
lattice_render_text_layout_create_v1(
    const lattice_render_text_context *context,
    const lattice_render_text_layout_options_v1 *options);
/* Retain returns the same immutable layout; release one reference with destroy.
 * This enables command lists and submitted frames to own layout references. */
LATTICE_RENDER_API lattice_render_text_layout *lattice_render_text_layout_retain(
    const lattice_render_text_layout *layout);
LATTICE_RENDER_API void lattice_render_text_layout_destroy(
    lattice_render_text_layout *layout);
LATTICE_RENDER_API int lattice_render_text_layout_metrics_v1(
    const lattice_render_text_layout *layout,
    lattice_render_text_metrics_v1 *metrics);
LATTICE_RENDER_API size_t lattice_render_text_layout_glyph_count(
    const lattice_render_text_layout *layout);
LATTICE_RENDER_API int lattice_render_text_layout_glyph_v1(
    const lattice_render_text_layout *layout, size_t index,
    lattice_render_text_glyph_v1 *glyph);
LATTICE_RENDER_API int lattice_render_text_layout_font_v1(
    const lattice_render_text_layout *layout,
    lattice_render_text_font_v1 *font);
LATTICE_RENDER_API int lattice_render_text_layout_font_v2(
    const lattice_render_text_layout *layout,
    lattice_render_text_font_v2 *font);
/* Returns borrowed text (also NUL terminated), optionally setting byte length. */
LATTICE_RENDER_API const char *lattice_render_text_layout_utf8(
    const lattice_render_text_layout *layout, uint32_t *length);

/* Paragraphs wrap shaped runs together at Unicode whitespace boundaries and
 * explicit line feeds, then resolve visual fragment order with the Unicode
 * Bidirectional Algorithm. Long words remain intact and may exceed max_width.
 * Each fragment owns a normal immutable text layout. No HarfBuzz or renderer
 * types cross this interface. */
LATTICE_RENDER_API lattice_render_text_paragraph_layout *
lattice_render_text_paragraph_layout_create_v1(
    const lattice_render_text_context *context,
    const lattice_render_text_paragraph_options_v1 *options,
    const lattice_render_text_run_v1 *runs, size_t run_count);
LATTICE_RENDER_API void lattice_render_text_paragraph_layout_destroy(
    lattice_render_text_paragraph_layout *paragraph);
LATTICE_RENDER_API int lattice_render_text_paragraph_layout_metrics_v1(
    const lattice_render_text_paragraph_layout *paragraph,
    lattice_render_text_paragraph_metrics_v1 *metrics);
LATTICE_RENDER_API int lattice_render_text_paragraph_layout_line_v1(
    const lattice_render_text_paragraph_layout *paragraph, size_t index,
    lattice_render_text_paragraph_line_v1 *line);
LATTICE_RENDER_API int lattice_render_text_paragraph_layout_fragment_v1(
    const lattice_render_text_paragraph_layout *paragraph, size_t index,
    lattice_render_text_paragraph_fragment_v1 *fragment);

#ifdef __cplusplus
}
#endif
#endif
