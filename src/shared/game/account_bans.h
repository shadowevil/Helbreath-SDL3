#pragma once

#include "shared/db/database.h"
#include "shared/net/protocol.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::game
{

	// HB-0886: account bans in hb_player (account_bans, banned_machine_parts), shared by the world server's /ban,
	// /unban and /baninfo and the login server's checks (.claude/scratch/server/hb0886/contract.md sect. 4-7).

	// account_bans.ban_level. Never renumber.
	enum class ban_level : std::uint8_t
	{
		temporary = 1,
		permanent = 2,
		machine = 3, // the account and every machine it used; always permanent
	};

	// banned_machine_parts.part_kind of a machine's generic set (1-5 are the strong part kinds).
	inline constexpr std::int64_t generic_set_part_kind = 9;
	// connection_ledger's column for each part kind, in kind order (kind 1 first); the first five are the strong parts.
	inline constexpr std::size_t ledger_part_count = 8;
	inline constexpr std::size_t ledger_strong_part_count = 5;
	inline constexpr std::array<std::string_view, ledger_part_count> ledger_part_columns = {
		"part_system_uuid", "part_boot_disk_serial", "part_nic_mac",   "part_os_install_id",
		"part_monitor_serial", "part_cpu_model",    "part_gpu_model", "part_ram_total"};

	// One active ban.
	struct active_ban
	{
		std::int64_t id = 0;
		ban_level level = ban_level::permanent;
		std::int64_t ends_at = 0; // temporary only
		std::string reason;
	};

	// An account's ban record at `now`: the strongest active ban (machine, then permanent, then the temporary that
	// ends last), and how many bans it holds that are lifted or ended. `read_failed` when the read failed (logged).
	struct ban_record
	{
		std::optional<active_ban> active;
		std::size_t earlier = 0;
		bool read_failed = false;
	};
	[[nodiscard]] ban_record read_ban_record(hb::shared::db::database& player_db, std::int64_t account_id,
	                                         std::int64_t now);

	// Who issues or lifts a ban.
	struct ban_actor
	{
		std::int64_t account_id = 0;
		std::optional<std::int64_t> character_id;
	};

	struct ban_request
	{
		std::int64_t account_id = 0;
		ban_level level = ban_level::permanent;
		std::int64_t ends_at = 0; // temporary only
		std::string reason;       // trimmed to the column by the caller
		ban_actor issuer;
		std::int64_t now = 0;
	};

	enum class ban_result : std::uint8_t
	{
		ok = 0,
		machine_active = 1, // the account already holds a machine ban: /unban first
		no_machines = 2,    // a machine ban, and the ledger has no machine of the account
		failed = 3,         // a database call failed; nothing was written (logged)
	};

	struct ban_outcome
	{
		ban_result result = ban_result::failed;
		std::int64_t ban_id = 0;
		std::size_t machines = 0; // a machine ban's snapshot
	};

	// Writes a ban in one transaction. An active temporary or permanent ban is lifted as superseded; a machine ban
	// snapshots every machine of the account's ledger into banned_machine_parts (one machine per account-machine id,
	// rows without one grouped by their strong parts; each machine's strong parts plus its generic set).
	[[nodiscard]] ban_outcome issue_ban(hb::shared::db::database& player_db, const ban_request& request);

	// Lifts every active ban of the account in one transaction and deletes their banned_machine_parts rows. The
	// number lifted, or nullopt when a call failed (nothing changed, logged).
	[[nodiscard]] std::optional<std::size_t> lift_bans(hb::shared::db::database& player_db, std::int64_t account_id,
	                                                   const ban_actor& lifter, const std::optional<std::string>& note,
	                                                   std::int64_t now);

	// The account's distinct machines in its ledger (what a machine ban would take).
	[[nodiscard]] std::optional<std::size_t> count_account_machines(hb::shared::db::database& player_db,
	                                                                std::int64_t account_id);

	// --- the GM commands' database half (/ban, /unban, /baninfo; contract sect. 7), run off the world's tick ---

	enum class ban_action : std::uint8_t
	{
		ban = 0,
		unban = 1,
		info = 2,
	};

	// What a command asks, already checked for its shape (durations, the machine rule) by the world.
	struct ban_command
	{
		ban_action action = ban_action::info;
		ban_actor caller;
		std::string target;      // a character name, or with by_account an account name
		bool by_account = false;
		ban_level level = ban_level::permanent;
		std::int64_t hours = 0;  // a temporary ban
		std::optional<std::string> text; // the ban's reason, or the unban's note
		std::int64_t now = 0;
	};

	// The caller's reply (a chatcmd.* key and its raw values) and, after a ban, the account whose sessions close and
	// pending entries drop; after an unban, the account freed again.
	struct ban_reply
	{
		hb::shared::net::chat_command_notice code = hb::shared::net::chat_command_notice::command_failed;
		std::vector<std::string> args;
		std::optional<std::int64_t> kick_account_id;
		std::int64_t kick_until = 0; // a temporary ban's end (Unix seconds); 0 = no end
		std::optional<std::int64_t> lifted_account_id;
		bool failed = false; // a database call failed: nothing was kept
	};

	// The caller's chat_command_log row (every column but the result), written in the command's own transaction.
	struct ban_audit
	{
		std::string table;
		hb::shared::db::fields row;
		std::string result_column;
		std::int64_t ok_result = 0;     // the result column when the reply is ok
		std::int64_t failed_result = 0; // otherwise
	};

	// Runs a command in one transaction with its audit row (contract 7.2); on a database failure everything rolls back
	// and the audit row alone records it.
	[[nodiscard]] ban_reply run_ban_command(hb::shared::db::database& player_db, const ban_command& command,
	                                        const std::optional<ban_audit>& audit);

	// The longest temporary ban, in hours (ten years).
	inline constexpr std::int64_t max_ban_hours = 87600;
	inline constexpr std::int64_t seconds_per_hour = 3600;
	inline constexpr std::int64_t hours_per_day = 24;

} // namespace hb::shared::game
