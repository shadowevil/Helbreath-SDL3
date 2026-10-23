#pragma once

#include "server/chat_commands/chat_command.h"

#include "shared/game/spell_magnitude.h"

#include <array>
#include <cstddef>
#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0732: /setstats <str> <vit> <dex> <int> <mag> <spi> <agi> [player=self] - all seven stats of an online
	// character, each from the base to the stat cap; a build spending more points than the level earns is refused.
	class cmd_set_stats final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		static constexpr std::size_t player_at = hb::shared::game::primary_stat_count; // after the seven stats
		// each stat's parameter name, canonical order, for a bad_value naming the one out of range
		static constexpr std::array<std::string_view, hb::shared::game::primary_stat_count> stat_name_keys = {
			"chatcmd.set_stats.param.str", "chatcmd.set_stats.param.vit", "chatcmd.set_stats.param.dex",
			"chatcmd.set_stats.param.int", "chatcmd.set_stats.param.mag", "chatcmd.set_stats.param.spi",
			"chatcmd.set_stats.param.agi"};
		static constexpr std::string_view ok_key = "chatcmd.set_stats.ok";
		static constexpr std::string_view fail_budget_key = "chatcmd.set_stats.fail.budget";
		static constexpr std::string_view fail_player_key = "chatcmd.set_stats.fail.player";
	};

} // namespace hb::server::chat_commands
