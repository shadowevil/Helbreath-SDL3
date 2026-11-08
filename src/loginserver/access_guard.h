#pragma once

#include "shared/db/database.h"
#include "shared/net/machine_profile.h"
#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"
#include "shared/util/password.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::server::login
{

	// HB-0886: who may log in. Bans, the connection ledger and the machine match, against hb_player
	// (.claude/scratch/server/hb0886/contract.md sect. 2-6). Every digest stored is HMAC-SHA256 with the server's
	// machine salt over the client's part digest; the account token never leaves the server.

	// Why a login or an entry is refused. The value is connection_ledger.outcome: never renumber.
	enum class access_refusal : std::uint8_t
	{
		none = 0,
		suspended = 1,
		account_banned = 2,
		machine_banned = 3,
		profile_missing = 4,
	};

	// connection_ledger.machine_flag: what a GM is shown about an admitted login. Never renumber.
	enum class machine_flag : std::uint8_t
	{
		none = 0,
		generic_only = 1, // every generic part matched a banned machine, no strong one did
		one_strong = 2,   // exactly one strong part matched a banned machine
	};

	// Strong parts matching one banned machine that refuse a login.
	inline constexpr std::size_t strong_parts_to_refuse = 2;
	// The machine salt: 32 bytes, 64 hex digits in loginserver.json.
	inline constexpr std::size_t machine_salt_bytes = hb::shared::password::sha256_digest_bytes;
	inline constexpr std::size_t account_token_size = 16;
	// Release refuses a login or entry without a readable fingerprint; Debug admits it (raw-wire test tools).
	inline constexpr bool require_machine_profile = hb::shared::net::build_gate_enforced;
	// How long a login's ledger row admits its one world entry: character select's idle time, so a replayed old row
	// gets nothing in (with fingerprints required; Debug falls back to a row of the entry's own).
	inline constexpr std::int64_t ledger_entry_window_seconds = 30 * 60;

	using machine_salt = std::array<std::uint8_t, machine_salt_bytes>;
	using machine_digest = hb::shared::password::sha256_digest;
	using account_token = std::array<std::uint8_t, account_token_size>;

	// One machine as the server stores it: each present part's salted digest, the generic set when all three generic
	// parts are present, and the received block's version and masks.
	struct stored_machine
	{
		bool has_profile = false;
		std::uint16_t present_mask = 0;
		std::uint16_t placeholder_mask = 0;
		std::array<std::optional<machine_digest>, hb::shared::net::machine_part_count> parts{};
		std::optional<machine_digest> generic_set;

		[[nodiscard]] std::size_t strong_count() const;
	};

	// One banned_machine_parts row a login's strong digest found.
	struct banned_part_hit
	{
		std::int64_t ban_id = 0;
		std::int64_t machine_index = 0;
		std::int64_t part_kind = 0;
	};

	// What the banned machines say about a login.
	struct machine_match
	{
		bool refuse = false;
		machine_flag flag = machine_flag::none;
		std::optional<std::int64_t> ban_id; // the ban that refused or flagged it
		bool read_failed = false;           // the banned-machine read failed: refused as a server error (fail closed)
	};

	// The rule (contract sect. 6): >= 2 distinct strong kinds of one banned machine refuse; exactly 1 flags; else a
	// generic-set hit flags generic-only. Pure, so the self-test pins it without a database.
	[[nodiscard]] machine_match match_banned_machine(std::span<const banned_part_hit> strong_hits,
	                                                 std::optional<std::int64_t> generic_ban_id);

	// A received block as stored with `salt`: placeholder digests dropped, every part salted, the generic set made.
	[[nodiscard]] stored_machine salt_machine(const machine_salt& salt,
	                                          const std::optional<hb::shared::net::machine_profile>& profile);

	// An account's standing ban, if any: the strongest active one (machine and permanent over temporary).
	struct account_ban_state
	{
		access_refusal refusal = access_refusal::none; // none, suspended or account_banned
		std::int64_t ends_at = 0;                      // suspended only
		std::int64_t ban_id = 0;
		bool read_failed = false; // the ban read failed: refused as a server error (fail closed)
	};

	struct login_admission
	{
		access_refusal refusal = access_refusal::none;
		std::int64_t suspended_until = 0;
		// the row written; -1 when a read or the write failed (no row, answered server_error)
		std::int64_t ledger_id = -1;
	};

	struct entry_admission
	{
		access_refusal refusal = access_refusal::none;
		std::int64_t suspended_until = 0;
		std::int64_t connection_id = -1; // -1 with no refusal: a read or the write failed, answered server_error
		// no ledger row, a foreign, refused, spent, stale, newer-superseded or other-address one: bad credentials
		bool ledger_refused = false;
	};

	class access_guard
	{
	public:
		access_guard(hb::shared::db::database& player_db, const machine_salt& salt);

		// A loginserver.json machine_salt: exactly 64 hex digits. nullopt otherwise.
		[[nodiscard]] static std::optional<machine_salt> parse_salt(std::string_view hex);
		// A fresh salt as 64 lowercase hex digits, for a first-run config.
		[[nodiscard]] static std::string generate_salt_hex();
		// Whether any salted digest exists (a banned machine part, or a ledger row with a part or generic set): a new
		// salt would orphan them. nullopt on a failed read (logged).
		[[nodiscard]] static std::optional<bool> has_machine_history(hb::shared::db::database& player_db);

		// The account's active ban at `now`.
		[[nodiscard]] account_ban_state account_ban(std::int64_t account_id, std::int64_t now);

		// The received block as stored: placeholder digests dropped, every part salted.
		[[nodiscard]] stored_machine store(const std::optional<hb::shared::net::machine_profile>& profile) const;

		// The banned machines' verdict on a stored machine: one indexed read, two when no strong part hit.
		[[nodiscard]] machine_match match(const stored_machine& machine);

		// A correct password's login: the ban checks, the fingerprint rule and the ledger row (written refused or not).
		[[nodiscard]] login_admission admit_login(std::int64_t account_id,
		                                          const std::optional<hb::shared::net::machine_profile>& profile,
		                                          const std::string& ip_address, std::optional<std::uint32_t> build_id,
		                                          bool require_profile, std::int64_t now);

		// An authorized enter-game: the ban checks again, and the login's ledger row takes the character. That row must
		// be the account's latest admitted login, unspent, from this address and within ledger_entry_window_seconds;
		// without fingerprints required (Debug) an unusable one gives the entry a row of its own.
		[[nodiscard]] entry_admission admit_entry(std::int64_t account_id, std::int64_t character_id,
		                                          std::optional<std::uint64_t> ledger_id, const std::string& ip_address,
		                                          std::optional<std::uint32_t> build_id, bool require_profile,
		                                          std::int64_t now);

#ifdef DEF_CLAUDE_TESTING
		// The match rule, the salting and the placeholder filter, without a database; false on a failure.
		[[nodiscard]] static bool self_test_rules();
		// The ban levels, the refusals, the ledger rows and an unban's parts against real hb_player tables (a verify
		// copy only: it writes bans on the two named accounts and lifts them again). False on a failure.
		[[nodiscard]] bool self_test_database(const std::string& account_name, const std::string& other_account_name);
#endif

	private:
		// The account's token, minted on first use; nullopt when neither the read nor the mint worked (logged).
		[[nodiscard]] std::optional<account_token> token_of(std::int64_t account_id, std::int64_t now);
		// No admitted row of the account is newer than `ledger_id`; nullopt on a failed read (logged).
		[[nodiscard]] std::optional<bool> is_latest_login(std::int64_t account_id, std::int64_t ledger_id);
		[[nodiscard]] std::optional<machine_digest> machine_id_of(std::int64_t account_id, const stored_machine& machine,
		                                                          std::int64_t now);
		// The ledger row's columns for a machine.
		[[nodiscard]] hb::shared::db::fields machine_fields(const stored_machine& machine) const;
		// The stored machine of a ledger row (its parts as read back).
		[[nodiscard]] static stored_machine machine_of_row(const hb::shared::db::row_set& rows,
		                                                   hb::shared::db::row_set::row_view row);

		hb::shared::db::database& m_player_db;
		machine_salt m_salt{};
#ifdef DEF_CLAUDE_TESTING
		// the self-test's stand-ins for a failed ban read and a failed banned-machine read
		bool m_test_fail_ban_read = false;
		bool m_test_fail_match_read = false;
#endif
	};

} // namespace hb::server::login
