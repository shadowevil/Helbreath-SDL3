#pragma once

#include "shared/net/connection.h"
#include "shared/net/protocol.h"
#include "shared/util/unix_time.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::server::login
{

	// OUTSTANDING INTER-SERVER REQUESTS AND THE REPLIES THAT HAVE COME BACK FOR THEM - the whole of the login
	// server's reply correlation, and SOCKET FREE on purpose so the self-test can drive every race it has to
	// survive (app.cpp's self_test_async_world_requests).
	//
	// A request is REGISTERED under the key the wire echoes back: a presence query_id (0x0104), a preload
	// ticket (0x0102). A reply is ACCEPTED only while that key is still registered, so a reply for a request
	// that has already been answered, abandoned at its deadline, or never made can never be applied to a
	// different request - accept_reply refuses it and the caller logs and drops it. take() is single use: the
	// reply leaves the store with the request that was waiting for it.
	//
	// TWO VECTORS RATHER THAN A MAP because both are tiny by construction - one entry per client request in
	// flight, and a client request in flight is a login or a delete that has not been answered yet. A linear
	// scan over a handful of keys costs less than a node allocation.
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

		// false when `key` is not outstanding - an unknown, stale, duplicate or post-deadline reply. The value
		// is dropped. On success the key stops being outstanding, so a second copy of the same reply is refused
		// by this same test.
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

		// Gives up on `key`: it stops being outstanding and any reply already sitting in the store for it is
		// discarded. Called when a request hits its deadline or its client disconnects, so a later reply for
		// it is treated exactly like an unknown one.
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

	// The login server's link to the world server's internal channel.
	//
	// ASYNCHRONOUS, AND THAT IS THE WHOLE POINT OF THIS CLASS. It used to block the login loop on every
	// round trip: send, then spin on the socket until the reply came back or interserver_request_timeout_seconds
	// expired. Measured (tester, 2026-09-17) against a world server that accepts the link and never answers, a
	// SECOND client's login waited 4.03 s behind one character delete; against a world server that was not
	// running at all, the BLOCKING connect alone cost ~2 s per delete. Both stalls were paid by the accept/serve
	// loop, so every other client waited too.
	//
	// Now nothing here waits. poll() advances a background connect and receives whatever has arrived; a send
	// queues a message and registers its correlation key; the caller holds its own deadline and asks for the
	// reply on later ticks (app.cpp's service_enter_game_requests / service_delete_requests). The connect is
	// non-blocking too, so an unreachable world server costs the loop nothing and is simply retried while the
	// caller's deadline runs.
	//
	// NO WIRE CHANGE. The reply-correlating fields this needs - preload_response.ticket and
	// character_presence_response.query_id - were already on the wire for exactly this reason.
	class world_link
	{
	public:
		world_link(std::string host, std::uint16_t port);

		// ONCE PER TICK, BEFORE the pending requests are serviced: settles a background connect, drains the
		// socket and routes every reply to its outstanding request. Never blocks and never initiates a connect
		// (the senders below do that, so a world server nobody is talking to is not retried on a timer).
		void poll(hb::shared::util::unix_millis now);

		// ONCE PER TICK, AFTER dispatch and the pending service have queued their requests: one coalesced send,
		// the same one-flush-per-tick shape the rest of the net layer follows.
		void flush(hb::shared::util::unix_millis now);

		// Bumped every time the link is lost or replaced. A request recorded against an older generation was
		// sent on a connection that no longer exists, so its reply is never coming and the caller can refuse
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
		// Starts a background connect when there is no connection and the retry window has elapsed. Returns
		// true when there is a connection object to queue on - which includes one that is still connecting,
		// because connection::queue_message buffers until the handshake settles.
		[[nodiscard]] bool ensure_link(hb::shared::util::unix_millis now);
		void route(const hb::shared::net::message& incoming);
		void drop_link(hb::shared::util::unix_millis now, std::string_view why);

		std::string m_host;
		std::uint16_t m_port;
		std::optional<hb::shared::net::connection> m_connection;
		// true once this connection's handshake settled, so "connected" is logged once per link rather than
		// once per tick.
		bool m_settled = false;
		// when a connect that has not settled is given up on, and the earliest a new one may be started.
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
