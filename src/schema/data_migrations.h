#pragma once

#include "shared/db/schemas.h"

#include <schemata/schema/migrate.h>
#include <schemata/schema/migration_files.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::schema
{

	// <assets_root>/<db_subdir>/<database_key>/<data_subdir>: where a kind's data migrations live.
	inline constexpr std::string_view db_subdir = "db";
	inline constexpr std::string_view data_subdir = "data";

	// The header directive a data migration declares its release with, "-- release: 0.1.2-alpha"; schemata records it as
	// the migration's note (.claude/docs/versioning/database_versioning.md).
	inline constexpr std::string_view release_directive = "release";

	// Recorded as the migration's note when it declares no release line (a warning, never a refusal).
	inline constexpr std::string_view unspecified_release = "unspecified";

	// <assets_root>/db/<database_key>/data - where a kind's data migrations live. The .sql files one level up
	// are the retired legacy chain: history, never replayed, never edited.
	[[nodiscard]] std::filesystem::path migrations_dir(const std::filesystem::path& assets_root,
	                                                   hb::shared::db::schema_kind kind);

	// The kind's data directory as schemata's list_migration_directory reads it (FNV-1a 64, the hash every history row
	// holds): the files from the newest baseline on, and the ids of the superseded files still on disk (HB-0143).
	// False after logging on a malformed directory; a missing one is a warning and empty.
	[[nodiscard]] bool collect_data_migrations(const std::filesystem::path& assets_root,
	                                           hb::shared::db::schema_kind kind, const std::string& schema_name,
	                                           schemata::DirectoryListing& out);

} // namespace hb::shared::schema
