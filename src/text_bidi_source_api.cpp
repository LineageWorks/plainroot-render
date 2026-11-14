#include <plainroot/render/text_bidi_source_prototype.h>

#include "text_bidi_source.hpp"
#include "text_bidi_source_edges.hpp"
#include "text_bidi_source_full_fallback.hpp"
#include "text_bidi_source_order.hpp"
#include "text_bidi_source_visual_order.hpp"
#include "text_bidi_weak_source_internal.hpp"
#include "text_bidi_weak_window.hpp"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <vector>

#include <unicode/uchar.h>

struct plainroot_render_text_bidi_source_analysis_v1 {
  plainroot_render_text_bidi_source_v1 source{};
  std::uint32_t paragraph_direction =
      PLAINROOT_RENDER_TEXT_PARAGRAPH_DIRECTION_AUTO;
  plainroot::render::prototype::detail::BidiParagraphSource paragraph{};
  plainroot::render::prototype::BidiWeakIndex index{};
  std::unique_ptr<plainroot::render::prototype::source_impl::
                      BidiWeakSourceIndexBuilder>
      incremental_builder;
  std::unique_ptr<
      plainroot::render::prototype::detail::BidiFullFallbackSourceAnalysis>
      full_fallback;
  std::uint64_t fallback_prior_source_bytes_scanned = 0;
  std::uint64_t fallback_prior_source_bytes_read = 0;
  std::uint64_t fallback_source_bytes_scanned = 0;
  std::uint64_t fallback_source_bytes_read = 0;
  bool fallback_attempted = false;
  plainroot_render_text_bidi_source_status_v1 status =
      PLAINROOT_RENDER_TEXT_BIDI_SOURCE_INVALID_REQUEST;
  plainroot_render_text_bidi_source_n0_status_v1 n0_status =
      PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_NOT_AVAILABLE;
};

struct plainroot_render_text_bidi_source_window_v1 {
  plainroot::render::prototype::BidiExplicitWindow window{};
  std::vector<plainroot::render::prototype::detail::BidiSourceVisualRun>
      visual_runs;
  plainroot_render_text_bidi_source_n0_status_v1 n0_status =
      PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_NOT_AVAILABLE;
  std::uint64_t byte_offset = 0;
  std::uint64_t byte_length = 0;
  std::uint32_t status_override = PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK;
};

struct plainroot_render_text_bidi_source_visual_index_v1 {
  const plainroot_render_text_bidi_source_analysis_v1 *analysis = nullptr;
  std::unique_ptr<plainroot::render::prototype::detail::
                      BidiSourceVisualOrderIndex>
      implementation;
  std::uint64_t maximum_retained_bytes = 0;
  std::uint32_t status =
      PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_INVALID_REQUEST;
};

namespace {
using plainroot::render::prototype::BidiExplicitWindowStatus;
using plainroot::render::prototype::BidiWeakN0IndexStatus;

std::uint64_t saturated_add(std::uint64_t left,
                            std::uint64_t right) noexcept {
  if (right > std::numeric_limits<std::uint64_t>::max() - left)
    return std::numeric_limits<std::uint64_t>::max();
  return left + right;
}

plainroot_render_text_bidi_source_status_v1
map_status(BidiExplicitWindowStatus status) noexcept {
  using enum BidiExplicitWindowStatus;
  switch (status) {
  case ok:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK;
  case invalid_request:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_INVALID_REQUEST;
  case invalid_utf8:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_INVALID_UTF8;
  case paragraph_separator:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_PARAGRAPH_SEPARATOR;
  case unsupported_fsi:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_UNSUPPORTED_FSI;
  case unsupported_isolates:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_UNSUPPORTED_ISOLATES;
  case unsupported_embedding_levels:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_UNSUPPORTED_EMBEDDING_LEVELS;
  case resource_limit:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_RESOURCE_LIMIT;
  case source_read_failed:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_FAILED;
  case cancelled:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_CANCELLED;
  case source_changed:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_CHANGED;
  case stale_source:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_STALE;
  }
  return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_INVALID_REQUEST;
}

plainroot_render_text_bidi_source_n0_status_v1
map_n0_status(BidiWeakN0IndexStatus status) noexcept {
  switch (status) {
  case BidiWeakN0IndexStatus::complete:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_COMPLETE;
  case BidiWeakN0IndexStatus::pair_limit_reached:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_PAIR_LIMIT_REACHED;
  case BidiWeakN0IndexStatus::bracket_stack_limit_reached:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_BRACKET_STACK_LIMIT_REACHED;
  }
  return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_NOT_AVAILABLE;
}

std::uint32_t map_visual_index_status(
    plainroot_render_text_bidi_source_status_v1 status) noexcept {
  switch (status) {
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_OK;
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_RESOURCE_LIMIT:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_RESOURCE_LIMIT;
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_CANCELLED:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_CANCELLED;
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_CHANGED:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_SOURCE_CHANGED;
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_STALE:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_STALE;
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_FAILED:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_READ_FAILED;
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_UNSUPPORTED_SIZE:
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_WINDOW_TOO_LARGE:
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_UNSUPPORTED_FSI:
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_UNSUPPORTED_ISOLATES:
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_UNSUPPORTED_EMBEDDING_LEVELS:
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_PARAGRAPH_SEPARATOR:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_UNSUPPORTED;
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_INVALID_REQUEST:
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_INVALID_UTF8:
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_IN_PROGRESS:
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_INVALID_REQUEST;
  }
  return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_INVALID_REQUEST;
}

plainroot::render::prototype::detail::BidiSourceReadStatus
read_bridge(void *user_data, std::uint32_t byte_offset, char *destination,
            std::size_t requested_bytes, std::size_t *bytes_read) {
  auto *analysis =
      static_cast<plainroot_render_text_bidi_source_analysis_v1 *>(user_data);
  if (analysis == nullptr || analysis->source.read_at == nullptr ||
      bytes_read == nullptr)
    return plainroot::render::prototype::detail::BidiSourceReadStatus::io_error;
  *bytes_read = 0;
  const auto status = analysis->source.read_at(
      analysis->source.user_data, analysis->source.identity,
      analysis->source.revision, byte_offset, destination, requested_bytes,
      bytes_read);
  switch (status) {
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_OK:
    return plainroot::render::prototype::detail::BidiSourceReadStatus::ok;
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_CANCELLED:
    return plainroot::render::prototype::detail::BidiSourceReadStatus::
        cancelled;
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_CHANGED:
    return plainroot::render::prototype::detail::BidiSourceReadStatus::
        source_changed;
  case PLAINROOT_RENDER_TEXT_BIDI_SOURCE_READ_ERROR:
  default:
    return plainroot::render::prototype::detail::BidiSourceReadStatus::io_error;
  }
}

std::uint32_t map_bidi_class(std::int8_t raw) noexcept {
  switch (static_cast<UCharDirection>(raw)) {
  case U_LEFT_TO_RIGHT:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_L;
  case U_RIGHT_TO_LEFT:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_R;
  case U_RIGHT_TO_LEFT_ARABIC:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_AL;
  case U_EUROPEAN_NUMBER:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_EN;
  case U_EUROPEAN_NUMBER_SEPARATOR:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_ES;
  case U_EUROPEAN_NUMBER_TERMINATOR:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_ET;
  case U_ARABIC_NUMBER:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_AN;
  case U_COMMON_NUMBER_SEPARATOR:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_CS;
  case U_BLOCK_SEPARATOR:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_B;
  case U_SEGMENT_SEPARATOR:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_S;
  case U_WHITE_SPACE_NEUTRAL:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_WS;
  case U_OTHER_NEUTRAL:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_ON;
  case U_DIR_NON_SPACING_MARK:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_NSM;
  case U_BOUNDARY_NEUTRAL:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_BN;
  case U_LEFT_TO_RIGHT_EMBEDDING:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_LRE;
  case U_LEFT_TO_RIGHT_OVERRIDE:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_LRO;
  case U_RIGHT_TO_LEFT_EMBEDDING:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_RLE;
  case U_RIGHT_TO_LEFT_OVERRIDE:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_RLO;
  case U_POP_DIRECTIONAL_FORMAT:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_PDF;
  case U_LEFT_TO_RIGHT_ISOLATE:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_LRI;
  case U_RIGHT_TO_LEFT_ISOLATE:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_RLI;
  case U_FIRST_STRONG_ISOLATE:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_FSI;
  case U_POP_DIRECTIONAL_ISOLATE:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_PDI;
  default:
    return PLAINROOT_RENDER_TEXT_BIDI_CLASS_UNKNOWN;
  }
  return PLAINROOT_RENDER_TEXT_BIDI_CLASS_UNKNOWN;
}

} // namespace

extern "C" {

plainroot_render_text_bidi_source_analysis_v1 *
plainroot_render_text_bidi_source_analysis_create_v1(
    const plainroot_render_text_bidi_source_options_v1 *options) {
  try {
    auto analysis =
        std::make_unique<plainroot_render_text_bidi_source_analysis_v1>();
    if (options == nullptr || options->struct_size != sizeof(*options) ||
        options->source.struct_size != sizeof(options->source) ||
        options->reserved != 0 || options->source.read_at == nullptr ||
        options->source.identity == 0 || options->source.revision == 0 ||
        options->source.byte_length == 0) {
      return analysis.release();
    }
    analysis->source = options->source;
    if (options->source.byte_length > static_cast<std::uint64_t>(INT32_MAX)) {
      analysis->status = PLAINROOT_RENDER_TEXT_BIDI_SOURCE_UNSUPPORTED_SIZE;
      return analysis.release();
    }
    analysis->paragraph = {
        analysis.get(), read_bridge,
        static_cast<std::uint32_t>(options->source.byte_length),
        options->source.identity, options->source.revision};
    const auto index_status =
        plainroot::render::prototype::build_bidi_weak_index(
            analysis->paragraph, options->paragraph_direction,
            &analysis->index);
    const bool incomplete_n0 =
        index_status == BidiExplicitWindowStatus::ok &&
        analysis->index.n0_index_status != BidiWeakN0IndexStatus::complete;
    const bool needs_full_fallback =
        index_status == BidiExplicitWindowStatus::unsupported_fsi ||
        index_status == BidiExplicitWindowStatus::unsupported_isolates ||
        index_status ==
            BidiExplicitWindowStatus::unsupported_embedding_levels ||
        incomplete_n0;
    if (needs_full_fallback) {
      analysis->fallback_attempted = true;
      analysis->fallback_prior_source_bytes_scanned =
          analysis->index.source_bytes_scanned;
      analysis->fallback_prior_source_bytes_read =
          analysis->index.source_bytes_read;
      analysis->index = {};
      auto full_fallback =
          std::make_unique<plainroot::render::prototype::detail::
                               BidiFullFallbackSourceAnalysis>();
      const auto full_status = full_fallback->build(
          analysis->paragraph, options->paragraph_direction);
      analysis->fallback_source_bytes_scanned =
          full_fallback->source_bytes_scanned();
      analysis->fallback_source_bytes_read = full_fallback->source_bytes_read();
      analysis->status = map_status(full_status);
      if (full_status == BidiExplicitWindowStatus::ok) {
        analysis->n0_status = PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_COMPLETE;
        analysis->full_fallback = std::move(full_fallback);
      }
    } else {
      analysis->status = map_status(index_status);
    }
    if (analysis->status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK &&
        analysis->full_fallback == nullptr)
      analysis->n0_status = map_n0_status(analysis->index.n0_index_status);
    return analysis.release();
  } catch (...) {
    return nullptr;
  }
}

plainroot_render_text_bidi_source_analysis_v1 *
plainroot_render_text_bidi_source_analysis_create_incremental_v1(
    const plainroot_render_text_bidi_source_options_v1 *options) {
  try {
    auto analysis =
        std::make_unique<plainroot_render_text_bidi_source_analysis_v1>();
    if (options == nullptr || options->struct_size != sizeof(*options) ||
        options->source.struct_size != sizeof(options->source) ||
        options->reserved != 0 || options->source.read_at == nullptr ||
        options->source.identity == 0 || options->source.revision == 0 ||
        options->source.byte_length == 0) {
      return analysis.release();
    }
    if (options->source.byte_length > static_cast<std::uint64_t>(INT32_MAX)) {
      analysis->status = PLAINROOT_RENDER_TEXT_BIDI_SOURCE_UNSUPPORTED_SIZE;
      return analysis.release();
    }
    if (!plainroot::render::prototype::source_impl::
            valid_paragraph_direction(options->paragraph_direction)) {
      analysis->status = PLAINROOT_RENDER_TEXT_BIDI_SOURCE_INVALID_REQUEST;
      return analysis.release();
    }

    analysis->source = options->source;
    analysis->paragraph_direction = options->paragraph_direction;
    analysis->paragraph = {
        analysis.get(), read_bridge,
        static_cast<std::uint32_t>(options->source.byte_length),
        options->source.identity, options->source.revision};
    analysis->incremental_builder =
        std::make_unique<plainroot::render::prototype::source_impl::
                             BidiWeakSourceIndexBuilder>(
            analysis->paragraph, options->paragraph_direction,
            &analysis->index);
    analysis->status = PLAINROOT_RENDER_TEXT_BIDI_SOURCE_IN_PROGRESS;
    return analysis.release();
  } catch (...) {
    return nullptr;
  }
}

uint32_t plainroot_render_text_bidi_source_analysis_advance_v1(
    plainroot_render_text_bidi_source_analysis_v1 *analysis,
    uint32_t max_source_bytes) {
  if (analysis == nullptr || max_source_bytes == 0)
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_INVALID_REQUEST;
  if (analysis->status != PLAINROOT_RENDER_TEXT_BIDI_SOURCE_IN_PROGRESS ||
      analysis->incremental_builder == nullptr)
    return analysis->status;

  try {
    bool complete = false;
    const auto index_status = analysis->incremental_builder->advance(
        max_source_bytes, &complete);
    if (index_status == BidiExplicitWindowStatus::cancelled)
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_CANCELLED;
    if (index_status != BidiExplicitWindowStatus::ok) {
      analysis->status = map_status(index_status);
      analysis->incremental_builder.reset();
      return analysis->status;
    }
    if (!complete)
      return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_IN_PROGRESS;

    analysis->incremental_builder.reset();
    const bool incomplete_n0 =
        analysis->index.n0_index_status != BidiWeakN0IndexStatus::complete;
    const bool needs_full_fallback =
        analysis->index.status == BidiExplicitWindowStatus::unsupported_fsi ||
        analysis->index.status ==
            BidiExplicitWindowStatus::unsupported_isolates ||
        analysis->index.status ==
            BidiExplicitWindowStatus::unsupported_embedding_levels ||
        incomplete_n0;
    if (needs_full_fallback) {
      analysis->fallback_attempted = true;
      analysis->fallback_prior_source_bytes_scanned =
          analysis->index.source_bytes_scanned;
      analysis->fallback_prior_source_bytes_read =
          analysis->index.source_bytes_read;
      analysis->index = {};
      auto full_fallback = std::make_unique<plainroot::render::prototype::
                               detail::BidiFullFallbackSourceAnalysis>();
      const auto full_status = full_fallback->build(
          analysis->paragraph, analysis->paragraph_direction);
      analysis->fallback_source_bytes_scanned =
          full_fallback->source_bytes_scanned();
      analysis->fallback_source_bytes_read =
          full_fallback->source_bytes_read();
      analysis->status = map_status(full_status);
      if (full_status == BidiExplicitWindowStatus::ok) {
        analysis->n0_status = PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_COMPLETE;
        analysis->full_fallback = std::move(full_fallback);
      }
    } else {
      analysis->status = map_status(analysis->index.status);
    }
    if (analysis->status == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK &&
        analysis->full_fallback == nullptr)
      analysis->n0_status = map_n0_status(analysis->index.n0_index_status);
    return analysis->status;
  } catch (...) {
    analysis->status = PLAINROOT_RENDER_TEXT_BIDI_SOURCE_RESOURCE_LIMIT;
    analysis->incremental_builder.reset();
    return analysis->status;
  }
}

void plainroot_render_text_bidi_source_analysis_destroy_v1(
    plainroot_render_text_bidi_source_analysis_v1 *analysis) {
  delete analysis;
}

int plainroot_render_text_bidi_source_analysis_get_metrics_v1(
    const plainroot_render_text_bidi_source_analysis_v1 *analysis,
    plainroot_render_text_bidi_source_metrics_v1 *metrics) {
  if (analysis == nullptr || metrics == nullptr ||
      metrics->struct_size != sizeof(*metrics))
    return 0;
  metrics->status = analysis->status;
  metrics->n0_status = analysis->n0_status;
  if (analysis->incremental_builder != nullptr) {
    metrics->paragraph_level =
        analysis->incremental_builder->paragraph_level();
  } else if (analysis->full_fallback != nullptr) {
    metrics->paragraph_level = analysis->full_fallback->paragraph_level();
  } else {
    metrics->paragraph_level = analysis->index.paragraph_level;
  }
  metrics->source_identity = analysis->source.identity;
  metrics->source_revision = analysis->source.revision;
  metrics->source_byte_length = analysis->source.byte_length;
  if (analysis->incremental_builder != nullptr) {
    metrics->source_bytes_scanned =
        analysis->incremental_builder->source_bytes_scanned();
    metrics->source_bytes_read =
        analysis->incremental_builder->source_bytes_read();
    metrics->retained_index_capacity_bytes =
        analysis->incremental_builder->retained_capacity_bytes();
  } else if (analysis->fallback_attempted) {
    metrics->source_bytes_scanned = saturated_add(
        analysis->fallback_prior_source_bytes_scanned,
        analysis->fallback_source_bytes_scanned);
    metrics->source_bytes_read = saturated_add(
        analysis->fallback_prior_source_bytes_read,
        analysis->fallback_source_bytes_read);
    metrics->retained_index_capacity_bytes =
        analysis->full_fallback != nullptr
            ? analysis->full_fallback->retained_capacity_bytes()
            : analysis->index.retained_capacity_bytes;
  } else {
    metrics->source_bytes_scanned = analysis->index.source_bytes_scanned;
    metrics->source_bytes_read = analysis->index.source_bytes_read;
    metrics->retained_index_capacity_bytes =
        analysis->index.retained_capacity_bytes;
  }
  return 1;
}

plainroot_render_text_bidi_source_window_v1 *
plainroot_render_text_bidi_source_analysis_resolve_window_v1(
    const plainroot_render_text_bidi_source_analysis_v1 *analysis,
    std::uint64_t expected_identity, std::uint64_t expected_revision,
    std::uint64_t byte_offset, std::uint64_t byte_length) {
  try {
    auto window =
        std::make_unique<plainroot_render_text_bidi_source_window_v1>();
    if (analysis == nullptr)
      return window.release();
    window->n0_status = analysis->n0_status;
    window->byte_offset = byte_offset;
    window->byte_length = byte_length;
    if (analysis->status != PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK) {
      window->status_override = analysis->status;
      return window.release();
    }
    if (expected_identity != analysis->source.identity ||
        expected_revision != analysis->source.revision) {
      window->window.status = BidiExplicitWindowStatus::stale_source;
      return window.release();
    }
    if (byte_length == 0 ||
        byte_length > PLAINROOT_RENDER_TEXT_BIDI_SOURCE_WINDOW_MAX_BYTES_V1) {
      window->status_override =
          PLAINROOT_RENDER_TEXT_BIDI_SOURCE_WINDOW_TOO_LARGE;
      return window.release();
    }
    if (byte_offset > analysis->source.byte_length ||
        byte_length > analysis->source.byte_length - byte_offset) {
      window->window.status = BidiExplicitWindowStatus::invalid_request;
      return window.release();
    }
    if (analysis->full_fallback != nullptr) {
      window->window.paragraph_level =
          analysis->full_fallback->paragraph_level();
      window->window.status = analysis->full_fallback->resolve_window(
          static_cast<std::uint32_t>(byte_offset),
          static_cast<std::uint32_t>(byte_length), &window->visual_runs);
    } else {
      window->window.status =
          plainroot::render::prototype::resolve_bidi_weak_types_window(
              analysis->index, analysis->paragraph,
              static_cast<std::uint32_t>(byte_offset),
              static_cast<std::uint32_t>(byte_length), &window->window);
      if (window->window.status == BidiExplicitWindowStatus::ok &&
          !plainroot::render::prototype::detail::build_bidi_source_visual_runs(
              window->window, analysis->source.byte_length,
              &window->visual_runs))
        window->window.status = BidiExplicitWindowStatus::resource_limit;
    }
    window->window.retained_capacity_bytes +=
        window->visual_runs.capacity() *
        sizeof(plainroot::render::prototype::detail::BidiSourceVisualRun);
    return window.release();
  } catch (...) {
    return nullptr;
  }
}

int plainroot_render_text_bidi_source_analysis_resolve_window_edges_v1(
    const plainroot_render_text_bidi_source_analysis_v1 *analysis,
    std::uint64_t expected_identity, std::uint64_t expected_revision,
    std::uint64_t byte_offset, std::uint64_t byte_length,
    plainroot_render_text_bidi_source_window_edges_v1 *edges) {
  if (edges == nullptr || edges->struct_size != sizeof(*edges)) return 0;
  const std::uint32_t struct_size = edges->struct_size;
  *edges = {};
  edges->struct_size = struct_size;
  edges->status = PLAINROOT_RENDER_TEXT_BIDI_SOURCE_INVALID_REQUEST;
  if (analysis == nullptr) return 1;
  if (analysis->status != PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK) {
    edges->status = analysis->status;
    return 1;
  }
  if (expected_identity != analysis->source.identity ||
      expected_revision != analysis->source.revision) {
    edges->status = PLAINROOT_RENDER_TEXT_BIDI_SOURCE_STALE;
    return 1;
  }
  if (analysis->source.byte_length > static_cast<std::uint64_t>(INT32_MAX) ||
      byte_length == 0 ||
      byte_length > PLAINROOT_RENDER_TEXT_BIDI_SOURCE_WINDOW_MAX_BYTES_V1 ||
      byte_offset > analysis->source.byte_length ||
      byte_length > analysis->source.byte_length - byte_offset)
    return 1;

  const auto window_start = static_cast<std::uint32_t>(byte_offset);
  const auto window_end = static_cast<std::uint32_t>(byte_offset + byte_length);
  plainroot::render::prototype::detail::BidiSourceWindowEdges resolved_edges;
  BidiExplicitWindowStatus status = BidiExplicitWindowStatus::resource_limit;
  try {
    status = plainroot::render::prototype::detail::
        resolve_bidi_source_window_edges(
            analysis->paragraph, analysis->index, analysis->full_fallback.get(),
            window_start, window_end, &resolved_edges);
  } catch (...) {
    status = BidiExplicitWindowStatus::resource_limit;
  }
  edges->status = map_status(status);
  edges->source_bytes_scanned = resolved_edges.source_bytes_scanned;
  edges->source_bytes_read = resolved_edges.source_bytes_read;
  if (status == BidiExplicitWindowStatus::ok) {
    edges->has_preceding_level =
        resolved_edges.has_preceding_level ? 1U : 0U;
    edges->preceding_resolved_level =
        resolved_edges.preceding_resolved_level;
    edges->has_following_level =
        resolved_edges.has_following_level ? 1U : 0U;
    edges->following_resolved_level =
        resolved_edges.following_resolved_level;
  }
  return 1;
}

plainroot_render_text_bidi_source_visual_index_v1 *
plainroot_render_text_bidi_source_visual_index_create_v1(
    const plainroot_render_text_bidi_source_analysis_v1 *analysis,
    std::uint64_t maximum_retained_bytes) {
  if (analysis == nullptr)
    return nullptr;
  try {
    auto index = std::make_unique<
        plainroot_render_text_bidi_source_visual_index_v1>();
    index->analysis = analysis;
    index->maximum_retained_bytes = maximum_retained_bytes;

    if (analysis->status != PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK) {
      index->status = map_visual_index_status(analysis->status);
    } else if (maximum_retained_bytes == 0 ||
               maximum_retained_bytes >
                   PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_MAX_BYTES_V1) {
      index->status =
          PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_INVALID_REQUEST;
    } else if (analysis->full_fallback != nullptr ||
               analysis->n0_status !=
                   PLAINROOT_RENDER_TEXT_BIDI_SOURCE_N0_COMPLETE) {
      index->status =
          PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_UNSUPPORTED;
    } else {
      index->implementation = std::make_unique<
          plainroot::render::prototype::detail::BidiSourceVisualOrderIndex>(
          &analysis->paragraph, &analysis->index, maximum_retained_bytes,
          true);
      index->status = index->implementation->status();
    }
    return index.release();
  } catch (...) {
    return nullptr;
  }
}

void plainroot_render_text_bidi_source_visual_index_destroy_v1(
    plainroot_render_text_bidi_source_visual_index_v1 *index) {
  delete index;
}

std::uint32_t plainroot_render_text_bidi_source_visual_index_advance_v1(
    plainroot_render_text_bidi_source_visual_index_v1 *index,
    std::uint32_t max_source_bytes) {
  if (index == nullptr || max_source_bytes == 0)
    return PLAINROOT_RENDER_TEXT_BIDI_SOURCE_VISUAL_INDEX_INVALID_REQUEST;
  if (index->implementation != nullptr) {
    index->status = index->implementation->advance(max_source_bytes);
  }
  return index->status;
}

int plainroot_render_text_bidi_source_visual_index_get_metrics_v1(
    const plainroot_render_text_bidi_source_visual_index_v1 *index,
    plainroot_render_text_bidi_source_visual_index_metrics_v1 *metrics) {
  if (index == nullptr || metrics == nullptr ||
      metrics->struct_size != sizeof(*metrics))
    return 0;
  if (index->implementation != nullptr)
    return index->implementation->get_metrics(metrics) ? 1 : 0;

  const std::uint32_t struct_size = metrics->struct_size;
  *metrics = {};
  metrics->struct_size = struct_size;
  metrics->status = index->status;
  metrics->source_identity = index->analysis->source.identity;
  metrics->source_revision = index->analysis->source.revision;
  metrics->source_byte_length = index->analysis->source.byte_length;
  metrics->maximum_retained_bytes = index->maximum_retained_bytes;
  return 1;
}

int plainroot_render_text_bidi_source_visual_index_get_visual_run_v1(
    const plainroot_render_text_bidi_source_visual_index_v1 *index,
    std::uint64_t expected_identity, std::uint64_t expected_revision,
    std::size_t visual_order,
    plainroot_render_text_bidi_source_global_visual_run_v1 *run) {
  if (index == nullptr || index->implementation == nullptr)
    return 0;
  return index->implementation->get_visual_run(expected_identity,
                                               expected_revision, visual_order,
                                               run)
             ? 1
             : 0;
}

int plainroot_render_text_bidi_source_visual_index_get_run_at_caret_v1(
    const plainroot_render_text_bidi_source_visual_index_v1 *index,
    std::uint64_t expected_identity, std::uint64_t expected_revision,
    std::uint64_t byte_offset, std::uint32_t affinity,
    plainroot_render_text_bidi_source_global_visual_run_v1 *run) {
  if (index == nullptr || index->implementation == nullptr)
    return 0;
  return index->implementation->get_run_at_caret(
             expected_identity, expected_revision, byte_offset, affinity, run)
             ? 1
             : 0;
}

void plainroot_render_text_bidi_source_window_destroy_v1(
    plainroot_render_text_bidi_source_window_v1 *window) {
  delete window;
}

int plainroot_render_text_bidi_source_window_get_metrics_v1(
    const plainroot_render_text_bidi_source_window_v1 *window,
    plainroot_render_text_bidi_source_window_metrics_v1 *metrics) {
  if (window == nullptr || metrics == nullptr ||
      metrics->struct_size != sizeof(*metrics))
    return 0;
  metrics->status =
      window->status_override == PLAINROOT_RENDER_TEXT_BIDI_SOURCE_OK
          ? static_cast<std::uint32_t>(map_status(window->window.status))
          : window->status_override;
  metrics->n0_status = window->n0_status;
  metrics->paragraph_level = window->window.paragraph_level;
  metrics->source_byte_offset = window->byte_offset;
  metrics->source_byte_length = window->byte_length;
  metrics->source_bytes_scanned = window->window.source_bytes_scanned;
  metrics->source_bytes_read = window->window.source_bytes_read;
  metrics->retained_window_capacity_bytes =
      window->window.retained_capacity_bytes;
  metrics->item_count = window->window.items.size();
  return 1;
}

int plainroot_render_text_bidi_source_window_get_item_v1(
    const plainroot_render_text_bidi_source_window_v1 *window, size_t index,
    plainroot_render_text_bidi_source_item_v1 *item) {
  if (window == nullptr || item == nullptr ||
      item->struct_size != sizeof(*item) ||
      index >= window->window.items.size())
    return 0;
  const auto &source = window->window.items[index];
  item->codepoint = source.codepoint;
  item->source_byte_offset = source.source_byte_offset;
  item->original_class = map_bidi_class(source.original_bidi_type);
  item->explicit_class = map_bidi_class(source.explicit_bidi_type);
  item->weak_class = map_bidi_class(source.weak_bidi_type);
  item->weak_resolved_class = map_bidi_class(source.weak_resolved_bidi_type);
  item->explicit_level = source.explicit_level;
  item->resolved_level = source.resolved_level;
  item->removed_from_implicit = source.removed_from_implicit ? 1u : 0u;
  return 1;
}

size_t plainroot_render_text_bidi_source_window_visual_run_count_v1(
    const plainroot_render_text_bidi_source_window_v1 *window) {
  return window == nullptr ? 0 : window->visual_runs.size();
}

int plainroot_render_text_bidi_source_window_get_visual_run_v1(
    const plainroot_render_text_bidi_source_window_v1 *window, size_t index,
    plainroot_render_text_bidi_source_visual_run_v1 *run) {
  if (window == nullptr || run == nullptr || run->struct_size != sizeof(*run) ||
      index >= window->visual_runs.size())
    return 0;
  const auto &source = window->visual_runs[index];
  run->byte_start = source.byte_start;
  run->byte_end = source.byte_end;
  run->resolved_level = source.level;
  run->direction = (source.level & 1U) != 0 ? PLAINROOT_RENDER_TEXT_RTL
                                            : PLAINROOT_RENDER_TEXT_LTR;
  return 1;
}

} // extern "C"
