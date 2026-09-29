#pragma once

#include "shared/db/schemas.h"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace schemata
{
	class Model;
}

namespace schemata::driver
{
	class Statement;
}

namespace hb::shared::db
{

	class connection;

	// One value in a row or a bound parameter. Blobs are byte vectors.
	using value = std::variant<std::nullptr_t, std::int64_t, double, std::string, std::vector<std::uint8_t>>;

	// Field name -> value, used for inserts/updates and returned rows.
	using fields = std::map<std::string, value>;
	using row = std::map<std::string, value>;

	// A simple AND-combined equality condition set: where{{"name", name}, {"realm", 1}}.
	// (Richer comparisons arrive when a system needs them.)
	using where = std::map<std::string, value>;

	// The legacy chain's history table, in every schema. WRITTEN ONLY BY hb_schema - call sites read it,
	// never write it (.claude/docs/versioning/database_versioning.md).
	//
	// A HISTORICAL RECORD, NOT A LIVE LEDGER. The 139-file .sql chain (118 world, 13 player, 8 gamedata)
	// that built the SQLite schemas was retired, and a MySQL schema is built from the model, so this
	// table holds exactly one synthetic row saying which legacy version the model reproduces - kept
	// because callers still ask "how far did the legacy chain get". A schema change is a change to the
	// MODEL, fingerprinted by schemata in `__schemata_meta`; a data migration is recorded in
	// `__schemata_migrations`. Neither lands here.
	inline constexpr std::string_view migration_table = "schema_migrations";

	// The description carried by that one synthetic row: this schema was built from the model rather
	// than by replaying the chain, and the version beside it is the legacy version that model reproduces.
	inline constexpr std::string_view baseline_description = "code_first_baseline";

	// One row of the migration table.
	struct applied_migration
	{
		// The legacy schema version (the NNNN of the last chain file this model reproduces).
		int version = 0;

		// The hand-assigned release current when the row was written
		// (.claude/docs/versioning/release_versioning.md).
		std::string release_version;

		// baseline_description on the synthetic row.
		std::string description;

		// 16 lowercase hex digits, FNV-1a 64 of the MODEL's fingerprint the schema was built to.
		std::string checksum;

		// Unix seconds, UTC.
		std::int64_t applied_at = 0;

		// What wrote it, e.g. "0.1.2-alpha:DEV.40648+50811" - the SQL release current at the time plus the
		// Build ID of the binary (.claude/docs/versioning/).
		std::string applied_by_build;

		// True on the synthetic row: its version is real, its clock and build are not facts about an
		// application of that version.
		bool backfilled = false;
	};

	// A VIEW OF ONE SCHEMA on the process's one MySQL connection (shared/db/connection.h), with the
	// structured access layer every call site speaks (.claude/design/decisions.md, server data
	// architecture): call sites never write SQL - they use insert / update / remove / select / count
	// with field maps and conditions, and every statement is built here with bound parameters. Every
	// table is qualified `<schema>`.`<table>`, so nothing depends on the session's default schema.
	//
	// Constructed only by connection::attach, which hb_schema calls once the schema is ready; a server
	// takes `database&` from connection::view(kind). Schemata reports failure by throwing; every method
	// here catches at this boundary and keeps the bool / -1 contract the call sites were written against.
	class database
	{
	public:
		// Only connection can make one of these, so only connection::attach can make a view.
		class attach_key
		{
			friend class connection;
			attach_key() = default;
		};

		database(attach_key key, connection& owner, schema_kind kind, const schemata::Model& model);

		database(const database&) = delete;
		database& operator=(const database&) = delete;

		// The generated id of an insert that leaves an AUTO_INCREMENT key out (characters.id,
		// player_items.guid). After an insert that writes its key, or into a table without
		// AUTO_INCREMENT, the value is not specified - test only for -1, which is failure.
		std::int64_t insert(const std::string& table, const fields& values);

		// Rows MATCHED (the connection sets CLIENT_FOUND_ROWS, so a row already holding the new values
		// still counts), or -1 on failure.
		std::int64_t update(const std::string& table, const fields& values, const where& condition);

		// Rows deleted, or -1 on failure.
		std::int64_t remove(const std::string& table, const where& condition);

		// Empty columns list selects *. Rows come back ORDERED BY the model table's primary key, in
		// declaration order - MySQL guarantees no order without one. Empty on none or on failure (the log
		// says which; reads are not failure-branched at call sites).
		[[nodiscard]] std::vector<row> select(const std::string& table, const std::vector<std::string>& columns,
		                                      const where& condition, int limit = 0);

		[[nodiscard]] std::int64_t count(const std::string& table, const where& condition);

		// The legacy .sql chain as this schema records it, oldest first: on a schema built from the model,
		// the one synthetic baseline row (see migration_table). The wrong thing to gate new behaviour on.
		[[nodiscard]] std::vector<applied_migration> migration_history();

		// The DATA migrations this schema records as completely applied, as their ids (the file stem, e.g.
		// "0004_seed_world_content"), in id order. The thing to gate on: a caller that needs a given data
		// migration's rows refuses by name when its id is absent. Empty when the history cannot be read
		// (logged).
		[[nodiscard]] std::vector<std::string> applied_data_migrations() const;

		// Attached and the connection is open.
		[[nodiscard]] bool is_open() const;

		[[nodiscard]] schema_kind kind() const
		{
			return m_kind;
		}

		[[nodiscard]] const std::string& schema_name() const;

		// RAII transaction on the SHARED connection: one guard spans all three schemas, and there is one
		// guard per process at a time - a second guard, on any view, is a nested begin, refused and logged.
		// commit() or destruction rolls back.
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
		// `<schema>`.`<table>`, quoted for MySQL.
		[[nodiscard]] std::string qualified(const std::string& table) const;

		// A statement prepared on the live connection, or nullptr after logging why not.
		[[nodiscard]] std::unique_ptr<schemata::driver::Statement> prepare(const std::string& sql);

		connection& m_owner;
		schema_kind m_kind = schema_kind::world;
		const schemata::Model& m_model;
	};

} // namespace hb::shared::db
