#pragma once

#include "server/chat_commands/chat_command.h"

#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0479: /gm [on|off] - GM mode on, off, or toggled when the argument is left out.
	class cmd_gm final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		static constexpr std::string_view reply_on_key = "chatcmd.gm.ok.on";
		static constexpr std::string_view reply_off_key = "chatcmd.gm.ok.off";
	};

} // namespace hb::server::chat_commands
