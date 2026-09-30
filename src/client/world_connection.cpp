#include "world_connection.h"

#include "shared/net/protocol.h"
#include "shared/net/tcp_socket.h"
#include "shared/util/log.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace hb::client
{
#ifdef DEF_CLAUDE_TESTING
	std::string world_connection::message_type_name(const hb::shared::net::message& carried)
	{
		const auto id = hb::shared::net::peek_message_id(carried);
		if (!id.has_value())
		{
			return std::string(unnamed_message_type);
		}
		for (const auto& [known, name] : message_type_names)
		{
			if (known == *id)
			{
				return std::string(name);
			}
		}
		return std::format("0x{:04x}", static_cast<std::uint16_t>(*id));
	}

	void world_connection::record_packet(std::string_view journal_type, const hb::shared::net::message& carried)
	{
		journal_record(journal_channel::net_packet, journal_type, [&](journal_fields& fields)
		{
			fields.add("message", message_type_name(carried)).add("bytes", carried.payload.size());
		});
	}
#endif // DEF_CLAUDE_TESTING

	world_connection::~world_connection()
	{
		close();
	}

	bool world_connection::begin(const std::string& host, std::uint16_t port)
	{
		close();
		hb::shared::net::tcp_socket socket;
		if (!socket.connect_begin(host, port))
		{
			hb::log::warning("world connection: connect to {}:{} could not start", host, port);
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::net_errors, "connect_failed", [&](journal_fields& fields)
			{
				fields.add("host", host).add("port", port);
			});
#endif
			return false;
		}
		if (!m_wake.is_open() && !m_wake.open())
		{
			hb::log::warning("world connection: no wake socket, the network thread polls every {} ms instead",
			                 unwoken_wait.count());
		}
		{
			const std::scoped_lock lock(m_mutex);
			m_outbox.clear();
			m_inbox.clear();
			m_alive = true;
			m_established = false;
			m_probe = probe_state{};
		}
		m_started = true;
#ifdef DEF_CLAUDE_TESTING
		m_drop_recorded = false; // a fresh connection may report its own drop
#endif
		m_thread = std::jthread(
			[this, link = hb::shared::net::connection(std::move(socket))](std::stop_token stop) mutable
			{ run(stop, std::move(link)); });
		return true;
	}

	void world_connection::queue(const hb::shared::net::message& outgoing)
	{
		if (!m_started)
		{
			return;
		}
		bool was_empty = false;
		{
			const std::scoped_lock lock(m_mutex);
			if (m_alive)
			{
				was_empty = m_outbox.empty();
				m_outbox.push_back(outgoing);
			}
		}
		// one wake per batch: the thread takes the whole outbox, so a non-empty one is already signalled
		if (was_empty)
		{
			m_wake.signal();
		}
#ifdef DEF_CLAUDE_TESTING
		record_packet("packet_out", outgoing);
#endif
	}

	bool world_connection::pump(std::vector<hb::shared::net::message>& out)
	{
		if (!m_started)
		{
			return false;
		}
#ifdef DEF_CLAUDE_TESTING
		// `out` may already hold messages (a warp replay prepends buffered AOI); record only this pump's
		const std::size_t already_held = out.size();
#endif
		bool alive = false;
		[[maybe_unused]] bool established = false;
		{
			const std::scoped_lock lock(m_mutex);
			out.insert(out.end(), std::make_move_iterator(m_inbox.begin()), std::make_move_iterator(m_inbox.end()));
			m_inbox.clear();
			alive = m_alive;
			established = m_established;
		}
#ifdef DEF_CLAUDE_TESTING
		for (std::size_t i = already_held; i < out.size(); ++i)
		{
			record_packet("packet_in", out[i]);
		}
		if (!alive && !m_drop_recorded)
		{
			// once per connection; `established` separates a handshake that never completed from a cut session
			m_drop_recorded = true;
			journal_record(journal_channel::net_errors, "connection_lost", [&](journal_fields& fields)
			{
				fields.add("established", established);
			});
		}
#endif
		return alive;
	}

	bool world_connection::is_open() const
	{
		const std::scoped_lock lock(m_mutex);
		return m_started && m_alive;
	}

	bool world_connection::is_established() const
	{
		const std::scoped_lock lock(m_mutex);
		return m_started && m_alive && m_established;
	}

	void world_connection::close()
	{
		if (m_thread.joinable())
		{
			m_thread.request_stop();
			m_wake.signal();
			m_thread.join();
		}
		m_started = false;
		const std::scoped_lock lock(m_mutex);
		m_outbox.clear();
		m_inbox.clear();
		m_alive = false;
		m_established = false;
	}

	std::optional<world_connection::probe_timing> world_connection::probe_timing_of(std::uint32_t token) const
	{
		const std::scoped_lock lock(m_mutex);
		if (!m_probe.read || m_probe.token != token)
		{
			return std::nullopt;
		}
		return m_probe.timing;
	}

	void world_connection::run(const std::stop_token& stop, hb::shared::net::connection link)
	{
		std::vector<hb::shared::net::message> outgoing;
		std::vector<hb::shared::net::message> incoming;
		std::optional<std::uint32_t> unwritten_probe;
		const std::chrono::milliseconds wait_limit = m_wake.is_open() ? woken_wait_ceiling : unwoken_wait;
		while (!stop.stop_requested())
		{
			{
				const std::scoped_lock lock(m_mutex);
				outgoing.swap(m_outbox);
			}
			if (const auto probe = frame_outgoing(link, outgoing); probe.has_value())
			{
				unwritten_probe = probe;
			}
			outgoing.clear();

			// receive first: pump_receive also settles the background connect, and flush no-ops until it has
			pass_result pass;
			pass.alive = link.pump_receive(incoming);
			pass.read_at = std::chrono::steady_clock::now();
			pass.alive = pass.alive && link.flush();
			pass.established = link.is_established();
			if (unwritten_probe.has_value() && pass.alive && pass.established && !link.has_pending_outbound())
			{
				pass.written_probe = unwritten_probe;
				pass.written_at = std::chrono::steady_clock::now();
				unwritten_probe.reset();
			}
			publish(incoming, pass);
			if (!pass.alive)
			{
				break;
			}

			const hb::shared::net::io_readiness ready = link.wait_ready(&m_wake, wait_limit);
			if (ready.woken)
			{
				m_wake.drain();
			}
			if (ready.failed)
			{
				pass_result dropped;
				dropped.alive = false;
				dropped.established = pass.established;
				publish(incoming, dropped);
				break;
			}
		}
		link.close();
	}

	std::optional<std::uint32_t> world_connection::frame_outgoing(hb::shared::net::connection& link,
	                                                              const std::vector<hb::shared::net::message>& outgoing)
	{
		std::optional<std::uint32_t> probe;
		for (const auto& queued : outgoing)
		{
			if (hb::shared::net::peek_message_id(queued) == hb::shared::net::message_id::server_time_request)
			{
				if (const auto request = hb::shared::net::server_time_request::deserialize(queued))
				{
					probe = request->client_token;
				}
			}
			link.queue_message(queued);
		}
		return probe;
	}

	void world_connection::publish(std::vector<hb::shared::net::message>& incoming, const pass_result& pass)
	{
		const std::scoped_lock lock(m_mutex);
		if (pass.written_probe.has_value())
		{
			m_probe = probe_state{};
			m_probe.token = *pass.written_probe;
			m_probe.written = true;
			m_probe.timing.written_at = pass.written_at;
		}
		for (auto& received : incoming)
		{
			if (m_probe.written && !m_probe.read &&
			    hb::shared::net::peek_message_id(received) == hb::shared::net::message_id::server_time_response)
			{
				const auto reply = hb::shared::net::server_time_response::deserialize(received);
				if (reply.has_value() && reply->client_token == m_probe.token)
				{
					m_probe.read = true;
					m_probe.timing.read_at = pass.read_at;
				}
			}
			m_inbox.push_back(std::move(received));
		}
		incoming.clear();
		m_alive = pass.alive;
		if (pass.alive)
		{
			m_established = pass.established;
		}
	}

} // namespace hb::client
