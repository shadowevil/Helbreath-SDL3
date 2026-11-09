#include "shared/game/account_bans.h"

#include "shared/game/loc_reference.h"
#include "shared/util/log.h"

#include <chrono>
#include <format>
#include <map>
#include <set>
#include <utility>

namespace hb::shared::game
{

	namespace
	{
		namespace db = hb::shared::db;

		constexpr std::string_view bans_table = "account_bans";
		constexpr std::string_view banned_parts_table = "banned_machine_parts";
		constexpr std::string_view ledger_table = "connection_ledger";
		// the lift_note of a ban a newer one replaced
		constexpr std::string_view superseded_note = "superseded";

		// One account_bans row as read.
		struct ban_row
		{
			std::int64_t id = 0;
			ban_level level = ban_level::permanent;
			std::int64_t ends_at = 0;
			bool lifted = false;
			std::string reason;

			[[nodiscard]] bool active_at(std::int64_t now) const
			{
				return !lifted && (level != ban_level::temporary || ends_at > now);
			}
		};

		// Strength order: a machine ban over a permanent one over a temporary one; among temporaries the later end.
		[[nodiscard]] bool stronger(const ban_row& a, const ban_row& b)
		{
			if (a.level != b.level)
			{
				return static_cast<int>(a.level) > static_cast<int>(b.level);
			}
			return a.ends_at > b.ends_at;
		}

		[[nodiscard]] std::optional<std::vector<ban_row>> read_bans(db::database& player_db, std::int64_t account_id)
		{
			const db::row_set rows = player_db.select_rows(std::string(bans_table),
			                                               {"id", "ban_level", "ends_at", "lifted_at", "reason"},
			                                               {{"account_id", account_id}});
			if (player_db.last_failure().kind != db::failure_kind::none)
			{
				log::error("bans: reading the bans of account {} failed", account_id);
				return std::nullopt;
			}
			std::vector<ban_row> bans;
			for (const db::row_set::row_view row : rows)
			{
				ban_row ban;
				ban.id = row.int64(rows.column("id"));
				ban.level = static_cast<ban_level>(row.int64(rows.column("ban_level")));
				ban.ends_at = row.is_null(rows.column("ends_at")) ? 0 : row.int64(rows.column("ends_at"));
				ban.lifted = !row.is_null(rows.column("lifted_at"));
				ban.reason = row.text(rows.column("reason"));
				bans.push_back(std::move(ban));
			}
			return bans;
		}

		[[nodiscard]] db::value cell_of(const std::optional<std::int64_t>& value)
		{
			return value.has_value() ? db::value(*value) : db::value(nullptr);
		}

		// Lifts one ban; false on a failed call.
		[[nodiscard]] bool lift(db::database& player_db, std::int64_t ban_id, const ban_actor& lifter,
		                        const std::optional<std::string>& note, std::int64_t now)
		{
			const db::fields values{{"lifted_at", now},
			                        {"lifted_by_account_id", lifter.account_id},
			                        {"lifted_by_character_id", cell_of(lifter.character_id)},
			                        {"lift_note", note.has_value() ? db::value(*note) : db::value(nullptr)}};
			return player_db.update(std::string(bans_table), values, {{"id", ban_id}}) >= 0 &&
			       player_db.remove(std::string(banned_parts_table), {{"ban_id", ban_id}}) >= 0;
		}

		// One machine of the ledger: its newest strong parts and generic set.
		struct ledger_machine
		{
			std::array<std::optional<std::vector<std::uint8_t>>, ledger_strong_part_count> strong{};
			std::optional<std::vector<std::uint8_t>> generic_set;
		};

		// The account's machines, by account-machine id (rows without one keyed by their strong parts); rows with no
		// strong part name no machine. nullopt on a failed read.
		[[nodiscard]] std::optional<std::vector<ledger_machine>> ledger_machines(db::database& player_db,
		                                                                         std::int64_t account_id)
		{
			std::vector<std::string> columns = {"account_machine_id", "generic_set"};
			for (std::size_t slot = 0; slot < ledger_strong_part_count; ++slot)
			{
				columns.emplace_back(ledger_part_columns[slot]);
			}
			const db::row_set rows =
				player_db.select_rows(std::string(ledger_table), columns, {{"account_id", account_id}});
			if (player_db.last_failure().kind != db::failure_kind::none)
			{
				log::error("bans: reading the ledger of account {} failed", account_id);
				return std::nullopt;
			}
			// the rows come in id order, so a later row of one machine overwrites an earlier one: the newest parts win
			std::map<std::vector<std::uint8_t>, ledger_machine> machines;
			for (const db::row_set::row_view row : rows)
			{
				ledger_machine machine;
				std::vector<std::uint8_t> strong_key;
				bool any = false;
				for (std::size_t slot = 0; slot < ledger_strong_part_count; ++slot)
				{
					const db::column_index column = rows.column(ledger_part_columns[slot]);
					if (row.is_null(column))
					{
						continue;
					}
					machine.strong[slot] = row.blob(column);
					strong_key.push_back(static_cast<std::uint8_t>(slot));
					strong_key.insert(strong_key.end(), machine.strong[slot]->begin(), machine.strong[slot]->end());
					any = true;
				}
				if (!any)
				{
					continue;
				}
				if (!row.is_null(rows.column("generic_set")))
				{
					machine.generic_set = row.blob(rows.column("generic_set"));
				}
				const db::column_index id_column = rows.column("account_machine_id");
				std::vector<std::uint8_t> key = row.is_null(id_column) ? std::move(strong_key) : row.blob(id_column);
				// a leading marker keeps the two key families apart
				key.insert(key.begin(), static_cast<std::uint8_t>(row.is_null(id_column) ? 0 : 1));
				machines[std::move(key)] = std::move(machine);
			}
			std::vector<ledger_machine> listed;
			listed.reserve(machines.size());
			for (auto& [key, machine] : machines)
			{
				listed.push_back(std::move(machine));
			}
			return listed;
		}
	} // namespace

	ban_record read_ban_record(db::database& player_db, std::int64_t account_id, std::int64_t now)
	{
		ban_record record;
		const std::optional<std::vector<ban_row>> bans = read_bans(player_db, account_id);
		if (!bans.has_value())
		{
			record.read_failed = true;
			return record;
		}
		const ban_row* strongest = nullptr;
		for (const ban_row& ban : *bans)
		{
			if (!ban.active_at(now))
			{
				++record.earlier;
				continue;
			}
			if (strongest == nullptr || stronger(ban, *strongest))
			{
				strongest = &ban;
			}
		}
		if (strongest != nullptr)
		{
			record.active = active_ban{strongest->id, strongest->level, strongest->ends_at, strongest->reason};
		}
		return record;
	}

	namespace
	{
		// issue_ban's writes, inside a transaction the caller holds and commits only on ok.
		[[nodiscard]] ban_outcome issue_ban_in(db::database& player_db, const ban_request& request)
		{
			ban_outcome outcome;
			const std::optional<std::vector<ban_row>> bans = read_bans(player_db, request.account_id);
			if (!bans.has_value())
			{
				return outcome;
			}
			for (const ban_row& ban : *bans)
			{
				if (ban.active_at(request.now) && ban.level == ban_level::machine)
				{
					outcome.result = ban_result::machine_active;
					return outcome;
				}
			}
			std::vector<ledger_machine> machines;
			if (request.level == ban_level::machine)
			{
				std::optional<std::vector<ledger_machine>> read = ledger_machines(player_db, request.account_id);
				if (!read.has_value())
				{
					return outcome;
				}
				if (read->empty())
				{
					outcome.result = ban_result::no_machines;
					return outcome;
				}
				machines = std::move(*read);
			}
			for (const ban_row& ban : *bans)
			{
				if (ban.active_at(request.now) &&
				    !lift(player_db, ban.id, request.issuer, std::string(superseded_note), request.now))
				{
					return outcome;
				}
			}
			const bool temporary = request.level == ban_level::temporary;
			const std::int64_t ban_id = player_db.insert(
				std::string(bans_table),
				{{"account_id", request.account_id},
				 {"ban_level", static_cast<std::int64_t>(request.level)},
				 {"starts_at", request.now},
				 {"ends_at", temporary ? db::value(request.ends_at) : db::value(nullptr)},
				 {"reason", request.reason},
				 {"note", nullptr},
				 {"issued_by_account_id", request.issuer.account_id},
				 {"issued_by_character_id", cell_of(request.issuer.character_id)}});
			if (ban_id < 0)
			{
				return outcome;
			}
			std::vector<db::value_row> parts;
			for (std::size_t index = 0; index < machines.size(); ++index)
			{
				const ledger_machine& machine = machines[index];
				for (std::size_t slot = 0; slot < ledger_strong_part_count; ++slot)
				{
					if (machine.strong[slot].has_value())
					{
						parts.push_back({ban_id, static_cast<std::int64_t>(index), static_cast<std::int64_t>(slot + 1),
						                 *machine.strong[slot]});
					}
				}
				if (machine.generic_set.has_value())
				{
					parts.push_back({ban_id, static_cast<std::int64_t>(index), generic_set_part_kind, *machine.generic_set});
				}
			}
			if (!parts.empty() &&
			    player_db.insert_many(std::string(banned_parts_table), {"ban_id", "machine_index", "part_kind", "part_digest"},
			                          std::move(parts)) < 0)
			{
				return outcome;
			}
			outcome.result = ban_result::ok;
			outcome.ban_id = ban_id;
			outcome.machines = machines.size();
			return outcome;
		}

		// lift_bans' writes, inside a transaction the caller holds.
		[[nodiscard]] std::optional<std::size_t> lift_bans_in(db::database& player_db, std::int64_t account_id,
		                                                      const ban_actor& lifter,
		                                                      const std::optional<std::string>& note, std::int64_t now)
		{
			const std::optional<std::vector<ban_row>> bans = read_bans(player_db, account_id);
			if (!bans.has_value())
			{
				return std::nullopt;
			}
			std::size_t lifted = 0;
			for (const ban_row& ban : *bans)
			{
				if (!ban.active_at(now))
				{
					continue;
				}
				if (!lift(player_db, ban.id, lifter, note, now))
				{
					return std::nullopt;
				}
				++lifted;
			}
			return lifted;
		}
	} // namespace

	ban_outcome issue_ban(db::database& player_db, const ban_request& request)
	{
		db::database::transaction guard(player_db);
		ban_outcome outcome = issue_ban_in(player_db, request);
		if (outcome.result == ban_result::ok && !guard.commit())
		{
			outcome = ban_outcome{};
		}
		return outcome;
	}

	std::optional<std::size_t> lift_bans(db::database& player_db, std::int64_t account_id, const ban_actor& lifter,
	                                     const std::optional<std::string>& note, std::int64_t now)
	{
		db::database::transaction guard(player_db);
		const std::optional<std::size_t> lifted = lift_bans_in(player_db, account_id, lifter, note, now);
		if (!lifted.has_value() || !guard.commit())
		{
			return std::nullopt;
		}
		return lifted;
	}

	std::optional<std::size_t> count_account_machines(db::database& player_db, std::int64_t account_id)
	{
		const std::optional<std::vector<ledger_machine>> machines = ledger_machines(player_db, account_id);
		if (!machines.has_value())
		{
			return std::nullopt;
		}
		return machines->size();
	}

	namespace
	{
		using hb::shared::net::chat_command_notice;

		// Reply keys (hb_world localization, 0214; contract sect. 7.3).
		constexpr std::string_view ban_done_temporary_key = "chatcmd.ban.done.temporary";
		constexpr std::string_view ban_done_permanent_key = "chatcmd.ban.done.permanent";
		constexpr std::string_view ban_done_machine_key = "chatcmd.ban.done.machine";
		constexpr std::string_view ban_not_found_key = "chatcmd.ban.fail.not_found";
		constexpr std::string_view ban_machine_active_key = "chatcmd.ban.fail.machine_active";
		constexpr std::string_view ban_no_machines_key = "chatcmd.ban.fail.no_machines";
		constexpr std::string_view ban_self_key = "chatcmd.ban.fail.self";
		constexpr std::string_view unban_done_key = "chatcmd.unban.done";
		constexpr std::string_view unban_not_found_key = "chatcmd.unban.fail.not_found";
		constexpr std::string_view unban_none_key = "chatcmd.unban.fail.none";
		constexpr std::string_view baninfo_none_key = "chatcmd.baninfo.none";
		constexpr std::string_view baninfo_temporary_key = "chatcmd.baninfo.temporary";
		constexpr std::string_view baninfo_permanent_key = "chatcmd.baninfo.permanent";
		constexpr std::string_view baninfo_machine_key = "chatcmd.baninfo.machine";
		constexpr std::string_view baninfo_not_found_key = "chatcmd.baninfo.fail.not_found";
		// the column caps (models.h ban_reason_max_length / ban_note_max_length)
		constexpr std::size_t reason_max_length = 200;
		constexpr std::size_t note_max_length = 500;

		struct resolved_account
		{
			std::int64_t id = 0;
			std::string name;
		};

		// The account a command names: by account name, or the character's account. nullopt when none (or a failed read).
		[[nodiscard]] std::optional<resolved_account> resolve_account(db::database& player_db, const std::string& target,
		                                                              bool by_account)
		{
			std::optional<std::int64_t> id;
			if (by_account)
			{
				const db::row_set rows = player_db.select_rows("accounts", {"id", "name"}, {{"name", target}}, 1);
				if (rows.empty())
				{
					return std::nullopt;
				}
				return resolved_account{rows[0].int64(rows.column("id")), rows[0].text(rows.column("name"))};
			}
			const db::row_set characters = player_db.select_rows("characters", {"account_id"}, {{"name", target}}, 1);
			if (characters.empty())
			{
				return std::nullopt;
			}
			id = characters[0].int64(characters.column("account_id"));
			const db::row_set rows = player_db.select_rows("accounts", {"name"}, {{"id", *id}}, 1);
			if (rows.empty())
			{
				return std::nullopt;
			}
			return resolved_account{*id, rows[0].text(rows.column("name"))};
		}

		[[nodiscard]] ban_reply reply(chat_command_notice code, std::vector<std::string> args)
		{
			ban_reply out;
			out.code = code;
			out.args = std::move(args);
			return out;
		}

		// A database call failed: nothing of the command is kept (logged where it failed).
		[[nodiscard]] ban_reply failed_reply()
		{
			ban_reply out = reply(chat_command_notice::command_failed, {});
			out.failed = true;
			return out;
		}

		[[nodiscard]] std::string capped(const std::optional<std::string>& text, std::size_t cap)
		{
			const std::string value = text.value_or(std::string{});
			return value.size() > cap ? value.substr(0, cap) : value;
		}

		// "YYYY-MM-DD HH:MM", UTC.
		[[nodiscard]] std::string utc_minutes(std::int64_t unix_seconds)
		{
			const std::chrono::sys_seconds at{std::chrono::seconds(unix_seconds)};
			return std::format("{:%Y-%m-%d %H:%M}", std::chrono::floor<std::chrono::minutes>(at));
		}

		[[nodiscard]] ban_reply run_ban(db::database& player_db, const ban_command& command,
		                                const resolved_account& account)
		{
			if (account.id == command.caller.account_id)
			{
				return reply(chat_command_notice::command_failed, {std::string(ban_self_key)});
			}
			ban_request request;
			request.account_id = account.id;
			request.level = command.level;
			request.ends_at = command.now + command.hours * seconds_per_hour;
			request.reason = capped(command.text, reason_max_length);
			request.issuer = command.caller;
			request.now = command.now;
			const ban_outcome outcome = issue_ban_in(player_db, request);
			switch (outcome.result)
			{
			case ban_result::ok:
				break;
			case ban_result::machine_active:
				return reply(chat_command_notice::command_failed,
				             {std::string(ban_machine_active_key), command.target, account.name});
			case ban_result::no_machines:
				return reply(chat_command_notice::command_failed,
				             {std::string(ban_no_machines_key), command.target, account.name});
			case ban_result::failed:
				return failed_reply();
			}
			ban_reply done;
			done.code = chat_command_notice::ok;
			done.kick_account_id = account.id;
			done.kick_until = command.level == ban_level::temporary ? request.ends_at : 0;
			const std::string ban_id = std::to_string(outcome.ban_id);
			switch (command.level)
			{
			case ban_level::temporary:
				done.args = {std::string(ban_done_temporary_key), command.target, account.name,
				             std::to_string(command.hours), ban_id};
				break;
			case ban_level::permanent:
				done.args = {std::string(ban_done_permanent_key), command.target, account.name, ban_id};
				break;
			case ban_level::machine:
				done.args = {std::string(ban_done_machine_key), command.target, account.name,
				             std::to_string(outcome.machines), ban_id};
				break;
			}
			return done;
		}

		[[nodiscard]] ban_reply run_unban(db::database& player_db, const ban_command& command,
		                                  const resolved_account& account)
		{
			const std::optional<std::string> note =
				command.text.has_value() ? std::optional<std::string>(capped(command.text, note_max_length)) : std::nullopt;
			const std::optional<std::size_t> lifted =
				lift_bans_in(player_db, account.id, command.caller, note, command.now);
			if (!lifted.has_value())
			{
				return failed_reply();
			}
			if (*lifted == 0)
			{
				return reply(chat_command_notice::command_failed, {std::string(unban_none_key), command.target, account.name});
			}
			ban_reply done = reply(chat_command_notice::ok,
			                       {std::string(unban_done_key), command.target, account.name, std::to_string(*lifted)});
			done.lifted_account_id = account.id;
			return done;
		}

		[[nodiscard]] ban_reply run_info(db::database& player_db, const ban_command& command,
		                                 const resolved_account& account)
		{
			const ban_record record = read_ban_record(player_db, account.id, command.now);
			if (record.read_failed)
			{
				return failed_reply();
			}
			if (!record.active.has_value())
			{
				return reply(chat_command_notice::ok,
				             {std::string(baninfo_none_key), command.target, account.name, std::to_string(record.earlier)});
			}
			const active_ban& ban = *record.active;
			switch (ban.level)
			{
			case ban_level::temporary:
				return reply(chat_command_notice::ok, {std::string(baninfo_temporary_key), command.target, account.name,
				                                       utc_minutes(ban.ends_at), ban.reason});
			case ban_level::permanent:
				return reply(chat_command_notice::ok,
				             {std::string(baninfo_permanent_key), command.target, account.name, ban.reason});
			case ban_level::machine:
				break;
			}
			const db::row_set parts =
				player_db.select_rows(std::string(banned_parts_table), {"machine_index"}, {{"ban_id", ban.id}});
			std::set<std::int64_t> machines;
			for (const db::row_set::row_view row : parts)
			{
				machines.insert(row.int64(parts.column("machine_index")));
			}
			return reply(chat_command_notice::ok, {std::string(baninfo_machine_key), command.target, account.name,
			                                       std::to_string(machines.size()), ban.reason});
		}
	} // namespace

	namespace
	{
		[[nodiscard]] ban_reply run_command_unechoed(db::database& player_db, const ban_command& command)
		{
			const std::optional<resolved_account> account = resolve_account(player_db, command.target, command.by_account);
			if (!account.has_value())
			{
				const std::string_view key = command.action == ban_action::ban     ? ban_not_found_key
				                             : command.action == ban_action::unban ? unban_not_found_key
				                                                                   : baninfo_not_found_key;
				return reply(chat_command_notice::command_failed, {std::string(key), command.target});
			}
			switch (command.action)
			{
			case ban_action::ban:
				return run_ban(player_db, command, *account);
			case ban_action::unban:
				return run_unban(player_db, command, *account);
			case ban_action::info:
				return run_info(player_db, command, *account);
			}
			return failed_reply();
		}

		// HB-0902: the reply's arguments after its key echo typed names and reasons, so none may read as a typed token
		constexpr std::size_t reply_echo_from = 1;

		[[nodiscard]] ban_reply run_command_in(db::database& player_db, const ban_command& command)
		{
			ban_reply out = run_command_unechoed(player_db, command);
			for (std::size_t at = reply_echo_from; at < out.args.size(); ++at)
			{
				out.args[at] = loc_reference::plain_arg(out.args[at]);
			}
			return out;
		}

		[[nodiscard]] bool write_audit(db::database& player_db, const ban_audit& audit, const ban_reply& out)
		{
			db::fields row = audit.row;
			row[audit.result_column] = out.code == chat_command_notice::ok ? audit.ok_result : audit.failed_result;
			if (player_db.insert(audit.table, row) < 0)
			{
				log::error("bans: the command's audit row could not be written");
				return false;
			}
			return true;
		}
	} // namespace

	ban_reply run_ban_command(db::database& player_db, const ban_command& command, const std::optional<ban_audit>& audit)
	{
		ban_reply out;
		{
			// the command's writes and its audit row commit together (contract 7.2)
			db::database::transaction guard(player_db);
			out = run_command_in(player_db, command);
			if (!out.failed && (!audit.has_value() || write_audit(player_db, *audit, out)) && guard.commit())
			{
				return out;
			}
		}
		// rolled back: nothing of the command stays; the audit row records the failure on its own
		out = failed_reply();
		if (audit.has_value())
		{
			static_cast<void>(write_audit(player_db, *audit, out));
		}
		return out;
	}

} // namespace hb::shared::game
