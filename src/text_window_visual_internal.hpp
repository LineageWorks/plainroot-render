#ifndef PLAINROOT_RENDER_TEXT_WINDOW_VISUAL_INTERNAL_HPP
#define PLAINROOT_RENDER_TEXT_WINDOW_VISUAL_INTERNAL_HPP

#include "text_internal.hpp"
#include "text_window_internal.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <vector>

namespace plainroot::render::prototype::detail {

struct Cluster final {
  std::uint32_t byte_start = 0;
  std::uint32_t byte_end = 0;
  float left = 0.0F;
  float right = 0.0F;
};

struct RunProfile final {
  Run run;
  float visual_left = 0.0F;
  float width = 0.0F;
  float normalization_shift = 0.0F;
  std::vector<Cluster> clusters;
  std::vector<plainroot_render_text_caret_stop_data> carets;
};

struct SelectedRange final {
  std::size_t run_index = 0;
  std::size_t byte_start = 0;
  std::size_t byte_end = 0;
  float visual_left = 0.0F;
  float visual_right = 0.0F;
};

bool add_bytes(std::size_t amount, std::size_t *total);

template <typename T>
std::size_t vector_capacity_bytes(const std::vector<T> &items) {
  if (items.capacity() > std::numeric_limits<std::size_t>::max() / sizeof(T))
    return std::numeric_limits<std::size_t>::max();
  return items.capacity() * sizeof(T);
}

bool grapheme_boundaries(std::string_view utf8,
                         std::vector<std::uint32_t> *boundaries);
bool has_negative_rtl_advances(const plainroot_render_text_layout *layout,
                               std::uint32_t direction);
std::size_t layout_storage_bytes(const plainroot_render_text_layout *layout);
bool make_run_clusters(const plainroot_render_text_layout *layout,
                       float normalization_shift,
                       std::size_t paragraph_byte_start,
                       const std::vector<std::uint32_t> &graphemes,
                       std::vector<Cluster> *clusters);
bool query_anchor_in_run(const plainroot_render_text_layout *layout,
                         const Run &run, float visual_left,
                         float normalization_shift, std::uint64_t base,
                         std::uint64_t requested_offset,
                         std::uint32_t requested_affinity,
                         std::size_t run_index, std::size_t *matches,
                         std::size_t *anchor_run, float *anchor_x);
bool copy_run_carets(
    const plainroot_render_text_layout *layout, float normalization_shift,
    std::vector<plainroot_render_text_caret_stop_data> *carets);

} // namespace plainroot::render::prototype::detail

#endif
