#pragma once

#include "active_status.h"
#include "tile_index.h"

#include "scripts/hook_enums.h"

#include "shared/game/creature.h"
#include "shared/game/pathfinding.h"

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace hb::server
{

	namespace scripts
	{
		// The entity modifiers' id enum (scripts/entity_modifiers.h); none = 0.
		enum class entity_modifier_id : std::uint16_t;
	}

	// Ucids start here so they never collide with player object ids or static map-object ids
	// (map_object_id_base). Durable across reboots (gamedata.spawned_creatures) and doubles as the wire id.
	inline constexpr std::uint32_t creature_ucid_base = 0x20000000;

	// The mutable columns of a creature's gamedata.spawned_creatures row. The world save writes a creature only
	// when its image differs from the one last written (user decision Q6: dirty creatures only).
	struct creature_save_image
	{
		int x = 0;
		int y = 0;
		int direction = 0;
		int current_hp = 0;
		int current_mp = 0;

		[[nodiscard]] bool operator==(const creature_save_image&) const = default;
	};

	// A server-driven NPC: runs the same shared move-state machine as a player plus a behaviour state
	// machine the world tick advances - pathfinds with the shared A*, wanders and chases inside its leash.
	struct npc
	{
		enum class ai_state : std::uint8_t
		{
			wander,    // drift to random reachable tiles within wander_radius of spawn
			chase,     // path toward an acquired target, re-planning as it moves; a dropped chase wanders on
			           // from where it stands (there is no walk home: HB-0265)
			follow,    // a summon's heel: trail the summoner, closing when the gap opens past
			           // combat.spells.summon_follow_distance_tiles. Only a summon ever enters it.
		};

		// A posted creature (no wander radius) whose post another body holds (HB-0274; user, 2026-10-01).
		enum class post_stand : std::uint8_t
		{
			none,        // on its post, or free to walk onto it
			approaching, // its post is held: walking to a free tile beside it, or as near as it can get
			beside,      // standing off its held post, which counts as back; it tries the post again at
			             // next_post_retry_time
		};

		hb::shared::game::creature entity; // id (== ucid), tile, facing, action, display_id (the shared sim state)
		std::int64_t map_id = 0; // hb_world maps.id: the key of every per-map creature list
		std::string internal_name; // the template's INTERNAL name (snake_case), streamed raw as entity_appeared.name
		                           // until the cache localizes it via key creature.<internal_name>.name

		// template / spawner identity (for persistence and respawn accounting)
		int creature_id = 0; // -> hb_world creatures template
		int spawn_id = 0;    // -> hb_world creature_spawns that owns this instance

		// Conjured by a spell (spells.md 4.50 item 7): spawn_id 0, never persisted. Keyed by CHARACTER id, the
		// durable identity (find_session_by_character); 0 = not a summon (decisions/server-tuning.md).
		std::int64_t summoner_character_id = 0;
		// Earliest time this summon may adopt a new inherited target (combat.spells.summon_retarget_delay_ms);
		// gates inheritance only, not the summon's own aggro or retaliation.
		double next_inherit_time = 0.0;
		double expires_at_seconds = 0.0; // monotonic dismissal time (0 = never); reap_dead_creatures lays it dead
		// Set when a summon was dismissed (dismiss_summon) rather than killed: it lies as a corpse, with no loot and no
		// experience, and the reaping despawns it with this reason instead of corpse_reaped.
		std::optional<scripts::despawn_reason> dismissed_as;

		// Is this instance a conjured summon? ONE test, so the "was it persisted", "does it follow", "does it
		// count against the cap" and "may it inherit" questions can never answer differently from each other.
		[[nodiscard]] bool is_summon() const { return summoner_character_id != 0; }
		// HB-0391: one of its map's random spawns (map_random_spawn_rules), spawn_id 0, counted per map.
		bool random_spawn = false;
		// HB-0582: one of a DEV test spawn's (a negative spawn_id); counted per spawn like a row's, never stored.
		bool test_spawn = false;
		// HB-0582: its test spawn's wander radius, kept over the template's wander_distance; nullopt = the template's.
		std::optional<int> wander_override;
		// Does it have a gamedata.spawned_creatures row? A summon, a random spawn and a test spawn never do: a boot
		// remakes them.
		[[nodiscard]] bool is_persisted() const { return !is_summon() && !random_spawn && !test_spawn; }

		// rolled-once instance stats: fixed for the instance's life, persisted in gamedata.spawned_creatures
		// so a reboot restores the exact creature (per-attack damage/crit and experience are rolled at use).
		int max_hp = 0;
		int current_hp = 0;
		int max_mp = 0;
		int current_mp = 0;
		int dodge = 0; // HB-0770: rolled from creatures.dodge_min / dodge_max (once its defense)
		// What its row holds (or will, once the persistence worker lands it); never set on a summon.
		creature_save_image saved;
		double last_synced_seconds = 0.0; // when that image was last queued (memory only; logs and tests)

		// Activity (creature_activity): only an awake creature simulates.
		bool awake = false;
		bool save_listed = false; // on its map's awake-since-the-last-save list
		// Its place in its map's roster, stamped as it joins one (creature_activity): the tie order of a nearest
		// search. Its listing in the tile index is written by world_runtime::sync_tile alone.
		std::uint64_t roster_order = 0;
		tile_index::slot tile_slot;
		double last_player_near_seconds = 0.0; // the last time a player stood inside the activation radius
		// HB-0390: a fresh spawn simulates until this, seen or not (creatures.spawn_active_seconds); 0 = no window.
		double active_until_seconds = 0.0;

		// The spawn point is a reference only - where wander goals are measured from - never a place it walks back
		// to on purpose (user, 2026-10-01), except a posted creature (wander_radius 0), whose post it is. The
		// leash is measured from chase_contact, not from here (HB-0272). Ranges are in tiles.
		int spawn_x = 0;
		int spawn_y = 0;
		int wander_radius = 6;
		int aggro_radius = 6; // the template's sight_range, floored for an aggressive creature
		int attack_radius = 1; // its swing's reach in tiles, unless a script declares its attacks (HB-0405)
		int leash_radius = 12;
		bool is_aggressive = true; // passive creatures (rabbit, cat) never acquire a target on their own
		// team (faction) and the keeper flag live on `entity` (entity.get_faction()/is_invulnerable()) - the
		// single source the shared relationship() reads - so they are NOT duplicated here.
		int damage_min = 1;        // per-strike damage roll (from the template), applied to a player target
		int damage_max = 1;
		int hit_ratio = 0;         // HB-0770: creatures.hit_ratio, against the target's dodge
		int flat_defense = 0;      // HB-0770: creatures.defense, cut from every blow it takes
		int attack_delay_ms = 1000; // the LONGEST rest between its strikes (its ATime); creature_swing_rest_seconds

		// HB-0394: the template's ATime (move_delay_ms) and this creature's own once-rolled addition to its action
		// times (creatures.action_jitter_ms). move_delay_ms 0 keeps the step_interval / step_pause set by hand.
		int move_delay_ms = 0;
		int action_jitter_ms = 0;

		// A step glides one tile over step_interval, then rests step_pause before the next; the total is one beat
		// of the 1999 cadence (world_runtime::pace_step).
		double step_interval = 0.0;      // the walk-slide duration; always set from action_duration(walk) at
		                                 // spawn/resume (0 here is a deliberate "must be set" sentinel)
		double step_pause = 0.0;         // rest on the tile after arriving, before the next step (>= one tick)
		double next_step_time = 0.0;     // earliest time the next step may begin
		double next_decision_time = 0.0; // when to re-evaluate state / re-plan the path
		// The current step's origin and start, for spell beats (spells.md 4.4b): entity.tile_x/y is already the
		// destination the instant a step starts. Read only through world_runtime::step_occupancy.
		int step_from_x = 0;
		int step_from_y = 0;
		double step_started_seconds = 0.0;

		double next_attack_time = 0.0; // earliest time this creature may strike its target again (attack cadence)
		// HB-0394: a swing spends its whole beat, so no step begins before this (one 1999 action per beat)
		double swing_beat_until = 0.0;
		double flinch_until = 0.0; // staggered by a hit until this time: cannot move or strike while it plays

		// Regeneration (world_runtime::step_creature_regen): the template's regen_time / regen_percent / regen_tick,
		// then the clock. Memory only below the three; a summon never regenerates.
		int regen_delay_ms = 0;
		double regen_percent = 0.0;
		int regen_tick_ms = 0;
		double regen_ready_time = 0.0;   // the earliest time its next tick may land; pushed out as the clock restarts
		bool regenerating = false;       // a run is under way: from the first tick until full hp or a blow
		bool regen_pending = false;      // wounded with regen owed: not settled, so it stays awake until full
		// Mana regeneration (world_runtime::step_creature_mana_regen, HB-0395): its own interval, rolled once at
		// spawn, its next due time, and its last awake step. Memory only; never keeps a creature awake.
		double mana_regen_interval_seconds = 0.0;
		double next_mana_regen_seconds = 0.0;
		double mana_regen_stepped_seconds = 0.0;

		// death: when current_hp hits 0 the creature enters a brief dying state (plays the dying animation on
		// observers) before it is removed and its spawn slot frees for a respawn.
		bool dead = false;
		double dead_since = 0.0;

		ai_state state = ai_state::wander;
		std::uint32_t target_id = 0; // acquired player object id (0 = none); taken only by world_runtime::take_target
		// The point of contact (HB-0272): the tile it stood on as it took its target, where leash_radius of
		// its own travel is measured from (HB-0273). Memory only, never persisted.
		hb::shared::game::tile_coord chase_contact;
		// The leash pulled it off a chase outside its wander range (HB-0272): it takes no target until it is back
		// (world_runtime::may_acquire), and evades a blow struck from outside its spawn leash. Memory only, so
		// a respawned or booted creature starts clear.
		bool leash_pulled = false;
		// The give-up clock (HB-0278): the nearest it has stood to its target in this chase, and when it last
		// made progress - a step of its chase, standing nearer than that, a strike attempted, standing in
		// reach, or holding a path the terrain offers. Memory only; take_target starts it over.
		static constexpr int chase_gap_unmeasured = std::numeric_limits<int>::max();
		int chase_best_gap = chase_gap_unmeasured;
		double chase_progress_time = 0.0;
		double chase_judged_time = 0.0; // the last decision that judged the clock: a rooted stretch is not counted
		// The target it last gave up on, not acquired again before the time (HB-0278). Given up outside its
		// wander range, arriving back in it ends the ignore early. Memory only.
		std::uint32_t ignored_target_id = 0;
		double ignored_target_until = 0.0;
		bool ignore_ends_at_home = false;
		// Where a posted creature stands toward a post another body holds; written by world_runtime::return_to_post
		// and take_target. Memory only.
		post_stand post = post_stand::none;
		double next_post_retry_time = 0.0; // beside its post: the earliest time it tries the post again
		std::vector<std::uint32_t> evade_logged_ids; // attackers whose evade this return has already logged
		// whether observers currently see this npc as MOVING (a step was streamed and not yet stopped). Drives
		// the one-shot entity_stopped sent when it goes idle, so a stopped remote leaves its walk animation.
		bool moving_streamed = false;

		std::vector<hb::shared::game::tile_coord> path; // remaining steps to walk
		std::size_t path_index = 0;
		// The chase plan in hand (HB-0266): whom the path was planned to, where they stood, and where it started.
		// A decision plans again only when one of those no longer holds (world_runtime::chase_replan_due).
		bool chase_planned = false;
		std::uint32_t chase_planned_target_id = 0;
		hb::shared::game::tile_coord chase_planned_target;
		hb::shared::game::tile_coord chase_planned_from;
		// Did its last chase search reach the target's tile? Bodies are not terrain, so a crowd never makes this
		// false (world_runtime::terrain_offers_path). True until a search says otherwise.
		bool chase_path_reaches = true;

		// Scripts (HB-0395, scripts/script_host.h). The modifier picked as it was rolled (none = plain), built into
		// its instances at add_npc; whether the script host holds a hook table for it (tested before any lookup,
		// and left true on a self-test's copy, whose lookup then finds nothing); and boss_mode from its entity or
		// behavior script, which keeps it awake once woken (creature_activity::may_sleep).
		scripts::entity_modifier_id modifier{};
		bool scripted = false;
		bool boss_mode = false;
		// HB-0404: when it may next cast a spell an attack carried (attack_option::cooldown_ms), one per
		// spell. Memory only, dropped at death: a cooldown dies with the creature.
		struct cast_cooldown
		{
			std::int32_t spell_id = 0;
			double ready_at_seconds = 0.0;
		};
		std::vector<cast_cooldown> cast_cooldowns; // empty unless a chosen cast carried a cooldown
		// HB-0413: its last cast roll missed with no swing holding the gap, so its chase closes to its swings' reach
		// until an attack is picked. Memory only.
		bool closing_in = false;

		// Timed states (a freeze, a poison). Server-only, never persisted - a respawned creature comes back
		// clean, and empty in the common case keeps the status sweep free.
		std::vector<active_status> statuses;
	};

} // namespace hb::server
