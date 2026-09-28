// handoff_probe - a headless protocol client that drives the enter-game handshake against
// running login + world servers, for integration testing. The entire body is gated behind
// DEF_CLAUDE_TESTING (binding rule: no test/automation capability in release builds).
//
// Flow: connect to the login server; ensure an account and a character exist; send
// enter_game; on success connect to the world server and claim the ticket (world_enter).
// Exit code 0 means the whole handshake succeeded. Defaults target a local dev setup.

#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#ifdef DEF_CLAUDE_TESTING

#include "shared/game/appearance.h"
#include "shared/net/connection.h"
#include "shared/net/ports.h"
#include "shared/net/protocol.h"
#include "shared/net/tcp_socket.h"

#include <chrono>
#include <optional>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace
{

	using namespace hb::shared::net;

	constexpr double request_timeout = 8.0;
	constexpr auto poll_interval = std::chrono::milliseconds(2);

	std::optional<connection> connect_to(const std::string& host, std::uint16_t port)
	{
		tcp_socket socket;
		if (!socket.connect(host, port))
		{
			return std::nullopt;
		}
		return connection(std::move(socket));
	}

	// Sends a request and waits for its typed response, polling the connection.
	template <typename response_type, typename request_type>
	std::optional<response_type> request(connection& conn, const request_type& outgoing, double timeout_seconds)
	{
		conn.queue_message(outgoing.serialize());
		if (!conn.flush())
		{
			return std::nullopt;
		}
		const auto deadline = std::chrono::steady_clock::now() +
		                      std::chrono::duration_cast<std::chrono::steady_clock::duration>(
		                          std::chrono::duration<double>(timeout_seconds));
		std::vector<message> received;
		while (std::chrono::steady_clock::now() < deadline)
		{
			received.clear();
			if (!conn.pump_receive(received))
			{
				return std::nullopt;
			}
			for (const auto& incoming : received)
			{
				auto response = response_type::deserialize(incoming);
				if (response.has_value())
				{
					return response;
				}
			}
			if (!conn.flush())
			{
				return std::nullopt;
			}
			std::this_thread::sleep_for(poll_interval);
		}
		return std::nullopt;
	}

	// THE LOGIN PORT IS AN ARGUMENT, NOT A CONSTANT, and that is the whole point of the parameter.
	// It defaulted to hb::shared::net::login_server_port (18100) - the port the DEV PAIR holds - so this
	// probe could not be pointed anywhere else, and handoff_verify.ps1 could not run beside the running
	// dev servers. It did not fail cleanly either: on 2026-09-09 its own servers died with winsock 10048
	// and the probe then walked into the LIVE world, creating 'probehero' and entering the real map
	// (worldserver.log, 23:58:51). A test that silently retargets production is worse than one that
	// refuses to start. See .claude/design/bugs/0011 - the same defect, now fixed in all three scripts.
	int run_probe(const std::string& login_host, std::uint16_t login_port, const std::string& account,
	              const std::string& password, const std::string& character)
	{
		auto login = connect_to(login_host, login_port);
		if (!login.has_value())
		{
			hb::log::error("probe: cannot connect to login server at {}:{}", login_host, login_port);
			return 1;
		}

		// account (idempotent: name_taken just means it already exists)
		account_create_request account_request;
		account_request.name = account;
		account_request.password = password;
		account_request.email = "probe@example.test";
		const auto account_reply = request<account_create_response>(*login, account_request, request_timeout);
		if (!account_reply.has_value())
		{
			hb::log::error("probe: no account_create response");
			return 1;
		}

		const auto login_reply = request<login_response>(
			*login, login_request{account, password}, request_timeout);
		if (!login_reply.has_value() || login_reply->result != login_result::ok)
		{
			hb::log::error("probe: login failed");
			return 1;
		}

		bool has_character = false;
		for (const auto& summary : login_reply->characters)
		{
			if (summary.name == character)
			{
				has_character = true;
			}
		}
		if (!has_character)
		{
			character_create_request create;
			create.account = account;
			create.password = password;
			create.name = character;
			create.look = {}; // all-zero appearance is valid
			// seven stats (str, vit, dex, int, mag, spi, agi), each within [base, base+creation_points] and
			// summing to the creation total (7*10 base + 10 points = 80)
			create.stats = {12, 12, 12, 11, 11, 11, 11};
			const auto create_reply = request<character_create_response>(*login, create, request_timeout);
			if (!create_reply.has_value() || create_reply->result != character_create_result::ok)
			{
				hb::log::error("probe: character create failed (result {})",
				               create_reply.has_value() ? static_cast<int>(create_reply->result) : -1);
				return 1;
			}
			hb::log::info("probe: created character '{}'", character);
		}

		const auto enter = request<enter_game_response>(
			*login, enter_game_request{account, password, character}, request_timeout);
		if (!enter.has_value())
		{
			hb::log::error("probe: no enter_game response");
			return 1;
		}
		hb::log::info("probe: enter_game result={} host={} port={} ticket={}",
		              static_cast<int>(enter->result), enter->world_host, enter->world_port, enter->ticket);
		if (enter->result != enter_game_result::ok)
		{
			hb::log::error("probe: enter-game denied (result {})", static_cast<int>(enter->result));
			return 1;
		}

		login->close();
		hb::log::info("probe: HANDOFF OK - ticket {} -> {}:{}", enter->ticket, enter->world_host,
		              enter->world_port);

		// Connect to the world server and claim the ticket - the second half of the handshake.
		auto world = connect_to(enter->world_host, enter->world_port);
		if (!world.has_value())
		{
			hb::log::error("probe: cannot connect to world server at {}:{}", enter->world_host,
			               enter->world_port);
			return 1;
		}

		world_enter_request world_request;
		world_request.character = character;
		world_request.ticket = enter->ticket;
		const auto spawn = request<world_enter_response>(*world, world_request, request_timeout);
		if (!spawn.has_value())
		{
			hb::log::error("probe: no world_enter response");
			return 1;
		}
		if (spawn->result != world_enter_result::ok)
		{
			hb::log::error("probe: world entry denied (result {})", static_cast<int>(spawn->result));
			return 1;
		}

		hb::log::info("probe: SPAWNED '{}' (object {}) at ({},{}) on '{}' dir {}", spawn->name,
		              spawn->object_id, spawn->x, spawn->y, spawn->map_name,
		              static_cast<int>(spawn->direction));
		world->close();
		return 0;
	}

} // namespace

#endif // DEF_CLAUDE_TESTING

int main(int argc, char** argv)
{
#ifndef DEF_CLAUDE_TESTING
	static_cast<void>(argc);
	static_cast<void>(argv);
	return 0;
#else
	hb::log::initialize("handoff_probe", hb::shared::component::server);
	std::string login_host = "127.0.0.1";
	std::string account = "probe";
	std::string password = "probe123";
	std::string character = "probehero";
	std::uint16_t login_port = login_server_port;
	if (argc > 1) login_host = argv[1];
	if (argc > 2) account = argv[2];
	if (argc > 3) password = argv[3];
	if (argc > 4) character = argv[4];
	// argv[5] is the login PORT. Appended rather than inserted so every existing call site keeps
	// working unchanged, and it still DEFAULTS to the shared constant - so a caller that does not
	// care behaves exactly as before, while a test harness can aim at its own isolated stack.
	if (argc > 5)
	{
		const int parsed = std::atoi(argv[5]);
		if (parsed <= 0 || parsed > 65535)
		{
			hb::log::error("probe: login port '{}' is not a port", argv[5]);
			return 1;
		}
		login_port = static_cast<std::uint16_t>(parsed);
	}

	if (!hb::shared::net::tcp_socket::startup())
	{
		hb::log::error("probe: socket startup failed");
		return 1;
	}
	const int code = run_probe(login_host, login_port, account, password, character);
	hb::shared::net::tcp_socket::shutdown();
	return code;
#endif
}
