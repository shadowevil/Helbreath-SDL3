#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0587: /spawn <creature> <amount> [modifiers] - GM creatures beside the caller. They live and fight like any
	// creature but belong to no spawn point: never respawned, never saved.
	class cmd_spawn final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

		// One command's ceiling: 50 fills a screen around the GM without flooding a map's creature limit or the
		// appear traffic of everyone watching in one tick.
		static constexpr std::int64_t max_amount = 50;
		static constexpr std::int64_t min_amount = 1;

	private:
		static constexpr std::size_t creature_at = 0;
		static constexpr std::size_t amount_at = 1;
		static constexpr std::size_t modifiers_at = 2;
		static constexpr std::string_view amount_name_key = "chatcmd.creature_spawn.param.amount";
		static constexpr std::string_view ok_key = "chatcmd.creature_spawn.ok";
		static constexpr std::string_view fail_creature_key = "chatcmd.creature_spawn.fail.creature";
		static constexpr std::string_view fail_room_key = "chatcmd.creature_spawn.fail.room";
	};

} // namespace hb::server::chat_commands
