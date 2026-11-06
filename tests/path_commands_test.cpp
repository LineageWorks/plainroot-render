#include <plainroot/render/commands.hpp>
#include <plainroot/render/render.h>

#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace {

using plainroot::render::PathSegment;
using plainroot::render::PathVerb;

plainroot_render_command_v1 common_command() {
  plainroot_render_command_v1 common{};
  common.struct_size = sizeof(common);
  common.x = 4.0F;
  common.y = 6.0F;
  common.width = 100.0F;
  common.height = 80.0F;
  common.has_clip = 1;
  common.clip_x = common.x;
  common.clip_y = common.y;
  common.clip_width = common.width;
  common.clip_height = common.height;
  common.color[0] = 0.2F;
  common.color[1] = 0.3F;
  common.color[2] = 0.4F;
  common.color[3] = 1.0F;
  return common;
}

}  // namespace

int main() {
  const std::array<PathSegment, 7> path{{
      {.verb = PathVerb::move_to, .coordinates = {0, 0, 0, 0, 0, 0}},
      {.verb = PathVerb::line_to, .coordinates = {40, 0, 0, 0, 0, 0}},
      {.verb = PathVerb::line_to, .coordinates = {40, 20, 0, 0, 0, 0}},
      {.verb = PathVerb::line_to, .coordinates = {18, 20, 0, 0, 0, 0}},
      {.verb = PathVerb::quadratic_to,
       .coordinates = {10, 20, 10, 40, 0, 0}},
      {.verb = PathVerb::cubic_to,
       .coordinates = {8, 32, 0, 28, 0, 18}},
      {.verb = PathVerb::close},
  }};
  auto common = common_command();
  std::vector<double> packed;
  plainroot_render_command_v2 fill{};
  if (!plainroot::render::make_path_fill(
          common, path, plainroot::render::PathFillRule::even_odd,
          &fill, packed) ||
      !plainroot_render_command_v2_validate(&fill) ||
      fill.base.type != PLAINROOT_RENDER_COMMAND_PATH_FILL ||
      fill.base.bar_count != path.size() || fill.base.spectrum_count != 49 ||
      fill.base.bar_channel != PLAINROOT_RENDER_PATH_FILL_EVEN_ODD)
    return 1;

  plainroot_render_command_list_v2* list =
      plainroot_render_command_list_v2_create();
  if (list == nullptr || !plainroot_render_command_list_v2_emit(list, &fill)) {
    plainroot_render_command_list_v2_destroy(list);
    return 2;
  }
  packed[1] = 99.0;
  plainroot_render_command_v2 copied{};
  copied.struct_size = sizeof(copied);
  copied.base.struct_size = sizeof(copied.base);
  const bool owns_payload =
      plainroot_render_command_list_v2_get(list, 0, &copied) &&
      copied.base.spectrum != nullptr && copied.base.spectrum[1] == 0.0;
  plainroot_render_command_list_v2_destroy(list);
  if (!owns_payload) return 3;

  plainroot_render_command_v2 stroke{};
  if (!plainroot::render::make_path_stroke(
          common, path, 3.0F, plainroot::render::PathJoin::round,
          plainroot::render::PathCap::square, 4.0F, &stroke, packed) ||
      !plainroot_render_command_v2_validate(&stroke) ||
      stroke.base.corner_radius != 3.0F ||
      stroke.base.bar_channel != PLAINROOT_RENDER_PATH_JOIN_ROUND ||
      stroke.base.bar_gap != PLAINROOT_RENDER_PATH_CAP_SQUARE ||
      stroke.uv[0] != 4.0F)
    return 4;

  auto invalid = fill;
  invalid.base.spectrum_count--;
  if (plainroot_render_command_v2_validate(&invalid)) return 5;
  invalid = fill;
  packed[1] = std::numeric_limits<double>::quiet_NaN();
  invalid.base.spectrum = packed.data();
  if (plainroot_render_command_v2_validate(&invalid)) return 6;
  packed[1] = 0.0;
  invalid = fill;
  packed[3] = 1.0;
  invalid.base.spectrum = packed.data();
  if (plainroot_render_command_v2_validate(&invalid)) return 7;
  packed[3] = 0.0;
  invalid = stroke;
  invalid.uv[0] = 10.5F;
  if (plainroot_render_command_v2_validate(&invalid)) return 8;

  std::array<PathSegment, PLAINROOT_RENDER_MAX_PATH_SEGMENTS_V2 + 1> too_many{};
  if (plainroot::render::make_path_fill(
          common, too_many, plainroot::render::PathFillRule::nonzero,
          &fill, packed))
    return 9;
  return 0;
}
