#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0866: /reset <stat|mastery|profession|level> [--player <name>] - undoes one kind of a character's progress:
	// stat (every stat 10, every earned point unspent), mastery (all 0), profession (all unlearned) or level (level 1,
	// no experience, stats reset). Self-contained: no trainer, no cost, no level-up path.
	class cmd_reset final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		static constexpr std::size_t what_at = 0;
		static constexpr std::size_t player_at = 1;
		static constexpr std::string_view what_stat = "stat";
		static constexpr std::string_view what_mastery = "mastery";
		static constexpr std::string_view what_profession = "profession";
		static constexpr std::string_view what_level = "level";
		static constexpr std::string_view done_stat_key = "chatcmd.reset.done.stat";
		static constexpr std::string_view done_mastery_key = "chatcmd.reset.done.mastery";
		static constexpr std::string_view done_profession_key = "chatcmd.reset.done.profession";
		static constexpr std::string_view done_level_key = "chatcmd.reset.done.level";
		static constexpr std::string_view fail_what_key = "chatcmd.reset.fail.what";
		static constexpr std::string_view fail_player_key = "chatcmd.reset.fail.player";
	};

} // namespace hb::server::chat_commands
