#pragma once

#include "shared/db/connection.h"
#include "shared/db/schemas.h"
#include "shared/util/claude_testing.h"

#include <filesystem>
#include <string>
#include <vector>

namespace schemata
{
	class Model;
}

// hb_schema: the schema-change library both servers embed (MySQL plan P4, Q4). It holds the models, the
// cross-schema bindings, the order the three schemas are built in, the data migrations, the drift checks
// and the DEV destructive opt-in. The runtime facade (shared/db) only reads and writes rows; everything
// that changes a schema's shape or content-by-migration happens here.
//
// Who ensures what: the WORLD server ensures world and gamedata, the LOGIN server ensures player. The keys
// between the schemas make a cold start world -> player -> gamedata across the two processes, so each side
// waits, bounded and logged by name, for the schema the other one owns.
namespace hb::shared::schema
{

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
	};

	// World server: ensure world -> wait player (owner "the login server") -> ensure gamedata. Attaches the
	// views. False after logging on any failure; nothing throws out of it.
	[[nodiscard]] bool ensure_world_side(hb::shared::db::connection& shared, const side_options& options);

	// Login server: wait world (owner "the world server") -> ensure player -> wait gamedata. Attaches the
	// views. False after logging on any failure; nothing throws out of it.
	[[nodiscard]] bool ensure_login_side(hb::shared::db::connection& shared, const side_options& options);

	// A SECOND connection of a process whose first connection already ran its side's ensure (the world
	// server's persistence worker, db_off_tick C1): attaches world, player and gamedata WITHOUT ensuring or
	// migrating anything. Each must exist, be stamped for this channel and record this build's model
	// fingerprint - read-only checks, nothing written. The name guard and credentials were checked by
	// connection::open. Call it on the thread that owns `secondary`. False after logging.
	[[nodiscard]] bool attach_ensured(hb::shared::db::connection& secondary);

	// One non-blocking look at a schema (consistent reads only). For tests and the verify self-tests.
	// `assets_dir` is the assets root, as side_options.
	[[nodiscard]] readiness probe(hb::shared::db::connection& shared, hb::shared::db::schema_kind kind,
	                              const std::filesystem::path& assets_dir);

	[[nodiscard]] const schemata::Model& model_for(hb::shared::db::schema_kind kind);

#ifdef DEF_CLAUDE_TESTING
	// Every validate(Dialect::mysql) problem in the three models, prefixed "world: " etc.; empty is clean.
	[[nodiscard]] std::vector<std::string> mysql_model_problems();

	// The facade's transaction guard against a live server: a second connection is opened with `shared`'s
	// settings and killed through `shared`, and a guard whose begin then fails must refuse its statements
	// until it goes (never autocommit them), after which the connection serves again; a nested guard is
	// refused and leaves the outer one to commit. Reads the world stamp table only - writes nothing.
	// `shared` is open with world attached. Logs "self-test ok:" / "self-test FAIL:" lines.
	[[nodiscard]] bool self_test_failed_begin(hb::shared::db::connection& shared);
#endif

} // namespace hb::shared::schema
