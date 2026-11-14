#ifndef PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_ORDER_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_ORDER_HPP

#include "text_bidi_explicit_window.hpp"
#include "text_bidi_source.hpp"
#include "text_bidi_weak_window.hpp"

#include <plainroot/render/text_bidi_source_prototype.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace plainroot::render::prototype::detail {

struct BidiSourceGlobalVisualRun final {
  std::uint32_t byte_start = 0;
  std::uint32_t byte_end = 0;
  std::uint32_t visual_order = 0;
  std::uint8_t level = 0;
};

class BidiSourceVisualOrderIndex final {
 public:
  BidiSourceVisualOrderIndex(const BidiParagraphSource *source,
                             const BidiWeakIndex *resolved_index,
                             std::uint64_t maximum_retained_bytes,
                             bool n0_complete) noexcept;

  std::uint32_t advance(std::uint32_t max_source_bytes) noexcept;
  std::uint32_t status() const noexcept { return status_; }
  bool get_metrics(
      plainroot_render_text_bidi_source_visual_index_metrics_v1 *metrics)
      const noexcept;
  bool get_visual_run(
      std::uint64_t expected_identity, std::uint64_t expected_revision,
      std::size_t visual_order,
      plainroot_render_text_bidi_source_global_visual_run_v1 *run) const
      noexcept;
  bool get_run_at_caret(
      std::uint64_t expected_identity, std::uint64_t expected_revision,
      std::uint64_t byte_offset, std::uint32_t affinity,
      plainroot_render_text_bidi_source_global_visual_run_v1 *run) const
      noexcept;

 private:
  std::uint32_t append_window(std::uint32_t byte_length) noexcept;
  std::uint32_t choose_window_length(std::uint32_t requested,
                                     std::uint32_t *byte_length) noexcept;
  bool append_logical_run(std::uint32_t byte_start, std::uint32_t byte_end,
                          std::uint8_t level) noexcept;
  bool ensure_run_capacity();
  bool finish_visual_order();
  std::size_t retained_capacity_bytes() const noexcept;
  bool fill_public_run(
      std::size_t logical_index,
      plainroot_render_text_bidi_source_global_visual_run_v1 *run) const
      noexcept;
  void fail(std::uint32_t status) noexcept;

  const BidiParagraphSource *source_ = nullptr;
  const BidiWeakIndex *resolved_index_ = nullptr;
  std::uint64_t maximum_retained_bytes_ = 0;
  std::uint64_t source_bytes_scanned_ = 0;
  std::uint64_t source_bytes_read_ = 0;
  std::uint32_t next_source_byte_offset_ = 0;
  std::uint32_t status_ =
      PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_INVALID_REQUEST;
  std::vector<BidiSourceGlobalVisualRun> logical_runs_;
  std::vector<std::uint32_t> visual_to_logical_;
};

}  // namespace plainroot::render::prototype::detail

#endif
