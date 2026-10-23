#pragma once

#include "server/chat_commands/chat_command.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace hb::server::chat_commands
{

	// Whom a command acts on: the character its optional player argument names, or the caller.
	struct command_target
	{
		std::int64_t character_id = 0;
		std::string name;
	};

	// The target at `player_at`, or the caller when the argument is left out; nullopt when the name is not in the
	// world. A bot-granted run (Debug builds, HB-0732) may name only a bot: any other name reads as absent.
	[[nodiscard]] std::optional<command_target> resolve_command_target(
		const chat_command_context& context, std::span<const hb::shared::game::parsed_argument> args,
		std::size_t player_at);

} // namespace hb::server::chat_commands
