/**
 * @file
 * @brief C++ command-buffer construction and views of renderer-neutral drawing data.
 */

#ifndef PLAINROOT_RENDER_COMMANDS_HPP
#define PLAINROOT_RENDER_COMMANDS_HPP

#include <plainroot/render/render.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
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

enum class PathVerb : std::uint32_t {
  move_to = PLAINROOT_RENDER_PATH_MOVE_TO,
  line_to = PLAINROOT_RENDER_PATH_LINE_TO,
  quadratic_to = PLAINROOT_RENDER_PATH_QUADRATIC_TO,
  cubic_to = PLAINROOT_RENDER_PATH_CUBIC_TO,
  close = PLAINROOT_RENDER_PATH_CLOSE,
};

struct PathSegment {
  PathVerb verb = PathVerb::move_to;
  // MOVE_TO/LINE_TO use [0..1], QUADRATIC_TO [0..3], CUBIC_TO [0..5].
  // CLOSE leaves every coordinate zero.
  std::array<double, 6> coordinates{};
};

struct AffineTransform {
  // x' = a*x + c*y + tx; y' = b*x + d*y + ty.
  float a = 1.0F;
  float b = 0.0F;
  float c = 0.0F;
  float d = 1.0F;
  float tx = 0.0F;
  float ty = 0.0F;
};

namespace detail {

struct ScopeTransform {
  double a = 1.0;
  double b = 0.0;
  double c = 0.0;
  double d = 1.0;
  double tx = 0.0;
  double ty = 0.0;
};

inline ScopeTransform transform_from_command(const plainroot_render_command_v2& command) {
  return {command.uv[0], command.uv[1], command.uv[2], command.uv[3],
          command.base.x, command.base.y};
}

inline ScopeTransform compose(const ScopeTransform& parent,
                        const ScopeTransform& local) {
  return {
      parent.a * local.a + parent.c * local.b,
      parent.b * local.a + parent.d * local.b,
      parent.a * local.c + parent.c * local.d,
      parent.b * local.c + parent.d * local.d,
      parent.a * local.tx + parent.c * local.ty + parent.tx,
      parent.b * local.tx + parent.d * local.ty + parent.ty,
  };
}

inline bool valid_scope_transform(const ScopeTransform& transform) {
  const auto within = [](double value, double maximum) {
    return std::isfinite(value) && std::abs(value) <= maximum;
  };
  return within(transform.a, PLAINROOT_RENDER_MAX_COMPOSED_TRANSFORM_COMPONENT_V2) &&
         within(transform.b, PLAINROOT_RENDER_MAX_COMPOSED_TRANSFORM_COMPONENT_V2) &&
         within(transform.c, PLAINROOT_RENDER_MAX_COMPOSED_TRANSFORM_COMPONENT_V2) &&
         within(transform.d, PLAINROOT_RENDER_MAX_COMPOSED_TRANSFORM_COMPONENT_V2) &&
         within(transform.tx, PLAINROOT_RENDER_MAX_COMPOSED_TRANSFORM_TRANSLATION_V2) &&
         within(transform.ty, PLAINROOT_RENDER_MAX_COMPOSED_TRANSFORM_TRANSLATION_V2);
}

}  // namespace detail

inline CommandV2 make_push_transform(const Command& common,
                                     const AffineTransform& transform) {
  CommandV2 command{};
  command.struct_size = sizeof(command);
  command.base.struct_size = sizeof(command.base);
  command.base.type = PLAINROOT_RENDER_COMMAND_PUSH_TRANSFORM;
  command.base.target_id = common.target_id;
  command.base.user_tag = common.user_tag;
  command.base.x = transform.tx;
  command.base.y = transform.ty;
  command.uv[0] = transform.a;
  command.uv[1] = transform.b;
  command.uv[2] = transform.c;
  command.uv[3] = transform.d;
  return command;
}

inline CommandV2 make_pop_transform(const Command& common) {
  CommandV2 command{};
  command.struct_size = sizeof(command);
  command.base.struct_size = sizeof(command.base);
  command.base.type = PLAINROOT_RENDER_COMMAND_POP_TRANSFORM;
  command.base.target_id = common.target_id;
  command.base.user_tag = common.user_tag;
  return command;
}

enum class PathFillRule : std::uint32_t {
  nonzero = PLAINROOT_RENDER_PATH_FILL_NONZERO,
  even_odd = PLAINROOT_RENDER_PATH_FILL_EVEN_ODD,
};

enum class PathJoin : std::uint32_t {
  miter = PLAINROOT_RENDER_PATH_JOIN_MITER,
  bevel = PLAINROOT_RENDER_PATH_JOIN_BEVEL,
  round = PLAINROOT_RENDER_PATH_JOIN_ROUND,
};

enum class PathCap : std::uint32_t {
  butt = PLAINROOT_RENDER_PATH_CAP_BUTT,
  square = PLAINROOT_RENDER_PATH_CAP_SQUARE,
  round = PLAINROOT_RENDER_PATH_CAP_ROUND,
};

inline bool pack_path_segments(std::span<const PathSegment> segments,
                               std::vector<double>* packed) {
  if (packed == nullptr || segments.size() < 2 ||
      segments.size() > PLAINROOT_RENDER_MAX_PATH_SEGMENTS_V2)
    return false;
  packed->resize(segments.size() * 7);
  for (std::size_t index = 0; index < segments.size(); ++index) {
    const auto offset = index * 7;
    (*packed)[offset] = static_cast<std::uint32_t>(segments[index].verb);
    std::copy(segments[index].coordinates.begin(),
              segments[index].coordinates.end(), packed->begin() + offset + 1);
  }
  return true;
}

inline bool make_path_fill(const Command& common,
                           std::span<const PathSegment> segments,
                           PathFillRule rule, CommandV2* output,
                           std::vector<double>& packed_segments) {
  if (output == nullptr ||
      !pack_path_segments(segments, &packed_segments))
    return false;
  *output = {};
  output->struct_size = sizeof(*output);
  output->base = common;
  output->base.struct_size = sizeof(output->base);
  output->base.type = PLAINROOT_RENDER_COMMAND_PATH_FILL;
  output->base.bar_channel = static_cast<std::uint32_t>(rule);
  output->base.bar_count = static_cast<std::uint32_t>(segments.size());
  output->base.spectrum = packed_segments.data();
  output->base.spectrum_count = static_cast<std::uint32_t>(packed_segments.size());
  return true;
}

inline bool make_path_stroke(const Command& common,
                             std::span<const PathSegment> segments,
                             float stroke_width, PathJoin join, PathCap cap,
                             float miter_limit, CommandV2* output,
                             std::vector<double>& packed_segments) {
  if (output == nullptr || !std::isfinite(stroke_width) || stroke_width <= 0.0F ||
      !std::isfinite(miter_limit) || miter_limit < 1.0F || miter_limit > 10.0F ||
      !pack_path_segments(segments, &packed_segments))
    return false;
  *output = {};
  output->struct_size = sizeof(*output);
  output->base = common;
  output->base.struct_size = sizeof(output->base);
  output->base.type = PLAINROOT_RENDER_COMMAND_PATH_STROKE;
  output->base.corner_radius = stroke_width;
  output->base.bar_channel = static_cast<std::uint32_t>(join);
  output->base.bar_gap = static_cast<float>(cap);
  output->base.bar_count = static_cast<std::uint32_t>(segments.size());
  output->base.spectrum = packed_segments.data();
  output->base.spectrum_count = static_cast<std::uint32_t>(packed_segments.size());
  output->uv[0] = miter_limit;
  return true;
}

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
