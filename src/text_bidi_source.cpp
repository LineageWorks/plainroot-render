#include "text_bidi_source.hpp"

#include <algorithm>
#include <climits>
#include <cstring>
#include <limits>

#include <unicode/utf8.h>

namespace plainroot::render::prototype::detail {
namespace {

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

BidiExplicitWindowStatus read_exact(const BidiParagraphSource &source,
                                    std::uint32_t byte_offset, char *buffer,
                                    std::size_t length) {
  if (validate_bidi_source(source) != BidiExplicitWindowStatus::ok ||
      buffer == nullptr || byte_offset > source.byte_length ||
      length > source.byte_length - byte_offset)
    return BidiExplicitWindowStatus::invalid_request;
  std::size_t total = 0;
  while (total < length) {
    std::size_t bytes_read = 0;
    const auto status = source.read_at(
        source.user_data, byte_offset + static_cast<std::uint32_t>(total),
        buffer + total, length - total, &bytes_read);
    if (status != BidiSourceReadStatus::ok)
      return map_read_status(status);
    if (bytes_read == 0 || bytes_read > length - total)
      return BidiExplicitWindowStatus::source_read_failed;
    total += bytes_read;
  }
  return BidiExplicitWindowStatus::ok;
}

} // namespace

BidiExplicitWindowStatus
validate_bidi_source(const BidiParagraphSource &source) {
  if (source.read_at == nullptr || source.byte_length == 0 ||
      source.byte_length > static_cast<std::uint32_t>(INT32_MAX) ||
      source.identity == 0 || source.revision == 0)
    return BidiExplicitWindowStatus::invalid_request;
  return BidiExplicitWindowStatus::ok;
}

BidiExplicitWindowStatus
bidi_source_utf8_boundary(const BidiParagraphSource &source,
                          std::uint32_t byte_offset, bool *is_boundary,
                          std::uint64_t *source_bytes_read) {
  if (validate_bidi_source(source) != BidiExplicitWindowStatus::ok ||
      is_boundary == nullptr || byte_offset > source.byte_length)
    return BidiExplicitWindowStatus::invalid_request;
  if (byte_offset == 0 || byte_offset == source.byte_length) {
    *is_boundary = true;
    return BidiExplicitWindowStatus::ok;
  }
  char byte = 0;
  const auto status = read_exact(source, byte_offset, &byte, 1);
  if (status != BidiExplicitWindowStatus::ok)
    return status;
  if (source_bytes_read != nullptr)
    ++*source_bytes_read;
  *is_boundary = (static_cast<unsigned char>(byte) & 0xc0u) != 0x80u;
  return BidiExplicitWindowStatus::ok;
}

BidiExplicitWindowStatus BidiUtf8Scanner::seek(std::uint32_t byte_offset) {
  if (validate_bidi_source(source_) != BidiExplicitWindowStatus::ok ||
      byte_offset > source_.byte_length)
    return BidiExplicitWindowStatus::invalid_request;
  next_read_offset_ = byte_offset;
  buffer_offset_ = byte_offset;
  buffer_size_ = 0;
  cursor_ = 0;
  eof_ = byte_offset == source_.byte_length;
  source_bytes_read_ = 0;
  return BidiExplicitWindowStatus::ok;
}

BidiExplicitWindowStatus BidiUtf8Scanner::refill() {
  const std::size_t remaining = buffer_size_ - cursor_;
  if (remaining > 3 ||
      buffer_offset_ > std::numeric_limits<std::uint32_t>::max() - cursor_)
    return BidiExplicitWindowStatus::invalid_request;

  if (remaining != 0)
    std::memmove(buffer_.data(), buffer_.data() + cursor_, remaining);
  buffer_offset_ += static_cast<std::uint32_t>(cursor_);
  buffer_size_ = remaining;
  cursor_ = 0;
  if (next_read_offset_ == source_.byte_length) {
    eof_ = true;
    return BidiExplicitWindowStatus::ok;
  }

  const std::size_t available = kReadChunkBytes;
  const std::size_t requested =
      std::min<std::size_t>(available, source_.byte_length - next_read_offset_);
  std::size_t total = 0;
  while (total < requested) {
    std::size_t bytes_read = 0;
    const auto read_status = source_.read_at(
        source_.user_data,
        next_read_offset_ + static_cast<std::uint32_t>(total),
        buffer_.data() + buffer_size_ + total, requested - total, &bytes_read);
    if (read_status != BidiSourceReadStatus::ok)
      return map_read_status(read_status);
    if (bytes_read == 0 || bytes_read > requested - total)
      return BidiExplicitWindowStatus::source_read_failed;
    total += bytes_read;
    source_bytes_read_ += bytes_read;
  }
  next_read_offset_ += static_cast<std::uint32_t>(requested);
  buffer_size_ += requested;
  eof_ = next_read_offset_ == source_.byte_length;
  return BidiExplicitWindowStatus::ok;
}

BidiExplicitWindowStatus BidiUtf8Scanner::next(std::uint32_t *byte_start,
                                               std::uint32_t *byte_end,
                                               std::uint32_t *codepoint,
                                               bool *has_value) {
  if (byte_start == nullptr || byte_end == nullptr || codepoint == nullptr ||
      has_value == nullptr)
    return BidiExplicitWindowStatus::invalid_request;
  *has_value = false;

  while (buffer_size_ - cursor_ < 4 && !eof_) {
    const auto status = refill();
    if (status != BidiExplicitWindowStatus::ok)
      return status;
  }
  if (cursor_ == buffer_size_)
    return BidiExplicitWindowStatus::ok;

  const std::uint32_t start =
      buffer_offset_ + static_cast<std::uint32_t>(cursor_);
  std::int32_t cursor = static_cast<std::int32_t>(cursor_);
  UChar32 decoded = 0;
  U8_NEXT(reinterpret_cast<const std::uint8_t *>(buffer_.data()), cursor,
          static_cast<std::int32_t>(buffer_size_), decoded);
  if (decoded < 0)
    return BidiExplicitWindowStatus::invalid_utf8;
  if (cursor <= static_cast<std::int32_t>(cursor_))
    return BidiExplicitWindowStatus::invalid_utf8;
  cursor_ = static_cast<std::size_t>(cursor);
  *byte_start = start;
  *byte_end = buffer_offset_ + static_cast<std::uint32_t>(cursor_);
  *codepoint = static_cast<std::uint32_t>(decoded);
  *has_value = true;
  return BidiExplicitWindowStatus::ok;
}

BidiExplicitWindowStatus BidiUtf8Scanner::consume_ascii_digits(
    std::uint32_t maximum_bytes, std::uint32_t *bytes_consumed) {
  return consume_ascii_run(AsciiRunKind::digits, maximum_bytes,
                           bytes_consumed);
}

BidiExplicitWindowStatus BidiUtf8Scanner::consume_ascii_paragraph_neutrals(
    std::uint32_t maximum_bytes, std::uint32_t *bytes_consumed) {
  return consume_ascii_run(AsciiRunKind::paragraph_neutrals, maximum_bytes,
                           bytes_consumed);
}

BidiExplicitWindowStatus BidiUtf8Scanner::consume_ascii_run(
    AsciiRunKind kind, std::uint32_t maximum_bytes,
    std::uint32_t *bytes_consumed) {
  if (bytes_consumed == nullptr)
    return BidiExplicitWindowStatus::invalid_request;
  *bytes_consumed = 0;

  while (*bytes_consumed < maximum_bytes) {
    if (cursor_ == buffer_size_) {
      if (eof_)
        break;
      const auto status = refill();
      if (status != BidiExplicitWindowStatus::ok)
        return status;
      if (cursor_ == buffer_size_)
        break;
    }

    const auto byte = static_cast<unsigned char>(buffer_[cursor_]);
    bool accepted = false;
    if (kind == AsciiRunKind::digits) {
      accepted = byte >= '0' && byte <= '9';
    } else {
      const bool printable_ascii = byte >= 0x20 && byte <= 0x7e;
      const bool ascii_letter = (byte >= 'A' && byte <= 'Z') ||
                                (byte >= 'a' && byte <= 'z');
      accepted = printable_ascii && !ascii_letter;
    }
    if (!accepted)
      break;

    ++cursor_;
    ++*bytes_consumed;
  }
  return BidiExplicitWindowStatus::ok;
}

} // namespace plainroot::render::prototype::detail
