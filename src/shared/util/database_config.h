#pragma once

#include "shared/db/connection.h"
#include "shared/db/schemas.h"
#include "shared/util/claude_testing.h"
#include "shared/util/config.h"
#include "shared/util/version.h"

#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::config
{

	// The `database` block both servers' json carry (plans/completed/mysql_transition.md sect. 6-7). Keys are shared by
	// the defaults and the parser, so they sit here once.
	inline constexpr std::string_view database_block_key = "database";
	inline constexpr std::string_view database_host_key = "host";
	inline constexpr std::string_view database_port_key = "port";
	inline constexpr std::string_view database_user_key = "user";
	inline constexpr std::string_view database_password_key = "password";
	inline constexpr std::string_view database_schemas_key = "schemas";
	inline constexpr std::string_view database_ready_wait_key = "ready_wait_seconds";

	// Every schema a server names, in the order the block lists them.
	inline constexpr std::array database_schema_kinds = {hb::shared::db::schema_kind::world,
	                                                     hb::shared::db::schema_kind::player,
	                                                     hb::shared::db::schema_kind::gamedata,
	                                                     hb::shared::db::schema_kind::logistics};

	// TEST and PROD take their credentials from these alone; the file may not carry any.
	inline constexpr std::string_view database_user_variable = "HB_DB_USER";
	inline constexpr std::string_view database_password_variable = "HB_DB_PASSWORD";

	// MySQL on the same machine, on its registered port.
	inline constexpr std::string_view default_database_host = "127.0.0.1";
	inline constexpr std::uint16_t default_database_port = 3306;
	// DEV only (user decision Q5): the tracked dev json names root/root. Never written on TEST or PROD.
	inline constexpr std::string_view dev_database_user = "root";
	inline constexpr std::string_view dev_database_password = "root";
	// The account TEST and PROD refuse, from the file or the environment.
	inline constexpr std::string_view refused_database_user = "root";
	// The live schemas are hb_<key> in every channel (user, 2026-09-29): channels are separated by MySQL server,
	// and the database_environment stamp is the environment check.
	inline constexpr std::string_view live_schema_prefix = "hb_";

	// Reads one environment variable; nullopt when unset. Injected so the self-test drives the TEST/PROD rules.
	using environment_reader = std::function<std::optional<std::string>(std::string_view)>;

	// The process environment.
	[[nodiscard]] std::optional<std::string> environment_variable(std::string_view name);

	// The block default_config() writes: credentials on DEV only, the live hb_<key> schema names on every channel.
	[[nodiscard]] nlohmann::json default_database_block(hb::shared::build_channel channel);

	// The `database` block's rows for a server's key table, defaults from default_database_block: every key is
	// read once at boot. Credentials have no default off DEV, so a written file carries none there.
	void append_database_keys(std::vector<key_spec>& keys, hb::shared::build_channel channel);
	// The comment the written file puts above the block.
	[[nodiscard]] block_note database_block_note();

	// Reads config["database"] into `out`. Returns the refusal (empty = parsed); logs nothing, never the password.
	[[nodiscard]] std::string read_database_config(const nlohmann::json& config, hb::shared::build_channel channel,
	                                               const environment_reader& read_environment,
	                                               hb::shared::db::database_config& out);

	// read_database_config for this build's channel and the process environment, logged under `config_file`.
	[[nodiscard]] std::optional<hb::shared::db::database_config> load_database_config(const nlohmann::json& config,
	                                                                                std::string_view config_file);

#ifdef DEF_CLAUDE_TESTING
	// The parser's channel and credential rules, pure json in and verdict out.
	[[nodiscard]] bool self_test_database_config();
#endif

} // namespace hb::shared::config
