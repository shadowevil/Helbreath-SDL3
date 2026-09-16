#include "shared/db/database.h"

#include "shared/db/cell_readers.h"
#include "shared/util/log.h"
#include "shared/util/version.h"

#include <sqlite/sqlite3.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <format>
#include <iterator>
#include <unordered_map>
#include <vector>

namespace hb::shared::db
{
namespace
{

// How long a connection retries against SQLITE_BUSY before giving up, set on every connection
// right after open so two processes (or two connections in one process) opening the same file at
// once wait each other out instead of one failing immediately with "database is locked". 5 seconds
// comfortably covers a WAL checkpoint or another connection's migration run without masking a truly
// stuck lock.
constexpr int busy_timeout_ms = 5000;

// Binds a value to a prepared statement parameter (1-based index).
bool bind_value(sqlite3_stmt* statement, int index, const value& bound)
{
	int status = SQLITE_OK;
	if (std::holds_alternative<std::nullptr_t>(bound))
	{
		status = sqlite3_bind_null(statement, index);
	}
	else if (std::holds_alternative<std::int64_t>(bound))
	{
		status = sqlite3_bind_int64(statement, index, std::get<std::int64_t>(bound));
	}
	else if (std::holds_alternative<double>(bound))
	{
		status = sqlite3_bind_double(statement, index, std::get<double>(bound));
	}
	else if (std::holds_alternative<std::string>(bound))
	{
		const std::string& text = std::get<std::string>(bound);
		status = sqlite3_bind_text(statement, index, text.c_str(), static_cast<int>(text.size()),
		                           SQLITE_TRANSIENT);
	}
	else
	{
		const std::vector<std::uint8_t>& blob = std::get<std::vector<std::uint8_t>>(bound);
		status = sqlite3_bind_blob(statement, index, blob.data(), static_cast<int>(blob.size()),
		                           SQLITE_TRANSIENT);
	}
	return status == SQLITE_OK;
}

value read_column(sqlite3_stmt* statement, int column)
{
	switch (sqlite3_column_type(statement, column))
	{
	case SQLITE_INTEGER:
		return sqlite3_column_int64(statement, column);
	case SQLITE_FLOAT:
		return sqlite3_column_double(statement, column);
	case SQLITE_TEXT:
	{
		// Sized rather than NUL-terminated, matching the blob case below: a TEXT value is a byte range
		// that may legally contain an embedded NUL, and the C-string constructor would silently truncate
		// there. sqlite3_column_text MUST be called before sqlite3_column_bytes - the length is only
		// correct for the type the last accessor converted to.
		const auto* text = sqlite3_column_text(statement, column);
		const int size = sqlite3_column_bytes(statement, column);
		return std::string(reinterpret_cast<const char*>(text), static_cast<std::size_t>(size));
	}
	case SQLITE_BLOB:
	{
		const auto* data = static_cast<const std::uint8_t*>(sqlite3_column_blob(statement, column));
		const int size = sqlite3_column_bytes(statement, column);
		return std::vector<std::uint8_t>(data, data + size);
	}
	default:
		return nullptr;
	}
}

// Binds every field of a map in iteration order, advancing the shared 1-based
// index across calls (update binds its SET fields, then its WHERE fields).
bool bind_fields(sqlite3_stmt* statement, const fields& values, int& index,
                 const std::string& database_name, const std::string& table)
{
	for (const auto& [name, bound] : values)
	{
		if (!bind_value(statement, index++, bound))
		{
			log::error("{}: bind failed for {}.{}", database_name, table, name);
			return false;
		}
	}
	return true;
}

// The column name of one entry, whether it came from a field map (a pair) or a bare column list.
const std::string& name_of(const std::pair<const std::string, value>& entry)
{
	return entry.first;
}

const std::string& name_of(const std::string& name)
{
	return name;
}

// Joins entry names with `separator`, giving each the same `suffix`. Every SQL fragment this layer
// builds is one of three shapes made here, so the joining lives in one place rather than in three
// near-identical loops:
//
//   join_names(values,    ", ",    "")       ->  "name1, name2"              a column list
//   join_names(values,    ", ",    " = ?")   ->  "name1 = ?, name2 = ?"      an UPDATE's SET
//   join_names(condition, " AND ", " = ?")   ->  "name1 = ? AND name2 = ?"   a WHERE
//
// Names come from code and are NEVER user input; every value goes through a bound parameter instead
// (bind_fields), which is what keeps a caller-supplied field map from becoming an injection surface.
template <class container>
std::string join_names(const container& entries, const char* separator, const char* suffix)
{
	std::string text;
	for (const auto& entry : entries)
	{
		if (!text.empty())
		{
			text += separator;
		}
		text += name_of(entry);
		text += suffix;
	}
	return text;
}

class prepared
{
public:
	prepared(sqlite3* handle, const std::string& sql, const std::string& context)
	{
		if (sqlite3_prepare_v2(handle, sql.c_str(), -1, &m_statement, nullptr) != SQLITE_OK)
		{
			log::error("{}: prepare failed: {}", context, sqlite3_errmsg(handle));
		}
	}

	~prepared()
	{
		sqlite3_finalize(m_statement);
	}

	prepared(const prepared&) = delete;
	prepared& operator=(const prepared&) = delete;

	[[nodiscard]] sqlite3_stmt* get() const
	{
		return m_statement;
	}

private:
	sqlite3_stmt* m_statement = nullptr;
};

// One discovered migration file: version parsed from its NNNN_ filename prefix, release and
// checksum taken from its contents once read.
struct migration_file
{
	int version = 0;
	std::filesystem::path path;
	std::string description;
	std::string release_version;
	std::string checksum;
	std::string sql;
};

// The header line a migration declares its release with, e.g. "-- release: 0.0.1-alpha"
// (claude_docs/versioning/database_versioning.md).
constexpr std::string_view release_marker = "-- release:";

// Strips leading and trailing spaces, tabs and carriage returns.
std::string_view trim(std::string_view text)
{
	constexpr std::string_view blanks = " \t\r";
	const std::size_t first = text.find_first_not_of(blanks);
	if (first == std::string_view::npos)
	{
		return {};
	}
	return text.substr(first, text.find_last_not_of(blanks) - first + 1);
}

// FNV-1a 64, rendered as 16 lowercase hex digits. Not a security hash - it exists to notice a
// migration file whose bytes changed after it was applied.
std::string content_checksum(std::string_view data)
{
	constexpr std::uint64_t offset_basis = 14695981039346656037ULL;
	constexpr std::uint64_t prime = 1099511628211ULL;

	std::uint64_t hash = offset_basis;
	for (const char c : data)
	{
		hash ^= static_cast<std::uint64_t>(static_cast<std::uint8_t>(c));
		hash *= prime;
	}
	return std::format("{:016x}", hash);
}

// Reads the "-- release:" declaration out of a migration's leading comment block. Returns
// unspecified_release when the block ends without one - a missing declaration is a warning,
// never a reason to refuse an otherwise valid migration.
std::string parse_release_declaration(std::string_view sql)
{
	std::size_t start = 0;
	while (start < sql.size())
	{
		std::size_t end = sql.find('\n', start);
		if (end == std::string_view::npos)
		{
			end = sql.size();
		}
		const std::string_view line = trim(sql.substr(start, end - start));
		if (line.starts_with(release_marker))
		{
			const std::string_view declared = trim(line.substr(release_marker.size()));
			if (!declared.empty())
			{
				return std::string(declared);
			}
		}
		else if (!line.empty() && !line.starts_with("--"))
		{
			break; // past the header block - the statements have started
		}
		start = end + 1;
	}
	return std::string(unspecified_release);
}

// UTC, second resolution: "2026-09-03 13:07:42".
std::string utc_now()
{
	const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
	return std::format("{:%Y-%m-%d %H:%M:%S}", now);
}

// The schema_migrations row for a migration. backfilled marks a row reconstructed on open for a
// migration that ran before the table existed: its timestamp and build are this open, not the
// original application, and the flag says so rather than letting the row read as fact.
fields migration_row(const migration_file& step, bool backfilled)
{
	return fields{
		{"version", static_cast<std::int64_t>(step.version)},
		{"release_version", step.release_version},
		{"description", step.description},
		{"checksum", step.checksum},
		{"applied_at", utc_now()},
		{"applied_by_build", std::string(hb::shared::version_string(hb::shared::component::sql))},
		{"backfilled", static_cast<std::int64_t>(backfilled ? 1 : 0)},
	};
}

// Parses the leading decimal version from a stem like "0003_character_position".
// Returns false when there is no leading digit (the file is skipped, not fatal).
bool parse_migration_stem(const std::string& stem, migration_file& out)
{
	std::size_t i = 0;
	long long version = 0;
	while (i < stem.size() && std::isdigit(static_cast<unsigned char>(stem[i])) != 0)
	{
		version = version * 10 + (stem[i] - '0');
		++i;
	}
	if (i == 0)
	{
		return false;
	}
	out.version = static_cast<int>(version);
	out.description = (i < stem.size() && stem[i] == '_') ? stem.substr(i + 1) : stem.substr(i);
	return true;
}

bool read_text_file(const std::filesystem::path& path, std::string& out)
{
	std::ifstream file(path, std::ios::binary);
	if (!file.is_open())
	{
		return false;
	}
	out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
	return !file.bad();
}

bool reconcile_history(database& db, const std::string& database_name,
                       const std::vector<migration_file>& steps, int current)
{
	const std::string table(migration_table);
	const std::vector<row> recorded = db.select(table, {"version", "description", "checksum"}, {});

	// The highest migration THIS BUILD carries. `steps` is sorted by version, so it is the last one.
	const int highest_file = steps.empty() ? 0 : steps.back().version;

	// AN OLD BINARY AGAINST A NEWER DATABASE, which is the ordering hazard 0078 reasoned about at
	// length and which nothing used to report. The schema version is past every migration file present,
	// so this build cannot know what shaped the database and has nothing to apply - a later binary
	// migrated it and this one is behind. Checked BEFORE the backfill below, because a database can be
	// both ahead of these files and without a history table.
	//
	// A WARNING AND NOT A REFUSAL, deliberately: a developer on an older branch must still be able to
	// boot against a database a newer branch migrated, and refusing to start would not un-migrate it.
	// What they should expect is code reading columns the newer migrations may have moved.
	if (current > highest_file)
	{
		log::warning("{}: schema version {} is AHEAD of the highest migration file ({}) - this build's "
		             "migrations are older than the database, so nothing will be applied and any column a "
		             "later migration added, renamed or dropped is unknown here",
		             database_name, current, highest_file);
	}

	// A database migrated before this table existed has a schema version but no history. Its
	// rows are reconstructed from the files it must already have run; backfilled = 1 marks them,
	// because only the version and checksum are recoverable - the original time is not.
	if (recorded.empty() && current > 0)
	{
		database::transaction guard(db);
		for (const migration_file& step : steps)
		{
			if (step.version > current)
			{
				break; // sorted by version
			}
			if (db.insert(table, migration_row(step, true)) < 0)
			{
				log::error("{}: cannot backfill migration {} ({})", database_name, step.version,
				           step.description);
				return false;
			}
		}
		if (!guard.commit())
		{
			log::error("{}: cannot backfill migration history", database_name);
			return false;
		}
		log::info("{}: backfilled migration history through schema {}", database_name, current);
		return true;
	}

	// Everything already applied should still hash to what is on disk. Migrations are
	// append-only, so a mismatch means one was edited after it ran and the database no longer
	// matches its own history - loud, but not fatal: the data is what it is.
	std::unordered_map<int, std::string> by_version;
	for (const row& entry : recorded)
	{
		by_version.emplace(static_cast<int>(cell_int(entry, "version")), cell_text(entry, "checksum"));
	}
	for (const migration_file& step : steps)
	{
		if (step.version > current)
		{
			break;
		}
		const auto found = by_version.find(step.version);
		if (found == by_version.end())
		{
			log::warning("{}: migration {} ({}) is applied but has no history row", database_name,
			             step.version, step.description);
		}
		else if (found->second != step.checksum)
		{
			log::warning("{}: migration {} ({}) changed since it was applied ({} -> {})", database_name,
			             step.version, step.description, found->second, step.checksum);
		}
	}

	// THE OTHER HALF OF THE APPEND-ONLY CHECK, AND THE MORE DESTRUCTIVE HALF. The loop above walks the
	// FILES and looks each one up in the history, so it can only ever notice a file whose bytes changed:
	// a file that is GONE never enters `steps` at all and was compared against nothing. Deleting an
	// applied migration is the worse of the two violations - an edit leaves the data the old file
	// produced and a new migration can correct it, while a deletion means no fresh database can ever
	// reach the shape this one is in - and it was the half with no detector.
	//
	// Only versions AT OR BELOW the highest file present are reported. Everything above that is the
	// "database is ahead of this build" case, already named once above; listing it again per version
	// would bury the one line that explains it under one line per migration.
	for (const row& entry : recorded)
	{
		const int version = static_cast<int>(cell_int(entry, "version"));
		if (version > highest_file ||
		    std::ranges::binary_search(steps, version, {}, &migration_file::version))
		{
			continue;
		}
		log::warning("{}: migration {} ({}) is recorded as applied but its file is missing - a deleted "
		             "migration is an append-only violation the checksum check cannot see, and a fresh "
		             "database can no longer be brought to this one's shape",
		             database_name, version, cell_text(entry, "description"));
	}
	return true;
}

} // namespace

database::~database()
{
	close();
}

bool database::exec_raw(const char* sql)
{
	char* error_text = nullptr;
	if (sqlite3_exec(m_handle, sql, nullptr, nullptr, &error_text) != SQLITE_OK)
	{
		log::error("{}: exec failed: {}", m_name, (error_text != nullptr) ? error_text : "?");
		sqlite3_free(error_text);
		return false;
	}
	return true;
}

bool database::ensure_migration_table()
{
	// Created by the runner rather than by a migration of its own: it has to exist before the
	// first migration can be recorded, in every database, at whatever version it is already at
	// (claude_docs/versioning/database_versioning.md).
	return exec_raw(std::format("CREATE TABLE IF NOT EXISTS {} ("
	                            "version INTEGER PRIMARY KEY, "
	                            "release_version TEXT NOT NULL, "
	                            "description TEXT NOT NULL, "
	                            "checksum TEXT NOT NULL, "
	                            "applied_at TEXT NOT NULL, "
	                            "applied_by_build TEXT NOT NULL, "
	                            "backfilled INTEGER NOT NULL DEFAULT 0)",
	                            migration_table)
	                    .c_str());
}

int database::get_schema_version()
{
	prepared statement(m_handle, "PRAGMA user_version", m_name);
	if (statement.get() != nullptr && sqlite3_step(statement.get()) == SQLITE_ROW)
	{
		return sqlite3_column_int(statement.get(), 0);
	}
	return 0;
}

bool database::open(const std::filesystem::path& path, const std::filesystem::path& migrations_dir)
{
	close();
	m_name = path.filename().string();

	if (path.has_parent_path())
	{
		std::error_code ignored;
		std::filesystem::create_directories(path.parent_path(), ignored);
	}

	if (sqlite3_open(path.string().c_str(), &m_handle) != SQLITE_OK)
	{
		log::error("{}: open failed: {}", m_name,
		           (m_handle != nullptr) ? sqlite3_errmsg(m_handle) : "out of memory");
		close();
		return false;
	}

	if (sqlite3_busy_timeout(m_handle, busy_timeout_ms) != SQLITE_OK)
	{
		log::error("{}: sqlite3_busy_timeout failed: {}", m_name, sqlite3_errmsg(m_handle));
		close();
		return false;
	}

	if (!exec_raw("PRAGMA journal_mode = WAL") || !exec_raw("PRAGMA foreign_keys = ON"))
	{
		close();
		return false;
	}

	if (!ensure_migration_table() || !apply_migrations(migrations_dir))
	{
		close();
		return false;
	}

	log::info("{}: open (schema {}, {} migrations recorded)", m_name, get_schema_version(),
	          count(std::string(migration_table), {}));
	return true;
}

bool database::apply_migrations(const std::filesystem::path& migrations_dir)
{
	if (migrations_dir.empty())
	{
		// An EMPTY path is the deliberate opt-out: this caller reads the database but is not its
		// migration authority, so it must not migrate it (the login server reads world.db for the
		// char-select cache while the world server owns world.db's migrations - a second migrator
		// races the owner at startup). Nothing is misconfigured, so this must never warn.
		log::debug("{}: no migrations directory given - this process is not its migration authority",
		           m_name);
		return true;
	}

	std::error_code ec;
	if (!std::filesystem::is_directory(migrations_dir, ec))
	{
		// A NAMED directory that does not resolve is a deployment fault: the caller means to
		// migrate and cannot. Legitimate only for a database whose tables have not been authored
		// yet; a server that needs tables will fail later, loudly.
		log::warning("{}: migrations directory not found: {} (no migrations applied)", m_name,
		             migrations_dir.string());
		return true;
	}

	std::vector<migration_file> steps;
	for (const auto& entry : std::filesystem::directory_iterator(migrations_dir))
	{
		if (!entry.is_regular_file())
		{
			continue;
		}
		std::string extension = entry.path().extension().string();
		std::ranges::transform(extension, extension.begin(),
		                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (extension != ".sql")
		{
			continue;
		}

		migration_file step;
		if (!parse_migration_stem(entry.path().stem().string(), step))
		{
			log::warning("{}: skipping migration without version prefix: {}", m_name,
			             entry.path().filename().string());
			continue;
		}
		step.path = entry.path();
		steps.push_back(std::move(step));
	}

	std::ranges::sort(steps, {}, &migration_file::version);
	for (std::size_t i = 1; i < steps.size(); ++i)
	{
		if (steps[i].version == steps[i - 1].version)
		{
			log::error("{}: duplicate migration version {} ({} and {})", m_name, steps[i].version,
			           steps[i - 1].path.filename().string(), steps[i].path.filename().string());
			return false;
		}
	}

	// Every file is read up front: the pending ones need their statements, and the ones already
	// applied need their release and checksum so history can be backfilled and drift noticed.
	for (migration_file& step : steps)
	{
		if (!read_text_file(step.path, step.sql))
		{
			log::error("{}: cannot read migration {}", m_name, step.path.filename().string());
			return false;
		}
		step.release_version = parse_release_declaration(step.sql);
		step.checksum = content_checksum(step.sql);
		if (step.release_version == unspecified_release)
		{
			log::warning("{}: migration {} ({}) declares no \"{}\" header - recorded as {}", m_name,
			             step.version, step.description, release_marker, unspecified_release);
		}
	}

	const int current = get_schema_version();
	if (!reconcile_history(*this, m_name, steps, current))
	{
		return false;
	}

	const std::string table(migration_table);
	for (const migration_file& step : steps)
	{
		if (step.version <= current)
		{
			continue;
		}

		// The history row lands inside the migration's own transaction: a database can never
		// end up migrated but unrecorded, or recorded but not migrated.
		transaction guard(*this);
		if (!exec_raw(step.sql.c_str()) ||
		    !exec_raw(std::format("PRAGMA user_version = {}", step.version).c_str()) ||
		    insert(table, migration_row(step, false)) < 0 || !guard.commit())
		{
			log::error("{}: migration {} ({}) failed - refusing to run", m_name, step.version,
			           step.description);
			return false;
		}
		log::info("{}: migrated to schema {} ({}, release {})", m_name, step.version, step.description,
		          step.release_version);
	}
	return true;
}

std::vector<applied_migration> database::migration_history()
{
	std::vector<applied_migration> history;
	if (!is_open())
	{
		return history;
	}

	for (const row& entry : select(std::string(migration_table), {}, {}))
	{
		applied_migration record;
		record.version = static_cast<int>(cell_int(entry, "version"));
		record.release_version = cell_text(entry, "release_version");
		record.description = cell_text(entry, "description");
		record.checksum = cell_text(entry, "checksum");
		record.applied_at = cell_text(entry, "applied_at");
		record.applied_by_build = cell_text(entry, "applied_by_build");
		record.backfilled = cell_int(entry, "backfilled") != 0;
		history.push_back(std::move(record));
	}

	std::ranges::sort(history, {}, &applied_migration::version);
	return history;
}

void database::close()
{
	if (m_handle != nullptr)
	{
		sqlite3_close(m_handle);
		m_handle = nullptr;
	}
}

std::int64_t database::insert(const std::string& table, const fields& values)
{
	const std::string names = join_names(values, ", ", "");
	std::string marks;
	for (std::size_t i = 0; i < values.size(); ++i)
	{
		if (i != 0)
		{
			marks += ", ";
		}
		marks += "?";
	}
	const std::string sql = std::format("INSERT INTO {} ({}) VALUES ({})", table, names, marks);

	prepared statement(m_handle, sql, m_name);
	if (statement.get() == nullptr)
	{
		return -1;
	}
	int index = 1;
	if (!bind_fields(statement.get(), values, index, m_name, table))
	{
		return -1;
	}
	if (sqlite3_step(statement.get()) != SQLITE_DONE)
	{
		log::error("{}: insert into {} failed: {}", m_name, table, sqlite3_errmsg(m_handle));
		return -1;
	}
	return sqlite3_last_insert_rowid(m_handle);
}

std::int64_t database::update(const std::string& table, const fields& values, const where& condition)
{
	std::string sql = std::format("UPDATE {} SET {}", table, join_names(values, ", ", " = ?"));
	if (!condition.empty())
	{
		sql += std::format(" WHERE {}", join_names(condition, " AND ", " = ?"));
	}

	prepared statement(m_handle, sql, m_name);
	if (statement.get() == nullptr)
	{
		return -1;
	}
	int index = 1;
	if (!bind_fields(statement.get(), values, index, m_name, table) ||
	    !bind_fields(statement.get(), condition, index, m_name, table))
	{
		return -1;
	}
	if (sqlite3_step(statement.get()) != SQLITE_DONE)
	{
		log::error("{}: update {} failed: {}", m_name, table, sqlite3_errmsg(m_handle));
		return -1;
	}
	return sqlite3_changes64(m_handle);
}

std::int64_t database::remove(const std::string& table, const where& condition)
{
	std::string sql = std::format("DELETE FROM {}", table);
	if (!condition.empty())
	{
		sql += std::format(" WHERE {}", join_names(condition, " AND ", " = ?"));
	}

	prepared statement(m_handle, sql, m_name);
	if (statement.get() == nullptr)
	{
		return -1;
	}
	int index = 1;
	if (!bind_fields(statement.get(), condition, index, m_name, table))
	{
		return -1;
	}
	if (sqlite3_step(statement.get()) != SQLITE_DONE)
	{
		log::error("{}: delete from {} failed: {}", m_name, table, sqlite3_errmsg(m_handle));
		return -1;
	}
	return sqlite3_changes64(m_handle);
}

std::vector<row> database::select(const std::string& table, const std::vector<std::string>& columns,
                                  const where& condition, int limit)
{
	const std::string column_list = columns.empty() ? "*" : join_names(columns, ", ", "");

	std::string sql = std::format("SELECT {} FROM {}", column_list, table);
	if (!condition.empty())
	{
		sql += std::format(" WHERE {}", join_names(condition, " AND ", " = ?"));
	}
	if (limit > 0)
	{
		sql += std::format(" LIMIT {}", limit);
	}

	std::vector<row> results;
	prepared statement(m_handle, sql, m_name);
	if (statement.get() == nullptr)
	{
		return results;
	}
	int index = 1;
	if (!bind_fields(statement.get(), condition, index, m_name, table))
	{
		return results;
	}

	while (sqlite3_step(statement.get()) == SQLITE_ROW)
	{
		row current;
		const int count = sqlite3_column_count(statement.get());
		for (int column = 0; column < count; ++column)
		{
			current[sqlite3_column_name(statement.get(), column)] = read_column(statement.get(), column);
		}
		results.push_back(std::move(current));
	}
	return results;
}

std::int64_t database::count(const std::string& table, const where& condition)
{
	std::string sql = std::format("SELECT COUNT(*) FROM {}", table);
	if (!condition.empty())
	{
		sql += std::format(" WHERE {}", join_names(condition, " AND ", " = ?"));
	}
	prepared statement(m_handle, sql, m_name);
	if (statement.get() == nullptr)
	{
		return -1;
	}
	int index = 1;
	if (!bind_fields(statement.get(), condition, index, m_name, table))
	{
		return -1;
	}
	if (sqlite3_step(statement.get()) != SQLITE_ROW)
	{
		return -1;
	}
	return sqlite3_column_int64(statement.get(), 0);
}

database::transaction::transaction(database& owner)
	: m_owner(owner)
{
	if (!m_owner.exec_raw("BEGIN"))
	{
		m_done = true; // nothing to roll back
	}
}

database::transaction::~transaction()
{
	if (!m_done)
	{
		// exec_raw already logs why ROLLBACK failed, if it does. A destructor cannot throw and
		// there is no caller left to hand a bool to, so that is where it ends: the connection's
		// transaction state is whatever sqlite3 left it in, and the next statement run on this
		// connection is the only place that will surface it - it will keep failing (including the
		// next BEGIN) until the connection is closed and reopened.
		static_cast<void>(m_owner.exec_raw("ROLLBACK"));
	}
}

bool database::transaction::commit()
{
	if (m_done)
	{
		return false;
	}
	// m_done flips to true only when COMMIT itself succeeds, not before running it. COMMIT can
	// fail - SQLITE_BUSY under a lock, a deferred constraint, a full disk - and when it does the
	// transaction is still open on the connection. Setting m_done first would tell the destructor
	// there was nothing to roll back, so it would skip ROLLBACK and hand the connection back with
	// an open transaction still on it, breaking every statement (starting with the next BEGIN)
	// that runs on that connection afterward. Ordering it this way keeps the destructor able to
	// clean up a failed commit exactly like it cleans up any other failure.
	const bool committed = m_owner.exec_raw("COMMIT");
	if (committed)
	{
		m_done = true;
	}
	return committed;
}

} // namespace hb::shared::db
