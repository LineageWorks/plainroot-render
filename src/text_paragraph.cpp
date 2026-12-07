#include <plainroot/render/text.h>

#include "text_internal.hpp"

#include <fribidi.h>
#include <unicode/utf8.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numeric>
#include <span>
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
  size_t first_character = 0;
  size_t first_piece = 0;
  size_t piece_count = 0;
  float width = 0;
};

struct LayoutDestroy {
  void operator()(plainroot_render_text_layout* layout) const {
    plainroot_render_text_layout_destroy(layout);
  }
};

struct Piece {
  size_t run_index;
  size_t offset;
  size_t length;
  size_t first_character;
  size_t character_count;
  std::unique_ptr<plainroot_render_text_layout, LayoutDestroy> layout{};
  plainroot_render_text_metrics_v1 metrics{};
};

struct BidiText {
  std::vector<FriBidiCharType> types;
  std::vector<FriBidiLevel> levels;
  std::vector<FriBidiParType> paragraph_bases;
};

constexpr uint32_t invalid_codepoint = std::numeric_limits<uint32_t>::max();

uint32_t decode_utf8(const char* text, size_t length, size_t* offset) {
  const auto* bytes = reinterpret_cast<const uint8_t*>(text + *offset);
  const auto available = static_cast<int32_t>(std::min<size_t>(4, length - *offset));
  int32_t consumed = 0;
  UChar32 value = 0;
  U8_NEXT(bytes, consumed, available, value);
  *offset += consumed;
  return value < 0 ? invalid_codepoint : static_cast<uint32_t>(value);
}

bool is_break_space(uint32_t codepoint) {
  return codepoint == 0x20 || codepoint == 0x1680 ||
         (codepoint >= 0x2000 && codepoint <= 0x200a) ||
         codepoint == 0x205f || codepoint == 0x3000;
}

bool shape_piece(Piece& piece, const Run& run, FriBidiLevel level,
                 const plainroot_render_text_paragraph_options_v2& options) {
  const auto text = run.text.substr(piece.offset, piece.length);
  plainroot_render_text_layout_options_v2 layout_options{};
  layout_options.struct_size = sizeof(layout_options);
  layout_options.base.struct_size = sizeof(layout_options.base);
  layout_options.base.utf8 = text.data();
  layout_options.base.utf8_length = static_cast<uint32_t>(text.size());
  layout_options.base.font_size = options.base.font_size;
  layout_options.base.direction = FRIBIDI_LEVEL_IS_RTL(level)
                                      ? PLAINROOT_RENDER_TEXT_RTL
                                      : PLAINROOT_RENDER_TEXT_LTR;
  layout_options.base.script_tag = options.base.script_tag;
  layout_options.base.language = options.base.language;
  layout_options.font_weight = run.weight;
  layout_options.letter_spacing = options.letter_spacing;
  layout_options.line_height = options.line_height;
  piece.layout.reset(plainroot_render_text_layout_create_v2(run.context, &layout_options));
  piece.metrics.struct_size = sizeof(piece.metrics);
  return piece.layout && plainroot_render_text_layout_metrics_v1(piece.layout.get(), &piece.metrics);
}

bool collect_tokens(std::span<const Run> runs, std::vector<Token>& tokens) {
  for (size_t run_index = 0; run_index < runs.size(); ++run_index) {
    const auto& run = runs[run_index];
    const auto text = run.text;
    if (run.object_width > 0) {
      tokens.push_back({run_index, 0, text.size()});
      continue;
    }
    size_t offset = 0;
    while (offset < text.size()) {
      const size_t start = offset;
      const uint32_t codepoint = decode_utf8(text.data(), text.size(), &offset);
      if (codepoint == invalid_codepoint) return false;
      if (codepoint == '\n' || codepoint == '\r') {
        if (codepoint == '\r' && offset < text.size() && text[offset] == '\n')
          ++offset;
        tokens.push_back({run_index, start, offset - start, false, true});
        continue;
      }
      const bool whitespace = is_break_space(codepoint);
      size_t end = offset;
      while (end < text.size()) {
        size_t next = end;
        const uint32_t next_codepoint =
            decode_utf8(text.data(), text.size(), &next);
        if (next_codepoint == invalid_codepoint) return false;
        if (next_codepoint == '\n' || next_codepoint == '\r' ||
            is_break_space(next_codepoint) != whitespace)
          break;
        end = next;
      }
      tokens.push_back({run_index, start, end - start, whitespace});
      offset = end;
    }
  }
  return true;
}

bool resolve_bidi(std::span<Token> tokens, std::span<const Run> runs,
                  FriBidiParType requested_base, BidiText& bidi) {
  std::vector<FriBidiChar> characters;
  std::vector<size_t> boundaries{0};
  for (auto& token : tokens) {
    token.first_character = characters.size();
    if (token.line_break) {
      boundaries.push_back(characters.size());
      continue;
    }
    const auto& run = runs[token.run_index];
    if (run.object_width > 0) {
      characters.push_back(0xfffc);  // Object replacement character.
      continue;
    }
    size_t offset = token.offset;
    const size_t end = offset + token.length;
    while (offset < end)
      characters.push_back(decode_utf8(run.text.data(), end, &offset));
  }
  boundaries.push_back(characters.size());
  bidi.types.resize(characters.size());
  bidi.levels.resize(characters.size());
  std::vector<FriBidiBracketType> brackets;
  for (size_t index = 1; index < boundaries.size(); ++index) {
    const auto start = boundaries[index - 1];
    const auto count = boundaries[index] - start;
    auto base = requested_base;
    if (count == 0) {
      bidi.paragraph_bases.push_back(base);
      continue;
    }
    if (count > static_cast<size_t>(std::numeric_limits<FriBidiStrIndex>::max())) return false;
    const auto length = static_cast<FriBidiStrIndex>(count);
    brackets.resize(count);
    const auto* paragraph = characters.data() + start;
    auto* types = bidi.types.data() + start;
    fribidi_get_bidi_types(paragraph, length, types);
    fribidi_get_bracket_types(paragraph, length, types, brackets.data());
    if (fribidi_get_par_embedding_levels_ex(
            types, brackets.data(), length, &base, bidi.levels.data() + start) == 0)
      return false;
    bidi.paragraph_bases.push_back(base);
  }
  return true;
}

bool shape_tokens(std::span<Token> tokens, std::span<const Run> runs,
                  const BidiText& bidi,
                  const plainroot_render_text_paragraph_options_v2& options,
                  std::vector<Piece>& pieces) {
  for (auto& token : tokens) {
    if (token.line_break) continue;
    const auto& run = runs[token.run_index];
    token.first_piece = pieces.size();
    if (run.object_width > 0) {
      const float limit = options.base.max_width;
      token.width = limit > 0 ? std::min(run.object_width, limit) : run.object_width;
      Piece object{token.run_index, 0, token.length, token.first_character, 1};
      object.metrics.advance_x = token.width;
      object.metrics.ascent = run.object_height * (token.width / run.object_width);
      pieces.push_back(std::move(object));
    } else {
      size_t offset = token.offset;
      const size_t end = offset + token.length;
      size_t character = token.first_character;
      // Preserve the word as one wrapping unit. A change of bidi level inside
      // it still needs a separate fragment, such as the period in an LTR word
      // at the end of an RTL paragraph.
      while (offset < end) {
        const size_t start = offset;
        const size_t first = character;
        const auto level = bidi.levels[character];
        do {
          decode_utf8(run.text.data(), end, &offset);
          ++character;
        } while (offset < end && bidi.levels[character] == level);
        Piece piece{token.run_index, start, offset - start, first, character - first};
        if (!shape_piece(piece, run, level, options)) return false;
        token.width += piece.metrics.advance_x;
        pieces.push_back(std::move(piece));
      }
    }
    token.piece_count = pieces.size() - token.first_piece;
  }
  return true;
}

bool finish_line(plainroot_render_text_paragraph_layout& paragraph,
                 std::span<Piece> pieces, BidiText& bidi, float line_spacing,
                 const plainroot_render_text_metrics_v1& empty_metrics,
                 float max_width, FriBidiParType base) {
  float ascent = empty_metrics.ascent;
  float descent = empty_metrics.descent;
  float line_gap = empty_metrics.line_gap;
  float width = 0.0F;
  for (const auto& piece : pieces) {
    ascent = std::max(ascent, piece.metrics.ascent);
    descent = std::max(descent, piece.metrics.descent);
    line_gap = std::max(line_gap, piece.metrics.line_gap);
    width += piece.metrics.advance_x;
  }
  const float line_origin = FRIBIDI_IS_RTL(base) && max_width > width
                               ? max_width - width : 0.0F;
  const size_t line_index = paragraph.lines.size();
  const float line_height = ascent + descent + line_gap;
  const float baseline = paragraph.height + ascent;
  if (!pieces.empty()) {
    const size_t first = pieces.front().first_character;
    const auto& last = pieces.back();
    const size_t count = last.first_character + last.character_count - first;
    std::vector<FriBidiStrIndex> visual_to_logical(count);
    std::iota(visual_to_logical.begin(), visual_to_logical.end(), 0);
    // Apply line-level reordering to the levels resolved before wrapping.
    // Glyph shaping already handles combining marks within each fragment.
    if (fribidi_reorder_line(0, bidi.types.data() + first,
            static_cast<FriBidiStrIndex>(count), 0, base,
            bidi.levels.data() + first, nullptr, visual_to_logical.data()) == 0)
      return false;

    std::vector<size_t> character_piece(count);
    for (size_t index = 0; index < pieces.size(); ++index) {
      const auto& piece = pieces[index];
      std::fill_n(character_piece.data() + (piece.first_character - first),
                  piece.character_count, index);
    }
    float x = line_origin;
    for (const auto logical : visual_to_logical) {
      auto& piece = pieces[character_piece[logical]];
      if (static_cast<size_t>(logical) != piece.first_character - first) continue;
      plainroot_render_text_paragraph_layout::Fragment fragment;
      fragment.run_index = piece.run_index;
      fragment.source_offset = piece.offset;
      fragment.source_length = piece.length;
      fragment.line_index = line_index;
      fragment.x = x;
      fragment.baseline = baseline;
      fragment.layout = piece.layout.get();
      if (!piece.layout) {
        fragment.object_width = piece.metrics.advance_x;
        fragment.object_height = piece.metrics.ascent;
      }
      paragraph.fragments.push_back(fragment);
      (void)piece.layout.release();
      x += piece.metrics.advance_x;
    }
  }
  paragraph.lines.push_back({width, line_height, baseline,
      FRIBIDI_IS_RTL(base) ? PLAINROOT_RENDER_TEXT_RTL : PLAINROOT_RENDER_TEXT_LTR});
  paragraph.width = std::max(paragraph.width, width);
  paragraph.height += line_height + line_spacing;
  return true;
}

bool wrap_paragraph(plainroot_render_text_paragraph_layout& paragraph,
                    std::span<const Token> tokens, std::span<Piece> pieces,
                    BidiText& bidi, const plainroot_render_text_paragraph_options_v1& options,
                    const plainroot_render_text_metrics_v1& empty_metrics) {
  size_t begin = 0;
  size_t end = 0;
  size_t paragraph_index = 0;
  float width = 0;
  float pending_space = 0;
  const auto finish = [&] {
    std::span<Piece> line;
    if (begin < end) {
      const size_t first_piece = tokens[begin].first_piece;
      const auto& last = tokens[end - 1];
      line = pieces.subspan(first_piece, last.first_piece + last.piece_count - first_piece);
    }
    return finish_line(paragraph, line, bidi, options.line_spacing, empty_metrics,
                       options.max_width, bidi.paragraph_bases[paragraph_index]);
  };
  for (size_t index = 0; index < tokens.size(); ++index) {
    const auto& token = tokens[index];
    if (token.line_break) {
      if (!finish()) return false;
      ++paragraph_index;
      begin = end = index + 1;
      pending_space = width = 0;
      continue;
    }
    if (token.whitespace) {
      pending_space += token.width;
      continue;
    }
    if (options.max_width > 0 && begin < end &&
        width + pending_space + token.width > options.max_width) {
      if (!finish()) return false;
      begin = index;
      width = token.width;
    } else {
      width += pending_space + token.width;
    }
    end = index + 1;
    pending_space = 0;
  }
  const bool ends_with_break = !tokens.empty() && tokens.back().line_break;
  if ((begin < end || paragraph.lines.empty() || ends_with_break) && !finish()) return false;
  paragraph.height -= options.line_spacing;
  return true;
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
       options->base.direction != PLAINROOT_RENDER_TEXT_RTL &&
       options->base.direction != PLAINROOT_RENDER_TEXT_PARAGRAPH_DEFAULT_LTR &&
       options->base.direction != PLAINROOT_RENDER_TEXT_PARAGRAPH_DEFAULT_RTL))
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
    if (!collect_tokens(runs, tokens)) return nullptr;
    FriBidiParType base = FRIBIDI_PAR_LTR;
    switch (options->base.direction) {
      case PLAINROOT_RENDER_TEXT_RTL: base = FRIBIDI_PAR_RTL; break;
      case PLAINROOT_RENDER_TEXT_PARAGRAPH_DEFAULT_LTR: base = FRIBIDI_PAR_WLTR; break;
      case PLAINROOT_RENDER_TEXT_PARAGRAPH_DEFAULT_RTL: base = FRIBIDI_PAR_WRTL; break;
      default: break;
    }
    BidiText bidi;
    std::vector<Piece> pieces;
    pieces.reserve(tokens.size());
    if (!resolve_bidi(tokens, runs, base, bidi) ||
        !shape_tokens(tokens, runs, bidi, *options, pieces))
      return nullptr;
    plainroot_render_text_layout_options_v2 empty_options{};
    empty_options.struct_size = sizeof(empty_options);
    empty_options.base.struct_size = sizeof(empty_options.base);
    empty_options.base.font_size = options->base.font_size;
    empty_options.base.direction = FRIBIDI_IS_RTL(base)
        ? PLAINROOT_RENDER_TEXT_RTL : PLAINROOT_RENDER_TEXT_LTR;
    empty_options.base.script_tag = options->base.script_tag;
    empty_options.base.language = options->base.language;
    empty_options.font_weight = options->font_weight;
    empty_options.letter_spacing = options->letter_spacing;
    empty_options.line_height = options->line_height;
    const std::unique_ptr<plainroot_render_text_layout, LayoutDestroy> empty_layout(
        plainroot_render_text_layout_create_v2(context, &empty_options));
    if (empty_layout == nullptr) return nullptr;
    plainroot_render_text_metrics_v1 empty_metrics{};
    empty_metrics.struct_size = sizeof(empty_metrics);
    if (!plainroot_render_text_layout_metrics_v1(empty_layout.get(),
                                                &empty_metrics))
      return nullptr;
    auto paragraph = std::make_unique<plainroot_render_text_paragraph_layout>();
    if (!wrap_paragraph(*paragraph, tokens, pieces, bidi, options->base, empty_metrics))
      return nullptr;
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

uint32_t plainroot_render_text_paragraph_layout_line_direction_v1(
    const plainroot_render_text_paragraph_layout* paragraph, size_t index) {
  return paragraph != nullptr && index < paragraph->lines.size()
      ? paragraph->lines[index].direction : 0;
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
