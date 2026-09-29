#include "schema/schema.h"

#include "schema/ensure.h"
#include "schema/models/models.h"
#include "shared/util/log.h"
#include "shared/util/version.h"

#include <schemata/model/model.h>

namespace hb::shared::schema
{
	namespace
	{
		using hb::shared::db::schema_kind;

		constexpr std::string_view login_server = "the login server";
		constexpr std::string_view world_server = "the world server";

		// Step 0 of every ensure (C2 sect. 1.3): the opt-in exists for a developer's own schemas, and a TEST
		// or PROD build carrying it is a mistake to stop, before a single statement.
		bool policy_admitted(destructive_policy policy)
		{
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
		if (!connection_ready(shared) || !policy_admitted(options.policy))
		{
			return false;
		}
		if (!ensure_owned(shared, schema_kind::world, options.assets_dir, options.policy))
		{
			return false;
		}
		if (options.world_only)
		{
			return true;
		}
		return wait_for(shared, schema_kind::player, options.assets_dir, login_server) &&
		       ensure_owned(shared, schema_kind::gamedata, options.assets_dir, options.policy);
	}

	bool ensure_login_side(hb::shared::db::connection& shared, const side_options& options)
	{
		if (!connection_ready(shared) || !policy_admitted(options.policy))
		{
			return false;
		}
		return wait_for(shared, schema_kind::world, options.assets_dir, world_server) &&
		       ensure_owned(shared, schema_kind::player, options.assets_dir, options.policy) &&
		       wait_for(shared, schema_kind::gamedata, options.assets_dir, world_server);
	}

	bool attach_ensured(hb::shared::db::connection& secondary)
	{
		if (!connection_ready(secondary))
		{
			return false;
		}
		// The keys' order, as the ensure: world, then player, then gamedata.
		return attach_checked(secondary, schema_kind::world) && attach_checked(secondary, schema_kind::player) &&
		       attach_checked(secondary, schema_kind::gamedata);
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
		}
		return models::world_model();
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<std::string> mysql_model_problems()
	{
		std::vector<std::string> problems;
		for (const schema_kind kind : {schema_kind::world, schema_kind::player, schema_kind::gamedata})
		{
			for (const std::string& problem : model_for(kind).validate(schemata::Dialect::mysql))
			{
				problems.push_back(std::string(hb::shared::db::database_key(kind)) + ": " + problem);
			}
		}
		return problems;
	}
#endif

} // namespace hb::shared::schema
