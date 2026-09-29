#include "shared/db/database.h"

#include "shared/db/cell_readers.h"
#include "shared/db/models/models.h"
#include "shared/util/log.h"
#include "shared/util/version.h"

#include <schemata/core/error.h>
#include <schemata/driver/driver.h>
#include <schemata/schema/manage.h>
#include <schemata/schema/migrate.h>
#include <schemata/sqlite.h>

// FOR sqlite3_complete AND NOTHING ELSE. The raw handle is gone - schemata owns the connection -
// but splitting a migration file into statements needs SQLite's own lexer, and this is it. See
// split_statements.
#include <sqlite/sqlite3.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <format>
#include <fstream>
#include <map>
#include <span>
#include <unordered_set>
#include <utility>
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
		constexpr std::chrono::milliseconds busy_timeout{5000};

		// The character a SQL statement ends on. Only used to decide WHEN to ask SQLite whether what we
		// have is a whole statement - never to decide that it is.
		constexpr char statement_terminator = ';';

		// The header line a migration declares its release with, e.g. "-- release: 0.0.1-alpha"
		// (.claude/docs/versioning/database_versioning.md).
		constexpr std::string_view release_marker = "-- release:";

		// The NNNN prefix every migration filename carries.
		constexpr std::size_t version_prefix_digits = 4;

		// The schema_migrations rows whose applied_at is still the old "YYYY-MM-DD HH:MM:SS" text. Only a
		// value that reads as a date matches, so the conversion that uses this is idempotent.
		constexpr std::string_view text_timestamp_rows =
			"typeof(applied_at) = 'text' "
			"AND applied_at GLOB '[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9] [0-9][0-9]:[0-9][0-9]:[0-9][0-9]*' "
			"AND unixepoch(applied_at) IS NOT NULL";

		// Binds one value at a ZERO-BASED parameter index. Schemata normalises SQLite's one-based
		// parameters away at the driver boundary - this is not the raw API's numbering, and using the raw
		// one silently shifts every parameter by one.
		void bind_one(schemata::driver::Statement& statement, int index, const value& bound)
		{
			if (std::holds_alternative<std::nullptr_t>(bound))
			{
				statement.bind_null(index);
			}
			else if (std::holds_alternative<std::int64_t>(bound))
			{
				statement.bind(index, std::get<std::int64_t>(bound));
			}
			else if (std::holds_alternative<double>(bound))
			{
				statement.bind(index, std::get<double>(bound));
			}
			else if (std::holds_alternative<std::string>(bound))
			{
				statement.bind(index, std::string_view(std::get<std::string>(bound)));
			}
			else
			{
				const std::vector<std::uint8_t>& blob = std::get<std::vector<std::uint8_t>>(bound);
				statement.bind(index, std::span<const std::byte>(
				                          reinterpret_cast<const std::byte*>(blob.data()), blob.size()));
			}
		}

		// Binds every field of a map in iteration order, advancing the shared ZERO-based index across
		// calls (update binds its SET fields, then its WHERE fields).
		bool bind_fields(schemata::driver::Statement& statement, const fields& values, int& index,
		                 const std::string& database_name, const std::string& table)
		{
			for (const auto& [name, bound] : values)
			{
				try
				{
					bind_one(statement, index++, bound);
				}
				catch (const schemata::error& failure)
				{
					log::error("{}: bind failed for {}.{}: {}", database_name, table, name, failure.what());
					return false;
				}
			}
			return true;
		}

		// Reads one cell AS THE MODEL SAYS THE COLUMN IS TYPED.
		//
		// This is the one place the code-first move actually changes a read. SQLite stores a storage class
		// per VALUE rather than a type per column, and schemata's Statement exposes no way to ask which
		// class a cell holds - so the old switch on sqlite3_column_type has nowhere to go, and the model
		// answers instead. That is stricter and more consistent than what it replaces: an INTEGER column
		// now always comes back as int64 even where a row happens to hold 1.0, which is exactly what the
		// strict player and runtime readers (std::get<std::int64_t>) were always assuming.
		value read_cell(const schemata::driver::Statement& statement, int index, schemata::ColumnType type)
		{
			if (statement.is_null(index))
			{
				return nullptr;
			}
			switch (type)
			{
			case schemata::ColumnType::real32:
			case schemata::ColumnType::real:
			case schemata::ColumnType::decimal:
				return statement.get_double(index);
			case schemata::ColumnType::text:
			case schemata::ColumnType::timestamp:
			case schemata::ColumnType::date:
				return statement.get_string(index);
			case schemata::ColumnType::blob:
			{
				const std::vector<std::byte> bytes = statement.get_blob(index);
				const auto* first = reinterpret_cast<const std::uint8_t*>(bytes.data());
				return std::vector<std::uint8_t>(first, first + bytes.size());
			}
			default:
				// Every integer width, and boolean, which SQLite stores as one.
				return statement.get_int64(index);
			}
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
		std::string join_names(const container& entries, std::string_view separator, std::string_view suffix)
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

		// Owns one prepared statement and logs the reason it could not be prepared. Schemata hands one
		// back as a unique_ptr, so there is nothing to finalize by hand any more.
		class prepared
		{
		public:
			prepared(schemata::driver::Connection* connection, const std::string& sql,
			         const std::string& context)
			{
				if (connection == nullptr)
				{
					log::error("{}: prepare on a closed database", context);
					return;
				}
				try
				{
					m_statement = connection->prepare(sql);
				}
				catch (const schemata::error& failure)
				{
					log::error("{}: prepare failed: {}", context, failure.what());
				}
			}

			prepared(const prepared&) = delete;
			prepared& operator=(const prepared&) = delete;

			[[nodiscard]] schemata::driver::Statement* get() const
			{
				return m_statement.get();
			}

		private:
			std::unique_ptr<schemata::driver::Statement> m_statement;
		};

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
		// migration file whose bytes changed after it was applied, and to give the baseline row a stable
		// 16-character fingerprint of the model it was written for.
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

		// What a migration's leading comment block declares.
		struct migration_header
		{
			// The "-- release:" line, or unspecified_release when the block has none - a missing
			// declaration is a warning, never a reason to refuse an otherwise valid migration.
			std::string release_version;

			// A line reading exactly baseline_marker (database.h).
			bool baseline = false;
		};

		// Reads the header block: every line up to the first that is neither blank nor a "--" comment.
		migration_header parse_header(std::string_view sql)
		{
			migration_header header;
			header.release_version = std::string(unspecified_release);

			bool release_found = false;
			std::size_t start = 0;
			while (start < sql.size())
			{
				std::size_t end = sql.find('\n', start);
				if (end == std::string_view::npos)
				{
					end = sql.size();
				}
				const std::string_view line = trim(sql.substr(start, end - start));
				if (line == baseline_marker)
				{
					header.baseline = true;
				}
				else if (line.starts_with(release_marker))
				{
					const std::string_view declared = trim(line.substr(release_marker.size()));
					if (!declared.empty() && !release_found)
					{
						header.release_version = std::string(declared);
						release_found = true;
					}
				}
				else if (!line.empty() && !line.starts_with("--"))
				{
					break; // past the header block - the statements have started
				}
				start = end + 1;
			}
			return header;
		}

		// Now, as Unix seconds (standard 5, models.h).
		std::int64_t unix_now()
		{
			const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
			return static_cast<std::int64_t>(now.time_since_epoch().count());
		}

		// Now, UTC, for a file name: "20260916T151214Z" - sorts in time order and needs no quoting.
		std::string utc_file_stamp()
		{
			const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
			return std::format("{:%Y%m%dT%H%M%SZ}", now);
		}

		// Where the first byte of actual SQL starts, skipping whitespace and comments. sql.size() when
		// there is nothing but whitespace and comments - which is what a file's trailing footer looks
		// like once the last statement has been cut away.
		std::size_t first_statement_byte(std::string_view sql)
		{
			std::size_t at = 0;
			while (at < sql.size())
			{
				const char c = sql[at];
				if (std::isspace(static_cast<unsigned char>(c)) != 0)
				{
					++at;
				}
				else if (sql.compare(at, 2, "--") == 0)
				{
					const std::size_t line_end = sql.find('\n', at);
					at = (line_end == std::string_view::npos) ? sql.size() : line_end + 1;
				}
				else if (sql.compare(at, 2, "/*") == 0)
				{
					const std::size_t block_end = sql.find("*/", at + 2);
					at = (block_end == std::string_view::npos) ? sql.size() : block_end + 2;
				}
				else
				{
					break;
				}
			}
			return at;
		}

		// Splits a migration file into one statement per string, WHICH SCHEMATA REQUIRES: it refuses
		// "A; B" in one string, so that the recorded step count means what it says and so that the MySQL
		// family, which rejects a multi-statement string outright, behaves like SQLite, which would run it.
		//
		// SPLIT WITH SQLITE'S OWN LEXER, NOT ON ';'. A naive split breaks on the first semicolon inside a
		// string literal, and world.db's localization rows are exactly the sort of authored English that
		// contains one; it also breaks every CREATE TRIGGER, whose body is a sequence of statements ending
		// in "END;". sqlite3_complete answers "is what I have so far a whole statement" against SQLite's
		// real tokenizer - it tracks single quotes, double-quoted identifiers, both comment forms and the
		// BEGIN...END of a trigger body - and takes no connection, so nothing about the raw handle comes
		// back with it. Asking only at a ';' is a pre-filter, not a decision: a complete statement always
		// ends on one.
		std::vector<std::string> split_statements(const std::string& sql)
		{
			std::vector<std::string> statements;
			std::string pending;
			pending.reserve(sql.size());

			for (const char c : sql)
			{
				pending.push_back(c);
				if (c != statement_terminator || sqlite3_complete(pending.c_str()) == 0)
				{
					continue;
				}
				const std::size_t start = first_statement_byte(pending);
				if (start < pending.size())
				{
					statements.push_back(pending.substr(start));
				}
				pending.clear();
			}

			// A final statement whose author left the terminator off. Anything left that is only whitespace
			// and comments is the file's footer and is not a statement.
			const std::size_t start = first_statement_byte(pending);
			if (start < pending.size())
			{
				statements.push_back(pending.substr(start));
			}
			return statements;
		}

		// ONE BLOCK READ, NOT A CHARACTER AT A TIME. This used to assign from an istreambuf_iterator pair,
		// which costs 62 ms per 2 MB seed file in a Debug build against 1.2 ms for sizing the file and
		// reading it in one go (measured on both world.db seeds). It is read in BINARY mode either way, so
		// the bytes - and therefore every checksum taken of them - are identical.
		bool read_text_file(const std::filesystem::path& path, std::string& out)
		{
			std::ifstream file(path, std::ios::binary | std::ios::ate);
			if (!file.is_open())
			{
				return false;
			}
			const std::streamoff size = file.tellg();
			if (size < 0)
			{
				return false;
			}
			out.resize(static_cast<std::size_t>(size));
			if (size == 0)
			{
				return true;
			}
			file.seekg(0);
			file.read(out.data(), size);
			// A short read means the file changed under us or the device failed; either way what is in `out`
			// is not the file, and a partial migration must never be split and run.
			return file.gcount() == size;
		}

		// One data migration on disk, as read: everything needed to decide whether it has to become a
		// schemata::Migration at all, and nothing that costs anything to work out.
		struct migration_file
		{
			std::string id;          // the filename stem, e.g. "0001_seed_world_content" - schemata's id
			std::string description; // the text after the NNNN_ prefix
			std::string release_version;
			std::filesystem::path path;

			// The file's bytes, read once. Split into statements only if the file is actually handed over.
			std::string content;

			// Its header block carries baseline_marker (database.h).
			bool baseline = false;
		};

		// Parses "0001_seed_world_content" into its parts. False when the stem has no NNNN_ prefix.
		bool parse_migration_stem(const std::string& stem, migration_file& out)
		{
			if (stem.size() <= version_prefix_digits || stem[version_prefix_digits] != '_')
			{
				return false;
			}
			for (std::size_t i = 0; i < version_prefix_digits; ++i)
			{
				if (std::isdigit(static_cast<unsigned char>(stem[i])) == 0)
				{
					return false;
				}
			}
			out.id = stem;
			out.description = stem.substr(version_prefix_digits + 1);
			return true;
		}

		// Reads every NNNN_<description>.sql in a directory, NEWEST BASELINE ONWARD, WITHOUT SPLITTING ANY
		// OF THEM. What comes back is the candidate list; apply_data_migrations then decides, from what the
		// database already records, which of these have to be split at all.
		//
		// Ordering is schemata's: it sorts ids AS TEXT, which the fixed four-digit prefix makes identical
		// to numeric order - so an author who writes 10 instead of 0010 gets it wrong at the filename, not
		// silently at run time, and parse_migration_stem refuses that file rather than guessing.
		//
		// ONLY THE NEWEST BASELINE AND WHAT FOLLOWS IT ARE HANDED ON (baseline_marker, database.h). The
		// files before it are still read - a malformed name, an unreadable file or a shared prefix among
		// them is still an error, since they are still in the tree - but never run. Leaving them out of
		// the list is safe against a database that already ran them: schemata checks the checksum of a
		// migration it is GIVEN, and never asks for one it recorded and is not given.
		bool collect_data_migrations(const std::filesystem::path& directory,
		                             const std::string& database_name, std::vector<migration_file>& out)
		{
			std::vector<migration_file> found;
			for (const auto& entry : std::filesystem::directory_iterator(directory))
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
					log::warning("{}: skipping data migration without a NNNN_ prefix: {}", database_name,
					             entry.path().filename().string());
					continue;
				}
				step.path = entry.path();
				found.push_back(std::move(step));
			}

			std::ranges::sort(found, {}, &migration_file::id);

			std::unordered_set<std::string> prefixes;
			for (const migration_file& step : found)
			{
				if (!prefixes.insert(step.id.substr(0, version_prefix_digits)).second)
				{
					log::error("{}: two data migrations share the version prefix {} (second is {})",
					           database_name, step.id.substr(0, version_prefix_digits), step.id);
					return false;
				}
			}

			std::vector<migration_file> loaded;
			std::size_t newest_baseline = 0; // index into `loaded`
			bool baseline_seen = false;
			for (migration_file& step : found)
			{
				if (!read_text_file(step.path, step.content))
				{
					log::error("{}: cannot read data migration {}", database_name,
					           step.path.filename().string());
					return false;
				}

				const migration_header header = parse_header(step.content);
				if (header.release_version == unspecified_release)
				{
					log::warning("{}: data migration {} declares no \"{}\" header - recorded as {}",
					             database_name, step.id, release_marker, unspecified_release);
				}

				// A file holding nothing but comments and whitespace, decided WITHOUT splitting it: the
				// split pushes a statement only where first_statement_byte finds one, so no first byte
				// anywhere in the file means no statements at all. Skipped before the baseline is settled,
				// exactly as it was when the split decided this - so an empty file can neither supersede
				// its predecessors nor be counted among the superseded.
				if (first_statement_byte(step.content) >= step.content.size())
				{
					log::warning("{}: data migration {} holds no statements", database_name, step.id);
					continue;
				}

				step.release_version = header.release_version;
				if (header.baseline)
				{
					newest_baseline = loaded.size();
					baseline_seen = true;
				}
				loaded.push_back(std::move(step));
			}

			if (baseline_seen && newest_baseline > 0)
			{
				// DEBUG, NOT INFO. It says what did NOT happen, on every boot, whether or not anything was
				// applied - which made a boot that had nothing to do look like it had done something. What
				// is actually applied is still logged at INFO, one line each (apply_data_migrations).
				log::debug("{}: {} is a baseline - {} older data migration(s) superseded and not run",
				           database_name, loaded[newest_baseline].id, newest_baseline);
				loaded.erase(loaded.begin(),
				             loaded.begin() + static_cast<std::ptrdiff_t>(newest_baseline));
			}
			out = std::move(loaded);
			return true;
		}

		// Turns one collected file into the migration schemata takes, WHICH MEANS SPLITTING IT - the
		// expensive half of the whole pass (17 to 19 ms per 2 MB seed file in a Debug build, 5 ms in
		// Release, plus schemata's own hash of every statement it is handed). Called only for a file that
		// is going to be handed over.
		bool build_migration(const migration_file& step, const std::string& database_name,
		                     schemata::Migration& out)
		{
			out.id = step.id;
			out.description = std::format("{} (release {})", step.description, step.release_version);
			out.statements = split_statements(step.content);
			if (out.statements.empty())
			{
				// collect_data_migrations has already refused a file with nothing in it, so this cannot
				// normally fire. It stays because handing schemata an empty migration would record it as
				// applied with no statements, which is worse than skipping it.
				log::warning("{}: data migration {} holds no statements", database_name, step.id);
				return false;
			}
			return true;
		}

	} // namespace

	// Both out of line, and both HAVE to be: this is the only translation unit where
	// schemata::driver::Connection is a complete type, which is what the unique_ptr member's deleter
	// needs. See the note on their declarations.
	database::database() = default;

	database::~database()
	{
		close();
	}

	bool database::exec_raw(const char* sql)
	{
		if (m_connection == nullptr)
		{
			log::error("{}: exec on a closed database", m_name);
			return false;
		}
		try
		{
			m_connection->execute(sql);
			return true;
		}
		catch (const schemata::error& failure)
		{
			log::error("{}: exec failed: {}", m_name, failure.what());
			return false;
		}
	}

	// Works out, before anything is written, what the schema pass is going to meet.
	//
	// The live schema is read (verify_schema) only when something needs the answer: always under the
	// dev opt-in, which has to know whether to take a backup; and under the default policy only while
	// schema_migrations still holds text timestamps - a one-off state, and the one case where the
	// answer decides whether converting them is worth doing. An ordinary boot reads nothing here and
	// keeps schemata's fingerprint fast path.
	bool database::plan_schema_pass(schema_change_policy policy, schema_plan& plan)
	{
		plan = schema_plan{};

		const std::int64_t tables = count("sqlite_master",
		                                  {{"type", std::string("table")},
		                                   {"name", std::string(migration_table)}});
		if (tables < 0)
		{
			return false;
		}
		if (tables > 0)
		{
			prepared statement(m_connection.get(),
			                   std::format("SELECT COUNT(*) FROM {} WHERE {}", migration_table,
			                               text_timestamp_rows),
			                   m_name);
			if (statement.get() == nullptr)
			{
				return false;
			}
			try
			{
				plan.history_needs_conversion =
					statement.get()->step() && statement.get()->get_int64(0) > 0;
			}
			catch (const schemata::error& failure)
			{
				log::error("{}: cannot inspect {}: {}", m_name, migration_table, failure.what());
				return false;
			}
		}

		if (policy != schema_change_policy::allow_destructive_dev_only && !plan.history_needs_conversion)
		{
			return true;
		}

		try
		{
			const schemata::SchemaDiff drift =
				schemata::verify_schema(*m_connection, models::model_for(m_kind));
			plan.drifted = !drift.empty();
			plan.destructive = drift.has_destructive();
			if (policy == schema_change_policy::allow_destructive_dev_only && plan.destructive)
			{
				const std::vector<const schemata::SchemaOperation*> destructive = drift.destructive();
				log::warning("{}: DEV opt-in - {} destructive schema change(s) will be applied:", m_name,
				             destructive.size());
				for (const schemata::SchemaOperation* operation : destructive)
				{
					log::warning("{}:   {}", m_name, operation->description);
				}
			}
			return true;
		}
		catch (const schemata::error& failure)
		{
			log::error("{}: cannot read the schema to plan its pass: {}", m_name, failure.what());
			return false;
		}
	}

	// A complete copy of the database, beside it, before a destructive change touches it. VACUUM INTO
	// writes a single self-contained file (no -wal, no -shm) from a consistent read of the live one,
	// and refuses a target that already exists - so a second opt-in within the same second fails
	// rather than overwriting the first copy.
	bool database::backup_before_destructive_change()
	{
		std::filesystem::path target_path = m_path;
		target_path += std::format(".pre_destructive_{}.bak", utc_file_stamp());
		const std::string target = target_path.string();

		prepared statement(m_connection.get(), "VACUUM INTO ?", m_name);
		if (statement.get() == nullptr)
		{
			return false;
		}
		try
		{
			statement.get()->bind(0, std::string_view(target));
			while (statement.get()->step())
			{
			}
		}
		catch (const schemata::error& failure)
		{
			log::error("{}: backup before a destructive change failed ({}): {}", m_name, target,
			           failure.what());
			return false;
		}
		log::warning("{}: backed up before the destructive change: {}", m_name, target);
		return true;
	}

	// schema_migrations.applied_at was UTC text, "YYYY-MM-DD HH:MM:SS"; the model now says INTEGER
	// Unix seconds, and the schema pass rebuilds the column STRICT - which refuses text outright. So
	// the text is converted first. Idempotent: only a value that still reads as a date is touched, and
	// a table that is absent or already numeric has nothing to convert.
	//
	// In the TEXT-typed column the converted value is stored as the text of the number; the STRICT
	// rebuild that follows turns that into a real INTEGER losslessly.
	bool database::convert_history_timestamps()
	{
		const std::string sql = std::format("UPDATE {} SET applied_at = unixepoch(applied_at) WHERE {}",
		                                    migration_table, text_timestamp_rows);
		if (!exec_raw(sql.c_str()))
		{
			return false;
		}
		log::info("{}: {} timestamps converted to Unix seconds ({} row(s))", m_name, migration_table,
		          m_connection->affected_rows());
		return true;
	}

	// Brings the file in line with the model: creates what is missing, widens what has moved, and
	// refuses - by name - anything that could lose a row or a column unless `allow_destructive` says
	// otherwise. That flag is only ever set by open() for a DEV build whose caller asked for it, after
	// the backup; a server's ordinary way up never sets it.
	bool database::ensure_model_schema(bool allow_destructive, bool ignore_fingerprint)
	{
		try
		{
			const schemata::Model& model = models::model_for(m_kind);
			schemata::DiffOptions options;
			options.allow_destructive = allow_destructive;
			// The fingerprint says which model the file was last aligned to, not that nothing has touched
			// it since. When the plan has just READ drift, apply what it read.
			options.ignore_fingerprint = ignore_fingerprint;
			const schemata::EnsureResult result = schemata::ensure_schema(*m_connection, model, options);

			if (result.skipped_by_fingerprint)
			{
				log::debug("{}: schema matches the model (fingerprint unchanged)", m_name);
			}
			else if (result.applied == 0)
			{
				log::info("{}: schema matches the model ({} tables)", m_name, model.tables().size());
			}
			else
			{
				log::info("{}: schema brought in line with the model - {} statement(s) applied", m_name,
				          result.applied);
				for (const schemata::SchemaOperation& operation : result.diff.operations)
				{
					log::info("{}:   {}", m_name, operation.description);
				}
			}
			return true;
		}
		catch (const schemata::error& failure)
		{
			// Either the model does not validate, or the diff wanted something destructive. The
			// exception names every offending operation, and that text is the whole diagnosis.
			log::error("{}: schema refused: {}", m_name, failure.what());
			return false;
		}
	}

	// Writes the one synthetic row that lets a database built from the model answer "how far did the
	// legacy .sql chain get" the same way a database that ran the chain does. Only ever written when
	// the history is empty, so a dev database carrying its real rows is never touched.
	bool database::record_baseline()
	{
		const std::string table(migration_table);
		const std::int64_t recorded = count(table, {});
		if (recorded < 0)
		{
			return false;
		}
		if (recorded > 0)
		{
			return true; // a real history is already here; it is the record, not this
		}

		const int baseline = legacy_schema_baseline(m_kind);
		const fields row_values{
			{"version", static_cast<std::int64_t>(baseline)},
			{"release_version",
		     std::string(hb::shared::release_version(hb::shared::component::sql))},
			{"description", std::string(baseline_description)},
			{"checksum", content_checksum(models::model_for(m_kind).fingerprint())},
			{"applied_at", unix_now()},
			{"applied_by_build",
		     std::string(hb::shared::version_string(hb::shared::component::sql))},
			{"backfilled", static_cast<std::int64_t>(1)},
		};

		transaction guard(*this);
		if (insert(table, row_values) < 0 ||
		    !exec_raw(std::format("PRAGMA user_version = {}", baseline).c_str()) || !guard.commit())
		{
			log::error("{}: cannot record the code-first baseline (legacy schema {})", m_name, baseline);
			return false;
		}
		log::info("{}: built from the model - recorded legacy schema baseline {}", m_name, baseline);
		return true;
	}

	bool database::open(const std::filesystem::path& path, schema_kind kind,
	                    const std::filesystem::path& data_migrations_dir, schema_change_policy policy)
	{
		close();
		m_name = path.filename().string();
		m_path = path;
		m_kind = kind;

		const bool destructive_opt_in = policy == schema_change_policy::allow_destructive_dev_only;
		if (destructive_opt_in && hb::shared::channel() != hb::shared::build_channel::dev)
		{
			// Refused before the file is even opened: the opt-in exists for a developer's own database,
			// and a TEST or PROD build that carries it is a mistake to stop, not a request to honour.
			log::error("{}: destructive schema changes are a DEV-only opt-in and this is a {} build - "
			           "open refused",
			           m_name, hb::shared::channel_name());
			return false;
		}

		if (path.has_parent_path())
		{
			std::error_code ignored;
			std::filesystem::create_directories(path.parent_path(), ignored);
		}

		try
		{
			schemata::SqliteOptions options;
			options.path = path.string();
			options.wal = true;
			options.foreign_keys = true;
			options.busy_timeout = busy_timeout;
			m_connection = schemata::sqlite(std::move(options));
		}
		catch (const schemata::error& failure)
		{
			log::error("{}: open failed: {}", m_name, failure.what());
			close();
			return false;
		}

		if (data_migrations_dir.empty())
		{
			// An EMPTY path is the deliberate opt-out: this caller reads the database but is not its
			// authority, so it must neither migrate it NOR heal its schema (the login server reads
			// world.db for the char-select cache while the world server owns it - a second process
			// morphing the schema races the owner at startup). Nothing is misconfigured, so this must
			// never warn.
			log::debug("{}: opened read-only of intent - this process is not its schema authority",
			           m_name);
			log::info("{}: open (consumer; no schema pass, no migrations)", m_name);
			return true;
		}

		if (destructive_opt_in)
		{
			log::warning("{}: opened with the DEV destructive-schema opt-in", m_name);
		}

		schema_plan plan;
		if (!plan_schema_pass(policy, plan))
		{
			close();
			return false;
		}

		// Taken before ANY write, the timestamp conversion included, so the copy is the file as it was.
		const bool allow_destructive = destructive_opt_in && plan.destructive;
		if (allow_destructive && !backup_before_destructive_change())
		{
			close();
			return false;
		}

		// Under the default policy a destructive difference means the pass below refuses; converting the
		// history first would leave a refused open having changed the file, so it waits for a run that
		// can finish.
		const bool convert = plan.history_needs_conversion && (allow_destructive || !plan.destructive);
		if (convert && !convert_history_timestamps())
		{
			close();
			return false;
		}

		if (!ensure_model_schema(allow_destructive, plan.drifted) ||
		    !record_baseline() || !apply_data_migrations(data_migrations_dir))
		{
			close();
			return false;
		}

		log::info("{}: open (model schema, legacy history {} row(s), {} data migration(s) recorded)",
		          m_name, count(std::string(migration_table), {}),
		          schemata::applied_migrations(*m_connection).size());
		return true;
	}

	bool database::apply_data_migrations(const std::filesystem::path& data_migrations_dir)
	{
		std::error_code ec;
		if (!std::filesystem::is_directory(data_migrations_dir, ec))
		{
			// A NAMED directory that does not resolve is a deployment fault: the caller means to
			// migrate and cannot. Legitimate only for a database that ships no data of its own -
			// gamedata and player both do - so it is a warning rather than a refusal.
			log::warning("{}: data migrations directory not found: {} (none applied)", m_name,
			             data_migrations_dir.string());
			return true;
		}

		std::vector<migration_file> sources;
		if (!collect_data_migrations(data_migrations_dir, m_name, sources))
		{
			return false;
		}
		if (sources.empty())
		{
			log::debug("{}: no data migrations under {}", m_name, data_migrations_dir.string());
			return true;
		}

		// WHAT HAS TO RUN IS DECIDED FROM WHAT THE DATABASE ALREADY HOLDS, BEFORE ANY FILE IS SPLIT.
		// Both answers are two small queries: which ids schemata has recorded as fully applied, and
		// which files' BYTES were the ones it accepted (models.h, data_migration_checksums_table).
		std::unordered_set<std::string> complete;
		std::map<std::string, std::string> recorded_checksums;
		try
		{
			for (const schemata::AppliedMigration& recorded : schemata::applied_migrations(*m_connection))
			{
				recorded_checksums.emplace(recorded.id, recorded.checksum);
				if (recorded.complete)
				{
					complete.insert(recorded.id);
				}
			}
		}
		catch (const schemata::error& failure)
		{
			log::error("{}: cannot read the data migration history: {}", m_name, failure.what());
			return false;
		}

		std::map<std::string, std::string> accepted_bytes;
		for (const row& entry : select(std::string(models::data_migration_checksum_table), {}, {}))
		{
			accepted_bytes.emplace(cell_text(entry, "migration_id"), cell_text(entry, "file_checksum"));
		}

		std::vector<schemata::Migration> migrations;
		std::map<std::string, std::string> to_record;
		bool edited = false;
		for (const migration_file& step : sources)
		{
			const std::string checksum = content_checksum(step.content);
			const auto known = accepted_bytes.find(step.id);
			if (complete.contains(step.id) && known != accepted_bytes.end() &&
			    known->second == checksum)
			{
				// Recorded as applied, and byte for byte the file schemata accepted. Splitting it would
				// only reproduce a checksum that has already been checked against this database, so it
				// is not split and not handed over - the same omission the superseded files get, and
				// safe for the same reason (collect_data_migrations).
				log::debug("{}: data migration {} is applied and unchanged - not split", m_name, step.id);
				continue;
			}

			// Either pending, or recorded with different bytes. A changed file IS STILL REFUSED: it is
			// split, and the checksum of its statements is compared against the one schemata recorded,
			// below. Bytes decide only whether to ask, so a comment-only edit still passes.
			schemata::Migration migration;
			if (!build_migration(step, m_name, migration))
			{
				continue;
			}

			// The same comparison schemata makes, made here first so the refusal can name the FILE and
			// the way out - schemata's own message names only the id. Still fatal: nothing is applied.
			const auto recorded = recorded_checksums.find(step.id);
			if (recorded != recorded_checksums.end() &&
			    recorded->second != schemata::migration_checksum(migration))
			{
				std::error_code ignored;
				const std::filesystem::path shown = std::filesystem::absolute(step.path, ignored);
				log::error("{}: data migration {} was edited after it was applied - its statements no "
				           "longer match what this database recorded. Restore it from git, or put the "
				           "change in a new migration. File: {}",
				           m_name, step.id, shown.empty() ? step.path.string() : shown.string());
				edited = true;
				continue;
			}
			migrations.push_back(std::move(migration));
			to_record.emplace(step.id, checksum);
		}

		if (edited)
		{
			// Every edited file has been named above; append-only authoring means none of them may run.
			log::error("{}: data migrations refused - an applied migration was edited", m_name);
			return false;
		}

		if (migrations.empty())
		{
			log::debug("{}: data migrations up to date - {} file(s) applied and unchanged", m_name,
			           sources.size());
			return true;
		}

		try
		{
			const schemata::MigrateResult result =
				schemata::migrate(*m_connection, migrations, schemata::MigrateOptions{});
			for (const std::string& id : result.applied)
			{
				log::info("{}: applied data migration {}", m_name, id);
			}
			if (!result.applied.empty())
			{
				log::info("{}: {} data migration(s) applied, {} statement(s)", m_name,
				          result.applied.size(), result.statements);
			}
		}
		catch (const schemata::error& failure)
		{
			// A migration that changed after it ran, one that sorts before an applied one, a statement
			// the engine refused. On SQLite the whole run is one transaction, so nothing is half-done.
			log::error("{}: data migrations refused: {}", m_name, failure.what());
			return false;
		}

		// Only now, with schemata having accepted every one of them.
		record_verified_migration_bytes(to_record);
		return true;
	}

	void database::record_verified_migration_bytes(const std::map<std::string, std::string>& verified)
	{
		if (verified.empty())
		{
			return;
		}

		// A SECOND, SEPARATE TRANSACTION, AND IT HAS TO BE. schemata::migrate owns the one transaction
		// its statements run in and refuses to be called inside another, so this cannot join it -
		// nothing here needs to be atomic with the run, because a row that never landed costs the next
		// boot one split and is written then.
		const std::string table(models::data_migration_checksum_table);
		transaction guard(*this);
		for (const auto& [id, checksum] : verified)
		{
			const std::int64_t updated =
				update(table, {{"file_checksum", checksum}}, {{"migration_id", id}});
			if (updated < 0 ||
			    (updated == 0 &&
			     insert(table, {{"migration_id", id}, {"file_checksum", checksum}}) < 0))
			{
				log::warning("{}: could not record the accepted bytes of data migration {} - the next "
				             "boot will read it as statements again",
				             m_name, id);
				return; // the guard rolls the partial write back
			}
		}
		if (!guard.commit())
		{
			return;
		}
		log::debug("{}: recorded the accepted bytes of {} data migration(s)", m_name, verified.size());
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
			record.applied_at = cell_int(entry, "applied_at");
			record.applied_by_build = cell_text(entry, "applied_by_build");
			record.backfilled = cell_int(entry, "backfilled") != 0;
			history.push_back(std::move(record));
		}

		std::ranges::sort(history, {}, &applied_migration::version);
		return history;
	}

	std::vector<std::string> database::applied_data_migrations() const
	{
		std::vector<std::string> ids;
		if (!is_open())
		{
			return ids;
		}
		try
		{
			for (const schemata::AppliedMigration& recorded : schemata::applied_migrations(*m_connection))
			{
				if (recorded.complete)
				{
					ids.push_back(recorded.id);
				}
			}
		}
		catch (const schemata::error& failure)
		{
			log::error("{}: cannot read the data migration history: {}", m_name, failure.what());
			ids.clear();
		}
		return ids;
	}

	void database::close()
	{
		m_connection.reset();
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

		prepared statement(m_connection.get(), sql, m_name);
		if (statement.get() == nullptr)
		{
			return -1;
		}
		int index = 0;
		if (!bind_fields(*statement.get(), values, index, m_name, table))
		{
			return -1;
		}
		try
		{
			while (statement.get()->step())
			{
				// An INSERT yields no rows; stepping to exhaustion is what runs it.
			}
			return m_connection->last_insert_id();
		}
		catch (const schemata::error& failure)
		{
			log::error("{}: insert into {} failed: {}", m_name, table, failure.what());
			return -1;
		}
	}

	std::int64_t database::update(const std::string& table, const fields& values, const where& condition)
	{
		std::string sql = std::format("UPDATE {} SET {}", table, join_names(values, ", ", " = ?"));
		if (!condition.empty())
		{
			sql += std::format(" WHERE {}", join_names(condition, " AND ", " = ?"));
		}

		prepared statement(m_connection.get(), sql, m_name);
		if (statement.get() == nullptr)
		{
			return -1;
		}
		int index = 0;
		if (!bind_fields(*statement.get(), values, index, m_name, table) ||
		    !bind_fields(*statement.get(), condition, index, m_name, table))
		{
			return -1;
		}
		try
		{
			while (statement.get()->step())
			{
			}
			return m_connection->affected_rows();
		}
		catch (const schemata::error& failure)
		{
			log::error("{}: update {} failed: {}", m_name, table, failure.what());
			return -1;
		}
	}

	std::int64_t database::remove(const std::string& table, const where& condition)
	{
		std::string sql = std::format("DELETE FROM {}", table);
		if (!condition.empty())
		{
			sql += std::format(" WHERE {}", join_names(condition, " AND ", " = ?"));
		}

		prepared statement(m_connection.get(), sql, m_name);
		if (statement.get() == nullptr)
		{
			return -1;
		}
		int index = 0;
		if (!bind_fields(*statement.get(), condition, index, m_name, table))
		{
			return -1;
		}
		try
		{
			while (statement.get()->step())
			{
			}
			return m_connection->affected_rows();
		}
		catch (const schemata::error& failure)
		{
			log::error("{}: delete from {} failed: {}", m_name, table, failure.what());
			return -1;
		}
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
		prepared statement(m_connection.get(), sql, m_name);
		if (statement.get() == nullptr)
		{
			return results;
		}
		int index = 0;
		if (!bind_fields(*statement.get(), condition, index, m_name, table))
		{
			return results;
		}

		// Names and types are resolved ONCE, not per row: column_name is a virtual call returning a
		// fresh std::string, and the model lookup is a linear scan. See read_cell for why the model is
		// what decides a column's type at all.
		const schemata::Table* modelled = models::model_for(m_kind).find_table(table);
		const int column_count = statement.get()->column_count();
		std::vector<std::string> names;
		std::vector<schemata::ColumnType> types;
		names.reserve(static_cast<std::size_t>(column_count));
		types.reserve(static_cast<std::size_t>(column_count));
		for (int column = 0; column < column_count; ++column)
		{
			names.push_back(statement.get()->column_name(column));
			const schemata::Column* declared =
				(modelled != nullptr) ? modelled->find_column(names.back()) : nullptr;
			if (declared == nullptr)
			{
				// A column the database has and the model does not. Read as text DELIBERATELY: a wrong
				// guess of int64 hands back a silent 0 that a caller may write straight back, where
				// text makes the strict readers throw at the first row. Loud beats silent, and the
				// warning names what to add to the model.
				log::warning("{}: {}.{} is not in the model - reading it as text", m_name, table,
				             names.back());
				types.push_back(schemata::ColumnType::text);
				continue;
			}
			types.push_back(declared->type);
		}

		try
		{
			while (statement.get()->step())
			{
				row current;
				for (int column = 0; column < column_count; ++column)
				{
					current[names[static_cast<std::size_t>(column)]] =
						read_cell(*statement.get(), column, types[static_cast<std::size_t>(column)]);
				}
				results.push_back(std::move(current));
			}
		}
		catch (const schemata::error& failure)
		{
			log::error("{}: select from {} failed: {}", m_name, table, failure.what());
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
		prepared statement(m_connection.get(), sql, m_name);
		if (statement.get() == nullptr)
		{
			return -1;
		}
		int index = 0;
		if (!bind_fields(*statement.get(), condition, index, m_name, table))
		{
			return -1;
		}
		try
		{
			if (!statement.get()->step())
			{
				return -1;
			}
			return statement.get()->get_int64(0);
		}
		catch (const schemata::error& failure)
		{
			log::error("{}: count of {} failed: {}", m_name, table, failure.what());
			return -1;
		}
	}

	database::transaction::transaction(database& owner)
		: m_owner(owner)
	{
		if (m_owner.m_connection == nullptr)
		{
			m_done = true; // nothing to roll back
			return;
		}
		try
		{
			m_owner.m_connection->begin();
		}
		catch (const schemata::error& failure)
		{
			// Schemata refuses to NEST rather than letting one BEGIN quietly swallow another, so this
			// also catches a guard opened inside a guard - which is a bug in the caller, not a
			// transient failure.
			log::error("{}: cannot begin a transaction: {}", m_owner.m_name, failure.what());
			m_done = true;
		}
	}

	database::transaction::~transaction()
	{
		if (m_done)
		{
			return;
		}
		try
		{
			// Quiet by design: schemata's rollback does nothing when the server has already let go of
			// the transaction, which is the usual state when this runs during an unwind.
			m_owner.m_connection->rollback();
		}
		catch (const schemata::error& failure)
		{
			// A destructor cannot throw and there is no caller left to hand a bool to. The connection's
			// transaction state is whatever schemata left it in, and the next statement run on it is
			// where that will surface.
			log::error("{}: rollback failed: {}", m_owner.m_name, failure.what());
		}
	}

	bool database::transaction::commit()
	{
		if (m_done)
		{
			return false;
		}
		try
		{
			m_owner.m_connection->commit();
		}
		catch (const schemata::error& failure)
		{
			// m_done stays false so the destructor still tries to roll back. On SQLite the commit
			// happens in this process, so a commit that failed really did change nothing - and
			// schemata has already rolled back a COMMIT the engine refused while keeping the
			// transaction open, so the connection is never handed back holding a write lock.
			log::error("{}: commit failed: {}", m_owner.m_name, failure.what());
			return false;
		}
		m_done = true;
		return true;
	}

} // namespace hb::shared::db
