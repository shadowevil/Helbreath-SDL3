#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0732: /setlevel <level> [player=self] - an online character's level, capped where play caps it (max_level,
	// or the traveler cap), with no experience into it. A build the new level cannot afford goes back to the base.
	class cmd_set_level final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		static constexpr std::size_t level_at = 0;
		static constexpr std::size_t player_at = 1;
		static constexpr std::string_view level_name_key = "chatcmd.set_level.param.level";
		static constexpr std::string_view ok_key = "chatcmd.set_level.ok";
		static constexpr std::string_view capped_key = "chatcmd.set_level.capped";
		static constexpr std::string_view reset_key = "chatcmd.set_level.reset";
		// both at once: {0} player {1} level {2} asked
		static constexpr std::string_view capped_reset_key = "chatcmd.set_level.capped_reset";
		static constexpr std::string_view fail_player_key = "chatcmd.set_level.fail.player";
	};

} // namespace hb::server::chat_commands
