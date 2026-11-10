#include "server/chat_commands/cmd_set_skill.h"

#include "server/chat_commands/command_target.h"
#include "server/world_runtime.h"

#include <optional>
#include <string>

namespace hb::server::chat_commands
{

	chat_command_result cmd_set_skill::execute(chat_command_context& context,
	                                           std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace net = hb::shared::net;
		chat_command_result result;
		result.code = net::chat_command_notice::command_failed;
		// the parser has checked the count and kinds: a word, an unsigned level, then an optional player_name
		const std::optional<std::int64_t> profession = context.world.profession_id_by_ref(args[profession_at].text);
		if (!profession.has_value())
		{
			result.args = {std::string(fail_profession_key), plain_arg(args[profession_at].text)};
			return result;
		}
		const std::optional<command_target> target = resolve_command_target(context, args, player_at);
		const std::optional<world_runtime::gm_profession_outcome> outcome =
			target.has_value()
				? context.world.gm_set_profession_skill(target->character_id, *profession, args[level_at].number)
				: std::nullopt;
		if (!outcome.has_value())
		{
			result.args = {std::string(fail_player_key),
					plain_arg(target.has_value() ? target->name : args[player_at].text)};
			return result;
		}
		result.target_character_id = target->character_id;
		result.code = net::chat_command_notice::ok;
		// No content kind names a profession, so its internal name travels plain (shown raw).
		std::string_view key = outcome->learned ? learned_key : ok_key;
		if (outcome->capped)
		{
			key = outcome->learned ? learned_capped_key : capped_key;
		}
		result.args = {std::string(key), plain_arg(target->name), plain_arg(outcome->internal_name),
		               std::to_string(outcome->skill)};
		if (outcome->capped)
		{
			result.args.push_back(plain_arg(args[level_at].text));
		}
		return result;
	}

} // namespace hb::server::chat_commands
