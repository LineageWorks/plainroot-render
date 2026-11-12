#ifndef PLAINROOT_RENDER_TEXT_BIDI_N0_SOURCE_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_N0_SOURCE_HPP

#include "text_bidi_weak_window.hpp"

#include <cstdint>
#include <memory>

namespace plainroot::render::prototype::detail {
struct BidiWeakStepResult;
struct BidiN0WeakStateSnapshot final {
  std::uint32_t pending_et_start_byte_offset;
  bool pending_et_run;
};
} // namespace plainroot::render::prototype::detail

namespace plainroot::render::prototype::source_impl {

class BidiN0SourceBuilder final {
public:
  BidiN0SourceBuilder(std::uint32_t source_byte_length,
                      std::uint8_t paragraph_level);
  ~BidiN0SourceBuilder();
  BidiN0SourceBuilder(BidiN0SourceBuilder &&) noexcept;
  BidiN0SourceBuilder &operator=(BidiN0SourceBuilder &&) noexcept;

  BidiN0SourceBuilder(const BidiN0SourceBuilder &) = delete;
  BidiN0SourceBuilder &operator=(const BidiN0SourceBuilder &) = delete;

  void consume(std::uint32_t codepoint, std::uint32_t source_byte_start,
               std::uint32_t source_byte_end,
               detail::BidiN0WeakStateSnapshot state_before,
               bool pending_et_after,
               const detail::BidiWeakStepResult &step);
  void consume_strong_run(std::uint32_t source_byte_start,
                          std::uint32_t source_byte_end,
                          std::int8_t resolved_type,
                          std::uint32_t codepoint_count);
  void finish_pending(detail::BidiN0WeakStateSnapshot state_before,
                      const detail::BidiWeakStepResult &step);
  void finish(BidiWeakIndex *index);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

BidiExplicitWindowStatus apply_source_bidi_n0_window(
    const BidiWeakIndex &index, const detail::BidiParagraphSource &source,
    std::uint32_t window_byte_offset, std::uint32_t window_byte_length,
    BidiExplicitWindow *window);

} // namespace plainroot::render::prototype::source_impl

#endif
