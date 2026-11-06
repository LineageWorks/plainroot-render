#include <plainroot/render/render.h>
#include <plainroot/render/text.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

struct OwnedCommand {
  plainroot_render_command_v1 value{};
  std::string text;
  std::vector<double> spectrum;
};

struct OwnedCommandV2 {
  plainroot_render_command_v2 value{};
  std::string text;
  std::vector<double> spectrum;
  plainroot_render_text_layout *layout = nullptr;
  ~OwnedCommandV2() { plainroot_render_text_layout_destroy(layout); }
  OwnedCommandV2() = default;
  OwnedCommandV2(OwnedCommandV2&& other) noexcept
      : value(other.value), text(std::move(other.text)),
        spectrum(std::move(other.spectrum)),
        layout(std::exchange(other.layout, nullptr)) {}
  OwnedCommandV2& operator=(OwnedCommandV2&& other) noexcept {
    if (this == &other) return *this;
    plainroot_render_text_layout_destroy(layout);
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

struct AffineTransform {
  double a = 1.0;
  double b = 0.0;
  double c = 0.0;
  double d = 1.0;
  double tx = 0.0;
  double ty = 0.0;
};

AffineTransform transform_from_command(const plainroot_render_command_v2& command) {
  return {command.uv[0], command.uv[1], command.uv[2], command.uv[3],
          command.base.x, command.base.y};
}

AffineTransform compose(const AffineTransform& parent,
                        const AffineTransform& local) {
  return {
      parent.a * local.a + parent.c * local.b,
      parent.b * local.a + parent.d * local.b,
      parent.a * local.c + parent.c * local.d,
      parent.b * local.c + parent.d * local.d,
      parent.a * local.tx + parent.c * local.ty + parent.tx,
      parent.b * local.tx + parent.d * local.ty + parent.ty,
  };
}

bool valid_scope_transform(const AffineTransform& transform) {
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

bool valid_convex_polygon(const plainroot_render_command_v1& base) {
  if (!finite_rect(base.x, base.y, base.width, base.height) ||
      !std::isfinite(base.x + base.width) ||
      !std::isfinite(base.y + base.height) ||
      base.bar_count < 3 || base.bar_count > 64 || base.spectrum == nullptr ||
      base.spectrum_count != base.bar_count * 2 ||
      (base.has_clip != 0 &&
       !finite_rect(base.clip_x, base.clip_y, base.clip_width,
                    base.clip_height)))
    return false;
  if (!std::all_of(std::begin(base.color), std::end(base.color),
                   [](float value) {
                     return std::isfinite(value) && value >= 0.0F &&
                            value <= 1.0F;
                   }))
    return false;

  double signed_area = 0.0;
  for (uint32_t index = 0; index < base.bar_count; ++index) {
    const uint32_t next = (index + 1) % base.bar_count;
    const double x0 = base.spectrum[index * 2];
    const double y0 = base.spectrum[index * 2 + 1];
    const double x1 = base.spectrum[next * 2];
    const double y1 = base.spectrum[next * 2 + 1];
    if (!std::isfinite(x0) || !std::isfinite(y0) ||
        x0 < base.x || x0 > base.x + base.width ||
        y0 < base.y || y0 > base.y + base.height ||
        (x0 == x1 && y0 == y1))
      return false;
    for (uint32_t previous = 0; previous < index; ++previous)
      if (x0 == base.spectrum[previous * 2] &&
          y0 == base.spectrum[previous * 2 + 1])
        return false;
    signed_area += x0 * y1 - y0 * x1;
  }
  if (!std::isfinite(signed_area) || signed_area == 0.0) return false;
  for (uint32_t edge = 0; edge < base.bar_count; ++edge) {
    const uint32_t next = (edge + 1) % base.bar_count;
    const double x0 = base.spectrum[edge * 2];
    const double y0 = base.spectrum[edge * 2 + 1];
    const double dx = base.spectrum[next * 2] - x0;
    const double dy = base.spectrum[next * 2 + 1] - y0;
    for (uint32_t point = 0; point < base.bar_count; ++point) {
      const double px = base.spectrum[point * 2] - x0;
      const double py = base.spectrum[point * 2 + 1] - y0;
      const double cross = dx * py - dy * px;
      if ((signed_area > 0.0 && cross < 0.0) ||
          (signed_area < 0.0 && cross > 0.0))
        return false;
    }
  }
  return true;
}

bool valid_text(const char *text) {
  if (text == nullptr || text[0] == '\0') return false;
  size_t length = 0;
  while (length <= 4096 && text[length] != '\0') ++length;
  return length <= 4096;
}

bool equal_command_v1(const plainroot_render_command_v1& left,
                      const plainroot_render_command_v1& right) {
  const std::string_view left_text = left.text != nullptr ? left.text : "";
  const std::string_view right_text = right.text != nullptr ? right.text : "";
  if (left.type != right.type || left.target_id != right.target_id ||
      left.user_tag != right.user_tag ||
      !std::equal(std::begin(left.color), std::end(left.color),
                  std::begin(right.color)) ||
      left.x != right.x || left.y != right.y || left.width != right.width ||
      left.height != right.height || left_text != right_text ||
      left.font_size != right.font_size || left.has_clip != right.has_clip ||
      left.clip_x != right.clip_x || left.clip_y != right.clip_y ||
      left.clip_width != right.clip_width || left.clip_height != right.clip_height ||
      left.bar_count != right.bar_count || left.bar_channel != right.bar_channel ||
      left.bar_gap != right.bar_gap || left.corner_radius != right.corner_radius ||
      left.spectrum_count != right.spectrum_count)
    return false;
  if (left.spectrum_count == 0) return true;
  return left.spectrum != nullptr && right.spectrum != nullptr &&
         std::equal(left.spectrum, left.spectrum + left.spectrum_count,
                    right.spectrum);
}

bool valid_command(const plainroot_render_command_v1 &command) {
  if (command.struct_size < sizeof(plainroot_render_command_v1)) return false;
  if (command.type != PLAINROOT_RENDER_COMMAND_CLEAR_COLOR &&
      command.type != PLAINROOT_RENDER_COMMAND_RECTANGLE &&
      command.type != PLAINROOT_RENDER_COMMAND_ELLIPSE &&
      command.type != PLAINROOT_RENDER_COMMAND_TEXT &&
      command.type != PLAINROOT_RENDER_COMMAND_SPECTRUM_BARS)
    return false;
  if (!std::all_of(std::begin(command.color), std::end(command.color),
                   [](float value) {
                     return std::isfinite(value) && value >= 0.0F &&
                            value <= 1.0F;
                   }))
    return false;
  if ((command.type == PLAINROOT_RENDER_COMMAND_RECTANGLE ||
       command.type == PLAINROOT_RENDER_COMMAND_ELLIPSE) &&
      (!finite_rect(command.x, command.y, command.width, command.height) ||
       !std::isfinite(command.corner_radius) || command.corner_radius < 0.0F))
    return false;
  if (command.type == PLAINROOT_RENDER_COMMAND_SPECTRUM_BARS &&
      (!finite_rect(command.x, command.y, command.width, command.height) ||
       command.bar_count == 0 || command.spectrum == nullptr ||
       command.spectrum_count < command.bar_count ||
       !std::isfinite(command.bar_gap) || command.bar_gap < 0.0F ||
       !std::isfinite(command.corner_radius) || command.corner_radius < 0.0F))
    return false;
  if (command.type == PLAINROOT_RENDER_COMMAND_TEXT &&
      (!valid_text(command.text) ||
       !std::isfinite(command.x) || !std::isfinite(command.y) ||
       !std::isfinite(command.font_size) || command.font_size < 1.0F ||
       command.font_size > 512.0F))
    return false;
  if (command.has_clip != 0 &&
      !finite_rect(command.clip_x, command.clip_y, command.clip_width,
                   command.clip_height))
    return false;
  if (command.type == PLAINROOT_RENDER_COMMAND_SPECTRUM_BARS) {
    for (uint32_t index = 0; index < command.bar_count; ++index)
      if (!std::isfinite(command.spectrum[index]) ||
          command.spectrum[index] < 0.0)
        return false;
  }
  return true;
}

bool valid_path_command(const plainroot_render_command_v2& command,
                        bool fill) {
  const auto& base = command.base;
  if (command.image_id != 0 || command.layout != nullptr ||
      base.text != nullptr ||
      !finite_rect(base.x, base.y, base.width, base.height) ||
      !std::isfinite(base.x + base.width) ||
      !std::isfinite(base.y + base.height) ||
      base.bar_count < 2 ||
      base.bar_count > PLAINROOT_RENDER_MAX_PATH_SEGMENTS_V2 ||
      base.spectrum == nullptr || base.spectrum_count != base.bar_count * 7 ||
      (base.has_clip != 0 &&
       !finite_rect(base.clip_x, base.clip_y, base.clip_width,
                    base.clip_height)) ||
      !std::all_of(std::begin(base.color), std::end(base.color),
                   [](float value) {
                     return std::isfinite(value) && value >= 0.0F &&
                            value <= 1.0F;
                   }))
    return false;
  if (fill) {
    if ((base.bar_channel != PLAINROOT_RENDER_PATH_FILL_NONZERO &&
         base.bar_channel != PLAINROOT_RENDER_PATH_FILL_EVEN_ODD) ||
        base.corner_radius != 0.0F || base.bar_gap != 0.0F ||
        std::any_of(std::begin(command.uv), std::end(command.uv),
                    [](float value) { return value != 0.0F; }))
      return false;
  } else if (base.corner_radius <= 0.0F || base.corner_radius > 4096.0F ||
             base.bar_channel < PLAINROOT_RENDER_PATH_JOIN_MITER ||
             base.bar_channel > PLAINROOT_RENDER_PATH_JOIN_ROUND ||
             base.bar_gap < static_cast<float>(PLAINROOT_RENDER_PATH_CAP_BUTT) ||
             base.bar_gap > static_cast<float>(PLAINROOT_RENDER_PATH_CAP_ROUND) ||
             std::floor(base.bar_gap) != base.bar_gap ||
             !std::isfinite(command.uv[0]) || command.uv[0] < 1.0F ||
             command.uv[0] > 10.0F || command.uv[1] != 0.0F ||
             command.uv[2] != 0.0F || command.uv[3] != 0.0F) {
    return false;
  }

  bool has_contour = false;
  bool contour_has_segment = false;
  bool contour_closed = false;
  bool has_segment = false;
  for (uint32_t index = 0; index < base.bar_count; ++index) {
    const std::size_t offset = static_cast<std::size_t>(index) * 7;
    const double verb_value = base.spectrum[offset];
    if (!std::isfinite(verb_value) || std::floor(verb_value) != verb_value ||
        verb_value < static_cast<double>(PLAINROOT_RENDER_PATH_MOVE_TO) ||
        verb_value > static_cast<double>(PLAINROOT_RENDER_PATH_CLOSE))
      return false;
    const auto verb = static_cast<uint32_t>(verb_value);
    std::array<double, 6> values{};
    std::copy_n(base.spectrum + offset + 1, values.size(), values.begin());
    if (!std::all_of(values.begin(), values.end(),
                     [](double value) { return std::isfinite(value); }))
      return false;
    std::size_t used_coordinates = 0;
    if (verb == PLAINROOT_RENDER_PATH_MOVE_TO ||
        verb == PLAINROOT_RENDER_PATH_LINE_TO) {
      used_coordinates = 2;
    } else if (verb == PLAINROOT_RENDER_PATH_QUADRATIC_TO) {
      used_coordinates = 4;
    } else if (verb == PLAINROOT_RENDER_PATH_CUBIC_TO) {
      used_coordinates = 6;
    }
    for (std::size_t coordinate = used_coordinates;
         coordinate < values.size(); ++coordinate)
      if (values[coordinate] != 0.0) return false;
    for (std::size_t coordinate = 0; coordinate < used_coordinates;
         coordinate += 2) {
      if (values[coordinate] < 0.0 || values[coordinate] > base.width ||
          values[coordinate + 1] < 0.0 ||
          values[coordinate + 1] > base.height)
        return false;
    }

    if (verb == PLAINROOT_RENDER_PATH_MOVE_TO) {
      if (has_contour && !contour_has_segment) return false;
      has_contour = true;
      contour_has_segment = false;
      contour_closed = false;
      continue;
    }
    if (!has_contour || contour_closed) return false;
    if (verb == PLAINROOT_RENDER_PATH_CLOSE) {
      if (!contour_has_segment) return false;
      contour_closed = true;
      continue;
    }
    contour_has_segment = true;
    has_segment = true;
  }
  return has_segment && (!has_contour || contour_has_segment);
}

bool valid_command_v2(const plainroot_render_command_v2& command) {
  if (command.struct_size < sizeof(command) ||
      command.base.struct_size < sizeof(command.base)) return false;
  if (command.base.type >= PLAINROOT_RENDER_COMMAND_CLEAR_COLOR &&
      command.base.type <= PLAINROOT_RENDER_COMMAND_SPECTRUM_BARS)
    return command.image_id == 0 && command.layout == nullptr &&
           valid_command(command.base);
  if (command.base.type == PLAINROOT_RENDER_COMMAND_ELLIPSE)
    return command.image_id == 0 && command.layout == nullptr &&
           valid_command(command.base);
  if (command.base.type == PLAINROOT_RENDER_COMMAND_GRADIENT_RECTANGLE ||
      command.base.type == PLAINROOT_RENDER_COMMAND_GRADIENT_ELLIPSE) {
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
  if (command.base.type == PLAINROOT_RENDER_COMMAND_CONVEX_POLYGON)
    return command.image_id == 0 && command.layout == nullptr &&
           valid_convex_polygon(command.base);
  if (command.base.type == PLAINROOT_RENDER_COMMAND_PATH_FILL)
    return valid_path_command(command, true);
  if (command.base.type == PLAINROOT_RENDER_COMMAND_PATH_STROKE)
    return valid_path_command(command, false);
  if (command.base.type == PLAINROOT_RENDER_COMMAND_PUSH_TRANSFORM ||
      command.base.type == PLAINROOT_RENDER_COMMAND_POP_TRANSFORM) {
    const auto& base = command.base;
    const bool common_empty =
        command.image_id == 0 && command.layout == nullptr &&
        base.text == nullptr && base.width == 0.0F &&
        base.height == 0.0F && base.font_size == 0.0F &&
        base.has_clip == 0 && base.clip_x == 0.0F && base.clip_y == 0.0F &&
        base.clip_width == 0.0F && base.clip_height == 0.0F &&
        base.bar_count == 0 && base.bar_channel == 0 &&
        base.bar_gap == 0.0F && base.corner_radius == 0.0F &&
        base.spectrum == nullptr && base.spectrum_count == 0 &&
        std::all_of(std::begin(base.color), std::end(base.color),
                    [](float value) { return value == 0.0F; });
    if (!common_empty) return false;
    if (base.type == PLAINROOT_RENDER_COMMAND_POP_TRANSFORM)
      return base.x == 0.0F && base.y == 0.0F &&
             std::all_of(std::begin(command.uv), std::end(command.uv),
                         [](float value) { return value == 0.0F; });
    return std::isfinite(base.x) && std::isfinite(base.y) &&
           std::abs(base.x) <=
               PLAINROOT_RENDER_MAX_TRANSFORM_TRANSLATION_V2 &&
           std::abs(base.y) <=
               PLAINROOT_RENDER_MAX_TRANSFORM_TRANSLATION_V2 &&
           std::all_of(std::begin(command.uv), std::end(command.uv),
                       [](float value) {
                         return std::isfinite(value) &&
                                std::abs(value) <=
                                    PLAINROOT_RENDER_MAX_TRANSFORM_COMPONENT_V2;
                       });
  }
  if (command.base.type == PLAINROOT_RENDER_COMMAND_ARC) {
    const auto& base = command.base;
    const float diameter = std::min(base.width, base.height);
    return command.image_id == 0 && command.layout == nullptr &&
           finite_rect(base.x, base.y, base.width, base.height) &&
           std::isfinite(base.x + base.width) &&
           std::isfinite(base.y + base.height) &&
           std::abs(base.width - base.height) <=
               std::max(1.0F, diameter) * 1.0e-4F &&
           std::isfinite(base.corner_radius) && base.corner_radius > 0.0F &&
           base.corner_radius <= diameter * 0.5F &&
           std::isfinite(base.bar_gap) && base.bar_gap >= 0.0F &&
           std::isfinite(command.uv[0]) && command.uv[0] >= 0.0F &&
           command.uv[0] < 1.0F && std::isfinite(command.uv[1]) &&
           command.uv[1] >= 0.0F && command.uv[1] <= 1.0F &&
           std::all_of(std::begin(command.uv), std::end(command.uv),
                       [](float value) { return std::isfinite(value); }) &&
           ((command.uv[2] == 0.0F && base.bar_gap == 0.0F) ||
            (command.uv[2] > 0.0F && base.bar_gap > 0.0F &&
             command.uv[2] * 4.0F + base.corner_radius * 2.0F <
                 diameter)) &&
           command.uv[3] >= 0.0F && command.uv[3] < 1.0F &&
           (base.has_clip == 0 ||
            finite_rect(base.clip_x, base.clip_y, base.clip_width,
                        base.clip_height)) &&
           std::all_of(std::begin(base.color), std::end(base.color),
                       [](float value) {
                         return std::isfinite(value) && value >= 0.0F &&
                                value <= 1.0F;
                       });
  }
  if (command.base.type == PLAINROOT_RENDER_COMMAND_WAVY_LINE) {
    const auto& base = command.base;
    return command.image_id == 0 && command.layout == nullptr &&
           finite_rect(base.x, base.y, base.width, base.height) &&
           std::isfinite(base.x + base.width) &&
           std::isfinite(base.y + base.height) &&
           std::isfinite(base.corner_radius) && base.corner_radius > 0.0F &&
           base.corner_radius <= base.height &&
           base.corner_radius < base.width &&
           std::isfinite(base.bar_gap) && base.bar_gap > 0.0F &&
           std::all_of(std::begin(command.uv), std::end(command.uv),
                       [](float value) { return std::isfinite(value); }) &&
           command.uv[0] > 0.0F &&
           base.corner_radius + 2.0F * command.uv[0] <= base.height &&
           command.uv[1] >= 0.0F && command.uv[1] < 1.0F &&
           command.uv[2] >= 0.0F && command.uv[2] < 1.0F &&
           command.uv[3] > 0.0F && command.uv[3] <= 1.0F &&
           command.uv[2] + command.uv[3] <= 1.0F &&
           (base.has_clip == 0 ||
            finite_rect(base.clip_x, base.clip_y, base.clip_width,
                        base.clip_height)) &&
           std::all_of(std::begin(base.color), std::end(base.color),
                       [](float value) {
                         return std::isfinite(value) && value >= 0.0F &&
                                value <= 1.0F;
                       });
  }
  if (command.base.type == PLAINROOT_RENDER_COMMAND_POLYLINE) {
    const auto& base = command.base;
    if (command.image_id != 0 || command.layout != nullptr ||
        !finite_rect(base.x, base.y, base.width, base.height) ||
        !std::isfinite(base.x + base.width) ||
        !std::isfinite(base.y + base.height) ||
        !std::isfinite(base.corner_radius) || base.corner_radius <= 0.0F ||
        base.bar_count < 2 || base.bar_count > 4096 ||
        base.spectrum == nullptr || base.spectrum_count != base.bar_count * 6 ||
        (base.has_clip != 0 &&
         !finite_rect(base.clip_x, base.clip_y, base.clip_width,
                      base.clip_height)) ||
        !std::all_of(std::begin(base.color), std::end(base.color),
                     [](float value) {
                       return std::isfinite(value) && value >= 0.0F &&
                              value <= 1.0F;
                     }))
      return false;
    for (uint32_t point = 0; point < base.bar_count; ++point) {
      const auto offset = static_cast<std::size_t>(point) * 6;
      if (!std::isfinite(base.spectrum[offset]) ||
          !std::isfinite(base.spectrum[offset + 1]) ||
          base.spectrum[offset] < 0.0 || base.spectrum[offset] > base.width ||
          base.spectrum[offset + 1] < 0.0 ||
          base.spectrum[offset + 1] > base.height)
        return false;
      for (std::size_t component = 2; component < 6; ++component) {
        const double value = base.spectrum[offset + component];
        if (!std::isfinite(value) || value < 0.0 || value > 1.0)
          return false;
      }
      if (point != 0 &&
          base.spectrum[offset] == base.spectrum[offset - 6] &&
          base.spectrum[offset + 1] == base.spectrum[offset - 5])
        return false;
    }
    return true;
  }
  if (command.base.type == PLAINROOT_RENDER_COMMAND_IMAGE) {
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
  if (command.base.type == PLAINROOT_RENDER_COMMAND_TEXT_LAYOUT) {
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
  if (command.base.type == PLAINROOT_RENDER_COMMAND_PUSH_LAYER) {
    const auto& base = command.base;
    return command.image_id == 0 && command.layout == nullptr &&
           base.text == nullptr && base.spectrum == nullptr &&
           base.spectrum_count == 0 && base.bar_count == 0 &&
           base.bar_channel == 0 && std::isfinite(base.x) &&
           std::isfinite(base.y) &&
           std::all_of(std::begin(base.color), std::end(base.color),
                       [](float value) {
                         return std::isfinite(value) && value >= 0.0F &&
                                value <= 1.0F;
                       }) &&
           (base.has_clip == 0 ||
            finite_rect(base.clip_x, base.clip_y, base.clip_width,
                        base.clip_height));
  }
  if (command.base.type == PLAINROOT_RENDER_COMMAND_POP_LAYER) {
    const auto& base = command.base;
    return command.image_id == 0 && command.layout == nullptr &&
           base.text == nullptr && base.spectrum == nullptr &&
           base.spectrum_count == 0 && base.bar_count == 0 &&
           base.bar_channel == 0 && base.x == 0.0F && base.y == 0.0F &&
           base.width == 0.0F && base.height == 0.0F && base.has_clip == 0 &&
           base.clip_x == 0.0F && base.clip_y == 0.0F &&
           base.clip_width == 0.0F && base.clip_height == 0.0F &&
           std::all_of(std::begin(base.color), std::end(base.color),
                       [](float value) { return value == 0.0F; });
  }
  return false;
}

}  // namespace

struct plainroot_render_command_list {
  std::vector<OwnedCommand> commands;
};

struct plainroot_render_command_list_v2 {
  std::vector<OwnedCommandV2> commands;
};

extern "C" {

uint32_t plainroot_render_abi_version(void) { return PLAINROOT_RENDER_ABI_VERSION; }

int plainroot_render_command_validate_v1(
    const plainroot_render_command_v1 *command) {
  return command != nullptr && valid_command(*command) ? 1 : 0;
}

plainroot_render_command_list *plainroot_render_command_list_create(void) {
  return new (std::nothrow) plainroot_render_command_list;
}

void plainroot_render_command_list_destroy(plainroot_render_command_list *list) {
  delete list;
}

void plainroot_render_command_list_clear(plainroot_render_command_list *list) {
  if (list != nullptr) list->commands.clear();
}

size_t plainroot_render_command_list_count(
    const plainroot_render_command_list *list) {
  return list == nullptr ? 0 : list->commands.size();
}

int plainroot_render_command_list_emit(plainroot_render_command_list *list,
                                     const plainroot_render_command_v1 *command) {
  if (list == nullptr || !plainroot_render_command_validate_v1(command))
    return 0;
  try {
    OwnedCommand owned;
    owned.value = *command;
    if (command->type == PLAINROOT_RENDER_COMMAND_TEXT)
      owned.text = command->text;
    if (command->type == PLAINROOT_RENDER_COMMAND_SPECTRUM_BARS)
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

int plainroot_render_command_list_get(const plainroot_render_command_list *list,
                                    size_t index,
                                    plainroot_render_command_v1 *command) {
  if (list == nullptr || command == nullptr || index >= list->commands.size() ||
      command->struct_size < sizeof(plainroot_render_command_v1))
    return 0;
  const auto &owned = list->commands[index];
  *command = owned.value;
  command->text = owned.text.empty() ? nullptr : owned.text.c_str();
  command->spectrum =
      owned.spectrum.empty() ? nullptr : owned.spectrum.data();
  command->struct_size = sizeof(plainroot_render_command_v1);
  return 1;
}

plainroot_render_command_list_v2 *plainroot_render_command_list_v2_create(void) {
  return new (std::nothrow) plainroot_render_command_list_v2;
}
void plainroot_render_command_list_v2_destroy(plainroot_render_command_list_v2 *list) {
  delete list;
}
void plainroot_render_command_list_v2_clear(plainroot_render_command_list_v2 *list) {
  if (list) list->commands.clear();
}
size_t plainroot_render_command_list_v2_count(
    const plainroot_render_command_list_v2 *list) {
  return list ? list->commands.size() : 0;
}
int plainroot_render_command_list_v2_validate(
    const plainroot_render_command_list_v2 *list) {
  if (list == nullptr) return 0;
  enum class ScopeKind { layer, transform };
  struct Scope {
    ScopeKind kind;
    uint64_t target_id;
    void* user_tag;
    AffineTransform previous_transform;
  };
  std::array<Scope, PLAINROOT_RENDER_MAX_SCOPE_DEPTH_V2> stack{};
  std::size_t depth = 0;
  AffineTransform current_transform{};
  const auto route_matches_open_scopes = [&](const plainroot_render_command_v1& base) {
    for (std::size_t index = 0; index < depth; ++index) {
      const auto& open = stack[index];
      if ((open.target_id != 0 && base.target_id != 0 &&
           open.target_id != base.target_id) ||
          (open.user_tag != nullptr && base.user_tag != nullptr &&
           open.user_tag != base.user_tag))
        return false;
    }
    return true;
  };
  for (const auto& owned : list->commands) {
    const auto& command = owned.value;
    if (command.base.type == PLAINROOT_RENDER_COMMAND_CLEAR_COLOR && depth != 0)
      return 0;
    if (command.base.type == PLAINROOT_RENDER_COMMAND_PUSH_LAYER ||
        command.base.type == PLAINROOT_RENDER_COMMAND_PUSH_TRANSFORM) {
      if (depth == stack.size()) return 0;
      if (!route_matches_open_scopes(command.base)) return 0;
      if (command.base.type == PLAINROOT_RENDER_COMMAND_PUSH_TRANSFORM) {
        const auto next = compose(current_transform,
                                  transform_from_command(command));
        if (!valid_scope_transform(next)) return 0;
        stack[depth++] = {ScopeKind::transform, command.base.target_id,
                          command.base.user_tag, current_transform};
        current_transform = next;
      } else {
        stack[depth++] = {ScopeKind::layer, command.base.target_id,
                          command.base.user_tag, current_transform};
      }
    } else if (command.base.type == PLAINROOT_RENDER_COMMAND_POP_LAYER ||
               command.base.type == PLAINROOT_RENDER_COMMAND_POP_TRANSFORM) {
      if (depth == 0) return 0;
      const auto& open = stack[depth - 1];
      const auto expected = command.base.type ==
              PLAINROOT_RENDER_COMMAND_POP_LAYER
          ? ScopeKind::layer : ScopeKind::transform;
      if (open.kind != expected || open.target_id != command.base.target_id ||
          open.user_tag != command.base.user_tag)
        return 0;
      current_transform = open.previous_transform;
      --depth;
    } else if (!route_matches_open_scopes(command.base)) return 0;
  }
  return depth == 0 ? 1 : 0;
}
int plainroot_render_command_v2_validate(const plainroot_render_command_v2 *command) {
  return command && valid_command_v2(*command) ? 1 : 0;
}
int plainroot_render_command_v1_equal(
    const plainroot_render_command_v1 *left,
    const plainroot_render_command_v1 *right) {
  return left != nullptr && right != nullptr && equal_command_v1(*left, *right)
             ? 1
             : 0;
}
int plainroot_render_command_v2_equal(
    const plainroot_render_command_v2 *left,
    const plainroot_render_command_v2 *right) {
  if (left == nullptr || right == nullptr ||
      !equal_command_v1(left->base, right->base) ||
      left->image_id != right->image_id || left->layout != right->layout ||
      !std::equal(std::begin(left->uv), std::end(left->uv),
                  std::begin(right->uv)))
    return 0;
  return 1;
}
int plainroot_render_limits_v1_get(plainroot_render_limits_v1 *limits) {
  if (limits == nullptr || limits->struct_size < sizeof(*limits)) return 0;
  *limits = {sizeof(*limits), 4096, 4, 64, 4096,
             UINT32_MAX, UINT32_MAX, 512.0F};
  return 1;
}
int plainroot_render_command_list_v2_emit(plainroot_render_command_list_v2 *list,
                                       const plainroot_render_command_v2 *command) {
  if (!list || !plainroot_render_command_v2_validate(command)) return 0;
  try {
    OwnedCommandV2 owned;
    owned.value = *command;
    if (command->base.type == PLAINROOT_RENDER_COMMAND_TEXT) {
      owned.text = command->base.text;
      owned.value.base.text = owned.text.c_str();
    }
    if (command->base.type == PLAINROOT_RENDER_COMMAND_SPECTRUM_BARS ||
        command->base.type == PLAINROOT_RENDER_COMMAND_GRADIENT_RECTANGLE ||
        command->base.type == PLAINROOT_RENDER_COMMAND_GRADIENT_ELLIPSE ||
        command->base.type == PLAINROOT_RENDER_COMMAND_CONVEX_POLYGON ||
        command->base.type == PLAINROOT_RENDER_COMMAND_POLYLINE ||
        command->base.type == PLAINROOT_RENDER_COMMAND_PATH_FILL ||
        command->base.type == PLAINROOT_RENDER_COMMAND_PATH_STROKE) {
      owned.spectrum.assign(command->base.spectrum,
                            command->base.spectrum + command->base.spectrum_count);
      owned.value.base.spectrum = owned.spectrum.data();
    }
    if (command->layout != nullptr) {
      owned.layout = plainroot_render_text_layout_retain(command->layout);
      if (owned.layout == nullptr) return 0;
      owned.value.layout = owned.layout;
    }
    list->commands.push_back(std::move(owned));
    return 1;
  } catch (...) { return 0; }
}
int plainroot_render_command_list_v2_get(
    const plainroot_render_command_list_v2 *list, size_t index,
    plainroot_render_command_v2 *command) {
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
