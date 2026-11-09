#include "server/chat_commands/cmd_learn_spell.h"

#include "server/chat_commands/command_target.h"
#include "server/world_runtime.h"

#include "shared/util/ascii.h"

#include <optional>
#include <string>

namespace hb::server::chat_commands
{

	chat_command_result cmd_learn_spell::execute(chat_command_context& context,
	                                             std::span<const hb::shared::game::parsed_argument> args)
	{
		chat_command_result result;
		result.code = hb::shared::net::chat_command_notice::command_failed;
		// the parser has checked the count and kinds: a text_word spell, then an optional player_name and boolean
		const std::optional<command_target> target = resolve_command_target(context, args, player_at);
		if (!target.has_value())
		{
			result.args = {std::string(fail_player_key), plain_arg(args[player_at].text)};
			return result;
		}
		const bool force = hb::shared::game::has_argument(args, force_at) && args[force_at].number != 0;
		const std::string& spell_text = args[spell_at].text;
		if (hb::shared::ascii::iequals(spell_text, spell_ref_all))
		{
			return learn_all(context, target->character_id, target->name, force);
		}
		const spell_definition* spell = context.world.spell_by_ref(spell_text);
		if (spell == nullptr)
		{
			result.target_character_id = target->character_id;
			result.args = {std::string(fail_spell_key), plain_arg(spell_text)};
			return result;
		}
		return learn_one(context, target->character_id, target->name, *spell, force);
	}

	chat_command_result cmd_learn_spell::learn_all(chat_command_context& context, std::int64_t target,
	                                               const std::string& target_name, bool force)
	{
		chat_command_result result;
		result.code = hb::shared::net::chat_command_notice::command_failed;
		result.target_character_id = target;
		const std::optional<int> taught = context.world.gm_learn_all_spells(target, force);
		if (!taught.has_value())
		{
			result.args = {std::string(fail_player_key), plain_arg(target_name)};
			return result;
		}
		if (*taught == 0)
		{
			result.args = {std::string(fail_none_key), plain_arg(target_name)};
			return result;
		}
		result.code = hb::shared::net::chat_command_notice::ok;
		result.args = {std::string(ok_all_key), plain_arg(target_name), std::to_string(*taught)};
		return result;
	}

	chat_command_result cmd_learn_spell::learn_one(chat_command_context& context, std::int64_t target,
	                                               const std::string& target_name, const spell_definition& spell,
	                                               bool force)
	{
		using hb::shared::game::spell_learn_result;
		chat_command_result result;
		result.code = hb::shared::net::chat_command_notice::command_failed;
		result.target_character_id = target;
		const std::optional<spell_learn_result> learned = context.world.gm_learn_spell(target, spell, force);
		if (!learned.has_value())
		{
			result.args = {std::string(fail_player_key), plain_arg(target_name)};
			return result;
		}
		if (*learned == spell_learn_result::learned)
		{
			result.code = hb::shared::net::chat_command_notice::ok;
			result.args = {std::string(ok_key), plain_arg(target_name),
					content_ref(loc_argument_kind::spell, spell.spell_name)};
		}
		else if (*learned == spell_learn_result::already_known)
		{
			result.args = {std::string(fail_known_key), plain_arg(target_name),
					content_ref(loc_argument_kind::spell, spell.spell_name)};
		}
		else if (*learned == spell_learn_result::int_too_low)
		{
			result.args = {std::string(fail_int_key), plain_arg(target_name), std::to_string(spell.required_int),
					content_ref(loc_argument_kind::spell, spell.spell_name)};
		}
		else if (*learned == spell_learn_result::spirit_too_low)
		{
			result.args = {std::string(fail_spirit_key), plain_arg(target_name), std::to_string(spell.required_spirit),
					content_ref(loc_argument_kind::spell, spell.spell_name)};
		}
		else
		{
			// not learnable: no player may hold it, so it reads as no such spell
			result.args = {std::string(fail_spell_key), content_ref(loc_argument_kind::spell, spell.spell_name)};
		}
		return result;
	}

} // namespace hb::server::chat_commands
