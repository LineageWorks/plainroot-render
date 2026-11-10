#include <plainroot/render/text.h>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>

namespace {

struct ContextDeleter {
  void operator()(plainroot_render_text_context *context) const {
    plainroot_render_text_context_destroy(context);
  }
};

struct WindowDeleter {
  void operator()(plainroot_render_text_visual_window_v1 *window) const {
    plainroot_render_text_visual_window_destroy_v1(window);
  }
};

using Context = std::unique_ptr<plainroot_render_text_context, ContextDeleter>;
using Window =
    std::unique_ptr<plainroot_render_text_visual_window_v1, WindowDeleter>;

int failures = 0;

void check(bool condition, const char *message) {
  if (condition) return;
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
    if (path.empty()) continue;
    std::ifstream input(path, std::ios::binary);
    if (!input) continue;
    std::string bytes{std::istreambuf_iterator<char>(input),
                      std::istreambuf_iterator<char>()};
    if (!bytes.empty()) return bytes;
  }
  return {};
}

bool is_utf8_codepoint_boundary(const std::string &text, std::size_t offset) {
  return offset == text.size() ||
         (offset < text.size() &&
          (static_cast<unsigned char>(text[offset]) & 0xc0U) != 0x80U);
}

}  // namespace

int main() {
  const std::string font = load_font();
  check(!font.empty(), "loads a font with Hebrew and Latin coverage");
  if (font.empty()) return 1;

  plainroot_render_text_context_options_v1 context_options{};
  context_options.struct_size = sizeof(context_options);
  context_options.font_data = font.data();
  context_options.font_data_size = font.size();
  Context context(plainroot_render_text_context_create_v1(&context_options));
  check(context != nullptr, "creates a renderer context");
  if (!context) return 1;

  std::string paragraph;
  paragraph.reserve(900'000);
  for (std::size_t index = 0; index < 300'000; ++index) {
    paragraph.push_back('A');
    paragraph.append("\xd7\x90", 2);
  }

  constexpr std::uint64_t document_base = 16'384;
  const std::size_t anchor_local = paragraph.size() / 2;
  plainroot_render_text_visual_window_options_v1 options{};
  options.struct_size = sizeof(options);
  options.paragraph.struct_size = sizeof(options.paragraph);
  options.paragraph.utf8 = paragraph.data();
  options.paragraph.utf8_length =
      static_cast<std::uint32_t>(paragraph.size());
  options.paragraph.font_size = 16.0F;
  options.paragraph.direction = PLAINROOT_RENDER_TEXT_LTR;
  options.paragraph.language = "he";
  options.document_byte_base = document_base;
  options.anchor_document_byte_offset = document_base + anchor_local;
  options.anchor_affinity = PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING;
  options.extent_before = 96.0F;
  options.extent_after = 96.0F;
  options.output_budget_bytes = 1024 * 1024;
  options.paragraph_scratch_budget_bytes = 64 * 1024 * 1024;
  options.shaping_work_budget_bytes = 16 * 1024 * 1024;

  Window window(plainroot_render_text_visual_window_create_v1(
      context.get(), &options));
  check(window != nullptr, "returns a bounded result for a long mixed paragraph");
  if (!window) return 1;

  plainroot_render_text_visual_window_metrics_v1 metrics{};
  metrics.struct_size = sizeof(metrics);
  const bool metrics_valid =
      plainroot_render_text_visual_window_get_metrics_v1(window.get(),
                                                        &metrics) != 0;
  check(metrics_valid &&
            metrics.status == PLAINROOT_RENDER_TEXT_VISUAL_WINDOW_OK,
        "shapes a 900,000-byte alternating Latin and Hebrew paragraph");
  check(metrics_valid && metrics.source_bytes_scanned == paragraph.size(),
        "accounts for the complete paragraph analysis");
  check(metrics_valid && metrics.paragraph_scratch_bytes_estimate <=
                             options.paragraph_scratch_budget_bytes,
        "keeps the renderer's modeled paragraph scratch within 64 MiB");
  check(metrics_valid && metrics.fragment_count != 0 &&
            metrics.caret_count != 0 && metrics.glyph_count != 0,
        "returns bounded visible fragments and caret stops");

  bool valid_carets = metrics_valid;
  for (std::size_t index = 0; valid_carets && index < metrics.caret_count;
       ++index) {
    plainroot_render_text_visual_window_caret_v1 caret{};
    caret.struct_size = sizeof(caret);
    if (!plainroot_render_text_visual_window_get_caret_v1(
            window.get(), index, &caret) ||
        caret.document_byte_offset < document_base ||
        caret.document_byte_offset > document_base + paragraph.size()) {
      valid_carets = false;
      break;
    }
    const auto local = static_cast<std::size_t>(
        caret.document_byte_offset - document_base);
    valid_carets = is_utf8_codepoint_boundary(paragraph, local);
  }
  check(valid_carets,
        "returns long-paragraph caret offsets on UTF-8 codepoint boundaries");

  return failures == 0 ? 0 : 1;
}
