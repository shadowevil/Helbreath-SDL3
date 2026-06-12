#pragma once

#include "shared/net/protocol.h"

#include <string>
#include <vector>

namespace hb::client
{

// What the client knows about the signed-in account between screens: the
// credentials it re-authenticates requests with (the original login server was
// stateless the same way) and the latest character list the server returned.
// Owned by the game, shared with every screen through screen_context.
struct client_session
{
	std::string account;
	std::string password;
	std::vector<hb::shared::net::character_summary> characters;

	void reset()
	{
		account.clear();
		password.clear();
		characters.clear();
	}
};

} // namespace hb::client