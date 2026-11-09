#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0882: /kill --radius N - kills every creature within N tiles (required, no target-less form), crediting the
	// GM as the killer so drops, kill statistics and death hooks fire as for a blow. Never a player, a summon or an
	// invulnerable creature.
	class cmd_kill final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

		static constexpr std::int64_t min_radius = 1;
		// About two screens across: wide enough to clear a boss arena, small enough not to sweep a whole map.
		static constexpr std::int64_t max_radius = 40;

	private:
		static constexpr std::size_t radius_at = 0;
		static constexpr std::string_view radius_name_key = "chatcmd.kill.param.radius";
		static constexpr std::string_view ok_key = "chatcmd.kill.ok";
		static constexpr std::string_view fail_none_key = "chatcmd.kill.fail.none";
	};

} // namespace hb::server::chat_commands
