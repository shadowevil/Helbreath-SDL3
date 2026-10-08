#pragma once

#include "server/scripts/hook_context.h"
#include "server/scripts/hook_id.h"

#include <cstdint>

// THE GLOBAL HOOKS (HB-0395, hook_catalogue.md sect. 7, every SHOULD). Fired into the global table only.

namespace hb::server::scripts
{

	// Before the main loop's first tick.
	struct global_boot_done
	{
		static constexpr hook_id id = hook_id::global_boot_done;
		const hook_context& context;
	};

	// A clean shutdown, before the world save.
	struct global_shutdown
	{
		static constexpr hook_id id = hook_id::global_shutdown;
		const hook_context& context;
	};

	// Once a second, beside the respawn check.
	struct global_tick
	{
		static constexpr hook_id id = hook_id::global_tick;
		const hook_context& context;
		const std::int64_t server_time = 0; // wall clock, whole Unix seconds
	};

} // namespace hb::server::scripts
