#include "server/chat_commands/command_target.h"

#include "server/world_runtime.h"

namespace hb::server::chat_commands
{

	std::optional<command_target> resolve_command_target(const chat_command_context& context,
	                                                     std::span<const hb::shared::game::parsed_argument> args,
	                                                     std::size_t player_at)
	{
		if (!hb::shared::game::has_argument(args, player_at))
		{
			return command_target{context.character_id, std::string(context.caller_name)};
		}
		const std::optional<std::int64_t> found = context.world.character_by_name(args[player_at].text);
		if (!found.has_value())
		{
			return std::nullopt;
		}
#ifdef DEF_CLAUDE_TESTING
		if (context.bot_grant && !context.world.is_bot_character(*found))
		{
			return std::nullopt;
		}
#endif
		return command_target{*found, args[player_at].text};
	}

} // namespace hb::server::chat_commands
