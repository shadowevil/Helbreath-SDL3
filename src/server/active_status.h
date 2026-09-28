#pragma once

#include <cstdint>

namespace hb::server
{

	// Where a live status came from, so the chain (field -> cast -> caster -> world) can be walked back
	// (plans/spells.md 4.74). Runtime only - nothing here reaches a database or the wire; 0 means "none".
	struct status_source
	{
		std::uint32_t caster_id = 0; // who applied it: kill credit, PvP attribution, and the id every tick names
		int spell_id = 0;            // world.db spells(id) whose outcome applied it; 0 = not a spell
		std::uint32_t cast_id = 0;   // the cast that applied it, or that PLACED the field that did; 0 = no cast
		std::uint32_t field_id = 0;  // the ground field whose tick applied it; 0 = applied directly
	};

	// One state currently sitting on an entity - a freeze, a poison, a haste, a concealment; the catalog it
	// names lives in world.db status_effects. Lives only on client_session/npc, never on the shared entity
	// type, and is not persisted - cleared on logout (plans/spell_effects.md sect. 7).
	struct active_status
	{
		int status_effect_id = 0;      // world.db status_effects(id)
		int magnitude = 0;             // the payload this instance carries (a poison's level, for example)
		int stacks = 1;                // >= 1; only a `stack` reapply_policy ever raises it
		// World-loop seconds; 0.0 is the sentinel for indefinite (never compare directly - use
		// world_runtime::status_expired / expiry_outlasts, see plans/spells.md).
		double expires_at = 0.0;
		double next_tick_at = 0.0;     // next periodic fire (0 = not periodic)
		double tick_interval = 0.0;    // seconds between ticks (0 = not periodic)
		// Who and what applied it. `overwrite` replaces it with the arrival's; `refresh`/`stack` keep the
		// original; `strongest` follows whichever application kept the magnitude (spells.md 4.81).
		status_source source;
	};

} // namespace hb::server
