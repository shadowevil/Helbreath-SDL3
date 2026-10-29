#pragma once

#include <cstddef>
#include <string_view>

namespace hb::shared::db
{

	// Which of the four server schemas a view is; each kind names a schemata Model in hb_schema. The keys between them
	// are real, so they build world, player, gamedata, then logistics (.claude/design/plans/completed/mysql_transition.md sect. 2.6).
	enum class schema_kind
	{
		world,
		gamedata,
		player,
		logistics,
	};

	// One view per schema_kind enumerator.
	inline constexpr std::size_t schema_kind_count = 4;

	// The kind's key: "world", "gamedata", "player", "logistics". It is the suffix every schema name carries
	// (hb_world), the alias a cross-schema key names, and the directory its data migrations live in.
	[[nodiscard]] std::string_view database_key(schema_kind kind);

} // namespace hb::shared::db
