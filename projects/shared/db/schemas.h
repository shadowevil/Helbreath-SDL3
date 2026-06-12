#pragma once

#include "shared/db/database.h"

#include <vector>

namespace hb::shared::db
{

// Schema migrations for the three databases (docs/decisions.md, server data
// architecture). SHARED single source of truth: every process that opens a database
// must use the same list, so schemas can never diverge between servers.
[[nodiscard]] const std::vector<migration>& player_migrations();
[[nodiscard]] const std::vector<migration>& gamedata_migrations();
[[nodiscard]] const std::vector<migration>& world_migrations();

} // namespace hb::shared::db
