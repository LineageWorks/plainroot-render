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
  bool reserve_byte_storage(std::vector<std::uint8_t> &storage,
                            std::size_t required_bytes);
  bool reserve_checkpoints(std::size_t required_count);
  bool append_run_length(std::uint32_t length);
  bool decode_run_length(std::size_t *encoded_offset,
                         std::uint32_t *length) const noexcept;
  bool get_logical_run(
      std::size_t logical_index,
      plainroot_render_text_bidi_source_global_visual_run_v1 *run) const
      noexcept;
  bool find_logical_run_at_caret(std::uint64_t byte_offset,
                                 std::uint32_t affinity,
                                 std::size_t *logical_index) const noexcept;
  std::size_t find_previous_level_below(std::size_t position,
                                        std::uint8_t threshold) const noexcept;
  std::size_t find_next_level_below(std::size_t position,
                                    std::uint8_t threshold) const noexcept;
  std::size_t find_first_block_below(std::size_t node, std::size_t begin,
                                     std::size_t end,
                                     std::size_t query_begin,
                                     std::size_t query_end,
                                     std::uint8_t threshold) const noexcept;
  std::size_t find_last_block_below(std::size_t node, std::size_t begin,
                                    std::size_t end,
                                    std::size_t query_begin,
                                    std::size_t query_end,
                                    std::uint8_t threshold) const noexcept;
  std::size_t map_visual_to_logical(std::size_t visual_index) const noexcept;
  std::size_t map_logical_to_visual(std::size_t logical_index) const noexcept;
  void build_level_min_tree();
  bool finish_visual_order();
  std::size_t retained_capacity_bytes() const noexcept;
  bool fill_public_run(std::size_t logical_index, std::size_t visual_index,
                       plainroot_render_text_bidi_source_global_visual_run_v1 *run)
      const noexcept;
  void fail(std::uint32_t status) noexcept;

  struct RunCheckpoint final {
    std::uint32_t byte_offset = 0;
    std::uint32_t encoded_offset = 0;
  };
  static constexpr std::size_t kRunCheckpointStride = 256;
  static constexpr std::size_t kRunsPerLevelBlock = 256;
  static constexpr std::size_t kStorageGrowthBytes = 64 * 1024;

  const BidiParagraphSource *source_ = nullptr;
  const BidiWeakIndex *resolved_index_ = nullptr;
  std::uint64_t maximum_retained_bytes_ = 0;
  std::uint64_t source_bytes_scanned_ = 0;
  std::uint64_t source_bytes_read_ = 0;
  std::uint32_t next_source_byte_offset_ = 0;
  std::uint32_t status_ =
      PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_INVALID_REQUEST;
  std::uint32_t last_run_start_ = 0;
  std::size_t last_run_encoded_offset_ = 0;
  std::uint8_t maximum_level_ = 0;
  std::uint8_t minimum_odd_level_ = 126;
  std::size_t level_tree_base_ = 0;
  bool visual_order_is_identity_ = true;
  std::vector<std::uint8_t> encoded_run_lengths_;
  std::vector<std::uint8_t> run_levels_;
  std::vector<RunCheckpoint> checkpoints_;
  std::vector<std::uint8_t> level_min_tree_;
};

}  // namespace plainroot::render::prototype::detail

#endif
