#include "shared/net/connection.h"

#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>

namespace hb::shared::net
{

	connection::connection(tcp_socket socket)
		: m_socket(std::move(socket))
	{
	}

	void connection::queue_message(const message& outgoing)
	{
		close_batch();
		frame(outgoing);
	}

	void connection::queue_overtaking(const message& outgoing)
	{
		frame(outgoing);
	}

	void connection::append_batch_entry(std::uint16_t batch_id, std::span<const std::uint8_t> entry,
	                                    std::size_t max_entries)
	{
		const std::size_t cap = std::clamp<std::size_t>(max_entries, 1, max_batch_entries);
		if (m_batch_count != 0 && (m_batch_id != batch_id || m_batch_count >= cap))
		{
			close_batch();
		}
		m_batch_id = batch_id;
		++m_batch_count;
		m_batch_entries.insert(m_batch_entries.end(), entry.begin(), entry.end());
#ifdef DEF_CLAUDE_TESTING
		if (m_tally != nullptr)
		{
			++m_tally->batch_entries;
		}
#endif
	}

	void connection::close_batch()
	{
		if (m_batch_count == 0)
		{
			return;
		}
		message batch;
		batch.payload.reserve(message_id_size + sizeof(std::uint8_t) + m_batch_entries.size());
		batch.payload.push_back(static_cast<std::uint8_t>(m_batch_id & 0xff));
		batch.payload.push_back(static_cast<std::uint8_t>(m_batch_id >> units::bits_per_byte));
		batch.payload.push_back(static_cast<std::uint8_t>(m_batch_count));
		batch.payload.insert(batch.payload.end(), m_batch_entries.begin(), m_batch_entries.end());
		m_batch_count = 0;
		m_batch_entries.clear();
		frame(batch);
	}

	void connection::frame(const message& outgoing)
	{
		if (outgoing.payload.size() > max_payload_size)
		{
			log::error("dropping outbound message: payload {} exceeds cap {}", outgoing.payload.size(),
			           max_payload_size);
			return;
		}

		const auto payload_size = static_cast<std::uint16_t>(outgoing.payload.size());
		m_outbound.push_back(static_cast<std::uint8_t>(payload_size & 0xff));
		m_outbound.push_back(static_cast<std::uint8_t>(payload_size >> units::bits_per_byte));
		m_outbound.push_back(protocol_version);
		m_outbound.push_back(frame_flags_none);
		m_outbound.insert(m_outbound.end(), outgoing.payload.begin(), outgoing.payload.end());
#ifdef DEF_CLAUDE_TESTING
		tally_outbound(outgoing);
#endif
	}

#ifdef DEF_CLAUDE_TESTING
	void connection::tally_outbound(const message& outgoing)
	{
		// the entity messages whose payload leads, after the id, with the subject's (or attacker's) object id
		constexpr std::array subject_led_ids = {message_id::entity_moved, message_id::entity_stopped,
		                                        message_id::entity_vanished, message_id::entity_facing_changed,
		                                        message_id::entity_hp, message_id::entity_status_changed,
		                                        message_id::attack_event, message_id::ranged_impact};
		constexpr std::size_t subject_id_size = sizeof(std::uint32_t);

		const std::optional<message_id> id = peek_message_id(outgoing);
		if (m_tally == nullptr || !id.has_value())
		{
			return;
		}
		const auto raw = static_cast<std::uint16_t>(*id);
		std::uint16_t key = raw < traffic_key_non_player_bit ? raw : traffic_key_overflow;
		const bool subject_led = std::find(subject_led_ids.begin(), subject_led_ids.end(), *id) != subject_led_ids.end();
		if (subject_led && outgoing.payload.size() >= message_id_size + subject_id_size)
		{
			std::uint32_t subject = 0;
			for (std::size_t i = 0; i < subject_id_size; ++i)
			{
				subject |= static_cast<std::uint32_t>(outgoing.payload[message_id_size + i]) << (i * units::bits_per_byte);
			}
			if (subject >= player_object_id_ceiling)
			{
				key |= traffic_key_non_player_bit;
			}
		}
		traffic_line& line = m_tally->by_key[key];
		++line.messages;
		line.bytes += outgoing.payload.size() + frame_header_size;

		constexpr std::array motion_ids = {message_id::entity_moved, message_id::entity_stopped,
		                                   message_id::entity_facing_changed, message_id::entity_motion_bundle};
		constexpr std::array overtaking_ids = {message_id::move_confirm, message_id::move_reject,
		                                       message_id::server_time_response};
		if (std::find(overtaking_ids.begin(), overtaking_ids.end(), *id) != overtaking_ids.end())
		{
			return;
		}
		const bool motion = std::find(motion_ids.begin(), motion_ids.end(), *id) != motion_ids.end();
		if (motion && !m_tally->last_was_motion)
		{
			++m_tally->motion_runs;
		}
		m_tally->last_was_motion = motion;
	}
#endif

	bool connection::flush()
	{
		// a batch never waits past the send it could ride: motion leaves in the pass it was produced in
		close_batch();
		if (!m_socket.is_open())
		{
			return false;
		}
		if (m_socket.is_connecting())
		{
			// the handshake is still settling; buffered messages go out right after
			return true;
		}
		if (m_outbound.empty())
		{
			return true;
		}

		const io_result sent = m_socket.send_bytes(m_outbound);
		switch (sent.result)
		{
		case socket_result::ok:
#ifdef DEF_CLAUDE_TESTING
			if (sent.bytes > 0 && m_tally != nullptr)
			{
				++m_tally->sends;
				m_tally->sent_bytes += sent.bytes;
			}
#endif
			m_outbound.erase(m_outbound.begin(),
			                 m_outbound.begin() + static_cast<std::ptrdiff_t>(sent.bytes));
			return true;
		case socket_result::would_block:
			// Kernel buffer full - the remainder goes out next tick.
			return true;
		case socket_result::closed:
		case socket_result::error:
		default:
			close();
			return false;
		}
	}

	bool connection::pump_receive(std::vector<message>& out_messages)
	{
		constexpr std::size_t receive_chunk_size = 4096;

		if (!m_socket.is_open())
		{
			return false;
		}
		if (m_socket.is_connecting())
		{
			// settle the background handshake first: alive while pending, dead on
			// failure; on success this same call falls through to normal receiving
			switch (m_socket.connect_poll())
			{
			case connect_status::pending:
				return true;
			case connect_status::failed:
				return false;
			case connect_status::connected:
			default:
				break;
			}
		}

		bool stream_alive = true;
		std::array<std::uint8_t, receive_chunk_size> chunk{};
		while (true)
		{
			const io_result received = m_socket.receive_bytes(chunk);
			if (received.result == socket_result::ok)
			{
				m_inbound.insert(m_inbound.end(), chunk.begin(),
				                 chunk.begin() + static_cast<std::ptrdiff_t>(received.bytes));
				continue;
			}
			if (received.result == socket_result::would_block)
			{
				break;
			}
			stream_alive = false;
			break;
		}

		// Reassemble completed frames.
		std::size_t consumed = 0;
		while (m_inbound.size() - consumed >= frame_header_size)
		{
			const std::uint8_t* header = m_inbound.data() + consumed;
			const std::uint16_t payload_size =
				static_cast<std::uint16_t>(header[0] | (header[1] << units::bits_per_byte));
			const std::uint8_t version = header[2];

			if (version != protocol_version)
			{
				log::error("protocol version mismatch (got {}, expected {}) - dropping connection",
				           version, protocol_version);
				close();
				return false;
			}
			if (payload_size > max_payload_size)
			{
				log::error("frame announces {} bytes (cap {}) - corrupt stream, dropping connection",
				           payload_size, max_payload_size);
				close();
				return false;
			}
			if (m_inbound.size() - consumed < frame_header_size + payload_size)
			{
				break;
			}

			message incoming;
			incoming.payload.assign(header + frame_header_size, header + frame_header_size + payload_size);
			out_messages.push_back(std::move(incoming));
			consumed += frame_header_size + payload_size;
		}
		if (consumed > 0)
		{
			m_inbound.erase(m_inbound.begin(), m_inbound.begin() + static_cast<std::ptrdiff_t>(consumed));
		}

		if (!stream_alive)
		{
			close();
		}
		return stream_alive;
	}

	void connection::close()
	{
		m_socket.close();
		m_outbound.clear();
		m_inbound.clear();
		m_batch_count = 0;
		m_batch_entries.clear();
	}

} // namespace hb::shared::net
