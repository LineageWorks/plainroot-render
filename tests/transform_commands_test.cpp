#include <plainroot/render/commands.hpp>
#include <plainroot/render/render.h>

#include <array>

namespace {

plainroot_render_command_v1 common() {
  plainroot_render_command_v1 command{};
  command.struct_size = sizeof(command);
  command.target_id = 9;
  return command;
}

plainroot_render_command_v2 layer(bool push) {
  plainroot_render_command_v2 command{};
  command.struct_size = sizeof(command);
  command.base.struct_size = sizeof(command.base);
  command.base.type = push ? PLAINROOT_RENDER_COMMAND_PUSH_LAYER
                           : PLAINROOT_RENDER_COMMAND_POP_LAYER;
  command.base.target_id = 9;
  if (push) {
    command.base.color[3] = 1.0F;
    command.base.has_clip = 1;
    command.base.clip_width = 10.0F;
    command.base.clip_height = 10.0F;
  }
  return command;
}

bool append(plainroot_render_command_list_v2* list,
            const plainroot_render_command_v2& command) {
  return plainroot_render_command_list_v2_emit(list, &command) != 0;
}

}  // namespace

int main() {
  const auto origin = common();
  const auto translate = plainroot::render::make_push_transform(
      origin, {1.0F, 0.0F, 0.0F, 1.0F, 12.0F, -8.0F});
  const auto pop_transform = plainroot::render::make_pop_transform(origin);
  if (!plainroot_render_command_v2_validate(&translate) ||
      !plainroot_render_command_v2_validate(&pop_transform))
    return 1;
  if (translate.base.x != 12.0F || translate.base.y != -8.0F ||
      translate.uv[0] != 1.0F || translate.uv[1] != 0.0F ||
      translate.uv[2] != 0.0F || translate.uv[3] != 1.0F)
    return 2;

  auto* list = plainroot_render_command_list_v2_create();
  if (list == nullptr) return 3;
  if (!append(list, layer(true)) || !append(list, translate) ||
      !append(list, pop_transform) || !append(list, layer(false)) ||
      !plainroot_render_command_list_v2_validate(list)) {
    plainroot_render_command_list_v2_destroy(list);
    return 4;
  }
  plainroot_render_command_list_v2_clear(list);

  // Interleaved scope kinds must unwind in strict last-in, first-out order.
  if (!append(list, translate) || !append(list, layer(true)) ||
      !append(list, pop_transform) ||
      plainroot_render_command_list_v2_validate(list)) {
    plainroot_render_command_list_v2_destroy(list);
    return 5;
  }
  plainroot_render_command_list_v2_clear(list);

  // Individually valid scales may still exceed the composed transform limit.
  const auto large_scale = plainroot::render::make_push_transform(
      origin, {1024.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F});
  if (!plainroot_render_command_v2_validate(&large_scale))
    return 6;
  if (!append(list, large_scale) || !append(list, large_scale) ||
      !append(list, pop_transform) || !append(list, pop_transform)) {
    plainroot_render_command_list_v2_destroy(list);
    return 6;
  }
  if (plainroot_render_command_list_v2_validate(list)) {
    plainroot_render_command_list_v2_destroy(list);
    return 6;
  }
  plainroot_render_command_list_v2_clear(list);

  auto invalid = translate;
  invalid.uv[0] = PLAINROOT_RENDER_MAX_TRANSFORM_COMPONENT_V2 + 1.0F;
  if (plainroot_render_command_v2_validate(&invalid)) {
    plainroot_render_command_list_v2_destroy(list);
    return 7;
  }
  invalid = pop_transform;
  invalid.uv[0] = 1.0F;
  if (plainroot_render_command_v2_validate(&invalid)) {
    plainroot_render_command_list_v2_destroy(list);
    return 8;
  }

  std::array<plainroot_render_command_v2,
             PLAINROOT_RENDER_MAX_SCOPE_DEPTH_V2 + 1> nested{};
  const auto identity = plainroot::render::make_push_transform(origin, {});
  for (std::size_t index = 0; index < nested.size(); ++index) {
    nested[index] = identity;
    if (!append(list, nested[index])) {
      plainroot_render_command_list_v2_destroy(list);
      return 9;
    }
  }
  for (std::size_t index = 0; index < nested.size(); ++index)
    if (!append(list, pop_transform)) {
      plainroot_render_command_list_v2_destroy(list);
      return 10;
    }
  if (plainroot_render_command_list_v2_validate(list)) {
    plainroot_render_command_list_v2_destroy(list);
    return 11;
  }
  plainroot_render_command_list_v2_destroy(list);
  return 0;
}
