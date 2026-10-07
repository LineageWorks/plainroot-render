#include <lattice/render/render.h>

#include <array>

namespace {

bool emits_polygon(const double* points, uint32_t count) {
  lattice_render_command_v2 command{};
  command.struct_size = sizeof(command);
  command.base.struct_size = sizeof(command.base);
  command.base.type = LATTICE_RENDER_COMMAND_CONVEX_POLYGON;
  command.base.x = 0.0F;
  command.base.y = 0.0F;
  command.base.width = 100.0F;
  command.base.height = 100.0F;
  command.base.bar_count = count;
  command.base.spectrum = points;
  command.base.spectrum_count = count * 2;
  for (float& component : command.base.color) component = 1.0F;
  return lattice_render_command_v2_validate(&command) != 0;
}

}  // namespace

int main() {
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
  lattice_render_command_v2 command{};
  command.struct_size = sizeof(command);
  command.base.struct_size = sizeof(command.base);
  command.base.type = LATTICE_RENDER_COMMAND_CONVEX_POLYGON;
  command.base.width = 100.0F;
  command.base.height = 100.0F;
  command.base.bar_count = 4;
  command.base.spectrum = copy_points;
  command.base.spectrum_count = 8;
  for (float& component : command.base.color) component = 1.0F;
  auto* list = lattice_render_command_list_v2_create();
  if (list == nullptr || !lattice_render_command_list_v2_emit(list, &command)) {
    lattice_render_command_list_v2_destroy(list);
    return 6;
  }
  copy_points[0] = 77.0;
  lattice_render_command_v2 copied{};
  copied.struct_size = sizeof(copied);
  copied.base.struct_size = sizeof(copied.base);
  const bool copied_payload =
      lattice_render_command_list_v2_get(list, 0, &copied) != 0 &&
      copied.base.spectrum != nullptr && copied.base.spectrum[0] == 10.0;
  lattice_render_command_list_v2_destroy(list);
  if (!copied_payload) return 7;
  return 0;
}
