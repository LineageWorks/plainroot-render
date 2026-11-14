#include "text_bidi_source_visual_order.hpp"

#include "text_bidi_source_order.hpp"

#include <algorithm>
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

bool BidiSourceVisualOrderIndex::ensure_run_capacity() {
  constexpr std::size_t bytes_per_index = sizeof(std::uint32_t);
  const std::size_t bytes_per_run = sizeof(BidiSourceGlobalVisualRun);
  const std::size_t maximum_runs = static_cast<std::size_t>(
      maximum_retained_bytes_ / (bytes_per_run + bytes_per_index));
  if (logical_runs_.size() >= maximum_runs)
    return false;
  if (logical_runs_.size() < logical_runs_.capacity())
    return true;

  const std::size_t current = logical_runs_.capacity();
  const std::size_t requested =
      current == 0 ? std::min<std::size_t>(16, maximum_runs)
                   : std::min(maximum_runs, current * 2);
  if (requested <= current)
    return false;
  logical_runs_.reserve(requested);
  return logical_runs_.capacity() <= maximum_runs &&
         logical_runs_.capacity() *
                 (bytes_per_run + bytes_per_index) <=
             maximum_retained_bytes_;
}

bool BidiSourceVisualOrderIndex::append_logical_run(
    std::uint32_t byte_start, std::uint32_t byte_end,
    std::uint8_t level) noexcept {
  if (byte_start >= byte_end || level > 125)
    return false;
  if (!logical_runs_.empty()) {
    auto &previous = logical_runs_.back();
    if (previous.byte_end != byte_start)
      return false;
    if (previous.level == level) {
      previous.byte_end = byte_end;
      return true;
    }
  }
  try {
    if (!ensure_run_capacity())
      return false;
    logical_runs_.push_back({byte_start, byte_end, 0, level});
    return true;
  } catch (...) {
    return false;
  }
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
    visual_to_logical_.reserve(logical_runs_.size());
    for (std::size_t logical = 0; logical < logical_runs_.size(); ++logical)
      visual_to_logical_.push_back(static_cast<std::uint32_t>(logical));

    if (!visual_to_logical_.empty()) {
      std::uint8_t maximum_level = 0;
      std::uint8_t minimum_odd_level =
          (resolved_index_->paragraph_level & 1U) != 0
              ? resolved_index_->paragraph_level
              : 126;
      for (const auto &run : logical_runs_) {
        maximum_level = std::max(maximum_level, run.level);
        if ((run.level & 1U) != 0)
          minimum_odd_level = std::min(minimum_odd_level, run.level);
      }

      if (minimum_odd_level != 126) {
        for (int level = maximum_level; level >= minimum_odd_level; --level) {
          std::size_t begin = 0;
          while (begin < visual_to_logical_.size()) {
            while (begin < visual_to_logical_.size() &&
                   logical_runs_[visual_to_logical_[begin]].level < level)
              ++begin;
            std::size_t end = begin;
            while (end < visual_to_logical_.size() &&
                   logical_runs_[visual_to_logical_[end]].level >= level)
              ++end;
            std::reverse(visual_to_logical_.begin() +
                             static_cast<std::ptrdiff_t>(begin),
                         visual_to_logical_.begin() +
                             static_cast<std::ptrdiff_t>(end));
            begin = end;
          }
        }
      }
    }

    for (std::size_t visual = 0; visual < visual_to_logical_.size(); ++visual)
      logical_runs_[visual_to_logical_[visual]].visual_order =
          static_cast<std::uint32_t>(visual);
    if (retained_capacity_bytes() > maximum_retained_bytes_)
      return false;
    return true;
  } catch (...) {
    return false;
  }
}

std::size_t BidiSourceVisualOrderIndex::retained_capacity_bytes() const
    noexcept {
  return logical_runs_.capacity() * sizeof(BidiSourceGlobalVisualRun) +
         visual_to_logical_.capacity() * sizeof(std::uint32_t);
}

void BidiSourceVisualOrderIndex::fail(std::uint32_t status) noexcept {
  status_ = status;
  std::vector<BidiSourceGlobalVisualRun>().swap(logical_runs_);
  std::vector<std::uint32_t>().swap(visual_to_logical_);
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
  metrics->visual_run_count = logical_runs_.size();
  return true;
}

bool BidiSourceVisualOrderIndex::fill_public_run(
    std::size_t logical_index,
    plainroot_render_text_bidi_source_global_visual_run_v1 *run) const
    noexcept {
  if (run == nullptr || logical_index >= logical_runs_.size())
    return false;
  const auto &source = logical_runs_[logical_index];
  run->resolved_level = source.level;
  run->byte_start = source.byte_start;
  run->byte_end = source.byte_end;
  run->visual_order = source.visual_order;
  run->direction = (source.level & 1U) != 0 ? PLAINROOT_RENDER_TEXT_RTL
                                            : PLAINROOT_RENDER_TEXT_LTR;
  return true;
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
      visual_order >= visual_to_logical_.size())
    return false;
  return fill_public_run(visual_to_logical_[visual_order], run);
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
      byte_offset > source_->byte_length || logical_runs_.empty())
    return false;

  auto selected = logical_runs_.end();
  if (affinity == PLAINROOT_RENDER_TEXT_CARET_AFFINITY_LEADING) {
    selected = std::lower_bound(
        logical_runs_.begin(), logical_runs_.end(), byte_offset,
        [](const BidiSourceGlobalVisualRun &candidate, std::uint64_t offset) {
          return candidate.byte_end <= offset;
        });
  } else {
    selected = std::lower_bound(
        logical_runs_.begin(), logical_runs_.end(), byte_offset,
        [](const BidiSourceGlobalVisualRun &candidate, std::uint64_t offset) {
          return candidate.byte_start < offset;
        });
    if (selected != logical_runs_.begin())
      --selected;
    else
      selected = logical_runs_.end();
  }
  if (selected == logical_runs_.end() || byte_offset < selected->byte_start ||
      byte_offset > selected->byte_end)
    return false;
  return fill_public_run(
      static_cast<std::size_t>(selected - logical_runs_.begin()), run);
}

}  // namespace plainroot::render::prototype::detail
