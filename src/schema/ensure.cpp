#include "schema/ensure.h"

#include "schema/data_migrations.h"
#include "schema/models/models.h"
#include "shared/db/database.h"
#include "shared/util/log.h"
#include "shared/util/version.h"

#include <schemata/core/error.h>
#include <schemata/core/identifier.h>
#include <schemata/driver/driver.h>
#include <schemata/schema/differ.h>
#include <schemata/schema/manage.h>
#include <schemata/schema/migrate.h>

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
	namespace
	{
		using hb::shared::db::schema_kind;

		constexpr schemata::Dialect dialect = schemata::Dialect::mysql;

		// Every schema's default collation (P4 brief): binary, as each model's table default.
		constexpr std::string_view schema_collation = models::mysql_binary_collation;

		// How long a migrate() waits for another process already migrating the same schema.
		constexpr int migrate_lock_timeout_seconds = 30;

		// The destructive opt-in's copy: <name>__pd_<UTC stamp>, lowercase for lower_case_table_names = 1.
		constexpr std::string_view backup_infix = "__pd_";
		constexpr std::size_t schema_name_max_length = 64;

		// How often a waiting server looks again, and how often it says it is still waiting.
		constexpr std::chrono::seconds poll_interval{1};
		constexpr std::chrono::seconds progress_interval{10};

		std::string quote_name(std::string_view name)
		{
			return schemata::quote_identifier(name, dialect);
		}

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

		// The base tables a schema holds. Throws on failure.
		std::int64_t count_tables(schemata::driver::Connection& native, const std::string& schema)
		{
			const std::unique_ptr<schemata::driver::Statement> statement = native.prepare(
				"SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = ? AND TABLE_TYPE = 'BASE TABLE'");
			statement->bind(0, std::string_view(schema));
			return statement->step() ? statement->get_int64(0) : 0;
		}

		// Logs a refused migration list with what a person needs to act on it. The origin is the file.
		void log_history_refusal(const std::string& schema, const schemata::migration_history_error& failure,
		                         const std::vector<schemata::Migration>& migrations)
		{
			const auto found = std::ranges::find(migrations, failure.id(), &schemata::Migration::id);
			const std::string origin = (found != migrations.end()) ? found->origin : std::string("(not on disk)");
			log::error("{}: data migration {} refused - {} ({})", schema, failure.id(), refusal_name(failure.kind()),
			           origin);
			if (!failure.recorded_checksum().empty() || !failure.current_checksum().empty())
			{
				log::error("{}:   recorded checksum {}, file now {}", schema, failure.recorded_checksum(),
				           failure.current_checksum());
			}
			log::error("{}:   {}", schema, failure.what());
		}

		// One migrate() pass of `phase`. Throws what schemata throws.
		void run_migrations(schemata::driver::Connection& native, const std::string& schema,
		                    const std::vector<schemata::Migration>& migrations, schemata::MigrationPhase phase)
		{
			if (migrations.empty())
			{
				return;
			}
			schemata::MigrateOptions options;
			options.schema = schema;
			options.phase = phase;
			options.applied_by = std::string(hb::shared::version_string(hb::shared::component::sql));
			options.lock_timeout_seconds = migrate_lock_timeout_seconds;

			const auto started = std::chrono::steady_clock::now();
			const schemata::MigrateResult result = schemata::migrate(native, migrations, options);
			for (const std::string& id : result.inert)
			{
				log::info("{}: data migration {} recorded without running (a new schema has no rows to carry)",
				          schema, id);
			}
			for (const std::string& id : result.applied)
			{
				log::info("{}: applied data migration {}", schema, id);
			}
			if (!result.applied.empty())
			{
				log::info("{}: {} data migration(s) applied, {} statement(s), in {:.1f}s", schema,
				          result.applied.size(), result.statements, seconds_since(started));
			}
		}

		// The DEV opt-in's copy of a schema before a destructive change: every base table, rows and all,
		// into <name>__pd_<stamp>. CREATE TABLE ... LIKE carries no foreign keys, so the copy's tables fill
		// in any order. Backup policy, not schema management: raw SQL, and only here (C2 Q5). Throws.
		std::string copy_before_destructive(schemata::driver::Connection& native, const std::string& schema)
		{
			const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
			const std::string copy = std::format("{}{}{:%Y%m%dt%H%M%Sz}", schema, backup_infix, now);
			if (copy.size() > schema_name_max_length)
			{
				throw std::runtime_error(std::format(
					"the backup name {} is longer than {} bytes - shorten the schema name", copy, schema_name_max_length));
			}
			schemata::ensure_database(native, copy, schema_collation);

			std::vector<std::string> tables;
			{
				const std::unique_ptr<schemata::driver::Statement> list =
					native.prepare("SELECT TABLE_NAME FROM information_schema.TABLES WHERE TABLE_SCHEMA = ? AND "
				                   "TABLE_TYPE = 'BASE TABLE' ORDER BY TABLE_NAME");
				list->bind(0, std::string_view(schema));
				while (list->step())
				{
					tables.push_back(list->get_string(0));
				}
			}
			for (const std::string& table : tables)
			{
				native.execute(std::format("CREATE TABLE {}.{} LIKE {}.{}", quote_name(copy), quote_name(table), quote_name(schema),
				                           quote_name(table)));
				native.execute(std::format("INSERT INTO {}.{} SELECT * FROM {}.{}", quote_name(copy), quote_name(table),
				                           quote_name(schema), quote_name(table)));
			}
			return copy;
		}

		// The one synthetic schema_migrations row a schema built from the model carries (database.h,
		// migration_table), written only when the table is empty.
		bool record_baseline(hb::shared::db::database& view, schema_kind kind)
		{
			const std::string table(hb::shared::db::migration_table);
			const std::int64_t recorded = view.count(table, {});
			if (recorded < 0)
			{
				return false;
			}
			if (recorded > 0)
			{
				return true;
			}
			const int baseline = legacy_schema_baseline(kind);
			const hb::shared::db::fields row{
				{"version", static_cast<std::int64_t>(baseline)},
				{"release_version", std::string(hb::shared::release_version(hb::shared::component::sql))},
				{"description", std::string(hb::shared::db::baseline_description)},
				{"checksum", content_checksum(model_for(kind).fingerprint())},
				{"applied_at", unix_now()},
				{"applied_by_build", std::string(hb::shared::version_string(hb::shared::component::sql))},
				{"backfilled", std::int64_t{1}},
			};
			if (view.insert(table, row) < 0)
			{
				log::error("{}: cannot record the code-first baseline (legacy schema {})", view.schema_name(), baseline);
				return false;
			}
			log::info("{}: built from the model - recorded legacy schema baseline {}", view.schema_name(), baseline);
			return true;
		}

		// The body of ensure_owned; throws what schemata throws.
		bool ensure_steps(hb::shared::db::connection& shared, schema_kind kind, const std::string& name,
		                  const std::vector<schemata::Migration>& migrations, destructive_policy policy)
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

			// 2. the stamp, BEFORE any write or migrate. The names are the same in every channel, so the stamp
			// is the only thing that keeps a build off another channel's schema: a mismatch is refused, and so
			// is a schema with tables and no stamp - it is never adopted. An EMPTY schema holds nothing to
			// adopt, and is built as if it had just been created.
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
					const std::int64_t tables = count_tables(native, name);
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

			// 3. DEV opt-in: read the drift, and copy the schema before anything destructive lands.
			bool allow_destructive = false;
			bool drifted = false;
			if (policy == destructive_policy::allow_dev_only && !fresh)
			{
				const schemata::SchemaDiff drift = schemata::verify_schema(native, model, bindings, name);
				drifted = !drift.empty();
				if (drift.has_destructive())
				{
					const std::vector<const schemata::SchemaOperation*> destructive = drift.destructive();
					log::warning("{}: DEV opt-in - {} destructive schema change(s) will be applied:", name,
					             destructive.size());
					for (const schemata::SchemaOperation* operation : destructive)
					{
						log::warning("{}:   {}", name, operation->description);
					}
					const std::string copy = copy_before_destructive(native, name);
					log::warning("{}: copied before the destructive change to schema {}", name, copy);
					allow_destructive = true;
				}
			}

			// 4. carry existing rows into the shape the model is about to take.
			run_migrations(native, name, migrations, schemata::MigrationPhase::before_schema);

			// 5. the schema itself.
			schemata::DiffOptions options;
			options.allow_destructive = allow_destructive;
			options.ignore_fingerprint = drifted;
			options.schema_bindings = bindings;
			options.schema = name;
			const schemata::EnsureResult result = schemata::ensure_schema(native, model, options);
			if (result.skipped_by_fingerprint)
			{
				log::debug("{}: schema matches the model (fingerprint unchanged)", name);
			}
			else if (result.applied == 0)
			{
				log::info("{}: schema matches the model ({} tables)", name, model.tables().size());
			}
			else
			{
				log::info("{}: schema brought in line with the model - {} statement(s) applied", name, result.applied);
				for (const schemata::SchemaOperation& operation : result.diff.operations)
				{
					log::info("{}:   {}", name, operation.description);
				}
			}

			// 6. the stamp, once the table exists.
			shared.attach(kind, model);
			hb::shared::db::database& view = shared.view(kind);
			if (!read_channel(native, name).has_value())
			{
				const hb::shared::db::fields stamp{
					{"id", models::environment_row_id},
					{"channel", std::string(channel)},
					{"created_at", unix_now()},
				};
				if (view.insert(std::string(models::environment_table), stamp) < 0)
				{
					log::error("{}: cannot stamp the schema for the {} channel", name, channel);
					return false;
				}
				log::info("{}: stamped for the {} channel", name, channel);
			}

			// 7. the legacy baseline row.
			if (!record_baseline(view, kind))
			{
				return false;
			}

			// 8. seeds and backfills.
			run_migrations(native, name, migrations, schemata::MigrationPhase::after_schema);

			log::info("{}: ready ({}, model {}, {} data migration(s) recorded)", name, channel, model.fingerprint(),
			          view.applied_data_migrations().size());
			return true;
		}

		probe_result look(hb::shared::db::connection& shared, schema_kind kind,
		                  const std::vector<schemata::Migration>& migrations)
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
				const std::string expected = model_for(kind).fingerprint();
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
				const std::vector<std::string> pending = schemata::pending_migrations(native, migrations, name);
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
	                  destructive_policy policy)
	{
		const std::string& name = shared.schema_name(kind);
		std::vector<schemata::Migration> migrations;
		if (!collect_data_migrations(assets_root, kind, name, migrations))
		{
			return false;
		}
		try
		{
			return ensure_steps(shared, kind, name, migrations, policy);
		}
		catch (const schemata::migration_history_error& failure)
		{
			log_history_refusal(name, failure, migrations);
		}
		catch (const std::exception& failure)
		{
			// The model does not validate, the diff wanted something destructive, a statement failed, the
			// connection went. Schemata's text names the operation or the file.
			log::error("{}: schema refused: {}", name, failure.what());
		}
		return false;
	}

	bool wait_for(hb::shared::db::connection& shared, schema_kind kind, const std::filesystem::path& assets_root,
	              std::string_view owner)
	{
		const std::string& name = shared.schema_name(kind);
		const std::chrono::seconds limit = shared.config().ready_wait;
		std::vector<schemata::Migration> migrations;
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
			const std::string expected = model_for(kind).fingerprint();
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
		log::info("{}: attached on the '{}' connection (checked, not ensured)", name, secondary.name());
		return true;
	}

	probe_result look_at(hb::shared::db::connection& shared, schema_kind kind, const std::filesystem::path& assets_root)
	{
		std::vector<schemata::Migration> migrations;
		if (!collect_data_migrations(assets_root, kind, shared.schema_name(kind), migrations))
		{
			return probe_result{readiness::absent, "its data migrations cannot be read"};
		}
		return look(shared, kind, migrations);
	}

} // namespace hb::shared::schema
