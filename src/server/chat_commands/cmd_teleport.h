#pragma once

#include "server/chat_commands/chat_command.h"

#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0678: /teleport [on|off] - a GM's middle click teleports them (gm_teleport_request); toggled when the
	// argument is left out. Per session, off at every login.
	class cmd_teleport final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		static constexpr std::string_view reply_on_key = "chatcmd.teleport.on";
		static constexpr std::string_view reply_off_key = "chatcmd.teleport.off";
	};

} // namespace hb::server::chat_commands
