#ifndef PLAINROOT_RENDER_TEXT_BIDI_N0_SOURCE_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_N0_SOURCE_HPP

#include "text_bidi_weak_window.hpp"

#include <cstdint>
#include <memory>

namespace plainroot::render::prototype::detail {
struct BidiWeakPassState;
struct BidiWeakStepResult;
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
               const detail::BidiWeakPassState &state_before,
               const detail::BidiWeakPassState &state_after,
               const detail::BidiWeakStepResult &step);
  void finish_pending(const detail::BidiWeakPassState &state_before,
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
