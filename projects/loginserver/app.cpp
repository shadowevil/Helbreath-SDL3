#include "app.h"

#include "accounts.h"

#include "shared/db/database.h"
#include "shared/db/schemas.h"
#include "shared/game/version.h"
#include "shared/net/connection.h"
#include "shared/net/ports.h"
#include "shared/net/protocol.h"
#include "shared/net/tcp_socket.h"
#include "shared/util/claude_testing.h"
#include "shared/util/config.h"
#include "shared/util/log.h"
#include "shared/util/password.h"

#include <chrono>
#include <string>
#include <thread>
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
		// both servers run from one server folder and share data/ inside it
		{"databases", {{"player", "data/player.db"}}},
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

void dispatch(hb::shared::net::connection& client, const hb::shared::net::message& received,
              account_service& accounts)
{
	using namespace hb::shared::net;

	const auto id = peek_message_id(received);
	if (!id.has_value())
	{
		return;
	}
	switch (*id)
	{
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
	default:
		log::warning("unhandled message id 0x{:04x}", static_cast<std::uint16_t>(*id));
		break;
	}
}

} // namespace

int run(int argc, char** argv)
{
	log::info("Helbreath Login Server {}", hb::shared::build_description());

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

	hb::shared::db::database player;
	if (!player.open(config.at("databases").at("player").get<std::string>(),
	                 hb::shared::db::player_migrations()))
	{
		return 1;
	}
	account_service accounts(player, pepper);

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
				dispatch(*client, incoming, accounts);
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
