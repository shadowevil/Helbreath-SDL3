#include "app.h"

#include "shared/db/database.h"
#include "shared/db/schemas.h"
#include "shared/game/version.h"
#include "shared/net/ports.h"
#include "shared/util/config.h"
#include "shared/util/log.h"

namespace hb::server
{
namespace
{

nlohmann::json default_config()
{
	return {
		{"bind_address", "0.0.0.0"},
		{"port", hb::shared::net::game_server_port},
		{"max_players", 500},
		// both servers run from one server folder and share data/ inside it
		{"databases",
		 {{"player", "data/player.db"},
		  {"gamedata", "data/gamedata.db"},
		  {"world", "data/world.db"}}},
	};
}

} // namespace

int run(int argc, char** argv)
{
	static_cast<void>(argc);
	static_cast<void>(argv);

	log::info("Helbreath World Server {}", hb::shared::build_description());

	const nlohmann::json config = hb::shared::config::load_or_create("worldserver.json", default_config());
	const nlohmann::json& databases = config.at("databases");

	hb::shared::db::database player;
	hb::shared::db::database gamedata;
	hb::shared::db::database world;
	if (!player.open(databases.at("player").get<std::string>(), hb::shared::db::player_migrations()) ||
	    !gamedata.open(databases.at("gamedata").get<std::string>(), hb::shared::db::gamedata_migrations()) ||
	    !world.open(databases.at("world").get<std::string>(), hb::shared::db::world_migrations()))
	{
		return 1;
	}

	log::info("game server configured: {}:{} (world tick arrives with the tick-architecture decision)",
	          config.at("bind_address").get<std::string>(), config.at("port").get<int>());
	return 0;
}

} // namespace hb::server
