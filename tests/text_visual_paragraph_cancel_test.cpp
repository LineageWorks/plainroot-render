#include <plainroot/render/text.h>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <string>

namespace {

struct ContextDeleter {
  void operator()(plainroot_render_text_context *value) const {
    plainroot_render_text_context_destroy(value);
  }
};

struct ParagraphDeleter {
  void operator()(plainroot_render_text_visual_paragraph_v1 *value) const {
    plainroot_render_text_visual_paragraph_destroy_v1(value);
  }
};

using Context = std::unique_ptr<plainroot_render_text_context, ContextDeleter>;
using Paragraph = std::unique_ptr<plainroot_render_text_visual_paragraph_v1,
                                  ParagraphDeleter>;

int failures = 0;

void check(bool condition, const char *message) {
  if (condition)
    return;
  std::cerr << "FAIL: " << message << '\n';
  ++failures;
}

std::string load_font() {
  const char *configured = std::getenv("PLAINROOT_RENDER_TEST_FONT");
  const std::string paths[] = {
      configured == nullptr ? "" : configured,
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/TTF/DejaVuSans.ttf",
      "/usr/local/share/fonts/DejaVuSans.ttf",
  };
  for (const auto &path : paths) {
    if (path.empty())
      continue;
    std::ifstream input(path, std::ios::binary);
    if (!input)
      continue;
    std::string bytes{std::istreambuf_iterator<char>(input),
                      std::istreambuf_iterator<char>()};
    if (!bytes.empty())
      return bytes;
  }
  return {};
}

struct CancelAfter {
  unsigned calls = 0;
  unsigned cancel_on_call = 0;
};

int cancel_after(void *user_data) {
  auto *state = static_cast<CancelAfter *>(user_data);
  ++state->calls;
  return state->calls >= state->cancel_on_call;
}

plainroot_render_text_visual_paragraph_options_v2
make_options(const std::string &text) {
  plainroot_render_text_visual_paragraph_options_v2 options{};
  options.struct_size = sizeof(options);
  options.base.struct_size = sizeof(options.base);
  options.base.paragraph.struct_size = sizeof(options.base.paragraph);
  options.base.paragraph.utf8 = text.data();
  options.base.paragraph.utf8_length = static_cast<std::uint32_t>(text.size());
  options.base.paragraph.font_size = 16.0F;
  options.base.paragraph.direction = PLAINROOT_RENDER_TEXT_LTR;
  options.base.document_byte_base = 4096;
  options.base.scratch_budget_bytes = 4 * 1024 * 1024;
  options.paragraph_direction = PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO;
  return options;
}

std::uint32_t
status_of(const plainroot_render_text_visual_paragraph_v1 *paragraph) {
  plainroot_render_text_visual_paragraph_metrics_v1 metrics{};
  metrics.struct_size = sizeof(metrics);
  if (!plainroot_render_text_visual_paragraph_get_metrics_v1(paragraph,
                                                             &metrics))
    return PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_INVALID_REQUEST;
  return metrics.status;
}

} // namespace

int main() {
  const std::string font = load_font();
  check(!font.empty(), "loads a text-analysis font");
  if (font.empty())
    return 1;

  plainroot_render_text_context_options_v1 context_options{};
  context_options.struct_size = sizeof(context_options);
  context_options.font_data = font.data();
  context_options.font_data_size = font.size();
  Context context(plainroot_render_text_context_create_v1(&context_options));
  check(context != nullptr, "creates a renderer context");
  if (!context)
    return 1;

  const std::string paragraph = "A (\xd7\x90 12) B";
  const auto options = make_options(paragraph);

  CancelAfter immediate{0, 1};
  Paragraph cancelled_before_start(
      plainroot_render_text_visual_paragraph_create_v3(
          context.get(), &options, cancel_after, &immediate));
  check(cancelled_before_start != nullptr &&
            status_of(cancelled_before_start.get()) ==
                PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_CANCELLED &&
            immediate.calls == 1,
        "reports cancellation before scanning the paragraph");

  CancelAfter after_scan{0, 2};
  Paragraph cancelled_after_scan(
      plainroot_render_text_visual_paragraph_create_v3(
          context.get(), &options, cancel_after, &after_scan));
  plainroot_render_text_visual_paragraph_metrics_v1 cancelled_metrics{};
  cancelled_metrics.struct_size = sizeof(cancelled_metrics);
  check(cancelled_after_scan != nullptr &&
            plainroot_render_text_visual_paragraph_get_metrics_v1(
                cancelled_after_scan.get(), &cancelled_metrics) &&
            status_of(cancelled_after_scan.get()) ==
                PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_CANCELLED &&
            after_scan.calls == 2 &&
            cancelled_metrics.source_bytes_scanned == paragraph.size(),
        "checks cancellation between paragraph scan and decode stages");

  CancelAfter never_cancel{0, std::numeric_limits<unsigned>::max()};
  Paragraph completed(plainroot_render_text_visual_paragraph_create_v3(
      context.get(), &options, cancel_after, &never_cancel));
  check(completed != nullptr &&
            status_of(completed.get()) ==
                PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_OK &&
            never_cancel.calls > 2,
        "completes analysis when the callback does not cancel");

  return failures == 0 ? 0 : 1;
}
