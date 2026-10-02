#pragma once

#include "shared/net/connection.h"
#include "shared/net/protocol.h"
#include "shared/net/timing.h"
#include "shared/util/unix_time.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::server::login
{

	// Outstanding inter-server requests and replies, keyed by what the wire echoes back. Socket-free so the self-test
	// drives every race; accept_reply needs a registered key and take() is single-use, so stale replies miss.
	template <typename key_type, typename value_type>
	class pending_replies
	{
	public:
		// false when `key` is ALREADY outstanding. A duplicate correlation key is refused rather than allowed
		// to shadow the request that holds it - whichever reply arrived would otherwise answer the wrong one.
		[[nodiscard]] bool register_request(const key_type& key)
		{
			if (is_outstanding(key))
			{
				return false;
			}
			m_outstanding.push_back(key);
			return true;
		}

		// false (value dropped) when `key` is not outstanding - unknown, stale, duplicate or post-deadline.
		[[nodiscard]] bool accept_reply(const key_type& key, value_type value)
		{
			const auto found = find_outstanding(key);
			if (found == m_outstanding.end())
			{
				return false;
			}
			m_outstanding.erase(found);
			m_replies.emplace_back(key, std::move(value));
			return true;
		}

		// The reply for `key` if one has arrived, removing it from the store. nullopt while the request is
		// still waiting (or was never made).
		[[nodiscard]] std::optional<value_type> take(const key_type& key)
		{
			for (auto entry = m_replies.begin(); entry != m_replies.end(); ++entry)
			{
				if (entry->first == key)
				{
					value_type value = std::move(entry->second);
					m_replies.erase(entry);
					return value;
				}
			}
			return std::nullopt;
		}

		// Stops `key` being outstanding and discards any reply already stored for it, so a later reply for it
		// is treated as unknown.
		void abandon(const key_type& key)
		{
			const auto found = find_outstanding(key);
			if (found != m_outstanding.end())
			{
				m_outstanding.erase(found);
			}
			static_cast<void>(take(key));
		}

		// The link died: nothing outstanding can ever be answered on it, and any reply not yet taken came from
		// a connection that no longer exists.
		void clear()
		{
			m_outstanding.clear();
			m_replies.clear();
		}

		[[nodiscard]] std::size_t outstanding_count() const
		{
			return m_outstanding.size();
		}

		[[nodiscard]] std::size_t reply_count() const
		{
			return m_replies.size();
		}

	private:
		[[nodiscard]] typename std::vector<key_type>::iterator find_outstanding(const key_type& key)
		{
			for (auto entry = m_outstanding.begin(); entry != m_outstanding.end(); ++entry)
			{
				if (*entry == key)
				{
					return entry;
				}
			}
			return m_outstanding.end();
		}

		[[nodiscard]] bool is_outstanding(const key_type& key)
		{
			return find_outstanding(key) != m_outstanding.end();
		}

		std::vector<key_type> m_outstanding;
		std::vector<std::pair<key_type, value_type>> m_replies;
	};

	// What one failed dial may say, given the outage it belongs to.
	enum class outage_report : std::uint8_t
	{
		silent,
		warning,
		error,
	};

	// Rations the link's failure lines: a retried failure is a warning, once per outage, and an outage that
	// has lasted error_after is an error, once (decisions/enter-game-handoff.md). Socket-free for the self-test.
	class link_outage
	{
	public:
		explicit link_outage(std::chrono::milliseconds error_after)
			: m_error_after(error_after)
		{
		}

		[[nodiscard]] outage_report note_failure(hb::shared::util::unix_millis now)
		{
			if (!m_started.has_value())
			{
				m_started = now;
				return outage_report::warning;
			}
			if (!m_error_reported && now - *m_started >= m_error_after)
			{
				m_error_reported = true;
				return outage_report::error;
			}
			return outage_report::silent;
		}

		// The link is up: ends the outage and returns how long it lasted; nullopt when there was none.
		[[nodiscard]] std::optional<std::chrono::milliseconds> note_up(hb::shared::util::unix_millis now)
		{
			if (!m_started.has_value())
			{
				return std::nullopt;
			}
			const std::chrono::milliseconds lasted = now - *m_started;
			m_started.reset();
			m_error_reported = false;
			return lasted;
		}

	private:
		std::chrono::milliseconds m_error_after;
		std::optional<hb::shared::util::unix_millis> m_started;
		bool m_error_reported = false;
	};

	// The login server's asynchronous link to the world's internal channel: poll() advances the connect and routes
	// replies, and each link opens with interserver_hello, agreeing the hb_schema hash (P4).
	class world_link
	{
	public:
		world_link(std::string host, std::uint16_t port);

		// ONCE PER LOOP PASS, BEFORE the pending requests are serviced. Never blocks. Dials only until the first hb_schema
		// verdict (so a mismatch shows at boot); after that the senders below dial on demand.
		void poll(hb::shared::util::unix_millis now);

		// ONCE PER LOOP PASS, AFTER dispatch and the pending service have queued their requests: one coalesced send,
		// the same one-flush-per-pass shape the rest of the net layer follows.
		void flush(hb::shared::util::unix_millis now);

		// Adds the link's socket, when there is one, to the loop's wait so a reply from the world ends the wait.
		void watch(hb::shared::net::socket_wait_set& waiting) const
		{
			if (m_connection.has_value())
			{
				m_connection->watch(waiting);
			}
		}

		// Bumped every time the link is lost or replaced, so a request on an older generation can be refused
		// immediately instead of sitting out its whole deadline.
		[[nodiscard]] std::uint32_t generation() const
		{
			return m_generation;
		}

		// Queues a preload and registers its ticket. false when there is no link to queue it on, so the caller
		// retries on later ticks until its own deadline expires. The reply arrives through take_preload_reply.
		[[nodiscard]] bool send_preload(hb::shared::util::unix_millis now,
		                                const hb::shared::net::preload_request& request);
		[[nodiscard]] std::optional<hb::shared::net::preload_response> take_preload_reply(const std::string& ticket);
		void abandon_preload(const std::string& ticket);

		// Queues a presence query and returns the query_id it was registered under (never 0, so a zero-filled
		// message can never match one). nullopt when there is no link to queue it on.
		[[nodiscard]] std::optional<std::uint32_t> send_presence_query(hb::shared::util::unix_millis now,
		                                                               std::int64_t account_id,
		                                                               std::int64_t character_id);
		[[nodiscard]] std::optional<hb::shared::net::character_presence> take_presence_reply(std::uint32_t query_id);
		void abandon_presence_query(std::uint32_t query_id);

		// Best-effort release of a reservation the client will never claim (fire-and-forget; the world's TTL
		// sweep is the backstop). Queued like any other message and sent on the next flush.
		void cancel(hb::shared::util::unix_millis now, const std::string& ticket);

	private:
		// True when there is a connection object to queue on - including one still connecting, since
		// connection::queue_message buffers until the handshake settles.
		[[nodiscard]] bool ensure_link(hb::shared::util::unix_millis now);
		// false when the link must drop: the world refused the hb_schema hello, or spoke before answering it.
		[[nodiscard]] bool route(const hb::shared::net::message& incoming);
		[[nodiscard]] bool route_hello_response(const hb::shared::net::message& incoming);
		void route_preload_response(const hb::shared::net::message& incoming);
		void route_presence_response(const hb::shared::net::message& incoming);
		void drop_link(hb::shared::util::unix_millis now, std::string_view why);
		// Logs a failed dial or a dropped link at the level its outage has earned.
		void report_failure(hb::shared::util::unix_millis now, std::string_view why);
		[[nodiscard]] static std::chrono::milliseconds to_milliseconds(double seconds);

		// Deliberately coarse: the link is only dialled because a client request needs it, so one request's
		// window buys a couple of attempts rather than one every tick. (see decisions/enter-game-handoff.md)
		static constexpr double reconnect_interval_seconds = 2.0;
		// The world answers the hello within the window a whole request gets, or the link is dropped.
		static constexpr double hello_answer_timeout_seconds = hb::shared::net::interserver_request_timeout_seconds;
		// A handshake not complete within a whole request's window is not one the request can wait for.
		static constexpr double connect_settle_timeout_seconds = hb::shared::net::interserver_request_timeout_seconds;
		// A link down this long is an ERROR, not a retry: one whole attempt (settle, then the hello's answer) and
		// the wait before the next have passed without a link.
		static constexpr double link_down_error_after_seconds =
			connect_settle_timeout_seconds + hello_answer_timeout_seconds + reconnect_interval_seconds;

		std::string m_host;
		std::uint16_t m_port = 0;
		std::optional<hb::shared::net::connection> m_connection;
		// true once this connection's handshake settled, so "connected" is logged once per link rather than
		// once per tick.
		bool m_settled = false;
		// true once the world accepted this connection's hello; until then only interserver_hello_response is routed.
		bool m_verified = false;
		// true once any link got a verdict; until then poll() dials on its own.
		bool m_verdict_seen = false;
		// open from the first failure until a link is verified; decides what each failure may log
		link_outage m_outage{to_milliseconds(link_down_error_after_seconds)};
		// when a connect that has not settled (or a hello not answered) is given up on, and the earliest a new
		// connect may be started.
		hb::shared::util::unix_seconds m_connect_deadline{};
		hb::shared::util::unix_seconds m_retry_at{};
		// never 0: an unsent request carries generation 0 and must never look like it matches the live link.
		std::uint32_t m_generation = 1;
		// correlates a presence reply with its query; a stale reply from an earlier, abandoned query carries an
		// older id and is discarded. Never 0, so a zero-filled message can never match.
		std::uint32_t m_next_presence_query = 1;
		pending_replies<std::uint32_t, hb::shared::net::character_presence> m_presence;
		pending_replies<std::string, hb::shared::net::preload_response> m_preloads;
	};

} // namespace hb::server::login
