#include "login_link.h"

#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/password.h"
#include "shared/util/unix_time.h"

namespace hb::demo
{

	login_link::login_link(const world_entry& entry)
		: m_entry(entry)
		, m_link(entry.host, entry.interserver_port)
	{
	}

	std::optional<world_ticket> login_link::poll()
	{
		if (m_refusal.has_value())
		{
			return std::nullopt;
		}
		const hb::shared::util::unix_millis now = hb::shared::util::now_unix_millis();
		m_link.poll(now);
		if (m_sent && m_link.generation() != m_sent_generation)
		{
			m_sent = false; // the link dropped with the preload outstanding: ask again on the next one
		}
		if (!m_sent)
		{
			// the login server's ticket (loginserver/app.cpp): single-use, minted per enter-game request
			m_ticket = hb::shared::password::generate_salt_hex();
			const hb::shared::net::preload_request request{.ticket = m_ticket,
			                                               .account_id = static_cast<std::uint64_t>(m_entry.account_id),
			                                               .character_id = static_cast<std::uint64_t>(m_entry.character_id),
			                                               .character_name = m_entry.character_name};
			m_sent = m_link.send_preload(now, request);
			m_sent_generation = m_link.generation();
		}
		m_link.flush(now);
		if (!m_sent)
		{
			return std::nullopt; // no link yet: world_link dials on its own backoff
		}
		const std::optional<hb::shared::net::preload_response> reply = m_link.take_preload_reply(m_ticket);
		if (!reply.has_value())
		{
			return std::nullopt;
		}
		if (reply->result != hb::shared::net::preload_result::ok)
		{
			hb::log::error("demo: the world refused the preload ({})", static_cast<int>(reply->result));
			m_refusal = reply->result;
			return std::nullopt;
		}
		return world_ticket{.host = m_entry.host, .port = m_entry.game_port, .ticket = m_ticket,
		                    .character_name = m_entry.character_name};
	}

} // namespace hb::demo
