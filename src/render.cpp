#include <lattice/render/render.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace {

struct OwnedCommand {
  lattice_render_command_v1 value{};
  std::string text;
  std::vector<double> spectrum;
};

bool finite_rect(float x, float y, float width, float height) {
  return std::isfinite(x) && std::isfinite(y) && std::isfinite(width) &&
         std::isfinite(height) && width > 0.0F && height > 0.0F;
}

bool valid_text(const char *text) {
  if (text == nullptr || text[0] == '\0') return false;
  size_t length = 0;
  while (length <= 4096 && text[length] != '\0') ++length;
  return length <= 4096;
}

bool valid_command(const lattice_render_command_v1 &command) {
  if (command.struct_size < sizeof(lattice_render_command_v1)) return false;
  if (command.type != LATTICE_RENDER_COMMAND_CLEAR_COLOR &&
      command.type != LATTICE_RENDER_COMMAND_RECTANGLE &&
      command.type != LATTICE_RENDER_COMMAND_TEXT &&
      command.type != LATTICE_RENDER_COMMAND_SPECTRUM_BARS)
    return false;
  if (!std::all_of(std::begin(command.color), std::end(command.color),
                   [](float value) {
                     return std::isfinite(value) && value >= 0.0F &&
                            value <= 1.0F;
                   }))
    return false;
  if (command.type == LATTICE_RENDER_COMMAND_RECTANGLE &&
      (!finite_rect(command.x, command.y, command.width, command.height) ||
       !std::isfinite(command.corner_radius) || command.corner_radius < 0.0F))
    return false;
  if (command.type == LATTICE_RENDER_COMMAND_SPECTRUM_BARS &&
      (!finite_rect(command.x, command.y, command.width, command.height) ||
       command.bar_count == 0 || command.spectrum == nullptr ||
       command.spectrum_count < command.bar_count ||
       !std::isfinite(command.bar_gap) || command.bar_gap < 0.0F ||
       !std::isfinite(command.corner_radius) || command.corner_radius < 0.0F))
    return false;
  if (command.type == LATTICE_RENDER_COMMAND_TEXT &&
      (!valid_text(command.text) ||
       !std::isfinite(command.x) || !std::isfinite(command.y) ||
       !std::isfinite(command.font_size) || command.font_size < 1.0F ||
       command.font_size > 512.0F))
    return false;
  if (command.has_clip != 0 &&
      !finite_rect(command.clip_x, command.clip_y, command.clip_width,
                   command.clip_height))
    return false;
  if (command.type == LATTICE_RENDER_COMMAND_SPECTRUM_BARS) {
    for (uint32_t index = 0; index < command.bar_count; ++index)
      if (!std::isfinite(command.spectrum[index]) ||
          command.spectrum[index] < 0.0)
        return false;
  }
  return true;
}

}  // namespace

struct lattice_render_command_list {
  std::vector<OwnedCommand> commands;
};

extern "C" {

uint32_t lattice_render_abi_version(void) { return LATTICE_RENDER_ABI_VERSION; }

int lattice_render_command_validate_v1(
    const lattice_render_command_v1 *command) {
  return command != nullptr && valid_command(*command) ? 1 : 0;
}

lattice_render_command_list *lattice_render_command_list_create(void) {
  return new (std::nothrow) lattice_render_command_list;
}

void lattice_render_command_list_destroy(lattice_render_command_list *list) {
  delete list;
}

void lattice_render_command_list_clear(lattice_render_command_list *list) {
  if (list != nullptr) list->commands.clear();
}

size_t lattice_render_command_list_count(
    const lattice_render_command_list *list) {
  return list == nullptr ? 0 : list->commands.size();
}

int lattice_render_command_list_emit(lattice_render_command_list *list,
                                     const lattice_render_command_v1 *command) {
  if (list == nullptr || !lattice_render_command_validate_v1(command))
    return 0;
  try {
    OwnedCommand owned;
    owned.value = *command;
    if (command->type == LATTICE_RENDER_COMMAND_TEXT)
      owned.text = command->text;
    if (command->type == LATTICE_RENDER_COMMAND_SPECTRUM_BARS)
      owned.spectrum.assign(command->spectrum,
                            command->spectrum + command->spectrum_count);
    owned.value.text = owned.text.empty() ? nullptr : owned.text.c_str();
    owned.value.spectrum = owned.spectrum.empty() ? nullptr : owned.spectrum.data();
    list->commands.push_back(std::move(owned));
    return 1;
  } catch (...) {
    return 0;
  }
}

int lattice_render_command_list_get(const lattice_render_command_list *list,
                                    size_t index,
                                    lattice_render_command_v1 *command) {
  if (list == nullptr || command == nullptr || index >= list->commands.size() ||
      command->struct_size < sizeof(lattice_render_command_v1))
    return 0;
  const auto &owned = list->commands[index];
  *command = owned.value;
  command->text = owned.text.empty() ? nullptr : owned.text.c_str();
  command->spectrum =
      owned.spectrum.empty() ? nullptr : owned.spectrum.data();
  command->struct_size = sizeof(lattice_render_command_v1);
  return 1;
}

}  // extern "C"
