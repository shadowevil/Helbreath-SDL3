#include "server/chat_commands/cmd_snow.h"

#include "server/world_runtime.h"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <system_error>

namespace hb::server::chat_commands
{

	std::optional<double> cmd_snow::depth_named(std::string_view text)
	{
		double depth = 0.0;
		const char* last = text.data() + text.size();
		const std::from_chars_result parsed = std::from_chars(text.data(), last, depth);
		if (parsed.ec != std::errc{} || parsed.ptr != last || !std::isfinite(depth) || depth < bare_depth ||
		    depth > deepest_depth)
		{
			return std::nullopt;
		}
		return depth;
	}

	std::string cmd_snow::depth_text(double depth)
	{
		return std::format("{:.2f}", depth);
	}

	chat_command_result cmd_snow::execute(chat_command_context& context,
	                                      std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace net = hb::shared::net;
		chat_command_result result;
		result.code = net::chat_command_notice::command_failed;
		const bool has_depth = hb::shared::game::has_argument(args, depth_at);
		const bool wants_clear = hb::shared::game::has_argument(args, clear_at) && args[clear_at].number != 0;
		if (has_depth && wants_clear)
		{
			result.args = {std::string(fail_both_key)};
			return result;
		}
		std::optional<double> depth;
		if (has_depth)
		{
			depth = depth_named(args[depth_at].text);
			if (!depth.has_value())
			{
				result.code = net::chat_command_notice::bad_value;
				result.args = {std::string(fail_value_key), plain_arg(args[depth_at].text)};
				return result;
			}
		}
		else if (wants_clear)
		{
			depth = bare_depth;
		}
		const std::optional<std::int64_t> map_id = context.world.map_of_character(context.character_id);
		if (!map_id.has_value())
		{
			return result; // the caller left the world mid-command
		}
		const std::string map_ref = content_ref(loc_argument_kind::map, context.world.map_label(*map_id));
		if (depth.has_value())
		{
			if (!context.world.set_snow_depth(*map_id, *depth))
			{
				result.args = {std::string(fail_map_key), map_ref};
				return result;
			}
			result.code = net::chat_command_notice::ok;
			result.args = {std::string(ok_key), map_ref, depth_text(*depth)};
			return result;
		}
		const std::optional<double> current = context.world.snow_depth_of(*map_id);
		if (!current.has_value())
		{
			result.args = {std::string(fail_map_key), map_ref};
			return result;
		}
		result.code = net::chat_command_notice::ok;
		result.args = {std::string(status_key), map_ref, depth_text(*current)};
		return result;
	}

} // namespace hb::server::chat_commands
