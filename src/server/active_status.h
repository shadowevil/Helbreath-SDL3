#pragma once

#include <cstdint>

namespace hb::server
{

// One state currently sitting on an entity - a freeze, a poison, a haste, a concealment. Most are TIMED;
// one whose expires_at is 0.0 holds until something ENDS it (see that field). The catalog it names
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
//
// THAT IS ALSO THE BACKSTOP UNDER AN INDEFINITE STATUS: "indefinite" means no clock, not immortal, and
// the longest one can possibly last is a single session. It is why an indefinite status needed no schema
// question - there is nowhere for it to survive to.
struct active_status
{
	int status_effect_id = 0;      // world.db status_effects(id)
	int magnitude = 0;             // the payload this instance carries (a poison's level, for example)
	int stacks = 1;                // >= 1; only a `stack` reapply_policy ever raises it
	// WORLD-LOOP SECONDS, the same clock combat and regen already use - AND 0.0 MEANS INDEFINITE.
	//
	// It reads as a sentinel because it IS one, and it is the value the type already defaulted to, which
	// is the whole reason it was chosen over a second `bool indefinite` field: every construction site in
	// the server that does not say otherwise now means "until something ends it", and there is no second
	// field that can disagree with this one. The world loop starts at a positive time and only ever
	// increases, so 0.0 is not a reachable real deadline.
	//
	// NOTHING MAY COMPARE THIS DIRECTLY. `expires_at <= now` is true for an indefinite status on the very
	// first sweep, so the expiry sweep asks world_runtime::status_expired and the reapply policies ask
	// expiry_outlasts - both of which know the sentinel. The wire says it as remaining_ms 0, which the
	// client's icon bar already reads as "no clock" and draws with no countdown pie.
	double expires_at = 0.0;
	double next_tick_at = 0.0;     // next periodic fire (0 = not periodic)
	double tick_interval = 0.0;    // seconds between ticks (0 = not periodic)
	std::uint32_t source_id = 0;   // who applied it (kill credit, and PvP attribution); 0 = nobody
};

} // namespace hb::server
