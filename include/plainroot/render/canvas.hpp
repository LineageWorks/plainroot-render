/**
 * @file
 * @brief C++ drawing helpers for constructing canvas commands.
 */

#ifndef PLAINROOT_RENDER_CANVAS_HPP
#define PLAINROOT_RENDER_CANVAS_HPP

/* A native C++ recorder for the stable, backend-neutral Render command list.
 * This facade adds no shared-library ABI and has no UI, Lua, Wayland, or
 * graphics-backend dependency. */

#include <plainroot/render/commands.hpp>
#include <plainroot/render/text.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <span>
#include <utility>
#include <vector>

namespace plainroot::render {

struct Color {
  float red = 0.0F;
  float green = 0.0F;
  float blue = 0.0F;
  float alpha = 1.0F;
};

struct Rect {
  double x = 0.0;
  double y = 0.0;
  double width = 0.0;
  double height = 0.0;
};

struct UVRect {
  float left = 0.0F;
  float top = 0.0F;
  float right = 1.0F;
  float bottom = 1.0F;
};

struct Gradient {
  GradientKind kind = GradientKind::linear;
  // Linear gradients use start/end points. Radial gradients use center and
  // radius points. Values are normalized to the destination shape.
  std::array<float, 4> points{0.0F, 0.0F, 1.0F, 0.0F};
  std::span<const GradientStop> stops;
};

class Path final {
 public:
  Path& move_to(Point point) {
    append(PathVerb::move_to, {point.x, point.y, 0.0, 0.0, 0.0, 0.0});
    return *this;
  }

  Path& line_to(Point point) {
    append(PathVerb::line_to, {point.x, point.y, 0.0, 0.0, 0.0, 0.0});
    return *this;
  }

  Path& quadratic_to(Point control, Point end) {
    append(PathVerb::quadratic_to,
           {control.x, control.y, end.x, end.y, 0.0, 0.0});
    return *this;
  }

  Path& cubic_to(Point control1, Point control2, Point end) {
    append(PathVerb::cubic_to,
           {control1.x, control1.y, control2.x, control2.y, end.x, end.y});
    return *this;
  }

  Path& close() {
    append(PathVerb::close, {});
    return *this;
  }

  void clear() noexcept { segments_.clear(); }
  std::span<const PathSegment> segments() const noexcept { return segments_; }

  bool valid() const noexcept {
    if (segments_.size() < 2 ||
        segments_.size() > PLAINROOT_RENDER_MAX_PATH_SEGMENTS_V2)
      return false;
    bool has_contour = false;
    bool contour_has_segment = false;
    bool contour_closed = false;
    bool has_segment = false;
    for (const auto& segment : segments_) {
      const auto coordinates_used = used_coordinates(segment.verb);
      if (coordinates_used == invalid_coordinate_count) return false;
      for (std::size_t i = 0; i < segment.coordinates.size(); ++i) {
        const double value = segment.coordinates[i];
        if (!std::isfinite(value) ||
            (i >= coordinates_used && value != 0.0))
          return false;
      }
      if (segment.verb == PathVerb::move_to) {
        if (has_contour && !contour_has_segment) return false;
        has_contour = true;
        contour_has_segment = false;
        contour_closed = false;
      } else {
        if (!has_contour || contour_closed) return false;
        if (segment.verb == PathVerb::close) {
          if (!contour_has_segment) return false;
          contour_closed = true;
        } else {
          contour_has_segment = true;
          has_segment = true;
        }
      }
    }
    return has_segment && contour_has_segment;
  }

 private:
  static constexpr std::size_t invalid_coordinate_count =
      std::numeric_limits<std::size_t>::max();

  static constexpr std::size_t used_coordinates(PathVerb verb) noexcept {
    switch (verb) {
      case PathVerb::move_to:
      case PathVerb::line_to: return 2;
      case PathVerb::quadratic_to: return 4;
      case PathVerb::cubic_to: return 6;
      case PathVerb::close: return 0;
    }
    return invalid_coordinate_count;
  }

  void append(PathVerb verb, std::array<double, 6> coordinates) {
    segments_.push_back({verb, coordinates});
  }

  std::vector<PathSegment> segments_;
  friend class Canvas2D;
};

enum class CanvasError : std::uint32_t {
  none = 0,
  invalid_command_list,
  invalid_bounds,
  invalid_argument,
  command_rejected,
  scope_limit,
  scope_order,
  unbalanced_scope,
  allocation_failure,
};

class Canvas2D final {
 public:
  static constexpr std::size_t max_scope_depth =
      PLAINROOT_RENDER_MAX_SCOPE_DEPTH_V2;
  static constexpr std::size_t max_clip_scope_depth = 64;

  class Scope final {
   public:
    Scope() noexcept = default;
    ~Scope() { (void)close(); }

    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    Scope(Scope&& other) noexcept
        : canvas_(std::exchange(other.canvas_, nullptr)),
          id_(std::exchange(other.id_, 0)) {}
    Scope& operator=(Scope&& other) noexcept {
      if (this == &other) return *this;
      if (!close()) return *this;
      canvas_ = std::exchange(other.canvas_, nullptr);
      id_ = std::exchange(other.id_, 0);
      return *this;
    }

    explicit operator bool() const noexcept { return canvas_ != nullptr; }
    bool close() noexcept {
      if (canvas_ == nullptr) return true;
      if (!canvas_->close_scope(id_)) return false;
      canvas_ = nullptr;
      id_ = 0;
      return true;
    }

   private:
    Scope(Canvas2D* canvas, std::uint64_t id) noexcept
        : canvas_(canvas), id_(id) {}
    Canvas2D* canvas_ = nullptr;
    std::uint64_t id_ = 0;
    friend class Canvas2D;
  };

  // The command list is borrowed and must outlive this recorder and all of its
  // scopes. `bounds` and clip rectangles use target-local logical coordinates.
  explicit Canvas2D(plainroot_render_command_list_v2* commands, Rect bounds,
                    std::uint64_t target_id = 0,
                    void* user_tag = nullptr) noexcept
      : commands_(commands), bounds_(bounds), target_id_(target_id),
        user_tag_(user_tag), active_clip_(bounds) {
    if (commands_ == nullptr) {
      error_ = CanvasError::invalid_command_list;
    } else if (!valid_rect(bounds_, true)) {
      error_ = CanvasError::invalid_bounds;
    }
  }

  explicit Canvas2D(CommandListV2& commands, Rect bounds,
                    std::uint64_t target_id = 0,
                    void* user_tag = nullptr) noexcept
      : Canvas2D(commands.native_handle(), bounds, target_id, user_tag) {}

  Canvas2D(const Canvas2D&) = delete;
  Canvas2D& operator=(const Canvas2D&) = delete;
  Canvas2D(Canvas2D&&) = delete;
  Canvas2D& operator=(Canvas2D&&) = delete;

  bool ok() const noexcept { return error_ == CanvasError::none; }
  CanvasError error() const noexcept { return error_; }
  Rect bounds() const noexcept { return bounds_; }
  std::size_t scope_depth() const noexcept { return scope_depth_; }

  // Call once after all scopes have been destroyed. Errors are sticky so an
  // application can report the first failed operation after callback return.
  bool finish() noexcept {
    if (scope_depth_ != 0) fail(CanvasError::unbalanced_scope);
    return ok();
  }

  bool fill_rect(Rect rect, Color color, float corner_radius = 0.0F) noexcept {
    if (!ready() || !valid_rect(rect, false) || !valid_color(color) ||
        !std::isfinite(corner_radius) || corner_radius < 0.0F ||
        (rect.width > 0.0 && rect.height > 0.0 &&
         corner_radius > std::min(rect.width, rect.height) * 0.5))
      return fail(CanvasError::invalid_argument);
    if (rect.width == 0.0 || rect.height == 0.0 || empty_clip()) return true;
    auto command = make_command(PLAINROOT_RENDER_COMMAND_RECTANGLE, color);
    if (!set_rect(&command.base, rect))
      return fail(CanvasError::invalid_argument);
    command.base.corner_radius = corner_radius;
    return emit_draw(command);
  }

  bool fill_ellipse(Rect rect, Color color) noexcept {
    if (!ready() || !valid_rect(rect, false) || !valid_color(color))
      return fail(CanvasError::invalid_argument);
    if (rect.width == 0.0 || rect.height == 0.0 || empty_clip()) return true;
    auto command = make_command(PLAINROOT_RENDER_COMMAND_ELLIPSE, color);
    if (!set_rect(&command.base, rect))
      return fail(CanvasError::invalid_argument);
    return emit_draw(command);
  }

  bool fill_gradient_rect(Rect rect, const Gradient& gradient) noexcept {
    return fill_gradient(rect, gradient, GradientShape::rectangle);
  }

  bool fill_gradient_ellipse(Rect rect, const Gradient& gradient) noexcept {
    return fill_gradient(rect, gradient, GradientShape::ellipse);
  }

  bool fill_convex_polygon(std::span<const Point> points, Color color) noexcept {
    if (!ready() || !valid_color(color) || points.size() < 3 ||
        points.size() > 64)
      return fail(CanvasError::invalid_argument);
    Rect rect{};
    if (!point_bounds(points, &rect))
      return fail(CanvasError::invalid_argument);
    if (rect.width == 0.0 || rect.height == 0.0 || empty_clip()) return true;
    auto common = make_command(PLAINROOT_RENDER_COMMAND_CONVEX_POLYGON, color).base;
    if (!set_enclosing_rect(&common, rect))
      return fail(CanvasError::invalid_argument);
    std::vector<double> packed;
    CommandV2 command{};
    try {
      if (!make_convex_polygon(common, points, &command, packed))
        return fail(CanvasError::invalid_argument);
    } catch (...) {
      return fail(CanvasError::allocation_failure);
    }
    return emit_draw(command);
  }

  bool fill_path(const Path& path, Color color,
                 PathFillRule rule = PathFillRule::nonzero) noexcept {
    if (!ready() || !path.valid() || !valid_color(color) ||
        (rule != PathFillRule::nonzero && rule != PathFillRule::even_odd))
      return fail(CanvasError::invalid_argument);
    return emit_path(path, color, false, 0.0F, PathJoin::miter,
                     PathCap::butt, 4.0F, rule);
  }

  bool stroke_path(const Path& path, Color color, float width,
                   PathJoin join = PathJoin::round,
                   PathCap cap = PathCap::round,
                   float miter_limit = 4.0F) noexcept {
    if (!ready() || !path.valid() || !valid_color(color) ||
        !std::isfinite(width) || width <= 0.0F || width > 4096.0F ||
        !valid_join(join) || !valid_cap(cap) ||
        !std::isfinite(miter_limit) || miter_limit < 1.0F ||
        miter_limit > 10.0F)
      return fail(CanvasError::invalid_argument);
    return emit_path(path, color, true, width, join, cap, miter_limit,
                     PathFillRule::nonzero);
  }

  bool stroke_line(Point from, Point to, Color color, float width,
                   PathCap cap = PathCap::round) noexcept {
    if (!finite_point(from) || !finite_point(to) ||
        (from.x == to.x && from.y == to.y))
      return fail(CanvasError::invalid_argument);
    Path path;
    try {
      path.move_to(from).line_to(to);
    } catch (...) {
      return fail(CanvasError::allocation_failure);
    }
    return stroke_path(path, color, width, PathJoin::round, cap);
  }

  bool stroke_polyline(std::span<const PolylinePoint> points,
                       float width) noexcept {
    if (!ready() || !std::isfinite(width) || width <= 0.0F || width > 4096.0F ||
        points.size() < 2 || points.size() > 4096)
      return fail(CanvasError::invalid_argument);
    Rect rect{};
    if (!polyline_bounds(points, width, &rect))
      return fail(CanvasError::invalid_argument);
    for (const auto& point : points)
      for (float component : point.color)
        if (!std::isfinite(component) || component < 0.0F || component > 1.0F)
          return fail(CanvasError::invalid_argument);
    if (empty_clip()) return true;

    auto common = make_command(PLAINROOT_RENDER_COMMAND_POLYLINE, {}).base;
    if (!set_enclosing_rect(&common, rect))
      return fail(CanvasError::invalid_argument);
    common.corner_radius = width;
    std::vector<PolylinePoint> local;
    std::vector<double> packed;
    CommandV2 command{};
    try {
      local.assign(points.begin(), points.end());
      for (auto& point : local) {
        point.x -= common.x;
        point.y -= common.y;
      }
      if (!make_polyline(common, width, local, &command, packed))
        return fail(CanvasError::invalid_argument);
    } catch (...) {
      return fail(CanvasError::allocation_failure);
    }
    return emit_draw(command);
  }

  bool stroke_arc(Rect circle_bounds, const ArcPayload& arc,
                  Color color) noexcept {
    if (!ready() || !valid_rect(circle_bounds, false) ||
        circle_bounds.width == 0.0 || circle_bounds.height == 0.0 ||
        !valid_color(color))
      return fail(CanvasError::invalid_argument);
    if (empty_clip()) return true;
    auto common = make_command(PLAINROOT_RENDER_COMMAND_ARC, color).base;
    if (!set_rect(&common, circle_bounds))
      return fail(CanvasError::invalid_argument);
    auto command = make_arc(common, arc);
    return emit_draw(command);
  }

  bool draw_wavy_line(Rect rect, Color color,
                      const WavyLinePayload& wave) noexcept {
    if (!ready() || !valid_rect(rect, false) || rect.width == 0.0 ||
        rect.height == 0.0 || !valid_color(color))
      return fail(CanvasError::invalid_argument);
    if (empty_clip()) return true;
    auto common = make_command(PLAINROOT_RENDER_COMMAND_WAVY_LINE, color).base;
    if (!set_rect(&common, rect))
      return fail(CanvasError::invalid_argument);
    return emit_draw(make_wavy_line(common, wave));
  }

  // The layout is retained by Render when the command is appended. The caller
  // may release its reference after this call succeeds.
  bool draw_text_layout(plainroot_render_text_layout* layout, Point baseline,
                        Color color) noexcept {
    if (!ready() || layout == nullptr || !finite_point(baseline) ||
        !valid_color(color))
      return fail(CanvasError::invalid_argument);
    if (empty_clip()) return true;
    auto command = make_command(PLAINROOT_RENDER_COMMAND_TEXT_LAYOUT, color);
    command.base.x = static_cast<float>(baseline.x);
    command.base.y = static_cast<float>(baseline.y);
    command.layout = layout;
    return emit_draw(command);
  }

  // The image id is borrowed from the renderer that will submit this list.
  // Keep that renderer resource alive through completion of every referencing
  // frame; the command list does not own the image itself.
  bool draw_image(plainroot_render_image_id image_id, Rect rect,
                  Color tint = {1.0F, 1.0F, 1.0F, 1.0F},
                  UVRect uv = {}) noexcept {
    if (!ready() || image_id == 0 || !valid_rect(rect, false) ||
        rect.width == 0.0 || rect.height == 0.0 || !valid_color(tint) ||
        !valid_uv(uv))
      return fail(CanvasError::invalid_argument);
    if (empty_clip()) return true;
    auto command = make_command(PLAINROOT_RENDER_COMMAND_IMAGE, tint);
    if (!set_rect(&command.base, rect))
      return fail(CanvasError::invalid_argument);
    command.image_id = image_id;
    command.uv[0] = uv.left;
    command.uv[1] = uv.top;
    command.uv[2] = uv.right;
    command.uv[3] = uv.bottom;
    return emit_draw(command);
  }

  Scope push_transform(const AffineTransform& transform) noexcept {
    if (!ready() || render_scope_depth_ >= max_scope_depth ||
        scope_depth_ >= scopes_.size()) {
      fail(CanvasError::scope_limit);
      return {};
    }
    auto command = make_push_transform(route_command(), transform);
    const auto next = detail::compose(current_transform_, detail::transform_from_command(command));
    if (!plainroot_render_command_v2_validate(&command) || !detail::valid_scope_transform(next)) {
      fail(CanvasError::invalid_argument);
      return {};
    }
    if (!emit_raw(command))
      return {};
    const auto id = next_scope_id_++;
    scopes_[scope_depth_++] = {id, ScopeKind::transform, active_clip_, true, current_transform_};
    current_transform_ = next;
    ++render_scope_depth_;
    return Scope(this, id);
  }

  Scope push_layer(Point translation = {}, float opacity = 1.0F) noexcept {
    if (!ready() || !finite_point(translation) ||
        !std::isfinite(opacity) || opacity < 0.0F || opacity > 1.0F) {
      fail(CanvasError::invalid_argument);
      return {};
    }
    if (render_scope_depth_ >= max_scope_depth || scope_depth_ >= scopes_.size()) {
      fail(CanvasError::scope_limit);
      return {};
    }
    auto command = make_command(PLAINROOT_RENDER_COMMAND_PUSH_LAYER,
                                {0.0F, 0.0F, 0.0F, opacity});
    command.base.x = static_cast<float>(translation.x);
    command.base.y = static_cast<float>(translation.y);
    if (!empty_clip()) apply_clip(&command.base);
    if (!plainroot_render_command_v2_validate(&command)) {
      fail(CanvasError::invalid_argument);
      return {};
    }
    if (!emit_raw(command))
      return {};
    const auto id = next_scope_id_++;
    scopes_[scope_depth_++] = {id, ScopeKind::layer, active_clip_, true};
    ++render_scope_depth_;
    return Scope(this, id);
  }

  Scope push_clip(Rect clip) noexcept {
    if (!ready() || !valid_rect(clip, true)) {
      fail(CanvasError::invalid_argument);
      return {};
    }
    if (clip_scope_depth_ >= max_clip_scope_depth ||
        scope_depth_ >= scopes_.size()) {
      fail(CanvasError::scope_limit);
      return {};
    }
    const auto id = next_scope_id_++;
    scopes_[scope_depth_++] = {id, ScopeKind::clip, active_clip_, false};
    active_clip_ = intersect(active_clip_, clip);
    ++clip_scope_depth_;
    return Scope(this, id);
  }

 private:
  enum class ScopeKind : std::uint8_t { clip, transform, layer };
  struct ScopeEntry {
    std::uint64_t id = 0;
    ScopeKind kind = ScopeKind::clip;
    Rect previous_clip{};
    bool emitted = false;
    detail::ScopeTransform previous_transform{};
  };

  static constexpr std::size_t max_total_scope_depth =
      max_clip_scope_depth + max_scope_depth;

  bool ready() noexcept {
    if (error_ != CanvasError::none) return false;
    if (commands_ == nullptr) return fail(CanvasError::invalid_command_list);
    return true;
  }

  bool fail(CanvasError error) noexcept {
    if (error_ == CanvasError::none) error_ = error;
    return false;
  }

  bool emit_raw(const CommandV2& command) noexcept {
    if (commands_ == nullptr)
      return fail(CanvasError::invalid_command_list);
    if (!plainroot_render_command_v2_validate(&command))
      return fail(CanvasError::invalid_argument);
    if (!plainroot_render_command_list_v2_emit(commands_, &command))
      return fail(CanvasError::command_rejected);
    return true;
  }

  bool emit_draw(const CommandV2& command) noexcept {
    if (error_ != CanvasError::none) return false;
    return emit_raw(command);
  }

  bool close_scope(std::uint64_t id) noexcept {
    if (scope_depth_ == 0 || scopes_[scope_depth_ - 1].id != id)
      return fail(CanvasError::scope_order);
    const auto entry = scopes_[scope_depth_ - 1];
    bool closed = true;
    if (entry.kind == ScopeKind::clip) {
      active_clip_ = entry.previous_clip;
      --clip_scope_depth_;
    } else {
      CommandV2 command{};
      command.struct_size = sizeof(command);
      command.base.struct_size = sizeof(command.base);
      command.base.type = entry.kind == ScopeKind::layer
                              ? PLAINROOT_RENDER_COMMAND_POP_LAYER
                              : PLAINROOT_RENDER_COMMAND_POP_TRANSFORM;
      command.base.target_id = target_id_;
      command.base.user_tag = user_tag_;
      closed = plainroot_render_command_list_v2_emit(commands_, &command) != 0;
      if (!closed) {
        fail(CanvasError::command_rejected);
        return false;
      }
      if (entry.kind == ScopeKind::transform) current_transform_ = entry.previous_transform;
      --render_scope_depth_;
    }
    --scope_depth_;
    return true;
  }

  Command route_command() const noexcept {
    Command command{};
    command.struct_size = sizeof(command);
    command.target_id = target_id_;
    command.user_tag = user_tag_;
    return command;
  }

  CommandV2 make_command(std::uint32_t type, Color color) const noexcept {
    CommandV2 command{};
    command.struct_size = sizeof(command);
    command.base = route_command();
    command.base.type = type;
    command.base.color[0] = color.red;
    command.base.color[1] = color.green;
    command.base.color[2] = color.blue;
    command.base.color[3] = color.alpha;
    if (!empty_clip()) apply_clip(&command.base);
    return command;
  }

  static bool valid_rect(Rect rect, bool allow_empty) noexcept {
    return std::isfinite(rect.x) && std::isfinite(rect.y) &&
           std::isfinite(rect.width) && std::isfinite(rect.height) &&
           (allow_empty ? rect.width >= 0.0 && rect.height >= 0.0
                        : rect.width > 0.0 && rect.height > 0.0) &&
           std::isfinite(rect.x + rect.width) &&
           std::isfinite(rect.y + rect.height) &&
           fits_float(rect.x + rect.width) &&
           fits_float(rect.y + rect.height) &&
           fits_float(rect.x) && fits_float(rect.y) &&
           fits_float(rect.width) && fits_float(rect.height);
  }

  static bool fits_float(double value) noexcept {
    return std::isfinite(value) &&
           std::abs(value) <= std::numeric_limits<float>::max();
  }

  static bool valid_color(Color color) noexcept {
    const float channels[] = {color.red, color.green, color.blue, color.alpha};
    return std::all_of(std::begin(channels), std::end(channels),
                       [](float channel) {
                         return std::isfinite(channel) && channel >= 0.0F &&
                                channel <= 1.0F;
                       });
  }

  static bool finite_point(Point point) noexcept {
    return fits_float(point.x) && fits_float(point.y);
  }

  static bool valid_uv(UVRect uv) noexcept {
    return std::isfinite(uv.left) && std::isfinite(uv.top) &&
           std::isfinite(uv.right) && std::isfinite(uv.bottom) &&
           uv.left >= 0.0F && uv.top >= 0.0F && uv.right <= 1.0F &&
           uv.bottom <= 1.0F && uv.right > uv.left && uv.bottom > uv.top;
  }

  static bool valid_join(PathJoin join) noexcept {
    return join == PathJoin::miter || join == PathJoin::bevel ||
           join == PathJoin::round;
  }

  static bool valid_cap(PathCap cap) noexcept {
    return cap == PathCap::butt || cap == PathCap::square ||
           cap == PathCap::round;
  }

  static Rect intersect(Rect left, Rect right) noexcept {
    const double x = std::max(left.x, right.x);
    const double y = std::max(left.y, right.y);
    const double right_edge = std::min(left.x + left.width,
                                       right.x + right.width);
    const double bottom_edge = std::min(left.y + left.height,
                                        right.y + right.height);
    return {x, y, std::max(0.0, right_edge - x),
            std::max(0.0, bottom_edge - y)};
  }

  static bool rect_has_area(Rect rect) noexcept {
    return rect.width > 0.0 && rect.height > 0.0;
  }

  bool empty_clip() const noexcept { return !rect_has_area(active_clip_); }

  void apply_clip(Command* command) const noexcept {
    if (command == nullptr || empty_clip()) return;
    command->has_clip = 1;
    command->clip_x = static_cast<float>(active_clip_.x);
    command->clip_y = static_cast<float>(active_clip_.y);
    command->clip_width = static_cast<float>(active_clip_.width);
    command->clip_height = static_cast<float>(active_clip_.height);
  }

  static bool set_rect(Command* command, Rect rect) noexcept {
    if (command == nullptr || !valid_rect(rect, false)) return false;
    command->x = static_cast<float>(rect.x);
    command->y = static_cast<float>(rect.y);
    command->width = static_cast<float>(rect.width);
    command->height = static_cast<float>(rect.height);
    return std::isfinite(command->x + command->width) &&
           std::isfinite(command->y + command->height);
  }

  static float round_down_to_float(double value) noexcept {
    float converted = static_cast<float>(value);
    if (static_cast<double>(converted) > value)
      converted = std::nextafter(converted,
                                 -std::numeric_limits<float>::infinity());
    return converted;
  }

  static float round_up_to_float(double value) noexcept {
    float converted = static_cast<float>(value);
    if (static_cast<double>(converted) < value)
      converted = std::nextafter(converted,
                                 std::numeric_limits<float>::infinity());
    return converted;
  }

  static bool set_enclosing_rect(Command* command, Rect rect) noexcept {
    if (command == nullptr || !valid_rect(rect, false)) return false;
    const double right = rect.x + rect.width;
    const double bottom = rect.y + rect.height;
    command->x = round_down_to_float(rect.x);
    command->y = round_down_to_float(rect.y);
    command->width = round_up_to_float(right - command->x);
    command->height = round_up_to_float(bottom - command->y);
    return std::isfinite(command->x) && std::isfinite(command->y) &&
           std::isfinite(command->width) && std::isfinite(command->height) &&
           command->width > 0.0F && command->height > 0.0F &&
           std::isfinite(command->x + command->width) &&
           std::isfinite(command->y + command->height);
  }

  bool fill_gradient(Rect rect, const Gradient& gradient,
                     GradientShape shape) noexcept {
    if (!ready() || !valid_rect(rect, false) ||
        gradient.stops.size() < 2 || gradient.stops.size() > 4 ||
        (gradient.kind != GradientKind::linear &&
         gradient.kind != GradientKind::radial))
      return fail(CanvasError::invalid_argument);
    for (float point : gradient.points)
      if (!std::isfinite(point) || point < 0.0F || point > 1.0F)
        return fail(CanvasError::invalid_argument);
    for (const auto& stop : gradient.stops)
      if (!valid_color({stop.color[0], stop.color[1], stop.color[2],
                        stop.color[3]}) ||
          !std::isfinite(stop.offset) || stop.offset < 0.0 ||
          stop.offset > 1.0)
        return fail(CanvasError::invalid_argument);
    if ((gradient.kind == GradientKind::linear &&
         gradient.points[0] == gradient.points[2] &&
         gradient.points[1] == gradient.points[3]) ||
        (gradient.kind == GradientKind::radial &&
         gradient.points[0] == gradient.points[2] &&
         gradient.points[1] == gradient.points[3]))
      return fail(CanvasError::invalid_argument);
    for (std::size_t index = 1; index < gradient.stops.size(); ++index)
      if (gradient.stops[index].offset < gradient.stops[index - 1].offset)
        return fail(CanvasError::invalid_argument);
    if (empty_clip()) return true;
    auto common = make_command(
        shape == GradientShape::ellipse
            ? PLAINROOT_RENDER_COMMAND_GRADIENT_ELLIPSE
            : PLAINROOT_RENDER_COMMAND_GRADIENT_RECTANGLE,
        {1.0F, 1.0F, 1.0F, 1.0F}).base;
    if (!set_rect(&common, rect))
      return fail(CanvasError::invalid_argument);
    std::array<double, 20> packed{};
    CommandV2 command{};
    GradientPayload payload{gradient.kind, gradient.points, gradient.stops};
    if (!make_gradient(common, shape, payload, &command, packed))
      return fail(CanvasError::invalid_argument);
    return emit_draw(command);
  }

  bool emit_path(const Path& path, Color color, bool stroke, float width,
                 PathJoin join, PathCap cap, float miter_limit,
                 PathFillRule rule) noexcept {
    if (empty_clip()) return true;
    Rect path_bounds{};
    double min_x = std::numeric_limits<double>::infinity();
    double min_y = std::numeric_limits<double>::infinity();
    double max_x = -std::numeric_limits<double>::infinity();
    double max_y = -std::numeric_limits<double>::infinity();
    for (const auto& segment : path.segments_) {
      const auto count = Path::used_coordinates(segment.verb);
      for (std::size_t index = 0; index < count; index += 2) {
        min_x = std::min(min_x, segment.coordinates[index]);
        min_y = std::min(min_y, segment.coordinates[index + 1]);
        max_x = std::max(max_x, segment.coordinates[index]);
        max_y = std::max(max_y, segment.coordinates[index + 1]);
      }
    }
    const double padding = stroke ? static_cast<double>(width) * 0.5 : 0.0;
    const double origin_x = min_x - padding;
    const double origin_y = min_y - padding;
    path_bounds = {origin_x, origin_y,
                   max_x - min_x + padding * 2.0,
                   max_y - min_y + padding * 2.0};
    if (!valid_rect(path_bounds, false) || path_bounds.width == 0.0 ||
        path_bounds.height == 0.0)
      return fail(CanvasError::invalid_argument);

    auto common = make_command(
        stroke ? PLAINROOT_RENDER_COMMAND_PATH_STROKE
               : PLAINROOT_RENDER_COMMAND_PATH_FILL,
        color).base;
    if (!set_enclosing_rect(&common, path_bounds))
      return fail(CanvasError::invalid_argument);
    std::vector<PathSegment> local;
    std::vector<double> packed;
    CommandV2 command{};
    try {
      local.assign(path.segments_.begin(), path.segments_.end());
      for (auto& segment : local) {
        const auto count = Path::used_coordinates(segment.verb);
        for (std::size_t index = 0; index < count; index += 2) {
          segment.coordinates[index] -= common.x;
          segment.coordinates[index + 1] -= common.y;
        }
      }
      const bool built = stroke
          ? make_path_stroke(common, local, width, join, cap, miter_limit,
                             &command, packed)
          : make_path_fill(common, local, rule, &command, packed);
      if (!built) return fail(CanvasError::invalid_argument);
    } catch (...) {
      return fail(CanvasError::allocation_failure);
    }
    return emit_draw(command);
  }

  static bool point_bounds(std::span<const Point> points, Rect* rect) noexcept {
    if (rect == nullptr || points.empty()) return false;
    double min_x = std::numeric_limits<double>::infinity();
    double min_y = std::numeric_limits<double>::infinity();
    double max_x = -std::numeric_limits<double>::infinity();
    double max_y = -std::numeric_limits<double>::infinity();
    for (const auto& point : points) {
      if (!finite_point(point)) return false;
      min_x = std::min(min_x, point.x);
      min_y = std::min(min_y, point.y);
      max_x = std::max(max_x, point.x);
      max_y = std::max(max_y, point.y);
    }
    *rect = {min_x, min_y, max_x - min_x, max_y - min_y};
    return valid_rect(*rect, false);
  }

  static bool polyline_bounds(std::span<const PolylinePoint> points,
                              float stroke_width, Rect* rect) noexcept {
    if (rect == nullptr || points.size() < 2) return false;
    double min_x = std::numeric_limits<double>::infinity();
    double min_y = std::numeric_limits<double>::infinity();
    double max_x = -std::numeric_limits<double>::infinity();
    double max_y = -std::numeric_limits<double>::infinity();
    for (const auto& point : points) {
      if (!finite_point({point.x, point.y})) return false;
      min_x = std::min(min_x, point.x);
      min_y = std::min(min_y, point.y);
      max_x = std::max(max_x, point.x);
      max_y = std::max(max_y, point.y);
    }
    const double padding = static_cast<double>(stroke_width) * 0.5;
    *rect = {min_x - padding, min_y - padding,
             max_x - min_x + padding * 2.0,
             max_y - min_y + padding * 2.0};
    return valid_rect(*rect, false);
  }

  plainroot_render_command_list_v2* commands_ = nullptr;
  Rect bounds_{};
  std::uint64_t target_id_ = 0;
  void* user_tag_ = nullptr;
  Rect active_clip_{};
  detail::ScopeTransform current_transform_{};
  std::array<ScopeEntry, max_total_scope_depth> scopes_{};
  std::size_t scope_depth_ = 0;
  std::size_t render_scope_depth_ = 0;
  std::size_t clip_scope_depth_ = 0;
  std::uint64_t next_scope_id_ = 1;
  CanvasError error_ = CanvasError::none;
};

}  // namespace plainroot::render

#endif
