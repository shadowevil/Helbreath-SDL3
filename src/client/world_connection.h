#pragma once

#include "shared/net/connection.h"
#include "shared/net/message.h"
#include "shared/net/protocol.h"
#include "shared/net/tcp_socket.h"

#include "shared/util/claude_testing.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace hb::client
{

	// The world-server connection for the whole in-world session (unlike the one-shot server_request): a network
	// thread owns the socket and does every read and write; the game thread only hands messages over.
	class world_connection
	{
	public:
		// When the latency probe went out and when its reply came in, both stamped on the network thread.
		struct probe_timing
		{
			std::chrono::steady_clock::time_point written_at{};
			std::chrono::steady_clock::time_point read_at{};
		};

		world_connection() = default;
		world_connection(const world_connection&) = delete;
		world_connection& operator=(const world_connection&) = delete;
		~world_connection();

		// Begins a NON-BLOCKING connect and starts the network thread; outbound messages buffer until the
		// handshake settles. Returns false only if the connect cannot start.
		[[nodiscard]] bool begin(const std::string& host, std::uint16_t port);

		// Hands the message to the network thread, which sends it at once (once established).
		void queue(const hb::shared::net::message& outgoing);

		// Appends every message received since the last pump, in arrival order. Returns false once the
		// connection has dropped (the messages that arrived before the drop are still delivered).
		[[nodiscard]] bool pump(std::vector<hb::shared::net::message>& out);

		[[nodiscard]] bool is_open() const;
#ifdef DEF_CLAUDE_TESTING
		// Framed bytes handed to / read off the wire since this object was made, for the performance overlay's rate (HB-0691).
		[[nodiscard]] std::uint64_t bytes_sent() const
		{
			return m_bytes_sent.load(std::memory_order_relaxed);
		}
		[[nodiscard]] std::uint64_t bytes_received() const
		{
			return m_bytes_received.load(std::memory_order_relaxed);
		}
#endif
		[[nodiscard]] bool is_established() const;

		// Stops and joins the network thread, then closes the socket. Unsent messages are dropped.
		void close();

		// The timing of the server_time_request carrying `token`, once its reply has been read; empty before.
		[[nodiscard]] std::optional<probe_timing> probe_timing_of(std::uint32_t token) const;

	private:
		// With a wake socket every event ends the wait early; this ceiling only bounds a lost wake.
		static constexpr std::chrono::milliseconds woken_wait_ceiling{100};
		// Without one (it could not be opened), a short wait so a queued message still leaves promptly.
		static constexpr std::chrono::milliseconds unwoken_wait{1};

		// The latency probe as the network thread saw it; guarded by m_mutex.
		struct probe_state
		{
			std::uint32_t token = 0;
			bool written = false;
			bool read = false;
			probe_timing timing{};
		};

		// What one network-thread pass produced, handed to the game side in one locked step.
		struct pass_result
		{
			bool alive = true;
			bool established = false;
			std::optional<std::uint32_t> written_probe; // a probe whose bytes all left during this pass
			std::chrono::steady_clock::time_point written_at{};
			std::chrono::steady_clock::time_point read_at{}; // when this pass's messages came off the socket
		};

		// The network thread's body: owns `link` until the connection drops or a stop is requested.
		void run(const std::stop_token& stop, hb::shared::net::connection link);
		// Frames the outgoing messages into `link`; returns the token of a latency probe among them.
		[[nodiscard]] static std::optional<std::uint32_t> frame_outgoing(
			hb::shared::net::connection& link, const std::vector<hb::shared::net::message>& outgoing);
		// Moves `incoming` to the inbox, stamps the probe and publishes the connection state.
		void publish(std::vector<hb::shared::net::message>& incoming, const pass_result& pass);


		// Shared between the game and network threads; everything in this group is guarded by m_mutex.
		mutable std::mutex m_mutex;
		std::vector<hb::shared::net::message> m_outbox; // queued by the game thread, sent by the network thread
		std::vector<hb::shared::net::message> m_inbox;  // read by the network thread, drained by pump
#ifdef DEF_CLAUDE_TESTING
		std::vector<std::chrono::steady_clock::time_point> m_inbox_read_at; // m_inbox's read stamps, one each
		std::atomic<std::uint64_t> m_bytes_sent{0};     // written by the game thread (queue)
		std::atomic<std::uint64_t> m_bytes_received{0}; // written by the network thread (publish)
#endif
		bool m_alive = false;
		bool m_established = false; // kept as it was at a drop, so the drop can say whether it ever connected
		probe_state m_probe{};

		// Game thread only.
		bool m_started = false; // begin() succeeded and close() has not run
#ifdef DEF_CLAUDE_TESTING
		bool m_drop_recorded = false; // connection_lost is journaled once per connection, not once per frame
#endif

		hb::shared::net::wake_signal m_wake; // the game thread's "there is output" nudge
		std::jthread m_thread;               // last, so it is joined before anything it touches goes away
	};

} // namespace hb::client
