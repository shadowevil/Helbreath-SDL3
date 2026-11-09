#include "server/chat_commands/cmd_spawn.h"

#include "server/world_runtime.h"

#include <string>

namespace hb::server::chat_commands
{

	chat_command_result cmd_spawn::execute(chat_command_context& context,
	                                       std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace net = hb::shared::net;
		chat_command_result result;
		// the parser has checked the count and kinds: creature_ref text, unsigned amount, optional boolean
		const std::int64_t amount = args[amount_at].number;
		if (amount < min_amount || amount > max_amount)
		{
			result.code = net::chat_command_notice::bad_value;
			result.args = {std::string(amount_name_key), plain_arg(args[amount_at].text)};
			return result;
		}
		const creature_template* tmpl = context.world.creature_by_ref(args[creature_at].text);
		if (tmpl == nullptr)
		{
			result.code = net::chat_command_notice::command_failed;
			result.args = {std::string(fail_creature_key)};
			return result;
		}
		const bool with_modifiers =
			hb::shared::game::has_argument(args, modifiers_at) && args[modifiers_at].number != 0;
		const int placed =
			context.world.spawn_creature(context.character_id, tmpl->id, static_cast<int>(amount), with_modifiers);
		if (placed <= 0)
		{
			result.code = net::chat_command_notice::command_failed;
			result.args = {std::string(fail_room_key)};
			return result;
		}
		result.args = {std::string(ok_key), std::to_string(placed),
				content_ref(loc_argument_kind::creature, tmpl->internal_name)};
		return result;
	}

} // namespace hb::server::chat_commands
