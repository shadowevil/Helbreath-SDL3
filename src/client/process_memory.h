#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include <cstddef>

namespace hb::client
{

	// The client process's own memory, for the bridge's get_state (HB-0180): read in-process, so measuring it
	// costs the client nothing a spawned tool would (that put 100-133 ms frame gaps into an idle run).
	struct process_memory_usage
	{
		bool available = false;             // false where the OS query is not implemented or failed
		std::size_t working_set_bytes = 0;  // physical memory the process holds now
		std::size_t commit_bytes = 0;       // private committed memory (the pagefile-backed "private bytes")
		std::size_t peak_working_set_bytes = 0;
	};

	[[nodiscard]] process_memory_usage query_process_memory();

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
