#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

struct sqlite3;

namespace hb::shared::db
{

// One value in a row or a bound parameter. Blobs are byte vectors.
using value = std::variant<std::nullptr_t, std::int64_t, double, std::string, std::vector<std::uint8_t>>;

// Field name -> value, used for inserts/updates and returned rows.
using fields = std::map<std::string, value>;
using row = std::map<std::string, value>;

// A simple AND-combined equality condition set: where{{"name", name}, {"realm", 1}}.
// (Richer comparisons arrive when a system needs them.)
using where = std::map<std::string, value>;

// The table every database carries recording which migrations have been applied to it. Created
// and written by the migration runner alone - call sites read it, never write it
// (claude_docs/versioning/database_versioning.md).
inline constexpr std::string_view migration_table = "schema_migrations";

// Recorded when a migration file declares no "-- release:" header line.
inline constexpr std::string_view unspecified_release = "unspecified";

// One row of the migration table: the record of a migration applied to this database.
struct applied_migration
{
	// NNNN filename prefix - the schema version this migration stamps into PRAGMA user_version.
	int version = 0;

	// The hand-assigned release the migration shipped in, from its "-- release:" header line
	// (claude_docs/versioning/release_versioning.md). unspecified_release when it declared none.
	std::string release_version;

	// Filename text after the NNNN_ prefix.
	std::string description;

	// FNV-1a 64 of the migration file's bytes, lowercase hex - detects a migration edited after
	// it was applied, which append-only authoring forbids.
	std::string checksum;

	// UTC "YYYY-MM-DD HH:MM:SS". Not a real time on a backfilled row.
	std::string applied_at;

	// What applied it, e.g. "0.1.1-alpha:DEV.40648+50811". NOT the migration's own release and NOT the
	// server's: the release half is the SQL component's release CURRENT AT APPLY TIME, so an early
	// migration re-applied to a fresh database records today's release beside its own older
	// "-- release:" line, and the two differing is correct rather than drift. The Build ID after the
	// colon is what actually identifies the binary that ran it (claude_docs/versioning/).
	std::string applied_by_build;

	// True when the row was reconstructed on open for a migration applied before this table
	// existed: its version and checksum are real, its timestamp and build are not.
	bool backfilled = false;
};

// A SQLite database with a structured access layer (design/decisions.md, server data
// architecture): call sites never write SQL - they use explicit insert / update /
// remove / select methods with field maps and conditions; statements are constructed
// internally with bound parameters. WAL mode, foreign keys on.
class database
{
public:
	database() = default;
	~database();

	database(const database&) = delete;
	database& operator=(const database&) = delete;

	// Opens (creating if missing) and applies any pending versioned .sql migrations from
	// migrations_dir (files named NNNN_<description>.sql; each whose version exceeds the
	// stored schema version runs in a transaction, then the version is stamped).
	//
	// migrations_dir also declares whether this caller is the database's migration authority,
	// and the two "nothing to apply" cases are deliberately not the same thing:
	//  - EMPTY path: an explicit opt-out - the caller only reads a database another process owns
	//    the migrations for (the login server reads world.db; the world server migrates it).
	//    Nothing is applied, nothing is warned about (debug-logged only).
	//  - NON-EMPTY path that is not a directory: a deployment fault - the caller meant to migrate
	//    and its migrations are missing. Nothing is applied and it is logged as a warning.
	// Both open successfully, which is what lets a database whose tables have not been authored
	// yet still open. Returns false after logging on any failure - a server must not run on a
	// half-migrated database.
	[[nodiscard]] bool open(const std::filesystem::path& path,
	                        const std::filesystem::path& migrations_dir);
	void close();

	[[nodiscard]] bool is_open() const
	{
		return m_handle != nullptr;
	}

	// Returns the new row id, or -1 on failure.
	std::int64_t insert(const std::string& table, const fields& values);

	// Returns affected row count, or -1 on failure.
	std::int64_t update(const std::string& table, const fields& values, const where& condition);
	std::int64_t remove(const std::string& table, const where& condition);

	// Empty columns list selects *. Returns rows (empty on none or failure - check
	// the log for the difference; reads are not failure-branched at call sites).
	[[nodiscard]] std::vector<row> select(const std::string& table,
	                                      const std::vector<std::string>& columns,
	                                      const where& condition, int limit = 0);

	[[nodiscard]] std::int64_t count(const std::string& table, const where& condition);

	// Every migration applied to this database, oldest first - the answer to "what is in here
	// and which release did it come from". Empty before open().
	[[nodiscard]] std::vector<applied_migration> migration_history();

	// RAII transaction: commit() or destruction rolls back.
	class transaction
	{
	public:
		explicit transaction(database& owner);
		~transaction();

		transaction(const transaction&) = delete;
		transaction& operator=(const transaction&) = delete;

		[[nodiscard]] bool commit();

	private:
		database& m_owner;
		bool m_done = false;
	};

private:
	[[nodiscard]] bool exec_raw(const char* sql);
	[[nodiscard]] bool ensure_migration_table();
	[[nodiscard]] bool apply_migrations(const std::filesystem::path& migrations_dir);
	[[nodiscard]] int get_schema_version();

	sqlite3* m_handle = nullptr;
	std::string m_name;
};

} // namespace hb::shared::db
