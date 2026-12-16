#pragma once

#include "base/basic_types.h"

namespace AyuUnreadIndicators {

[[nodiscard]] bool IsDisabled(uint64 userId);
void SetDisabled(uint64 userId, bool disabled);

} // namespace AyuUnreadIndicators
