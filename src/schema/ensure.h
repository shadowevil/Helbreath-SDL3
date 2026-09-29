#pragma once

#include "schema/schema.h"

#include <filesystem>
#include <string>
#include <string_view>

namespace hb::shared::schema
{

	// What one look at a schema found, with the text a log line needs.
	struct probe_result
	{
		readiness state = readiness::absent;
		// Why, fit for a log: both fingerprints on a mismatch, the first pending id, a probe that failed.
		std::string detail;
	};

	// Brings one schema this process OWNS in line with its model and data migrations, then attaches its
	// view (C2 sect. 1.3): create -> stamp check -> (DEV opt-in: verify + backup) -> migrate before_schema
	// -> ensure_schema -> stamp -> legacy baseline row -> migrate after_schema -> attach. False after logging.
	[[nodiscard]] bool ensure_owned(hb::shared::db::connection& shared, hb::shared::db::schema_kind kind,
	                                const std::filesystem::path& assets_root, destructive_policy policy);

	// Waits, bounded by the connection's ready_wait, for a schema ANOTHER process owns, then attaches its
	// view (C2 sect. 1.4). `owner` names that process for the log. False after logging.
	[[nodiscard]] bool wait_for(hb::shared::db::connection& shared, hb::shared::db::schema_kind kind,
	                            const std::filesystem::path& assets_root, std::string_view owner);

	// Attaches the view of a schema ANOTHER connection of this process already ensured (db_off_tick C1),
	// after a read-only check: it exists, is stamped for this channel, and records this build's model
	// fingerprint. Nothing is created, migrated or written. False after logging.
	[[nodiscard]] bool attach_checked(hb::shared::db::connection& secondary, hb::shared::db::schema_kind kind);

	// One consistent look at a schema. Never throws.
	[[nodiscard]] probe_result look_at(hb::shared::db::connection& shared, hb::shared::db::schema_kind kind,
	                                   const std::filesystem::path& assets_root);

} // namespace hb::shared::schema
