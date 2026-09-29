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

	// The header line that makes a data migration a BASELINE: a file stating the whole of its schema's
	// content, so every OLDER data migration is superseded by it and never handed to schemata again (R21:
	// a list may leave out what is recorded). The line must read exactly this, in the leading comment block.
	inline constexpr std::string_view baseline_marker = "-- baseline";

	// The header line that makes a data migration run BEFORE the schema pass, to carry existing rows into
	// the shape the model is about to take (C2 Q6). The only value it takes is before_schema; a file without
	// it runs after the schema pass (seeds, backfills).
	inline constexpr std::string_view phase_marker = "-- phase:";
	inline constexpr std::string_view before_schema_phase = "before_schema";

	// <assets_root>/db/<database_key>/data - where a kind's data migrations live. The .sql files one level up
	// are the retired SQLite chain: history, never replayed, never edited.
	[[nodiscard]] std::filesystem::path migrations_dir(const std::filesystem::path& assets_root,
	                                                   hb::shared::db::schema_kind kind);

	// The legacy schema version each model reproduces - the point the SQLite .sql chain was retired
	// (118 / 13 / 8). FROZEN: written once into schema_migrations on a schema with no history, so
	// database::migration_history() answers the same number everywhere.
	[[nodiscard]] int legacy_schema_baseline(hb::shared::db::schema_kind kind);

	// FNV-1a 64 as 16 lowercase hex digits. A data migration's content_hash (its file's bytes), and the
	// synthetic baseline row's checksum (the model fingerprint).
	[[nodiscard]] std::string content_checksum(std::string_view data);

	// Every NNNN_<description>.sql in the kind's data directory, NEWEST BASELINE ONWARD, as the migrations
	// schemata takes: id = stem, note = the release line, phase from the header, content_hash = the file's
	// bytes, and load_statements to read and split the file only if it has to run. Nothing is split here.
	// A missing directory is a warning and an empty list. False after logging on a malformed directory
	// (unreadable file, shared NNNN prefix, an unknown phase line).
	[[nodiscard]] bool collect_data_migrations(const std::filesystem::path& assets_root,
	                                           hb::shared::db::schema_kind kind, const std::string& schema_name,
	                                           std::vector<schemata::Migration>& out);

} // namespace hb::shared::schema
