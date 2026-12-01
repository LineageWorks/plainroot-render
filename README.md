# plainroot-render

`plainroot-render` is the platform independent render command library for the
PlainrootDE project family. It provides an installed, versioned C API for
building validated command lists that graphics backends can consume. It has no
Vulkan, Wayland, window-system, or audio dependency.

The first API version supports clear-color, rectangle, text, and spectrum-bar
commands. Command lists own copies of emitted text and spectrum data. Data
returned by `plainroot_render_command_list_get()` stays valid until the list is
changed or destroyed.

Commands also carry a generic numeric `target_id` and an uninterpreted
`user_tag`. The library stores these values without assigning window-system or
graphics-backend meaning to them; it does not own or dereference `user_tag`.
The C++ header provides a small RAII
`plainroot::render::CommandList` wrapper over the same C ABI.

## Build and install

```sh
meson setup builddir --prefix=/usr/local
meson compile -C builddir
meson install -C builddir
```

Installation provides `libplainroot-render.so`, the public headers under
`include/plainroot/render/` (`render.h`, `commands.hpp`, `text.h`, and the
opt-in `text_bidi_source_prototype.h`), and the `plainroot-render` pkg-config
module. Consumers can find the dependency with Meson:

```meson
render_dep = dependency('plainroot-render', version: '>= 0.6.0')
```

## API lifecycle

Initialize a command with `struct_size = sizeof(command)` and a command type
from `plainroot_render_command_type_v1`. Then create a list, emit commands, read
them by index, and destroy the list. `emit()` copies string and spectrum data;
the input buffers only need to remain valid for the duration of the call.

The exported ABI is identified by `PLAINROOT_RENDER_ABI_VERSION`. Public
functions and command structures use the `_v1` suffix where their layout is
part of the ABI. The library uses a shared object ABI version and explicit
symbol visibility.

## Source-backed bidi analysis prototype

`text_bidi_source_prototype.h` provides a C callback contract for indexing an
immutable paragraph through bounded reads and resolving bounded byte windows
without retaining a copy of the paragraph. The caller supplies a source
identity and revision, can cancel through the read callback, and receives
resolved levels, Plainroot-defined bidi classes, scan/read counts, and retained
index/window capacity. Index creation is synchronous and should run on a
worker for large paragraphs. The callback data must outlive the analysis
handle.

This is an opt-in prototype, not the stable renderer text-layout contract. It
currently rejects bidi isolates and paragraphs with changed embedding levels;
paired-bracket resolution reports when its bounded metadata was incomplete.
Each resolved window now exposes directional runs in visual order for that
window, including the applicable L1 whitespace resets and L2 run reordering.
This does not shape text or provide visual positions across separate windows,
and the API is not yet connected to `plainroot-ui` or the editor's
oversized-line viewport. Do not remove the editor's 64 MiB production limit on
the basis of this API.

The additive `plainroot_render_command_v2` list supports image draws using a
renderer-owned `plainroot_render_image_id` and normalized source UVs, plus text
draws using immutable `plainroot_render_text_layout` objects from
`<plainroot/render/text.h>`. Extended lists retain text layouts and copy any
string or spectrum payloads. A v2 layout command places the run's visual left
edge at `base.x` and its baseline at `base.y` for both LTR and RTL text. The
owning graphics API defines the coordinate units and scale applied to a
submitted frame.

The additive v2 command list defines isolated `PUSH_LAYER`/`POP_LAYER` scopes
for subtree presentation. A push carries logical x/y translation, group opacity
in `base.color[3]`, and an optional fixed clip rectangle. Descendant coordinates
and clips receive accumulated translations; nested opacity is applied once
when each group is composited with source-over blending. Layer scopes must be
balanced, remain on one target, cannot contain `CLEAR_COLOR`, and may nest to
16 levels. Call `plainroot_render_command_list_v2_validate()` before submitting
a complete list. The Vulkan backend executes these scopes with bounded
intermediate surfaces.

The v2 list also supports solid convex polygon fills. Set the command type to
`PLAINROOT_RENDER_COMMAND_CONVEX_POLYGON`, provide the polygon bounds in
`base.x/y/width/height`, the vertex count in `base.bar_count`, and absolute
logical vertex coordinates as `[x, y]` pairs in `base.spectrum`. Use 3 to 64
vertices in clockwise or counterclockwise order. The command validator checks
that the points lie within the bounds and form a non-degenerate convex polygon;
the command list copies the vertex data.

The v2 list supports stroked circular arcs with
`PLAINROOT_RENDER_COMMAND_ARC`. Set square circle bounds in `base.x/y/width/height`,
the stroke width in `base.corner_radius`, the start turn in `uv[0]`, and the
clockwise sweep in turns in `uv[1]`. Turns start at the rightmost point; `0.75`
starts at the top. A sweep of zero draws no arc, and one draws a full ring.

Arcs can also have a radial wave: set `base.bar_gap` to its target wavelength,
`uv[2]` to its amplitude, and `uv[3]` to its phase in turns. The renderer uses
a whole number of cycles around the ring so the wave closes cleanly. A zero
wavelength keeps the arc smooth. `PLAINROOT_RENDER_COMMAND_WAVY_LINE` draws a
horizontal wave inside its bounds. Set its stroke width in
`base.corner_radius`, its wavelength in `base.bar_gap`, the amplitude and phase
in `uv[0]` and `uv[1]`, and the visible segment's start and length fractions in
`uv[2]` and `uv[3]`.

The v1 command list remains frozen and does not accept image or layout command
types. Consumers should pair v2 commands with a renderer that advertises and
implements those command types; image IDs are scoped to the creating renderer.

## Current limits and UI direction

Command lists are not internally synchronized; callers must serialize mutation
and reading. This is a scene-command foundation, not a complete display-list
or UI toolkit. It defines generic image handles, shaped text layouts, and
commands; the graphics backend defines resource ownership and frame submission
while preserving these neutral command types. `plainroot-ui` builds reusable
widgets on these commands, and `plainroot-toolkit` coordinates application,
window, input, and rendering lifecycles for interactive consumers. Keep
window-system and GPU resource handles out of this library so other backends
and headless consumers can use it.

## Reusable text layouts

`<plainroot/render/text.h>` provides an additive text ABI using HarfBuzz
(required version 2.8.2 or later). Create an immutable context from OpenType
font bytes and a collection face index, then create immutable layouts from
UTF-8, a logical font size, explicit LTR/RTL direction, and optional script and
language. The v2 context API also accepts OpenType variation-axis coordinates
in design units, such as `wght=650` or `opsz=14`; each axis can be specified
once, and values must be within the font's supported range. Unspecified axes
use their font defaults. Version 1 contexts continue to use default axes.

A layout owns its text and retains the copied font independently of the
original buffers and context. Layout references can be retained by command
lists and submitted frames. The v2 font query exposes the same copied variation
coordinates to render backends so glyph rasterization matches shaping.

Use `plainroot_render_text_layout_create_glyph_view_v1` to paint consecutive
glyphs with a separate color while preserving their shaped positions. A view
retains the layout and shares its text, font data, metrics, and caret map.
Glyph indices in nested views are relative to the parent view.

The layout exposes positioned glyph IDs, UTF-8 byte clusters, advance and font
metrics, and a union of ink bounds. Its font query exposes the exact font bytes
and face index, with a process-local identity for raster caches. Renderers draw
those glyph IDs without reshaping. Glyph origins use a baseline at `(0, 0)`,
with positive x to the right and positive y down. Shaping uses unhinted font
units scaled to logical units, so output scale does not change layout metrics;
renderers apply output scale when rasterizing. Rasterized ink may differ from
these unhinted bounds because of pixel rounding and hinting. Line advance is
`ascent + descent + line_gap`; ink bounds remain separate from advance bounds.

Version 1 contexts contain one font; V2 adds variable-axis coordinates. V3
contexts accept an ordered set of font faces. Layout selects the first face
with nominal glyph coverage for each complete bidi/script run. When coverage
is split across faces, layout chooses the first covering face for each Unicode
extended grapheme cluster. Adjacent clusters assigned the same face shape
together, preserving contextual shaping within that span. A cluster that no
face covers stays on the primary face and may show a missing glyph. Font
discovery stays with consumers such as `plainroot-toolkit`. Per-run OpenType
shaping-feature overrides are not exposed. Invalid UTF-8, control characters,
and line separators are rejected. Empty runs are supported. The paragraph API
owns line breaking, wrapping, and visual fragment ordering. `plainroot-ui`
owns widget alignment and caret navigation. Paragraph layout resolves bidi
levels before wrapping and applies visual ordering to each resulting line.
Fragment boundaries can split a word when its characters resolve to different
bidi levels. Byte clusters describe shaping associations. Use the caret APIs
for hit testing. Immutable contexts and layouts can be used from multiple
threads. Synchronize destruction with access to the same reference.

Text layout V2 adds per-run weight, letter spacing, and line-height options
without changing the V1 layout contract. Weight uses a font's `wght` variation
axis when present and leaves static faces unchanged. Letter spacing is applied
between shaped grapheme clusters. A requested line height sets the line gap
when it exceeds ascent plus descent. Paragraph layout V2 carries the same
typography options through wrapping; V1 callers retain their prior defaults.

## License

Copyright © 2026 Alexei Nasra. This project is licensed under the GNU Lesser General Public License, version 3 or any later version. See [LICENSE](LICENSE) and [COPYING](COPYING).
