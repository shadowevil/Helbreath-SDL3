#pragma once

#include "shared/util/claude_testing.h"

#include <cstdint>

namespace hb::server::chat_commands
{

	// HB-0478: every chat command's id - its hb_world chat_commands.id. Never reused, never renumbered; dispatch is by
	// this id alone, the invoker text is only how a player types it.
	enum class chat_command_id : std::uint16_t
	{
		gm = 1,     // HB-0479: /gm [on|off]
		reload = 2, // HB-0477: /reload - data migrations, then a content sweep
#ifdef DEF_CLAUDE_TESTING
		// the self-tests' command: no hb_world row ever carries it
		self_test_probe = 0xFFFF,
#endif
	};

} // namespace hb::server::chat_commands
