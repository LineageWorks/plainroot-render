#ifndef PLAINROOT_RENDER_TEXT_BIDI_SOURCE_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_SOURCE_HPP

#include "text_bidi_explicit_window.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace plainroot::render::prototype::detail {

enum class BidiSourceReadStatus { ok, cancelled, source_changed, io_error };

using BidiSourceReadAt = BidiSourceReadStatus (*)(void *user_data,
                                                  std::uint32_t byte_offset,
                                                  char *destination,
                                                  std::size_t requested_bytes,
                                                  std::size_t *bytes_read);

/* Immutable byte source for a single logical paragraph. The caller guarantees
 * that identity and revision describe the exact bytes returned by read_at and
 * keeps user_data valid while an analysis or query is running. A read callback
 * may return cancelled to stop an analysis at its next source read; scanner
 * processing between reads is bounded by the 64 KiB input buffer. */
struct BidiParagraphSource final {
  void *user_data = nullptr;
  BidiSourceReadAt read_at = nullptr;
  std::uint32_t byte_length = 0;
  std::uint64_t identity = 0;
  std::uint64_t revision = 0;
};

class BidiUtf8Scanner final {
public:
  explicit BidiUtf8Scanner(const BidiParagraphSource &source)
      : source_(source) {}

  BidiExplicitWindowStatus seek(std::uint32_t byte_offset);
  BidiExplicitWindowStatus next(std::uint32_t *byte_start,
                                std::uint32_t *byte_end,
                                std::uint32_t *codepoint, bool *has_value);
  BidiExplicitWindowStatus consume_ascii_digits(std::uint32_t maximum_bytes,
                                               std::uint32_t *bytes_consumed);
  BidiExplicitWindowStatus
  consume_ascii_paragraph_neutrals(std::uint32_t maximum_bytes,
                                   std::uint32_t *bytes_consumed);
  std::uint64_t source_bytes_read() const { return source_bytes_read_; }

private:
  enum class AsciiRunKind { digits, paragraph_neutrals };

  BidiExplicitWindowStatus refill();
  BidiExplicitWindowStatus consume_ascii_run(AsciiRunKind kind,
                                             std::uint32_t maximum_bytes,
                                             std::uint32_t *bytes_consumed);

  static constexpr std::size_t kReadChunkBytes = 64 * 1024;
  const BidiParagraphSource &source_;
  std::array<char, kReadChunkBytes + 4> buffer_{};
  std::uint32_t next_read_offset_ = 0;
  std::uint32_t buffer_offset_ = 0;
  std::size_t buffer_size_ = 0;
  std::size_t cursor_ = 0;
  std::uint64_t source_bytes_read_ = 0;
  bool eof_ = false;
};

BidiExplicitWindowStatus
validate_bidi_source(const BidiParagraphSource &source);
BidiExplicitWindowStatus
bidi_source_utf8_boundary(const BidiParagraphSource &source,
                          std::uint32_t byte_offset, bool *is_boundary,
                          std::uint64_t *source_bytes_read = nullptr);

} // namespace plainroot::render::prototype::detail

#endif
