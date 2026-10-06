#include "process_memory.h"

#ifdef DEF_CLAUDE_TESTING

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace hb::client
{

	process_memory_usage query_process_memory()
	{
		process_memory_usage usage;
#ifdef _WIN32
		PROCESS_MEMORY_COUNTERS_EX counters{};
		counters.cb = sizeof(counters);
		if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
		                         sizeof(counters)) != 0)
		{
			usage.available = true;
			usage.working_set_bytes = counters.WorkingSetSize;
			usage.commit_bytes = counters.PrivateUsage;
			usage.peak_working_set_bytes = counters.PeakWorkingSetSize;
		}
#endif
		return usage;
	}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
