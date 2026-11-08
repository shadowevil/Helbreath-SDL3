#pragma once

#include "schema/schema.h"
#include "schema/models/models.h"

#include <chrono>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::schema
{

	// Every schema's default collation (P4 brief): binary, as each model's table default.
	inline constexpr std::string_view schema_collation = models::mysql_binary_collation;

	// How long a migrate() waits for another process already migrating the same schema.
	inline constexpr int migrate_lock_timeout_seconds = 30;

	// The destructive opt-in's copy: <name>__pd_<UTC stamp>, lowercase for lower_case_table_names = 1.
	inline constexpr std::string_view backup_infix = "__pd_";

	// How often a waiting server looks again, and how often it says it is still waiting.
	inline constexpr std::chrono::seconds poll_interval{1};
	inline constexpr std::chrono::seconds progress_interval{10};

	// What one look at a schema found, with the text a log line needs.
	struct probe_result
	{
		readiness state = readiness::absent;
		// Why, fit for a log: both fingerprints on a mismatch, the first pending id, a probe that failed.
		std::string detail;
	};

	// Brings one schema this process OWNS in line with its model and data migrations (C2 sect. 1.3): stamp check,
	// one migrate_and_ensure: before_schema, the schema, after_columns, stamp, after_schema, attach. False after logging.
	[[nodiscard]] bool ensure_owned(hb::shared::db::connection& shared, hb::shared::db::schema_kind kind,
	                                const std::filesystem::path& assets_root, destructive_policy policy,
	                                bool reorder_columns,
	                                const std::vector<std::string>& accept_changed_migrations);

	// Waits, bounded by the connection's ready_wait, for a schema ANOTHER process owns, then attaches its
	// view (C2 sect. 1.4). `owner` names that process for the log. False after logging.
	[[nodiscard]] bool wait_for(hb::shared::db::connection& shared, hb::shared::db::schema_kind kind,
	                            const std::filesystem::path& assets_root, std::string_view owner);

	// Attaches the view of a schema ANOTHER connection of this process already ensured (db_off_tick C1), after a
	// read-only check of its stamp and fingerprint. Nothing is written. False after logging.
	[[nodiscard]] bool attach_checked(hb::shared::db::connection& secondary, hb::shared::db::schema_kind kind);

	// One consistent look at a schema. Never throws.
	[[nodiscard]] probe_result look_at(hb::shared::db::connection& shared, hb::shared::db::schema_kind kind,
	                                   const std::filesystem::path& assets_root);

} // namespace hb::shared::schema
