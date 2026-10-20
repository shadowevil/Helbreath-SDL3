#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0676: /rocks [map] - logs the map's rock spawner (pool, cap, live, clusters, respawns, cooling tiles) to the
	// server console; the caller's own map when left out. The reply only says where the report went.
	class cmd_rocks final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		static constexpr std::size_t map_at = 0; // the one optional map_ref parameter
		static constexpr std::string_view map_name_key = "chatcmd.rocks.param.map"; // a bad_value names the parameter
		static constexpr std::string_view reply_ok_key = "chatcmd.rocks.ok";          // {0} the map
		static constexpr std::string_view reply_fail_none_key = "chatcmd.rocks.fail.none"; // {0} the map
	};

} // namespace hb::server::chat_commands
