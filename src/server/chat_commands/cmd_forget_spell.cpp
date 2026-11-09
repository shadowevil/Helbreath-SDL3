#include "server/chat_commands/cmd_forget_spell.h"

#include "server/chat_commands/command_target.h"
#include "server/world_runtime.h"

#include "shared/util/ascii.h"

#include <optional>
#include <string>

namespace hb::server::chat_commands
{

	chat_command_result cmd_forget_spell::execute(chat_command_context& context,
	                                              std::span<const hb::shared::game::parsed_argument> args)
	{
		chat_command_result result;
		result.code = hb::shared::net::chat_command_notice::command_failed;
		// the parser has checked the count and kinds: a text_word spell, then an optional player_name
		const std::optional<command_target> target = resolve_command_target(context, args, player_at);
		if (!target.has_value())
		{
			result.args = {std::string(fail_player_key), plain_arg(args[player_at].text)};
			return result;
		}
		result.target_character_id = target->character_id;
		if (hb::shared::ascii::iequals(args[spell_at].text, spell_ref_all))
		{
			return forget_all(context, target->character_id, target->name);
		}
		const spell_definition* spell = context.world.spell_by_ref(args[spell_at].text);
		if (spell == nullptr)
		{
			result.args = {std::string(fail_spell_key), plain_arg(args[spell_at].text)};
			return result;
		}
		const std::optional<bool> forgot = context.world.gm_forget_spell(target->character_id, spell->id);
		if (!forgot.has_value())
		{
			result.args = {std::string(fail_player_key), plain_arg(target->name)};
			return result;
		}
		if (!*forgot)
		{
			result.args = {std::string(fail_unknown_key), plain_arg(target->name),
					content_ref(loc_argument_kind::spell, spell->spell_name)};
			return result;
		}
		result.code = hb::shared::net::chat_command_notice::ok;
		result.args = {std::string(ok_key), plain_arg(target->name),
				content_ref(loc_argument_kind::spell, spell->spell_name)};
		return result;
	}

	chat_command_result cmd_forget_spell::forget_all(chat_command_context& context, std::int64_t target,
	                                                 const std::string& target_name)
	{
		chat_command_result result;
		result.code = hb::shared::net::chat_command_notice::command_failed;
		result.target_character_id = target;
		const std::optional<int> forgot = context.world.gm_forget_all_spells(target);
		if (!forgot.has_value())
		{
			result.args = {std::string(fail_player_key), plain_arg(target_name)};
			return result;
		}
		if (*forgot == 0)
		{
			result.args = {std::string(fail_none_key), plain_arg(target_name)};
			return result;
		}
		result.code = hb::shared::net::chat_command_notice::ok;
		result.args = {std::string(ok_all_key), plain_arg(target_name), std::to_string(*forgot)};
		return result;
	}

} // namespace hb::server::chat_commands
