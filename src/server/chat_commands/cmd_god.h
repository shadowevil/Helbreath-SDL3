#pragma once

#include "server/chat_commands/chat_command.h"

#include <span>
#include <string_view>

namespace hb::server::chat_commands
{

	// HB-0724: /god [on|off] - god mode for the calling GM: no harm of any kind lands and no creature hunts them;
	// toggled when the argument is left out. Per session, off at every world enter.
	class cmd_god final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		static constexpr std::string_view reply_on_key = "chatcmd.god.on";
		static constexpr std::string_view reply_off_key = "chatcmd.god.off";
	};

} // namespace hb::server::chat_commands
