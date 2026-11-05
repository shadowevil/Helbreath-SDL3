#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0857: /abilityready [--player <name>] - the target's worn special ability is ready at once (its cooldown
	// ends; an active window is untouched). Self-contained: no activation, no equip rule (special_items_contracts E.12).
	class cmd_ability_ready final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		static constexpr std::size_t player_at = 0;
		static constexpr std::string_view done_key = "chatcmd.ability_ready.done";
		static constexpr std::string_view none_key = "chatcmd.ability_ready.none";
		static constexpr std::string_view fail_player_key = "chatcmd.ability_ready.fail.player";
	};

} // namespace hb::server::chat_commands
