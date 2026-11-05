#include "schema/schema.h"

#include "schema/ensure.h"
#include "schema/models/models.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"
#include "shared/util/version.h"

#include <schemata/driver/driver.h>
#include <schemata/model/model.h>

#include <chrono>
#include <cstdint>
#include <format>
#include <latch>
#include <memory>
#include <string>
#include <thread>

namespace hb::shared::schema
{
	// The file-local helpers of a free-function file: no class to hold them.
	namespace
	{
		using hb::shared::db::schema_kind;

#ifdef DEF_CLAUDE_TESTING
		// One side of the probe on its own connection (a connection belongs to the thread that opens it): hold `own`,
		// wait for the other side to hold its row, then reach for `other`. The guard rolls back, so nothing changes.
		deadlock_side run_deadlock_side(const hb::shared::db::database_config& config, const hb::shared::db::where& own,
		                                const hb::shared::db::fields& own_value, const hb::shared::db::where& other,
		                                const hb::shared::db::fields& other_value, std::latch& both_hold)
		{
			using hb::shared::db::database;
			deadlock_side side;
			hb::shared::db::connection probe;
			if (!probe.open(config, deadlock_probe_name))
			{
				both_hold.count_down();
				return side;
			}
			probe.attach(schema_kind::world, model_for(schema_kind::world));
			database& world = probe.view(schema_kind::world);
			const std::string table(deadlock_table);
			database::transaction guard(world);
			side.held = world.update(table, own_value, own) >= 0;
			both_hold.arrive_and_wait();
			if (side.held)
			{
				world.update(table, other_value, other);
				side.kind = probe.last_failure().kind;
			}
			return side;
		}

		// Two guards cross-update two rows: InnoDB ends one as the deadlock victim (1213), and the facade must call that
		// retryable (schemata::database_error::retryable, HB-0224) while the other side goes through.
		void check_deadlock_retryable(const hb::shared::db::database_config& config,
		                              hb::shared::util::self_test_checks& check)
		{
			using hb::shared::db::failure_kind;
			hb::shared::db::connection reader;
			if (!reader.open(config, deadlock_probe_name))
			{
				check(false, "deadlock probe: a connection opens");
				return;
			}
			reader.attach(schema_kind::world, model_for(schema_kind::world));
			const std::string column(deadlock_column);
			const hb::shared::db::row_set rows = reader.view(schema_kind::world)
			                                          .select_rows(std::string(deadlock_table), {"id", column}, {},
			                                                       deadlock_rows);
			if (rows.size() < static_cast<std::size_t>(deadlock_rows))
			{
				check(false, "deadlock probe: the world table holds two rows to lock");
				return;
			}
			const hb::shared::db::where row_a{{"id", rows[0].int64(0)}};
			const hb::shared::db::where row_b{{"id", rows[1].int64(0)}};
			const hb::shared::db::fields value_a{{column, rows[0].text(1)}};
			const hb::shared::db::fields value_b{{column, rows[1].text(1)}};

			std::latch both_hold(deadlock_parties);
			deadlock_side second;
			std::thread other([&]() { second = run_deadlock_side(config, row_b, value_b, row_a, value_a, both_hold); });
			const deadlock_side first = run_deadlock_side(config, row_a, value_a, row_b, value_b, both_hold);
			other.join();

			check(first.held && second.held, "deadlock probe: each side holds its first row");
			const bool one_victim = (first.kind == failure_kind::retryable && second.kind == failure_kind::none) ||
			                        (second.kind == failure_kind::retryable && first.kind == failure_kind::none);
			check(one_victim, std::format("deadlock probe: the victim is retryable, the other side goes through ({}, {})",
			                              hb::shared::db::failure_kind_name(first.kind),
			                              hb::shared::db::failure_kind_name(second.kind)));
		}

		// The server's id for `live`'s session. Test scaffolding: a failed begin needs a killed session.
		std::int64_t session_id(schemata::driver::Connection& live)
		{
			const std::unique_ptr<schemata::driver::Statement> statement = live.prepare("SELECT CONNECTION_ID()");
			return statement->step() ? statement->get_int64(0) : 0;
		}

		// Kills session `id` from `killer`, then waits until the server no longer lists it. True once gone.
		bool kill_session(schemata::driver::Connection& killer, std::int64_t id)
		{
			killer.execute(std::format("KILL CONNECTION {}", id));
			const auto deadline = std::chrono::steady_clock::now() + kill_settle_limit;
			while (std::chrono::steady_clock::now() < deadline)
			{
				const std::unique_ptr<schemata::driver::Statement> listed =
					killer.prepare("SELECT COUNT(*) FROM information_schema.PROCESSLIST WHERE ID = ?");
				listed->bind(0, id);
				if (listed->step() && listed->get_int64(0) == 0)
				{
					return true;
				}
				std::this_thread::sleep_for(kill_settle_poll);
			}
			return false;
		}
#endif

		// Step 0 of every ensure (C2 sect. 1.3): the opt-in exists for a developer's own schemas, and a TEST
		// or PROD build carrying it is a mistake to stop, before a single statement.
		bool policy_admitted(destructive_policy policy, const std::vector<std::string>& accept_changed_migrations)
		{
			if (!accept_changed_migrations.empty() && hb::shared::channel() != hb::shared::build_channel::dev)
			{
				log::error("database: --accept-changed-migration is a DEV-only opt-in and this is a {} build - refused",
				           hb::shared::channel_name());
				return false;
			}
			if (!accept_changed_migrations.empty())
			{
				// MigrateResult carries no list of the re-recorded ids; ensure_owned logs each id it hands to a schema.
				log::warning("database: this boot accepts the changed checksum of {} named completed migration(s) and "
				             "re-records them without re-running (--accept-changed-migration, HB-0879); use it for one "
				             "boot only",
				             accept_changed_migrations.size());
			}
			if (policy == destructive_policy::allow_dev_only && hb::shared::channel() != hb::shared::build_channel::dev)
			{
				log::error("database: destructive schema changes are a DEV-only opt-in and this is a {} build - "
				           "refused",
				           hb::shared::channel_name());
				return false;
			}
			if (policy == destructive_policy::allow_dev_only)
			{
				log::warning("database: started with the DEV destructive-schema opt-in");
			}
			return true;
		}

		bool connection_ready(const hb::shared::db::connection& shared)
		{
			if (!shared.is_open())
			{
				log::error("database: the schemas cannot be ensured on a closed connection");
				return false;
			}
			return true;
		}
	} // namespace

	bool ensure_world_side(hb::shared::db::connection& shared, const side_options& options)
	{
		if (!connection_ready(shared) || !policy_admitted(options.policy, options.accept_changed_migrations))
		{
			return false;
		}
		if (!ensure_owned(shared, schema_kind::world, options.assets_dir, options.policy, options.reorder_columns,
		                  options.accept_changed_migrations))
		{
			return false;
		}
		if (options.world_only)
		{
			return true;
		}
		return wait_for(shared, schema_kind::player, options.assets_dir, login_server_owner) &&
		       ensure_owned(shared, schema_kind::gamedata, options.assets_dir, options.policy, options.reorder_columns,
		                    options.accept_changed_migrations) &&
		       ensure_owned(shared, schema_kind::logistics, options.assets_dir, options.policy, options.reorder_columns,
		                    options.accept_changed_migrations);
	}

	bool ensure_login_side(hb::shared::db::connection& shared, const side_options& options)
	{
		if (!connection_ready(shared) || !policy_admitted(options.policy, options.accept_changed_migrations))
		{
			return false;
		}
		return wait_for(shared, schema_kind::world, options.assets_dir, world_server_owner) &&
		       ensure_owned(shared, schema_kind::player, options.assets_dir, options.policy, options.reorder_columns,
		                    options.accept_changed_migrations) &&
		       wait_for(shared, schema_kind::gamedata, options.assets_dir, world_server_owner) &&
		       wait_for(shared, schema_kind::logistics, options.assets_dir, world_server_owner);
	}

	bool attach_ensured(hb::shared::db::connection& secondary)
	{
		if (!connection_ready(secondary))
		{
			return false;
		}
		// The keys' order, as the ensure: world, then player, then gamedata, then logistics (which points at none).
		return attach_checked(secondary, schema_kind::world) && attach_checked(secondary, schema_kind::player) &&
		       attach_checked(secondary, schema_kind::gamedata) && attach_checked(secondary, schema_kind::logistics);
	}

	readiness probe(hb::shared::db::connection& shared, schema_kind kind, const std::filesystem::path& assets_dir)
	{
		return look_at(shared, kind, assets_dir).state;
	}

	const schemata::Model& model_for(schema_kind kind)
	{
		switch (kind)
		{
		case schema_kind::world:
			return models::world_model();
		case schema_kind::gamedata:
			return models::gamedata_model();
		case schema_kind::player:
			return models::player_model();
		case schema_kind::logistics:
			return models::logistics_model();
		}
		return models::world_model();
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<std::string> mysql_model_problems()
	{
		std::vector<std::string> problems;
		for (const schema_kind kind : {schema_kind::world, schema_kind::player, schema_kind::gamedata, schema_kind::logistics})
		{
			for (const std::string& problem : model_for(kind).validate(schemata::Dialect::mysql, models::model_rules))
			{
				problems.push_back(std::string(hb::shared::db::database_key(kind)) + ": " + problem);
			}
		}
		return problems;
	}

	bool self_test_failed_begin(hb::shared::db::connection& shared)
	{
		using hb::shared::db::database;
		using hb::shared::db::failure_kind;
		hb::shared::util::self_test_checks check;
		const std::string stamp_table(models::environment_table);

		hb::shared::db::connection probe;
		if (!probe.open(shared.config(), guard_probe_name))
		{
			check(false, "transaction guard: a second connection opens");
			return check.ok();
		}
		probe.attach(schema_kind::world, model_for(schema_kind::world));
		database& world = probe.view(schema_kind::world);

		{
			database::transaction outer(world);
			{
				database::transaction inner(world);
				check(!inner.commit(), "transaction guard: a nested guard is refused");
			}
			check(world.count(stamp_table, {}) == 1 && outer.commit(),
			      "transaction guard: the outer guard outlives a refused nested one and commits");
		}

		check_deadlock_retryable(shared.config(), check);

		bool killed = false;
		try
		{
			killed = kill_session(shared.native(), session_id(probe.native()));
		}
		catch (const std::exception& failure)
		{
			log::error("transaction guard self-test: cannot kill the probe session: {}", failure.what());
		}
		check(killed, "transaction guard: the probe session is killed");
		if (!killed)
		{
			return check.ok();
		}

		{
			database::transaction guard(world);
			check(probe.last_failure().kind != failure_kind::none,
			      "transaction guard: a begin on a killed session fails");
			const std::int64_t inside = world.count(stamp_table, {});
			check(inside == -1 && probe.last_failure().message.starts_with(never_began_prefix),
			      "transaction guard: a statement under a failed begin is refused, not autocommitted");
			check(!guard.commit(), "transaction guard: commit() after a failed begin is false");
		}
		check(world.count(stamp_table, {}) == 1, "transaction guard: the connection serves again once the guard goes");
		return check.ok();
	}
#endif

} // namespace hb::shared::schema
