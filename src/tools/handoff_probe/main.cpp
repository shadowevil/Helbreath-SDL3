// handoff_probe - a headless protocol client that runs the enter-game handshake for integration tests.

#include "handoff_probe.h"

#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include "shared/net/tcp_socket.h"

#include <charconv>
#include <exception>
#include <limits>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef DEF_CLAUDE_TESTING

namespace hb::tools
{
	int handoff_probe::run(const std::vector<std::string>& arguments)
	{
		const std::optional<settings> parsed = parse_arguments(arguments);
		if (!parsed.has_value())
		{
			return 1;
		}
		if (!hb::shared::net::tcp_socket::startup())
		{
			hb::log::error("probe: socket startup failed");
			return 1;
		}
		const int code = run_handshake(*parsed);
		hb::shared::net::tcp_socket::shutdown();
		return code;
	}

	std::optional<handoff_probe::settings> handoff_probe::parse_arguments(const std::vector<std::string>& arguments)
	{
		settings parsed;
		if (arguments.size() > login_host_argument)
		{
			parsed.login_host = arguments[login_host_argument];
		}
		if (arguments.size() > account_argument)
		{
			parsed.account = arguments[account_argument];
		}
		if (arguments.size() > password_argument)
		{
			parsed.password = arguments[password_argument];
		}
		if (arguments.size() > character_argument)
		{
			parsed.character = arguments[character_argument];
		}
		// The port comes last so older callers keep working; a test stack passes its own (design/bugs/0011).
		if (arguments.size() > login_port_argument)
		{
			const std::string& text = arguments[login_port_argument];
			int port = 0;
			std::from_chars(text.data(), text.data() + text.size(), port);
			if (port <= 0 || port > std::numeric_limits<std::uint16_t>::max())
			{
				hb::log::error("probe: login port '{}' is not a port", text);
				return std::nullopt;
			}
			parsed.login_port = static_cast<std::uint16_t>(port);
		}
		return parsed;
	}

	std::optional<hb::shared::net::connection> handoff_probe::connect_to(const std::string& host, std::uint16_t port)
	{
		hb::shared::net::tcp_socket socket;
		if (!socket.connect(host, port))
		{
			return std::nullopt;
		}
		return hb::shared::net::connection(std::move(socket));
	}

	// Sends a request and waits for its typed response, polling the connection.
	template <typename response_type, typename request_type>
	std::optional<response_type> handoff_probe::request(hb::shared::net::connection& conn, const request_type& outgoing,
	                                                    std::string_view label)
	{
		conn.queue_message(outgoing.serialize());
		if (!conn.flush())
		{
			return std::nullopt;
		}
		const auto deadline = std::chrono::steady_clock::now() +
		                      std::chrono::duration_cast<std::chrono::steady_clock::duration>(
		                          std::chrono::duration<double>(request_timeout_seconds));
		std::vector<hb::shared::net::message> received;
		while (std::chrono::steady_clock::now() < deadline)
		{
			received.clear();
			// Frames that arrived together with the close still count: a refused build is answered, then closed, so
			// the reply and the end of the stream land in one read (HB-0573).
			const bool alive = conn.pump_receive(received);
			for (const auto& incoming : received)
			{
				auto response = response_type::deserialize(incoming);
				if (response.has_value())
				{
					hb::log::info("RESULT {} {}", label, static_cast<int>(response->result));
					return response;
				}
			}
			if (!alive || !conn.flush())
			{
				hb::log::warning("probe: the server closed the connection before answering {}", label);
				return std::nullopt;
			}
			std::this_thread::sleep_for(poll_interval);
		}
		return std::nullopt;
	}

	// The login port is an argument, never the dev pair's constant alone: a probe that silently
	// retargets the live servers is worse than one that refuses to start (design/bugs/0011).
	int handoff_probe::run_handshake(const settings& run)
	{
		using namespace hb::shared::net;

		auto login = connect_to(run.login_host, run.login_port);
		if (!login.has_value())
		{
			hb::log::error("probe: cannot connect to login server at {}:{}", run.login_host, run.login_port);
			return 1;
		}

		// account (idempotent: name_taken just means it already exists)
		account_create_request account_request;
		account_request.name = run.account;
		account_request.password = run.password;
		account_request.email = probe_email;
		account_request.build = make_build_token(account_create_request::id);
		const auto account_reply = request<account_create_response>(*login, account_request, "account_create_response");
		if (!account_reply.has_value())
		{
			hb::log::error("probe: no account_create response");
			return 1;
		}
		if (account_reply->result == account_create_result::build_mismatch ||
		    account_reply->result == account_create_result::clock_skew)
		{
			hb::log::error("probe: the login server refused this build (account_create result {})",
			               static_cast<int>(account_reply->result));
			return 1;
		}

		const auto login_reply =
			request<login_response>(*login, login_request{run.account, run.password, make_build_token(login_request::id)},
			                        "login_response");
		if (!login_reply.has_value() || login_reply->result != login_result::ok)
		{
			hb::log::error("probe: login failed");
			return 1;
		}

		bool has_character = false;
		for (const auto& summary : login_reply->characters)
		{
			if (summary.name == run.character)
			{
				has_character = true;
			}
		}
		if (!has_character)
		{
			character_create_request create;
			create.account = run.account;
			create.password = run.password;
			create.name = run.character;
			// appearance_colors ids start at 1 (0 is never valid), so id 1 is a row every world holds
			constexpr std::uint8_t first_palette_id = 1;
			create.look.skin = first_palette_id;
			create.look.hair_color = first_palette_id;
			create.look.underwear_color = first_palette_id;
			create.build = make_build_token(character_create_request::id);
			create.stats = new_character_stats;
			const auto create_reply = request<character_create_response>(*login, create, "character_create_response");
			if (!create_reply.has_value() || create_reply->result != character_create_result::ok)
			{
				hb::log::error("probe: character create failed (result {})",
				               create_reply.has_value() ? static_cast<int>(create_reply->result) : -1);
				return 1;
			}
			hb::log::info("probe: created character '{}'", run.character);
		}

		const auto enter = request<enter_game_response>(
			*login,
			enter_game_request{run.account, run.password, run.character, make_build_token(enter_game_request::id)},
			"enter_game_response");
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
		world_request.character = run.character;
		world_request.ticket = enter->ticket;
		world_request.build = make_build_token(world_enter_request::id);
		const auto spawn = request<world_enter_response>(*world, world_request, "world_enter_response");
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
} // namespace hb::tools

#endif // DEF_CLAUDE_TESTING

int main(int argc, char** argv)
{
#ifndef DEF_CLAUDE_TESTING
	static_cast<void>(argc);
	static_cast<void>(argv);
	return 0;
#else
	hb::log::initialize("handoff_probe", hb::shared::component::server);
	try
	{
		std::vector<std::string> arguments;
		for (int index = 1; index < argc; ++index)
		{
			arguments.emplace_back(argv[index]);
		}
		return hb::tools::handoff_probe::run(arguments);
	}
	catch (const std::exception& failure)
	{
		hb::log::report_crash(failure.what());
		return hb::tools::handoff_probe::exit_crash;
	}
#endif
}
