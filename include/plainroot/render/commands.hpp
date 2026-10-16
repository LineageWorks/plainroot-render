#ifndef PLAINROOT_RENDER_COMMANDS_HPP
#define PLAINROOT_RENDER_COMMANDS_HPP

#include <plainroot/render/render.h>

namespace plainroot::render {

struct ArcPayload {
  float start_turn = 0.0F;
  float sweep_turn = 0.0F;
  float stroke_width = 0.0F;
  float wave_amplitude = 0.0F;
  float wave_length = 0.0F;
  float wave_phase = 0.0F;
};

struct WavyLinePayload {
  float stroke_width = 0.0F;
  float wave_amplitude = 0.0F;
  float wave_length = 0.0F;
  float wave_phase = 0.0F;
  float start_fraction = 0.0F;
  float extent_fraction = 1.0F;
};

// Converts semantic shape data into the stable v2 command representation.
// The common command supplies bounds, color, clipping, and routing metadata.
inline CommandV2 make_arc(const Command& common, const ArcPayload& payload) {
  CommandV2 command{};
  command.struct_size = sizeof(command);
  command.base = common;
  command.base.struct_size = sizeof(command.base);
  command.base.type = PLAINROOT_RENDER_COMMAND_ARC;
  command.base.corner_radius = payload.stroke_width;
  command.base.bar_gap = payload.wave_length;
  command.uv[0] = payload.start_turn;
  command.uv[1] = payload.sweep_turn;
  command.uv[2] = payload.wave_amplitude;
  command.uv[3] = payload.wave_phase;
  return command;
}

inline CommandV2 make_wavy_line(const Command& common,
                                const WavyLinePayload& payload) {
  CommandV2 command{};
  command.struct_size = sizeof(command);
  command.base = common;
  command.base.struct_size = sizeof(command.base);
  command.base.type = PLAINROOT_RENDER_COMMAND_WAVY_LINE;
  command.base.corner_radius = payload.stroke_width;
  command.base.bar_gap = payload.wave_length;
  command.uv[0] = payload.wave_amplitude;
  command.uv[1] = payload.wave_phase;
  command.uv[2] = payload.start_fraction;
  command.uv[3] = payload.extent_fraction;
  return command;
}

}  // namespace plainroot::render

#endif
