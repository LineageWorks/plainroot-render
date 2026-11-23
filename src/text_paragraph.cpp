#include <plainroot/render/text.h>

#include "text_internal.hpp"

#include <fribidi.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numeric>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

struct Run {
  std::string_view text;
  const plainroot_render_text_context* context;
  float weight;
  float object_width = 0.0F;
  float object_height = 0.0F;
};

struct Token {
  size_t run_index = 0;
  size_t offset = 0;
  size_t length = 0;
  bool whitespace = false;
  bool line_break = false;
  plainroot_render_text_layout* layout = nullptr;
  plainroot_render_text_metrics_v1 metrics{};

  Token() = default;
  Token(const Token&) = delete;
  Token& operator=(const Token&) = delete;
  Token(Token&& other) noexcept
      : run_index(other.run_index), offset(other.offset),
        length(other.length), whitespace(other.whitespace),
        line_break(other.line_break),
        layout(std::exchange(other.layout, nullptr)), metrics(other.metrics) {}
  Token& operator=(Token&& other) noexcept {
    if (this == &other) return *this;
    plainroot_render_text_layout_destroy(layout);
    run_index = other.run_index;
    offset = other.offset;
    length = other.length;
    whitespace = other.whitespace;
    line_break = other.line_break;
    layout = std::exchange(other.layout, nullptr);
    metrics = other.metrics;
    return *this;
  }
  ~Token() { plainroot_render_text_layout_destroy(layout); }
};

uint32_t decode_utf8(const char* text, size_t length, size_t* offset) {
  const auto first = static_cast<unsigned char>(text[*offset]);
  uint32_t value = first;
  size_t extra = 0;
  if (first >= 0xf0) {
    value &= 0x07;
    extra = 3;
  } else if (first >= 0xe0) {
    value &= 0x0f;
    extra = 2;
  } else if (first >= 0xc0) {
    value &= 0x1f;
    extra = 1;
  }
  for (size_t index = 0; index < extra && *offset + 1 < length; ++index) {
    value = (value << 6) |
            (static_cast<unsigned char>(text[++*offset]) & 0x3f);
  }
  ++*offset;
  return value;
}

bool is_break_space(uint32_t codepoint) {
  return codepoint == 0x20 || codepoint == 0x1680 ||
         (codepoint >= 0x2000 && codepoint <= 0x200a) ||
         codepoint == 0x205f || codepoint == 0x3000;
}

bool shape_token(Token& token, const Run& run,
                 const plainroot_render_text_paragraph_options_v2& options) {
  const auto part = run.text.substr(token.offset, token.length);
  plainroot_render_text_layout_options_v2 layout_options{};
  layout_options.struct_size = sizeof(layout_options);
  layout_options.base.struct_size = sizeof(layout_options.base);
  layout_options.base.utf8 = part.data();
  layout_options.base.utf8_length = static_cast<uint32_t>(part.size());
  layout_options.base.font_size = options.base.font_size;
  layout_options.base.direction = options.base.direction;
  layout_options.base.script_tag = options.base.script_tag;
  layout_options.base.language = options.base.language;
  layout_options.font_weight = run.weight;
  layout_options.letter_spacing = options.letter_spacing;
  layout_options.line_height = options.line_height;
  token.layout = plainroot_render_text_layout_create_v2(run.context, &layout_options);
  token.metrics.struct_size = sizeof(token.metrics);
  return token.layout != nullptr &&
      plainroot_render_text_layout_metrics_v1(token.layout, &token.metrics);
}

bool collect_tokens(const plainroot_render_text_paragraph_options_v2& options,
                    std::span<const Run> runs, std::vector<Token>* tokens) {
  for (size_t run_index = 0; run_index < runs.size(); ++run_index) {
    const auto& run = runs[run_index];
    const auto text = run.text;
    if (run.object_width > 0) {
      const float limit = options.base.max_width;
      const float width = limit > 0 ? std::min(run.object_width, limit) : run.object_width;
      Token token;
      token.run_index = run_index;
      token.length = text.size();
      token.metrics.advance_x = width;
      token.metrics.ascent = run.object_height * (width / run.object_width);
      tokens->push_back(std::move(token));
      continue;
    }
    size_t offset = 0;
    while (offset < text.size()) {
      const size_t start = offset;
      const uint32_t codepoint = decode_utf8(text.data(), text.size(), &offset);
      if (codepoint == '\n' || codepoint == '\r') {
        if (codepoint == '\r' && offset < text.size() && text[offset] == '\n')
          ++offset;
        Token token;
        token.run_index = run_index;
        token.offset = start;
        token.length = offset - start;
        token.line_break = true;
        tokens->push_back(std::move(token));
        continue;
      }
      const bool whitespace = is_break_space(codepoint);
      size_t end = offset;
      while (end < text.size()) {
        size_t next = end;
        const uint32_t next_codepoint =
            decode_utf8(text.data(), text.size(), &next);
        if (next_codepoint == '\n' || next_codepoint == '\r' ||
            is_break_space(next_codepoint) != whitespace)
          break;
        end = next;
      }
      Token token;
      token.run_index = run_index;
      token.offset = start;
      token.length = end - start;
      token.whitespace = whitespace;
      if (!whitespace && !shape_token(token, run, options)) return false;
      tokens->push_back(std::move(token));
      offset = end;
    }
  }
  return true;
}

void finish_line(plainroot_render_text_paragraph_layout* paragraph,
                 std::vector<Token>* current, float line_spacing,
                 const plainroot_render_text_metrics_v1& empty_metrics,
                 std::span<const Run> runs, uint32_t direction,
                 float max_width) {
  float ascent = empty_metrics.ascent;
  float descent = empty_metrics.descent;
  float line_gap = empty_metrics.line_gap;
  float width = 0.0F;
  for (const auto& token : *current) {
    if (token.layout == nullptr && runs[token.run_index].object_width == 0) continue;
    ascent = std::max(ascent, token.metrics.ascent);
    descent = std::max(descent, token.metrics.descent);
    line_gap = std::max(line_gap, token.metrics.line_gap);
    width += token.metrics.advance_x;
  }
  const float line_origin = direction == PLAINROOT_RENDER_TEXT_RTL &&
                                    max_width > width
                                ? max_width - width
                                : 0.0F;
  std::vector<size_t> visual_order(current->size());
  std::iota(visual_order.begin(), visual_order.end(), 0);
  std::string logical_text;
  std::vector<size_t> codepoint_tokens;
  for (size_t token_index = 0; token_index < current->size(); ++token_index) {
    const auto& token = (*current)[token_index];
    const auto& source = runs[token.run_index];
    const size_t start = logical_text.size();
    if (source.object_width > 0) logical_text.append("\xef\xbf\xbc");
    else logical_text.append(source.text.substr(token.offset, token.length));
    size_t offset = start;
    const size_t end = logical_text.size();
    while (offset < end) {
      decode_utf8(logical_text.data(), end, &offset);
      codepoint_tokens.push_back(token_index);
    }
  }
  if (!codepoint_tokens.empty() &&
      codepoint_tokens.size() <=
          static_cast<size_t>(std::numeric_limits<FriBidiStrIndex>::max())) {
    std::vector<FriBidiChar> logical;
    logical.reserve(codepoint_tokens.size());
    size_t offset = 0;
    while (offset < logical_text.size())
      logical.push_back(static_cast<FriBidiChar>(decode_utf8(
          logical_text.data(), logical_text.size(), &offset)));
    std::vector<FriBidiStrIndex> logical_to_visual(logical.size());
    std::vector<FriBidiLevel> levels(logical.size());
    FriBidiParType base_direction = direction == PLAINROOT_RENDER_TEXT_RTL
                                        ? FRIBIDI_PAR_RTL
                                        : FRIBIDI_PAR_LTR;
    if (fribidi_log2vis(logical.data(),
                        static_cast<FriBidiStrIndex>(logical.size()),
                        &base_direction, nullptr, logical_to_visual.data(),
                        nullptr, levels.data()) != 0) {
      std::vector<FriBidiStrIndex> token_visual_start(
          current->size(), std::numeric_limits<FriBidiStrIndex>::max());
      for (size_t index = 0; index < codepoint_tokens.size(); ++index) {
        auto& visual_start = token_visual_start[codepoint_tokens[index]];
        visual_start = std::min(visual_start, logical_to_visual[index]);
      }
      std::stable_sort(visual_order.begin(), visual_order.end(),
                       [&](size_t left, size_t right) {
                         return token_visual_start[left] <
                                token_visual_start[right];
                       });
    } else if (direction == PLAINROOT_RENDER_TEXT_RTL) {
      std::reverse(visual_order.begin(), visual_order.end());
    }
  } else if (direction == PLAINROOT_RENDER_TEXT_RTL) {
    std::reverse(visual_order.begin(), visual_order.end());
  }
  float consumed_width = 0.0F;
  const size_t line_index = paragraph->lines.size();
  const float line_height = ascent + descent + line_gap;
  const float line_top = paragraph->height;
  for (size_t token_index : visual_order) {
    auto& token = (*current)[token_index];
    const bool object = runs[token.run_index].object_width > 0;
    if (token.layout == nullptr && !object) continue;
    plainroot_render_text_paragraph_layout::Fragment fragment;
    fragment.run_index = token.run_index;
    fragment.source_offset = token.offset;
    fragment.source_length = token.length;
    fragment.line_index = line_index;
    const float fragment_left = line_origin + consumed_width;
    fragment.x = fragment_left;
    fragment.baseline = line_top + ascent;
    fragment.layout = token.layout;
    if (object) {
      fragment.object_width = token.metrics.advance_x;
      fragment.object_height = token.metrics.ascent;
    }
    token.layout = nullptr;
    paragraph->fragments.push_back(fragment);
    consumed_width += token.metrics.advance_x;
  }
  paragraph->lines.push_back({width, line_height, line_top + ascent});
  paragraph->width = std::max(paragraph->width, width);
  paragraph->height += line_height;
  if (line_spacing > 0.0F) paragraph->height += line_spacing;
  current->clear();
}

template<class SourceRun>
plainroot_render_text_paragraph_layout* create_paragraph(
    const plainroot_render_text_context* context,
    const plainroot_render_text_paragraph_options_v2* options,
    const SourceRun* input, size_t run_count) {
  if (context == nullptr || options == nullptr ||
      options->struct_size != sizeof(*options) ||
      options->base.struct_size != sizeof(options->base) ||
      (run_count != 0 && input == nullptr) ||
      !std::isfinite(options->base.max_width) || options->base.max_width < 0.0F ||
      !std::isfinite(options->base.font_size) || options->base.font_size <= 0.0F ||
      options->base.font_size > 4096.0F ||
      !std::isfinite(options->base.line_spacing) || options->base.line_spacing < 0.0F ||
      !std::isfinite(options->font_weight) || options->font_weight < 1.0F ||
      options->font_weight > 1000.0F ||
      !std::isfinite(options->letter_spacing) ||
      std::abs(options->letter_spacing) > 4096.0F ||
      !std::isfinite(options->line_height) || options->line_height < 0.0F ||
      options->line_height > 16384.0F ||
      (options->base.direction != PLAINROOT_RENDER_TEXT_LTR &&
       options->base.direction != PLAINROOT_RENDER_TEXT_RTL))
    return nullptr;
  try {
    std::vector<Run> runs;
    runs.reserve(run_count);
    for (size_t index = 0; index < run_count; ++index) {
      const auto& source = input[index];
      if (source.struct_size != sizeof(source)) return nullptr;
      Run run{{}, context, options->font_weight};
      const auto& base = [&]() -> const plainroot_render_text_run_v1& {
        if constexpr (std::is_same_v<SourceRun, plainroot_render_text_run_v1>) {
          return source;
        } else {
          const auto& styled = [&]() -> const plainroot_render_text_run_v2& {
            if constexpr (std::is_same_v<SourceRun, plainroot_render_text_run_v3>) {
              run.object_width = source.object_width;
              run.object_height = source.object_height;
              return source.base;
            } else {
              return source;
            }
          }();
          if (styled.context != nullptr) run.context = styled.context;
          if (styled.font_weight != 0) run.weight = styled.font_weight;
          return styled.base;
        }
      }();
      if (base.struct_size != sizeof(base) ||
          (run.object_width == 0) != (run.object_height == 0) ||
          !std::isfinite(run.object_width) || run.object_width < 0 || run.object_width > 16384 ||
          !std::isfinite(run.object_height) || run.object_height < 0 || run.object_height > 16384 ||
          (base.utf8_length != 0 && base.utf8 == nullptr) ||
          !std::isfinite(run.weight) || run.weight < 1.0F || run.weight > 1000.0F)
        return nullptr;
      run.text = {base.utf8 == nullptr ? "" : base.utf8, base.utf8_length};
      runs.push_back(run);
    }
    std::vector<Token> tokens;
    if (!collect_tokens(*options, runs, &tokens))
      return nullptr;
    plainroot_render_text_layout_options_v2 empty_options{};
    empty_options.struct_size = sizeof(empty_options);
    empty_options.base.struct_size = sizeof(empty_options.base);
    empty_options.base.font_size = options->base.font_size;
    empty_options.base.direction = options->base.direction;
    empty_options.base.script_tag = options->base.script_tag;
    empty_options.base.language = options->base.language;
    empty_options.font_weight = options->font_weight;
    empty_options.letter_spacing = options->letter_spacing;
    empty_options.line_height = options->line_height;
    std::unique_ptr<plainroot_render_text_layout, decltype(
        &plainroot_render_text_layout_destroy)> empty_layout(
            plainroot_render_text_layout_create_v2(context, &empty_options),
            plainroot_render_text_layout_destroy);
    if (empty_layout == nullptr) return nullptr;
    plainroot_render_text_metrics_v1 empty_metrics{};
    empty_metrics.struct_size = sizeof(empty_metrics);
    if (!plainroot_render_text_layout_metrics_v1(empty_layout.get(),
                                                &empty_metrics))
      return nullptr;
    auto paragraph = std::make_unique<plainroot_render_text_paragraph_layout>();
    std::vector<Token> current;
    std::vector<Token> pending_space;
    float current_width = 0.0F;
    bool has_content = false;
    auto append_pending = [&]() {
      for (auto& space : pending_space) {
        if (space.layout != nullptr) {
          current_width += space.metrics.advance_x;
          current.push_back(std::move(space));
        }
      }
      pending_space.clear();
    };
    auto discard_pending = [&]() {
      pending_space.clear();
    };
    for (auto& token : tokens) {
      if (token.line_break) {
        discard_pending();
        finish_line(paragraph.get(), &current, options->base.line_spacing,
                    empty_metrics, runs, options->base.direction,
                    options->base.max_width);
        current_width = 0.0F;
        has_content = false;
        continue;
      }
      if (token.whitespace) {
        // Shape spaces with the same contract as words so their width follows
        // the selected font. Whitespace-only input still produces line boxes.
        if (!shape_token(token, runs[token.run_index], *options)) return nullptr;
        pending_space.push_back(std::move(token));
        continue;
      }
      const float pending_width = [&]() {
        float width = 0.0F;
        for (const auto& space : pending_space)
          if (space.layout != nullptr) width += space.metrics.advance_x;
        return width;
      }();
      const float word_width = token.metrics.advance_x;
      if (options->base.max_width > 0.0F && has_content &&
          current_width + pending_width + word_width > options->base.max_width) {
        discard_pending();
        finish_line(paragraph.get(), &current, options->base.line_spacing,
                    empty_metrics, runs, options->base.direction,
                    options->base.max_width);
        current_width = 0.0F;
        has_content = false;
      } else {
        append_pending();
      }
      current_width += word_width;
      current.push_back(std::move(token));
      has_content = true;
    }
    discard_pending();
    const bool ends_with_break = !tokens.empty() && tokens.back().line_break;
    if (!current.empty() || paragraph->lines.empty() || ends_with_break)
      finish_line(paragraph.get(), &current, options->base.line_spacing,
                  empty_metrics, runs, options->base.direction,
                  options->base.max_width);
    if (!paragraph->lines.empty() && options->base.line_spacing > 0.0F)
      paragraph->height -= options->base.line_spacing;
    return paragraph.release();
  } catch (...) {
    return nullptr;
  }
}

}  // namespace

extern "C" {

plainroot_render_text_paragraph_layout*
plainroot_render_text_paragraph_layout_create_v4(
    const plainroot_render_text_context* context,
    const plainroot_render_text_paragraph_options_v2* options,
    const plainroot_render_text_run_v3* runs, size_t run_count) {
  if (runs != nullptr)
    for (size_t index = 0; index < run_count; ++index)
      if (runs[index].base.struct_size != sizeof(runs[index].base)) return nullptr;
  return create_paragraph(context, options, runs, run_count);
}

plainroot_render_text_paragraph_layout*
plainroot_render_text_paragraph_layout_create_v3(
    const plainroot_render_text_context* context,
    const plainroot_render_text_paragraph_options_v2* options,
    const plainroot_render_text_run_v2* runs, size_t run_count) {
  return create_paragraph(context, options, runs, run_count);
}

plainroot_render_text_paragraph_layout*
plainroot_render_text_paragraph_layout_create_v2(
    const plainroot_render_text_context* context,
    const plainroot_render_text_paragraph_options_v2* options,
    const plainroot_render_text_run_v1* runs, size_t run_count) {
  return create_paragraph(context, options, runs, run_count);
}

plainroot_render_text_paragraph_layout*
plainroot_render_text_paragraph_layout_create_v1(
    const plainroot_render_text_context* context,
    const plainroot_render_text_paragraph_options_v1* options,
    const plainroot_render_text_run_v1* runs, size_t run_count) {
  if (options == nullptr || options->struct_size != sizeof(*options))
    return nullptr;
  plainroot_render_text_paragraph_options_v2 upgraded{};
  upgraded.struct_size = sizeof(upgraded);
  upgraded.base = *options;
  upgraded.font_weight = 400.0F;
  return plainroot_render_text_paragraph_layout_create_v2(
      context, &upgraded, runs, run_count);
}

void plainroot_render_text_paragraph_layout_destroy(
    plainroot_render_text_paragraph_layout* paragraph) {
  delete paragraph;
}

int plainroot_render_text_paragraph_layout_metrics_v1(
    const plainroot_render_text_paragraph_layout* paragraph,
    plainroot_render_text_paragraph_metrics_v1* metrics) {
  if (paragraph == nullptr || metrics == nullptr ||
      metrics->struct_size != sizeof(*metrics))
    return 0;
  *metrics = {sizeof(*metrics), paragraph->width, paragraph->height,
              paragraph->lines.size(), paragraph->fragments.size()};
  return 1;
}

int plainroot_render_text_paragraph_layout_line_v1(
    const plainroot_render_text_paragraph_layout* paragraph, size_t index,
    plainroot_render_text_paragraph_line_v1* line) {
  if (paragraph == nullptr || line == nullptr ||
      line->struct_size != sizeof(*line) || index >= paragraph->lines.size())
    return 0;
  const auto& source = paragraph->lines[index];
  *line = {sizeof(*line), source.width, source.height, source.baseline};
  return 1;
}

int plainroot_render_text_paragraph_layout_fragment_v1(
    const plainroot_render_text_paragraph_layout* paragraph, size_t index,
    plainroot_render_text_paragraph_fragment_v1* fragment) {
  if (paragraph == nullptr || fragment == nullptr ||
      fragment->struct_size != sizeof(*fragment) ||
      index >= paragraph->fragments.size())
    return 0;
  const auto& source = paragraph->fragments[index];
  *fragment = {sizeof(*fragment), source.run_index, source.source_offset,
               source.source_length, source.line_index, source.x,
               source.baseline, source.layout};
  return 1;
}

int plainroot_render_text_paragraph_layout_fragment_v2(
    const plainroot_render_text_paragraph_layout* paragraph, size_t index,
    plainroot_render_text_paragraph_fragment_v2* fragment) {
  if (fragment == nullptr || fragment->struct_size != sizeof(*fragment) ||
      !plainroot_render_text_paragraph_layout_fragment_v1(paragraph, index, &fragment->base))
    return 0;
  fragment->object_width = paragraph->fragments[index].object_width;
  fragment->object_height = paragraph->fragments[index].object_height;
  return 1;
}

}  // extern "C"
