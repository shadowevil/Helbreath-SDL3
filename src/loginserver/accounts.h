#pragma once

#include "access_guard.h"
#include "password_worker.h"

#include "shared/db/database.h"
#include "shared/game/affix.h"
#include "shared/game/affix_catalog.h"
#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"
#include "shared/util/password.h" // sha256_digest - the session-proof cache below stores one per account

#include <array>
#include <cstdint>
#include <optional>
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
		// HB-0886: the session's connection_ledger row (valid with ok), and a suspension's end (with account_suspended)
		std::int64_t connection_id = -1;
		std::int64_t suspended_until = 0;
	};

	// Result of authorizing a character delete: the verdict plus the resolved ids the caller needs to ask the
	// world server whether the character is in play. Ids are valid only when result == ok.
	struct delete_character_prep
	{
		hb::shared::net::delete_character_result result = hb::shared::net::delete_character_result::server_error;
		std::int64_t account_id = -1;
		std::int64_t character_id = -1;
	};

	// One slow hash the next request step needs, with what the tick needs to apply the answer. Produced by
	// next_slow_work, run by the password worker, handed back through apply_slow_result.
	struct slow_work
	{
		password_job job;
		std::int64_t account_id = -1;                   // verify only
		hb::shared::password::sha256_digest proof = {}; // verify only: the session proof of the password tried
	};

	// Account and character operations against hb_player. Server authoritative: every rule is enforced here
	// regardless of what the client validated.
	class account_service
	{
	public:
		// world_db (read-only) resolves the doll's display ids, map names and the starting map; gamedata_db is written
		// only by a character delete (its ground items). All three views share one attached connection.
		account_service(hb::shared::db::database& player_db, hb::shared::db::database& world_db,
		                hb::shared::db::database& gamedata_db, std::string pepper, const machine_salt& salt);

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
#ifdef DEF_CLAUDE_TESTING
		// HB-0885 verification: step 2 for the named character, its credentials skipped; true when it was deleted.
		[[nodiscard]] bool self_test_delete_character(const std::string& name);
#endif

		// --- off-tick password work ---
		// The next slow hash `request` still needs before its handler can run without hashing, or nullopt when it needs
		// none (cached proof, unknown account, invalid input, or every hash already applied). The caller runs the job
		// on the password worker, applies the answer, and asks again: a request can need two (change password).
		[[nodiscard]] std::optional<slow_work> next_slow_work(const hb::shared::net::account_create_request& request);
		[[nodiscard]] std::optional<slow_work> next_slow_work(const hb::shared::net::login_request& request);
		[[nodiscard]] std::optional<slow_work> next_slow_work(const hb::shared::net::character_create_request& request);
		[[nodiscard]] std::optional<slow_work> next_slow_work(const hb::shared::net::change_password_request& request);
		[[nodiscard]] std::optional<slow_work> next_slow_work(const hb::shared::net::delete_character_request& request);
		[[nodiscard]] std::optional<slow_work> next_slow_work(const hb::shared::net::enter_game_request& request);
		// Records a finished job: a good verify joins the proof cache, a bad one is remembered for the handler, a hash is
		// kept for the handler to store.
		void apply_slow_result(const slow_work& work, const password_outcome& outcome);
		// Names the session whose request is being handled: the answers above are kept per owner, so one session can
		// never read another's. Call before next_slow_work, apply_slow_result and the handler. `peer_address` is the
		// session's remote address (HB-0886: the connection ledger records it).
		void begin_request(std::uint64_t owner, std::string peer_address);
#ifdef DEF_CLAUDE_TESTING
		// HB-0886: the bans, the ledger and the match on a verify copy (access_guard::self_test_database).
		[[nodiscard]] bool self_test_access(const std::string& account, const std::string& other_account)
		{
			return m_access.self_test_database(account, other_account);
		}
#endif
		// Forgets the current owner's answers; called once its handler has run, or the request is refused or dropped.
		void end_request();

	private:
		// HB-0840: each affix the world would serve, by id (nullopt = it would not), read once per character list.
		using affix_verdicts = std::unordered_map<std::int64_t, std::optional<hb::shared::game::affix_definition>>;
		// The affix as the world loads it, by the same shared fault rules over its row, its effect row and who else
		// names that row (game::affix_fault, affix_effect_fault, affix_claim_fault); nullopt when it would not load.
		[[nodiscard]] std::optional<hb::shared::game::affix_definition> serving_affix(std::int64_t affix_id);
		// #2: reads the affix's attribute and copies its kind, classes and tint on (game::attach_affix_attribute);
		// false when the attribute is missing or faulted, or the affix's own name is an attribute's
		// (game::affix_name_clash_fault), as the world refuses the affix then.
		[[nodiscard]] bool attach_attribute(hb::shared::game::affix_definition& affix);
		// One of the affix's effect slots as the world resolves it: its row and who else names it (G.8).
		[[nodiscard]] hb::shared::game::affix_effect_view effect_view_of(const hb::shared::game::affix_definition& affix,
		                                                                 int effect_id);
		// The affix's tint as the world serves it: 0 when it would not load or the world's admission rule
		// (game::affix_admits_piece) refuses the item, so a doll never shows a tint the world drops.
		[[nodiscard]] int loaded_affix_color(std::int64_t affix_id, hb::shared::game::affix_item_class item_class,
		                                     bool armor_located, affix_verdicts& verdicts);

		enum class password_state
		{
			verified,   // proven (cache hit or a worker verdict)
			rejected,   // wrong password, or the account does not exist
			needs_work, // a slow verify must run first
		};
		struct account_credentials
		{
			bool found = false;
			std::int64_t id = -1;
			std::string salt;
			std::string hash;
		};
		struct hashed_password
		{
			std::uint64_t owner = 0;
			std::string password;
			std::string salt;
			std::string hash;
		};
		struct rejected_proof
		{
			std::uint64_t owner = 0;
			std::int64_t account_id = -1;
			hb::shared::password::sha256_digest proof = {};
		};

		[[nodiscard]] account_credentials find_account(const std::string& name);
		// The cheap part of a password check; fills `work` only when the answer is needs_work.
		[[nodiscard]] password_state check_password(const std::string& name, const std::string& password,
		                                            slow_work& work);
		[[nodiscard]] std::optional<slow_work> next_hash_work(const std::string& password);
		// The stored salt and hash for a new password: the worker's if one was applied, else computed inline.
		[[nodiscard]] hashed_password hash_new_password(const std::string& password);

		// HB-0886 D5 (a banned account's requests answer bad credentials): whether the account may change its characters or password; unknown when the ban read failed
		enum class ban_standing : std::uint8_t
		{
			clear = 0,
			banned = 1,
			unknown = 2,
		};
		[[nodiscard]] ban_standing standing_of(std::int64_t account_id);

		// -1 when the name/password pair does not match a stored account
		[[nodiscard]] std::int64_t verify_credentials(const std::string& name,
		                                              const std::string& password);
		[[nodiscard]] std::vector<hb::shared::net::character_summary>
		characters_of(std::int64_t account_id);
		// HB-0885 (D9), inside delete_character's transaction: the character's whole items leave with it - equipment
		// keeps its provenance as destroyed, the rest loses it (its buy-back and bag rows go first, their keys point there) -
		// and its flags and quarantined copies keep their rows with the character unnamed. False on a failed call.
		[[nodiscard]] bool settle_deleted_items(std::int64_t character_id);

		// Input validation - stateless, so private static rather than instance methods.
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
		access_guard m_access; // HB-0886: bans, the ledger, the machine match
		std::string m_peer_address; // the request's session, as begin_request named it

		// Caches one cheap salted hash per account so a successful slow verify need not repeat; dropped on
		// password change so a stale proof cannot outlive the credentials it proved.
		std::unordered_map<std::int64_t, hb::shared::password::sha256_digest> m_verified;
		// Answers the password worker handed back for the request being handled; single-use, see end_request.
		std::vector<rejected_proof> m_rejected;
		std::vector<hashed_password> m_hashed;
		std::uint64_t m_owner = 0; // the session begin_request named; 0 = none
	};

} // namespace hb::server::login
