#pragma once

#include "shared/db/schemas.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace schemata::driver
{
	class Connection;
}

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

	// The table every database carries recording which migrations have been applied to it. WRITTEN
	// ONLY BY THE RUNNER - call sites read it, never write it
	// (.claude/docs/versioning/database_versioning.md).
	//
	// IT IS NOW A HISTORICAL RECORD, NOT A LIVE LEDGER. It holds this database's part of the 139-file
	// .sql chain (118 world, 13 player, 8 gamedata) that built these schemas, up to the point that
	// chain was retired; nothing is ever appended to it again. A schema change after that point is a
	// change to the MODEL (shared/db/models/), fingerprinted by schemata in `__schemata_meta`, and a
	// data migration is recorded in `__schemata_migrations`. Neither lands here. What still keeps this table alive is that a database built fresh from the
	// models has no chain at all, and several call sites ask "how far did the legacy chain get" - so
	// open() writes exactly one baseline row saying which legacy version the model reproduces.
	inline constexpr std::string_view migration_table = "schema_migrations";

	// Recorded when a migration file declares no "-- release:" header line.
	inline constexpr std::string_view unspecified_release = "unspecified";

	// The description carried by the one synthetic row above: this database was built from the model
	// rather than by replaying the chain, and the version beside it is the legacy version that model
	// reproduces (schemas.h, legacy_schema_baseline).
	inline constexpr std::string_view baseline_description = "code_first_baseline";

	// The header line that makes a data migration a BASELINE: a file carrying the whole of its
	// database's content, written delete-first, so that every OLDER data migration is superseded by it.
	// database::open skips those older files - they stay on disk, untouched, as history - and hands the
	// runner the baseline and whatever follows it. A fresh database therefore runs the newest baseline
	// only; a database that already ran older files runs the baseline next, which replaces their rows.
	// The line must read exactly this, on its own, in the file's leading comment block.
	inline constexpr std::string_view baseline_marker = "-- baseline";

	// What database::open may do to a schema that has drifted from its model.
	enum class schema_change_policy
	{
		// Additive and widening changes only; anything that could lose a row or a column is refused BY
		// NAME and the open fails. Every server boot runs this way.
		refuse_destructive,

		// ALSO APPLY DESTRUCTIVE CHANGES - a column dropped, a table rebuilt STRICT, a constraint the
		// rows might violate - and it is honoured ONLY on a DEV build (hb::shared::channel()): anywhere
		// else the open is refused outright, with an error, before the file is touched. A per-launch
		// opt-in for the moment a model change needs one, never a setting to leave on.
		//
		// Before it applies anything it logs every destructive operation and writes a complete copy of
		// the database beside it (VACUUM INTO, "<file>.pre_destructive_<UTC timestamp>.bak"), and logs
		// that path. The copy is the only way back; nothing deletes it.
		allow_destructive_dev_only,
	};

	// One row of the migration table: the record of a migration applied to this database.
	struct applied_migration
	{
		// NNNN filename prefix - the schema version this migration stamped into PRAGMA user_version.
		int version = 0;

		// The hand-assigned release the migration shipped in, from its "-- release:" header line
		// (.claude/docs/versioning/release_versioning.md). unspecified_release when it declared none.
		std::string release_version;

		// Filename text after the NNNN_ prefix - or baseline_description on the synthetic row.
		std::string description;

		// 16 lowercase hex digits, FNV-1a 64 of whatever the row is a record OF. For a migration file
		// that is the file's bytes, and a mismatch means it was edited after it ran, which append-only
		// authoring forbids. For the synthetic baseline row there is no file: it is the hash of the
		// MODEL's fingerprint, so the row says which shape of schema the database was built to. Read
		// `description` to know which of the two you are holding.
		std::string checksum;

		// Unix seconds, UTC. Not a real time on a backfilled row. Was "YYYY-MM-DD HH:MM:SS" text; open()
		// converts a database that still holds that before the schema pass retypes the column.
		std::int64_t applied_at = 0;

		// What applied it, e.g. "0.1.1-alpha:DEV.40648+50811". NOT the migration's own release and NOT the
		// server's: the release half is the SQL component's release CURRENT AT APPLY TIME, so an early
		// migration re-applied to a fresh database records today's release beside its own older
		// "-- release:" line, and the two differing is correct rather than drift. The Build ID after the
		// colon is what actually identifies the binary that ran it (.claude/docs/versioning/).
		std::string applied_by_build;

		// TRUE MEANS "THIS ROW'S TIMESTAMP AND BUILD ARE NOT FACTS ABOUT AN APPLICATION". Two rows
		// carry it, and they are told apart by `description`. Historically it marked a row
		// reconstructed on open for a migration applied before this table existed. It now also marks
		// the synthetic baseline row, which records a version no migration ever ran here to reach - the
		// model built the schema directly. In both cases the version is real and the clock is not.
		bool backfilled = false;
	};

	// A SQLite database with a structured access layer (.claude/design/decisions.md, server data
	// architecture): call sites never write SQL - they use explicit insert / update /
	// remove / select methods with field maps and conditions; statements are constructed
	// internally with bound parameters. WAL mode, foreign keys on.
	//
	// UNDERNEATH IT IS SCHEMATA, not a raw sqlite3 handle: schemata owns the connection, the prepared
	// statements, the schema and the data migrations, and this class is the narrow facade the rest of
	// the tree already speaks (23 files consume it). Schemata reports failure by throwing; every
	// method here catches at this boundary and keeps the bool / -1 contract those call sites were
	// written against.
	class database
	{
	public:
		// BOTH OF THESE ARE DEFINED IN THE .cpp, AND NEITHER MAY MOVE BACK INTO THIS HEADER. The
		// connection member is a unique_ptr to a type only FORWARD-DECLARED here, and any special
		// member instantiated in this header instantiates std::default_delete against that incomplete
		// type - "can't delete an incomplete type". The destructor is the obvious one; the CONSTRUCTOR
		// is the one that gets missed, because it has to be able to destroy the member on an exception
		// path and so drags in exactly the same deleter. shared.vcxproj never shows it (database.cpp
		// includes schemata's driver header, so Connection is complete there) - it breaks in the two
		// TUs that include this facade and nothing else, server/app.cpp and loginserver/app.cpp. A
		// move constructor or move assignment added later needs the same treatment.
		//
		// Keeping the forward declaration rather than including <schemata/driver/driver.h> here is
		// deliberate: 23 files consume this facade and none of them should have to compile schemata to
		// do it.
		database();
		~database();

		database(const database&) = delete;
		database& operator=(const database&) = delete;

		// Opens (creating if missing) and brings the file in line with `kind`'s model, then applies any
		// pending data migrations from data_migrations_dir (files named NNNN_<description>.sql).
		//
		// The schema is built and healed from the MODEL rather than replayed: schemata compares the
		// live file against models::model_for(kind), applies what is additive or widening, and - under
		// the default policy - REFUSES, naming every one of them, anything that could lose data. A
		// destructive change is applied only when the caller passes allow_destructive_dev_only on a DEV
		// build, which backs the file up first (see schema_change_policy); it is never a side effect of
		// an ordinary boot.
		//
		// The order, for an authority (non-empty data_migrations_dir):
		//  1. schema_migrations.applied_at text is converted to Unix seconds (idempotent; nothing to do
		//     when the table is absent or already numeric). Under the dev opt-in the backup is taken
		//     BEFORE this, so it is the file exactly as it was; under the default policy the conversion
		//     is skipped when the schema pass is about to refuse anyway, so a refused open changes
		//     nothing.
		//  2. the schema pass, under `policy`;
		//  3. the synthetic legacy baseline row, on a database with no history;
		//  4. the data migrations - from the newest file marked baseline_marker onward, and of those
		//     only the ones that are not already recorded as applied with the very bytes they still
		//     have. WHAT HAS TO RUN IS DECIDED BEFORE ANY FILE IS SPLIT INTO STATEMENTS: splitting is
		//     the expensive half of this pass and a boot that will apply nothing must not pay for it
		//     (models.h, data_migration_checksums_table).
		//
		// data_migrations_dir also declares whether this caller is the database's authority, and the
		// two "nothing to do" cases are deliberately not the same thing:
		//  - EMPTY path: an explicit opt-out - the caller only reads a database another process owns
		//    (the login server reads world.db; the world server owns it). NEITHER the schema pass NOR
		//    the migrations run, so a reader can never race the owner or heal a schema behind its back.
		//    Nothing is warned about (debug-logged only).
		//  - NON-EMPTY path that is not a directory: a deployment fault - the caller means to be the
		//    authority and its migrations are missing. The schema pass still runs (the model is
		//    compiled in, not deployed) and it is logged as a warning.
		// Returns false after logging on any failure - a server must not run on a database whose schema
		// could not be brought into line.
		[[nodiscard]] bool open(const std::filesystem::path& path, schema_kind kind,
		                        const std::filesystem::path& data_migrations_dir,
		                        schema_change_policy policy = schema_change_policy::refuse_destructive);
		void close();

		[[nodiscard]] bool is_open() const
		{
			return m_connection != nullptr;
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

		// The legacy .sql chain as this database recorded it, oldest first - the answer to "how far did
		// the chain get before it was retired, and which release did each step come from". Empty before
		// open().
		//
		// A database that ran the chain returns its real rows, untouched. A database BUILT FROM THE
		// MODEL returns exactly one row: the frozen baseline (schemas.h, legacy_schema_baseline), so
		// that max(version) answers the same number either way. Nothing added after the cutover appears
		// here, so this is the wrong thing to gate new behaviour on - probe for what you actually need.
		[[nodiscard]] std::vector<applied_migration> migration_history();

		// The DATA migrations this database records as completely applied, as their ids (the file stem,
		// e.g. "0003_seed_world_content"), in id order. This is the post-cutover record, so unlike
		// migration_history() it IS the thing to gate on: a caller that needs a given data migration's
		// rows can refuse by name when its id is absent. A superseded file that ran before its baseline
		// is still listed. Empty on a closed database, or when the history cannot be read (logged).
		[[nodiscard]] std::vector<std::string> applied_data_migrations() const;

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
		// What the schema pass will do, worked out before anything is written. See open().
		struct schema_plan
		{
			// schema_migrations still holds text timestamps.
			bool history_needs_conversion = false;

			// The live schema was read and holds at least one destructive difference from the model.
			bool destructive = false;

			// The live schema was read and differs from the model at all.
			bool drifted = false;
		};

		[[nodiscard]] bool exec_raw(const char* sql);
		[[nodiscard]] bool plan_schema_pass(schema_change_policy policy, schema_plan& plan);
		[[nodiscard]] bool backup_before_destructive_change();
		[[nodiscard]] bool convert_history_timestamps();
		[[nodiscard]] bool ensure_model_schema(bool allow_destructive, bool ignore_fingerprint);
		[[nodiscard]] bool record_baseline();
		[[nodiscard]] bool apply_data_migrations(const std::filesystem::path& data_migrations_dir);

		// Stores "these bytes are the ones schemata accepted" for every migration just handed to it,
		// as migration id -> checksum of the file's bytes. NOT [[nodiscard]] AND NOT A FAILURE PATH:
		// it fills a cache (models.h, data_migration_checksums_table), so a write that does not land
		// is a warning and costs the next boot one split - never a reason to refuse a boot whose
		// migrations have already committed.
		void record_verified_migration_bytes(const std::map<std::string, std::string>& verified);

		std::filesystem::path m_path;

		std::unique_ptr<schemata::driver::Connection> m_connection;
		std::string m_name;
		schema_kind m_kind = schema_kind::world;
	};

} // namespace hb::shared::db
