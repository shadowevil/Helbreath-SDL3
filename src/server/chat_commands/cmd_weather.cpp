#include "server/chat_commands/cmd_weather.h"

#include "server/world_runtime.h"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <system_error>

namespace hb::server::chat_commands
{

	std::optional<double> cmd_weather::level_named(std::string_view text)
	{
		double level = 0.0;
		const char* last = text.data() + text.size();
		const std::from_chars_result parsed = std::from_chars(text.data(), last, level);
		if (parsed.ec != std::errc{} || parsed.ptr != last || !std::isfinite(level) || level < dry_level ||
		    level > heaviest_level)
		{
			return std::nullopt;
		}
		return level;
	}

	std::string cmd_weather::level_text(double level)
	{
		return std::format("{:.2f}", level);
	}

	chat_command_result cmd_weather::execute(chat_command_context& context,
	                                      std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace net = hb::shared::net;
		chat_command_result result;
		result.code = net::chat_command_notice::command_failed;
		const bool has_level = hb::shared::game::has_argument(args, level_at);
		const bool wants_clear = hb::shared::game::has_argument(args, clear_at) && args[clear_at].number != 0;
		if (has_level && wants_clear)
		{
			result.args = {std::string(fail_both_key)};
			return result;
		}
		std::optional<double> level;
		if (has_level)
		{
			level = level_named(args[level_at].text);
			if (!level.has_value())
			{
				result.code = net::chat_command_notice::bad_value;
				result.args = {std::string(fail_value_key), plain_arg(args[level_at].text)};
				return result;
			}
		}
		else if (wants_clear)
		{
			level = dry_level;
		}
		const std::optional<std::int64_t> map_id = context.world.map_of_character(context.character_id);
		if (!map_id.has_value())
		{
			return result; // the caller left the world mid-command
		}
		const std::string map_ref = content_ref(loc_argument_kind::map, context.world.map_label(*map_id));
		if (level.has_value())
		{
			if (!context.world.set_weather_level(*map_id, *level))
			{
				result.args = {std::string(fail_map_key), map_ref};
				return result;
			}
			result.code = net::chat_command_notice::ok;
			result.args = {std::string(ok_key), map_ref, level_text(*level)};
			return result;
		}
		const std::optional<double> current = context.world.weather_level_of(*map_id);
		if (!current.has_value())
		{
			result.args = {std::string(fail_map_key), map_ref};
			return result;
		}
		result.code = net::chat_command_notice::ok;
		result.args = {std::string(status_key), map_ref, level_text(*current)};
		return result;
	}

} // namespace hb::server::chat_commands
