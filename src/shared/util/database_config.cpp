#include "shared/util/database_config.h"

#include "shared/db/schemas.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <format>
#include <limits>
#include <map>
#include <utility>

namespace hb::shared::config
{

	// read_database_config's readers and rules: this file implements free functions only.
	namespace
	{

		// The channel the RULES run for, which the self-test sets apart from the build's own.
		std::string_view channel_label(hb::shared::build_channel channel)
		{
			switch (channel)
			{
			case hb::shared::build_channel::test:
				return "TEST";
			case hb::shared::build_channel::prod:
				return "PROD";
			case hb::shared::build_channel::dev:
			default:
				return "DEV";
			}
		}

		std::string& schema_slot(hb::shared::db::schema_names& names, hb::shared::db::schema_kind kind)
		{
			switch (kind)
			{
			case hb::shared::db::schema_kind::player:
				return names.player;
			case hb::shared::db::schema_kind::gamedata:
				return names.gamedata;
			case hb::shared::db::schema_kind::logistics:
				return names.logistics;
			case hb::shared::db::schema_kind::world:
			default:
				return names.world;
			}
		}

		bool equals_ignoring_case(std::string_view left, std::string_view right)
		{
			return std::ranges::equal(left, right, [](char a, char b)
			                          { return std::tolower(static_cast<unsigned char>(a)) ==
			                                   std::tolower(static_cast<unsigned char>(b)); });
		}

		// A non-empty json string at `key`, or the refusal naming it.
		std::string read_required_text(const nlohmann::json& block, std::string_view key, std::string& out)
		{
			const auto found = block.find(key);
			if (found == block.end() || !found->is_string() || found->get_ref<const std::string&>().empty())
			{
				return std::format("'{}.{}' must be a non-empty string", database_block_key, key);
			}
			out = found->get<std::string>();
			return {};
		}

		std::string read_port(const nlohmann::json& block, std::uint16_t& out)
		{
			const auto found = block.find(database_port_key);
			if (found == block.end() || !found->is_number_integer())
			{
				return std::format("'{}.{}' must be an integer", database_block_key, database_port_key);
			}
			const std::int64_t port = found->get<std::int64_t>();
			if (port < 1 || port > std::numeric_limits<std::uint16_t>::max())
			{
				return std::format("'{}.{}' {} is outside 1-65535", database_block_key, database_port_key, port);
			}
			out = static_cast<std::uint16_t>(port);
			return {};
		}

		// Exactly world, player, gamedata and logistics, each a non-empty string. The name rules are the facade's guard.
		std::string read_schemas(const nlohmann::json& block, hb::shared::db::schema_names& out)
		{
			const auto found = block.find(database_schemas_key);
			if (found == block.end() || !found->is_object())
			{
				return std::format("'{}.{}' must be an object", database_block_key, database_schemas_key);
			}
			for (const auto& [key, value] : found->items())
			{
				const bool known = std::ranges::any_of(database_schema_kinds, [&key](hb::shared::db::schema_kind kind)
				                                       { return hb::shared::db::database_key(kind) == key; });
				if (!known)
				{
					return std::format("'{}.{}' names an unknown schema '{}'", database_block_key, database_schemas_key,
					                   key);
				}
			}
			for (const hb::shared::db::schema_kind kind : database_schema_kinds)
			{
				const std::string_view key = hb::shared::db::database_key(kind);
				const auto name = found->find(key);
				if (name == found->end() || !name->is_string() || name->get_ref<const std::string&>().empty())
				{
					return std::format("'{}.{}.{}' must be a non-empty string", database_block_key,
					                   database_schemas_key, key);
				}
				schema_slot(out, kind) = name->get<std::string>();
			}
			return {};
		}

		// Optional; absent keeps the facade's default.
		std::string read_ready_wait(const nlohmann::json& block, std::chrono::seconds& out)
		{
			const auto found = block.find(database_ready_wait_key);
			if (found == block.end())
			{
				out = hb::shared::db::default_ready_wait;
				return {};
			}
			if (!found->is_number_integer() || found->get<std::int64_t>() < 1)
			{
				return std::format("'{}.{}' must be a whole number of seconds, at least 1", database_block_key,
				                   database_ready_wait_key);
			}
			out = std::chrono::seconds(found->get<std::int64_t>());
			return {};
		}

		// DEV: the credentials the file names.
		std::string read_file_credentials(const nlohmann::json& block, hb::shared::db::connection_settings& out)
		{
			std::string problem = read_required_text(block, database_user_key, out.user);
			if (!problem.empty())
			{
				return problem;
			}
			const auto password = block.find(database_password_key);
			if (password == block.end() || !password->is_string())
			{
				return std::format("'{}.{}' must be a string", database_block_key, database_password_key);
			}
			out.password = password->get<std::string>();
			return {};
		}

		// TEST / PROD: the environment alone. A key in the file is refused whatever its value, root always.
		std::string read_environment_credentials(const nlohmann::json& block, hb::shared::build_channel channel,
		                                         const environment_reader& read_environment,
		                                         hb::shared::db::connection_settings& out)
		{
			for (const std::string_view key : {database_user_key, database_password_key})
			{
				if (block.contains(key))
				{
					return std::format("'{}.{}' is refused on a {} build - credentials come from {} and {} only",
					                   database_block_key, key, channel_label(channel), database_user_variable,
					                   database_password_variable);
				}
			}
			for (const auto& [variable, slot] : {std::pair{database_user_variable, &out.user},
			                                     std::pair{database_password_variable, &out.password}})
			{
				const std::optional<std::string> value = read_environment(variable);
				if (!value.has_value() || value->empty())
				{
					return std::format("environment variable {} is not set", variable);
				}
				*slot = *value;
			}
			if (equals_ignoring_case(out.user, refused_database_user))
			{
				return std::format("{} names '{}', which a {} build refuses", database_user_variable, out.user,
				                   channel_label(channel));
			}
			return {};
		}

#ifdef DEF_CLAUDE_TESTING
		using fixed_variables = std::map<std::string, std::string, std::less<>>;

		// A stand-in environment holding exactly `values`, for the self-test.
		environment_reader environment_with(fixed_variables values)
		{
			return [values = std::move(values)](std::string_view name) -> std::optional<std::string>
			{
				const auto found = values.find(name);
				if (found == values.end())
				{
					return std::nullopt;
				}
				return found->second;
			};
		}
#endif
	} // namespace

	std::optional<std::string> environment_variable(std::string_view name)
	{
		const std::string key(name);
		// getenv is the portable call; the CRT's _dupenv_s is not
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
		const char* value = std::getenv(key.c_str());
#ifdef _MSC_VER
#pragma warning(pop)
#endif
		if (value == nullptr)
		{
			return std::nullopt;
		}
		return std::string(value);
	}

	nlohmann::json default_database_block(hb::shared::build_channel channel)
	{
		nlohmann::json schemas = nlohmann::json::object();
		for (const hb::shared::db::schema_kind kind : database_schema_kinds)
		{
			const std::string_view key = hb::shared::db::database_key(kind);
			schemas[std::string(key)] = std::format("{}{}", live_schema_prefix, key);
		}
		nlohmann::json block = {
			{database_host_key, default_database_host},
			{database_port_key, default_database_port},
			{database_schemas_key, std::move(schemas)},
			{database_ready_wait_key, hb::shared::db::default_ready_wait.count()},
		};
		if (channel == hb::shared::build_channel::dev)
		{
			block[std::string(database_user_key)] = dev_database_user;
			block[std::string(database_password_key)] = dev_database_password;
		}
		return block;
	}

	std::string read_database_config(const nlohmann::json& config, hb::shared::build_channel channel,
	                                 const environment_reader& read_environment, hb::shared::db::database_config& out)
	{
		const auto found = config.find(database_block_key);
		if (found == config.end() || !found->is_object())
		{
			return std::format("no '{}' block", database_block_key);
		}
		const nlohmann::json& block = *found;

		hb::shared::db::database_config parsed;
		std::string problem = read_required_text(block, database_host_key, parsed.server.host);
		if (problem.empty())
		{
			problem = read_port(block, parsed.server.port);
		}
		if (problem.empty())
		{
			problem = read_schemas(block, parsed.schemas);
		}
		if (problem.empty())
		{
			problem = read_ready_wait(block, parsed.ready_wait);
		}
		if (problem.empty())
		{
			problem = channel == hb::shared::build_channel::dev
			              ? read_file_credentials(block, parsed.server)
			              : read_environment_credentials(block, channel, read_environment, parsed.server);
		}
		if (problem.empty())
		{
			out = std::move(parsed);
		}
		return problem;
	}

	void append_database_keys(std::vector<key_spec>& keys, hb::shared::build_channel channel)
	{
		constexpr double port_low = 1.0;
		constexpr double port_high = 65535.0;
		constexpr double wait_high_seconds = 86400.0;
		const nlohmann::json block = default_database_block(channel);
		const auto add = [&keys, &block](std::string_view name, value_kind kind, std::string_view description) -> key_spec&
		{
			key_spec spec;
			spec.path = std::format("{}.{}", database_block_key, name);
			spec.kind = kind;
			const nlohmann::json* fallback = key_table::value_at(block, name);
			spec.fallback = fallback != nullptr ? *fallback : nlohmann::json{};
			spec.reload = reload_class::restart;
			spec.description = std::string(description);
			keys.push_back(std::move(spec));
			return keys.back();
		};
		add(database_host_key, value_kind::text, "The MySQL server.");
		key_spec& port = add(database_port_key, value_kind::integer, "The MySQL server's port.");
		port.low = port_low;
		port.high = port_high;
		add(database_user_key, value_kind::text, "DEV only; TEST and PROD read HB_DB_USER and refuse it here.");
		add(database_password_key, value_kind::text, "DEV only; TEST and PROD read HB_DB_PASSWORD and refuse it here.")
			.secret = true;
		key_spec& wait = add(database_ready_wait_key, value_kind::integer,
		                     "Longest wait for the other server's schema before giving up.");
		wait.low = 1.0;
		wait.high = wait_high_seconds;
		wait.unit = "seconds";
		for (const hb::shared::db::schema_kind kind : database_schema_kinds)
		{
			const std::string_view schema = hb::shared::db::database_key(kind);
			add(std::format("{}.{}", database_schemas_key, schema), value_kind::text,
			    std::format("The schema holding the {} database.", schema));
		}
	}

	block_note database_block_note()
	{
		return block_note{std::string(database_block_key),
		                  "The MySQL server and the three schemas. Read once at boot."};
	}

	std::optional<hb::shared::db::database_config> load_database_config(const nlohmann::json& config,
	                                                                    std::string_view config_file)
	{
		hb::shared::db::database_config parsed;
		const std::string problem = read_database_config(config, hb::shared::channel(), environment_variable, parsed);
		if (!problem.empty())
		{
			log::error("{}: database settings refused: {} - refusing to start", config_file, problem);
			return std::nullopt;
		}
		// the connection's own line names the server, user and schemas, so only the ready wait is detail here
		log::debug("database: schemas {} / {} / {} / {}, ready wait {}s", parsed.schemas.world,
		           parsed.schemas.player, parsed.schemas.gamedata, parsed.schemas.logistics, parsed.ready_wait.count());
		return parsed;
	}

#ifdef DEF_CLAUDE_TESTING
	bool self_test_database_config()
	{
		hb::shared::util::self_test_checks check;
		using hb::shared::build_channel;

		constexpr std::string_view env_user = "hb_service";
		constexpr std::string_view env_password = "s3cret";
		constexpr std::int64_t custom_wait_seconds = 45;
		constexpr std::int64_t port_too_large = 65536;
		// The SQLite paths block the MySQL switch retired; an older json may still carry it.
		constexpr std::string_view retired_paths_key = "databases";
		constexpr std::string_view retired_world_path = "data/world.db";

		const environment_reader no_environment = environment_with({});
		const environment_reader service_environment = environment_with(
			{{std::string(database_user_variable), std::string(env_user)},
			 {std::string(database_password_variable), std::string(env_password)}});

		const auto config_of = [](nlohmann::json block) { return nlohmann::json{{database_block_key, std::move(block)}}; };
		const auto parses = [](const nlohmann::json& config, build_channel channel, const environment_reader& reader,
		                       hb::shared::db::database_config& out)
		{ return read_database_config(config, channel, reader, out).empty(); };

		// DEV defaults: root/root, the live hb_ names, the facade's wait.
		hb::shared::db::database_config dev;
		const nlohmann::json dev_block = default_database_block(build_channel::dev);
		check(parses(config_of(dev_block), build_channel::dev, no_environment, dev) &&
		          dev.server.host == default_database_host && dev.server.port == default_database_port &&
		          dev.server.user == dev_database_user && dev.server.password == dev_database_password &&
		          dev.schemas.world == "hb_world" && dev.schemas.player == "hb_player" &&
		          dev.schemas.gamedata == "hb_gamedata" && dev.schemas.logistics == "hb_logistics" &&
		          dev.ready_wait == hb::shared::db::default_ready_wait,
		      "database config: the DEV default block parses to root/root on hb_world / hb_player / hb_gamedata / "
		      "hb_logistics");
		check(hb::shared::db::schema_names_problem(dev.schemas).empty(),
		      "database config: the default live names pass the facade's name guard");

		// An older json still carrying the retired "databases" paths block loads; nothing reads that block.
		nlohmann::json with_retired_block = config_of(dev_block);
		with_retired_block[std::string(retired_paths_key)] = nlohmann::json{{"world", retired_world_path}};
		hb::shared::db::database_config retired;
		check(parses(with_retired_block, build_channel::dev, no_environment, retired) &&
		          retired.schemas.world == dev.schemas.world,
		      "database config: a json still carrying the retired 'databases' block loads and ignores it");

		// TEST / PROD defaults carry no credentials at all, and the same live names (the server is the channel).
		for (const build_channel channel : {build_channel::test, build_channel::prod})
		{
			const nlohmann::json block = default_database_block(channel);
			check(!block.contains(database_user_key) && !block.contains(database_password_key),
			      "database config: a TEST/PROD default block has no user or password");
			hb::shared::db::database_config parsed;
			check(parses(config_of(block), channel, service_environment, parsed) && parsed.server.user == env_user &&
			          parsed.server.password == env_password,
			      "database config: TEST/PROD credentials come from HB_DB_USER / HB_DB_PASSWORD");
			check(parsed.schemas.world == dev.schemas.world && parsed.schemas.player == dev.schemas.player &&
			          parsed.schemas.gamedata == dev.schemas.gamedata &&
			          parsed.schemas.logistics == dev.schemas.logistics,
			      "database config: TEST/PROD default to the same hb_world / hb_player / hb_gamedata / hb_logistics "
			      "as DEV");
			check(!parses(config_of(block), channel, no_environment, parsed),
			      "database config: TEST/PROD without the environment variables is refused");
			check(!parses(config_of(block), channel,
			              environment_with({{std::string(database_user_variable), std::string(env_user)}}), parsed),
			      "database config: TEST/PROD without HB_DB_PASSWORD is refused");
			for (const std::string_view root : {"root", "Root"})
			{
				check(!parses(config_of(block), channel,
				              environment_with({{std::string(database_user_variable), std::string(root)},
				                                {std::string(database_password_variable), std::string(env_password)}}),
				              parsed),
				      "database config: TEST/PROD refuses root from the environment, in any case");
			}
			for (const std::string_view key : {database_user_key, database_password_key})
			{
				nlohmann::json carrying = block;
				carrying[std::string(key)] = "";
				check(!parses(config_of(carrying), channel, service_environment, parsed),
				      "database config: TEST/PROD refuses a user or password key in the file, even an empty one");
			}
		}

		// Shape rules, on the DEV block.
		const auto dev_refuses = [&](nlohmann::json block)
		{
			hb::shared::db::database_config ignored;
			return !parses(config_of(std::move(block)), build_channel::dev, no_environment, ignored);
		};
		hb::shared::db::database_config ignored;
		check(!parses(nlohmann::json::object(), build_channel::dev, no_environment, ignored),
		      "database config: a config with no database block is refused");
		nlohmann::json edited = dev_block;
		edited.erase(std::string(database_user_key));
		check(dev_refuses(edited), "database config: DEV without a user is refused");
		for (const nlohmann::json& port : {nlohmann::json(0), nlohmann::json(port_too_large), nlohmann::json("3306")})
		{
			edited = dev_block;
			edited[std::string(database_port_key)] = port;
			check(dev_refuses(edited), "database config: a port outside 1-65535, or not an integer, is refused");
		}
		edited = dev_block;
		edited[std::string(database_schemas_key)].erase("player");
		check(dev_refuses(edited), "database config: a schemas object missing a kind is refused");
		edited = dev_block;
		edited[std::string(database_schemas_key)]["extra"] = "hb_extra";
		check(dev_refuses(edited), "database config: a schemas object naming an unknown kind is refused");
		edited = dev_block;
		edited[std::string(database_schemas_key)]["world"] = "";
		check(dev_refuses(edited), "database config: an empty schema name is refused");
		edited = dev_block;
		edited[std::string(database_ready_wait_key)] = 0;
		check(dev_refuses(edited), "database config: a ready wait under one second is refused");

		edited = dev_block;
		edited[std::string(database_ready_wait_key)] = custom_wait_seconds;
		hb::shared::db::database_config custom;
		check(parses(config_of(edited), build_channel::dev, no_environment, custom) &&
		          custom.ready_wait == std::chrono::seconds(custom_wait_seconds),
		      "database config: ready_wait_seconds is read when present");
		edited.erase(std::string(database_ready_wait_key));
		check(parses(config_of(edited), build_channel::dev, no_environment, custom) &&
		          custom.ready_wait == hb::shared::db::default_ready_wait,
		      "database config: an absent ready_wait_seconds keeps the facade's default");

		return check.ok();
	}
#endif

} // namespace hb::shared::config
