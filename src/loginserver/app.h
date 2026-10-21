#pragma once

#include "accounts.h"
#include "password_worker.h"
#include "world_link.h"

#include "shared/net/cache_service.h"
#include "shared/net/connection.h"
#include "shared/net/protocol.h"
#include "shared/net/timing.h"
#include "shared/util/unix_time.h"
#include "shared/util/units.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::server::login
{

	inline constexpr std::string_view login_config_file_name = "loginserver.json";
	// The longest the loop sleeps with nothing to read, so timed work runs at least this often; a message from a
	// client or the world ends the sleep early.
	inline constexpr auto login_tick_interval = std::chrono::milliseconds(50);
	inline constexpr int max_accepts_per_tick = 16;

	// Login server entry: config, databases, then the accept/tick loop. `arguments` is argv, the exe first.
	int run(const std::vector<std::string_view>& arguments);

	// Given to every inter-server round trip before the login server answers a waiting client on its own.
	constexpr auto interserver_reply_window = std::chrono::milliseconds(
		static_cast<std::int64_t>(hb::shared::net::interserver_request_timeout_seconds * hb::shared::units::milliseconds_per_second));

	// Below this, a char-select cache could not have come from a seeded hb_world (measured: 5 bytes
	// unseeded vs. 2829 seeded, dev-changelog.md) - reported rather than served silently.
	constexpr std::size_t cache_suspiciously_small_bytes = 64;

	// What one pass of the login loop spent per phase, in seconds, for the loop hitch warning.
	struct loop_phase_seconds
	{
		double world_poll = 0.0;     // settling the world link and routing its replies
		double clients = 0.0;        // accepts, reads, request handling (accounts), flushes
		double world_work = 0.0;     // enter-game and delete requests waiting on the world server
		double cache_recheck = 0.0;  // asking the cache reader for a sweep, and swapping a finished one in
		double world_flush = 0.0;    // the link's one coalesced send

		[[nodiscard]] double total() const
		{
			return world_poll + clients + world_work + cache_recheck + world_flush;
		}
	};

	// Reads the time since its last take() (or construction) and restarts, so consecutive phases of one pass
	// are timed with one call each.
	class lap_timer
	{
	public:
		[[nodiscard]] double take()
		{
			const auto now = std::chrono::steady_clock::now();
			const double elapsed = std::chrono::duration<double>(now - m_last).count();
			m_last = now;
			return elapsed;
		}

	private:
		std::chrono::steady_clock::time_point m_last = std::chrono::steady_clock::now();
	};

	// A request waiting for the password worker: kept whole so it can be handled once its hashes are done.
	struct parked_request
	{
		hb::shared::net::message request;
		std::uint64_t ticket = 0; // names the job in flight; never reused
		slow_work work;           // what that job is, to apply its answer
	};

	// Most requests held behind a parked one before the connection is closed as misbehaving; a client sends one at a time.
	inline constexpr std::size_t max_backlog_per_client = 16;

	// One login-port connection. `id` is the only safe way to name a client across ticks - the session
	// vector reallocates and disconnects erase, so a pointer or iterator does not survive a tick.
	struct login_client_session
	{
		hb::shared::net::connection conn;
		std::uint64_t id = 0;
		double accepted_at_seconds = 0.0;
		bool first_request_received = false;
		// Requests read but not yet handled, oldest first. Handling stops while one is parked, which keeps replies in
		// request order.
		std::deque<hb::shared::net::message> backlog;
		std::optional<parked_request> parked;
		// HB-0573: set when a request was refused for its build; the client gets the reply, then the connection closes.
		bool close_after_flush = false;
		std::optional<double> close_started_seconds; // when the loop first saw close_after_flush; empty = not yet
	};

	// The login server's per-process services, assembled once in run(). Passed as one reference
	// because the two asynchronous paths need more than a per-call parameter list carries legibly.
	struct login_services
	{
		account_service& accounts;
		password_worker& passwords;
		world_link& world;
		hb::shared::net::cache_service& cache;
		std::string world_host;            // the address an admitted client is told to connect to
		std::uint16_t world_game_port = 0; // and the client-facing port there
		std::uint64_t next_password_ticket = 1; // for parked requests; never 0
	};

	// An enter-game awaiting the world server's preload verdict. The whole preload_request is kept
	// (not just its parts) so it can be re-sent on a later tick while the link is down.
	struct pending_enter_game
	{
		std::uint64_t client_id = 0;
		hb::shared::net::preload_request preload;
		bool sent = false;
		// the link generation the preload went out on; a newer one means that connection is gone and
		// the reply with it. 0 while unsent, which never matches a live link.
		std::uint32_t link_generation = 0;
		hb::shared::util::unix_seconds deadline{};
	};

	// A character delete waiting on the world server's presence answer, same shape and reasons.
	struct pending_delete_character
	{
		std::uint64_t client_id = 0;
		delete_character_prep prep;
		std::string name;
		bool sent = false;
		std::uint32_t query_id = 0; // 0 until the query is actually on the wire
		std::uint32_t link_generation = 0;
		hb::shared::util::unix_seconds deadline{};
	};

	// Every client request that is currently waiting on the world server.
	struct login_world_work
	{
		std::vector<pending_enter_game> enter_game;
		std::vector<pending_delete_character> delete_character;

		// At most one world request per character may be in flight; a second is refused outright
		// (dev-changelog.md's "per-character in-flight guard").
		[[nodiscard]] bool character_busy(std::int64_t character_id) const
		{
			for (const pending_enter_game& entry : enter_game)
			{
				if (entry.preload.character_id == static_cast<std::uint64_t>(character_id))
				{
					return true;
				}
			}
			for (const pending_delete_character& entry : delete_character)
			{
				if (entry.prep.character_id == character_id)
				{
					return true;
				}
			}
			return false;
		}
	};

} // namespace hb::server::login
