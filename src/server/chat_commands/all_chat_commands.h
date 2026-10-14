#pragma once

#include "server/chat_commands/chat_command_manager.h"
#include "server/chat_commands/cmd_gm.h"
#include "server/chat_commands/cmd_reload.h"

// Every chat command's registration (HB-0478): one line per command, manager.add<cmd_x>(chat_command_id::x).

namespace hb::server::chat_commands
{

	inline void register_all(chat_command_manager& manager)
	{
		manager.add<cmd_gm>(chat_command_id::gm);
		manager.add<cmd_reload>(chat_command_id::reload);
	}

} // namespace hb::server::chat_commands
