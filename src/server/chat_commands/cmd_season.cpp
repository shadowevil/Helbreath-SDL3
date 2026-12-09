#include "server/chat_commands/cmd_season.h"

#include "server/snow_season.h"
#include "server/world_runtime.h"

#include <chrono>
#include <format>
#include <optional>
#include <string>

namespace hb::server::chat_commands
{

	chat_command_result cmd_season::status_of(const world_runtime& world)
	{
		const snow_season& snow = world.snow_state();
		const season_point& season = snow.season();
		const std::string date = format_season_date(snow.season_date());
		const bool forced = snow.date_overridden();
		chat_command_result result;
		if (season.snow_falls)
		{
			const std::string_view key = forced ? status_forced_snow_key : status_real_snow_key;
			result.args = {std::string(key), date, std::format("{:.2f}", season.cap), std::format("{:.2f}", season.hold)};
			return result;
		}
		const std::string_view key = forced ? status_forced_rain_key : status_real_rain_key;
		result.args = {std::string(key), date};
		return result;
	}

	chat_command_result cmd_season::execute(chat_command_context& context,
	                                        std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace net = hb::shared::net;
		const bool has_date = hb::shared::game::has_argument(args, date_at);
		const bool wants_off = hb::shared::game::has_argument(args, off_at) && args[off_at].number != 0;
		if (has_date && wants_off)
		{
			chat_command_result refused;
			refused.code = net::chat_command_notice::command_failed;
			refused.args = {std::string(fail_both_key)};
			return refused;
		}
		if (has_date)
		{
			const std::optional<std::chrono::year_month_day> date = parse_season_date(args[date_at].text);
			if (!date.has_value())
			{
				chat_command_result refused;
				refused.code = net::chat_command_notice::bad_value;
				refused.args = {std::string(fail_date_key), plain_arg(args[date_at].text)};
				return refused;
			}
			context.world.set_season_date(date);
		}
		else if (wants_off)
		{
			context.world.set_season_date(std::nullopt);
		}
		return status_of(context.world);
	}

} // namespace hb::server::chat_commands
