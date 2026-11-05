#include "schema/ensure.h"

#include "schema/data_migrations.h"
#include "schema/models/models.h"
#include "shared/db/database.h"
#include "shared/util/log.h"
#include "shared/util/version.h"

#include <schemata/core/error.h>
#include <schemata/driver/driver.h>
#include <schemata/schema/differ.h>
#include <schemata/schema/manage.h>
#include <schemata/schema/migrate.h>
#include <schemata/schema/snapshot.h>
#include <schemata/sql/dialect.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>
#include <vector>

namespace hb::shared::schema
{
	// The file-local steps of a free-function file: no class to hold them.
	namespace
	{
		using hb::shared::db::quote_name;
		using hb::shared::db::schema_kind;

		std::int64_t unix_now()
		{
			const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
			return static_cast<std::int64_t>(now.time_since_epoch().count());
		}

		double seconds_since(std::chrono::steady_clock::time_point start)
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		}

		std::string_view readiness_name(readiness state)
		{
			switch (state)
			{
			case readiness::absent:
				return "absent";
			case readiness::building:
				return "building";
			case readiness::fingerprint_mismatch:
				return "fingerprint mismatch";
			case readiness::migrations_pending:
				return "data migrations pending";
			case readiness::wrong_environment:
				return "wrong environment";
			case readiness::ready:
				return "ready";
			}
			return "unknown";
		}

		std::string describe(const probe_result& result)
		{
			if (result.detail.empty())
			{
				return std::string(readiness_name(result.state));
			}
			return std::format("{} - {}", readiness_name(result.state), result.detail);
		}

		std::string_view refusal_name(schemata::MigrationRefusal kind)
		{
			switch (kind)
			{
			case schemata::MigrationRefusal::changed:
				return "changed after it ran";
			case schemata::MigrationRefusal::partial:
				return "changed after it stopped partway";
			case schemata::MigrationRefusal::out_of_order:
				return "sorts before one already applied";
			case schemata::MigrationRefusal::case_twin:
				return "differs only in case from one already applied";
			case schemata::MigrationRefusal::duplicate:
				return "duplicate id";
			case schemata::MigrationRefusal::malformed:
				return "malformed";
			case schemata::MigrationRefusal::missing:
				return "this database ran it and no file names it now - a data migration is never deleted or renamed";
			}
			return "refused";
		}

		// The aliases a kind's cross-schema keys name, bound to this environment's names - with the other
		// model, so a key's shape is checked before the server is asked (models.h, references_in).
		schemata::SchemaBindings bindings_for(const hb::shared::db::connection& shared, schema_kind kind)
		{
			schemata::SchemaBindings bindings;
			const auto bind = [&](schema_kind target)
			{
				bindings.emplace(std::string(hb::shared::db::database_key(target)),
				                 schemata::SchemaBinding(shared.schema_name(target), &model_for(target)));
			};
			if (kind == schema_kind::player || kind == schema_kind::gamedata)
			{
				bind(schema_kind::world);
			}
			if (kind == schema_kind::gamedata)
			{
				bind(schema_kind::player);
			}
			return bindings;
		}

		// The channel a schema is stamped for, or nothing when it has no stamp row. Throws on failure.
		std::optional<std::string> read_channel(schemata::driver::Connection& native, const std::string& schema)
		{
			const std::string sql =
				std::format("SELECT {} FROM {}.{} WHERE {} = ?", quote_name("channel"), quote_name(schema),
				            quote_name(models::environment_table), quote_name("id"));
			const std::unique_ptr<schemata::driver::Statement> statement = native.prepare(sql);
			statement->bind(0, models::environment_row_id);
			if (!statement->step())
			{
				return std::nullopt;
			}
			return statement->get_string(0);
		}

		// The tables a schema holds, schemata's own bookkeeping left out: one catalog statement. Throws on failure.
		std::size_t count_tables(schemata::driver::Connection& native, const std::string& schema)
		{
			return schemata::list_tables(native, schema).size();
		}

		// Every recorded migration no file names, a line each: the refusal itself names only the lowest. Never throws.
		void log_missing_migrations(hb::shared::db::connection& shared, const std::string& schema,
		                            const schemata::DirectoryListing& listing)
		{
			try
			{
				for (const schemata::AppliedMigration& lost :
				     schemata::missing_migrations(shared.native(), listing.migrations, listing.superseded, schema))
				{
					log::error("{}:   no file for {} (applied by {}{})", schema, lost.id,
					           lost.applied_by.empty() ? std::string("an unrecorded build") : lost.applied_by,
					           lost.complete ? "" : ", never finished");
				}
			}
			catch (const std::exception& failure)
			{
				log::error("{}:   the recorded migrations cannot be listed: {}", schema, failure.what());
			}
		}

		// Logs a refused migration list with what a person needs to act on it. The origin is the file.
		void log_history_refusal(hb::shared::db::connection& shared, const std::string& schema,
		                         const schemata::migration_history_error& failure,
		                         const schemata::DirectoryListing& listing)
		{
			const std::vector<schemata::Migration>& migrations = listing.migrations;
			const auto found = std::ranges::find(migrations, failure.id(), &schemata::Migration::id);
			const std::string origin = (found != migrations.end()) ? found->origin : std::string("not on disk");
			log::error("{}: data migration {} refused - {} ({})", schema, failure.id(), refusal_name(failure.kind()),
			           origin);
			if (!failure.recorded_checksum().empty() || !failure.current_checksum().empty())
			{
				log::error("{}:   recorded checksum {}, file now {}", schema, failure.recorded_checksum(),
				           failure.current_checksum());
			}
			log::error("{}:   {}", schema, failure.what());
			if (failure.kind() == schemata::MigrationRefusal::missing)
			{
				log_missing_migrations(shared, schema, listing);
			}
		}

		// The migrate() options every startup pass shares; migrate_and_ensure() sets each pass's phase.
		schemata::MigrateOptions migrate_options(const std::string& schema, const schemata::DirectoryListing& listing,
		                                         const std::vector<std::string>& accept_changed_migrations)
		{
			schemata::MigrateOptions options;
			// HB-0879: DEV, one boot; schema.cpp refuses it elsewhere. Schemata refuses an id the schema does not hold,
			// so each schema is handed only the ids its own listing carries.
			for (const std::string& id : accept_changed_migrations)
			{
				const bool held = std::any_of(listing.migrations.begin(), listing.migrations.end(),
				                              [&id](const schemata::Migration& migration) { return migration.id == id; });
				if (held)
				{
					log::warning("database: {} accepts the changed checksum of migration {}", schema, id);
					options.accept_changed.push_back(id);
				}
			}
			options.refuse_missing = true;
			options.known_ids = listing.superseded;
			options.schema = schema;
			options.applied_by = std::string(hb::shared::version_string(hb::shared::component::sql));
			options.lock_timeout_seconds = migrate_lock_timeout_seconds;
			return options;
		}

		// One startup pass's applied migrations, when it applied any.
		void log_pass(const std::string& schema, std::string_view pass, const schemata::MigrateResult& result)
		{
			if (!result.applied.empty())
			{
				log::info("{}: {} {} data migration(s) applied ({}..{}), {} statement(s)", schema, result.applied.size(),
				          pass, result.applied.front(), result.applied.back(), result.statements);
			}
		}

		// What an ensure_schema() pass did, for the log. `fresh` builds list no operations: they are every table.
		void log_ensure(const std::string& schema, const schemata::Model& model, const schemata::EnsureResult& result,
		                bool fresh)
		{
			for (const std::string& notice : result.diff.notices)
			{
				log::warning("{}: {}", schema, notice);
			}
			if (!result.backup_schema.empty())
			{
				const std::vector<const schemata::SchemaOperation*> destructive = result.diff.destructive();
				log::warning("{}: DEV opt-in - copied to schema {}, then applied {} destructive schema change(s):",
				             schema, result.backup_schema, destructive.size());
				for (const schemata::SchemaOperation* operation : destructive)
				{
					log::warning("{}:   {}", schema, operation->description);
				}
			}
			if (result.skipped_by_fingerprint)
			{
				log::debug("{}: schema matches the model (fingerprint unchanged)", schema);
			}
			else if (result.applied == 0)
			{
				log::info("{}: schema matches the model ({} tables)", schema, model.tables().size());
			}
			else
			{
				log::info("{}: schema brought in line with the model - {} statement(s) applied", schema, result.applied);
				if (!fresh)
				{
					for (const schemata::SchemaOperation& operation : result.diff.operations)
					{
						log::info("{}:   {}", schema, operation.description);
					}
				}
			}
		}

		// The DEV opt-in's copy name, <name>__pd_<UTC stamp>; schemata makes the copy (and refuses a name past 64 bytes).
		std::string backup_name(const std::string& schema)
		{
			const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
			return std::format("{}{}{:%Y%m%dt%H%M%Sz}", schema, backup_infix, now);
		}

		// The body of ensure_owned; throws what schemata throws.
		bool ensure_steps(hb::shared::db::connection& shared, schema_kind kind, const std::string& name,
		                  const schemata::DirectoryListing& migrations, destructive_policy policy,
		                  bool reorder_columns, const std::vector<std::string>& accept_changed_migrations)
		{
			schemata::driver::Connection& native = shared.native();
			const schemata::Model& model = model_for(kind);
			const std::string_view channel = hb::shared::channel_name();

			// 1. create, or re-default.
			const schemata::EnsureDatabaseResult database = schemata::ensure_database(native, name, schema_collation);
			if (database.created)
			{
				log::info("{}: schema created ({})", name, schema_collation);
			}
			if (database.default_changed)
			{
				log::warning("{}: schema default collation changed to {}", name, schema_collation);
			}

			// 2. the stamp, BEFORE any write: names are the same in every channel, so only the stamp keeps a build off
			// another channel's schema. A mismatch, or tables with no stamp, is refused; an empty schema is built as new.
			bool fresh = database.created;
			if (!fresh)
			{
				const std::optional<std::string> stamped =
					schemata::table_exists(native, models::environment_table, name) ? read_channel(native, name)
				                                                                    : std::nullopt;
				if (stamped.has_value() && *stamped != channel)
				{
					log::error("{}: this schema is stamped for a {} build and this is a {} build - refused, nothing "
					           "written",
					           name, *stamped, channel);
					return false;
				}
				if (!stamped.has_value())
				{
					const std::size_t tables = count_tables(native, name);
					if (tables > 0)
					{
						log::error("{}: this schema has {} table(s) and no {} stamp, so which channel built it is "
						           "unknown - refused, nothing written. Drop it if it is this {} server's to rebuild",
						           name, tables, models::environment_table, channel);
						return false;
					}
					log::warning("{}: the schema exists but is empty - building it as new", name);
					fresh = true;
				}
			}

			const schemata::SchemaBindings bindings = bindings_for(shared, kind);

			// 3. one phased startup (R46): before_schema, the schema, after_columns (and the schema again when it held
			// a constraint back for the backfill), the stamp, after_schema, and the post-seed pass when a key waited.
			// The DEV opt-in reads the live schema whatever the fingerprint says, lets destructive changes through,
			// and has schemata copy the schema inside its lock before the first of them.
			schemata::StartupOptions startup;
			startup.migrate = migrate_options(name, migrations, accept_changed_migrations);
			startup.schema.schema_bindings = bindings;
			startup.schema.schema = name;
			startup.schema.validation = models::model_rules;
			startup.schema.reorder_columns = reorder_columns;
			if (policy == destructive_policy::allow_dev_only && !fresh)
			{
				startup.schema.allow_destructive = true;
				startup.schema.ignore_fingerprint = true;
				startup.schema.backup_schema = backup_name(name);
			}
			// The stamp, once every model table exists and before any seed: outside a transaction, as the hook runs.
			startup.before_seed = [&](schemata::driver::Connection&, const schemata::EnsureResult&)
			{
				shared.attach(kind, model);
				if (read_channel(native, name).has_value())
				{
					return;
				}
				const hb::shared::db::fields stamp{
					{"id", models::environment_row_id},
					{"channel", std::string(channel)},
					{"created_at", unix_now()},
				};
				if (shared.view(kind).insert(std::string(models::environment_table), stamp) < 0)
				{
					throw std::runtime_error(std::format("cannot stamp the schema for the {} channel", channel));
				}
			};

			const auto started = std::chrono::steady_clock::now();
			const schemata::StartupResult result =
				schemata::migrate_and_ensure(native, migrations.migrations, model, startup);
			log_pass(name, "before_schema", result.before);
			log_ensure(name, model, result.schema, fresh);
			log_pass(name, "after_columns", result.columns);
			if (result.post_columns.has_value())
			{
				log::info("{}: post-backfill pass - {} statement(s) applied", name, result.post_columns->applied);
			}
			log_pass(name, "after_schema", result.after);
			if (result.post_seed.has_value())
			{
				for (const schemata::DeferredForeignKey& key : result.schema.deferred_foreign_keys)
				{
					log::info("{}: added foreign key {} ({} -> {}) after the seed", name, key.name, key.table,
					          key.referenced_table);
				}
				log::info("{}: post-seed pass - {} statement(s) applied", name, result.post_seed->applied);
			}
			hb::shared::db::database& view = shared.view(kind);
			log::debug("{}: startup took {:.1f}s", name, seconds_since(started));

			log::info("{}: ready ({}, model {}, {} data migration(s) recorded)", name, channel,
			          model.fingerprint(native.dialect()), view.applied_data_migrations().size());
			return true;
		}

		probe_result look(hb::shared::db::connection& shared, schema_kind kind,
		                  const schemata::DirectoryListing& listing)
		{
			probe_result result;
			try
			{
				schemata::driver::Connection& native = shared.native();
				const std::string& name = shared.schema_name(kind);
				if (!schemata::schema_exists(native, name))
				{
					result.state = readiness::absent;
					return result;
				}
				if (!schemata::table_exists(native, models::environment_table, name))
				{
					result.state = readiness::building;
					result.detail = "no environment stamp yet";
					return result;
				}
				const std::optional<std::string> stamped = read_channel(native, name);
				if (!stamped.has_value())
				{
					result.state = readiness::building;
					result.detail = "no environment stamp yet";
					return result;
				}
				if (*stamped != hb::shared::channel_name())
				{
					result.state = readiness::wrong_environment;
					result.detail =
						std::format("stamped for a {} build, this is a {} build", *stamped, hb::shared::channel_name());
					return result;
				}
				const std::string recorded = schemata::recorded_fingerprint(native, name);
				const std::string expected = model_for(kind).fingerprint(native.dialect());
				if (recorded.empty())
				{
					result.state = readiness::building;
					result.detail = "no fingerprint recorded yet";
					return result;
				}
				if (recorded != expected)
				{
					result.state = readiness::fingerprint_mismatch;
					result.detail = std::format("recorded {}, this build {}", recorded, expected);
					return result;
				}
				const std::vector<std::string> pending =
					schemata::pending_migrations(native, listing.migrations, name);
				if (!pending.empty())
				{
					result.state = readiness::migrations_pending;
					result.detail = std::format("{} pending, first {}", pending.size(), pending.front());
					return result;
				}
				result.state = readiness::ready;
			}
			catch (const std::exception& failure)
			{
				result.state = readiness::absent;
				result.detail = std::format("probe failed: {}", failure.what());
			}
			return result;
		}
	} // namespace

	bool ensure_owned(hb::shared::db::connection& shared, schema_kind kind, const std::filesystem::path& assets_root,
	                  destructive_policy policy, bool reorder_columns,
	                  const std::vector<std::string>& accept_changed_migrations)
	{
		const std::string& name = shared.schema_name(kind);
		schemata::DirectoryListing migrations;
		if (!collect_data_migrations(assets_root, kind, name, migrations))
		{
			return false;
		}
		try
		{
			return ensure_steps(shared, kind, name, migrations, policy, reorder_columns, accept_changed_migrations);
		}
		catch (const schemata::migration_history_error& failure)
		{
			log_history_refusal(shared, name, failure, migrations);
		}
		catch (const std::exception& failure)
		{
			// The model does not validate, the diff wanted something destructive, a statement failed, the
			// connection went. Schemata's text names the operation or the file.
			log::error("{}: schema refused: {}", name, failure.what());
		}
		return false;
	}

	bool apply_pending_data_migrations(hb::shared::db::connection& shared, schema_kind kind,
	                                   const std::filesystem::path& assets_root, std::string& report, std::size_t* applied_count)
	{
		report.clear();
		if (applied_count != nullptr)
		{
			*applied_count = 0;
		}
		const std::string& name = shared.schema_name(kind);
		schemata::DirectoryListing migrations;
		if (!collect_data_migrations(assets_root, kind, name, migrations))
		{
			report = "restart required: the data migrations cannot be read";
			return false;
		}
		try
		{
			// Anything but "only data migrations pending" means a schema pass or a refusal is due: a restart's job.
			const probe_result state = look(shared, kind, migrations);
			if (state.state == readiness::ready)
			{
				report = "no data migration pending";
				return true;
			}
			if (state.state != readiness::migrations_pending)
			{
				report = std::format("restart required: {}", describe(state));
				return false;
			}
			schemata::driver::Connection& native = shared.native();
			const std::vector<std::string> pending = schemata::pending_migrations(native, migrations.migrations, name);
			for (const schemata::Migration& migration : migrations.migrations)
			{
				// before_schema and after_columns run around a schema pass: a restart's job.
				if (migration.phase != schemata::MigrationPhase::after_schema &&
				    std::ranges::find(pending, migration.id) != pending.end())
				{
					report = std::format("restart required: {} runs around the schema pass", migration.id);
					return false;
				}
			}

			const std::vector<std::string> no_accepted_changes{}; // the live path never accepts a changed checksum
			schemata::MigrateOptions options = migrate_options(name, migrations, no_accepted_changes);
			options.phase = schemata::MigrationPhase::after_schema;
			const schemata::MigrateResult result = schemata::migrate(native, migrations.migrations, options);
			for (const std::string& id : result.applied)
			{
				report += report.empty() ? id : std::format(", {}", id);
			}
			report = std::format("applied {} data migration(s): {}", result.applied.size(), report);
			if (applied_count != nullptr)
			{
				*applied_count = result.applied.size();
			}
			log::info("{}: {}", name, report);
			return true;
		}
		catch (const schemata::migration_history_error& failure)
		{
			log_history_refusal(shared, name, failure, migrations);
			report = std::format("restart required: data migration {} refused - {}", failure.id(),
			                     refusal_name(failure.kind()));
		}
		catch (const std::exception& failure)
		{
			log::error("{}: data migration pass failed: {}", name, failure.what());
			report = std::format("restart required: {}", failure.what());
		}
		return false;
	}

	bool wait_for(hb::shared::db::connection& shared, schema_kind kind, const std::filesystem::path& assets_root,
	              std::string_view owner)
	{
		const std::string& name = shared.schema_name(kind);
		const std::chrono::seconds limit = shared.config().ready_wait;
		schemata::DirectoryListing migrations;
		if (!collect_data_migrations(assets_root, kind, name, migrations))
		{
			return false;
		}

		const auto started = std::chrono::steady_clock::now();
		auto last_progress = started;
		probe_result result = look(shared, kind, migrations);
		if (result.state != readiness::ready && result.state != readiness::wrong_environment)
		{
			log::info("waiting up to {}s for schema '{}' ({} ensures it)", limit.count(), name, owner);
		}
		while (true)
		{
			if (result.state == readiness::ready)
			{
				shared.attach(kind, model_for(kind));
				log::info("schema '{}' ready after {:.1f}s", name, seconds_since(started));
				return true;
			}
			if (result.state == readiness::wrong_environment)
			{
				log::error("schema '{}' {} - refusing to start", name, describe(result));
				return false;
			}
			const auto now = std::chrono::steady_clock::now();
			if (now - started >= limit)
			{
				log::error("schema '{}' not ready after {}s ({}) - is {} running against the same MySQL server? "
				           "refusing to start",
				           name, limit.count(), describe(result), owner);
				return false;
			}
			if (now - last_progress >= progress_interval)
			{
				log::info("still waiting for '{}' ({}): {}", name, owner, describe(result));
				last_progress = now;
			}
			std::this_thread::sleep_for(poll_interval);
			result = look(shared, kind, migrations);
		}
	}

	bool attach_checked(hb::shared::db::connection& secondary, schema_kind kind)
	{
		const std::string& name = secondary.schema_name(kind);
		const std::string_view channel = hb::shared::channel_name();
		try
		{
			schemata::driver::Connection& native = secondary.native();
			if (!schemata::schema_exists(native, name) ||
			    !schemata::table_exists(native, models::environment_table, name))
			{
				log::error("{}: not ensured yet (no schema or no environment stamp) - a second connection only "
				           "attaches a schema the first one ensured",
				           name);
				return false;
			}
			const std::optional<std::string> stamped = read_channel(native, name);
			if (!stamped.has_value() || *stamped != channel)
			{
				log::error("{}: stamped for '{}', this is a {} build - refused, nothing attached", name,
				           stamped.value_or(std::string("nothing")), channel);
				return false;
			}
			const std::string recorded = schemata::recorded_fingerprint(native, name);
			const std::string expected = model_for(kind).fingerprint(native.dialect());
			if (recorded != expected)
			{
				log::error("{}: records model {}, this build is {} - refused, nothing attached", name,
				           recorded.empty() ? std::string("(none)") : recorded, expected);
				return false;
			}
		}
		catch (const std::exception& failure)
		{
			log::error("{}: cannot check the schema before attaching it: {}", name, failure.what());
			return false;
		}
		secondary.attach(kind, model_for(kind));
		return true;
	}

	probe_result look_at(hb::shared::db::connection& shared, schema_kind kind, const std::filesystem::path& assets_root)
	{
		schemata::DirectoryListing migrations;
		if (!collect_data_migrations(assets_root, kind, shared.schema_name(kind), migrations))
		{
			return probe_result{readiness::absent, "its data migrations cannot be read"};
		}
		return look(shared, kind, migrations);
	}

} // namespace hb::shared::schema
