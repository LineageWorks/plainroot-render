#ifndef LATTICE_RENDER_RENDER_H
#define LATTICE_RENDER_RENDER_H

#include <stddef.h>
#include <stdint.h>

#if defined _WIN32 || defined __CYGWIN__
#  ifdef LATTICE_RENDER_BUILD
#    define LATTICE_RENDER_API __declspec(dllexport)
#  else
#    define LATTICE_RENDER_API __declspec(dllimport)
#  endif
#elif defined __GNUC__
#  define LATTICE_RENDER_API __attribute__((visibility("default")))
#else
#  define LATTICE_RENDER_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define LATTICE_RENDER_ABI_VERSION 1u

typedef struct lattice_render_command_list lattice_render_command_list;
typedef struct lattice_render_command_list_v2 lattice_render_command_list_v2;
typedef struct lattice_render_text_layout lattice_render_text_layout;
typedef uint64_t lattice_render_image_id;

typedef enum lattice_render_command_type_v1 {
  LATTICE_RENDER_COMMAND_CLEAR_COLOR = 1,
  LATTICE_RENDER_COMMAND_RECTANGLE = 2,
  LATTICE_RENDER_COMMAND_TEXT = 3,
  LATTICE_RENDER_COMMAND_SPECTRUM_BARS = 4,
  LATTICE_RENDER_COMMAND_ELLIPSE = 7,
} lattice_render_command_type_v1;

typedef enum lattice_render_command_type_v2 {
  LATTICE_RENDER_COMMAND_IMAGE = 5,
  LATTICE_RENDER_COMMAND_TEXT_LAYOUT = 6,
  LATTICE_RENDER_COMMAND_GRADIENT_RECTANGLE = 8,
  LATTICE_RENDER_COMMAND_GRADIENT_ELLIPSE = 9,
  LATTICE_RENDER_COMMAND_CONVEX_POLYGON = 10,
} lattice_render_command_type_v2;

/* Input strings and spectrum arrays are copied by emit(). */
typedef struct lattice_render_command_v1 {
  uint32_t struct_size;
  uint32_t type;
  /* Generic routing metadata; the library stores these without interpreting them. */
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
} lattice_render_command_v1;

/* Additive extension. `base` retains the v1 geometry, color, clip, and target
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
 * polygon in clockwise or counterclockwise order. The emit function copies
 * spectrum data for all extended commands that use it. */
typedef struct lattice_render_command_v2 {
  uint32_t struct_size;
  lattice_render_command_v1 base;
  lattice_render_image_id image_id;
  float uv[4];
  lattice_render_text_layout *layout;
} lattice_render_command_v2;

LATTICE_RENDER_API uint32_t lattice_render_abi_version(void);
LATTICE_RENDER_API int lattice_render_command_validate_v1(
    const lattice_render_command_v1 *command);
LATTICE_RENDER_API lattice_render_command_list *
lattice_render_command_list_create(void);
LATTICE_RENDER_API void lattice_render_command_list_destroy(
    lattice_render_command_list *list);
LATTICE_RENDER_API void lattice_render_command_list_clear(
    lattice_render_command_list *list);
LATTICE_RENDER_API size_t lattice_render_command_list_count(
    const lattice_render_command_list *list);
LATTICE_RENDER_API int lattice_render_command_list_emit(
    lattice_render_command_list *list,
    const lattice_render_command_v1 *command);
/* Returned string and spectrum pointers are borrowed until list mutation. */
LATTICE_RENDER_API int lattice_render_command_list_get(
    const lattice_render_command_list *list, size_t index,
    lattice_render_command_v1 *command);
LATTICE_RENDER_API lattice_render_command_list_v2 *
lattice_render_command_list_v2_create(void);
LATTICE_RENDER_API void lattice_render_command_list_v2_destroy(
    lattice_render_command_list_v2 *list);
LATTICE_RENDER_API void lattice_render_command_list_v2_clear(
    lattice_render_command_list_v2 *list);
LATTICE_RENDER_API size_t lattice_render_command_list_v2_count(
    const lattice_render_command_list_v2 *list);
LATTICE_RENDER_API int lattice_render_command_v2_validate(
    const lattice_render_command_v2 *command);
LATTICE_RENDER_API int lattice_render_command_list_v2_emit(
    lattice_render_command_list_v2 *list,
    const lattice_render_command_v2 *command);
/* Returned payload pointers and layout handles are borrowed until mutation. */
LATTICE_RENDER_API int lattice_render_command_list_v2_get(
    const lattice_render_command_list_v2 *list, size_t index,
    lattice_render_command_v2 *command);

#ifdef __cplusplus
}

#include <utility>

namespace lattice::render {

using Command = ::lattice_render_command_v1;

class CommandList final {
 public:
  CommandList() noexcept : handle_(::lattice_render_command_list_create()) {}
  ~CommandList() { ::lattice_render_command_list_destroy(handle_); }

  CommandList(const CommandList &) = delete;
  CommandList &operator=(const CommandList &) = delete;

  CommandList(CommandList &&other) noexcept
      : handle_(std::exchange(other.handle_, nullptr)) {}
  CommandList &operator=(CommandList &&other) noexcept {
    if (this == &other) return *this;
    ::lattice_render_command_list_destroy(handle_);
    handle_ = std::exchange(other.handle_, nullptr);
    return *this;
  }

  bool valid() const noexcept { return handle_ != nullptr; }
  ::lattice_render_command_list *native_handle() const noexcept {
    return handle_;
  }
  void clear() noexcept { ::lattice_render_command_list_clear(handle_); }
  size_t size() const noexcept {
    return ::lattice_render_command_list_count(handle_);
  }
  bool emit(const Command &command) noexcept {
    auto value = command;
    value.struct_size = sizeof(value);
    return ::lattice_render_command_list_emit(handle_, &value) != 0;
  }
  bool get(size_t index, Command *command) const noexcept {
    if (command == nullptr) return false;
    command->struct_size = sizeof(*command);
    return ::lattice_render_command_list_get(handle_, index, command) != 0;
  }

 private:
  ::lattice_render_command_list *handle_ = nullptr;
};

}  // namespace lattice::render
#endif

#endif
