#ifndef PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_ORDER_HPP
#define PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_ORDER_HPP

#include "text_bidi_explicit_window.hpp"
#include "text_bidi_source.hpp"
#include "text_bidi_weak_window.hpp"

#include <plainroot/render/text_bidi_source_prototype.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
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
  static constexpr std::size_t kStorageGrowthBytes = 1024 * 1024;

  class ByteStorage final {
   public:
    static constexpr std::size_t kBlockBytes = 64 * 1024;

    std::size_t size() const noexcept { return size_; }
    bool empty() const noexcept { return size_ == 0; }
    std::size_t data_capacity_bytes() const noexcept {
      return blocks_.size() * kBlockBytes;
    }
    std::size_t capacity_bytes() const noexcept {
      return data_capacity_bytes() +
             blocks_.capacity() * sizeof(std::unique_ptr<Block>);
    }
    std::size_t capacity_after_reserve_bytes(
        std::size_t required_bytes) const noexcept {
      const std::size_t required_blocks =
          required_bytes / kBlockBytes +
          (required_bytes % kBlockBytes != 0 ? 1 : 0);
      std::size_t descriptor_capacity = blocks_.capacity();
      if (descriptor_capacity < required_blocks)
        descriptor_capacity =
            std::max(required_blocks,
                     descriptor_capacity == 0 ? std::size_t{1}
                                               : descriptor_capacity * 2);
      return required_blocks * kBlockBytes +
             descriptor_capacity * sizeof(std::unique_ptr<Block>);
    }
    std::uint8_t &operator[](std::size_t index) noexcept {
      return blocks_[index / kBlockBytes][index % kBlockBytes];
    }
    std::uint8_t operator[](std::size_t index) const noexcept {
      return blocks_[index / kBlockBytes][index % kBlockBytes];
    }
    std::uint8_t back() const noexcept { return (*this)[size_ - 1]; }

    void reserve(std::size_t required_bytes) {
      const std::size_t required_blocks =
          required_bytes / kBlockBytes +
          (required_bytes % kBlockBytes != 0 ? 1 : 0);
      if (blocks_.capacity() < required_blocks) {
        const std::size_t descriptor_capacity =
            std::max(required_blocks,
                     blocks_.capacity() == 0 ? std::size_t{1}
                                             : blocks_.capacity() * 2);
        blocks_.reserve(descriptor_capacity);
      }
      while (blocks_.size() < required_blocks)
        blocks_.emplace_back(new std::uint8_t[kBlockBytes]);
    }
    bool resize(std::size_t size) noexcept {
      if (size > data_capacity_bytes()) return false;
      size_ = size;
      return true;
    }
    bool push_back(std::uint8_t value) noexcept {
      if (size_ >= data_capacity_bytes()) return false;
      (*this)[size_++] = value;
      return true;
    }
    bool append(const std::uint8_t *data, std::size_t count) noexcept {
      if (count > data_capacity_bytes() - size_ ||
          (count != 0 && data == nullptr))
        return false;
      for (std::size_t index = 0; index < count; ++index)
        (*this)[size_ + index] = data[index];
      size_ += count;
      return true;
    }
    void clear() noexcept {
      std::vector<std::unique_ptr<Block>>().swap(blocks_);
      size_ = 0;
    }

   private:
    using Block = std::uint8_t[];
    std::vector<std::unique_ptr<Block>> blocks_;
    std::size_t size_ = 0;
  };

  std::uint32_t append_window(std::uint32_t byte_length) noexcept;
  std::uint32_t choose_window_length(std::uint32_t requested,
                                     std::uint32_t *byte_length) noexcept;
  bool append_logical_run(std::uint32_t byte_start, std::uint32_t byte_end,
                          std::uint8_t level) noexcept;
  bool reserve_byte_storage(std::vector<std::uint8_t> &storage,
                            std::size_t required_bytes);
  bool reserve_byte_storage(ByteStorage &storage,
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
  ByteStorage encoded_run_lengths_;
  ByteStorage run_levels_;
  std::vector<RunCheckpoint> checkpoints_;
  std::vector<std::uint8_t> level_min_tree_;
};

}  // namespace plainroot::render::prototype::detail

#endif
