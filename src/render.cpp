#include <lattice/render/render.h>
#include <lattice/render/text.h>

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

struct OwnedCommandV2 {
  lattice_render_command_v2 value{};
  std::string text;
  std::vector<double> spectrum;
  lattice_render_text_layout *layout = nullptr;
  ~OwnedCommandV2() { lattice_render_text_layout_destroy(layout); }
  OwnedCommandV2() = default;
  OwnedCommandV2(OwnedCommandV2&& other) noexcept
      : value(other.value), text(std::move(other.text)),
        spectrum(std::move(other.spectrum)),
        layout(std::exchange(other.layout, nullptr)) {}
  OwnedCommandV2& operator=(OwnedCommandV2&& other) noexcept {
    if (this == &other) return *this;
    lattice_render_text_layout_destroy(layout);
    value = other.value;
    text = std::move(other.text);
    spectrum = std::move(other.spectrum);
    layout = std::exchange(other.layout, nullptr);
    return *this;
  }
  OwnedCommandV2(const OwnedCommandV2&) = delete;
  OwnedCommandV2& operator=(const OwnedCommandV2&) = delete;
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
      command.type != LATTICE_RENDER_COMMAND_ELLIPSE &&
      command.type != LATTICE_RENDER_COMMAND_TEXT &&
      command.type != LATTICE_RENDER_COMMAND_SPECTRUM_BARS)
    return false;
  if (!std::all_of(std::begin(command.color), std::end(command.color),
                   [](float value) {
                     return std::isfinite(value) && value >= 0.0F &&
                            value <= 1.0F;
                   }))
    return false;
  if ((command.type == LATTICE_RENDER_COMMAND_RECTANGLE ||
       command.type == LATTICE_RENDER_COMMAND_ELLIPSE) &&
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

bool valid_command_v2(const lattice_render_command_v2& command) {
  if (command.struct_size < sizeof(command) ||
      command.base.struct_size < sizeof(command.base)) return false;
  if (command.base.type >= LATTICE_RENDER_COMMAND_CLEAR_COLOR &&
      command.base.type <= LATTICE_RENDER_COMMAND_SPECTRUM_BARS)
    return command.image_id == 0 && command.layout == nullptr &&
           valid_command(command.base);
  if (command.base.type == LATTICE_RENDER_COMMAND_ELLIPSE)
    return command.image_id == 0 && command.layout == nullptr &&
           valid_command(command.base);
  if (command.base.type == LATTICE_RENDER_COMMAND_GRADIENT_RECTANGLE ||
      command.base.type == LATTICE_RENDER_COMMAND_GRADIENT_ELLIPSE) {
    const auto& base = command.base;
    if (command.image_id != 0 || command.layout != nullptr ||
        !finite_rect(base.x, base.y, base.width, base.height) ||
        !std::isfinite(base.corner_radius) || base.corner_radius < 0.0F ||
        (base.has_clip != 0 &&
         !finite_rect(base.clip_x, base.clip_y, base.clip_width,
                      base.clip_height)) ||
        (base.bar_channel != 1 && base.bar_channel != 2) ||
        base.bar_count < 2 || base.bar_count > 4 || base.spectrum == nullptr ||
        base.spectrum_count != base.bar_count * 5)
      return false;
    if (!std::all_of(std::begin(command.uv), std::end(command.uv),
                     [](float value) { return std::isfinite(value); }))
      return false;
    if (base.bar_channel == 1 && command.uv[0] == command.uv[2] &&
        command.uv[1] == command.uv[3])
      return false;
    if (base.bar_channel == 2 &&
        std::hypot(command.uv[2] - command.uv[0],
                   command.uv[3] - command.uv[1]) <= 0.0F)
      return false;
    double previous_offset = -1.0;
    for (uint32_t stop = 0; stop < base.bar_count; ++stop) {
      const double offset = base.spectrum[stop * 5];
      if (!std::isfinite(offset) || offset < 0.0 || offset > 1.0 ||
          offset < previous_offset)
        return false;
      previous_offset = offset;
      for (uint32_t component = 1; component < 5; ++component) {
        const double value = base.spectrum[stop * 5 + component];
        if (!std::isfinite(value) || value < 0.0 || value > 1.0)
          return false;
      }
    }
    return std::all_of(std::begin(base.color), std::end(base.color),
                       [](float value) {
                         return std::isfinite(value) && value >= 0.0F &&
                                value <= 1.0F;
                       });
  }
  if (command.base.type == LATTICE_RENDER_COMMAND_IMAGE) {
    if (command.image_id == 0 || command.layout != nullptr ||
        !finite_rect(command.base.x, command.base.y, command.base.width,
                     command.base.height) ||
        (command.base.has_clip != 0 &&
         !finite_rect(command.base.clip_x, command.base.clip_y,
                      command.base.clip_width, command.base.clip_height)))
      return false;
    return std::all_of(std::begin(command.uv), std::end(command.uv),
                       [](float value) {
                         return std::isfinite(value) && value >= 0.0F &&
                                value <= 1.0F;
                       }) && command.uv[2] > command.uv[0] &&
           command.uv[3] > command.uv[1] &&
           std::all_of(std::begin(command.base.color),
                       std::end(command.base.color), [](float value) {
                         return std::isfinite(value) && value >= 0.0F &&
                                value <= 1.0F;
                       });
  }
  if (command.base.type == LATTICE_RENDER_COMMAND_TEXT_LAYOUT) {
    return command.image_id == 0 && command.layout != nullptr &&
           std::isfinite(command.base.x) &&
           std::isfinite(command.base.y) &&
           std::all_of(std::begin(command.base.color),
                       std::end(command.base.color), [](float value) {
                         return std::isfinite(value) && value >= 0.0F &&
                                value <= 1.0F;
                       }) &&
           (command.base.has_clip == 0 ||
            finite_rect(command.base.clip_x, command.base.clip_y,
                        command.base.clip_width, command.base.clip_height));
  }
  return false;
}

}  // namespace

struct lattice_render_command_list {
  std::vector<OwnedCommand> commands;
};

struct lattice_render_command_list_v2 {
  std::vector<OwnedCommandV2> commands;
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

lattice_render_command_list_v2 *lattice_render_command_list_v2_create(void) {
  return new (std::nothrow) lattice_render_command_list_v2;
}
void lattice_render_command_list_v2_destroy(lattice_render_command_list_v2 *list) {
  delete list;
}
void lattice_render_command_list_v2_clear(lattice_render_command_list_v2 *list) {
  if (list) list->commands.clear();
}
size_t lattice_render_command_list_v2_count(
    const lattice_render_command_list_v2 *list) {
  return list ? list->commands.size() : 0;
}
int lattice_render_command_v2_validate(const lattice_render_command_v2 *command) {
  return command && valid_command_v2(*command) ? 1 : 0;
}
int lattice_render_command_list_v2_emit(lattice_render_command_list_v2 *list,
                                       const lattice_render_command_v2 *command) {
  if (!list || !lattice_render_command_v2_validate(command)) return 0;
  try {
    OwnedCommandV2 owned;
    owned.value = *command;
    if (command->base.type == LATTICE_RENDER_COMMAND_TEXT) {
      owned.text = command->base.text;
      owned.value.base.text = owned.text.c_str();
    }
    if (command->base.type == LATTICE_RENDER_COMMAND_SPECTRUM_BARS ||
        command->base.type == LATTICE_RENDER_COMMAND_GRADIENT_RECTANGLE ||
        command->base.type == LATTICE_RENDER_COMMAND_GRADIENT_ELLIPSE) {
      owned.spectrum.assign(command->base.spectrum,
                            command->base.spectrum + command->base.spectrum_count);
      owned.value.base.spectrum = owned.spectrum.data();
    }
    if (command->layout != nullptr) {
      owned.layout = lattice_render_text_layout_retain(command->layout);
      if (owned.layout == nullptr) return 0;
      owned.value.layout = owned.layout;
    }
    list->commands.push_back(std::move(owned));
    return 1;
  } catch (...) { return 0; }
}
int lattice_render_command_list_v2_get(
    const lattice_render_command_list_v2 *list, size_t index,
    lattice_render_command_v2 *command) {
  if (!list || !command || command->struct_size < sizeof(*command) ||
      index >= list->commands.size()) return 0;
  const auto& owned = list->commands[index];
  *command = owned.value;
  command->base.text = owned.text.empty() ? nullptr : owned.text.c_str();
  command->base.spectrum = owned.spectrum.empty()
                               ? nullptr : owned.spectrum.data();
  command->layout = owned.layout;
  command->struct_size = sizeof(*command);
  command->base.struct_size = sizeof(command->base);
  return 1;
}

}  // extern "C"
