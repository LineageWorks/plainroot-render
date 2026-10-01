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

typedef enum lattice_render_command_type_v1 {
  LATTICE_RENDER_COMMAND_CLEAR_COLOR = 1,
  LATTICE_RENDER_COMMAND_RECTANGLE = 2,
  LATTICE_RENDER_COMMAND_TEXT = 3,
  LATTICE_RENDER_COMMAND_SPECTRUM_BARS = 4,
} lattice_render_command_type_v1;

/* Input strings and spectrum arrays are copied by emit(). */
typedef struct lattice_render_command_v1 {
  uint32_t struct_size;
  uint32_t type;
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

#ifdef __cplusplus
}
#endif

#endif
