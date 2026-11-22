#include <plainroot/render/text.h>

#include "text_internal.hpp"

#include <hb.h>
#include <hb-ot.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <memory>
#include <string_view>
#include <utility>

namespace {
using Font = plainroot_render_text_font_data;
std::atomic<uint64_t> next_font_id{1};
}  // namespace

namespace {
bool valid_axis_tag(uint32_t tag) {
  for (unsigned shift = 0; shift < 32; shift += 8) {
    const auto byte = static_cast<unsigned char>(tag >> (24 - shift));
    if (byte < 0x20 || byte > 0x7e) return false;
  }
  return true;
}

using FontBytes = std::vector<char>;

std::shared_ptr<const FontBytes> share_font_bytes(std::string_view source) {
  struct Entry {
    size_t hash;
    std::weak_ptr<const FontBytes> bytes;
  };
  static std::mutex mutex;
  static std::vector<Entry> sources;
  constexpr size_t maximum_entries = 64;
  const auto hash = std::hash<std::string_view>{}(source);
  const std::lock_guard lock(mutex);
  std::erase_if(sources, [](const auto &entry) { return entry.bytes.expired(); });
  for (const auto &entry : sources) {
    if (entry.hash != hash) continue;
    auto bytes = entry.bytes.lock();
    if (bytes && source == std::string_view(bytes->data(), bytes->size()))
      return bytes;
  }
  auto copy = std::make_shared<const FontBytes>(source.begin(), source.end());
  // Entries never keep font data alive. Bound metadata even if every face is in use.
  if (sources.size() == maximum_entries) sources.erase(sources.begin());
  sources.push_back({hash, copy});
  return copy;
}

std::shared_ptr<Font> create_font_from_bytes(
    std::shared_ptr<const FontBytes> bytes, uint32_t face_index,
    const plainroot_render_text_variation_v1 *variations, size_t variation_count) {
  auto font = std::make_shared<Font>();
  font->bytes = std::move(bytes);
  auto *blob = hb_blob_create_or_fail(
      font->bytes->data(), static_cast<unsigned>(font->bytes->size()),
      HB_MEMORY_MODE_READONLY, nullptr, nullptr);
  if (blob == nullptr) return {};
  if (face_index >= hb_face_count(blob)) {
    hb_blob_destroy(blob);
    return {};
  }
  font->face = hb_face_create(blob, face_index);
  hb_blob_destroy(blob);
  if (font->face == nullptr || !hb_face_get_glyph_count(font->face) ||
      !hb_face_get_upem(font->face))
    return {};
  if (variation_count > hb_ot_var_get_axis_count(font->face)) return {};

  font->variations.reserve(variation_count);
  for (size_t i = 0; i < variation_count; ++i) {
    const auto &variation = variations[i];
    if (!valid_axis_tag(variation.axis_tag) ||
        !std::isfinite(variation.value))
      return {};
    for (size_t previous = 0; previous < i; ++previous)
      if (variations[previous].axis_tag == variation.axis_tag) return {};
    hb_ot_var_axis_info_t axis{};
    if (!hb_ot_var_find_axis_info(font->face, variation.axis_tag, &axis) ||
        variation.value < axis.min_value ||
        variation.value > axis.max_value)
      return {};
    font->variations.push_back(variation);
  }

  hb_face_make_immutable(font->face);
  font->shaping_font = hb_font_create(font->face);
  if (font->shaping_font == nullptr ||
      font->shaping_font == hb_font_get_empty())
    return {};
  hb_ot_font_set_funcs(font->shaping_font);
  if (!font->variations.empty()) {
    std::vector<hb_variation_t> hb_variations;
    hb_variations.reserve(font->variations.size());
    for (const auto &variation : font->variations)
      hb_variations.push_back({variation.axis_tag, variation.value});
    hb_font_set_variations(font->shaping_font, hb_variations.data(),
                           static_cast<unsigned>(hb_variations.size()));
  }
  const auto upem = hb_face_get_upem(font->face);
  hb_font_set_scale(font->shaping_font, static_cast<int>(upem),
                    static_cast<int>(upem));
  hb_font_make_immutable(font->shaping_font);
  font->face_index = face_index;
  // Refuse identities after exhaustion instead of reusing a previous ID.
  auto id = next_font_id.load(std::memory_order_relaxed);
  do {
    if (id == std::numeric_limits<uint64_t>::max()) return {};
  } while (!next_font_id.compare_exchange_weak(id, id + 1,
                                              std::memory_order_relaxed));
  font->id = id;
  return font;
}

std::shared_ptr<Font> create_font(
    const void *font_data, size_t font_data_size, uint32_t face_index,
    const plainroot_render_text_variation_v1 *variations, size_t variation_count) {
  if (!font_data || font_data_size == 0 ||
      font_data_size > std::numeric_limits<unsigned>::max() ||
      variation_count > std::numeric_limits<unsigned>::max() ||
      (variation_count != 0 && variations == nullptr))
    return {};
  auto bytes = share_font_bytes({static_cast<const char *>(font_data), font_data_size});
  return create_font_from_bytes(std::move(bytes), face_index, variations, variation_count);
}
}  // namespace

std::shared_ptr<const plainroot_render_text_font_data>
plainroot_render_text_font_with_weight(
    const std::shared_ptr<const plainroot_render_text_font_data>& font,
    float weight) {
  if (!font || !std::isfinite(weight)) return font;
  constexpr uint32_t weight_tag = PLAINROOT_RENDER_TEXT_TAG('w', 'g', 'h', 't');
  hb_ot_var_axis_info_t axis{};
  if (!hb_ot_var_find_axis_info(font->face, weight_tag, &axis)) return font;
  const float value = std::clamp(weight, axis.min_value, axis.max_value);
  auto variations = font->variations;
  auto existing = std::find_if(variations.begin(), variations.end(),
      [](const auto& item) {
        return item.axis_tag == PLAINROOT_RENDER_TEXT_TAG('w', 'g', 'h', 't');
      });
  if (existing != variations.end() && existing->value == value) return font;
  if (existing == variations.end()) variations.push_back({weight_tag, value});
  else existing->value = value;
  auto weighted = create_font_from_bytes(font->bytes, font->face_index,
                                         variations.data(), variations.size());
  return weighted ? weighted : font;
}

extern "C" {
plainroot_render_text_context *plainroot_render_text_context_create_v1(
    const plainroot_render_text_context_options_v1 *options) {
  if (!options || options->struct_size != sizeof(*options)) return nullptr;
  try {
    auto font = create_font(options->font_data, options->font_data_size,
                            options->face_index, nullptr, 0);
    if (!font) return nullptr;
    auto context = std::make_unique<plainroot_render_text_context>();
    context->fonts.push_back(std::move(font));
    return context.release();
  } catch (...) { return nullptr; }
}

plainroot_render_text_context *plainroot_render_text_context_create_v2(
    const plainroot_render_text_context_options_v2 *options) {
  if (!options || options->struct_size != sizeof(*options)) return nullptr;
  try {
    auto font = create_font(options->font_data, options->font_data_size,
                            options->face_index, options->variations,
                            options->variation_count);
    if (!font) return nullptr;
    auto context = std::make_unique<plainroot_render_text_context>();
    context->fonts.push_back(std::move(font));
    return context.release();
  } catch (...) { return nullptr; }
}

plainroot_render_text_context *plainroot_render_text_context_create_v3(
    const plainroot_render_text_context_options_v3 *options) {
  if (!options || options->struct_size != sizeof(*options) ||
      options->fonts == nullptr || options->font_count == 0 ||
      options->font_count > 64)
    return nullptr;
  try {
    auto context = std::make_unique<plainroot_render_text_context>();
    context->fonts.reserve(options->font_count);
    for (size_t index = 0; index < options->font_count; ++index) {
      const auto& source = options->fonts[index];
      if (source.struct_size != sizeof(source)) return nullptr;
      auto font = create_font(source.font_data, source.font_data_size,
                              source.face_index, source.variations,
                              source.variation_count);
      if (!font) return nullptr;
      context->fonts.push_back(std::move(font));
    }
    return context.release();
  } catch (...) { return nullptr; }
}

void plainroot_render_text_context_destroy(plainroot_render_text_context *context) {
  delete context;
}

}  // extern "C"
