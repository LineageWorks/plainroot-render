#include <plainroot/render/render.h>
#include <plainroot/render/commands.hpp>

#include <algorithm>
#include <array>
#include <limits>

namespace {

bool emits_polygon(const double* points, uint32_t count) {
  plainroot_render_command_v2 command{};
  command.struct_size = sizeof(command);
  command.base.struct_size = sizeof(command.base);
  command.base.type = PLAINROOT_RENDER_COMMAND_CONVEX_POLYGON;
  command.base.x = 0.0F;
  command.base.y = 0.0F;
  command.base.width = 100.0F;
  command.base.height = 100.0F;
  command.base.bar_count = count;
  command.base.spectrum = points;
  command.base.spectrum_count = count * 2;
  for (float& component : command.base.color) component = 1.0F;
  return plainroot_render_command_v2_validate(&command) != 0;
}

plainroot_render_command_v1 basic_command(uint32_t type) {
  plainroot_render_command_v1 command{};
  command.struct_size = sizeof(command);
  command.type = type;
  command.width = 40.0F;
  command.height = 30.0F;
  command.font_size = 14.0F;
  for (float& component : command.color) component = 1.0F;
  return command;
}

bool emits_gradient(uint32_t type, uint32_t kind, const float points[4]) {
  const double stops[] = {0.0, 1.0, 0.0, 0.0, 1.0,
                          1.0, 0.0, 0.0, 1.0, 1.0};
  plainroot_render_command_v2 command{};
  command.struct_size = sizeof(command);
  command.base = basic_command(type);
  command.base.bar_channel = kind;
  command.base.bar_count = 2;
  command.base.spectrum = stops;
  command.base.spectrum_count = 10;
  std::copy(points, points + 4, command.uv);
  return plainroot_render_command_v2_validate(&command) != 0;
}

}  // namespace

int main() {
  for (const auto type : {PLAINROOT_RENDER_COMMAND_CLEAR_COLOR,
                          PLAINROOT_RENDER_COMMAND_RECTANGLE,
                          PLAINROOT_RENDER_COMMAND_ELLIPSE,
                          PLAINROOT_RENDER_COMMAND_TEXT}) {
    auto command = basic_command(type);
    command.text = "shape";
    if (!plainroot_render_command_validate_v1(&command)) return 8;
  }
  const double levels[] = {0.0, 0.5, 1.0};
  auto bars = basic_command(PLAINROOT_RENDER_COMMAND_SPECTRUM_BARS);
  bars.bar_count = 3;
  bars.spectrum = levels;
  bars.spectrum_count = 3;
  if (!plainroot_render_command_validate_v1(&bars)) return 9;
  bars.spectrum_count = 2;
  if (plainroot_render_command_validate_v1(&bars)) return 10;
  auto rectangle = basic_command(PLAINROOT_RENDER_COMMAND_RECTANGLE);
  rectangle.width = 0.0F;
  if (plainroot_render_command_validate_v1(&rectangle)) return 11;

  auto common = basic_command(PLAINROOT_RENDER_COMMAND_RECTANGLE);
  common.x = 2.0F;
  common.y = 3.0F;
  common.width = 80.0F;
  common.height = 80.0F;
  const auto arc = plainroot::render::make_arc(
      common, {.start_turn = 0.25F, .sweep_turn = 0.5F,
               .stroke_width = 4.0F});
  const auto wavy = plainroot::render::make_wavy_line(
      common, {.stroke_width = 3.0F, .wave_amplitude = 2.0F,
               .wave_length = 12.0F, .wave_phase = 0.2F,
               .start_fraction = 0.1F, .extent_fraction = 0.8F});
  if (!plainroot_render_command_v2_validate(&arc) ||
      arc.base.corner_radius != 4.0F || arc.uv[0] != 0.25F ||
      arc.uv[1] != 0.5F ||
      !plainroot_render_command_v2_validate(&wavy) ||
      wavy.base.corner_radius != 3.0F || wavy.uv[0] != 2.0F ||
      wavy.uv[1] != 0.2F || wavy.uv[2] != 0.1F || wavy.uv[3] != 0.8F)
    return 14;

  const std::array<plainroot::render::GradientStop, 2> typed_stops{{
      {.offset = 0.0, .color = {1.0F, 0.0F, 0.0F, 1.0F}},
      {.offset = 1.0, .color = {0.0F, 0.0F, 1.0F, 1.0F}},
  }};
  std::array<double, 20> packed_stops{};
  plainroot_render_command_v2 typed_gradient{};
  const bool built_gradient = plainroot::render::make_gradient(
      common, plainroot::render::GradientShape::rectangle,
      {.kind = plainroot::render::GradientKind::linear,
       .points = {0.0F, 0.0F, 1.0F, 1.0F}, .stops = typed_stops},
      &typed_gradient, packed_stops);
  if (!built_gradient ||
      !plainroot_render_command_v2_validate(&typed_gradient) ||
      typed_gradient.base.bar_channel != 1 ||
      typed_gradient.base.bar_count != 2 || packed_stops[8] != 1.0 ||
      typed_gradient.uv[2] != 1.0F)
    return 15;
  auto invalid_gradient = typed_gradient;
  std::array<double, 20> descending_stops = packed_stops;
  descending_stops[5] = -0.1;
  invalid_gradient.base.spectrum = descending_stops.data();
  if (plainroot_render_command_v2_validate(&invalid_gradient)) return 29;

  auto equal_left = basic_command(PLAINROOT_RENDER_COMMAND_TEXT);
  auto equal_right = equal_left;
  equal_left.text = "label";
  equal_right.text = "label";
  if (!plainroot_render_command_v1_equal(&equal_left, &equal_right))
    return 18;
  equal_right.text = "different";
  if (plainroot_render_command_v1_equal(&equal_left, &equal_right)) return 19;
  auto equal_v2_left = arc;
  auto equal_v2_right = arc;
  if (!plainroot_render_command_v2_equal(&equal_v2_left, &equal_v2_right))
    return 20;
  equal_v2_right.uv[0] += 0.1F;
  if (plainroot_render_command_v2_equal(&equal_v2_left, &equal_v2_right))
    return 21;
  plainroot_render_limits_v1 limits{};
  limits.struct_size = sizeof(limits);
  if (!plainroot_render_limits_v1_get(&limits) ||
      limits.max_text_bytes != 4096 || limits.max_gradient_stops != 4 ||
      limits.max_convex_polygon_points != 64 ||
      limits.max_polyline_points != 4096 ||
      limits.max_spectrum_bars != UINT32_MAX ||
      limits.max_spectrum_values != UINT32_MAX ||
      limits.max_font_size != 512.0F)
    return 22;

  const std::array<plainroot::render::Point, 4> typed_polygon{{
      {10.0, 10.0}, {90.0, 10.0}, {90.0, 90.0}, {10.0, 90.0}}};
  auto point_common = common;
  point_common.x = 0.0F;
  point_common.y = 0.0F;
  point_common.width = 100.0F;
  point_common.height = 100.0F;
  std::vector<double> typed_points;
  plainroot_render_command_v2 typed_polygon_command{};
  if (!plainroot::render::make_convex_polygon(
          point_common, typed_polygon, &typed_polygon_command, typed_points) ||
      !plainroot_render_command_v2_validate(&typed_polygon_command) ||
      typed_polygon_command.base.bar_count != 4 || typed_points[4] != 90.0)
    return 16;
  const std::array<plainroot::render::PolylinePoint, 2> typed_polyline{{
      {.x = 1.0, .y = 2.0, .color = {1.0F, 0.0F, 0.0F, 1.0F}},
      {.x = 20.0, .y = 21.0, .color = {0.0F, 1.0F, 0.0F, 1.0F}}}};
  plainroot_render_command_v2 typed_polyline_command{};
  if (!plainroot::render::make_polyline(
          point_common, 2.0F, typed_polyline, &typed_polyline_command,
          typed_points) ||
      !plainroot_render_command_v2_validate(&typed_polyline_command) ||
      typed_polyline_command.base.corner_radius != 2.0F ||
      typed_points.size() != 12 || typed_points[9] != 1.0)
    return 17;
  equal_v2_left = typed_polyline_command;
  equal_v2_right = typed_polyline_command;
  auto other_packed_points = typed_points;
  equal_v2_right.base.spectrum = other_packed_points.data();
  if (!plainroot_render_command_v2_equal(&equal_v2_left, &equal_v2_right))
    return 23;
  other_packed_points.back() = 0.5;
  if (plainroot_render_command_v2_equal(&equal_v2_left, &equal_v2_right))
    return 24;

  const float linear_points[] = {0.0F, 0.0F, 1.0F, 1.0F};
  const float radial_points[] = {0.5F, 0.5F, 1.0F, 0.5F};
  if (!emits_gradient(PLAINROOT_RENDER_COMMAND_GRADIENT_RECTANGLE, 1,
                      linear_points) ||
      !emits_gradient(PLAINROOT_RENDER_COMMAND_GRADIENT_ELLIPSE, 2,
                      radial_points))
    return 12;
  const float degenerate_gradient[] = {0.5F, 0.5F, 0.5F, 0.5F};
  if (emits_gradient(PLAINROOT_RENDER_COMMAND_GRADIENT_RECTANGLE, 1,
                     degenerate_gradient))
    return 13;

  auto invalid_size = basic_command(PLAINROOT_RENDER_COMMAND_RECTANGLE);
  invalid_size.struct_size -= 1;
  if (plainroot_render_command_validate_v1(&invalid_size)) return 25;
  auto invalid_color = basic_command(PLAINROOT_RENDER_COMMAND_RECTANGLE);
  invalid_color.color[2] = std::numeric_limits<float>::quiet_NaN();
  if (plainroot_render_command_validate_v1(&invalid_color)) return 26;
  auto invalid_arc = arc;
  invalid_arc.uv[0] = 1.0F;
  if (plainroot_render_command_v2_validate(&invalid_arc)) return 27;
  auto invalid_wavy_line = wavy;
  invalid_wavy_line.uv[2] = 0.8F;
  invalid_wavy_line.uv[3] = 0.4F;
  if (plainroot_render_command_v2_validate(&invalid_wavy_line)) return 28;

  const std::array<double, 8> square = {10, 10, 90, 10, 90, 90, 10, 90};
  if (!emits_polygon(square.data(), 4)) return 1;
  const std::array<double, 8> reverse_square = {10, 90, 90, 90,
                                                90, 10, 10, 10};
  if (!emits_polygon(reverse_square.data(), 4)) return 2;
  const std::array<double, 10> concave = {10, 10, 90, 10, 40, 40,
                                          90, 90, 10, 90};
  if (emits_polygon(concave.data(), 5)) return 3;
  const std::array<double, 8> self_intersecting = {10, 10, 90, 90,
                                                   10, 90, 90, 10};
  if (emits_polygon(self_intersecting.data(), 4)) return 4;
  const std::array<double, 8> out_of_bounds = {10, 10, 110, 10,
                                               90, 90, 10, 90};
  if (emits_polygon(out_of_bounds.data(), 4)) return 5;

  double copy_points[] = {10, 10, 90, 10, 90, 90, 10, 90};
  plainroot_render_command_v2 command{};
  command.struct_size = sizeof(command);
  command.base.struct_size = sizeof(command.base);
  command.base.type = PLAINROOT_RENDER_COMMAND_CONVEX_POLYGON;
  command.base.width = 100.0F;
  command.base.height = 100.0F;
  command.base.bar_count = 4;
  command.base.spectrum = copy_points;
  command.base.spectrum_count = 8;
  for (float& component : command.base.color) component = 1.0F;
  auto* list = plainroot_render_command_list_v2_create();
  if (list == nullptr || !plainroot_render_command_list_v2_emit(list, &command)) {
    plainroot_render_command_list_v2_destroy(list);
    return 6;
  }
  copy_points[0] = 77.0;
  plainroot_render_command_v2 copied{};
  copied.struct_size = sizeof(copied);
  copied.base.struct_size = sizeof(copied.base);
  const bool copied_payload =
      plainroot_render_command_list_v2_get(list, 0, &copied) != 0 &&
      copied.base.spectrum != nullptr && copied.base.spectrum[0] == 10.0;
  plainroot_render_command_list_v2_destroy(list);
  if (!copied_payload) return 7;
  return 0;
}
