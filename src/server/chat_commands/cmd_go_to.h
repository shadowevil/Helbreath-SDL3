#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0718: /goto <map> [x y] [--player <name>] - moves a character to a loaded map through the warp path: the tile
	// asked when it is free to stand on, else the map's start point or the nearest free tile. No level or faction gate.
	class cmd_go_to final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		static constexpr std::size_t map_at = 0;
		static constexpr std::size_t x_at = 1;
		static constexpr std::size_t y_at = 2;
		static constexpr std::size_t player_at = 3;
		// {0} player {1} map {2} x {3} y
		static constexpr std::string_view ok_key = "chatcmd.goto.ok";
		static constexpr std::string_view fallback_key = "chatcmd.goto.fallback";
		static constexpr std::string_view fail_map_key = "chatcmd.goto.fail.map";
		static constexpr std::string_view fail_tile_key = "chatcmd.goto.fail.tile";
		static constexpr std::string_view fail_player_key = "chatcmd.goto.fail.player";
		// {0} player {1} map
		static constexpr std::string_view fail_warp_key = "chatcmd.goto.fail.warp";
	};

} // namespace hb::server::chat_commands
