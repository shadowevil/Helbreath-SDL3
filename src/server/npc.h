#pragma once

#include "active_status.h"

#include "shared/game/creature.h"
#include "shared/game/pathfinding.h"

#include <cstdint>
#include <string>
#include <vector>

namespace hb::server
{

	// Creature instance ids (guids) start here so they never collide with player object ids (which count
	// up from 1) or static map-object ids (map_object_id_base, 0x40000000). A creature's guid is durable
	// across reboots (stored in gamedata.spawned_creatures) AND doubles as its wire/streaming id.
	inline constexpr std::uint32_t creature_guid_base = 0x20000000;

	// A server-driven non-player character. It runs the SAME shared move-state machine as a player
	// (so clients render its slide identically) plus a small behaviour state machine the world tick
	// advances. Server-authoritative and not "dumb": it pathfinds with the shared A* (no greedy
	// stumbling), wanders near its spawn, chases a player that comes within aggro range, and leashes
	// back home when the target strays too far. Data-driven authoring (world.db) and the developer
	// waypoint route are later additions; the behaviour itself lives here.
	struct npc
	{
		enum class ai_state : std::uint8_t
		{
			wander,    // drift to random reachable tiles within wander_radius of spawn
			chase,     // path toward an acquired target, re-planning as it moves
			returning, // target lost / leashed: path back to spawn, then wander again
			follow,    // A SUMMON'S HEEL. Trail the summoner and close when the gap opens past
			           // combat.spells.summon_follow_distance_tiles. Only a summon ever enters it: it is the one
			           // state whose anchor is another ENTITY rather than a fixed tile, so a creature with no
			           // summoner_character_id has nothing to follow and would sit in it forever.
		};

		hb::shared::game::creature entity; // id (== guid), tile, facing, action, display_id (the shared sim state)
		std::string map_name;
		std::string internal_name; // the template's INTERNAL name (snake_case), streamed raw as entity_appeared.name
		                           // until the cache localizes it via key creature.<internal_name>.name

		// template / spawner identity (for persistence and respawn accounting)
		int creature_id = 0; // -> world.db creatures template
		int spawn_id = 0;    // -> world.db creature_spawns that owns this instance

		// --- CONJURED BY A SPELL (Summon Creature, #31 - spells.md 4.50 item 7) ---
		//
		// A summon has NO spawn to belong to: spawn_id stays 0, nothing counts it against a spawn's cap, and
		// it is NEVER written to gamedata.spawned_creatures. That last point is the load-bearing one - a
		// persisted summon would be resurrected by every reboot for the rest of the world's life, and a
		// spammable INT 38 spell would fill the map with them one restart at a time.
		//
		// All of these are runtime state that dies with the process, exactly like `statuses` above.
		//
		// WHO OWNS IT, and it is the CHARACTER id rather than the object id for the reason ground_field
		// learned the hard way (world_runtime.h, ground_field::caster_character_id): an object id is minted
		// fresh by every world enter, so a summoner who relogs comes back as a DIFFERENT id and every rule
		// keyed on the old one silently stops recognising them. For a wall that meant relogging exempted you
		// from your own fire; here it would mean relogging orphaned your own pet AND exempted you from the
		// per-caster cap, so the relog would be the way to hold six summons instead of three. 0 = not a
		// summon, which is the single test the rest of the server uses (see is_summon()).
		//
		// THERE IS DELIBERATELY NO `summoner_id` BESIDE IT. An object-id copy of the same link would be
		// correct on the day it was written and wrong the moment the owner relogged, and a stale field that
		// reads like an identity is how the two get used interchangeably. Anything that genuinely needs the
		// owner's CURRENT object id (a future nameplate tint, a pet frame) resolves it at the moment it is
		// needed: world_runtime::find_session_by_character(summoner_character_id)->entity.id().
		std::int64_t summoner_character_id = 0;
		// EARLIEST TIME THIS SUMMON MAY ADOPT A NEW INHERITED TARGET (combat.spells.summon_retarget_delay_ms).
		// Without it a summoner swinging at two things in turn makes their pet ping-pong between them and
		// close on neither. It gates ONLY inheritance: the summon's own aggro and its retaliation are
		// unaffected, because neither of those is something the owner can make flip twice a second.
		double next_inherit_time = 0.0;
		double expires_at_seconds = 0.0; // monotonic time this instance retires on its own (0 = never).
		                                 // Read by reap_dead_creatures, which vanishes it the same way it
		                                 // retires a finished corpse - no death, so no loot and no experience.

		// Is this instance a conjured summon? ONE test, so the "was it persisted", "does it follow", "does it
		// count against the cap" and "may it inherit" questions can never answer differently from each other.
		[[nodiscard]] bool is_summon() const { return summoner_character_id != 0; }

		// rolled-once instance stats: fixed for the instance's life, persisted in gamedata.spawned_creatures
		// so a reboot restores the exact creature (per-attack damage/crit and experience are rolled at use).
		int max_hp = 0;
		int current_hp = 0;
		int max_mp = 0;
		int current_mp = 0;
		int defense = 0;

		// spawn anchor and behaviour ranges, in tiles
		int spawn_x = 0;
		int spawn_y = 0;
		int wander_radius = 6;
		int aggro_radius = 6;
		int attack_radius = 1; // tiles within which it can hit its target; the chase closes only to here
		int leash_radius = 12;
		bool is_aggressive = true; // passive creatures (rabbit, cat) never acquire a target on their own
		// team (faction) and the keeper flag live on `entity` (entity.get_faction()/is_invulnerable()) - the
		// single source the shared relationship() reads - so they are NOT duplicated here.
		int damage_min = 1;        // per-strike damage roll (from the template), applied to a player target
		int damage_max = 1;
		int attack_delay_ms = 1000; // minimum time between this creature's strikes (its ATime, from the template)

		// pacing, in seconds. A step is: glide one tile over step_interval (the short walk-slide), then REST
		// on the tile for step_pause before the next step begins. The TOTAL per tile (step_interval +
		// step_pause) equals the creature's original ATime cadence (world.db move_delay_ms): step_pause is
		// move_delay_ms minus the slide, so a slow creature rests long and a fast one barely rests. The rest
		// is what makes movement read as deliberate tile hops. next_step_time = last step start + total.
		double step_interval = 0.0;      // the walk-slide duration; always set from action_duration(walk) at
		                                 // spawn/resume (0 here is a deliberate "must be set" sentinel)
		double step_pause = 0.0;         // rest on the tile after arriving, before the next step (>= one tick)
		double next_step_time = 0.0;     // earliest time the next step may begin
		double next_decision_time = 0.0; // when to re-evaluate state / re-plan the path
		// THE CURRENT STEP'S ORIGIN AND START, for spell beats (spells.md 4.4b). entity.tile_x/y is already the
		// DESTINATION the instant a step starts, so a beat landing mid-glide sees only half the straddle without
		// these. Stamped at the one place a creature steps; the glide runs for step_interval from
		// step_started_seconds. Read ONLY through world_runtime::step_occupancy, which refuses a stale origin
		// (settled, or not one tile from the destination), so a spawn or a teleport cannot revive an old tile.
		int step_from_x = 0, step_from_y = 0;
		double step_started_seconds = 0.0;

		double next_attack_time = 0.0; // earliest time this creature may strike its target again (attack cadence)
		double flinch_until = 0.0; // staggered by a hit until this time: cannot move or strike while it plays

		// death: when current_hp hits 0 the creature enters a brief dying state (plays the dying animation on
		// observers) before it is removed and its spawn slot frees for a respawn.
		bool dead = false;
		double dead_since = 0.0;

		ai_state state = ai_state::wander;
		std::uint32_t target_id = 0; // acquired player object id (0 = none)
		// whether observers currently see this npc as MOVING (a step was streamed and not yet stopped). Drives
		// the one-shot entity_stopped sent when it goes idle, so a stopped remote leaves its walk animation.
		bool moving_streamed = false;

		std::vector<hb::shared::game::tile_coord> path; // remaining steps to walk
		std::size_t path_index = 0;

		// TIMED states currently on this creature (a freeze, a poison). Server-only runtime state, never on
		// the shared entity and never persisted - a creature that is retired and respawned comes back clean.
		// Empty in the common case, which is what makes the world loop's status sweep free (it touches only
		// entities that actually carry one).
		std::vector<active_status> statuses;
	};

} // namespace hb::server
