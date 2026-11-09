#include "server/chat_commands/cmd_holiday.h"

#include "server/world_runtime.h"

#include "shared/game/holiday.h"
#include "shared/util/ascii.h"

#include <optional>
#include <string>

namespace hb::server::chat_commands
{

	std::optional<hb::shared::game::holiday> cmd_holiday::holiday_named(std::string_view text)
	{
		for (const hb::shared::game::holiday candidate : all_holidays)
		{
			if (hb::shared::ascii::iequals(text, hb::shared::game::holiday_tag(candidate)))
			{
				return candidate;
			}
		}
		return std::nullopt;
	}

	chat_command_result cmd_holiday::execute(chat_command_context& context,
	                                         std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		chat_command_result result;
		const bool has_tag = game::has_argument(args, holiday_at);
		const bool wants_auto = game::has_argument(args, auto_at) && args[auto_at].number != 0;
		if (has_tag && wants_auto)
		{
			result.code = net::chat_command_notice::command_failed;
			result.args = {std::string(fail_both_key)};
			return result;
		}
		if (wants_auto)
		{
			context.world.set_forced_holiday(std::nullopt);
			result.args = {std::string(ok_auto_key), std::string(game::holiday_tag(context.world.active_holiday()))};
			return result;
		}
		if (has_tag)
		{
			const std::optional<game::holiday> named = holiday_named(args[holiday_at].text);
			if (!named.has_value())
			{
				result.code = net::chat_command_notice::command_failed;
				result.args = {std::string(fail_unknown_key), plain_arg(args[holiday_at].text)};
				return result;
			}
			context.world.set_forced_holiday(*named);
			result.args = {std::string(ok_key), std::string(game::holiday_tag(*named))};
			return result;
		}
		const std::string_view status_key = context.world.holiday_forced() ? status_forced_key : status_scheduled_key;
		result.args = {std::string(status_key), std::string(game::holiday_tag(context.world.active_holiday()))};
		return result;
	}

} // namespace hb::server::chat_commands
