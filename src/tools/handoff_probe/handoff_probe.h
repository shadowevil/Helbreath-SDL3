#pragma once

#include "shared/util/claude_testing.h"

#include "shared/net/connection.h"
#include "shared/net/ports.h"
#include "shared/net/protocol.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef DEF_CLAUDE_TESTING

namespace hb::tools
{
	// A headless client that runs the enter-game handshake against login + world servers: account,
	// character, enter_game, then the world ticket claim. Exit code 0 means every step succeeded.
	class handoff_probe
	{
	public:
		// Arguments (all optional, positional): login host, account, password, character, login port.
		static int run(const std::vector<std::string>& arguments);

		// what main() returns after an escaped exception: 1, like every other tool's crash path
		static constexpr int exit_crash = 1;

	private:
		// the defaults target a local dev setup
		static constexpr std::string_view default_login_host = "127.0.0.1";
		static constexpr std::string_view default_account = "probe";
		static constexpr std::string_view default_password = "probe123";
		static constexpr std::string_view default_character = "probehero";
		static constexpr std::string_view probe_email = "probe@example.test";

		// where each positional argument sits, program name excluded
		static constexpr std::size_t login_host_argument = 0;
		static constexpr std::size_t account_argument = 1;
		static constexpr std::size_t password_argument = 2;
		static constexpr std::size_t character_argument = 3;
		static constexpr std::size_t login_port_argument = 4;

		// how long one request waits for its reply, and how often it polls meanwhile
		static constexpr double request_timeout_seconds = 8.0;
		static constexpr auto poll_interval = std::chrono::milliseconds(2);

		// a valid new character: three stats take two creation points each and four take one
		static constexpr std::uint8_t stat_major = hb::shared::net::character_stat_base + 2;
		static constexpr std::uint8_t stat_minor = hb::shared::net::character_stat_base + 1;
		static constexpr std::array<std::uint8_t, hb::shared::net::character_stat_count> new_character_stats{
			stat_major, stat_major, stat_major, stat_minor, stat_minor, stat_minor, stat_minor};

		struct settings
		{
			std::string login_host{default_login_host};
			std::string account{default_account};
			std::string password{default_password};
			std::string character{default_character};
			std::uint16_t login_port = hb::shared::net::login_server_port;
		};

		static std::optional<settings> parse_arguments(const std::vector<std::string>& arguments);
		static int run_handshake(const settings& run);

		static std::optional<hb::shared::net::connection> connect_to(const std::string& host, std::uint16_t port);
		// Sends `outgoing` and waits for its response; logs "RESULT <label> <code>" for a verify script to assert.
		template <typename response_type, typename request_type>
		static std::optional<response_type> request(hb::shared::net::connection& conn, const request_type& outgoing,
		                                            std::string_view label);
	};
} // namespace hb::tools

#endif // DEF_CLAUDE_TESTING
