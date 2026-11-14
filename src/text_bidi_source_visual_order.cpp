#include "text_bidi_source_visual_order.hpp"

#include "text_bidi_source_order.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <utility>

namespace plainroot::render::prototype::detail {
namespace {

using plainroot::render::prototype::BidiExplicitWindowStatus;

std::uint32_t map_status(BidiExplicitWindowStatus status) noexcept {
  using enum BidiExplicitWindowStatus;
  switch (status) {
    case ok:
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK;
    case resource_limit:
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_RESOURCE_LIMIT;
    case cancelled:
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_CANCELLED;
    case source_changed:
    case stale_source:
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_SOURCE_CHANGED;
    case source_read_failed:
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_READ_FAILED;
    case unsupported_fsi:
    case unsupported_isolates:
    case unsupported_embedding_levels:
    case paragraph_separator:
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_UNSUPPORTED;
    case invalid_request:
    case invalid_utf8:
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_INVALID_REQUEST;
  }
  return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_INVALID_REQUEST;
}

std::uint32_t read_status(BidiSourceReadStatus s) noexcept {
  switch (s) {
    case BidiSourceReadStatus::ok:
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK;
    case BidiSourceReadStatus::cancelled:
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_CANCELLED;
    case BidiSourceReadStatus::source_changed:
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_SOURCE_CHANGED;
    case BidiSourceReadStatus::io_error:
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_READ_FAILED;
  }
  return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_READ_FAILED;
}

}  // namespace

BidiSourceVisualOrderIndex::BidiSourceVisualOrderIndex(
    const BidiParagraphSource *source, const BidiWeakIndex *resolved_index,
    std::uint64_t maximum_retained_bytes, bool n0_complete) noexcept
    : source_(source),
      resolved_index_(resolved_index),
      maximum_retained_bytes_(maximum_retained_bytes) {
  if (source_ == nullptr || resolved_index_ == nullptr ||
      resolved_index_->status != BidiExplicitWindowStatus::ok ||
      maximum_retained_bytes_ == 0 ||
      maximum_retained_bytes_ >
          PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_MAX_BYTES_V1) {
    status_ = PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_INVALID_REQUEST;
    return;
  }
  if (!n0_complete) {
    status_ = PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_UNSUPPORTED;
    return;
  }
  if (source_->byte_length == 0 ||
      source_->identity != resolved_index_->source_identity ||
      source_->revision != resolved_index_->source_revision ||
      source_->byte_length != resolved_index_->source_byte_length) {
    status_ = PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_INVALID_REQUEST;
    return;
  }
  status_ = PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_IN_PROGRESS;
}

std::uint32_t BidiSourceVisualOrderIndex::choose_window_length(
    std::uint32_t requested, std::uint32_t *byte_length) noexcept {
  if (byte_length == nullptr || source_ == nullptr || requested == 0 ||
      next_source_byte_offset_ >= source_->byte_length)
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_INVALID_REQUEST;

  const std::uint32_t remaining =
      source_->byte_length - next_source_byte_offset_;
  std::uint32_t candidate = std::min(requested, remaining);
  if (candidate == remaining) {
    *byte_length = candidate;
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK;
  }

  while (candidate != 0) {
    const std::uint32_t boundary_offset = next_source_byte_offset_ + candidate;
    char byte = 0;
    std::size_t bytes_read = 0;
    const auto status = source_->read_at(source_->user_data, boundary_offset,
                                         &byte, 1, &bytes_read);
    if (status != BidiSourceReadStatus::ok)
      return read_status(status);
    if (bytes_read != 1)
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_READ_FAILED;
    ++source_bytes_read_;
    if ((static_cast<unsigned char>(byte) & 0xc0u) != 0x80u) {
      *byte_length = candidate;
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK;
    }
    --candidate;
  }

  // A very small advance budget can end inside the next multi-byte codepoint.
  // Include that one codepoint so every analysis window starts and ends on a
  // UTF-8 boundary.
  BidiUtf8Scanner scanner(*source_);
  auto status = scanner.seek(next_source_byte_offset_);
  if (status != BidiExplicitWindowStatus::ok)
    return map_status(status);
  std::uint32_t byte_start = 0;
  std::uint32_t byte_end = 0;
  std::uint32_t codepoint = 0;
  bool has_value = false;
  status = scanner.next(&byte_start, &byte_end, &codepoint, &has_value);
  source_bytes_read_ += scanner.source_bytes_read();
  if (status != BidiExplicitWindowStatus::ok || !has_value ||
      byte_start != next_source_byte_offset_ || byte_end <= byte_start)
    return map_status(status == BidiExplicitWindowStatus::ok
                          ? BidiExplicitWindowStatus::invalid_utf8
                          : status);
  *byte_length = byte_end - byte_start;
  return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK;
}

bool BidiSourceVisualOrderIndex::append_logical_run(
    std::uint32_t byte_start, std::uint32_t byte_end,
    std::uint8_t level) noexcept {
  if (byte_start >= byte_end || level > 125)
    return false;

  try {
    if (!run_levels_.empty()) {
      std::size_t encoded_offset = last_run_encoded_offset_;
      std::uint32_t previous_length = 0;
      if (!decode_run_length(&encoded_offset, &previous_length) ||
          last_run_start_ > std::numeric_limits<std::uint32_t>::max() -
                                previous_length ||
          last_run_start_ + previous_length != byte_start)
        return false;
      if (run_levels_.back() == level) {
        const std::uint32_t merged_length = byte_end - last_run_start_;
        if (!encoded_run_lengths_.resize(last_run_encoded_offset_))
          return false;
        return append_run_length(merged_length);
      }
    } else if (byte_start != next_source_byte_offset_) {
      return false;
    }

    const bool checkpoint_needed =
        run_levels_.size() % kRunCheckpointStride == 0;
    if (!reserve_byte_storage(run_levels_, run_levels_.size() + 1) ||
        (checkpoint_needed &&
         !reserve_checkpoints(checkpoints_.size() + 1)))
      return false;
    last_run_start_ = byte_start;
    last_run_encoded_offset_ = encoded_run_lengths_.size();
    if (!append_run_length(byte_end - byte_start))
      return false;
    if (checkpoint_needed) {
      checkpoints_.push_back(
          {byte_start,
           static_cast<std::uint32_t>(last_run_encoded_offset_)});
    }
    if (!run_levels_.push_back(level))
      return false;
    maximum_level_ = std::max(maximum_level_, level);
    if ((level & 1U) != 0)
      minimum_odd_level_ = std::min(minimum_odd_level_, level);
    if (retained_capacity_bytes() > maximum_retained_bytes_)
      return false;
    return true;
  } catch (...) {
    return false;
  }
}

bool BidiSourceVisualOrderIndex::reserve_byte_storage(
    std::vector<std::uint8_t> &storage, std::size_t required_bytes) {
  if (required_bytes <= storage.capacity())
    return true;
  const std::size_t growth = std::max<std::size_t>(
      1, std::min<std::uint64_t>(kStorageGrowthBytes,
                                 maximum_retained_bytes_ / 16));
  if (required_bytes > std::numeric_limits<std::size_t>::max() - (growth - 1))
    return false;
  const std::size_t requested =
      ((required_bytes + growth - 1) / growth) * growth;
  const std::size_t retained = retained_capacity_bytes();
  const std::size_t current = storage.capacity();
  if (retained < current || requested > maximum_retained_bytes_ -
                                                (retained - current))
    return false;
  storage.reserve(requested);
  return storage.capacity() <= maximum_retained_bytes_ &&
         retained_capacity_bytes() <= maximum_retained_bytes_;
}

bool BidiSourceVisualOrderIndex::reserve_byte_storage(
    ByteStorage &storage, std::size_t required_bytes) {
  if (required_bytes <= storage.data_capacity_bytes())
    return true;
  const std::size_t growth = std::max<std::size_t>(
      1, std::min<std::uint64_t>(kStorageGrowthBytes,
                                 maximum_retained_bytes_ / 16));
  if (required_bytes > std::numeric_limits<std::size_t>::max() - (growth - 1))
    return false;
  const std::size_t requested =
      ((required_bytes + growth - 1) / growth) * growth;
  const std::size_t retained = retained_capacity_bytes();
  const std::size_t current = storage.capacity_bytes();
  const std::size_t projected =
      storage.capacity_after_reserve_bytes(requested);
  if (retained < current || projected > maximum_retained_bytes_ -
                                             (retained - current))
    return false;
  storage.reserve(requested);
  return storage.capacity_bytes() <= maximum_retained_bytes_ &&
         retained_capacity_bytes() <= maximum_retained_bytes_;
}

bool BidiSourceVisualOrderIndex::reserve_checkpoints(
    std::size_t required_count) {
  if (required_count <= checkpoints_.capacity())
    return true;
  const std::size_t growth_bytes = std::max<std::size_t>(
      1, std::min<std::uint64_t>(kStorageGrowthBytes,
                                 maximum_retained_bytes_ / 16));
  const std::size_t growth =
      std::max<std::size_t>(1, growth_bytes / sizeof(RunCheckpoint));
  if (required_count > std::numeric_limits<std::size_t>::max() - (growth - 1))
    return false;
  const std::size_t requested =
      ((required_count + growth - 1) / growth) * growth;
  const std::size_t retained = retained_capacity_bytes();
  const std::size_t current = checkpoints_.capacity() * sizeof(RunCheckpoint);
  const std::size_t requested_bytes = requested * sizeof(RunCheckpoint);
  if (retained < current ||
      requested_bytes > maximum_retained_bytes_ - (retained - current))
    return false;
  checkpoints_.reserve(requested);
  return checkpoints_.capacity() * sizeof(RunCheckpoint) <=
             maximum_retained_bytes_ &&
         retained_capacity_bytes() <= maximum_retained_bytes_;
}

bool BidiSourceVisualOrderIndex::append_run_length(std::uint32_t length) {
  if (length == 0)
    return false;
  std::uint8_t encoded[5]{};
  std::size_t count = 0;
  while (length >= 0x80U) {
    encoded[count++] = static_cast<std::uint8_t>((length & 0x7fU) | 0x80U);
    length >>= 7U;
  }
  encoded[count++] = static_cast<std::uint8_t>(length);
  if (count > std::numeric_limits<std::size_t>::max() -
                  encoded_run_lengths_.size() ||
      !reserve_byte_storage(encoded_run_lengths_,
                            encoded_run_lengths_.size() + count))
    return false;
  return encoded_run_lengths_.append(encoded, count);
}

bool BidiSourceVisualOrderIndex::decode_run_length(
    std::size_t *encoded_offset, std::uint32_t *length) const noexcept {
  if (encoded_offset == nullptr || length == nullptr)
    return false;
  std::uint32_t value = 0;
  unsigned shift = 0;
  for (unsigned byte_index = 0; byte_index < 5; ++byte_index) {
    if (*encoded_offset >= encoded_run_lengths_.size())
      return false;
    const std::uint8_t byte = encoded_run_lengths_[(*encoded_offset)++];
    if (shift == 28 && (byte & 0xf0U) != 0)
      return false;
    value |= static_cast<std::uint32_t>(byte & 0x7fU) << shift;
    if ((byte & 0x80U) == 0) {
      if (value == 0)
        return false;
      *length = value;
      return true;
    }
    shift += 7;
  }
  return false;
}

std::uint32_t BidiSourceVisualOrderIndex::append_window(
    std::uint32_t byte_length) noexcept {
  if (source_ == nullptr || resolved_index_ == nullptr || byte_length == 0 ||
      byte_length > PLAINROOT_RENDER_TEXT_BIDI_SOURCE_WINDOW_MAX_BYTES_V1 ||
      next_source_byte_offset_ > source_->byte_length ||
      byte_length > source_->byte_length - next_source_byte_offset_)
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_INVALID_REQUEST;

  try {
    BidiExplicitWindow resolved;
    const auto resolve_status = resolve_bidi_weak_types_window(
        *resolved_index_, *source_, next_source_byte_offset_, byte_length,
        &resolved);
    source_bytes_scanned_ += resolved.source_bytes_scanned;
    source_bytes_read_ += resolved.source_bytes_read;
    if (resolve_status != BidiExplicitWindowStatus::ok)
      return map_status(resolve_status);

    std::vector<BidiSourceVisualRun> runs;
    if (!build_bidi_source_visual_runs(resolved, source_->byte_length, &runs))
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_RESOURCE_LIMIT;
    std::sort(runs.begin(), runs.end(),
              [](const BidiSourceVisualRun &left,
                 const BidiSourceVisualRun &right) {
                return left.byte_start < right.byte_start;
              });

    std::uint32_t expected_start = next_source_byte_offset_;
    for (const auto &run : runs) {
      if (run.byte_start != expected_start || run.byte_end <= run.byte_start ||
          run.byte_end > next_source_byte_offset_ + byte_length)
        return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_UNSUPPORTED;
      if (!append_logical_run(run.byte_start, run.byte_end, run.level))
        return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_RESOURCE_LIMIT;
      expected_start = run.byte_end;
    }
    if (expected_start != next_source_byte_offset_ + byte_length)
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_UNSUPPORTED;

    next_source_byte_offset_ += byte_length;
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK;
  } catch (...) {
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_RESOURCE_LIMIT;
  }
}

bool BidiSourceVisualOrderIndex::finish_visual_order() {
  try {
    if (run_levels_.empty())
      return false;
    if ((resolved_index_->paragraph_level & 1U) != 0)
      minimum_odd_level_ =
          std::min(minimum_odd_level_, resolved_index_->paragraph_level);

    visual_order_is_identity_ =
        maximum_level_ <= 1 || minimum_odd_level_ > maximum_level_;
    if (!visual_order_is_identity_)
      build_level_min_tree();
    if (retained_capacity_bytes() > maximum_retained_bytes_)
      return false;
    return true;
  } catch (...) {
    return false;
  }
}

std::size_t BidiSourceVisualOrderIndex::retained_capacity_bytes() const
    noexcept {
  return encoded_run_lengths_.capacity_bytes() + run_levels_.capacity_bytes() +
         checkpoints_.capacity() * sizeof(RunCheckpoint) +
         level_min_tree_.capacity();
}

void BidiSourceVisualOrderIndex::fail(std::uint32_t status) noexcept {
  status_ = status;
  encoded_run_lengths_.clear();
  run_levels_.clear();
  std::vector<RunCheckpoint>().swap(checkpoints_);
  std::vector<std::uint8_t>().swap(level_min_tree_);
  last_run_start_ = 0;
  last_run_encoded_offset_ = 0;
  maximum_level_ = 0;
  minimum_odd_level_ = 126;
  level_tree_base_ = 0;
  visual_order_is_identity_ = true;
}

std::uint32_t BidiSourceVisualOrderIndex::advance(
    std::uint32_t max_source_bytes) noexcept {
  if (status_ != PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_IN_PROGRESS)
    return status_;
  if (max_source_bytes == 0)
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_INVALID_REQUEST;

  std::uint32_t processed = 0;
  do {
    if (next_source_byte_offset_ == source_->byte_length) {
      if (!finish_visual_order()) {
        fail(PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_RESOURCE_LIMIT);
        return status_;
      }
      status_ = PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK;
      return status_;
    }

    const std::uint32_t remaining =
        source_->byte_length - next_source_byte_offset_;
    const std::uint32_t target = std::min<std::uint32_t>(
        PLAINROOT_RENDER_TEXT_BIDI_SOURCE_WINDOW_MAX_BYTES_V1,
        std::max<std::uint32_t>(4, max_source_bytes - processed));
    std::uint32_t byte_length = 0;
    std::uint32_t status =
        choose_window_length(std::min(target, remaining), &byte_length);
    if (status != PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK) {
      if (status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_CANCELLED)
        return status;
      fail(status);
      return status_;
    }

    status = append_window(byte_length);
    if (status != PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK) {
      if (status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_CANCELLED)
        return status;
      fail(status);
      return status_;
    }
    processed += byte_length;
  } while (processed < max_source_bytes);

  if (next_source_byte_offset_ == source_->byte_length) {
    if (!finish_visual_order()) {
      fail(PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_RESOURCE_LIMIT);
      return status_;
    }
    status_ = PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK;
    return status_;
  }
  return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_IN_PROGRESS;
}

bool BidiSourceVisualOrderIndex::get_metrics(
    plainroot_render_text_bidi_source_visual_index_metrics_v1 *metrics)
    const noexcept {
  if (metrics == nullptr || metrics->struct_size != sizeof(*metrics))
    return false;
  metrics->status = status_;
  metrics->source_identity = source_ == nullptr ? 0 : source_->identity;
  metrics->source_revision = source_ == nullptr ? 0 : source_->revision;
  metrics->source_byte_length = source_ == nullptr ? 0 : source_->byte_length;
  metrics->source_bytes_scanned = source_bytes_scanned_;
  metrics->source_bytes_read = source_bytes_read_;
  metrics->retained_capacity_bytes = retained_capacity_bytes();
  metrics->maximum_retained_bytes = maximum_retained_bytes_;
  metrics->next_source_byte_offset = next_source_byte_offset_;
  metrics->visual_run_count = run_levels_.size();
  return true;
}

bool BidiSourceVisualOrderIndex::get_logical_run(
    std::size_t logical_index,
    plainroot_render_text_bidi_source_global_visual_run_v1 *run) const
    noexcept {
  if (run == nullptr || run->struct_size != sizeof(*run) ||
      logical_index >= run_levels_.size() || checkpoints_.empty())
    return false;

  const std::size_t checkpoint_index =
      logical_index / kRunCheckpointStride;
  if (checkpoint_index >= checkpoints_.size())
    return false;
  const std::size_t first_run = checkpoint_index * kRunCheckpointStride;
  std::uint64_t byte_offset = checkpoints_[checkpoint_index].byte_offset;
  std::size_t encoded_offset = checkpoints_[checkpoint_index].encoded_offset;
  for (std::size_t index = first_run; index <= logical_index; ++index) {
    std::uint32_t run_length = 0;
    if (!decode_run_length(&encoded_offset, &run_length) ||
        byte_offset > std::numeric_limits<std::uint64_t>::max() - run_length)
      return false;
    if (index == logical_index) {
      const std::uint8_t level = run_levels_[index];
      run->resolved_level = level;
      run->byte_start = byte_offset;
      run->byte_end = byte_offset + run_length;
      run->direction = (level & 1U) != 0 ? PLAINROOT_RENDER_TEXT_RTL
                                        : PLAINROOT_RENDER_TEXT_LTR;
      return true;
    }
    byte_offset += run_length;
  }
  return false;
}

bool BidiSourceVisualOrderIndex::fill_public_run(
    std::size_t logical_index, std::size_t visual_index,
    plainroot_render_text_bidi_source_global_visual_run_v1 *run) const
    noexcept {
  if (run == nullptr || run->struct_size != sizeof(*run))
    return false;
  plainroot_render_text_bidi_source_global_visual_run_v1 result{};
  result.struct_size = sizeof(result);
  if (!get_logical_run(logical_index, &result))
    return false;
  result.visual_order = visual_index;
  *run = result;
  return true;
}

bool BidiSourceVisualOrderIndex::find_logical_run_at_caret(
    std::uint64_t byte_offset, std::uint32_t affinity,
    std::size_t *logical_index) const noexcept {
  if (logical_index == nullptr || checkpoints_.empty() ||
      (affinity != PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING &&
       affinity != PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING))
    return false;

  std::size_t first = 0;
  std::size_t last = checkpoints_.size();
  while (first < last) {
    const std::size_t middle = first + (last - first) / 2;
    if (checkpoints_[middle].byte_offset <= byte_offset)
      first = middle + 1;
    else
      last = middle;
  }
  const std::size_t checkpoint_index = first == 0 ? 0 : first - 1;
  const std::size_t checkpoint_run =
      checkpoint_index * kRunCheckpointStride;
  const auto &checkpoint = checkpoints_[checkpoint_index];

  if (affinity == PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING &&
      byte_offset == checkpoint.byte_offset && checkpoint_run != 0) {
    *logical_index = checkpoint_run - 1;
    return true;
  }

  std::uint64_t run_start = checkpoint.byte_offset;
  std::size_t encoded_offset = checkpoint.encoded_offset;
  for (std::size_t index = checkpoint_run; index < run_levels_.size(); ++index) {
    std::uint32_t run_length = 0;
    if (!decode_run_length(&encoded_offset, &run_length) ||
        run_start > std::numeric_limits<std::uint64_t>::max() - run_length)
      return false;
    const std::uint64_t run_end = run_start + run_length;
    if (affinity == PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING) {
      if (run_start <= byte_offset && byte_offset < run_end) {
        *logical_index = index;
        return true;
      }
    } else if (run_start < byte_offset && byte_offset <= run_end) {
      *logical_index = index;
      return true;
    }
    if (run_start > byte_offset)
      return false;
    run_start = run_end;
  }
  return false;
}

void BidiSourceVisualOrderIndex::build_level_min_tree() {
  const std::size_t block_count =
      (run_levels_.size() + kRunsPerLevelBlock - 1) / kRunsPerLevelBlock;
  level_tree_base_ = 1;
  while (level_tree_base_ < block_count) {
    if (level_tree_base_ > std::numeric_limits<std::size_t>::max() / 2)
      throw std::bad_alloc();
    level_tree_base_ *= 2;
  }
  if (level_tree_base_ > std::numeric_limits<std::size_t>::max() / 2)
    throw std::bad_alloc();
  const std::size_t required = level_tree_base_ * 2;
  if (!reserve_byte_storage(level_min_tree_, required))
    throw std::bad_alloc();
  level_min_tree_.assign(required, std::numeric_limits<std::uint8_t>::max());
  for (std::size_t block = 0; block < block_count; ++block) {
    const std::size_t begin = block * kRunsPerLevelBlock;
    const std::size_t end =
        std::min(run_levels_.size(), begin + kRunsPerLevelBlock);
    std::uint8_t minimum = std::numeric_limits<std::uint8_t>::max();
    for (std::size_t index = begin; index < end; ++index)
      minimum = std::min(minimum, run_levels_[index]);
    level_min_tree_[level_tree_base_ + block] = minimum;
  }
  for (std::size_t node = level_tree_base_; node-- > 1;)
    level_min_tree_[node] =
        std::min(level_min_tree_[node * 2], level_min_tree_[node * 2 + 1]);
}

std::size_t BidiSourceVisualOrderIndex::find_first_block_below(
    std::size_t node, std::size_t begin, std::size_t end,
    std::size_t query_begin, std::size_t query_end,
    std::uint8_t threshold) const noexcept {
  constexpr std::size_t no_index = std::numeric_limits<std::size_t>::max();
  if (begin >= query_end || end <= query_begin ||
      node >= level_min_tree_.size() || level_min_tree_[node] >= threshold)
    return no_index;
  if (end - begin == 1)
    return begin;
  const std::size_t middle = begin + (end - begin) / 2;
  const std::size_t left = find_first_block_below(
      node * 2, begin, middle, query_begin, query_end, threshold);
  return left != no_index
             ? left
             : find_first_block_below(node * 2 + 1, middle, end, query_begin,
                                      query_end, threshold);
}

std::size_t BidiSourceVisualOrderIndex::find_last_block_below(
    std::size_t node, std::size_t begin, std::size_t end,
    std::size_t query_begin, std::size_t query_end,
    std::uint8_t threshold) const noexcept {
  constexpr std::size_t no_index = std::numeric_limits<std::size_t>::max();
  if (begin >= query_end || end <= query_begin ||
      node >= level_min_tree_.size() || level_min_tree_[node] >= threshold)
    return no_index;
  if (end - begin == 1)
    return begin;
  const std::size_t middle = begin + (end - begin) / 2;
  const std::size_t right = find_last_block_below(
      node * 2 + 1, middle, end, query_begin, query_end, threshold);
  return right != no_index
             ? right
             : find_last_block_below(node * 2, begin, middle, query_begin,
                                     query_end, threshold);
}

std::size_t BidiSourceVisualOrderIndex::find_previous_level_below(
    std::size_t position, std::uint8_t threshold) const noexcept {
  constexpr std::size_t no_index = std::numeric_limits<std::size_t>::max();
  if (position >= run_levels_.size())
    return no_index;
  const std::size_t block = position / kRunsPerLevelBlock;
  const std::size_t block_begin = block * kRunsPerLevelBlock;
  for (std::size_t index = position; index > block_begin;) {
    --index;
    if (run_levels_[index] < threshold)
      return index;
  }
  if (block == 0 || level_tree_base_ == 0)
    return no_index;
  const std::size_t candidate = find_last_block_below(
      1, 0, level_tree_base_, 0, block, threshold);
  if (candidate == no_index)
    return no_index;
  const std::size_t begin = candidate * kRunsPerLevelBlock;
  const std::size_t end = std::min(run_levels_.size(),
                                   begin + kRunsPerLevelBlock);
  for (std::size_t index = end; index > begin;) {
    --index;
    if (run_levels_[index] < threshold)
      return index;
  }
  return no_index;
}

std::size_t BidiSourceVisualOrderIndex::find_next_level_below(
    std::size_t position, std::uint8_t threshold) const noexcept {
  constexpr std::size_t no_index = std::numeric_limits<std::size_t>::max();
  if (position >= run_levels_.size())
    return no_index;
  const std::size_t block = position / kRunsPerLevelBlock;
  const std::size_t block_end = std::min(
      run_levels_.size(), (block + 1) * kRunsPerLevelBlock);
  for (std::size_t index = position + 1; index < block_end; ++index) {
    if (run_levels_[index] < threshold)
      return index;
  }
  const std::size_t block_count =
      (run_levels_.size() + kRunsPerLevelBlock - 1) / kRunsPerLevelBlock;
  if (block + 1 >= block_count || level_tree_base_ == 0)
    return no_index;
  const std::size_t candidate = find_first_block_below(
      1, 0, level_tree_base_, block + 1, block_count, threshold);
  if (candidate == no_index)
    return no_index;
  const std::size_t begin = candidate * kRunsPerLevelBlock;
  const std::size_t end = std::min(run_levels_.size(),
                                   begin + kRunsPerLevelBlock);
  for (std::size_t index = begin; index < end; ++index) {
    if (run_levels_[index] < threshold)
      return index;
  }
  return no_index;
}

std::size_t BidiSourceVisualOrderIndex::map_visual_to_logical(
    std::size_t visual_index) const noexcept {
  if (visual_order_is_identity_)
    return visual_index;
  std::size_t position = visual_index;
  for (unsigned level = minimum_odd_level_; level <= maximum_level_; ++level) {
    if (run_levels_[position] < level)
      continue;
    const std::size_t previous = find_previous_level_below(
        position, static_cast<std::uint8_t>(level));
    const std::size_t next = find_next_level_below(
        position, static_cast<std::uint8_t>(level));
    const std::size_t left =
        previous == std::numeric_limits<std::size_t>::max() ? 0
                                                            : previous + 1;
    const std::size_t right =
        next == std::numeric_limits<std::size_t>::max()
            ? run_levels_.size() - 1
            : next - 1;
    position = left + right - position;
  }
  return position;
}

std::size_t BidiSourceVisualOrderIndex::map_logical_to_visual(
    std::size_t logical_index) const noexcept {
  if (visual_order_is_identity_)
    return logical_index;
  std::size_t position = logical_index;
  for (int level = maximum_level_; level >= minimum_odd_level_; --level) {
    if (run_levels_[position] < level)
      continue;
    const std::size_t previous = find_previous_level_below(
        position, static_cast<std::uint8_t>(level));
    const std::size_t next = find_next_level_below(
        position, static_cast<std::uint8_t>(level));
    const std::size_t left =
        previous == std::numeric_limits<std::size_t>::max() ? 0
                                                            : previous + 1;
    const std::size_t right =
        next == std::numeric_limits<std::size_t>::max()
            ? run_levels_.size() - 1
            : next - 1;
    position = left + right - position;
  }
  return position;
}

bool BidiSourceVisualOrderIndex::get_visual_run(
    std::uint64_t expected_identity, std::uint64_t expected_revision,
    std::size_t visual_order,
    plainroot_render_text_bidi_source_global_visual_run_v1 *run) const
    noexcept {
  if (status_ != PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK ||
      source_ == nullptr || expected_identity != source_->identity ||
      expected_revision != source_->revision || run == nullptr ||
      run->struct_size != sizeof(*run) ||
      visual_order >= run_levels_.size())
    return false;
  const std::size_t logical_index = map_visual_to_logical(visual_order);
  return fill_public_run(logical_index, visual_order, run);
}

bool BidiSourceVisualOrderIndex::get_run_at_caret(
    std::uint64_t expected_identity, std::uint64_t expected_revision,
    std::uint64_t byte_offset, std::uint32_t affinity,
    plainroot_render_text_bidi_source_global_visual_run_v1 *run) const
    noexcept {
  if (status_ != PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK ||
      source_ == nullptr || expected_identity != source_->identity ||
      expected_revision != source_->revision || run == nullptr ||
      run->struct_size != sizeof(*run) ||
      (affinity != PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING &&
       affinity != PLAINROOT_RENDER_TEXT_CARET_AFFINITY_TRAILING) ||
      byte_offset > source_->byte_length || run_levels_.empty())
    return false;
  std::size_t logical_index = 0;
  if (!find_logical_run_at_caret(byte_offset, affinity, &logical_index))
    return false;
  const std::size_t visual_index = map_logical_to_visual(logical_index);
  return fill_public_run(logical_index, visual_index, run);
}

}  // namespace plainroot::render::prototype::detail
