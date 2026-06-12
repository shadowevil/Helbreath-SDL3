#pragma once

#include "shared/db/database.h"
#include "shared/net/protocol.h"

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace hb::server::login
{

// Account and character operations against player.db. Server authoritative: every
// rule is enforced here regardless of what the client validated - the client acts
// optimistically and these verdicts are what actually happened.
class account_service
{
public:
	account_service(hb::shared::db::database& player_db, std::string pepper);

	[[nodiscard]] hb::shared::net::account_create_result
	create(const hb::shared::net::account_create_request& request);

	[[nodiscard]] hb::shared::net::login_response
	login(const hb::shared::net::login_request& request);

	[[nodiscard]] hb::shared::net::character_create_response
	create_character(const hb::shared::net::character_create_request& request);

	[[nodiscard]] hb::shared::net::change_password_response
	change_password(const hb::shared::net::change_password_request& request);

	// deletion cascades: child tables reference characters(id) ON DELETE CASCADE,
	// so removing the character row removes everything it owns
	[[nodiscard]] hb::shared::net::delete_character_response
	delete_character(const hb::shared::net::delete_character_request& request);

private:
	// -1 when the name/password pair does not match a stored account
	[[nodiscard]] std::int64_t verify_credentials(const std::string& name,
	                                              const std::string& password);
	[[nodiscard]] std::vector<hb::shared::net::character_summary>
	characters_of(std::int64_t account_id);
	// validation through insert for an already-authenticated account; the caller
	// attaches the refreshed character list once, whatever the verdict
	[[nodiscard]] hb::shared::net::character_create_result
	create_character_verdict(std::int64_t account_id,
	                         const hb::shared::net::character_create_request& request);

	hb::shared::db::database& m_player_db;
	std::string m_pepper;

	// every request re-authenticates statelessly, but the stored-hash cost is
	// deliberately slow - so a successful full verify is remembered as one cheap
	// salted hash per account. Memory only, never persisted; dropped on password
	// change so a stale proof cannot outlive the credentials it proved.
	std::unordered_map<std::int64_t, std::array<std::uint8_t, 32>> m_verified;
};

} // namespace hb::server::login
