#pragma once

#include "shared/db/schemas.h"

#include <schemata/schema/migrate.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::schema
{

	// The header line a data migration declares its release with, e.g. "-- release: 0.1.2-alpha"
	// (.claude/docs/versioning/database_versioning.md).
	inline constexpr std::string_view release_marker = "-- release:";

	// Recorded as the migration's note when it declares no release line (a warning, never a refusal).
	inline constexpr std::string_view unspecified_release = "unspecified";

	// Makes a data migration a BASELINE: the file states its schema's whole content, so older ones are superseded (R21).
	// Must read exactly this, in the leading comment block.
	inline constexpr std::string_view baseline_marker = "-- baseline";

	// Makes a data migration run BEFORE the schema pass, to carry rows into the new shape (C2 Q6); a file without it runs
	// after.
	inline constexpr std::string_view phase_marker = "-- phase:";
	inline constexpr std::string_view before_schema_phase = "before_schema";

	// What a migration's leading comment block declares.
	struct migration_header
	{
		std::string release_version{unspecified_release};
		bool baseline = false;
		bool before_schema = false;
		// A phase line naming anything but before_schema - refused, never guessed.
		std::string bad_phase;
	};

	// One migration file found on disk.
	struct migration_file
	{
		std::string id;          // the file stem, e.g. "0004_seed_world_content" - schemata's id
		std::string description; // the text after the NNNN_ prefix
		std::filesystem::path path;
		migration_header header;
	};

	// <assets_root>/db/<database_key>/data - where a kind's data migrations live. The .sql files one level up
	// are the retired legacy chain: history, never replayed, never edited.
	[[nodiscard]] std::filesystem::path migrations_dir(const std::filesystem::path& assets_root,
	                                                   hb::shared::db::schema_kind kind);

	// The legacy schema version each model reproduces (118 / 13 / 8): FROZEN, written once as the synthetic
	// schema_migrations row.
	[[nodiscard]] int legacy_schema_baseline(hb::shared::db::schema_kind kind);

	// FNV-1a 64 as 16 lowercase hex digits. A data migration's content_hash (its file's bytes), and the
	// synthetic baseline row's checksum (the model fingerprint).
	[[nodiscard]] std::string content_checksum(std::string_view data);

	// Every NNNN_<description>.sql in the kind's data directory from the newest baseline on, as schemata migrations
	// (nothing is split here). False after logging on a malformed directory; a missing one is a warning and empty.
	[[nodiscard]] bool collect_data_migrations(const std::filesystem::path& assets_root,
	                                           hb::shared::db::schema_kind kind, const std::string& schema_name,
	                                           std::vector<schemata::Migration>& out);

} // namespace hb::shared::schema
