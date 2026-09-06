#pragma once

#include <cstdint>

namespace hb::server
{

// One TIMED state currently sitting on an entity - a freeze, a poison, a haste. The catalog it names
// lives in world.db status_effects (shared with items, because a poison is a poison whoever applied it);
// this is the live instance of one.
//
// WHERE THIS LIVES IS THE DESIGN (design/plans/spell_effects.md sect. 7): a vector of these hangs on
// client_session and on npc - the two SERVER-side runtime types - and NEVER on hb::shared::game::entity.
// That type is the shared simulation core and it compiles into the client, so putting status state there
// would invite the client to own or extrapolate it. The client is the RENDERER; the server is the
// COMPOSER. The 1999 game got this right by accident: m_cMagicEffectStatus existed only on the server.
//
// A vector rather than a fixed array: the original's char[100] indexed by magic type wasted a hundred
// bytes per entity for a handful of live statuses AND welded the status id space to the spell id space -
// exactly the coupling this design removes.
//
// NOT PERSISTED. Statuses are cleared on logout, matching the original (its constructor zeroed them and
// its save file never restored them). Nothing here reaches a database, so there is no column for it.
struct active_status
{
	int status_effect_id = 0;      // world.db status_effects(id)
	int magnitude = 0;             // the payload this instance carries (a poison's level, for example)
	int stacks = 1;                // >= 1; only a `stack` reapply_policy ever raises it
	double expires_at = 0.0;       // world-loop seconds - the same clock combat and regen already use
	double next_tick_at = 0.0;     // next periodic fire (0 = not periodic)
	double tick_interval = 0.0;    // seconds between ticks (0 = not periodic)
	std::uint32_t source_id = 0;   // who applied it (kill credit, and PvP attribution); 0 = nobody
};

} // namespace hb::server
