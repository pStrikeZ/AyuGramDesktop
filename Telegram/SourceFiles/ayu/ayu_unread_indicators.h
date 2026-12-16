#pragma once

#include "base/basic_types.h"
#include "rpl/producer.h"

namespace AyuUnreadIndicators {

[[nodiscard]] bool IsDisabled(uint64 userId);
void SetDisabled(uint64 userId, bool disabled);

[[nodiscard]] bool IsArchiveDisabled(uint64 userId);
void SetArchiveDisabled(uint64 userId, bool disabled);
[[nodiscard]] rpl::producer<> ArchiveUpdates();

} // namespace AyuUnreadIndicators
