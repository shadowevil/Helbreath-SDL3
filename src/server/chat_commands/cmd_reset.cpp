#include "server/chat_commands/cmd_reset.h"

#include "server/chat_commands/command_target.h"
#include "server/world_runtime.h"

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>

namespace hb::server::chat_commands
{

	chat_command_result cmd_reset::execute(chat_command_context& context,
	                                       std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace net = hb::shared::net;
		chat_command_result result;
		result.code = net::chat_command_notice::command_failed;
		// the parser has checked the count and kinds: one word, then an optional player_name
		std::string word = args[what_at].text;
		std::ranges::transform(word, word.begin(),
		                       [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
		std::optional<world_runtime::gm_reset_kind> kind;
		std::string_view done_key;
		if (word == what_stat)
		{
			kind = world_runtime::gm_reset_kind::stat;
			done_key = done_stat_key;
		}
		else if (word == what_mastery)
		{
			kind = world_runtime::gm_reset_kind::mastery;
			done_key = done_mastery_key;
		}
		else if (word == what_profession)
		{
			kind = world_runtime::gm_reset_kind::profession;
			done_key = done_profession_key;
		}
		else if (word == what_level)
		{
			kind = world_runtime::gm_reset_kind::level;
			done_key = done_level_key;
		}
		if (!kind.has_value())
		{
			result.args = {std::string(fail_what_key)};
			return result;
		}
		const std::optional<command_target> target = resolve_command_target(context, args, player_at);
		const std::optional<world_runtime::gm_reset_outcome> outcome =
			target.has_value() ? context.world.gm_reset(target->character_id, *kind) : std::nullopt;
		if (!outcome.has_value())
		{
			result.args = {std::string(fail_player_key),
					plain_arg(target.has_value() ? target->name : args[player_at].text)};
			return result;
		}
		result.target_character_id = target->character_id;
		result.code = net::chat_command_notice::ok;
		result.args = {std::string(done_key), plain_arg(target->name)};
		if (*kind == world_runtime::gm_reset_kind::stat || *kind == world_runtime::gm_reset_kind::level)
		{
			result.args.push_back(std::to_string(outcome->points));
		}
		return result;
	}

} // namespace hb::server::chat_commands
