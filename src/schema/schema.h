#pragma once

#include "shared/db/connection.h"
#include "shared/db/schemas.h"
#include "shared/util/claude_testing.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace schemata
{
	class Model;
}

// hb_schema: the schema-change library both servers embed (models, bindings, build order, data migrations, drift checks).
// The world server ensures world, gamedata and logistics, the login server player; each waits for the other.
namespace hb::shared::schema
{

	// Who ensures the schema a side waits for, as the wait's log lines name it.
	inline constexpr std::string_view login_server_owner = "the login server";
	inline constexpr std::string_view world_server_owner = "the world server";

#ifdef DEF_CLAUDE_TESTING
	// self_test_failed_begin's own connections, as their log lines name them.
	inline constexpr std::string_view guard_probe_name = "guard_self_test";
	inline constexpr std::string_view deadlock_probe_name = "deadlock_self_test";
	// How long the killed session may take to leave the server's process list, and how often to look.
	inline constexpr std::chrono::milliseconds kill_settle_limit{2000};
	inline constexpr std::chrono::milliseconds kill_settle_poll{50};
	// What a statement refused under a guard that never began says first (connection.cpp).
	inline constexpr std::string_view never_began_prefix = "the transaction never began";
	// The deadlock probe cross-locks two rows of a seeded world table, rewriting a column to its own value.
	inline constexpr std::string_view deadlock_table = "maps";
	inline constexpr std::string_view deadlock_column = "internal_name";
	inline constexpr int deadlock_rows = 2;
	// Both probe threads hold their first row before either reaches for the other's.
	inline constexpr std::ptrdiff_t deadlock_parties = 2;

	// self_test_facade's throwaway rows, never committed: a map under a generated key, and composite-key text rows
	// under a locale no seed uses.
	inline constexpr std::string_view facade_key_table = "maps";
	inline constexpr std::string_view facade_probe_map = "hb_selftest_facade";
	inline constexpr std::string_view facade_text_table = "localization";
	inline constexpr std::string_view facade_probe_locale = "zz_selftest";
	inline constexpr std::string_view facade_probe_key = "selftest.facade.";
	// How many rows the limited and the stopped read take.
	inline constexpr int facade_probe_limit = 2;

	// What one side of the deadlock probe saw: whether it held its first row, and how its second update ended.
	struct deadlock_side
	{
		bool held = false;
		hb::shared::db::failure_kind kind = hb::shared::db::failure_kind::none;
	};
#endif

	enum class destructive_policy
	{
		// Every ordinary boot: additive and widening changes only; anything that could lose a row or a
		// column is refused by name and the side function fails.
		refuse,

		// --allow-destructive-schema: also apply destructive changes, after logging each and copying the
		// schema to <name>__pd_<UTC stamp>. Refused outright on a non-DEV build.
		allow_dev_only,
	};

	enum class readiness
	{
		absent,               // no such schema on the server
		building,             // exists, not finished (no fingerprint or no environment stamp yet)
		fingerprint_mismatch, // recorded fingerprint != this build's model
		migrations_pending,   // a data migration on disk is not recorded complete
		wrong_environment,    // stamped for another channel - fatal, never waited on
		ready,
	};

	struct side_options
	{
		// The ASSETS ROOT (the server config's assets_dir). Each kind's data migrations are read from
		// <assets_dir>/db/<database_key>/data.
		std::filesystem::path assets_dir;
		destructive_policy policy = destructive_policy::refuse;
		bool world_only = false; // world --self-test: ensure world, attach nothing else
		bool reorder_columns = false; // --reorder-columns: rebuild tables to move live columns into model order (HB-0414)
		// --accept-changed-migration <id> (repeatable): DEV only, one boot. A completed data migration named here whose file
		// changed has its new checksum re-recorded and is NOT re-run (HB-0879 / SCH-0062); every other changed migration is
		// still refused. Each id goes to the schema that holds it. Refused on a non-DEV build.
		std::vector<std::string> accept_changed_migrations;
	};

	// World server: ensure world -> wait player (owner "the login server") -> ensure gamedata -> ensure logistics. Attaches the
	// views. False after logging on any failure; nothing throws out of it.
	[[nodiscard]] bool ensure_world_side(hb::shared::db::connection& shared, const side_options& options);

	// Login server: wait world (owner "the world server") -> ensure player -> wait gamedata -> wait logistics. Attaches the
	// views. False after logging on any failure; nothing throws out of it.
	[[nodiscard]] bool ensure_login_side(hb::shared::db::connection& shared, const side_options& options);

	// Applies the data migrations on disk not yet recorded, while the server runs: each in its own transaction, never a
	// model diff, never a destructive change. False with report "restart required: <why>" when a schema pass is due, a file
	// runs before the schema pass, or a recorded file changed; true with the applied ids listed otherwise. `applied_count`,
	// when given, is set to the number applied (0 on false).
	[[nodiscard]] bool apply_pending_data_migrations(hb::shared::db::connection& shared, hb::shared::db::schema_kind kind,
	                                                 const std::filesystem::path& assets_root, std::string& report,
	                                                 std::size_t* applied_count = nullptr);

	// A SECOND connection of a process whose first already ensured (db_off_tick C1): attaches all four WITHOUT ensuring,
	// after read-only stamp and fingerprint checks; call it on the thread that owns `secondary`.
	[[nodiscard]] bool attach_ensured(hb::shared::db::connection& secondary);

	// One non-blocking look at a schema (consistent reads only). For tests and the verify self-tests.
	// `assets_dir` is the assets root, as side_options.
	[[nodiscard]] readiness probe(hb::shared::db::connection& shared, hb::shared::db::schema_kind kind,
	                              const std::filesystem::path& assets_dir);

	[[nodiscard]] const schemata::Model& model_for(hb::shared::db::schema_kind kind);

#ifdef DEF_CLAUDE_TESTING
	// Every validate(Dialect::mysql) problem in the four models, prefixed "world: " etc.; empty is clean.
	[[nodiscard]] std::vector<std::string> mysql_model_problems();

	// The facade's transaction guard against a live server: a failed begin must refuse its statements until the guard
	// goes, a nested guard is refused, and an InnoDB deadlock victim is classified retryable. `shared` has world attached;
	// reads the stamp table and cross-locks two seeded maps rows (rolled back, never changed).
	[[nodiscard]] bool self_test_failed_begin(hb::shared::db::connection& shared);

	// The facade's calls by name against a live server (HB-0219..0222): single-row and multi-row writes, upserts and
	// both reads. `shared` has world attached; every row is written under a guard that is never committed.
	[[nodiscard]] bool self_test_facade(hb::shared::db::connection& shared);
#endif

} // namespace hb::shared::schema
