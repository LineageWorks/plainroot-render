#ifndef PLAINROOT_RENDER_COMMANDS_HPP
#define PLAINROOT_RENDER_COMMANDS_HPP

#include <plainroot/render/render.h>

#include <algorithm>
#include <array>
#include <span>
#include <vector>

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

enum class GradientKind : uint32_t { linear = 1, radial = 2 };
enum class GradientShape : uint32_t { rectangle, ellipse };

struct GradientStop {
  double offset = 0.0;
  std::array<float, 4> color{};
};

struct GradientPayload {
  GradientKind kind = GradientKind::linear;
  // Linear: start and end points. Radial: center and radius point.
  std::array<float, 4> points{};
  std::span<const GradientStop> stops;
};

struct Point {
  double x = 0.0;
  double y = 0.0;
};

struct PolylinePoint {
  double x = 0.0;
  double y = 0.0;
  std::array<float, 4> color{};
};

inline bool make_convex_polygon(const Command& common,
                                std::span<const Point> points,
                                CommandV2* output,
                                std::vector<double>& packed_points) {
  if (output == nullptr || points.size() < 3 || points.size() > 64)
    return false;
  packed_points.resize(points.size() * 2);
  for (size_t index = 0; index < points.size(); ++index) {
    packed_points[index * 2] = points[index].x;
    packed_points[index * 2 + 1] = points[index].y;
  }
  *output = {};
  output->struct_size = sizeof(*output);
  output->base = common;
  output->base.struct_size = sizeof(output->base);
  output->base.type = PLAINROOT_RENDER_COMMAND_CONVEX_POLYGON;
  output->base.bar_count = static_cast<uint32_t>(points.size());
  output->base.spectrum = packed_points.data();
  output->base.spectrum_count = static_cast<uint32_t>(packed_points.size());
  return true;
}

inline bool make_polyline(const Command& common, float stroke_width,
                          std::span<const PolylinePoint> points,
                          CommandV2* output,
                          std::vector<double>& packed_points) {
  if (output == nullptr || points.size() < 2 || points.size() > 4096)
    return false;
  packed_points.resize(points.size() * 6);
  for (size_t index = 0; index < points.size(); ++index) {
    const size_t offset = index * 6;
    packed_points[offset] = points[index].x;
    packed_points[offset + 1] = points[index].y;
    for (size_t component = 0; component < 4; ++component)
      packed_points[offset + component + 2] = points[index].color[component];
  }
  *output = {};
  output->struct_size = sizeof(*output);
  output->base = common;
  output->base.struct_size = sizeof(output->base);
  output->base.type = PLAINROOT_RENDER_COMMAND_POLYLINE;
  output->base.corner_radius = stroke_width;
  output->base.bar_count = static_cast<uint32_t>(points.size());
  output->base.spectrum = packed_points.data();
  output->base.spectrum_count = static_cast<uint32_t>(packed_points.size());
  return true;
}

inline bool make_gradient(const Command& common, GradientShape shape,
                          const GradientPayload& payload, CommandV2* output,
                          std::span<double> packed_stops) {
  if (output == nullptr || payload.stops.size() < 2 ||
      payload.stops.size() > 4 ||
      packed_stops.size() < payload.stops.size() * 5)
    return false;
  for (size_t stop = 0; stop < payload.stops.size(); ++stop) {
    const auto offset = stop * 5;
    packed_stops[offset] = payload.stops[stop].offset;
    for (size_t component = 0; component < 4; ++component)
      packed_stops[offset + component + 1] =
          payload.stops[stop].color[component];
  }

  *output = {};
  output->struct_size = sizeof(*output);
  output->base = common;
  output->base.struct_size = sizeof(output->base);
  output->base.type = shape == GradientShape::ellipse
                          ? PLAINROOT_RENDER_COMMAND_GRADIENT_ELLIPSE
                          : PLAINROOT_RENDER_COMMAND_GRADIENT_RECTANGLE;
  output->base.bar_channel = static_cast<uint32_t>(payload.kind);
  output->base.bar_count = static_cast<uint32_t>(payload.stops.size());
  output->base.spectrum = packed_stops.data();
  output->base.spectrum_count = output->base.bar_count * 5;
  std::copy(payload.points.begin(), payload.points.end(), output->uv);
  return true;
}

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
