#pragma once

#include <string_view>

namespace hb::shared::db
{

	// Which of the three server schemas a view is. The schema itself is CODE - each kind names a
	// schemata Model in hb_schema (src/schema/models/models.h) that the owning server ensures its
	// schema against - so this enum is what a call site passes instead of trusting a name.
	//
	// The three are separate MySQL schemas on ONE server, with separate lifetimes: world is authored
	// content, gamedata is regenerable runtime state, player is user data. Since P4 of the MySQL plan
	// the references between them are real foreign keys (rc.7 cross-schema keys, bound per run to the
	// environment's schema names), so the order they are built in follows the keys: world, then
	// player, then gamedata. Those keys are the whole guard (the boot reference sweep is gone): a
	// content change cannot remove an item or map a player holds, and removed content takes its
	// spell-book and gamedata rows with it (plan sect. 2.6).
	enum class schema_kind
	{
		world,
		gamedata,
		player,
	};

	// The kind's key: "world", "gamedata", "player". It is the suffix every schema name carries
	// (hb_world), the alias a cross-schema key names, and the directory its data migrations live in.
	[[nodiscard]] std::string_view database_key(schema_kind kind);

} // namespace hb::shared::db
