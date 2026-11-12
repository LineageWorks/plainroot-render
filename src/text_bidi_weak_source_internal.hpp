#ifndef PLAINROOT_RENDER_TEXT_BIDI_WEAK_SOURCE_INTERNAL_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_WEAK_SOURCE_INTERNAL_HPP

#include "text_bidi_weak_window.hpp"

#include <memory>

namespace plainroot::render::prototype::source_impl {

using detail::BidiParagraphSource;
using detail::BidiWeakPassState;

bool valid_paragraph_direction(std::uint32_t direction);
BidiExplicitWindowStatus
choose_paragraph_level(const BidiParagraphSource &source,
                       std::uint32_t direction, std::uint32_t *level,
                       std::uint64_t *bytes_scanned, std::uint64_t *bytes_read);
BidiExplicitWindowStatus
validate_window_request(const BidiParagraphSource &source, std::uint32_t offset,
                        std::uint32_t length, BidiExplicitWindow *result);
BidiExplicitWindowStatus scan_window_from_state(
    const BidiParagraphSource &source, std::uint32_t scan_start,
    std::uint32_t window_start, std::uint32_t window_end,
    bool stop_after_window, BidiWeakPassState state,
    const std::vector<BidiWeakTerminatorRun> *long_terminator_runs,
    const std::vector<BidiWeakNeutralRun> *long_neutral_runs,
    BidiExplicitWindow *result);
BidiExplicitWindowStatus build_source_index(const BidiParagraphSource &source,
                                            std::uint32_t direction,
                                            BidiWeakIndex *result);

class BidiWeakSourceIndexBuilder final {
public:
  BidiWeakSourceIndexBuilder(const BidiParagraphSource &source,
                             std::uint32_t direction,
                             BidiWeakIndex *result);
  ~BidiWeakSourceIndexBuilder();

  BidiWeakSourceIndexBuilder(const BidiWeakSourceIndexBuilder &) = delete;
  BidiWeakSourceIndexBuilder &
  operator=(const BidiWeakSourceIndexBuilder &) = delete;

  BidiExplicitWindowStatus advance(std::uint32_t max_source_bytes,
                                   bool *complete);
  BidiExplicitWindowStatus status() const noexcept;
  std::uint64_t source_bytes_scanned() const noexcept;
  std::uint64_t source_bytes_read() const noexcept;
  std::size_t retained_capacity_bytes() const noexcept;
  std::uint32_t paragraph_level() const noexcept;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace plainroot::render::prototype::source_impl

#endif
