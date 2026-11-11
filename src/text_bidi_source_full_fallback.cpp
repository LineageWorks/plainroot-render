#include "text_bidi_source_full_fallback.hpp"

#include <plainroot/render/text.h>

#include <algorithm>
#include <array>
#include <limits>
#include <numeric>

#include <fribidi.h>
#include <unicode/uchar.h>
#include <unicode/utf8.h>

namespace plainroot::render::prototype::detail {
namespace {

constexpr std::size_t kReadChunkBytes = 64 * 1024;
constexpr std::size_t kMaximumVisualRuns = 16 * 1024;

BidiExplicitWindowStatus map_read_status(BidiSourceReadStatus status) {
  switch (status) {
  case BidiSourceReadStatus::ok:
    return BidiExplicitWindowStatus::ok;
  case BidiSourceReadStatus::cancelled:
    return BidiExplicitWindowStatus::cancelled;
  case BidiSourceReadStatus::source_changed:
    return BidiExplicitWindowStatus::source_changed;
  case BidiSourceReadStatus::io_error:
    return BidiExplicitWindowStatus::source_read_failed;
  }
  return BidiExplicitWindowStatus::source_read_failed;
}

BidiExplicitWindowStatus read_complete_source(const BidiParagraphSource &source,
                                              std::vector<char> *bytes,
                                              std::uint64_t *bytes_read) {
  if (bytes == nullptr || bytes_read == nullptr)
    return BidiExplicitWindowStatus::invalid_request;
  bytes->resize(source.byte_length);
  *bytes_read = 0;
  std::size_t offset = 0;
  while (offset < bytes->size()) {
    const std::size_t chunk_size =
        std::min(kReadChunkBytes, bytes->size() - offset);
    std::size_t chunk_read = 0;
    while (chunk_read < chunk_size) {
      std::size_t count = 0;
      const auto status = source.read_at(
          source.user_data, static_cast<std::uint32_t>(offset + chunk_read),
          bytes->data() + offset + chunk_read, chunk_size - chunk_read, &count);
      if (status != BidiSourceReadStatus::ok)
        return map_read_status(status);
      if (count == 0 || count > chunk_size - chunk_read)
        return BidiExplicitWindowStatus::source_read_failed;
      chunk_read += count;
      *bytes_read += count;
    }
    offset += chunk_size;
  }
  return BidiExplicitWindowStatus::ok;
}

} // namespace

BidiExplicitWindowStatus
BidiFullFallbackSourceAnalysis::build(const BidiParagraphSource &source,
                                      std::uint32_t paragraph_direction) {
  if (validate_bidi_source(source) != BidiExplicitWindowStatus::ok ||
      (paragraph_direction != PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO &&
       paragraph_direction != PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR &&
       paragraph_direction != PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL))
    return BidiExplicitWindowStatus::invalid_request;
  if (source.byte_length > kBidiFullFallbackSourceMaximumBytes)
    return BidiExplicitWindowStatus::resource_limit;

  auto status = read_complete_source(source, &utf8_, &source_bytes_read_);
  if (status != BidiExplicitWindowStatus::ok)
    return status;

  struct Codepoint final {
    FriBidiChar value;
    std::uint32_t byte_start;
    std::uint32_t byte_end;
  };

  try {
    std::vector<Codepoint> codepoints;
    std::vector<FriBidiChar> logical;
    std::vector<FriBidiStrIndex> logical_to_visual;
    std::vector<FriBidiLevel> levels;
    codepoints.reserve(utf8_.size());
    logical.reserve(utf8_.size());

    const auto *source_bytes =
        reinterpret_cast<const std::uint8_t *>(utf8_.data());
    std::int32_t cursor = 0;
    while (cursor < static_cast<std::int32_t>(utf8_.size())) {
      const std::int32_t start = cursor;
      UChar32 codepoint = 0;
      U8_NEXT(source_bytes, cursor, static_cast<std::int32_t>(utf8_.size()),
              codepoint);
      if (codepoint < 0 || cursor <= start)
        return BidiExplicitWindowStatus::invalid_utf8;
      source_bytes_scanned_ = static_cast<std::uint32_t>(cursor);
      if (u_charDirection(codepoint) == U_BLOCK_SEPARATOR)
        return BidiExplicitWindowStatus::paragraph_separator;
      codepoints.push_back({static_cast<FriBidiChar>(codepoint),
                            static_cast<std::uint32_t>(start),
                            static_cast<std::uint32_t>(cursor)});
      logical.push_back(static_cast<FriBidiChar>(codepoint));
    }

    if (logical.empty() ||
        logical.size() > static_cast<std::size_t>(
                             std::numeric_limits<FriBidiStrIndex>::max()))
      return BidiExplicitWindowStatus::resource_limit;
    logical_to_visual.resize(logical.size());
    levels.resize(logical.size());

    FriBidiParType base_direction = FRIBIDI_PAR_ON;
    if (paragraph_direction == PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_LTR)
      base_direction = FRIBIDI_PAR_LTR;
    else if (paragraph_direction ==
             PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_RTL)
      base_direction = FRIBIDI_PAR_RTL;
    if (fribidi_log2vis(logical.data(),
                        static_cast<FriBidiStrIndex>(logical.size()),
                        &base_direction, nullptr, logical_to_visual.data(),
                        nullptr, levels.data()) == 0)
      return BidiExplicitWindowStatus::resource_limit;
    paragraph_level_ = FRIBIDI_IS_RTL(base_direction) ? 1 : 0;

    struct LogicalRun final {
      BidiSourceVisualRun run;
      FriBidiStrIndex visual_first;
    };
    std::vector<LogicalRun> logical_runs;
    logical_runs.reserve(std::min(codepoints.size(), kMaximumVisualRuns));
    for (std::size_t first = 0; first < codepoints.size();) {
      const FriBidiLevel level = levels[first];
      std::size_t end = first + 1;
      while (end < codepoints.size() && levels[end] == level)
        ++end;

      FriBidiStrIndex visual_first = logical_to_visual[first];
      for (std::size_t index = first + 1; index < end; ++index)
        visual_first = std::min(visual_first, logical_to_visual[index]);
      logical_runs.push_back(
          {{codepoints[first].byte_start, codepoints[end - 1].byte_end,
            static_cast<std::uint8_t>(level)},
           visual_first});
      if (logical_runs.size() > kMaximumVisualRuns)
        return BidiExplicitWindowStatus::resource_limit;
      first = end;
    }
    std::stable_sort(logical_runs.begin(), logical_runs.end(),
                     [](const LogicalRun &left, const LogicalRun &right) {
                       return left.visual_first < right.visual_first;
                     });
    visual_runs_.reserve(logical_runs.size());
    for (const auto &logical_run : logical_runs)
      visual_runs_.push_back(logical_run.run);
  } catch (...) {
    return BidiExplicitWindowStatus::resource_limit;
  }

  return BidiExplicitWindowStatus::ok;
}

BidiExplicitWindowStatus BidiFullFallbackSourceAnalysis::resolve_window(
    std::uint32_t byte_offset, std::uint32_t byte_length,
    std::vector<BidiSourceVisualRun> *visual_runs) const {
  if (visual_runs == nullptr || byte_length == 0 ||
      byte_offset > utf8_.size() || byte_length > utf8_.size() - byte_offset)
    return BidiExplicitWindowStatus::invalid_request;
  const std::uint32_t byte_end = byte_offset + byte_length;
  if ((byte_offset != 0 &&
       (static_cast<unsigned char>(utf8_[byte_offset]) & 0xc0u) == 0x80u) ||
      (byte_end != utf8_.size() &&
       (static_cast<unsigned char>(utf8_[byte_end]) & 0xc0u) == 0x80u))
    return BidiExplicitWindowStatus::invalid_request;

  visual_runs->clear();
  try {
    for (const auto &run : visual_runs_) {
      const std::uint32_t start = std::max(byte_offset, run.byte_start);
      const std::uint32_t end = std::min(byte_end, run.byte_end);
      if (start < end)
        visual_runs->push_back({start, end, run.level});
    }
  } catch (...) {
    visual_runs->clear();
    return BidiExplicitWindowStatus::resource_limit;
  }
  return visual_runs->empty() ? BidiExplicitWindowStatus::resource_limit
                              : BidiExplicitWindowStatus::ok;
}

std::size_t BidiFullFallbackSourceAnalysis::retained_capacity_bytes() const {
  return utf8_.capacity() +
         visual_runs_.capacity() * sizeof(BidiSourceVisualRun);
}

} // namespace plainroot::render::prototype::detail
