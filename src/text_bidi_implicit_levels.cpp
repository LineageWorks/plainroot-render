#include "text_bidi_implicit_levels.hpp"

#include <unicode/uchar.h>

namespace plainroot::render::prototype::detail {

void apply_implicit_bidi_levels(BidiExplicitWindow *window) {
  if (window == nullptr) return;
  for (auto &item : window->items) {
    item.resolved_level = item.explicit_level;
    if (item.removed_from_implicit) continue;

    const auto type = static_cast<UCharDirection>(item.weak_bidi_type);
    if ((item.explicit_level & 1U) == 0) {
      if (type == U_RIGHT_TO_LEFT)
        ++item.resolved_level;
      else if (type == U_EUROPEAN_NUMBER || type == U_ARABIC_NUMBER)
        item.resolved_level += 2;
    } else if (type == U_LEFT_TO_RIGHT || type == U_EUROPEAN_NUMBER ||
               type == U_ARABIC_NUMBER) {
      ++item.resolved_level;
    }
  }
}

}  // namespace plainroot::render::prototype::detail
