#pragma once

#include "shared/db/database.h"
#include "shared/net/protocol.h"
#include "shared/util/password.h" // sha256_digest - the session-proof cache below stores one per account

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace hb::server::login
{

	// Result of authorizing an enter-game request: the verdict plus the resolved ids the
	// caller needs to ask the world server to preload the character. Ids are valid only
	// when result == ok.
	struct enter_game_prep
	{
		hb::shared::net::enter_game_result result = hb::shared::net::enter_game_result::server_error;
		std::int64_t account_id = -1;
		std::int64_t character_id = -1;
	};

	// Result of authorizing a character delete: the verdict plus the resolved ids the caller needs to ask the
	// world server whether the character is in play. Ids are valid only when result == ok.
	struct delete_character_prep
	{
		hb::shared::net::delete_character_result result = hb::shared::net::delete_character_result::server_error;
		std::int64_t account_id = -1;
		std::int64_t character_id = -1;
	};

	// Account and character operations against player.db. Server authoritative: every
	// rule is enforced here regardless of what the client validated - the client acts
	// optimistically and these verdicts are what actually happened.
	class account_service
	{
	public:
		// world_db is read-only here (opened without migrations by app.cpp) and is used only to resolve a
		// character's equipped item ids into display ids for the select-screen doll. It may be closed (world.db
		// unavailable), in which case dolls simply carry no gear.
		//
		// gamedata_db is opened as a DATA CONSUMER (no schema authority - the world server owns that schema) and
		// is written by exactly one operation: a character delete clears the character's rows out of it first. It
		// may be closed, in which case every delete is refused rather than leaving those rows behind.
		account_service(hb::shared::db::database& player_db, hb::shared::db::database& world_db,
		                hb::shared::db::database& gamedata_db, std::string pepper);

		// Authorizes an enter-game request: re-authenticates the account and confirms it owns
		// the named character, returning the account/character ids for the world preload. Does
		// NOT touch the world server (the caller owns the handoff).
		[[nodiscard]] enter_game_prep resolve_enter_game(const hb::shared::net::enter_game_request& request);

		[[nodiscard]] hb::shared::net::account_create_result
		create(const hb::shared::net::account_create_request& request);

		[[nodiscard]] hb::shared::net::login_response
		login(const hb::shared::net::login_request& request);

		[[nodiscard]] hb::shared::net::character_create_response
		create_character(const hb::shared::net::character_create_request& request);

		[[nodiscard]] hb::shared::net::change_password_response
		change_password(const hb::shared::net::change_password_request& request);

		// DELETION IS TWO STEPS WITH THE WORLD BETWEEN THEM, and the caller (app.cpp) owns the middle one, exactly
		// as it owns the preload of an enter-game: resolve, ask the world whether the character is in play, and
		// only on "absent" delete. Neither step here touches the world server.
		//
		// Step 1: re-authenticates and finds the named character on THIS account.
		[[nodiscard]] delete_character_prep resolve_delete_character(
			const hb::shared::net::delete_character_request& request);
		// Step 2, for a character the caller has resolved AND the world has reported absent. gamedata.db FIRST, in
		// one transaction - the character's buy-back rows are deleted and its ground items lose their owner - and
		// only then the characters row, matched on (id, account_id); player.db's own child rows cascade from it.
		// Answers with the refreshed character list.
		[[nodiscard]] hb::shared::net::delete_character_response
		delete_character(const delete_character_prep& prep, const std::string& name);
		// The answer to a delete, whatever its verdict: `result`, plus the account's CURRENT character list when
		// the account was authenticated (a bad_credentials refusal carries no list, as it always has).
		[[nodiscard]] hb::shared::net::delete_character_response
		answer_delete(const delete_character_prep& prep, hb::shared::net::delete_character_result result);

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
		hb::shared::db::database& m_world_db; // read-only: equipped item_id -> display_id/equip_position for dolls
		hb::shared::db::database& m_gamedata_db; // written only by delete_character's cleanup
		std::string m_pepper;

		// every request re-authenticates statelessly, but the stored-hash cost is
		// deliberately slow - so a successful full verify is remembered as one cheap
		// salted hash per account. Memory only, never persisted; dropped on password
		// change so a stale proof cannot outlive the credentials it proved.
		std::unordered_map<std::int64_t, hb::shared::password::sha256_digest> m_verified;
	};

} // namespace hb::server::login
