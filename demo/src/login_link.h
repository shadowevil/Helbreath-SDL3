#pragma once

#include "world_host.h"

#include "loginserver/world_link.h"

#include "shared/net/protocol.h"

#include <cstdint>
#include <optional>
#include <string>

namespace hb::demo
{

	// What the login server's enter-game step hands a client: the world's address and a single-use ticket.
	struct world_ticket
	{
		std::string host;
		std::uint16_t port = 0;
		std::string ticket;
		std::string character_name;
	};

	// The demo's stand-in for the login server's enter-game step (HB-0568): the login server's own world_link opens the
	// inter-server channel (interserver_hello), sends the preload_request and hands back the ticket. Polled once a
	// frame; never blocks.
	class login_link
	{
	public:
		explicit login_link(const world_entry& entry);

		// Advances the link; the ticket once the world accepted the preload. refusal() says when it never will.
		[[nodiscard]] std::optional<world_ticket> poll();
		[[nodiscard]] std::optional<hb::shared::net::preload_result> refusal() const
		{
			return m_refusal;
		}

	private:
		world_entry m_entry;
		hb::server::login::world_link m_link;
		std::string m_ticket;
		bool m_sent = false;
		std::uint32_t m_sent_generation = 0;
		std::optional<hb::shared::net::preload_result> m_refusal;
	};

} // namespace hb::demo
