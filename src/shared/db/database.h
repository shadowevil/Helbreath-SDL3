#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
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
	// stored schema version runs in a transaction, then the version is stamped). A missing
	// migrations_dir is treated as "no migrations" (logged). Returns false after logging on
	// any failure - a server must not run on a half-migrated database.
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
	[[nodiscard]] bool apply_migrations(const std::filesystem::path& migrations_dir);
	[[nodiscard]] int get_schema_version();

	sqlite3* m_handle = nullptr;
	std::string m_name;
};

} // namespace hb::shared::db
