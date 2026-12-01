#include <plainroot/render/canvas.hpp>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <new>
#include <string>
#include <vector>

namespace {

std::atomic_bool fail_next_allocation{false};

void* allocate_test_memory(std::size_t size) {
  if (fail_next_allocation.exchange(false, std::memory_order_relaxed))
    throw std::bad_alloc{};
  if (void* memory = std::malloc(size == 0 ? 1 : size)) return memory;
  throw std::bad_alloc{};
}

}  // namespace

void* operator new(std::size_t size) { return allocate_test_memory(size); }
void* operator new[](std::size_t size) { return allocate_test_memory(size); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept {
  std::free(memory);
}
void operator delete[](void* memory, std::size_t) noexcept {
  std::free(memory);
}

namespace {

using plainroot::render::Canvas2D;
using plainroot::render::CanvasError;
using plainroot::render::Color;
using plainroot::render::Gradient;
using plainroot::render::GradientKind;
using plainroot::render::GradientStop;
using plainroot::render::Path;
using plainroot::render::PathCap;
using plainroot::render::PathFillRule;
using plainroot::render::PathJoin;
using plainroot::render::Point;
using plainroot::render::PolylinePoint;
using plainroot::render::Rect;

int failures = 0;

void check(bool condition, const char* description) {
  if (condition) return;
  std::cerr << "FAIL: " << description << '\n';
  ++failures;
}

bool get(const plainroot::render::CommandListV2& list, std::size_t index,
         plainroot_render_command_v2* command) {
  return list.get(index, command);
}

std::vector<char> load_test_font() {
  std::vector<std::string> candidates;
  if (const char* configured = std::getenv("PLAINROOT_RENDER_TEST_FONT"))
    candidates.emplace_back(configured);
  candidates.insert(candidates.end(), {
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/TTF/DejaVuSans.ttf",
      "/usr/local/share/fonts/DejaVuSans.ttf",
  });
  for (const auto& path : candidates) {
    std::ifstream input(path, std::ios::binary);
    if (!input) continue;
    std::vector<char> bytes{std::istreambuf_iterator<char>(input),
                            std::istreambuf_iterator<char>()};
    if (!bytes.empty()) return bytes;
  }
  return {};
}

}  // namespace

int main() {
  plainroot::render::CommandListV2 list;
  int tag = 0;
  Canvas2D canvas(list, {10.0, 20.0, 300.0, 200.0}, 17, &tag);
  check(canvas.ok(), "constructs on an owned command list");
  check(canvas.fill_rect({20.0, 30.0, 50.0, 40.0},
                         {0.1F, 0.2F, 0.3F, 1.0F}, 8.0F),
        "records a filled rectangle");
  check(canvas.fill_ellipse({80.0, 30.0, 40.0, 30.0},
                            {0.3F, 0.4F, 0.5F, 1.0F}),
        "records a filled ellipse");

  std::array<GradientStop, 2> stops{{
      {0.0, {0.1F, 0.2F, 0.8F, 1.0F}},
      {1.0, {0.8F, 0.2F, 0.1F, 1.0F}},
  }};
  const Gradient gradient{GradientKind::linear,
                          {0.0F, 0.0F, 1.0F, 1.0F}, stops};
  check(canvas.fill_gradient_rect({20.0, 80.0, 70.0, 40.0}, gradient),
        "records a gradient rectangle");
  check(canvas.fill_gradient_ellipse({100.0, 80.0, 40.0, 40.0}, gradient),
        "records a gradient ellipse");
  stops[0].color[0] = 0.9F;

  const std::array<Point, 4> polygon{{{160.125, 30.25}, {200.5, 30.25},
                                      {210.75, 60.5}, {170.25, 70.75}}};
  check(canvas.fill_convex_polygon(polygon, {0.2F, 0.8F, 0.4F, 1.0F}),
        "records a convex polygon");

  Path path;
  path.move_to({20, 140})
      .line_to({60, 140})
      .quadratic_to({80, 140}, {80, 160})
      .cubic_to({80, 180}, {40, 180}, {20, 160})
      .close();
  const auto path_segment_count = path.segments().size();
  check(canvas.fill_path(path, {0.7F, 0.2F, 0.6F, 1.0F},
                         PathFillRule::even_odd),
        "records a typed path fill");
  check(canvas.stroke_path(path, {0.1F, 0.1F, 0.1F, 1.0F}, 2.0F,
                           PathJoin::bevel, PathCap::square, 3.0F),
        "records a typed path stroke");
  check(canvas.stroke_line({25, 190}, {100, 190},
                           {0.0F, 0.0F, 0.0F, 1.0F}, 3.0F),
        "records a horizontal line through path stroking");
  path.clear();

  std::array<plainroot::render::PolylinePoint, 3> polyline{{
      {120.125, 190.25, {1.0F, 0.0F, 0.0F, 1.0F}},
      {150, 170, {0.0F, 1.0F, 0.0F, 1.0F}},
      {180, 190, {0.0F, 0.0F, 1.0F, 1.0F}},
  }};
  check(canvas.stroke_polyline(polyline, 4.0F),
        "records a colored polyline with copied payload");
  polyline[0].color[0] = 0.0F;

  check(canvas.stroke_arc({230, 30, 40, 40},
                          {.start_turn = 0.1F, .sweep_turn = 0.6F,
                           .stroke_width = 3.0F},
                          {0.2F, 0.3F, 0.9F, 1.0F}),
        "records an arc");
  check(canvas.draw_wavy_line({210, 90, 70, 24},
                              {0.2F, 0.7F, 0.6F, 1.0F},
                              {.stroke_width = 2.0F,
                               .wave_amplitude = 3.0F,
                               .wave_length = 12.0F}),
        "records a wavy line");

  {
    auto transform = canvas.push_transform(
        {1.0F, 0.0F, 0.0F, 1.0F, 5.0F, 7.0F});
    check(static_cast<bool>(transform), "opens an affine scope");
    auto outer_clip = canvas.push_clip({0.0, 40.0, 200.0, 100.0});
    check(static_cast<bool>(outer_clip), "opens an outer clip scope");
    auto inner_clip = canvas.push_clip({50.0, 0.0, 100.0, 80.0});
    check(static_cast<bool>(inner_clip), "opens a nested clip scope");
    check(canvas.fill_rect({60.0, 50.0, 20.0, 20.0},
                           {0.4F, 0.5F, 0.6F, 1.0F}),
          "draws while transform and nested clip scopes are active");
    check(inner_clip.close(), "closes the inner clip scope");
    check(outer_clip.close(), "closes the outer clip scope");
    check(transform.close(), "closes the transform scope");
  }
  {
    auto layer = canvas.push_layer({3.0, 4.0}, 0.5F);
    check(static_cast<bool>(layer), "opens a compositing layer");
    check(canvas.fill_rect({50.0, 60.0, 10.0, 10.0},
                           {0.9F, 0.2F, 0.1F, 1.0F}),
          "draws within a compositing layer");
  }

  // Text and image IDs are host-owned inputs. Emission retains text layouts
  // and copies the image identifier/UV metadata without owning a GPU resource.
  check(canvas.draw_image(42, {260, 90, 32, 32}),
        "records an image with the default opaque-white tint");

  const auto font_bytes = load_test_font();
  check(!font_bytes.empty(), "loads the configured text-test font");
  plainroot_render_text_context_options_v1 text_context_options{};
  text_context_options.struct_size = sizeof(text_context_options);
  text_context_options.font_data = font_bytes.data();
  text_context_options.font_data_size = font_bytes.size();
  auto* text_context =
      plainroot_render_text_context_create_v1(&text_context_options);
  check(text_context != nullptr, "creates a Render text context for the test");
  plainroot_render_text_layout* layout = nullptr;
  if (text_context != nullptr) {
    static constexpr char text[] = "Canvas2D resource lifetime";
    plainroot_render_text_layout_options_v1 text_options{};
    text_options.struct_size = sizeof(text_options);
    text_options.utf8 = text;
    text_options.utf8_length = sizeof(text) - 1;
    text_options.font_size = 18.0F;
    text_options.direction = PLAINROOT_RENDER_TEXT_LTR;
    text_options.language = "en";
    layout = plainroot_render_text_layout_create_v1(text_context,
                                                    &text_options);
  }
  check(layout != nullptr, "creates an immutable text layout");
  if (layout != nullptr) {
    check(canvas.draw_text_layout(layout, {20, 230},
                                  {0.95F, 0.95F, 0.95F, 1.0F}),
          "records a host-provided text layout");
    plainroot_render_text_layout_destroy(layout);
    layout = nullptr;
  }
  plainroot_render_text_context_destroy(text_context);
  text_context = nullptr;

  check(canvas.finish(), "finishes with all scopes balanced");
  check(plainroot_render_command_list_v2_validate(list.native_handle()) != 0,
        "the resulting list passes Render's complete scope validation");
  check(list.size() == 19, "records the expected commands in order");

  plainroot::render::CommandListV2 empty_clip_list;
  Canvas2D empty_clip_canvas(empty_clip_list, {0, 0, 100, 100});
  auto empty_clip = empty_clip_canvas.push_clip({120, 120, 20, 20});
  check(static_cast<bool>(empty_clip) &&
            empty_clip_canvas.fill_rect({0, 0, 10, 10},
                                        {1.0F, 1.0F, 1.0F, 1.0F}) &&
            empty_clip.close() && empty_clip_canvas.finish() &&
            empty_clip_list.size() == 0,
        "treats drawing through an empty intersected clip as a no-op");

  plainroot_render_command_v2 command{};
  command.struct_size = sizeof(command);
  command.base.struct_size = sizeof(command.base);
  check(get(list, 0, &command) &&
            command.base.type == PLAINROOT_RENDER_COMMAND_RECTANGLE &&
            command.base.target_id == 17 && command.base.user_tag == &tag &&
            command.base.corner_radius == 8.0F && command.base.has_clip == 1 &&
            command.base.clip_x == 10.0F && command.base.clip_y == 20.0F &&
            command.base.clip_width == 300.0F &&
            command.base.clip_height == 200.0F,
        "keeps routing metadata and applies the Canvas bounds clip");

  command = {};
  command.struct_size = sizeof(command);
  command.base.struct_size = sizeof(command.base);
  check(get(list, 12, &command) &&
            command.base.type == PLAINROOT_RENDER_COMMAND_RECTANGLE &&
            command.base.has_clip == 1 && command.base.clip_x == 50.0F &&
            command.base.clip_y == 40.0F && command.base.clip_width == 100.0F &&
            command.base.clip_height == 40.0F,
        "intersects nested target-local clips with Canvas bounds");

  command = {};
  command.struct_size = sizeof(command);
  command.base.struct_size = sizeof(command.base);
  check(get(list, 2, &command) &&
            command.base.type == PLAINROOT_RENDER_COMMAND_GRADIENT_RECTANGLE &&
            command.base.spectrum_count == 10 &&
            std::abs(command.base.spectrum[1] - 0.1) < 1e-6,
        "copies gradient stop payload into the list");

  command = {};
  command.struct_size = sizeof(command);
  command.base.struct_size = sizeof(command.base);
  check(get(list, 5, &command) &&
            command.base.type == PLAINROOT_RENDER_COMMAND_PATH_FILL &&
            command.base.bar_channel == PLAINROOT_RENDER_PATH_FILL_EVEN_ODD &&
            command.base.spectrum_count == path_segment_count * 7 &&
            command.base.spectrum[1] == 0.0 &&
            command.base.spectrum[2] == 0.0,
        "encodes paths through the existing v2 command ABI");

  command = {};
  command.struct_size = sizeof(command);
  command.base.struct_size = sizeof(command.base);
  check(get(list, 11, &command) &&
            command.base.type == PLAINROOT_RENDER_COMMAND_PUSH_TRANSFORM,
        "records the transform before the clipped drawing");

  command = {};
  command.struct_size = sizeof(command);
  command.base.struct_size = sizeof(command.base);
  check(get(list, 17, &command) &&
            command.base.type == PLAINROOT_RENDER_COMMAND_IMAGE &&
            command.image_id == 42 && command.uv[0] == 0.0F &&
            command.uv[1] == 0.0F && command.uv[2] == 1.0F &&
            command.uv[3] == 1.0F && command.base.color[0] == 1.0F &&
            command.base.color[1] == 1.0F && command.base.color[2] == 1.0F,
        "preserves renderer-owned image IDs and default white tint");

  command = {};
  command.struct_size = sizeof(command);
  command.base.struct_size = sizeof(command.base);
  check(get(list, 8, &command) &&
            command.base.type == PLAINROOT_RENDER_COMMAND_POLYLINE &&
            command.base.spectrum[2] == 1.0 &&
            std::abs(command.base.x + command.base.spectrum[0] - 120.125) <
                1e-5 &&
            std::abs(command.base.y + command.base.spectrum[1] - 190.25) <
                1e-5,
        "preserves fractional point positions and copies polyline data");

  command = {};
  command.struct_size = sizeof(command);
  command.base.struct_size = sizeof(command.base);
  plainroot_render_text_metrics_v1 text_metrics{};
  text_metrics.struct_size = sizeof(text_metrics);
  check(get(list, 18, &command) &&
            command.base.type == PLAINROOT_RENDER_COMMAND_TEXT_LAYOUT &&
            command.layout != nullptr &&
            plainroot_render_text_layout_metrics_v1(command.layout,
                                                     &text_metrics) != 0 &&
            text_metrics.advance_x > 0.0F,
        "retains text layouts after the host releases its reference");

  plainroot::render::CommandListV2 bad_list;
  Canvas2D bad_canvas(bad_list, {0, 0, 100, 100});
  check(!bad_canvas.fill_rect({0, 0, 10, 10}, {1.0F, 0.0F, 0.0F, 1.1F}) &&
            bad_canvas.error() == CanvasError::invalid_argument,
        "reports invalid color without emitting a command");
  check(bad_list.size() == 0, "rejects invalid input before recording");

  Canvas2D missing_list(nullptr, {0, 0, 100, 100});
  check(!missing_list.ok() &&
            missing_list.error() == CanvasError::invalid_command_list,
        "rejects a missing borrowed command list");
  plainroot::render::CommandListV2 invalid_bounds_list;
  Canvas2D invalid_bounds(invalid_bounds_list, {0, 0, -1, 100});
  check(!invalid_bounds.ok() &&
            invalid_bounds.error() == CanvasError::invalid_bounds,
        "rejects invalid target bounds at construction");
  Canvas2D overflowing_bounds(
      invalid_bounds_list,
      {std::numeric_limits<float>::max(), 0.0,
       std::numeric_limits<float>::max(), 100.0});
  check(!overflowing_bounds.ok() &&
            overflowing_bounds.error() == CanvasError::invalid_bounds,
        "rejects bounds whose far edge cannot fit Render coordinates");

  plainroot::render::CommandListV2 rejected_list;
  Canvas2D rejected_canvas(rejected_list, {0, 0, 100, 100});
  fail_next_allocation.store(true, std::memory_order_relaxed);
  const bool rejected_draw = rejected_canvas.fill_rect(
      {1, 1, 10, 10}, {0.2F, 0.4F, 0.6F, 1.0F});
  check(!rejected_draw &&
            rejected_canvas.error() == CanvasError::command_rejected &&
            rejected_list.size() == 0 &&
            !fail_next_allocation.load(std::memory_order_relaxed),
        "reports command-list allocation rejection without throwing");

  plainroot::render::CommandListV2 pop_failure_list;
  Canvas2D pop_failure_canvas(pop_failure_list, {0, 0, 100, 100});
  check(pop_failure_canvas.fill_rect({0, 0, 1, 1},
                                     {1.0F, 1.0F, 1.0F, 1.0F}),
        "primes the command list before testing scope-pop allocation failure");
  bool pop_failure_exercised = false;
  for (std::size_t attempt = 0; attempt < 256 && !pop_failure_exercised;
       ++attempt) {
    auto scope = pop_failure_canvas.push_transform({});
    if (!scope) break;
    fail_next_allocation.store(true, std::memory_order_relaxed);
    const bool closed = scope.close();
    const bool allocation_failed =
        !fail_next_allocation.exchange(false, std::memory_order_relaxed);
    if (closed) {
      check(!allocation_failed,
            "does not consume a failed allocation when scope pop succeeds");
      continue;
    }
    if (!allocation_failed) {
      check(false, "scope pop failure is caused by the injected allocation");
      break;
    }
    check(static_cast<bool>(scope),
          "keeps a scope live when its pop command cannot be recorded");
    check(pop_failure_canvas.error() == CanvasError::command_rejected,
          "reports a rejected scope pop");
    check(scope.close(), "retries the scope pop after allocation recovers");
    check(plainroot_render_command_list_v2_validate(
              pop_failure_list.native_handle()) != 0,
          "retry restores command-list scope balance");
    pop_failure_exercised = true;
  }
  check(pop_failure_exercised,
        "exercises and recovers from an injected scope-pop allocation failure");

  plainroot::render::CommandListV2 allocation_list;
  Canvas2D allocation_canvas(allocation_list, {0, 0, 100, 100});
  const std::array<PolylinePoint, 2> allocation_points{{
      {10, 10, {1.0F, 0.0F, 0.0F, 1.0F}},
      {30, 30, {0.0F, 1.0F, 0.0F, 1.0F}},
  }};
  fail_next_allocation.store(true, std::memory_order_relaxed);
  const bool allocation_draw = allocation_canvas.stroke_polyline(
      allocation_points, 2.0F);
  check(!allocation_draw &&
            allocation_canvas.error() == CanvasError::allocation_failure &&
            allocation_list.size() == 0 &&
            !fail_next_allocation.load(std::memory_order_relaxed),
        "reports Canvas payload allocation failure without partial output");

  auto* raw_list = plainroot_render_command_list_v2_create();
  check(raw_list != nullptr, "creates a raw borrowed command list");
  if (raw_list != nullptr) {
    {
      Canvas2D borrowed(raw_list, {2, 3, 40, 50});
      check(borrowed.fill_ellipse({5, 6, 10, 12},
                                  {0.3F, 0.4F, 0.5F, 1.0F}) &&
                borrowed.finish(),
            "records using a raw borrowed command-list handle");
    }
    check(plainroot_render_command_list_v2_count(raw_list) == 1,
          "leaves the borrowed list owned by its caller");
    plainroot_render_command_list_v2_destroy(raw_list);
  }

  plainroot::render::CommandListV2 wrong_order_list;
  Canvas2D wrong_order(wrong_order_list, {0, 0, 100, 100});
  auto outer = wrong_order.push_transform({});
  auto inner = wrong_order.push_layer();
  check(!outer.close() && wrong_order.error() == CanvasError::scope_order,
        "reports out-of-order RAII scope closure");
  check(inner.close(), "still balances the inner render scope after misuse");
  check(outer.close(), "allows the outer guard to close after LIFO recovery");
  check(wrong_order.error() == CanvasError::scope_order &&
            plainroot_render_command_list_v2_validate(
                wrong_order_list.native_handle()) != 0,
        "keeps the first error while recovery restores list balance");

  plainroot::render::CommandListV2 composed_list;
  Canvas2D composed(composed_list, {0, 0, 100, 100});
  auto scale = composed.push_transform({1024, 0, 0, 1, 0, 0});
  auto excessive_scale = composed.push_transform({1024, 0, 0, 1, 0, 0});
  check(scale && !excessive_scale && scale.close() && !composed.finish() &&
            composed.error() == CanvasError::invalid_argument &&
            plainroot_render_command_list_v2_validate(composed_list.native_handle()),
        "rejects an excessive composed transform before writing the command");
  plainroot::render::CommandListV2 depth_list;
  Canvas2D depth_canvas(depth_list, {0, 0, 100, 100});
  std::array<Canvas2D::Scope, Canvas2D::max_scope_depth> transforms{};
  for (auto& transform : transforms) {
    transform = depth_canvas.push_transform({});
    check(static_cast<bool>(transform),
          "accepts the supported transform depth");
  }
  auto overflow_transform = depth_canvas.push_transform({});
  check(!overflow_transform && depth_canvas.error() == CanvasError::scope_limit,
        "rejects transform nesting beyond the Render command limit");
  for (auto transform = transforms.rbegin(); transform != transforms.rend();
       ++transform)
    check(transform->close(), "closes a maximum-depth transform scope");
  check(plainroot_render_command_list_v2_validate(
            depth_list.native_handle()) != 0,
        "keeps the command list balanced after depth rejection");

  plainroot::render::CommandListV2 clip_depth_list;
  Canvas2D clip_depth_canvas(clip_depth_list, {0, 0, 100, 100});
  std::array<Canvas2D::Scope, Canvas2D::max_clip_scope_depth> clips{};
  for (auto& clip : clips) {
    clip = clip_depth_canvas.push_clip({0, 0, 100, 100});
    check(static_cast<bool>(clip), "accepts the supported clip depth");
  }
  auto overflow_clip = clip_depth_canvas.push_clip({0, 0, 100, 100});
  check(!overflow_clip && clip_depth_canvas.error() == CanvasError::scope_limit,
        "rejects clip nesting beyond the Canvas limit");
  for (auto clip = clips.rbegin(); clip != clips.rend(); ++clip)
    check(clip->close(), "closes a maximum-depth clip scope");
  check(clip_depth_list.size() == 0,
        "clip scopes remain local and emit no Render commands");

  plainroot::render::CommandListV2 combined_depth_list;
  Canvas2D combined_depth(combined_depth_list, {0, 0, 100, 100});
  std::array<Canvas2D::Scope, Canvas2D::max_clip_scope_depth> combined_clips{};
  std::array<Canvas2D::Scope, Canvas2D::max_scope_depth> render_scopes{};
  for (auto& clip : combined_clips) {
    clip = combined_depth.push_clip({0, 0, 100, 100});
    check(static_cast<bool>(clip), "opens clips before combined scopes");
  }
  for (std::size_t index = 0; index < render_scopes.size(); ++index) {
    render_scopes[index] = index % 2 == 0
        ? combined_depth.push_transform({})
        : combined_depth.push_layer();
    check(static_cast<bool>(render_scopes[index]),
          "shares bounded storage across clip, transform, and layer scopes");
  }
  for (auto scope = render_scopes.rbegin(); scope != render_scopes.rend();
       ++scope)
    check(scope->close(), "closes a combined transform/layer scope");
  for (auto clip = combined_clips.rbegin(); clip != combined_clips.rend();
       ++clip)
    check(clip->close(), "closes a combined clip scope");
  check(combined_depth.finish() &&
            plainroot_render_command_list_v2_validate(
                combined_depth_list.native_handle()) != 0,
        "balances the maximum combined scope depth");

  plainroot::render::CommandListV2 unbalanced_list;
  Canvas2D unbalanced(unbalanced_list, {0, 0, 100, 100});
  auto unclosed = unbalanced.push_transform({});
  check(!unbalanced.finish() &&
            unbalanced.error() == CanvasError::unbalanced_scope,
        "reports an unclosed scope at finish");
  (void)unclosed.close();

  return failures == 0 ? 0 : 1;
}
