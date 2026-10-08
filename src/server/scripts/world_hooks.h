#pragma once

#include "server/scripts/hook_context.h"
#include "server/scripts/hook_id.h"

#include <cstdint>

// THE WORLD HOOKS (HB-0395, named by HB-0405; hook_catalogue.md sect. 7). Fired into the world table only.

namespace hb::server::scripts
{

	// Before the main loop's first tick.
	struct hook_world_after_boot
	{
		static constexpr hook_id id = hook_id::world_after_boot;
		static constexpr hook_family family = hook_family::world;
		const hook_context& context;
	};

	// Once a second, beside the respawn check.
	struct hook_world_every_second
	{
		static constexpr hook_id id = hook_id::world_every_second;
		static constexpr hook_family family = hook_family::world;
		const hook_context& context;
		const std::int64_t unix_seconds = 0; // wall clock, whole seconds
	};

	// A clean shutdown, before the world save (then every player leaves the map).
	struct hook_world_before_shutdown
	{
		static constexpr hook_id id = hook_id::world_before_shutdown;
		static constexpr hook_family family = hook_family::world;
		const hook_context& context;
	};

} // namespace hb::server::scripts
