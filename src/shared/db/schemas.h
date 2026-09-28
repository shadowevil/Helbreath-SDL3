#pragma once

#include <filesystem>
#include <string_view>

namespace hb::shared::db
{

	// Which of the three server databases a connection is. The schema itself is CODE now - each kind
	// names a schemata Model (shared/db/models/models.h) that `database::open` builds and heals the
	// file against - so this enum is what a call site passes instead of trusting a directory name.
	//
	// The three are separate databases with separate lifetimes and deliberately NO foreign keys
	// between them: world is authored content, gamedata is regenerable runtime state, player is user
	// data. Cross-database consistency is enforced in server code (.claude/design/decisions.md, server data
	// architecture).
	enum class schema_kind
	{
		world,
		gamedata,
		player,
	};

	[[nodiscard]] std::string_view database_key(schema_kind kind);

	// DATA migrations live under <assets_dir>/db/<database_key>/data/ as files named
	// NNNN_<description>.sql, applied in id order by database::open.
	//
	// NOTE THE `data` ON THE END, because this used to point one level up. <assets_dir>/db/<key>/
	// holds the LEGACY .sql migrations (118 world, 13 player, 8 gamedata) that built these schemas one
	// ALTER at a time. Those are history: they are never replayed, never edited and never deleted
	// (the append-only rule applies to a retired file exactly as it did to a live one), and the schema
	// they arrived at is now declared by the models instead. What still runs is the `data/` subdirectory beside them, which
	// holds only what a schema differ can never work out on its own - seed content, backfills, a
	// rename. Call sites did not have to move, which is why the function kept its name.
	[[nodiscard]] std::filesystem::path migrations_dir(const std::filesystem::path& assets_dir,
	                                                   std::string_view database_key);

	// The legacy schema version each model reproduces - the point at which the .sql chain was retired.
	//
	// FROZEN, and never moved again by anything. It is written into `schema_migrations` once, on a
	// database that has no history of its own (a fresh clone, a wipe, a verify script's throwaway
	// directory), so that `database::migration_history()` answers the same number there as it does on
	// a dev database carrying the real 118 rows. Every schema change after this point is a change to
	// the MODEL and is fingerprinted by schemata in `__schemata_meta`; every data change after it is a
	// data migration recorded in `__schemata_migrations`. Neither ever lands here, so raising these
	// numbers would be a lie about a chain that no longer runs.
	[[nodiscard]] int legacy_schema_baseline(schema_kind kind);

} // namespace hb::shared::db
