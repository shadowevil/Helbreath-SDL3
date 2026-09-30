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

	// Verdict of an enter-game request plus the resolved ids for the world preload; ids are valid only when
	// result == ok.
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

	// Account and character operations against player.db. Server authoritative: every rule is enforced here
	// regardless of what the client validated.
	class account_service
	{
	public:
		// world_db (read-only) resolves the doll's display ids, map names and the starting map; gamedata_db is written
		// only by a character delete (its ground items). All three views share one attached connection.
		account_service(hb::shared::db::database& player_db, hb::shared::db::database& world_db,
		                hb::shared::db::database& gamedata_db, std::string pepper);

		// Re-authenticates and confirms account ownership of the named character; does NOT touch the world
		// server (the caller owns the handoff).
		[[nodiscard]] enter_game_prep resolve_enter_game(const hb::shared::net::enter_game_request& request);

		[[nodiscard]] hb::shared::net::account_create_result
		create(const hb::shared::net::account_create_request& request);

		[[nodiscard]] hb::shared::net::login_response
		login(const hb::shared::net::login_request& request);

		[[nodiscard]] hb::shared::net::character_create_response
		create_character(const hb::shared::net::character_create_request& request);

		[[nodiscard]] hb::shared::net::change_password_response
		change_password(const hb::shared::net::change_password_request& request);

		// Step 1 of 2 (app.cpp owns the middle, checking the world): re-authenticates and finds the named
		// character on THIS account.
		[[nodiscard]] delete_character_prep resolve_delete_character(
			const hb::shared::net::delete_character_request& request);
		// Step 2: frees the character's ground items and deletes the characters row in ONE transaction (the
		// database cascades the rest); answers with the refreshed list.
		[[nodiscard]] hb::shared::net::delete_character_response
		delete_character(const delete_character_prep& prep, const std::string& name);
		// The answer to a delete, whatever its verdict: `result`, plus the account's CURRENT character list when
		// the account was authenticated (a bad_credentials refusal carries no list, as it always has).
		[[nodiscard]] hb::shared::net::delete_character_response
		answer_delete(const delete_character_prep& prep, hb::shared::net::delete_character_result result);

	private:
		// The printable ASCII window a password may be written in, byte for byte (the chat path's same two bounds).
		static constexpr char password_printable_min = ' ';
		static constexpr char password_printable_max = '~';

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

		// Input validation - stateless, so private static rather than instance methods.
		[[nodiscard]] static bool is_valid_name(const std::string& name);
		[[nodiscard]] static bool is_valid_password(const std::string& password);
		[[nodiscard]] static bool is_valid_email(const std::string& email);

		// accounts.created_at / last_login_at and characters.created_at: whole Unix seconds, like every
		// stored timestamp (shared/util/unix_time.h).
		[[nodiscard]] static std::int64_t now_seconds();

		// Cheap per-session proof of a password the slow hash already verified once; salt and pepper are
		// fixed-length, so the concatenation cannot be ambiguous.
		[[nodiscard]] static hb::shared::password::sha256_digest
		session_proof(const std::string& password, const std::string& salt, const std::string& pepper);
		// Constant-time comparison.
		[[nodiscard]] static bool proofs_equal(const hb::shared::password::sha256_digest& first,
		                                       const hb::shared::password::sha256_digest& second);

		hb::shared::db::database& m_player_db;
		hb::shared::db::database& m_world_db; // read-only: doll gear, map id <-> name, the starting map's id
		hb::shared::db::database& m_gamedata_db; // written only by delete_character (ground-item owners)
		std::string m_pepper;

		// Caches one cheap salted hash per account so a successful slow verify need not repeat; dropped on
		// password change so a stale proof cannot outlive the credentials it proved.
		std::unordered_map<std::int64_t, hb::shared::password::sha256_digest> m_verified;
	};

} // namespace hb::server::login
