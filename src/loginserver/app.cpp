#include "app.h"

#include "accounts.h"
#include "world_link.h"

#include "shared/db/database.h"
#include "shared/db/schemas.h"
#include "shared/net/cache_service.h"
#include "shared/net/connection.h"
#include "shared/net/ports.h"
#include "shared/net/protocol.h"
#include "shared/net/tcp_socket.h"
#include "shared/util/claude_testing.h"
#include "shared/util/config.h"
#include "shared/util/log.h"
#include "shared/util/password.h"
#include "shared/util/version.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <string>
#include <thread>
#include <variant>
#include <vector>

namespace hb::server::login
{
namespace
{

// login traffic is rare and bursty; 20 ticks per second is plenty
constexpr auto tick_interval = std::chrono::milliseconds(50);
constexpr int max_accepts_per_tick = 16;

nlohmann::json default_config()
{
	return {
		{"bind_address", "0.0.0.0"},
		{"port", hb::shared::net::login_server_port},
		{"max_connections", 100},
		// secret server-side pepper mixed into every password hash; generated once at
		// first provision - keep it with the config, never in the database
		{"password_pepper", hb::shared::password::generate_salt_hex()},
		// both servers run from one server folder and share data/ inside it. The login server writes only
		// player.db; it also opens the shared world.db purely to READ the creation archetype presets it hands
		// the client (it never writes world.db; the world server is the authority for its content).
		{"databases", {{"player", "data/player.db"}, {"world", "data/world.db"}}},
		// assets root: the server's OWN run folder. The deploy gives bin/server its own db
		// migrations (<assets_dir>/db/<name>/); "." resolves them from the working directory.
		// Login needs only the player migrations (no maps).
		{"assets_dir", "."},
		// the world server: where to reach its internal channel for enter-game preloads,
		// and the address+port the client is told to connect to once admitted
		{"world_address", "127.0.0.1"},
		{"world_interserver_port", hb::shared::net::world_interserver_port},
		{"world_game_port", hb::shared::net::game_server_port},
	};
}

// Deserializes the request, hands it to the service call, and queues the serialized
// answer - the one shape every login-server message follows.
template <typename request_type, typename handler_type>
void respond(hb::shared::net::connection& client, const hb::shared::net::message& received,
             const char* label, handler_type&& handler)
{
	const auto request = request_type::deserialize(received);
	if (!request.has_value())
	{
		log::warning("malformed {} - ignored", label);
		return;
	}
	client.queue_message(handler(*request).serialize());
}

// Authorizes the request, mints a single-use ticket, asks the world server to preload the
// character, and maps the world's verdict onto the client-facing result. On success the
// response carries the world endpoint + ticket for the client to connect with.
hb::shared::net::enter_game_response handle_enter_game(account_service& accounts, world_link& world,
                                                      const std::string& world_host,
                                                      std::uint16_t world_port,
                                                      const hb::shared::net::enter_game_request& request)
{
	using hb::shared::net::enter_game_result;
	using hb::shared::net::preload_result;
	hb::shared::net::enter_game_response response;

	const enter_game_prep prep = accounts.resolve_enter_game(request);
	if (prep.result != enter_game_result::ok)
	{
		response.result = prep.result;
		return response;
	}

	const std::string ticket = hb::shared::password::generate_salt_hex();
	hb::shared::net::preload_request preload;
	preload.ticket = ticket;
	preload.account_id = static_cast<std::uint64_t>(prep.account_id);
	preload.character_id = static_cast<std::uint64_t>(prep.character_id);
	preload.character_name = request.character;

	const auto preload_reply = world.request_preload(preload);
	if (!preload_reply.has_value())
	{
		response.result = enter_game_result::world_unavailable;
		return response;
	}

	switch (preload_reply->result)
	{
	case preload_result::ok:
		response.result = enter_game_result::ok;
		response.world_host = world_host;
		response.world_port = world_port;
		response.ticket = ticket;
		log::info("enter-game granted: '{}' -> {}:{}", request.character, world_host, world_port);
		break;
	case preload_result::position_invalid:
		response.result = enter_game_result::position_invalid;
		break;
	case preload_result::world_full:
		response.result = enter_game_result::world_full;
		break;
	case preload_result::character_not_found:
		response.result = enter_game_result::not_owner;
		break;
	case preload_result::server_error:
	default:
		response.result = enter_game_result::server_error;
		break;
	}
	return response;
}

void dispatch(hb::shared::net::connection& client, const hb::shared::net::message& received,
              account_service& accounts, world_link& world, const std::string& world_host,
              std::uint16_t world_port, hb::shared::net::cache_service& cache)
{
	using namespace hb::shared::net;

	const auto id = peek_message_id(received);
	if (!id.has_value())
	{
		return;
	}
	switch (*id)
	{
	case message_id::cache_sync_request:
		// char-select cache phase: the client validates its archetype_presets + loc_archetype copies. The
		// login server is their authority (char-select is pre-world); it answers UNCHANGED or the fresh bytes.
		respond<cache_sync_request>(client, received, "cache_sync_request",
		                            [&](const auto& request) { return cache.handle(request); });
		break;
	case message_id::account_create_request:
		respond<account_create_request>(client, received, "account_create_request",
		                                [&](const auto& request)
		                                {
			                                account_create_response response;
			                                response.result = accounts.create(request);
			                                return response;
		                                });
		break;
	case message_id::login_request:
		respond<login_request>(client, received, "login_request",
		                       [&](const auto& request) { return accounts.login(request); });
		break;
	case message_id::character_create_request:
		respond<character_create_request>(client, received, "character_create_request",
		                                  [&](const auto& request)
		                                  { return accounts.create_character(request); });
		break;
	case message_id::change_password_request:
		respond<change_password_request>(client, received, "change_password_request",
		                                 [&](const auto& request)
		                                 { return accounts.change_password(request); });
		break;
	case message_id::delete_character_request:
		respond<delete_character_request>(client, received, "delete_character_request",
		                                  [&](const auto& request)
		                                  { return accounts.delete_character(request); });
		break;
	case message_id::enter_game_request:
		respond<enter_game_request>(client, received, "enter_game_request",
		                            [&](const auto& request)
		                            { return handle_enter_game(accounts, world, world_host, world_port, request); });
		break;
	default:
		log::warning("unhandled message id 0x{:04x}", static_cast<std::uint16_t>(*id));
		break;
	}
}

} // namespace

int run(int argc, char** argv)
{
	log::info("Helbreath Login Server {}", hb::shared::version_string(hb::shared::component::server));
	log::info("source state: {} ({})", hb::shared::commit_sha(),
	          hb::shared::source_clean() ? "clean" : "dirty working tree, build id is a fingerprint");
	// The databases are versioned apart from the servers (claude_docs/versioning/release_versioning.md),
	// so the release the shipped migrations belong to is worth stating alongside.
	log::info("database release {}", hb::shared::release_version(hb::shared::component::sql));

	// "--run-seconds <n>": exit after n seconds (agent/test automation)
	double run_seconds = 0.0;
#ifdef DEF_CLAUDE_TESTING
	for (int i = 1; i < argc - 1; ++i)
	{
		if (std::string(argv[i]) == "--run-seconds")
		{
			run_seconds = std::stod(argv[i + 1]);
		}
	}
#else
	static_cast<void>(argc);
	static_cast<void>(argv);
#endif

	if (!hb::shared::password::self_test())
	{
		log::error("password hashing self-test failed - refusing to start");
		return 1;
	}

	const nlohmann::json config = hb::shared::config::load_or_create("loginserver.json", default_config());
	const auto pepper = config.at("password_pepper").get<std::string>();
	const auto max_connections = config.at("max_connections").get<std::size_t>();
	const std::filesystem::path assets_dir = config.value("assets_dir", std::string("."));

	hb::shared::db::database player;
	if (!player.open(config.at("databases").at("player").get<std::string>(),
	                 hb::shared::db::migrations_dir(assets_dir, "player")))
	{
		return 1;
	}

	// the shared world.db, opened for the char-select cache AND to resolve each character's equipped item ids
	// into display ids for the dressed slot-doll: char-select is pre-world, so the login server is the only one
	// that can serve the archetype_presets + loc_archetype resources the creation screen needs
	// (design/plans/partial/cache-system.md). Opened WITHOUT a migrations dir: the WORLD server owns world.db migrations,
	// so the login server must never be a second migrator (that raced the world server at startup - a fresh
	// world.db that is not yet migrated simply yields an empty cache here, and the client keeps its built-ins).
	// Optional - if it cannot be opened at all the cache serves nothing and dolls show no gear; login is fine.
	hb::shared::db::database world_db;
	const auto world_path = config.at("databases").value("world", std::string("data/world.db"));
	if (!world_db.open(world_path, {}))
	{
		log::warning("world.db unavailable ({}) - char-select cache + doll gear disabled (client uses built-ins)",
		             world_path);
	}

	account_service accounts(player, world_db, pepper);

	hb::shared::net::cache_service login_cache;
	if (world_db.is_open())
	{
		// loc_map is served in the LOGIN phase too (not only by the world server) so the character-select
		// screen can show localized map names; the strings live in the same world.db localization table.
		const std::array<hb::shared::net::cache_resource, 3> owned = {
			hb::shared::net::cache_resource::archetype_presets,
			hb::shared::net::cache_resource::loc_archetype,
			hb::shared::net::cache_resource::loc_map};
		const std::array<std::string, 1> locales = {std::string(hb::shared::net::cache_default_locale)};
		if (!login_cache.load(world_db, owned, locales))
		{
			log::warning("cache: char-select cache failed to load - client falls back to its built-ins");
		}
	}

	// link to the world server's internal channel, and the endpoint handed to admitted
	// clients (the world's address + its client-facing game port)
	const auto world_address = config.value("world_address", std::string("127.0.0.1"));
	const auto world_interserver = config.value("world_interserver_port",
	                                            hb::shared::net::world_interserver_port);
	const auto world_game_port = config.value("world_game_port", hb::shared::net::game_server_port);
	world_link world(world_address, world_interserver);

	if (!hb::shared::net::tcp_socket::startup())
	{
		log::error("socket startup failed");
		return 1;
	}

	const auto port = config.at("port").get<std::uint16_t>();
	hb::shared::net::tcp_listener listener;
	if (!listener.listen(port))
	{
		log::error("listen failed on port {}", port);
		hb::shared::net::tcp_socket::shutdown();
		return 1;
	}
	// the listener binds every interface today; bind_address stays in the config
	// for the future listen-on-address support, but is not echoed as if honored
	log::info("login server listening on port {}", port);

	std::vector<hb::shared::net::connection> clients;
	std::vector<hb::shared::net::message> received;
	const auto started = std::chrono::steady_clock::now();

	bool running = true;
	while (running)
	{
		const auto tick_start = std::chrono::steady_clock::now();

		for (int i = 0; i < max_accepts_per_tick; ++i)
		{
			hb::shared::net::tcp_socket incoming;
			if (listener.accept(incoming) != hb::shared::net::socket_result::ok)
			{
				break;
			}
			if (clients.size() >= max_connections)
			{
				log::warning("connection limit reached ({}) - rejecting client", max_connections);
				incoming.close();
				continue;
			}
			clients.emplace_back(std::move(incoming));
			log::info("client connected ({} active)", clients.size());
		}

		for (auto client = clients.begin(); client != clients.end();)
		{
			received.clear();
			const bool alive = client->pump_receive(received);
			for (const auto& incoming : received)
			{
				dispatch(*client, incoming, accounts, world, world_address, world_game_port, login_cache);
			}
			if (!alive || !client->flush())
			{
				client->close();
				client = clients.erase(client);
				log::info("client disconnected ({} active)", clients.size());
				continue;
			}
			++client;
		}

		if (run_seconds > 0.0 &&
		    std::chrono::duration<double>(tick_start - started).count() >= run_seconds)
		{
			running = false;
			continue;
		}
		std::this_thread::sleep_until(tick_start + tick_interval);
	}

	log::info("login server shutting down ({} client(s) open)", clients.size());
	clients.clear();
	listener.close();
	hb::shared::net::tcp_socket::shutdown();
	return 0;
}

} // namespace hb::server::login
