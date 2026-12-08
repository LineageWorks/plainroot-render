/**
 * @file
 * @brief Geometry, color, resources, and draw command records shared by render producers and backends.
 *
 * Command records describe drawing for a backend. A producer supplies
 * coordinates, painter order, and resource references according to the
 * command version. Resource realization and presentation belong to the
 * backend.
 */

#ifndef PLAINROOT_RENDER_RENDER_H
#define PLAINROOT_RENDER_RENDER_H

#include <stddef.h>
#include <stdint.h>

#if defined _WIN32 || defined __CYGWIN__
#  ifdef PLAINROOT_RENDER_BUILD
#    define PLAINROOT_RENDER_API __declspec(dllexport)
#  else
#    define PLAINROOT_RENDER_API __declspec(dllimport)
#  endif
#elif defined __GNUC__
#  define PLAINROOT_RENDER_API __attribute__((visibility("default")))
#else
#  define PLAINROOT_RENDER_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define PLAINROOT_RENDER_ABI_VERSION 1u

typedef struct plainroot_render_command_list plainroot_render_command_list;
typedef struct plainroot_render_command_list_v2 plainroot_render_command_list_v2;
typedef struct plainroot_render_text_layout plainroot_render_text_layout;
typedef uint64_t plainroot_render_image_id;

typedef enum plainroot_render_command_type_v1 {
  PLAINROOT_RENDER_COMMAND_CLEAR_COLOR = 1,
  PLAINROOT_RENDER_COMMAND_RECTANGLE = 2,
  PLAINROOT_RENDER_COMMAND_TEXT = 3,
  PLAINROOT_RENDER_COMMAND_SPECTRUM_BARS = 4,
  PLAINROOT_RENDER_COMMAND_ELLIPSE = 7,
} plainroot_render_command_type_v1;

typedef enum plainroot_render_command_type_v2 {
  PLAINROOT_RENDER_COMMAND_IMAGE = 5,
  PLAINROOT_RENDER_COMMAND_TEXT_LAYOUT = 6,
  PLAINROOT_RENDER_COMMAND_GRADIENT_RECTANGLE = 8,
  PLAINROOT_RENDER_COMMAND_GRADIENT_ELLIPSE = 9,
  PLAINROOT_RENDER_COMMAND_CONVEX_POLYGON = 10,
  PLAINROOT_RENDER_COMMAND_ARC = 11,
  PLAINROOT_RENDER_COMMAND_WAVY_LINE = 12,
  PLAINROOT_RENDER_COMMAND_POLYLINE = 13,
  PLAINROOT_RENDER_COMMAND_PUSH_LAYER = 14,
  PLAINROOT_RENDER_COMMAND_POP_LAYER = 15,
  PLAINROOT_RENDER_COMMAND_PATH_FILL = 16,
  PLAINROOT_RENDER_COMMAND_PATH_STROKE = 17,
  PLAINROOT_RENDER_COMMAND_PUSH_TRANSFORM = 18,
  PLAINROOT_RENDER_COMMAND_POP_TRANSFORM = 19,
} plainroot_render_command_type_v2;

#define PLAINROOT_RENDER_MAX_SCOPE_DEPTH_V2 16u
#define PLAINROOT_RENDER_MAX_TRANSFORM_COMPONENT_V2 1024.0F
#define PLAINROOT_RENDER_MAX_TRANSFORM_TRANSLATION_V2 1000000.0F
#define PLAINROOT_RENDER_MAX_COMPOSED_TRANSFORM_COMPONENT_V2 65536.0F
#define PLAINROOT_RENDER_MAX_COMPOSED_TRANSFORM_TRANSLATION_V2 10000000.0F

typedef enum plainroot_render_path_verb_v2 {
  PLAINROOT_RENDER_PATH_MOVE_TO = 1,
  PLAINROOT_RENDER_PATH_LINE_TO = 2,
  PLAINROOT_RENDER_PATH_QUADRATIC_TO = 3,
  PLAINROOT_RENDER_PATH_CUBIC_TO = 4,
  PLAINROOT_RENDER_PATH_CLOSE = 5,
} plainroot_render_path_verb_v2;

typedef enum plainroot_render_path_fill_rule_v2 {
  PLAINROOT_RENDER_PATH_FILL_NONZERO = 1,
  PLAINROOT_RENDER_PATH_FILL_EVEN_ODD = 2,
} plainroot_render_path_fill_rule_v2;

typedef enum plainroot_render_path_join_v2 {
  PLAINROOT_RENDER_PATH_JOIN_MITER = 1,
  PLAINROOT_RENDER_PATH_JOIN_BEVEL = 2,
  PLAINROOT_RENDER_PATH_JOIN_ROUND = 3,
} plainroot_render_path_join_v2;

typedef enum plainroot_render_path_cap_v2 {
  PLAINROOT_RENDER_PATH_CAP_BUTT = 1,
  PLAINROOT_RENDER_PATH_CAP_SQUARE = 2,
  PLAINROOT_RENDER_PATH_CAP_ROUND = 3,
} plainroot_render_path_cap_v2;

#define PLAINROOT_RENDER_MAX_PATH_SEGMENTS_V2 128u

/** Input strings and spectrum arrays are copied by emit(). */
typedef struct plainroot_render_command_v1 {
  uint32_t struct_size;
  uint32_t type;
  /** Generic routing metadata; the library stores these without interpreting them. */
  uint64_t target_id;
  void *user_tag;
  float color[4];
  float x;
  float y;
  float width;
  float height;
  const char *text;
  float font_size;
  uint32_t has_clip;
  float clip_x;
  float clip_y;
  float clip_width;
  float clip_height;
  uint32_t bar_count;
  uint32_t bar_channel;
  float bar_gap;
  float corner_radius;
  const double *spectrum;
  uint32_t spectrum_count;
} plainroot_render_command_v1;

/** Additive extension. `base` retains the v1 geometry, color, clip, and target
 * fields. IMAGE uses image_id and normalized UVs. TEXT_LAYOUT uses the
 * immutable backend-neutral layout with its visual left edge at base.x and
 * its baseline at base.y.
 * Coordinates are top-left-origin logical units and +Y points down.
 * GRADIENT_RECTANGLE and GRADIENT_ELLIPSE use uv as two normalized gradient
 * points, bar_channel as gradient kind (1 linear, 2 radial), bar_count as
 * stop count (2..4), and spectrum as packed double tuples
 * [offset, red, green, blue, alpha]. CONVEX_POLYGON uses base.x/y/width/height
 * as bounds and spectrum as absolute logical point pairs [x, y], with
 * bar_count points (3..64). Points must describe a non-degenerate convex
 * polygon in clockwise or counterclockwise order. ARC uses base.x/y/width/height
 * as square circle bounds, base.corner_radius as stroke width, uv[0] as the
 * start turn, and uv[1] as the clockwise sweep in turns. Turns begin at the
 * rightmost point; 0.75 starts at the top. The sweep is in [0, 1]. An optional
 * radial wave uses base.bar_gap as a target wavelength, uv[2] as amplitude,
 * and uv[3] as phase in turns; the renderer chooses a whole number of cycles
 * around the ring, and a zero wavelength keeps the arc smooth. WAVY_LINE uses
 * base.x/y/width/height as bounds, base.corner_radius as stroke width,
 * base.bar_gap as wavelength, uv[0] as amplitude, uv[1] as phase in turns,
 * uv[2] as the start fraction, and uv[3] as the drawn length fraction. The
 * POLYLINE command uses base.x/y/width/height as bounds, base.corner_radius
 * as stroke width, bar_count as point count (2..4096), and spectrum as packed
 * point tuples [x, y, red, green, blue, alpha] in logical coordinates. The
 * renderer interpolates vertex colors along the stroke. PUSH_LAYER begins an
 * isolated compositing group: base.x/y translate its descendants, color[3]
 * is group opacity, and an optional base clip remains fixed while descendants
 * move. POP_LAYER ends the most recently opened group. Descendant geometry and
 * clips receive accumulated translations; nested group opacity is composited
 * once per group, preserving overlap. Groups are target-local, must be
 * balanced, and are limited to 16 levels. CLEAR_COLOR is not valid inside a
 * group. PATH_FILL and PATH_STROKE use base.x/y as the path origin and
 * base.width/height as local coordinate bounds. Their spectrum contains
 * `bar_count` seven-double records [verb, x1, y1, x2, y2, x3, y3]. MOVE_TO
 * and LINE_TO use x1/y1; QUADRATIC_TO uses control x1/y1 and endpoint x2/y2;
 * CUBIC_TO uses controls x1/y1 and x2/y2 and endpoint x3/y3; CLOSE has no
 * coordinates. Unused coordinates are zero. Fill closes open contours
 * implicitly. Fill commands select NONZERO or EVEN_ODD in base.bar_channel.
 * Stroke commands use base.corner_radius for width, base.bar_channel for the
 * MITER/BEVEL/ROUND join, base.bar_gap for the BUTT/SQUARE/ROUND cap, and
 * uv[0] for the miter limit in stroke widths; uv[1..3] are zero. Both
 * commands support multiple contours, holes, and self-intersections. All
 * coordinates, including control points, are within the local bounds. Each
 * path is limited to 128 segments. PUSH_TRANSFORM starts a bounded affine
 * scope. Its matrix is stored in uv=[a,b,c,d] and base.x/y=[tx,ty], and maps
 * x'=a*x+c*y+tx, y'=b*x+d*y+ty. Coordinates use +Y down, so positive rotation
 * is visually clockwise. Matrices compose parent*local and affect drawable
 * geometry; command and layer clips remain target-local. Layer translations
 * retain their existing target-space behavior. PUSH_LAYER/POP_LAYER and
 * PUSH_TRANSFORM/POP_TRANSFORM share one balanced nesting limit of 16; a pop
 * must match the most recently opened scope. CLEAR_COLOR is not valid inside
 * either scope. Local matrix components are bounded to 1024 and translations
 * to 1,000,000; composed components are bounded to 65,536 and translations
 * to 10,000,000. The emit function copies spectrum data for all extended
 * commands that use it. */
typedef struct plainroot_render_command_v2 {
  uint32_t struct_size;
  plainroot_render_command_v1 base;
  plainroot_render_image_id image_id;
  float uv[4];
  plainroot_render_text_layout *layout;
} plainroot_render_command_v2;

/** Shared validation maxima. Renderer/device-specific limits remain exposed by
 * the selected graphics backend, if it provides a capability query. */
typedef struct plainroot_render_limits_v1 {
  uint32_t struct_size;
  uint32_t max_text_bytes;
  uint32_t max_gradient_stops;
  uint32_t max_convex_polygon_points;
  uint32_t max_polyline_points;
  uint32_t max_spectrum_bars;
  uint32_t max_spectrum_values;
  float max_font_size;
} plainroot_render_limits_v1;

PLAINROOT_RENDER_API uint32_t plainroot_render_abi_version(void);
PLAINROOT_RENDER_API int plainroot_render_command_validate_v1(
    const plainroot_render_command_v1 *command);
PLAINROOT_RENDER_API plainroot_render_command_list *
plainroot_render_command_list_create(void);
PLAINROOT_RENDER_API void plainroot_render_command_list_destroy(
    plainroot_render_command_list *list);
PLAINROOT_RENDER_API void plainroot_render_command_list_clear(
    plainroot_render_command_list *list);
PLAINROOT_RENDER_API size_t plainroot_render_command_list_count(
    const plainroot_render_command_list *list);
PLAINROOT_RENDER_API int plainroot_render_command_list_emit(
    plainroot_render_command_list *list,
    const plainroot_render_command_v1 *command);
/** Returned string and spectrum pointers are borrowed until list mutation. */
PLAINROOT_RENDER_API int plainroot_render_command_list_get(
    const plainroot_render_command_list *list, size_t index,
    plainroot_render_command_v1 *command);
PLAINROOT_RENDER_API plainroot_render_command_list_v2 *
plainroot_render_command_list_v2_create(void);
PLAINROOT_RENDER_API void plainroot_render_command_list_v2_destroy(
    plainroot_render_command_list_v2 *list);
PLAINROOT_RENDER_API void plainroot_render_command_list_v2_clear(
    plainroot_render_command_list_v2 *list);
PLAINROOT_RENDER_API size_t plainroot_render_command_list_v2_count(
    const plainroot_render_command_list_v2 *list);
/** Verifies balanced layer scopes and their nesting limit for a complete list. */
PLAINROOT_RENDER_API int plainroot_render_command_list_v2_validate(
    const plainroot_render_command_list_v2 *list);
PLAINROOT_RENDER_API int plainroot_render_command_v2_validate(
    const plainroot_render_command_v2 *command);
PLAINROOT_RENDER_API int plainroot_render_command_v1_equal(
    const plainroot_render_command_v1 *left,
    const plainroot_render_command_v1 *right);
PLAINROOT_RENDER_API int plainroot_render_command_v2_equal(
    const plainroot_render_command_v2 *left,
    const plainroot_render_command_v2 *right);
PLAINROOT_RENDER_API int plainroot_render_limits_v1_get(
    plainroot_render_limits_v1 *limits);
PLAINROOT_RENDER_API int plainroot_render_command_list_v2_emit(
    plainroot_render_command_list_v2 *list,
    const plainroot_render_command_v2 *command);
/** Returned payload pointers and layout handles are borrowed until mutation. */
PLAINROOT_RENDER_API int plainroot_render_command_list_v2_get(
    const plainroot_render_command_list_v2 *list, size_t index,
    plainroot_render_command_v2 *command);

#ifdef __cplusplus
}

#include <utility>

namespace plainroot::render {

using Command = ::plainroot_render_command_v1;
using CommandV2 = ::plainroot_render_command_v2;

class CommandList final {
 public:
  CommandList() noexcept : handle_(::plainroot_render_command_list_create()) {}
  ~CommandList() { ::plainroot_render_command_list_destroy(handle_); }

  CommandList(const CommandList &) = delete;
  CommandList &operator=(const CommandList &) = delete;

  CommandList(CommandList &&other) noexcept
      : handle_(std::exchange(other.handle_, nullptr)) {}
  CommandList &operator=(CommandList &&other) noexcept {
    if (this == &other) return *this;
    ::plainroot_render_command_list_destroy(handle_);
    handle_ = std::exchange(other.handle_, nullptr);
    return *this;
  }

  bool valid() const noexcept { return handle_ != nullptr; }
  ::plainroot_render_command_list *native_handle() const noexcept {
    return handle_;
  }
  void clear() noexcept { ::plainroot_render_command_list_clear(handle_); }
  size_t size() const noexcept {
    return ::plainroot_render_command_list_count(handle_);
  }
  bool emit(const Command &command) noexcept {
    auto value = command;
    value.struct_size = sizeof(value);
    return ::plainroot_render_command_list_emit(handle_, &value) != 0;
  }
  bool get(size_t index, Command *command) const noexcept {
    if (command == nullptr) return false;
    command->struct_size = sizeof(*command);
    return ::plainroot_render_command_list_get(handle_, index, command) != 0;
  }

 private:
  ::plainroot_render_command_list *handle_ = nullptr;
};

class CommandListV2 final {
 public:
  CommandListV2() noexcept
      : handle_(::plainroot_render_command_list_v2_create()) {}
  ~CommandListV2() {
    ::plainroot_render_command_list_v2_destroy(handle_);
  }

  CommandListV2(const CommandListV2&) = delete;
  CommandListV2& operator=(const CommandListV2&) = delete;
  CommandListV2(CommandListV2&& other) noexcept
      : handle_(std::exchange(other.handle_, nullptr)) {}
  CommandListV2& operator=(CommandListV2&& other) noexcept {
    if (this == &other) return *this;
    ::plainroot_render_command_list_v2_destroy(handle_);
    handle_ = std::exchange(other.handle_, nullptr);
    return *this;
  }

  bool valid() const noexcept { return handle_ != nullptr; }
  ::plainroot_render_command_list_v2* native_handle() const noexcept {
    return handle_;
  }
  void clear() noexcept { ::plainroot_render_command_list_v2_clear(handle_); }
  size_t size() const noexcept {
    return ::plainroot_render_command_list_v2_count(handle_);
  }
  bool emit(const CommandV2& command) noexcept {
    auto value = command;
    value.struct_size = sizeof(value);
    value.base.struct_size = sizeof(value.base);
    return ::plainroot_render_command_list_v2_emit(handle_, &value) != 0;
  }
  bool get(size_t index, CommandV2* command) const noexcept {
    if (command == nullptr) return false;
    command->struct_size = sizeof(*command);
    command->base.struct_size = sizeof(command->base);
    return ::plainroot_render_command_list_v2_get(handle_, index, command) != 0;
  }

 private:
  ::plainroot_render_command_list_v2* handle_ = nullptr;
};

}  // namespace plainroot::render
#endif

#endif
