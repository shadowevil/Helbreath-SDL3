#include "server/chat_commands/cmd_ban.h"

#include "shared/game/account_bans.h"
#include "shared/util/unix_time.h"

#include <cstdint>
#include <string>
#include <utility>

namespace hb::server::chat_commands
{

	namespace
	{
		namespace game = hb::shared::game;

		[[nodiscard]] game::ban_command command_of(const chat_command_context& context, game::ban_action action,
		                                           std::span<const game::parsed_argument> args, std::size_t player_at,
		                                           std::size_t account_at)
		{
			game::ban_command command;
			command.action = action;
			command.caller = game::ban_actor{context.account_id, context.character_id};
			command.target = args[player_at].text;
			command.by_account = game::has_argument(args, account_at) && args[account_at].number != 0;
			command.now = hb::shared::util::to_db(hb::shared::util::now_unix_seconds());
			return command;
		}

		// the dispatch runs the job with its audit row and answers later
		[[nodiscard]] chat_command_result deferred_to(game::ban_command command)
		{
			chat_command_result result;
			result.deferred = true;
			result.ban_job = std::move(command);
			return result;
		}

		[[nodiscard]] chat_command_result refused(std::string_view key, std::vector<std::string> values = {})
		{
			chat_command_result result;
			result.code = hb::shared::net::chat_command_notice::command_failed;
			result.args = {std::string(key)};
			for (const std::string& value : values)
			{
				result.args.push_back(plain_arg(value)); // HB-0902: values may echo typed text
			}
			return result;
		}
	} // namespace

	chat_command_result cmd_ban::execute(chat_command_context& context, std::span<const game::parsed_argument> args)
	{
		// the parser has checked the kinds; the duration rules are this command's
		const bool hours = game::has_argument(args, hours_at);
		const bool days = game::has_argument(args, days_at);
		const bool machine = game::has_argument(args, machine_at) && args[machine_at].number != 0;
		if (hours && days)
		{
			return refused(fail_duration_both_key);
		}
		if (machine && (hours || days))
		{
			return refused(fail_machine_duration_key);
		}
		game::ban_command command = command_of(context, game::ban_action::ban, args, player_at, account_at);
		command.text = args[reason_at].text;
		command.level = machine ? game::ban_level::machine : game::ban_level::permanent;
		if (hours || days)
		{
			const std::int64_t amount = hours ? args[hours_at].number : args[days_at].number;
			// checked before the multiply, so a huge day count cannot overflow
			const std::int64_t most = days ? game::max_ban_hours / game::hours_per_day : game::max_ban_hours;
			if (amount <= 0 || amount > most)
			{
				return refused(fail_duration_key, {std::to_string(game::max_ban_hours)});
			}
			command.level = game::ban_level::temporary;
			command.hours = days ? amount * game::hours_per_day : amount;
		}
		return deferred_to(std::move(command));
	}

	chat_command_result cmd_unban::execute(chat_command_context& context, std::span<const game::parsed_argument> args)
	{
		game::ban_command command = command_of(context, game::ban_action::unban, args, player_at, account_at);
		if (game::has_argument(args, note_at))
		{
			command.text = args[note_at].text;
		}
		return deferred_to(std::move(command));
	}

	chat_command_result cmd_ban_info::execute(chat_command_context& context, std::span<const game::parsed_argument> args)
	{
		return deferred_to(command_of(context, game::ban_action::info, args, player_at, account_at));
	}

} // namespace hb::server::chat_commands
