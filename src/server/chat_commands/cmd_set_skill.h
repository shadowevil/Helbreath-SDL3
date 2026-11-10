#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0903: /setskill <profession> <level> [--player <name>] - a profession's skill on an online character, held to
	// 1..the profession's maximum. Learns the profession when missing: no trainer, no cost, no path rule.
	class cmd_set_skill final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		static constexpr std::size_t profession_at = 0;
		static constexpr std::size_t level_at = 1;
		static constexpr std::size_t player_at = 2;
		// {0} player {1} profession {2} skill
		static constexpr std::string_view ok_key = "chatcmd.set_skill.ok";
		static constexpr std::string_view learned_key = "chatcmd.set_skill.learned";
		// {3} is the level asked
		static constexpr std::string_view capped_key = "chatcmd.set_skill.capped";
		static constexpr std::string_view learned_capped_key = "chatcmd.set_skill.learned_capped";
		static constexpr std::string_view fail_profession_key = "chatcmd.set_skill.fail.profession";
		static constexpr std::string_view fail_player_key = "chatcmd.set_skill.fail.player";
	};

} // namespace hb::server::chat_commands
