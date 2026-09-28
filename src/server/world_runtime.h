#pragma once

#include "chat_log.h"
#include "combat_config.h"
#include "leveling.h"
#include "npc.h"
#include "pending_entries.h"
#include "server_services.h"

#include "shared/db/database.h"
#include "shared/game/damage.h"
#include "shared/game/item.h"
#include "shared/game/player.h"
#include "shared/game/relationship.h"
#include "shared/game/spell.h"
#include "shared/net/cache_service.h"
#include "shared/net/connection.h"
#include "shared/net/protocol.h"
#include "shared/net/tcp_socket.h"
#include "shared/util/claude_testing.h"
#include "shared/util/rng.h"
#include "shared/util/unix_time.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hb::server
{

	// Durable id range for ground items (own range so it never collides with player ids - which count up
	// from 1 - or creature guids at creature_guid_base). The ground_instance_id doubles as the wire id.
	inline constexpr std::uint32_t ground_item_id_base = 0x30000000;

	// --- PERSISTENT GROUND FIELDS (.claude/design/plans/ground_fields.md 3) ---
	//
	// Two MORE id ranges, for the same reason ground items have one: both numbers ride the wire and both are
	// looked up against ids that come from elsewhere, so an overlap would make one object answer to another's
	// name. They are SEPARATE from each other as well as from everything above, because a field and a cell
	// are two different lookups (`field_id` groups, `field_cell_id` addresses) and a single range would make
	// "is 0x40000012 a field or a cell" a question the code has to remember rather than see.
	//
	// NEITHER IS PERSISTED. Fields do not survive a restart and have no gamedata table - they last 30
	// seconds, and a restart is longer than the whole content of the state - so unlike m_next_ground_item_id
	// these allocators are never seeded from a database and simply start at their base each boot. The rule
	// behind that: state whose lifetime is shorter than a restart is not worth a table. A future field that
	// lasts ten minutes re-opens it.
	inline constexpr std::uint32_t ground_field_id_base = 0x40000000;
	inline constexpr std::uint32_t ground_field_cell_id_base = 0x50000000;

	// Chat rate limit (.claude/design/plans/completed/chat_system.md): a per-player token bucket - one message every
	// chat_rate_period_seconds, with up to chat_rate_burst tokens held in hand. The client holds its own
	// 2 s cooldown on the send key, so a legitimate player never reaches this; a breach means a modified
	// client, and the line is dropped - with a chat_rejected notice back to the speaker, because a
	// refusal a player cannot see is a rule that fails invisibly. These live in the header rather than
	// beside the other tick tunables because a fresh session starts with a full bucket.
	inline constexpr double chat_rate_period_seconds = 2.0;
	inline constexpr int chat_rate_burst = 3;
	// The upper bound of the per-line seed Confuse Language draws for jumble_chat_text (world.db 0101). NOT a
	// tunable and never worldserver.json: it is the range of a nonce, not a balance number - what a designer
	// would move about that spell is its duration and whether the status jumbles at all, and both of those are
	// already columns. Named rather than written inline because a bare literal inside a roll range is exactly
	// where a "why that number" question goes unanswered.
	inline constexpr int chat_jumble_seed_max = 1'000'000;

	// --- SUMMONED CREATURES (#31) AND RESURRECTION (#94) - .claude/design/plans/spells.md 4.50 items 7 and 8 ---
	//
	// FOUR NUMBERS USED TO LIVE HERE AS CONSTANTS and are now worldserver.json combat.spells
	// (combat_config.h, `spell_tuning`): the summon cap, the summon lifetime fallback, resurrection's revive
	// fraction and its offer window. They moved on 2026-09-08 under the user's rule - *"Is it something that
	// might be a balance tuning in the future?"* - and every one of them answered yes. Read them from
	// `m_combat.spells`; the reasoning behind each value is stated on its field.
	//
	// WHAT DID NOT MOVE, and this half is the point of the rule: `max_field_cells` (spell_service.h) is a
	// bound on the WIRE rather than on play - a mis-authored 40x40 is 1600 messages in one frame - and the
	// SIZE a field actually covers is already authored per spell. It stays a constant, and says so there.

	// Ground-item + inventory tunables, from the worldserver.json "ground_items" block (so non-technical
	// edits need no rebuild). Defaults applied when a key is missing.
	struct ground_item_config
	{
		int per_tile_max = 12;       // max items stacked on one tile; a drop onto a full tile is rejected
		int lifetime_ms = 300000;    // a dropped item despawns this long after it lands (5 minutes)
		int owner_protect_ms = 15000; // the owner-only pickup head-start after a drop (15 seconds)
		int inventory_item_max = 50; // bag capacity: pickup is rejected at/above it (bag-located items only)
	};

	// ONE ROLLED STRIKE of a multi-strike outcome (.claude/design/plans/spells.md 4.48): where it landed, and WHICH
	// roll produced it. At namespace scope rather than nested, so the resolver's debug helpers can name it.
	//
	// THE ROLL INDEX IS CARRIED RATHER THAN TAKEN FROM THE LIST POSITION, and that is not tidiness.
	// roll_strike_points DROPS a strike that fell off the map, so position i in the surviving list is not
	// roll i - and the stagger (spell_outcomes.strike_step_ms) is a property of the ROLL. Renumbering would
	// let a volley aimed near a map edge quietly play FASTER than the same volley aimed inland, because the
	// strikes that were lost would close up the rhythm behind them. Carrying the index leaves a hole exactly
	// where the lost strike was, which is what actually happened.
	struct strike_point
	{
		hb::shared::game::tile_coord tile;
		int roll_index = 0; // 0-based, in roll order; NOT the index into the surviving list
	};

	// EVERYTHING A COLLECTED FOOTPRINT TILE CARRIES BESIDES ITS POSITION. Filled in lockstep with the tile
	// list by every collector, so one subscript reads a tile and what is true about it.
	//
	// IT IS ONE STRUCT AND NOT TWO PARALLEL VECTORS, deliberately. `strike_index` already had to ride
	// alongside the tiles once the stagger made an offset a property of the strike; `direct` is the second
	// such fact, and a third parallel array is a third length that can drift out of step with the other two
	// on any future edit. One vector of one struct has one length.
	//
	// BOTH FIELDS ARE DECIDED WHERE THE TILE IS PUSHED AND NEVER RE-DERIVED AFTERWARDS, which is the whole
	// reason this exists. A corridor unions its per-step square with the 1999 plus, and a multi-strike volley
	// unions N splash squares - so by the time the flattened list reaches the sweep, "which tile came from
	// where" is gone and no amount of comparing coordinates can recover it (two strikes' squares overlap; a
	// step tile of one step sits inside the splash square of the next).
	struct tile_source
	{
		// WHICH STRIKE THREW IT, as the 0-based ROLL index. 0 on every single-strike outcome, which is the
		// honest reading rather than a placeholder: an outcome that throws nothing separable threw one thing.
		int strike_index = 0;
		// IS THIS THE IMPACT TILE? true = pays the roll in full, false = pays splash_damage_pct percent of it
		// (spell_service.h's direct-versus-splash block). Defaults to the DIRECT side so a collector that
		// forgets to say produces the pre-splash behaviour rather than silently halving a spell - the same
		// direction every other fallback in this feature falls.
		bool direct = true;
	};

	// The running world server: a fixed-rate tick loop that accepts the internal login <->
	// world channel, validates and reserves enter-game preloads against the loaded maps, and
	// expires unclaimed reservations. The client-facing game port and live player simulation
	// arrive in later slices; this is the scaffolding tick (not the final tick-architecture
	// decision, which .claude/design/decisions.md still defers).
	class world_runtime
	{
	public:
		world_runtime(hb::shared::db::database& player, hb::shared::db::database& gamedata,
		              hb::shared::db::database& world, map_service& maps, creature_service& creatures,
		              item_service& items, dialogue_service& dialogue, shop_service& shops,
		              spell_service& spells, spell_shop_service& spell_shops, sky_service& sky, chat_log& chat,
		              const combat_config& combat,
		              const leveling_config& leveling, const ground_item_config& ground,
		              std::uint16_t interserver_port, std::uint16_t game_port, std::size_t max_players);

		// Runs until run_seconds elapses (0 = run forever). Returns 0 on a clean exit, 1 if a
		// listener could not be opened.
		[[nodiscard]] int run(double run_seconds);

		// Validates and reserves a preload (also reachable directly for the self-test). now is
		// the current monotonic loop time in seconds.
		[[nodiscard]] hb::shared::net::preload_response handle_preload(
			const hb::shared::net::preload_request& request, double now);

	private:
		// --- tick / loop timing tunables (relocated from file scope in world_runtime.cpp) ---
		static constexpr std::chrono::milliseconds tick_interval{50};        // simulation cadence (~20 TPS; scaffolding)
		static constexpr std::chrono::milliseconds network_poll_interval{2}; // IO polled far faster than the sim ticks
		static constexpr int max_accepts_per_tick = 8;           // new game connections accepted per tick
		static constexpr double max_advance_step_seconds = 1.0;  // clamp on one sim step's delta after a stall/break
		static constexpr double world_save_interval_seconds = 240.0; // periodic full-world flush to the database
		static constexpr double loop_hitch_warn_seconds = 0.05;  // a tick running this far behind its own clock logs a hitch (see decisions/server-tuning.md)

		// --- movement anti-speedhack budget ---
		static constexpr double min_move_interval_seconds = 0.18; // sustained-rate floor between two accepted steps
		// Token-bucket allowance ahead of real time: banked step floors a bunched arrival (server hitch,
		// network stall) may spend instead of being refused (see decisions/server-tuning.md).
		static constexpr double move_burst_steps = 2.0;

		// --- area of interest / npc activation ---
		static constexpr double hunger_percent_divisor = 100.0; // percent-of-max-hunger -> hunger points
		static constexpr double regen_interval_cut_limit = 0.90; // hard ceiling on a passive-regen interval cut
		static constexpr int aoi_radius_tiles = 20;        // entity streaming radius, Chebyshev tiles
		static constexpr int object_aoi_radius_tiles = 30; // static-object streaming radius (client overhang margin)
		static constexpr int npc_activation_radius_tiles = aoi_radius_tiles + 4; // npcs only think this close to a player
		static constexpr double npc_decision_interval_seconds = 0.5;
		static constexpr int npc_wander_goal_attempts = 8;      // tries to find a passable wander tile before idling
		static constexpr int creature_spawn_tile_attempts = 12; // tries to place a fresh spawn before the anchor
		static constexpr int npc_spawn_search_radius = 4;       // search radius if the anchor rect is blocked
		// Ring-search radius shared by every player-placement path (world entry, warp, teleport, revive,
		// recall) (see decisions/server-tuning.md).
		static constexpr int tile_recovery_radius_tiles = 30;

		// --- creature wander / respawn / ground-item sweep cadence ---
		static constexpr double creature_wander_stay_chance = 0.25;
		static constexpr double respawn_check_interval_seconds = 0.5;
		static constexpr int respawn_jitter_ms = 3000;
		static constexpr double ground_despawn_check_interval_seconds = 1.0;

		// --- inventory panel layout (wire-facing pickup placement) ---
		static constexpr int inventory_center_x = 157; // approx. centre of the client inventory panel, logical px
		static constexpr int inventory_center_y = 125;
		static constexpr int pickup_fan_step = 16;   // spacing of the fan-out grid around the centre
		static constexpr int pickup_fan_columns = 5; // the fan wraps every this many slots
		static constexpr int inventory_pos_z_max = std::numeric_limits<std::uint8_t>::max(); // wire bound (u8)
		static constexpr auto location_equipped = static_cast<std::uint8_t>(hb::shared::game::item_location::equipped);
		static constexpr auto location_inventory = static_cast<std::uint8_t>(hb::shared::game::item_location::inventory);
		static constexpr double min_step_pause_seconds = 0.05; // floor on a creature's on-tile rest (one server tick)

		// --- melee / attack / stance / facing timing ---
		static constexpr int hand_melee_reach_tiles = 1;
		static constexpr int dash_distance_tiles = 2;
		static constexpr double attack_swing_grace_seconds = 0.15; // absorbs tick quantization + client frame jitter
		static constexpr double player_stop_grace_seconds = 0.15; // delay before entity_stopped; avoids per-step flicker
		static constexpr double creature_attack_min_seconds = 0.6;
		static constexpr int creature_attack_variance_ms = 700;
		static constexpr std::uint8_t attack_type_basic = 0; // attack_request.attack_type values
		static constexpr std::uint8_t attack_type_dash = 1;
		static constexpr std::uint8_t attack_type_critical = 2;
		static constexpr std::uint8_t stance_peace = 0; // attack_request.stance: a swing in peace stance is animation-only
		static constexpr double stance_change_min_interval_seconds = 0.25; // floor between accepted stance changes (ours)
		static constexpr double facing_change_min_interval_seconds = 0.05; // floor between accepted turns (ours)

		// --- combat / durability ---
		static constexpr double creature_defense_softness = 50.0; // effective-hp shaping for experience reward
		static constexpr int weapon_wear_per_hit = 1; // durability shaved off the attacker's weapon per landed hit
		static constexpr int armor_wear_per_hit = 1;  // durability shaved off one worn piece per hit taken

		// --- spell resolution ---
		static constexpr double milliseconds_per_second = 1000.0;
		static constexpr int max_wire_stacks = 255;   // entity_status_effects.stacks is a u8
		static constexpr double percent_full = 100.0; // magic_protection_pct divisor
		static constexpr int spell_mastery_default = 100; // no skill system yet; mastery 100 means nothing fizzles
		static constexpr int spell_int_roll_floor = 50;
		static constexpr int spell_int_roll_divisor = 2;
		static constexpr int spell_success_min_pct = 5;   // never certain failure
		static constexpr int spell_success_max_pct = 100; // the roll is dice(1, 100)
		static constexpr int spell_debug_max_victim_notes = 24;         // diagnostics only: resolution record cap
		static constexpr std::size_t spell_debug_max_strike_notes = 12; // diagnostics only: strike-list cap
		static constexpr std::size_t determinate_footprint_tiles = 1; // footprint size the exclusive-ward gate judges
		// How far (Chebyshev tiles) a named target may have drifted and still pull the aim onto its new tile
		// (spells.md 4.56) (see decisions/server-tuning.md).
		static constexpr int spell_target_tolerance_tiles = 1;

		// --- spell diagnostics: tile/strike/field hashable keys ---
		static constexpr int tile_key_shift = 16; // pack_tile_key: x in the high half, y in the low
		static constexpr std::uint32_t tile_key_low_mask = 0xffffu;
		static constexpr int strike_key_roll_shift = 32; // pack_strike_key: victim | roll | outcome
		static constexpr int strike_key_outcome_shift = 48;
		static constexpr std::uint64_t strike_key_field_mask = 0xffffu;
		static constexpr int field_hit_key_field_shift = 32; // pack_field_hit_key: victim | field

		// --- chat ---
		static constexpr std::string_view chat_trim_bytes = " \t\r\n\v\f";
		static constexpr std::uint8_t chat_printable_min = 0x20; // space; the printable ASCII window a chat line may carry
		static constexpr std::uint8_t chat_printable_max = 0x7E; // '~'

		// --- file-local helpers relocated from anonymous namespaces in world_runtime.cpp (private: only this
		// class's own methods call them; see world_runtime.cpp for bodies and per-function rationale) ---
		[[nodiscard]] static double monotonic_seconds();
		[[nodiscard]] static std::string_view trim_chat_text(std::string_view text);
		[[nodiscard]] static bool known_contains(const std::vector<std::uint32_t>& ids, std::uint32_t id);
		static void queue_entity_moved(hb::shared::net::connection& conn, std::uint32_t id,
		                               const hb::shared::game::entity& subject);
		[[nodiscard]] static std::int64_t as_int64(const hb::shared::db::value& column);
		[[nodiscard]] static std::optional<std::int64_t> as_nullable_int64(const hb::shared::db::value& column);
		[[nodiscard]] static hb::shared::db::value nullable_cell(const std::optional<std::int64_t>& stored);
		[[nodiscard]] static std::array<std::uint16_t, hb::shared::net::character_stat_count> to_wire_stats(
			const stat_block& s);

		// --- spell diagnostics: enum -> short name, for log/resolution-record lines only (never the wire) ---
		[[nodiscard]] static std::string_view outcome_kind_name(int kind);
		[[nodiscard]] static std::string_view stat_pool_name(int pool);
		[[nodiscard]] static std::string_view outcome_target_name(int target);
		[[nodiscard]] static std::string_view beat_mode_note(int mode);
		[[nodiscard]] static std::string strike_list_note(const std::vector<strike_point>& strikes,
		                                                  int strike_step_ms);
		[[nodiscard]] static std::string_view attack_permission_name(hb::shared::game::attack_permission permission);
		[[nodiscard]] static constexpr std::uint32_t pack_tile_key(int tile_x, int tile_y);
		[[nodiscard]] static constexpr std::uint64_t pack_strike_key(std::size_t outcome_index, int roll_index,
		                                                             std::uint32_t victim_id);
		[[nodiscard]] static constexpr std::uint64_t pack_field_hit_key(std::uint32_t field_id,
		                                                                std::uint32_t victim_id);
		[[nodiscard]] static constexpr bool same_field_slot(int group_a, int x_a, int y_a, int group_b, int x_b,
		                                                    int y_b);
		[[nodiscard]] static constexpr hb::shared::game::tile_delta perpendicular_of(
			hb::shared::game::direction facing);
		[[nodiscard]] static bool npc_interaction_allowed(const hb::shared::game::player& player,
		                                                  const hb::shared::game::entity& npc_entity);

		// Walkability oracle over a loaded map for the server-side pathfinder (NPCs). Same rule as the client
		// (in-bounds AND not blocked AND not water) via the shared map_data::is_passable. Private: only
		// decide_npc/plan_wander_path build one, each locally, to hand to game::find_path.
		class map_passability final : public hb::shared::game::passability
		{
		public:
			explicit map_passability(const hb::shared::game::map_data& map) : m_map(map) {}

			[[nodiscard]] bool is_walkable(int x, int y) const override { return m_map.is_passable(x, y); }

		private:
			const hb::shared::game::map_data& m_map;
		};

		// One live PvP aggression mark: "<aggressor_id> struck me first, and until <expires_at_seconds> I may
		// strike back - up to and including killing them - with no criminal brand." Held on the player who was
		// STRUCK and keyed by the striker, because the exemption has to be earned against a specific person:
		// keyed any looser, being punched once would license killing anyone.
		//
		// Transient by design and never persisted. It describes a fight in progress, not character state, so a
		// relog is not a way to launder an exemption OR to escape one - and there is nothing here for the SQL
		// agent to store (no migration, no column).
		struct aggression_mark
		{
			std::uint32_t aggressor_id = 0;
			double expires_at_seconds = 0.0;
		};

		// One game-port connection: a client that has connected and may or may not have claimed
		// its ticket yet. Once entered, the spawned player entity lives here.
		struct client_session
		{
			hb::shared::net::connection conn;
			bool entered = false;
			std::int64_t character_id = 0;
			std::int64_t account_id = 0; // owning account (player_items rows minted on pickup need it)
			std::string name;
			std::string map_name; // the map the character is on (for move validation against its tiles)
			hb::shared::game::player entity;
			double last_move_seconds = 0.0;   // monotonic time of the last accepted step (diagnostics + the
			                                  // settle collapse a warp does; NOT the anti-speedhack test)
			// PRE-ENTRY WATCHDOG: a FIXED deadline from accept, not an idle timer - stamped once here and never
			// touched again by any later traffic (world_enter_deadline_seconds; pre_entry_timed_out). Only
			// enter_request_received (below) retires it. Meaningless once entered - nothing reads it past that
			// point.
			double accepted_at_seconds = 0.0;
			// True the instant a world_enter_request lands on this session (service_clients peeks the tick's
			// batch for the id before checking the deadline, so a request that arrives in the same tick the
			// deadline trips still counts) - retires the fixed deadline above regardless of whether the request
			// then succeeds; handle_world_enter decides that separately. Never reset once set.
			bool enter_request_received = false;
			// THE ANTI-SPEEDHACK BUDGET: the earliest arrival time at which the next step may be accepted.
			// It is a token bucket, not a minimum gap - an accepted step pushes it forward by one movement
			// floor from wherever it already stood, but never from further back than move_burst_steps floors
			// behind real time. So a player who has been walking normally carries a small banked allowance
			// and a burst of steps arriving together (a server hitch, a network stall) spends it instead of
			// being refused, while the sustained rate stays bounded at one step per floor exactly as before.
			// See move_burst_steps above and decisions/server-tuning.md for the report this came out of.
			double move_ready_at_seconds = 0.0;
			double settled_at_seconds = 0.0;  // time the player's current step finishes sliding onto its tile;
			                                  // creatures only strike a target that is fully settled (not gliding)
			// THE TILE THIS PLAYER IS STEPPING OFF (spells.md 4.4b). entity.tile_x/y is already the DESTINATION
			// the instant a step is accepted, so a spell beat landing mid-step has only half the straddle
			// without this. Stamped beside last_move_seconds / settled_at_seconds at every accepted step, and
			// read ONLY through step_occupancy, which refuses it once the step has settled and refuses it again
			// unless it is one tile from the destination - so a warp, which snaps the tile and leaves this
			// behind, can never resurrect a tile the player is no longer anywhere near.
			int step_from_x = 0, step_from_y = 0;
			// a step of this player has been streamed to observers and no stop has been sent for it yet. The
			// move stream carries steps, not stops, so without an explicit entity_stopped a remote that stops
			// mid-journey keeps walking on every other screen (the 1999 server broadcast DEF_OBJECTSTOP for
			// exactly this). settle_stopped_players sends it once settled_at_seconds passes. Mirrors the
			// creature-side npc::moving_streamed.
			bool moving_streamed = false;
			double flinch_until = 0.0;        // staggered by a hit until this time: moves are rejected while it plays
			bool dead = false;                // killed and awaiting a player-triggered revive: immovable, cannot act,
			                                  // and never persisted as a death state (save writes the revived state)
			// vital pools (computed from the character's stats at enter; current changes with combat/regen).
			// Authoritative HP lives here - the client mirrors it for the bar via entity_hp.
			int current_hp = 1, max_hp = 1;
			int current_mp = 0, max_mp = 0;
			int current_sp = 0, max_sp = 0;
			int hunger = 0, max_hunger = 0;
			// fractional debt carried between steps so running's sub-1 SP cost per tile and hunger's sub-1 loss per
			// SP accumulate smoothly (see handle_move): SP is spent once run_sp_debt crosses 1, hunger once its debt
			// crosses 1. Reset is harmless (they only ever hold < 1).
			double run_sp_debt = 0.0;
			double hunger_debt = 0.0;
			stat_block stats;                 // the character's seven primary stats + level (vitals, regen dice, cap checks)
			int unspent_stat_points = 0;      // level-up points earned but not yet allocated; reconciled at world-enter
			                                  // (base + allocated + unspent == earned) and spent via allocate_stats_request
			std::uint64_t experience = 0;     // experience INTO the current level (per-level storage; resets on
			                                  // level-up). The level itself is authoritative in stats.level.
			// per-pool passive regen bookkeeping: the monotonic time of the last tick and the randomized wait until
			// the next one, for each of HP / MP / SP (0 last = not yet seeded). last_run_seconds is when the player
			// last took a running step - SP regen pauses for a short window after it (regen only while not running).
			double last_hp_regen_seconds = 0.0, next_hp_regen_seconds = 0.0;
			double last_mp_regen_seconds = 0.0, next_mp_regen_seconds = 0.0;
			double last_sp_regen_seconds = 0.0, next_sp_regen_seconds = 0.0;
			double last_run_seconds = 0.0;
			int spawn_x = 0, spawn_y = 0;     // the character's enter tile (its respawn point for now)
			double last_attack_seconds = 0.0; // monotonic time of the last melee swing (attack-cooldown floor)
			double last_stance_change_seconds = 0.0; // monotonic time of the last ACCEPTED explicit stance change
			                                         // (stance_change_min_interval_seconds bounds the broadcast)
			double last_facing_change_seconds = 0.0; // monotonic time of the last ACCEPTED turn in place
			                                         // (facing_change_min_interval_seconds bounds the broadcast)
			// object ids this connection has been told about (its current interest set). The interest
			// CENTER is the player's own authoritative position - locked there for normal players so a
			// client cannot ask to stream a distant region (anti-maphack). A future role gate opens it for
			// trusted admin/observer accounts.
			std::vector<std::uint32_t> known_ids;
			// static map-object ids this connection has been told about (a parallel interest set, kept
			// separate from known_ids so the two streams never collide). Objects never move, so this only
			// changes when the observer itself crosses an object's interest range.
			std::vector<std::uint32_t> known_object_ids;
			// teleport tiles this connection has been told about, as packed (x<<16|y) keys (a parallel
			// interest set, like known_object_ids). Teleport tiles never move; the client renders them.
			std::vector<std::uint32_t> known_teleport_tiles;
			// source teleport tiles whose BLOCKED attempt has already been logged this visit (packed x<<16|y),
			// so a denied teleport logs once, not on every step onto it. Cleared on each warp.
			std::unordered_set<std::uint32_t> logged_blocked_teleports;
			// pending teleport: set when this player STEPS onto a teleport tile. The warp/rejection is deferred
			// until teleport_resolve_seconds (the step's accept time + its render-slide duration), so the player
			// teleports only once it is fully on the tile; until then it is locked (handle_move rejects its
			// moves). Players only - npcs never run handle_move, so they can never teleport.
			bool teleport_pending = false;
			map_teleport pending_teleport{};
			double teleport_resolve_seconds = 0.0;
			// the character's owned items, loaded from player.db at world entry. Held as the ready-to-send wire
			// shape (display_id already resolved from the item definition), so the inventory snapshot is just a
			// copy. Mutated in-world by drop/pickup/equip and written back to player_items.
			std::vector<hb::shared::net::inventory_item> inventory;
			// ground-item instance ids this connection has been told about (a parallel interest set, like
			// known_object_ids). Driven by the observer's movement AND by drops/pickups/despawns nearby.
			std::vector<std::uint32_t> known_ground_item_ids;
			// ground-field CELL ids this connection has been told about - the same kind of parallel interest
			// set, driven by the observer's movement and by placements/expiries nearby (ground_fields.md 8).
			//
			// CLEARED IN perform_warp, and note that known_ground_item_ids IS NOT. That omission self-heals
			// into redundant messages rather than a bug - stream_ground_items reconciles against what is in
			// range, so a stale id from the old map is simply "no longer in range" and produces one extra
			// vanish - but it is not a pattern to copy. A field cell is worse to leave stale than an item:
			// its vanish carries a REASON, so a stale id from the old map would eventually be reported to the
			// client as `expired` and play a death animation for a fire on a map the player has left.
			std::vector<std::uint32_t> known_field_cell_ids;
			// per-effect use cooldown: effect_id -> the earliest wall-clock millisecond it may fire again. The
			// cooldown is a property of the EFFECT (item_effects.cooldown_ms), so all items running the same effect
			// share one gate. IN MEMORY ONLY - the one place a millisecond wall clock survives the standards wave
			// (shared/util/unix_time.h); nothing here is ever persisted.
			std::unordered_map<int, hb::shared::util::unix_millis> effect_cooldown_until_ms;
			// live NPC conversation (working/reference/historical/docs/plans/npc-dialogue.md) - transient, NEVER persisted: the creature guid
			// the player is talking to (0 = none) and where the conversation stands (0 = the offering menu, else
			// the current talk node id). One conversation at a time; auto-ended by movement out of range, combat,
			// a warp, the NPC dying, or disconnect.
			std::uint32_t talk_npc_guid = 0;
			std::uint32_t talk_node_id = 0;
			// the shop the interaction has open (.claude/design/plans/completed/shop-dialog.md; 0 = none). Lives INSIDE the NPC
			// interaction: opened from a Shop offering on talk_npc_guid, cleared whenever the interaction ends
			// (leave, range break, combat, warp, NPC death, disconnect) - so every shop action is implicitly
			// range-guarded by the same rules a conversation is.
			std::uint32_t shop_id = 0;
			// the SPELL shop the interaction has open (.claude/design/plans/completed/magic-shop.md sect. 8; world.db spell_shops.id,
			// 0 = none). Held exactly as shop_id is and cleared by the same interaction end; at most one of the two
			// is ever non-zero, because opening either shop closes the other.
			std::uint32_t spell_shop_id = 0;
			// chat rate limiting (.claude/design/plans/completed/chat_system.md), NEVER persisted: the tokens this player holds
			// and the monotonic time the bucket was last refilled. The bucket starts FULL so a player may speak
			// the moment they enter, refills at one token per chat_rate_period_seconds, and is capped at
			// chat_rate_burst. A zero timestamp means the player has not spoken yet - the first line seeds it.
			double chat_tokens = static_cast<double>(chat_rate_burst);
			double chat_tokens_seconds = 0.0;
			// who has attacked THIS player recently, and until when (see aggression_mark). Read only when a
			// player kills a player, to answer "was this retaliation?". Expired entries are dropped lazily as
			// the list is walked, so a long session cannot grow it without bound: it can only ever hold one
			// entry per player who is currently in a fight with this one.
			std::vector<aggression_mark> aggressors;

			// --- spells (.claude/design/plans/spells.md) ---
			// The character's BOOK: the internal spell names loaded from player.db character_spells at world
			// entry. The table is the single source of truth; this is its in-memory copy for the cast gate,
			// re-validated against the catalog at entry and on every map change. A row naming a spell that no
			// longer EXISTS is deleted; a row whose requirement is merely unmet is never touched, because
			// learning is permanent and losing the INT disables a spell, it does not unlearn it (4.14 / 4.17).
			std::vector<std::string> known_spells;
			// A cast in flight, in TWO steps (spells.md 4.32, amended): spell_arm_request starts the wind-up
			// with no aim, spell_release_request supplies the aim and fires it.
			//
			// THE ARM ENDS WHEN THE PLAYER ENDS IT, AND ONLY THEN (spells.md 4.35). There is no expiry: an
			// armed spell waits for its aim for as long as the player wants it to. It leaves this state
			// exactly six ways - it resolves, the player moves, the player sends spell_cancel_request, the
			// player arms another spell, the caster TAKES DAMAGE (4.35a2 - any negative delta reaching
			// apply_health_delta), or the world takes it (death, a warp). The last five all run through
			// cancel_cast, so every one of them retracts the observers' rune circles; only the three the
			// player did not choose - being hit, dying, warping - also send cast_interrupted.
			bool cast_armed = false;    // a spell is selected and winding up / waiting for its aim
			bool cast_released = false; // the aim arrived and passed its gates; resolution is scheduled
			int cast_spell_id = 0;
			std::uint32_t cast_target_id = 0;
			int cast_tile_x = 0, cast_tile_y = 0;
			double cast_resolve_seconds = 0.0; // monotonic time the wind-up completes. A release BEFORE this
			                                   // waits for it, so a spell always fires wound up and cast_ms
			                                   // stays as authoritative as spell_cast_begin promised.
			std::uint32_t cast_id = 0;         // ties this cast's resolve + every hit it causes together
			// THE SAFE ATTACK MODE THE RELEASE WAS MADE UNDER (spells.md 4.58), held from the release until
			// resolve_spell_cast copies it onto the pending cast. NOT a persistent server-side setting: the
			// mode itself lives on the client and rides in on every attack_request / spell_release_request,
			// which is what lets one bit govern melee and casting identically. Defaults to the SAFE value, so
			// a cast that somehow reached resolution without a release cannot hurt its own caster.
			bool cast_safe_attack = true;
			// per-spell cooldown: spells(id) -> the earliest monotonic time it may be cast again. Unlike the
			// item effect cooldown (which is keyed by EFFECT so two items sharing one effect share its gate),
			// a spell's cooldown is its own - there is nothing to share it with.
			std::unordered_map<int, double> spell_cooldown_until;
			// TIMED states currently on this player. Server-only and NEVER persisted: cleared on logout,
			// matching the original. See active_status.h for why this is not on the shared entity.
			std::vector<active_status> statuses;

			// --- A PENDING RESURRECTION OFFER (spells.md 4.50 item 8) ---
			//
			// Set on the DEAD player, never on the caster: the offer is a question put TO them, and they are
			// the one thing every part of answering it needs to find. It is the exact shape 1999 used -
			// m_bIsBeingResurrected plus a yes/no reply (Game.cpp:46853) - with an expiry and a named caster
			// added, and with the same anti-cheat consequence: an acceptance arriving with no offer standing
			// is a forged reply and is dropped.
			//
			// A SECOND OFFER REPLACES THE FIRST rather than being refused, and that is deliberate. Refusing
			// would make one cast on a corpse a LOCK on it - cast Resurrection on a body you do not intend to
			// raise and nobody else can raise it either until the timer runs out. Replacement makes the newest
			// offer the live one, which is also the one whose caster is most likely still standing there.
			std::uint32_t resurrect_offer_caster_id = 0;    // 0 = no offer stands
			double resurrect_offer_expires_seconds = 0.0;   // monotonic; past it the offer has lapsed
			std::string resurrect_offer_caster_name;        // for the log and (later) the prompt's line
		};

		// WHO caused a health change - the kill CREDIT, not the presentation. It answers exactly three
		// questions and nothing else: what experience a creature kill pays, whether a player kill is murder,
		// and who a struck creature turns on. Both members may be empty, because a health change need not have
		// an attacker at all: the debug kill has none today, and a poison tick whose caster has logged out will
		// have none later. The id is carried ALONGSIDE the session pointer rather than derived from it for
		// exactly that reason - "struck by someone who is gone" has to stay expressible without a dangling
		// pointer, and a creature attacker contributes nothing BUT its id.
		struct health_source
		{
			client_session* player = nullptr; // the attacking player, while their session is live
			std::uint32_t id = 0;             // the causer's object id (0 = nothing caused this)
		};

		// A live item lying on a world tile (gamedata.db ground_items). A tile holds a stack ordered by z; the
		// top (highest z) is the only one rendered and the only one a pickup takes.
		//
		// OWNERSHIP IS A CHARACTER, NOT AN OBJECT (standards wave, 2026-09-16). It used to be the dropper's
		// runtime OBJECT id - persisted as such, so after a restart it named whoever happened to receive that
		// object id next. It is now the owning CHARACTER id, which survives a restart and a relog; the wire's
		// owner_id (an object id) is resolved from it at send time. owner_character_id and owner_protect_until
		// are set together or not at all, exactly as the gamedata.db row enforces: no owner means free for all.
		struct ground_item
		{
			std::uint32_t instance_id = 0; // ground_instance_id (durable + wire id)
			int item_id = 0;               // world.db items(id)
			int display_id = 0;            // resolved from the item definition (the wire icon)
			std::string item_name;         // internal name, resolved from the definition (the Alt label / future cache)
			std::string map_name;
			int x = 0;
			int y = 0;
			int z = 0;
			int quantity = 1;
			// the dropped instance's wear, restored on pickup; nullopt (NULL) = never initialised, enters at full
			std::optional<int> current_durability;
			std::optional<std::int64_t> owner_character_id;                   // player.db characters(id); nullopt = free
			hb::shared::util::unix_seconds dropped_at{};                       // floored
			hb::shared::util::unix_seconds despawn_at{};                       // dropped + lifetime, ceiled
			std::optional<hb::shared::util::unix_seconds> owner_protect_until; // dropped + owner window, ceiled;
			                                                                  // set exactly when there is an owner
		};

		// The three stored instants of a fresh drop, from one wall-clock reading. dropped_at floors; both
		// deadlines ceil (unix_time.h deadline_after), so neither window is ever shorter than configured.
		// `owned` = false yields no protect deadline at all. PURE and static for self_test_ground_item_windows.
		struct ground_item_windows
		{
			hb::shared::util::unix_seconds dropped_at{};
			hb::shared::util::unix_seconds despawn_at{};
			std::optional<hb::shared::util::unix_seconds> owner_protect_until;
		};
		[[nodiscard]] static ground_item_windows ground_windows_for(hb::shared::util::unix_millis now,
		                                                            std::chrono::milliseconds lifetime,
		                                                            std::chrono::milliseconds owner_protect,
		                                                            bool owned);
		// THE LOAD-TIME CLAMP: a resumed item's deadlines are pulled back to no later than "now plus the
		// configured window", so a config that shrank a window, or a system clock that moved backwards while the
		// server was down, cannot leave an item unpickable or undespawnable for longer than one fresh drop would
		// be. Deadlines already inside the window are left exactly as stored. Returns whether anything moved.
		// PURE and static for self_test_ground_item_windows.
		[[nodiscard]] static bool clamp_ground_windows(ground_item& item, hb::shared::util::unix_millis now,
		                                               std::chrono::milliseconds lifetime,
		                                               std::chrono::milliseconds owner_protect);
		// WHAT THE WORLD TELLS THE LOGIN SERVER about one character (character_presence_request). An entered
		// session wins over a reservation: both can hold for the instant between a claim and the erase of the
		// pending entry, and "in the world" is the stronger refusal. PURE and static for
		// self_test_character_presence.
		[[nodiscard]] static hb::shared::net::character_presence presence_verdict(bool entered_session,
		                                                                          bool pending_reservation);

		// --- A PLACED GROUND FIELD (.claude/design/plans/ground_fields.md 3) ---
		//
		// ONE PER CAST THAT PLACED ONE. It lives on the world runtime beside m_ground_items, and the three
		// places it deliberately does NOT live are the whole design:
		//
		//   NOT ON THE CASTER   - they log out, and the field must not.
		//   NOT ON map_data     - that is shared, read-only, and compiles into the client (the mistake
		//                         active_status.h refuses for statuses).
		//   NOT ON pending_cast - that retires when its last beat lands; a field's life begins there.
		//
		// SELF-CONTAINED, exactly as pending_cast is and for the same three reasons, only more so because a
		// field lives thirty seconds rather than one: the caster can log out, the catalog can be force-pushed
		// out from under it by a content edit, and A BRAND EARNED AT SECOND 3 MUST NOT CHANGE WHO A TICK AT
		// SECOND 25 MAY STRIKE. So the identity, the stats and the safe-attack mode are snapshots and the
		// payload is a copy, never a pointer into the catalog.
		//
		// THE CASTER LOGGING OUT DOES NOT STOP IT, and this is the ONE place a field must not follow
		// pending_cast - which abandons a schedule whose caster is gone, because "a null session cannot be
		// judged for a murder". That cannot apply to a 30-second hazard: it would make disconnecting the way
		// to cancel your own field, and would make a field vanish from under the feet of the people standing
		// in it. The right precedent is tick_status_effects, whose ticks go on landing whether or not their applier
		// is still connected: it looks the applier up fresh by id, and one who has logged out simply resolves to
		// nothing, because "the applier may well have logged out". A FIELD IS A POISON THAT LIVES ON THE
		// GROUND. Do not "fix" this into consistency with pending_cast.
		struct ground_field
		{
			std::uint32_t field_id = 0;
			// PRESENTATION ONLY. It rides ground_field_appeared so the client can attribute the art, and it is
			// the credit id on the damage - but the field does not need the caster to exist and never holds
			// them. 0 is not special here: it is a real object id that may no longer resolve to a session.
			std::uint32_t caster_id = 0;
			// WHO THE CASTER IS ACROSS A RELOG, and the reason it is not `caster_id`. A field damages its own
			// caster (see apply_field_cell_tick), so the tick has to recognise them - and an object id is minted
			// fresh by world enter, so a caster who logs out and back in comes back as a DIFFERENT id, is judged
			// as a same-faction bystander, and walks out of their own fire. That would make relogging the way to
			// stand safely in your own wall, the same failure mode this struct already refuses for cancelling
			// one. The character id is the durable identity, so it is what the rule is keyed on; `caster_id`
			// stays the presentation/credit id and nothing else. 0 means "no character", which no placed field
			// has, and is treated as "matches nobody".
			std::int64_t caster_character_id = 0;
			std::uint32_t cast_id = 0; // the cast that placed it, for the log line only
			std::string map_name;      // NEVER re-read from the caster's session, which may warp
			int spell_id = 0;
			std::string spell_name;    // internal name, for the log line
			int element = 0;           // hb::shared::game::damage_element, stamped onto every spell_hit
			// WHAT EVERY TICK OF THIS FIELD CARRIES (world.db 0112; spells.md 4.73b) - the placing spell's
			// closure, and a FOURTH SNAPSHOT for exactly the reasons the other three are snapshots: a content
			// edit can rebuild the catalog under a field that has 25 seconds left to burn, and the honest
			// semantics is that the field goes on being what it was placed as. `element` beside it is a lossy
			// PROJECTION of this set (display_element_of), so the set cannot be rebuilt from it; nor from
			// `spell_id`, which is the id the catalog held at placement and a reseed can move.
			hb::shared::game::aspect_set aspects = hb::shared::game::magic_pass_aspects();
			int field_group = 0;       // the (map, tile, field_group) "one per tile" key
			double tick_interval = 0.0; // seconds, from the placement row's tick_ms
			stat_block caster_stats;                              // snapshot: the field's power was set at placement
			hb::shared::game::combatant_identity caster_identity; // snapshot: see the block above
			// SNAPSHOT OF THE MODE THE RELEASE WAS MADE UNDER (spells.md 4.58), AND IT NO LONGER REACHES THE
			// CASTER. It still decides who ELSE a field may strike; the caster is judged by neither of these
			// two flags any more (apply_field_cell_tick has the reasoning).
			bool safe_attack = true;
			bool offensive = false;     // snapshot of spell.category == offensive
			// `can_target_self` USED TO LIVE HERE AND IS DELIBERATELY GONE. A field applies to whoever is
			// standing on the tile, so the spell's self-targeting flag has no reader on this path; leaving it
			// snapshotted would be dead state that reads like a rule.
			bool can_target_friendly = false;
			// THE OUTCOME SET APPLIED AT EACH CELL EACH TICK, copied at placement. A copy for the same reason
			// pending_cast copies its spell_definition: a cache force-push after a content edit can rebuild the
			// catalog under a field that has 25 seconds left to burn, and the honest semantics is that the field
			// goes on being what it was placed as.
			std::vector<spell_outcome_def> payload;
		};

		// ONE TILE OF A FIELD. Its own id because the WIRE is per cell, not per field (ground_fields.md 8): a
		// field straddling the interest-area edge has cells in and out, so a per-field message would be
		// all-or-nothing and would re-send the whole list every time one cell expired.
		//
		// EVERY CLOCK HERE IS MONOTONIC LOOP TIME (the `now` the sim runs on), never epoch ms - a field never
		// touches a database, so there is nothing for a wall-clock to be comparable with, and the tick sweep
		// compares against the same `now` every other sweep uses.
		struct ground_field_cell
		{
			std::uint32_t cell_id = 0;
			std::uint32_t field_id = 0;
			int x = 0, y = 0;
			double placed_at = 0.0;   // drives age_ms on the wire: 0 age = play the intro
			// PER-CELL LIFETIME JITTER, and it is why this is on the CELL rather than derived from the field:
			// expires_at = placed_at + duration_ms + iDice(1,4) * 1000 (the 1999 roll at Game.cpp:25543), so a
			// wall dies raggedly over four seconds instead of the whole line blinking out on one frame.
			double expires_at = 0.0;
			double next_tick_at = 0.0; // each cell fires on its OWN clock, seeded one interval after placement
		};

		// --- the spell beat schedule (.claude/design/plans/spells.md 4.4a / 4.4b) ---
		// WHO A BEAT FINDS ON ITS TILE, and how much of them is there. A moving entity occupies BOTH the tile
		// it is leaving and the tile it is entering, in proportion to its progress through the step, so a tile
		// can hand back more than one candidate and each carries its own share. The two shares of one straddle
		// sum to exactly 1 - that is what makes a boundary neither an exploit nor a double punishment.
		struct tile_occupancy
		{
			client_session* player = nullptr; // exactly one of these two is set
			npc* creature = nullptr;
			double share = 0.0; // 0 < share <= 1; a magnitude is paid out times this
		};

		// ONE OUTCOME LANDING ON ONE TILE, waiting for its beat. A cast's footprint is decomposed into these at
		// resolve time and they then fire one at a time, each against whoever is on its tile WHEN IT LANDS.
		struct scheduled_application
		{
			std::size_t outcome_index = 0; // into pending_cast::spell.outcomes
			int tile_x = 0, tile_y = 0;
			int offset_ms = 0; // from the resolve. 0 for every application of a retarget_each_tick=0 spell.
			// WHICH STRIKE THREW THIS, as its 0-based ROLL index (spells.md 4.48). It is the scope of
			// spells.max_hits_per_target_per_strike - "per spawned projectile" is per strike, and a strike is
			// one beat - so the cap counter is keyed by it rather than by the beat or the tile.
			//
			// A NON-MULTI-STRIKE OUTCOME IS ONE STRIKE, index 0, which is the only reading that keeps the cap
			// meaning the same thing on every row: an outcome that throws nothing separable threw one thing.
			int strike_index = 0;
			// IS THIS TILE THE OUTCOME'S IMPACT, or one of the tiles around it (spell_service.h's
			// direct-versus-splash block)? Decided by the collector that pushed the tile and carried here
			// unchanged, because the footprint that could answer it is gone by the time the beat lands.
			//
			// TRUE IS THE PRE-SPLASH BEHAVIOUR, so an application built without an opinion pays in full. It
			// is read by the `damage` kind alone; every other kind ignores it, exactly as it ignores the
			// percentage itself.
			bool direct = true;
		};

		// A CAST THAT HAS RESOLVED BUT NOT YET FINISHED LANDING. Deliberately self-contained: it holds NO
		// pointer to the caster's session and NO pointer into the spell catalog, because both can die under it
		// inside the second its beats take to arrive (a logout, a cache force-push after a content edit). The
		// caster is looked up FRESH by id at every beat; the spell definition is a copy taken at resolve time,
		// which is also the honest semantics - the cast was judged by the catalog as it stood when it fired.
		struct pending_cast
		{
			std::uint32_t cast_id = 0;
			std::uint32_t caster_id = 0;
			std::string map_name; // the map the cast landed on - NEVER re-read from the session, which may warp
			spell_definition spell;
			stat_block caster_stats;                              // snapshot: the cast's power was set when it fired
			hb::shared::game::combatant_identity caster_identity; // snapshot: a brand earned by an early beat
			                                                      // must not change who a later beat may strike
			// SNAPSHOT, for the same reason and read at every beat (spells.md 4.58). The caster's safe attack
			// mode as it stood at the RELEASE: true = allies and the caster are skipped, false = everything in
			// the footprint is struck, the caster included. Toggling the mode mid-flight does not reach a cast
			// already in the air - one cast is judged under one set of rules.
			bool safe_attack = true;
			int aim_x = 0, aim_y = 0;
			double started_at = 0.0; // monotonic time of the resolve; every offset_ms is measured from it
			std::vector<scheduled_application> applications; // sorted by offset_ms, STABLE so ties keep ordinal order
			std::size_t next = 0;                            // how many have fired
			bool abandoned = false;                          // the caster went away mid-schedule
			// PER TARGET, AND IT OUTLIVES THE BEATS - which is the whole reason it lives here rather than as a
			// local in the resolver. max_hits_per_target_* is a cap on what ONE ENTITY takes from one tick, and
			// spreading a tick over a second must not turn it into a cap per beat or per tile.
			//
			// IT COUNTS DAMAGE APPLICATIONS AND NOTHING ELSE (user, 2026-09-07). Only outcome_kind::damage
			// charges these two counters; a status, a removal, a heal, a restore and an item grant all resolve
			// without spending. Every write to either map is inside the one gated block in apply_spell_beat -
			// there is no second site, and a new one would silently reintroduce the fault where a Chill rider
			// could not land because the damage strikes ahead of it had eaten the budget.
			//
			// FLAGGED, NOT FIXED: this map is never cleared, so it spans the WHOLE CAST rather than one tick,
			// which makes max_hits_per_target_per_tick and _total read the same number and be functionally
			// interchangeable. Nothing exposes the difference today because tick_count is 1 on all 34 spells
			// and this runtime never reads that column at all - there is no second tick to clear against. The
			// clear belongs to whichever change first makes tick_count > 1 do something; adding it now would be
			// a no-op that looks like the columns are already distinguished.
			std::unordered_map<std::uint32_t, int> hits_this_tick;
			// PER (OUTCOME, STRIKE, TARGET) - the scope of spells.max_hits_per_target_per_strike, and the one
			// thing hits_this_tick cannot express. It lives here for the same reason that one does: a strike's
			// applications are spread across the schedule by strike_step_ms, so a counter local to a beat
			// would reset in the middle of the very thing it is counting. Keyed by pack_strike_key. Damage
			// only, exactly as hits_this_tick is.
			std::unordered_map<std::uint64_t, int> hits_this_strike;
			// the resolution record, accumulated across the beats and emitted as ONE line when the last lands
			std::string schedule_note;
			std::string victim_notes;
			int victim_notes_kept = 0;
			int victim_notes_dropped = 0;
			// DIAGNOSTIC ONLY, and it is what makes 4.4a readable off a single log line. `anchored` is everyone
			// standing in the footprint when the cast RESOLVED - the old target set, and exactly the set the old
			// instant resolution could ever have hit. `found` is everyone any beat actually landed on. An id in
			// `found` but not `anchored` WALKED IN; an id in `anchored` but not `found` WALKED OUT. Neither set
			// is read by anything that decides an outcome.
			std::unordered_set<std::uint32_t> anchored;
			std::unordered_set<std::uint32_t> found;
			// --- ONE "IMMUNE" PER VICTIM PER CAST, AND THIS IS WHAT MAKES IT ONE (user, 2026-09-08) ---
			//
			// A cast carrying damage AND a status rider announced its refusal TWICE on a warded victim: once for
			// the damage ordinal and once for the rider the same ward stopped. Two labels, one cause, and the
			// client queues one floating word per spell_hit with no de-duplication - the user saw it as
			// *"duplicated messages. I assume one for the application and the poison damage"*.
			//
			// DEDUPED RATHER THAN SILENCED, and the difference is the whole decision. A single Lightning Bolt
			// thrown at a warded player SHOULD say Immune - it arrives once and tells the caster their spell was
			// wasted - and a status-only spell (Poison, Paralyze) has no damage ordinal, so its rider's refusal
			// is the ONLY feedback there is and must survive. So the first refusal for a victim speaks and every
			// later one for that same victim in that same cast is dropped.
			//
			// PER CAST, NOT PER BEAT, for the same reason hits_this_tick is: a spell's ordinals are spread across
			// the beat schedule, so a set local to one beat would reset between the damage and the rider it is
			// meant to be deduplicating against.
			//
			// A FIELD TICK IS THE OPPOSITE CASE AND DOES NOT USE THIS - it announces nothing at all, because it
			// would otherwise restate the refusal once a second for the field's whole life (see tick_ground_field).
			std::unordered_set<std::uint32_t> announced_immune;
		};

		void accept_peers();
		void service_peers(double now);
		void dispatch_peer(hb::shared::net::connection& peer, const hb::shared::net::message& received,
		                   double now);
		// Answers the login server's delete guard from memory: is this character entered, or reserved and not
		// yet claimed? Never reads a database. The account id is logged, not matched - a character is present
		// or not whoever asks, and the login server has already proved ownership before it asks.
		[[nodiscard]] hb::shared::net::character_presence_response handle_character_presence(
			const hb::shared::net::character_presence_request& request) const;

		// Accepts up to max_accepts_per_tick new game connections and stamps each session's fixed pre-entry
		// deadline (client_session::accepted_at_seconds) with m_now_seconds - accept_clients cannot take `now`
		// as a parameter without disturbing every other call site of this shape, so it is one of the few paths
		// that reads the member instead (see m_now_seconds).
		void accept_clients();
		// Flushes queued messages and drains + dispatches incoming client packets. tick_now is the tick's
		// opening timestamp (used for the hitch report only); every REQUEST is handled against its own
		// freshly-sampled arrival time, because a request serviced at the end of a slow tick did not arrive
		// when that tick started - see the comment at the sampling site. Also closes a not-yet-entered session
		// whose fixed pre-entry deadline has passed with no world_enter_request received (pre_entry_timed_out)
		// - see world_enter_deadline_seconds.
		void service_clients(double tick_now);
		// Pure predicate behind the fixed pre-entry deadline, so it can be pinned without a socket: true once
		// `now` is more than `timeout_seconds` past `accepted_at_seconds` for a session that has not yet had a
		// world_enter_request land on it. Always false once enter_request_received is true, no matter how much
		// time has passed - receipt alone retires the deadline; whether entry then succeeds is
		// handle_world_enter's business, not this predicate's.
		[[nodiscard]] static bool pre_entry_timed_out(bool enter_request_received, double accepted_at_seconds,
		                                              double now, double timeout_seconds);
		// Claims a preload ticket and spawns the character into the world. Re-checks the reserved tile for
		// occupancy at claim time (resolve_landing_tile) - preload only validated it against map terrain - and
		// lands the player on the nearest free tile if it is now held, refusing (server_error) only if nothing
		// is free within tile_recovery_radius_tiles.
		[[nodiscard]] hb::shared::net::world_enter_response handle_world_enter(
			client_session& session, const hb::shared::net::world_enter_request& request);
		// A pre-entry session's message: only a well-formed world_enter_request acts, anything else is ignored.
		// Returns false for a refused enter (its reason is queued); the caller drops the session after the flush.
		[[nodiscard]] bool admit_to_world(client_session& session, const hb::shared::net::message& incoming);
		// Everything a newly entered player gets on the enter response's flush: inventory, spell book, sky.
		void send_entry_snapshot(client_session& session);
		// Routes one message from an ENTERED session to its handler by id. service_clients has already refused
		// the inter-server range and answered cache_sync_request; an id with no case is ignored.
		void dispatch_entered_message(client_session& session, hb::shared::net::message_id id,
		                              const hb::shared::net::message& incoming, double now);
		// Deserializes one request and hands it to `handler`; a malformed body is dropped without a reply.
		template <typename request_type, void (world_runtime::*handler)(client_session&, const request_type&)>
		void route_request(client_session& session, const hb::shared::net::message& incoming);
		// route_request for a handler that also takes the request's arrival time.
		template <typename request_type,
		          void (world_runtime::*handler)(client_session&, const request_type&, double)>
		void route_timed_request(client_session& session, const hb::shared::net::message& incoming, double now);
		// Answers the client's cache hash-validation (loc_item/effect/map/creature). Stateless, so it is served
		// before OR after world entry.
		void handle_cache_sync(client_session& session, const hb::shared::net::cache_sync_request& request);
		// Clock sync + latency probe: replies with the server's unix time, echoing the client's token so the client
		// can match the reply and measure the round-trip.
		void handle_server_time(client_session& session, const hb::shared::net::server_time_request& request);
		// Validates a client's one-tile step against the authoritative state (origin match, adjacency,
		// standable destination, not occupied by another entity, the anti-speedhack budget) and queues a
		// confirm or a snap-back reject. now is when the request ARRIVED, not when its tick opened.
		void handle_move(client_session& session, const hb::shared::net::move_request& request, double now);
		// This session's movement floor right now: the base floor stretched by any slowing status. One place,
		// because the budget test, the budget stamp and the revive/resurrect reset must all use the same number.
		[[nodiscard]] double move_floor_of(const client_session& session) const;
		// Charge one step to the anti-speedhack budget and stamp the step clocks. Called by EVERY path that
		// moves a player a tile - the ordinary step and the critical's dash lunge - so the budget cannot be
		// side-stepped by a movement that is not a walk. floor_seconds is this session's move_floor_of(), taken
		// as an argument because handle_move has already composed the status gates it comes from.
		static void spend_move_budget(client_session& session, double now, double floor_seconds);

		// --- entity streaming / area of interest ---
		// True when two tiles on the same map are within the interest radius (Chebyshev). The primitive
		// every visibility test is built on (player<->player, player<->npc).
		[[nodiscard]] bool within_interest(const std::string& map_a, int ax, int ay, const std::string& map_b,
		                                   int bx, int by) const;
		// True when any OTHER entity (player session or npc) on map_name stands on (x, y); exclude_id is the
		// mover's own object id so it never blocks itself.
		[[nodiscard]] bool tile_occupied(const std::string& map_name, int x, int y,
		                                 std::uint32_t exclude_id) const;
		// Reconcile one observer's interest in a subject (a player session or an npc): appeared on entering
		// range, vanished on leaving. Returns whether the subject was ALREADY visible (and still is), so the
		// caller can additionally send a moved message for the subject that actually stepped.
		bool stream_to(client_session& observer, std::uint32_t subject_id, const std::string& subject_map,
		               const hb::shared::game::entity& subject, const std::string& subject_name,
		               hb::shared::net::entity_kind kind, int attack_delay_ms = 0);

		// --- INVISIBILITY (#32), AND THE ONLY PLACE IT IS ENFORCED (spells.md 4.50 item 20; world.db 0101) ---
		//
		// Is `subject_id` HIDDEN from this observer right now? True only when the subject carries a status with
		// status_effects.hides_from_enemies AND the observer reads them as an ENEMY (the shared
		// compute_relationship, so the server's concealment and the client's nameplate can never disagree about
		// who that is). An ally, a neutral and the carrier themselves all see them normally - and see the
		// client's translucent shimmer, which is that side's whole half of the spell.
		//
		// ENFORCED BY NOT SENDING, never by asking the client not to draw. stream_to treats a hidden subject
		// exactly as one out of interest range: the enemy is told entity_vanished and is never told about them
		// again until the spell ends. That is the entire security of the spell - a modified client cannot
		// render an entity it was never sent - and it is why there is no "invisible" flag on entity_appeared.
		//
		// AND IT IS WHY THE FOOTSTEP EXCEPTION IS THE CLIENT'S, NOT OURS. The user's spec keeps footstep
		// particles and sounds playing, and the client honours that by muting nothing on a status
		// (in_game_screen.cpp's update_footstep_sounds says so in full). An enemy who has been told the entity
		// vanished has nothing to play a footfall for, so making an invisible player AUDIBLE to their enemies
		// needs a positional sound event that names a tile and no entity - a NEW MESSAGE, designed and
		// reported, deliberately not landed here.
		[[nodiscard]] bool concealed_from(const client_session& observer, std::uint32_t subject_id,
		                                  const hb::shared::game::entity& subject) const;
		// The same question asked of ANY viewer, flattened to the two identities compute_relationship wants -
		// so a CREATURE can ask it too. Creature AI acquisition is the second consumer: the user's spec hides
		// an invisible player from "enemy players or entities", and a monster that still walked over and hit
		// them would make the spell useless in exactly the situation it is cast in.
		[[nodiscard]] bool concealed_from_viewer(const hb::shared::game::combatant_identity& viewer,
		                                         std::uint32_t viewer_id, std::uint32_t subject_id,
		                                         const hb::shared::game::combatant_identity& subject) const;
		// WHO IS CURRENTLY CONCEALED, maintained in exactly one place (refresh_concealment, called from
		// broadcast_status_effects - the one function whose contract is "a status set changed"). It exists so
		// the concealment test on the streaming hot path is an EMPTY-SET TEST in the case that is true of
		// essentially every entity in the world, instead of a status-vector walk plus a relationship compute
		// per observer per step.
		std::unordered_set<std::uint32_t> m_concealed_ids;
		// Recompute one entity's concealment from its live status set and, if it CHANGED, re-stream the entity
		// to every player - which is what turns "the status was applied" into "every enemy was told it
		// vanished" and, 60 seconds later, back again. A no-op when the state did not move, which is what makes
		// it safe to call on every status change of every entity.
		void refresh_concealment(std::uint32_t object_id, const std::vector<active_status>& statuses);
		// Re-run stream_to for one subject against every entered player. Used by refresh_concealment; the
		// subject is resolved by id (player session or npc), and a subject that is neither is ignored.
		void restream_subject(std::uint32_t subject_id);
		// THE one notion of visibility for anything about an ENTITY: queue a message to every entered session
		// whose STREAMED interest set (known_ids) already holds subject_id. Using geometry instead can address
		// an observer that was never told about the subject, which is a bug by construction - the receiver has
		// no entity to apply the message to. Geometry belongs only to events about a PLACE (a ground-item drop,
		// a future explosion), which have their own call sites. include_subject also sends it to the subject's
		// own session, which never appears in its own known_ids.
		void broadcast_to_observers_of(std::uint32_t subject_id, const hb::shared::net::message& packed,
		                               bool include_subject);
		// After mover stepped: reconcile every other player AND every npc against the mover and vice-versa.
		void broadcast_move(client_session& mover);
		// A player's streamed step finished and no further step followed: return the authoritative pose to rest
		// and tell every observer that knows them (entity_stopped), so the remote leaves its walk animation.
		// The player counterpart of broadcast_npc_stopped - without it a remote who stops walking mid-journey
		// keeps walking on every other screen.
		void broadcast_player_stopped(client_session& mover);
		// Per-poll sweep: send the stop for every player whose last streamed step finished sliding and was not
		// followed by another within player_stop_grace_seconds (a player walks CONTINUOUSLY, so without that
		// grace this would fire between every pair of steps). Runs on the 2ms network poll rather than the 50ms
		// sim tick for the same reason teleports do - a stop that waits a full tick is a visible extra stride.
		void settle_stopped_players(double now);
		// After an npc stepped: reconcile every player's view of it.
		void broadcast_npc_move(npc& subject);
		// After an npc went idle (path exhausted, last slide finished): tell every observer that knows it to
		// return it to its rest pose, so it leaves the looping walk animation it was streamed into.
		void broadcast_npc_stopped(npc& subject);
		// On entry: stream in everything in range to the newcomer, and the newcomer to everyone in range.
		void announce_enter(client_session& newcomer);
		// On exit: send vanished to everyone who currently knows the leaver.
		void announce_leave(const client_session& leaver);
		// Reconcile one observer's STATIC-OBJECT interest set against the objects now in its AOI: appeared
		// for objects newly in range, vanished for objects that left. Objects never move, so this is driven
		// purely by the observer's own movement (called on enter and after each accepted step).
		void stream_objects(client_session& observer);
		// Same reconcile for TELEPORT tiles (the client renders them, e.g. a debug tint). Driven purely by
		// the observer's own movement; teleport tiles never move.
		void stream_teleports(client_session& observer);
#ifdef DEF_CLAUDE_TESTING
		// DEBUG: stream the creature spawn regions on the observer's map (home anchor + spawn rectangle) so a
		// debug client can draw the spawn-tint overlay. Sent once per map on enter/warp; debug builds only.
		void stream_creature_spawns(client_session& observer);
#endif

		// --- teleportation ---
		// Whether a player may take this teleport. NO requirements yet (always true) - the single future hook
		// for per-teleport / map entry requirements.
		[[nodiscard]] bool teleport_allowed(const client_session& session, const map_teleport& teleport) const;
		// Warp a player onto a teleport: resolve the destination (-1,-1 -> dest map initial point), land it or
		// the nearest free tile within tile_recovery_radius_tiles if it is occupied (resolve_landing_tile),
		// drop the player from the old map's observers, switch map + snap, reset the interest sets, tell the
		// client to load the new map, re-stream the new AOI, and persist. No-op (logged) if the destination
		// cannot resolve OR has no free tile near it.
		// Warp a player to a teleport destination (snap + re-stream + persist). Returns false when the destination
		// cannot resolve, or resolves but is full (the warp is aborted and nothing changes); revive_player and
		// revive_player_in_place both rely on this to stay dead.
		bool perform_warp(client_session& session, const map_teleport& teleport);
		// Completes any teleport whose mover has now finished sliding fully onto the tile (now >= the session's
		// teleport_resolve_seconds): allowed -> warp; rejected -> clear the lock and log once. Players only.
		void resolve_pending_teleports(double now);

		// --- persistence ---
		// Writes a session's authoritative position (map + tile + facing) back to its character_position
		// row. Called right before a player disconnects, on a periodic world-save timer, and at shutdown.
		// No-op for sessions that have not entered.
		void save_player(const client_session& session);
		// Writes a session's seven primary stats + unspent point pool back to its characters row. Called from
		// the allocation handler (immediate durability after a spend) and folded into the periodic save so the
		// world-enter point reconciliation is banked. No-op for sessions that have not entered.
		void persist_stats(const client_session& session);
		// Saves every entered session's position (the periodic world save / shutdown flush).
		void save_all_players();
		// Locate an owned inventory item by its wire guid; returns session.inventory.end() when the character does
		// not own it. The single lookup every inventory handler (move / equip / unequip / use / drop) shares.
		[[nodiscard]] std::vector<hb::shared::net::inventory_item>::iterator
		find_inventory_item(client_session& session, std::uint64_t guid);
		// Persist a stack split for the owned item at `found`: keep `remaining` of its units. remaining <= 0
		// removes the player_items row and erases the session entry (invalidating `found`); otherwise it
		// decrements the stack and updates the row. Shared by the drop + sell handlers (each clamps its own take).
		void keep_or_remove_owned_stack(client_session& session,
		                                std::vector<hb::shared::net::inventory_item>::iterator found, int remaining,
		                                hb::shared::util::unix_seconds now);
		// Persist a dragged item's new inventory-panel position: validate the guid is one this character owns
		// (it must be in the session's loaded inventory), update its session copy + the player_items row. The
		// position is free-floating layout, so the server stores it as given (the client keeps it in-bounds).
		void handle_inventory_move(client_session& session,
		                           const hb::shared::net::inventory_move_request& request);

		// Equip an owned bag item to the slot its definition names: free that slot (and resolve two-hand vs
		// one-hand / off-hand conflicts) by sending the displaced piece back to the bag, flip the item to
		// equipped, persist every touched row, and re-send the full inventory snapshot. Validated against the
		// session's loaded inventory (the guid must be owned and the item must have a real equip slot).
		void handle_equip(client_session& session, const hb::shared::net::equip_request& request);
		// Take an equipped item off, back to the bag (location -> inventory at a default spot), persist, re-send.
		void handle_unequip(client_session& session, const hb::shared::net::unequip_request& request);
		// Use a consumable (double-clicked): validate it has an on_use effect, check the effect cooldown, run the
		// effect, consume one usage, and re-send the inventory. `now` is the monotonic loop time (the effect
		// runs through apply_health_delta, which is paced in it); the cooldown's own clock is wall-clock ms, in memory.
		void handle_use_item(client_session& session, const hb::shared::net::use_item_request& request,
		                     double now);
		// Run one item's use-effect on the user (dispatch on effect_id): heal rolls [value1, value2] and hands it
		// to apply_health_delta as a POSITIVE delta, so healing and damage share one entry point rather than
		// drifting apart. Effects that change other state add their own cases here.
		void apply_item_effect(client_session& session, const item_definition& def, double now);
		// Stream the player's private stamina + hunger pools to their own client (vitals_update). HP has its own
		// entity_hp channel; SP/hunger have no other incremental push, so running (spends SP) and eating (restores
		// hunger) call this after mutating the pools.
		void send_player_vitals(client_session& session);
		// Spend one activation of an owned item: bump the per-instance usage_count and, once it reaches max_usage,
		// destroy one unit (a stack loses one; the last unit's row + inventory entry are removed). Persists to db.
		void consume_item_usage(client_session& session, hb::shared::net::inventory_item& item,
		                        const item_definition& def, hb::shared::util::unix_seconds now);
		// Re-send the character's full owned-item snapshot (after an equip/unequip changes locations).
		void send_inventory_snapshot(client_session& session);
		// The player's VISIBLE worn set (display_id + slot for every equipped item) - what observers need to draw
		// the on-character overlay. Rides on entity_appeared (first sighting) and the broadcast below.
		[[nodiscard]] std::vector<hb::shared::net::worn_item> build_worn(const client_session& session) const;
		// Tell every observer who already sees this player that its worn equipment changed (full replace). The
		// player itself is skipped - it gets its own inventory_update. Called after an equip/unequip.
		void broadcast_equipment_change(client_session& player);
		// Push a player's current/max HP to the player AND to every observer that already sees them. Every
		// site that changes a player's HP calls this - an observer that can see a damage NUMBER but never how
		// much is left cannot read a fight at all, which is the single largest hole in the outbound stream.
		void broadcast_entity_hp(client_session& subject);
		// Stream a player's whole MUTABLE identity + pose state (faction, engagement, criminal count, combat
		// stance, dead) to the player and every observer that knows them. entity_appeared carries the same set
		// once, at first sighting, and had no update channel afterwards - so death, revive, a drawn weapon and
		// a criminal brand were all invisible to anyone already watching. Sent whole, never as a delta: it is
		// rare, it is our own channel, and a full set cannot desync.
		void broadcast_status(const client_session& subject);
		// Adopt a peace/combat pose as the server's authoritative one, streaming the change when it actually
		// flips. Two callers, and they are not redundant: handle_stance_change (the explicit request) and
		// handle_attack (the per-swing latch on attack_request.stance). The latch stays because a client that
		// swings while claiming a stance is telling the truth about the stance whether or not its explicit
		// message arrived - it is the safety net for a refused or dropped stance_change_request.
		void adopt_combat_stance(client_session& session, bool combat);
		// The client drew or sheathed its weapon (stance_change_request). Validated against the same state gates
		// a swing passes, then adopted and broadcast. The server is authoritative: a refusal is silent to the
		// wire but the client's pose stays whatever the last entity_status_changed said, because the client
		// renders what comes back rather than adopting its own request.
		void handle_stance_change(client_session& session, const hb::shared::net::stance_change_request& request,
		                          double now);
		// Tell every observer that knows this player which way it now faces (entity_facing_changed). Observers
		// ONLY - the turner is not echoed, because it applied its own turn when it asked for it. Without this
		// message a facing only ever crossed the wire as a field on entity_moved, so a turn that was not part of
		// a step never left the turner's own screen.
		void broadcast_facing(const client_session& subject);
		// The client turned in place (facing_change_request). Validated, adopted and broadcast. Refusals are
		// SILENT by design - there is no reject for this message - so the gate list is deliberately the thinnest
		// on any request: a facing gates no mechanic here and set_direction disturbs no animation, which makes
		// over-gating pure lost input. Rate-limited by facing_change_min_interval_seconds because a dragged mouse
		// on a modified client would otherwise fan a turn out to every observer every frame.
		void handle_facing_change(client_session& session, const hb::shared::net::facing_change_request& request,
		                          double now);

		// --- the criminal brand (.claude/design/combat_design.md section 1 + Resolved fork 1) ---
		// Record that `aggressor` has just damaged `victim`, opening (or refreshing) the mutual-combat window
		// that lets the victim hit back without a brand. Suppressed when the striker is ITSELF retaliating
		// inside a live mark, which is what keeps the exemption one-sided: if both sides earned a mark, the
		// player who threw the first punch would be exempt too and "first attacker is the criminal" would mean
		// nothing. `window_seconds` is combat.criminal.mutual_combat_window_seconds, and 0 records nothing. STATIC,
		// with the window handed in, so self_test_status_application_aggression drives the real record.
		static void note_pvp_aggression(client_session& victim, client_session& aggressor, double window_seconds,
		                                double now);
		// Whether `subject` currently holds a live mark naming `aggressor_id` - i.e. that player struck them
		// first and the window has not closed. Drops expired marks as it walks the list.
		[[nodiscard]] static bool is_retaliating_against(client_session& subject, std::uint32_t aggressor_id,
		                                                 double now);
		// IS THIS HARM THE VICTIM'S OWN DOING? Keyed on the causer's ID, never the session pointer, so it holds for a
		// source with no live session (a status tick, a field whose caster is gone). The one definition
		// apply_health_delta and the aggression record share.
		[[nodiscard]] static bool harm_is_self_inflicted(const health_source& source, std::uint32_t victim_id);
		// THE BLOW'S AGGRESSION RULE, whole: a harm from a source holding a live player session, that is not the
		// victim's own doing, makes that player the victim's aggressor (note_pvp_aggression). `harmed` is whether
		// anything was actually taken - a blow that pays 0 (peace stance, a no-damage zone, a resist, a ward) opens
		// nothing. Faction is not a term: attack_permission_of refuses a forbidden harm before it lands, and past
		// that gate the record is kept for any player-on-player harm.
		static void note_harm_aggression(client_session& victim, const health_source& source, bool harmed,
		                                 double window_seconds, double now);
		// A HARMFUL STATUS IS AN ATTACK (user, 2026-09-10; spells.md 4.77). One status application to a PLAYER,
		// judged by the blow's rule above and nothing of its own. The source is the status's recorded author (4.74's
		// status_source) holding `author`, that author's live session or nullptr - exactly the health_source the
		// damage row on the same resolver hands a player victim. `affliction` is outcome_harms_subject's answer for
		// the row and `applied` is apply_status's: only an affliction that changed the victim harms them. Both
		// status resolvers call this and nothing else, and only for a player victim.
		static void note_status_aggression(client_session& victim, client_session* author, const status_source& source,
		                                   bool affliction, bool applied, double window_seconds, double now);
		// Judge one player-vs-player KILL and brand the killer if it was murder. The brand is decided here and
		// nowhere else; every other site only reads criminal_count.
		void judge_player_kill(client_session& killer, client_session& victim, double now);

		// --- ground items (drop / pickup / streaming / despawn) ---
		// Load the persisted ground items (gamedata.ground_items) into the live list at boot; resolve each
		// item_id to a definition (an unknown id is dropped from the world + logged), and seed the id allocator
		// past the highest stored id. Like the creature population resume, but ground items are not regenerable.
		void load_ground_items();
		// Reconcile one observer's ground-item interest set against the items now in its AOI: appeared for items
		// newly in range, vanished for items that left. Driven by the observer's movement; also called after a
		// nearby drop/pickup/despawn to refresh observers. Streams ALL items in range (not just tile tops) so the
		// client can reveal the next item the instant a top is taken.
		void stream_ground_items(client_session& observer);
		// Drop one owned bag item onto the player's own tile: validate ownership, reject (with a notice) if the
		// tile is at the per-tile cap, else remove it from player_items, place it on the ground at the top of the
		// tile's stack, re-send the owner's inventory, and stream the new item to nearby observers.
		void handle_drop(client_session& session, const hb::shared::net::drop_item_request& request);
		// Pick up the TOP item on the player's tile: re-resolve the authoritative top, validate the owner window,
		// range, and the bag cap (notice on each failure), then move it into player_items, re-send the inventory,
		// and broadcast the item's removal. Replaces the former scaffold that logged + ignored pickups.
		void handle_pickup(client_session& session, const hb::shared::net::pickup_request& request);
		// TAKE THE TOP GROUND ITEM ON ONE TILE INTO ONE PLAYER'S BAG - the whole of what a pickup IS, with the
		// tile handed in rather than read off the taker. Answers the owner window, the bag cap, stack merging,
		// the currency exemption, durability restoration, the player.db writes, the ground-item vanish
		// broadcast and the inventory snapshot; sends the taker a notice on every refusal.
		//
		// IT EXISTS SO POSSESSION (#26) IS THE SAME CODE (spells.md 4.50 item 29). The user asked for a pickup
		// performed "as if they were standing on the tile", so the only honest implementation is the pickup
		// with the tile as a parameter. handle_pickup keeps exactly what is true of a HAND pickup and of
		// nothing else - your own tile, and the blocks_pickup gate.
		//
		// `detail` is filled with a one-line human account of what happened (taken, or why not) for the
		// caller's log or the resolver's per-victim note. Returns whether an item actually moved.
		[[nodiscard]] bool take_top_ground_item(client_session& session, const std::string& map_name, int x,
		                                        int y, bool enforce_owner_window, std::string& detail);
		// Remove every ground item whose despawn_at has passed (a per-tick sweep, independent per item): delete
		// its row and broadcast its vanish to observers who knew it.
		void despawn_ground_items();
		// Send the player a brief action-rejection reason (drop onto a full tile, pickup with a full bag, ...).
		void send_action_notice(client_session& session, hb::shared::net::notice_code code);
		// Build the appeared-message for a ground item (the one place the wire shape is filled, shared by the
		// AOI stream and a fresh drop).
		[[nodiscard]] hb::shared::net::ground_item_appeared make_ground_item_appeared(const ground_item& item) const;
		// THE ONE WAY AN ITEM REACHES THE GROUND: allocate the instance, stack it on top of whatever is already
		// on the tile, persist it to gamedata.db and stream it to every observer on that map. Shared by the
		// player drop path and by a spell that places an item on a tile (the 1999 Create Food), so the z-stack,
		// the per-tile cap, the despawn clock and the streaming cannot drift between them.
		//
		// Returns the placed ground_instance_id, or 0 when the tile is already at per_tile_max - the caller
		// decides what to say about that. It does NOT touch anyone's inventory: taking the item out of a bag
		// (and the snapshots that follow) belongs to the caller, because a conjured item was never in one.
		//
		// `owner_character_id` is the dropper's CHARACTER id (nullopt = free for all, no protect window);
		// `durability` nullopt stores NULL, meaning "enters at full" on pickup.
		std::uint32_t spawn_ground_item(const std::string& map_name, int x, int y, const item_definition& def,
		                                int quantity, std::optional<int> durability,
		                                std::optional<std::int64_t> owner_character_id);
		// Tell every observer that already knows this item that it vanished, and forget it from their sets.
		void broadcast_ground_item_vanished(std::uint32_t instance_id);

		// --- persistent ground fields (.claude/design/plans/ground_fields.md) ---
		// THE ONE WAY A FIELD REACHES THE GROUND. Called from resolve_spell_cast for an outcome_kind::
		// place_field row, BEFORE any tile is collected - the placement row contributes no applications and no
		// beats, because the cells themselves are the picture (emits_beats 0).
		//
		// Builds the cell list from the row's shape, runs the per-cell gates (out of bounds / not walkable /
		// no-damage zone / same field_group already there / the max_field_cells clamp), enrols the survivors,
		// and streams them to every observer on the map. Returns the number of cells actually placed - 0 means
		// every candidate was refused, which is NOT an error: the mana is already spent and the cast simply
		// does nothing, exactly as in 1999. The caller logs it and sends NO notice (ground_fields.md 9).
		//
		// `note` receives the record fragment for the resolution line (shape, cells laid, why the rest were
		// refused).
		std::size_t place_ground_field(client_session& caster, const spell_definition& spell,
		                               const spell_outcome_def& outcome, int aim_x, int aim_y,
		                               std::uint32_t cast_id, double now, std::string& note);
		// THE SECOND PERIODIC SWEEP, joining the 20 Hz block immediately AFTER tick_status_effects (see the
		// ordering argument at the call site in run(), which is load-bearing for the first time).
		//
		// Fires every CELL whose own next_tick_at has elapsed, then retires every cell whose lifetime has run
		// out. Deliberately NOT folded into tick_status_effects: the two sweeps run in opposite directions -
		// the status sweep walks ENTITIES THAT CARRY A STATUS, which is what makes it free while nothing is
		// afflicted, and a field walks HAZARD CELLS and asks who is on them. Folding would destroy that.
		void tick_ground_fields(double now);
		// ONE CELL'S TICK: apply the field's whole payload set at this cell, as if the cell were the aim.
		// Occupancy is BINARY here - present is present, and pays FULL magnitude - which is a deliberate
		// divergence from the beat resolver's graze (see the comment on the function for why 4.4b does not
		// apply to a hazard that samples you thirty times).
		void apply_field_cell_tick(const ground_field& field, const ground_field_cell& cell, double now);
		// --- apply_field_cell_tick's outcome-kind resolvers, one per switch case - the field-tick mirror of
		// apply_spell_beat's resolvers above, taking the caster as a nullable pointer (a field outlives its
		// cast) and the tick's own victim-note trio in place of a pending_cast. ---
		void resolve_field_damage_outcome(const ground_field& field, client_session* caster,
		                                  client_session* victim_player, npc* victim_npc,
		                                  std::uint32_t victim_id, bool direct, const std::string& label,
		                                  const spell_outcome_def& outcome, bool resisted, double now,
		                                  std::string& victim_notes, int& notes_kept, int& notes_dropped);
		void resolve_field_heal_outcome(const ground_field& field, client_session* caster,
		                                client_session* victim_player, npc* victim_npc,
		                                std::uint32_t victim_id, bool direct, const std::string& label,
		                                const spell_outcome_def& outcome, bool resisted, double now,
		                                std::string& victim_notes, int& notes_kept, int& notes_dropped);
		void resolve_field_apply_status_outcome(const ground_field& field, client_session* caster,
		                                        client_session* victim_player, npc* victim_npc,
		                                        std::uint32_t victim_id, bool direct, const std::string& label,
		                                        const spell_outcome_def& outcome, bool resisted, double now,
		                                        std::string& victim_notes, int& notes_kept, int& notes_dropped);
		void resolve_field_remove_status_outcome(const ground_field& field, client_session* victim_player,
		                                         npc* victim_npc, std::uint32_t victim_id, bool direct,
		                                         const std::string& label, const spell_outcome_def& outcome,
		                                         bool resisted, double now, std::string& victim_notes,
		                                         int& notes_kept, int& notes_dropped);
		void resolve_field_restore_pool_outcome(const ground_field& field, client_session* caster,
		                                        client_session* victim_player, npc* victim_npc,
		                                        std::uint32_t victim_id, bool direct, const std::string& label,
		                                        const spell_outcome_def& outcome, bool resisted, double now,
		                                        std::string& victim_notes, int& notes_kept, int& notes_dropped);
		void resolve_field_drain_pool_outcome(const ground_field& field, client_session* victim_player,
		                                      npc* victim_npc, std::uint32_t victim_id, bool direct,
		                                      const std::string& label, const spell_outcome_def& outcome,
		                                      bool resisted, std::string& victim_notes, int& notes_kept,
		                                      int& notes_dropped);
		// Reconcile one observer's field-cell interest set against the cells now in its AOI: appeared for
		// cells newly in range, vanished(left_area) for cells that left. The exact shape of
		// stream_ground_items, called at the same three kinds of moment - after an accepted step, on
		// announce_enter, and to reconcile every observer on a map when a field is placed.
		void stream_ground_fields(client_session& observer);
		// Build the appeared-message for one live cell (the one place the wire shape is filled, shared by the
		// AOI stream and a fresh placement). `now` is what turns the cell's clocks into age_ms / remaining_ms.
		//
		// NOT const, where make_ground_item_appeared IS: this one asks whether the caster's session is still
		// live, so that `caster_id` goes out as 0 once they are gone rather than naming an object the client
		// can no longer resolve. find_session is a non-const lookup, and a const overload of it purely to
		// serve one message builder would be new surface for no gain.
		[[nodiscard]] hb::shared::net::ground_field_appeared make_ground_field_appeared(
			const ground_field& field, const ground_field_cell& cell, double now);
		// Tell every observer that already knows this cell that it is gone, and forget it from their sets.
		// `reason` is hb::shared::game::field_vanish_reason - it decides whether the client plays the outro.
		void broadcast_ground_field_vanished(std::uint32_t cell_id, hb::shared::game::field_vanish_reason reason);
		// The field a cell belongs to, or nullptr. Looked up fresh at every tick rather than held, for the
		// reason advance_pending_casts looks its caster up fresh: the vectors are reallocated by placements.
		[[nodiscard]] const ground_field* find_ground_field(std::uint32_t field_id) const;

	public:
		// THE FIELD'S SHAPE, AS TILE OFFSETS FROM THE AIM. Pure - a shape, two counts and a facing - and
		// STATIC precisely so self_test_ground_field_rules can drive it without a world, because the wall's
		// perpendicularity and the max_field_cells truncation are both invisible from inside the game.
		//
		// `facing` is read by the WALL shape only, and it is the direction from the CASTER TO THE AIM
		// (hb::shared::game::direction_to), never the caster's stored facing and never cGetNextMoveDir. That
		// was settled by .claude/design/effects/staged.md:117-120 and it binds this side too: the client draws its
		// staged wall in facing space from the same direction, so THE DRAWN PATTERN AND THE DAMAGED PATTERN
		// ARE THE SAME LIST. Two ways of deciding a wall's axis is one way for them to disagree.
		//
		// Emits at most max_field_cells offsets; `truncated` says whether it stopped early, so the caller can
		// put that in the record instead of laying a quietly smaller field.
		static void collect_field_cell_offsets(int shape, int width, int height,
		                                       hb::shared::game::direction facing,
		                                       std::vector<hb::shared::game::tile_coord>& offsets,
		                                       bool& truncated);

		// DOES CASTING THIS SPELL LEAVE A HAZARD ON THE GROUND? Asked of the OUTCOME KIND, never of a list of
		// spell names, so a field spell authored next month inherits the safe-mode gate (release gate 7b)
		// rather than having to be remembered. Pure and static so self_test_ground_field_rules can drive it.
		[[nodiscard]] static bool spell_places_a_field(const spell_definition& spell);

		// THE NO-DAMAGE-ZONE GATE, whole, as a pure predicate (spells.md 4.57). True = refuse this cast here.
		//
		// THREE INPUTS AND THE ORDER IS THE RULE: only an OFFENSIVE spell is asked about at all, the ZONE has
		// to be forbidding damage, and the spell's own AUTHORED EXEMPTION overrides both. The exemption is the
		// half that did not exist in code until now - `spells.castable_in_no_damage_zone` was migrated in
		// world.db 0081, seeded on eleven rows and read by nothing at all, so Cancellation was refused in a
		// safe zone exactly as if the column had never been added.
		//
		// THE GATE ASKS WHETHER THE SPELL IS ALLOWED HERE, NOT WHETHER IT DEALS DAMAGE. Those are different
		// questions, the user chose the first, and this signature is what keeps them apart: `category` says
		// what the spell is FOR (offensive spells are the ones a zone has any opinion about) and the flag says
		// what the author decided. The consequence is named in 4.57 and is deliberate - Hold Person, Paralyze
		// and Inhibition Casting are offensive AND harmless, so a row flagged 1 makes them castable in town.
		//
		// Pure and static so self_test_no_damage_zone_gate can drive the whole truth table; the CALLER still
		// computes `zone_forbids` from the map and the two tiles, because that is a world question.
		[[nodiscard]] static bool zone_refuses_spell(int category, bool zone_forbids,
		                                             bool castable_in_no_damage_zone);

		// WHO A FIELD TICK MAY STRIKE (user rule, 2026-09-07). Pure and STATIC for the same reason
		// collect_field_cell_offsets is: the rule it encodes - that a placed field burns its own caster, safe
		// attack mode or not - is invisible from outside without standing in a fire for a second, so
		// self_test_ground_field_rules drives it directly.
		//
		// `victim_is_caster` is decided by the CHARACTER id, not the object id (ground_field's comment says
		// why). `permission` is the shared attack_permission_of verdict and is READ ONLY for a victim who is
		// not the caster - a player is neither their own ally nor their own enemy, so there is no permission
		// question to ask about themselves, and asking one would answer `needs_force` and hand the caster back
		// the exemption this rule exists to remove. Callers pass attack_permission::allowed for the caster.
		[[nodiscard]] static bool field_tick_may_strike(bool offensive, bool safe_attack,
		                                                bool can_target_friendly, bool victim_is_caster,
		                                                hb::shared::game::attack_permission permission);

	private:
		// Count the bag-located item ROWS a session owns (drives the pickup panel-slot fan-out; equipped/storage
		// excluded). NOT the cap metric - a stack is one row here regardless of quantity.
		[[nodiscard]] int bag_item_count(const client_session& session) const;
		// The bag's cap LOAD: the total carried item quantity (stacks count in full), currency (gold) excluded.
		// This is what the pickup cap (inventory_item_max) is measured against.
		[[nodiscard]] int bag_item_load(const client_session& session) const;

		// WHERE A NEWLY MINTED STACK LANDS IN THE BAG PANEL: near the middle of the chest art, fanned out in a
		// small grid so successive acquisitions do not perfectly overlap, and on top of whatever is already
		// there. Panel pixel bounds are a CLIENT concept - it clamps this in-bounds - so this only has to be a
		// sensible starting point, not a valid slot.
		//
		// ONE FUNCTION because there are two ways an item is minted into a bag and they must agree: a ground
		// pickup (take_top_ground_item) and every grant (grant_item - a shop purchase, a buy-back, a conjured
		// item, gold). The two carried byte-identical copies of this arithmetic, which is one edit away from a
		// purchase and a pickup fanning out differently for no reason anybody chose.
		struct bag_slot
		{
			int x = 0;
			int y = 0;
			int z = 1; // 1 rather than 0: an empty bag's first item still sits above the panel background
		};
		[[nodiscard]] bag_slot next_bag_slot(const client_session& session) const;

		// --- creature population (npc simulation) ---
		// Builds the live creature population: resume the persisted instances (gamedata.spawned_creatures),
		// then top each active world.db spawn up to its limit, rolling fresh instances. Phase 1 creatures
		// stand where they spawn (movement is a later slice). Called once at boot.
		void spawn_npcs();
		// The creature id for the NEXT instance of a spawn: the spawn's creature_id for a simple spawner, or a
		// weight-proportional roll from its members (creature_spawn_members) for a multi spawner.
		[[nodiscard]] int pick_spawn_creature(const creature_spawn_def& spawn);
		// Sets the TEMPLATE-derived fields on a fresh npc (the part identical to a fresh roll AND a persisted
		// resume), INCLUDING mirroring the team + keeper flag onto the shared entity. The caller fills the
		// path-specific state afterwards (rolled vs persisted stats, the home tile, the entity id/tile/facing).
		// One place so the two spawn paths can never drift - a missed entity-faction mirror in resume was a bug.
		void init_npc_from_template(npc& instance, const creature_template& tmpl, const creature_spawn_def& spawn);
		// Rolls one creature instance from a spawn + template at (x, y): rolled-once stats via the shared rng,
		// a fresh guid, standing and facing south. Does NOT persist or enlist it.
		[[nodiscard]] npc roll_creature(const creature_spawn_def& spawn, const creature_template& tmpl, int x,
		                                int y);
		// A passable, unoccupied tile inside a spawn's rectangle (a few random attempts, then the anchor as a
		// fallback). nullopt only if even the anchor is unusable.
		[[nodiscard]] std::optional<hb::shared::game::tile_coord> pick_spawn_tile(
			const creature_spawn_def& spawn, const hb::shared::game::map_data& map);
		// Inserts a freshly rolled instance into gamedata.spawned_creatures (persistence on spawn).
		void persist_new_creature(const npc& instance);
		// Rolls + persists + enlists one fresh instance for a spawn at a picked tile (the shared body of the
		// boot top-up and respawn). Returns a pointer to the new live npc, or nullptr if none could be placed.
		[[nodiscard]] npc* spawn_one(const creature_spawn_def& spawn, const hb::shared::game::map_data& map);
		// Periodically refills each spawn toward its limit after kills: once a spawn is under its cap, a per-
		// spawn timer counts down its (jittered) respawn delay, then one fresh instance is rolled and streamed
		// to nearby observers. Keeps the world populated (the dummy comes back; monsters repopulate).
		void respawn_creatures(double now);
		// Writes every live creature's current position + hp back to gamedata (periodic save / shutdown).
		void save_all_creatures();
		// Base HP regeneration: each entered player heals dice(1, VIT) every regen_hp_interval_ms (the slow,
		// potion-leaning original cadence). A dead player (mid-respawn) is skipped; a healed player gets an
		// entity_hp push so their bar climbs. MP/SP regen waits until something consumes them.
		void regen_players(double now);
		// Tick one passive-regen pool for a session: on a randomized interval (shortened by the pool's INTERVAL
		// weight map), restore a rolled amount (scaled up by its AMOUNT weight map). Advances last/next timers;
		// returns true when the pool actually gained this call (so the caller streams the change). Which stats
		// drive which axis is entirely config (regen_config), so this takes the whole stat block rather than a
		// hand-picked pair - a pool may be driven by one stat or by four.
		[[nodiscard]] bool regen_pool(double now, int& current, int max, const regen_config& cfg, double& last,
		                              double& next, const stat_block& stats);
		// Normalizes a stat onto 0..1 from the base floor (character_stat_base) to the per-stat cap - the shared
		// ramp behind STR melee damage scaling and pool regen. At/below the floor -> 0, at/above the cap -> 1.
		[[nodiscard]] double stat_ramp(int stat) const;
		// The ramp itself, with its two ends named rather than assumed - so LEVEL can use it too (1 -> max_level)
		// instead of being run through the stat floor and cap, which would put a level 1 character below the
		// bottom of the ramp and a level 160 one only four fifths of the way up it. Pure, so the regen weighting
		// built on it is drivable from a self-test.
		[[nodiscard]] static double ramp_fraction(int value, int floor_value, int cap_value);
		// THE 0..1 FRACTION OF A CAP one regen weight map yields for one character: the sum over its {stat: share}
		// terms of share * that stat's ramp. Because the shares sum to 1.0 and every ramp is 0..1, the result is
		// 0..1 - a character at the floor in every named stat gets none of the cap, one at the cap in all of them
		// gets all of it, and everyone else lands in between IN PROPORTION TO THE SHARES, which is what makes
		// "MAG is 65% of MP regen" literally true rather than approximately so. Clamped to 0..1 regardless, so
		// mis-authored shares that do not sum to 1.0 (parse warns) can still never break the cap. Pure and static
		// - the caps and the caller's randomness stay outside - so self_test_regen_stat_weighting can drive it.
		[[nodiscard]] static double regen_weight_fraction(const regen_weights& weights, const stat_block& stats,
		                                                  int stat_cap_per, int max_level);
		// THE WORLD'S ANIMATION CLOCK. Walks every entered session's player and every npc's creature and hands
		// each one step_seconds of entity::advance() - the same call the client makes every frame. Without it a
		// server-side entity's action clock never moves at all, so a ONE-SHOT action (dying is the only one the
		// server starts today) never reports action_finished() and every gate built on it stays shut forever:
		// player::can_start refuses EVERY action change after a death, which silently turned a resurrected
		// player's start_rest / start_move(run) into no-ops and left is_running() reading the dying action - so
		// entity_moved carried running = 0 on every step and observers walk-gaited a sprite moving at run pace
		// (fixed 2026-09-09; entity.h's "both walk the same milliseconds" was a contract only the client kept).
		//
		// IT IS THE WHOLE SWEEP, NOT A ONE-SHOT-ONLY SLICE, and the cost is why: measured at 1.5 us/tick for 500
		// entities and 77 us/tick for 10,000 in Release (2.2x that in Debug), i.e. 0.003% and 0.15% of the 50 ms
		// tick. A narrower sweep would have to duplicate advance()'s own early-out as a predicate that can drift
		// from it, and would save nothing measurable. It also repairs a latent trap: with no advance() the render
		// slide clock never moved either, so a server-side entity that had ever stepped reported is_sliding()
		// true and move_progress() 0.0 for the rest of its life.
		void advance_entities(double step_seconds);
		void tick_npcs(double now);
		// Re-evaluate one npc's behaviour state and (re)plan its path. now is the loop time in seconds.
		void decide_npc(npc& subject, const hb::shared::game::map_data& map, double now);
		// Pick a random reachable tile within wander_radius of the spawn anchor and path the wanderer there.
		// Driven from tick_npcs at the creature's own delay (not the decision cadence), so roaming is paced
		// by the creature, with a stay-put chance rolled before each new path.
		void plan_wander_path(npc& subject, const hb::shared::game::map_data& map);
		// Nearest entered player on subject's map within `radius` tiles, or nullptr.
		[[nodiscard]] client_session* nearest_player(const npc& subject, int radius);
		// Nearest live OTHER creature on subject's map within `radius` tiles that subject is HOSTILE to
		// (relationship enemy), or nullptr. Drives creature-vs-creature aggro (a guard hunting monsters).
		[[nodiscard]] npc* nearest_hostile_npc(const npc& subject, int radius);
		// The entered session with this object id, or nullptr.
		[[nodiscard]] client_session* find_session(std::uint32_t object_id);
		// The entered session playing this CHARACTER, or nullptr (the character is offline). The bridge from a
		// persisted character id to a runtime object id - a ground item's owner goes through it on every send.
		[[nodiscard]] const client_session* find_session_by_character(std::int64_t character_id) const;
		// The live creature with this object id (== its guid), or nullptr.
		[[nodiscard]] npc* find_npc(std::uint32_t object_id);

		// --- combat (melee core) ---
		// Resolve a player's melee attack against a creature OR another player: validate the target (live,
		// vulnerable, on this map, within reach), the attacker's cooldown and the PvP permission gates, roll
		// hand damage minus the target's defense (min 1), wear the weapon and the victim's armour, then hand
		// the blow to apply_health_delta - which applies it, broadcasts the swing to every observer that can
		// see either party, and kills the target when it drops to 0. now is the loop time in seconds.
		void handle_attack(client_session& session, const hb::shared::net::attack_request& request, double now);
		// Applies percentage defense mitigation to a raw damage figure: mitigation = min(defense_cap,
		// defense/(defense + defense_k)), so defense scales a FRACTION off the hit (never a flat wall) and is
		// capped (combat.defense.cap). Universal - every combat damage site (player->creature, creature->creature,
		// and creature->player once armor lands) routes through this. Result is floored at 1.
		[[nodiscard]] int mitigated_damage(int raw, int defense) const;
		// The player's total defense: the sum of the defense of every EQUIPPED armor piece (item_service enforces
		// that only armor carries defense, so non-armor equips contribute 0). Fed into mitigated_damage when a
		// creature strikes the player. Recomputed per hit (the equipped set is small).
		[[nodiscard]] int player_defense(const client_session& session) const;
		// The source of a blow struck by a player / by a creature. Named makers rather than raw aggregate
		// init so no call site can fill the session pointer and leave the id disagreeing with it.
		[[nodiscard]] static health_source struck_by(client_session& attacker);
		[[nodiscard]] static health_source struck_by(const npc& attacker);
		// THE one path a player's health changes by (.claude/design/plans/spells.md sect. 5, phase 0). Every
		// consequence of gaining or losing health lives here and nowhere else: the clamp to the pool, the
		// conversation a blow breaks off, the PvP aggression record, the stagger, the announcement, the
		// entity_hp push, and the death - including the criminal judgement a player kill earns. A second
		// subtract-and-check anywhere would be a second death path, and the day one of them learns a new rule
		// the other will not.
		//
		// `delta` is SIGNED: negative damages, positive heals, and zero is a real case - a peace-stance swing
		// and a swing in a no-damage zone land no blow yet still announce the motion and still refresh the bar.
		// `source` is the kill credit (see health_source); `swing` is the motion to announce, or nullptr for a
		// change with no motion (a potion today, a poison tick later). The swing's damage and killed fields are
		// stamped HERE from the delta actually applied, so no caller can announce a number it did not deal.
		// Returns whether this change killed the victim.
		//
		// A NEGATIVE delta also ends the victim's armed cast (spells.md 4.35a2) and closes any NPC conversation
		// they were holding. Both live here rather than at each damage site precisely because this is the one
		// funnel every blow already passes through; a heal or a zero blow does neither.
		bool apply_health_delta(client_session& victim, int delta, const health_source& source,
		                        const hb::shared::net::attack_event* swing, double now);
		// The same one path for a CREATURE victim. A separate overload rather than one function over a common
		// base: the two share the arithmetic, the announcement and the ordering, but a creature has no armour,
		// no conversation, no criminal record and no hp channel of its own, and its death pays experience where
		// a player's death is judged for murder. Every one of those differences follows from the victim's KIND,
		// never from which call site is asking - which is why this is two overloads and not one function with a
		// flag per caller.
		bool apply_health_delta(npc& victim, int delta, const health_source& source,
		                        const hb::shared::net::attack_event* swing, double now);
		// THE ONE ENTRY POINT for a change to MP or SP, the way apply_health_delta is the one entry point for
		// HP: clamp into [0, max], stream the owner's bars, and hand back what was ACTUALLY applied so a caller
		// can report the real number rather than the one it rolled. Signed, so a future drain_pool is the same
		// call with a negative delta and never a second copy of the arithmetic.
		//
		// hb::shared::game::stat_pool::hp is deliberately REFUSED here (it returns 0 and logs): HP is not a
		// pool-arithmetic problem - it kills, brands a murder, cancels an armed cast and announces to every
		// observer - so it keeps its own funnel. A restore_pool naming hp routes to apply_health_delta instead.
		int apply_pool_delta(client_session& subject, hb::shared::game::stat_pool pool, int delta);
		// The creature overload. A creature HAS mp (npc.h) and has NO sp at all, so an sp change on one applies
		// nothing and says so rather than inventing a pool the entity does not have.
		int apply_pool_delta(npc& subject, hb::shared::game::stat_pool pool, int delta);
		// THE OPENING OF EVERY CREATURE SWING, shared by both strikes below: charge the next-strike cadence (the
		// creature's ATime with its variance and floor, stretched by any slowing status) and turn the attacker to
		// face its victim. Identical whether the victim is a player or another creature - it reads nothing but the
		// victim's tile - so it takes the shared entity rather than either wrapper, which is what stops the two
		// call sites drifting into two different attack rates.
		void begin_creature_swing(npc& subject, const hb::shared::game::entity& victim, double now);
		// A creature strikes its acquired target (the adjacent player): set the next-strike cadence, face the
		// victim, roll its damage, wear a worn piece, and hand the blow to apply_health_delta (which applies it,
		// announces it, pushes the bar and kills at 0 hp).
		void creature_attack(npc& subject, client_session& target, double now);
		// A creature strikes another creature (a guard hitting a monster): cadence, facing, damage minus the
		// victim's defense, then the same apply_health_delta path (which applies it, announces it, lets the
		// victim retaliate and kills it at 0 hp).
		void creature_attack_creature(npc& subject, npc& victim, double now);
		// Broadcast an attack_event to every entered client that already knows the ATTACKER or the TARGET (plus
		// those two themselves - neither appears in its own known_ids). A union of two streamed sets, NOT a
		// geometric test: the old geometry could address an observer within range of the target tile but not of
		// the attacker, handing it an event naming an entity it had never been told about.
		void broadcast_attack(const hb::shared::net::attack_event& event);
		// Mark a creature dead at `now`: clear its AI/path and stamp dead_since so the dying linger can elapse
		// before reap_dead_creatures retires it. The dying animation itself is driven on clients by the killed
		// flag of the attack_event that dropped it. Sheds every status its catalog row does not flag to persist through
		// death (shed_statuses_at_death) and announces the set when that changed it.
		void kill_creature(npc& subject, double now);
		// The experience a kill of THIS instance is worth: map the instance's rolled difficulty (effective hp,
		// scaled by its template's average dps) into the template's authored [experience_min, experience_max]
		// band, then apply gained_factor. A tougher-rolled instance pays more within the band. Always >= 1.
		[[nodiscard]] std::uint64_t creature_experience_award(const npc& subject,
		                                                      const creature_template& tmpl) const;
		// Re-derive the three max pools from the session's current stats (their formulas carry a level + stat
		// term). Callers that change stats or level recompute here, then reconcile current pools themselves.
		void recompute_max_pools(client_session& session);
		// Award experience to a player: add it into the current level, then advance through every level the new
		// total crosses (each crossing subtracts that level's requirement, so the remainder rolls into the next).
		// A level gained recomputes the max pools (their formula has a level term) and full-heals. Always pushes
		// the result to the client (entity_experience) so the bar - and any level-up's new vitals - stay in sync.
		void grant_experience(client_session& session, std::uint64_t amount);
		// Apply a batch of staged stat-point spends from a client's allocate dialog. Validates the whole batch
		// against the unspent pool + per-stat cap (rejecting negatives - refund/respec is future wire), applies
		// it atomically (all-or-nothing), recomputes the max pools (current is preserved), persists, and answers
		// with stats_updated. A rejected batch changes nothing and simply re-sends the unchanged authoritative
		// state, so the client's staged UI reverts to the truth.
		void handle_allocate_stats(client_session& session, const hb::shared::net::allocate_stats_request& request);
		// Queue a stats_updated to the client carrying the current authoritative stats, unspent pool, and vital
		// pools. A pure serializer of present state - the caller recomputes vitals first when they changed.
		void send_stats_updated(client_session& session);
		// Kill a player: mark the session dead (immovable, cannot act), zero its hp, and switch its authoritative
		// pose to the dying animation. NO warp - the body stays in place until the player triggers a revive (or a
		// disconnect/next-login auto-revives). The killing blow's attack_event (killed = 1) drives the dying
		// animation on observers; the caller has already pushed the player's hp bar to 0. Cancels any cast and sheds
		// every status not flagged to persist through death (shed_statuses_at_death), announcing the set when that
		// changed it - the set a revive stands up with.
		void kill_player(client_session& session, double now);
		// The home-town destination a revive sends a player to: the faction-home map's initial spawn point
		// (Aresden -> 'aresden', Elvine -> 'elvine', traveler/other -> the starting map), falling back to the
		// starting map when the home map is not loaded. Used by revive_player and by the dead-state save.
		[[nodiscard]] map_teleport revive_destination(const client_session& session) const;
		// Revive a dead player: clear the dead flag, restore full hp, and warp to revive_destination (the faction-
		// home town spawn), snapping + re-streaming there and refreshing the hp bar. Reuses the warp path.
		void revive_player(client_session& session, double now);
		// The dead player chose to revive (revive_request): revive_player, ignored unless actually dead.
		void handle_revive(client_session& session, const hb::shared::net::revive_request& request, double now);
		// Recall a player to a random spawn point of their faction-home town - the Recall spell's teleport
		// outcome (spells.md 4.50 item 6), its only caller since the debug Escape binding this started as was
		// retired 2026-09-15 (message_id's 0x00B5 note). Reuses the warp path; hp/death are untouched, and this
		// does not itself gate on death - the caller decides who it targets.
		void recall_player(client_session& session);
#ifdef DEF_CLAUDE_TESTING
		// DEBUG (debug_kill_request): kill the requesting player on demand, because otherwise nothing gated on
		// player death can be reached at all - the dead chat gate, the revive flow, corpse rendering for
		// observers and the death UI all need a corpse, and the only way to make one is a creature's lethal blow
		// several maps from the town spawn. This is NOT a second death routine: it hands the whole remaining hp
		// pool to apply_health_delta as one blow with no attacker, so it takes the exact route a creature's
		// lethal blow takes and the resulting state is indistinguishable from a real death. Entered sessions
		// only (dispatch_entered_message), and a corpse asking to die again is ignored. Debug builds only.
		void handle_debug_kill(client_session& session, const hb::shared::net::debug_kill_request& request,
		                       double now);
#endif
		// Retire creatures whose dying linger has elapsed: tell every observer that knows them they vanished and
		// erase them from the live population. (Respawn on the spawn timer is a later slice.)
		void reap_dead_creatures(double now);

		// --- spells (.claude/design/plans/spells.md; the wire contract is 4.32) ---
		// The four gates a status can impose, collapsed from every status an entity currently carries. A
		// STRUCT rather than four queries because every call site wants more than one of them and walking the
		// vector once per question is how a per-tick sweep gets expensive. speed_scale is an ACTION-TIME
		// multiplier - 1.5 means "acts 50% slower" - and it is DERIVED, not stored: gates_of() multiplies the
		// status_effects.speed_modifier_factor of every live status together (see fold_speed_factor) and
		// inverts the product. The struct keeps action time because every consumer multiplies a cadence by it;
		// the column keeps SPEED because that is what a designer authors.
		struct status_gates
		{
			bool blocks_move = false;
			bool blocks_attack = false;
			bool blocks_cast = false;
			bool blocks_pickup = false;
			// EVERY MEMBER OF THIS STRUCT IS NOW A PERMISSION AGAIN, and that is a fact worth stating rather
			// than leaving to be noticed. world.db 0101 added `cast_success_modifier_pct` here, a signed
			// percentage-point shift on the cast-success roll and the only NON-permission this struct ever
			// held; 0106 removed its last author and, with it, every C++ consumer. See fold_action_gates for
			// what a future quantity has to do differently.
			// Is this entity HIDDEN FROM ENEMIES (Invisibility #32, spells.md 4.50 item 20)? Read by the entity
			// streamer, which then never tells an enemy observer the subject exists. An OR like the four
			// permissions above: one concealing status is enough, and no second status can hand visibility
			// back.
			bool concealed = false;
			// Are this entity's movement controls REVERSED (Illusion Movement #77 / #95)? Composed here so the
			// answer has one definition, and DELIBERATELY UNREAD by the server - see
			// status_effect_definition::inverts_movement for why the server cannot enforce an input transform.
			bool inverts_movement = false;
			double speed_scale = 1.0;
		};
		[[nodiscard]] status_gates gates_of(const std::vector<active_status>& statuses) const;

		// HOW THE FOUR ACTION GATES COMPOSE: OR, so ANY live status carrying one imposes it and nothing can
		// unset another status's gate. Deliberately NOT the same shape as the speed factor beside it - a gate
		// is a permission and a factor is a quantity, so one is a disjunction and the other a product, and
		// keeping them in two functions is what stops a future reader "unifying" them. `speed_scale` is left
		// untouched here: fold_speed_factor owns it, and it is inverted exactly once by speed_scale_of.
		//
		// EVERY FIELD IT FOLDS IS NOW A PERMISSION - see the definition for why that is a hazard rather than a
		// simplification, and for what a future QUANTITY in this struct must do instead of an OR.
		//
		// PURE and static so self_test_status_gate_composition() can drive it with synthetic definitions and
		// no world - which is the only way to reach a two-status case at all, since Hold Person, Paralyze and
		// Inhibition Casting are all exclusive of nothing and no seeded pair overlaps in play.
		[[nodiscard]] static status_gates fold_action_gates(status_gates running,
		                                                     const status_effect_definition& status);

		// --- DOES THIS OUTCOME HURT THE THING IT LANDS ON? (bug: Cancellation could not target its caster) ---
		//
		// PURE, so it can be driven with every kind and no world. `status_is_affliction` is read ONLY for
		// apply_status and is ignored for every other kind - it is the caller's `!status_effects.positive` for
		// the row the outcome names, which is the one place the answer cannot be derived from the kind alone: a
		// poison and a shield are the same outcome_kind.
		//
		// WHY IT EXISTS. Safe attack mode's SELF-SKIP used to test the SPELL'S CATEGORY - "offensive and safe
		// mode on, so skip the caster" - and that is the wrong question. Cancellation is category 1 (offensive)
		// because stripping an ENEMY's wards is genuinely hostile and must go through attack_permission_of; but
		// its outcomes are nine remove_status rows, and a remove_status on yourself is the spell working, not
		// harm. With safe attack mode defaulting ON, every self-cast Cancellation was skipped silently, for
		// every player, forever. The user reported it as "Cancellation still does not allow me to remove my own
		// statuses".
		//
		// THE RULE IS NOW: safe attack mode protects you from HARM, not from your own spell's category. Damage
		// and drain_pool are harm; a hostile status applied to yourself is harm; everything else is not.
		//
		// CATEGORY IS NO LONGER A TERM AT ALL, which is deliberate and slightly wider than the reported bug. A
		// support-category spell carrying a damage outcome should still not be allowed to blow up its own
		// caster with safe mode on, and under the old test it would have. Nothing seeded today is that shape,
		// so this changes no live behaviour beyond the fix - it removes the possibility of the same class of
		// bug arriving from the other direction.
		[[nodiscard]] static bool outcome_harms_subject(int kind, bool status_is_affliction);

		// THE SPEED COMPOSITION RULE, whole: an entity's speed factor is the PRODUCT of every live status's
		// speed_modifier_factor, floored at speed_modifier_factor_composed_minimum. Fold one status into the
		// running factor - `running` starts at speed_modifier_factor_normal and each call multiplies one more
		// status in. Nothing selects and nothing is clamped here: two 50% reductions give 0.25, and an increase
		// and a reduction cancel.
		[[nodiscard]] static double fold_speed_factor(double running, double authored);
		// The composed factor floored and turned into the ACTION-TIME scale the cadences multiply by (its
		// reciprocal). Separate from the fold because the floor and the inversion each happen exactly ONCE
		// however many statuses folded in. Both are PURE, which is what lets self_test_speed_composition()
		// drive the whole rule with no world, no map and no session.
		[[nodiscard]] static double speed_scale_of(double composed_factor);

		// Load a character's spell book from player.db character_spells at world entry, dropping (from the
		// DATABASE, not just the session) any row naming a spell the catalog no longer holds. The sweep
		// deletes ONLY for non-existence: a spell whose required_int is no longer met stays learned and is
		// merely uncastable, because losing the INT disables a spell and never unlearns it (spells.md 4.14).
		void load_character_spells(client_session& session);
		// Whether the character has LEARNED this spell. Castability is derived on top of this at cast time and
		// is never stored - a stored flag is wrong the instant a stat moves through equipment.
		[[nodiscard]] bool knows_spell(const client_session& session, const std::string& spell_name) const;
		// Grant a spell to a character: persist the character_spells row, add it to the session's book, and
		// push spell_learned. ACQUISITION ONLY - this path never revokes (spells.md 4.17). Returns false when
		// the character already knows it, cannot cover gold_cost, or a row could not be written.
		//
		// gold_cost > 0 CHARGES FOR IT ATOMICALLY (magic-shop.md sect. 8): the gold rows and the spell row are
		// written in ONE player.db transaction, and the session is touched only after it commits - so a failed
		// insert keeps neither the gold nor the spell, in the database or in memory. A charged grant sends
		// inventory_update BEFORE spell_learned. A free grant (a quest reward, a scroll) passes 0.
		bool grant_spell(client_session& session, const spell_definition& spell, std::int64_t gold_cost);

		// STEP 1 - the ARM: run the gates that need no aim (alive / entered / not flinching / not status-gated;
		// the spell exists AND is known; cooldown; INT + level; mana) and, on success, arm the cast and
		// broadcast spell_cast_begin. Mana is NOT spent here - it is spent at resolution, so a refused release,
		// a cancel and a fizzle all cost nothing (the 1999 behaviour, and the kinder one).
		//
		// AN ARM WHILE ARMED REPLACES the existing one (spells.md 4.35d), cancelling it first - unconditionally,
		// before any gate, so the server can only ever end up holding the new cast or nothing. It used to be
		// dropped silently, which the player experienced as the spell book going dead.
		void handle_spell_arm(client_session& session, const hb::shared::net::spell_arm_request& request,
		                      double now);
		// STEP 2 - the RELEASE: the aim finally arrived. Run the four aim-dependent gates (range + a passable
		// in-bounds tile; the no-damage zone; permission; the cast-success roll) against the ARMED spell, and
		// on success schedule the resolution for the moment the wind-up completes - which may be now, if it
		// already has. A spell_id that does not match what is armed is dropped silently and logged.
		void handle_spell_release(client_session& session,
		                          const hb::shared::net::spell_release_request& request, double now);
		// Per-poll sweep: resolve every RELEASED cast whose wind-up has elapsed. An ARMED but unreleased cast
		// is skipped and left alone - it has no expiry (spells.md 4.35a). On the network poll rather than the
		// 50 ms sim tick for the same reason teleports and stops are - a resolve that waits a full tick is a
		// visible hitch between the charge animation ending and the spell landing.
		void resolve_pending_casts(double now);
		// THE ONE WAY A CAST ENDS WITHOUT FIRING, and every route goes through it: the player moved, sent
		// spell_cancel_request, or armed another spell; the caster died or warped. Clears the cast state and
		// broadcasts spell_cast_cancelled to exactly the audience that got the matching spell_cast_begin, the
		// caster included, so no observer is left with a rune circle burning on a cast that no longer exists.
		//
		// `reason` is optional BECAUSE THAT IS WHAT SEPARATES THE ROUTES (spells.md 4.35f): a cancel the player
		// caused sends no action_notice at all - they just did it and their client knows which one it was -
		// while a cancel the world caused (death, warp) still sends cast_interrupted, since the cast otherwise
		// vanishes for no visible reason. Pass std::nullopt for the player routes.
		//
		// A no-op for a session with nothing armed, so every caller can call it unconditionally - which the
		// move and arm paths deliberately do.
		void cancel_cast(client_session& session, std::optional<hb::shared::net::notice_code> reason);
		// The player let go of the aim (spell_cancel_request): cancels whatever THIS caster has armed, as a player
		// route (no notice). Nothing armed is a no-op, not an error - a right-click racing the resolution is innocent.
		void handle_spell_cancel(client_session& session, const hb::shared::net::spell_cancel_request& request);
		// The resolution itself: walk the spell's outcome set in ordinal order, build each outcome's tile set,
		// and turn the whole footprint into a SCHEDULE of per-tile applications timed by the same beat offsets
		// the wire carries. Broadcasts ONE spell_cast_resolved with the beat schedule. Mana and the cooldown are
		// spent HERE, once, at the start - never per beat: the cast is one act, and the beats are how it arrives.
		//
		// Nothing is APPLIED here (spells.md 4.4a). The footprint is judged tile by tile as each beat lands, so
		// a creature that walks into the storm's tail is struck and one that walks out is not. The exception is
		// a spell with retarget_each_tick = 0, whose applications are all scheduled at offset 0 and drained
		// before this returns - byte-for-byte the behaviour that shipped before per-beat resolution existed.
		void resolve_spell_cast(client_session& session, const spell_definition& spell, double now);
		// Per-poll sweep of the beat schedules: fire every application whose offset has elapsed, then retire a
		// cast whose last beat has landed (or whose caster went away) with its one resolution record.
		void advance_pending_casts(double now);
		// ONE application: whoever is on this tile NOW, under the gates and the per-target caps that live on the
		// pending cast. `caster` is looked up fresh by the caller for exactly this call - never stored.
		void apply_spell_beat(pending_cast& pending, const scheduled_application& application,
		                      client_session& caster, double now);
		// Append one line to the cast's resolution record, capped at spell_debug_max_victim_notes - the
		// shared body behind apply_spell_beat's local note_victim lambda and every outcome resolver below it.
		void note_victim(pending_cast& pending, const std::string& note);
		// The shared body behind both note_victim overloads - the cast path's is pending_cast's own three
		// fields, the field-tick path's (below) are apply_field_cell_tick's locals of the same shape.
		void note_victim(std::string& victim_notes, int& notes_kept, int& notes_dropped, const std::string& note);
		// --- apply_spell_beat's outcome-kind resolvers, one per switch case - each takes exactly the state its
		// own kind reads, in the same names apply_spell_beat holds them under. ---
		void resolve_damage_outcome(pending_cast& pending, const scheduled_application& application,
		                            client_session& caster, const spell_definition& spell,
		                            const spell_outcome_def& outcome, client_session* victim_player,
		                            npc* victim_npc, std::uint32_t victim_id, std::uint32_t caster_id,
		                            const std::string& label, bool resisted, double occupancy_share, double now);
		void resolve_heal_outcome(pending_cast& pending, const scheduled_application& application,
		                         client_session& caster, const spell_definition& spell,
		                         const spell_outcome_def& outcome, client_session* victim_player,
		                         npc* victim_npc, std::uint32_t victim_id, std::uint32_t caster_id,
		                         const std::string& label, bool resisted, double occupancy_share, double now);
		void resolve_apply_status_outcome(pending_cast& pending, const scheduled_application& application,
		                                  client_session& caster, const spell_definition& spell,
		                                  const spell_outcome_def& outcome, client_session* victim_player,
		                                  npc* victim_npc, std::uint32_t victim_id, std::uint32_t caster_id,
		                                  const std::string& label, bool resisted, double occupancy_share,
		                                  double now);
		void resolve_remove_status_outcome(pending_cast& pending, const scheduled_application& application,
		                                   const spell_definition& spell, const spell_outcome_def& outcome,
		                                   client_session* victim_player, npc* victim_npc,
		                                   std::uint32_t victim_id, std::uint32_t caster_id,
		                                   const std::string& label, bool resisted, double now);
		void resolve_restore_pool_outcome(pending_cast& pending, const scheduled_application& application,
		                                  client_session& caster, const spell_definition& spell,
		                                  const spell_outcome_def& outcome, client_session* victim_player,
		                                  npc* victim_npc, std::uint32_t victim_id, std::uint32_t caster_id,
		                                  const std::string& label, bool resisted, bool on_logical_tile,
		                                  double now);
		void resolve_drain_pool_outcome(pending_cast& pending, const scheduled_application& application,
		                                const spell_definition& spell, const spell_outcome_def& outcome,
		                                client_session* victim_player, npc* victim_npc,
		                                std::uint32_t victim_id, std::uint32_t caster_id,
		                                const std::string& label, bool resisted, double occupancy_share);
		void resolve_teleport_outcome(pending_cast& pending, const scheduled_application& application,
		                              const spell_definition& spell, client_session* victim_player,
		                              std::uint32_t victim_id, std::uint32_t caster_id, const std::string& label,
		                              bool resisted, bool on_logical_tile);
		void resolve_scan_vitals_outcome(pending_cast& pending, const scheduled_application& application,
		                                 client_session& caster, const spell_definition& spell,
		                                 client_session* victim_player, npc* victim_npc, std::uint32_t victim_id,
		                                 std::uint32_t caster_id, const std::string& label, bool resisted);
		void resolve_damage_durability_outcome(pending_cast& pending, const scheduled_application& application,
		                                       const spell_definition& spell, const spell_outcome_def& outcome,
		                                       client_session* victim_player, std::uint32_t victim_id,
		                                       std::uint32_t caster_id, const std::string& label, bool resisted,
		                                       bool on_logical_tile);
		void resolve_create_item_grant_outcome(pending_cast& pending, const scheduled_application& application,
		                                       const spell_definition& spell, const spell_outcome_def& outcome,
		                                       client_session* victim_player, std::uint32_t victim_id,
		                                       std::uint32_t caster_id, const std::string& label, bool resisted,
		                                       bool on_logical_tile);
		// Everyone standing on (x, y) right now, each with the share of themselves that is actually there.
		// Appends nothing with a share of 0, so a settled entity contributes exactly one candidate at 1.0 and
		// the stationary case is identical to the single-occupant lookup this replaced.
		//
		// IT SKIPS THE DEAD, on both sides, and that is why outcome_kind::resurrect cannot use it: the one
		// outcome whose whole subject is a corpse would find nobody. dead_player_at is its counterpart.
		void collect_tile_occupants(const std::string& map_name, int x, int y, double now,
		                            std::vector<tile_occupancy>& occupants);
		// THE DEAD PLAYER LYING ON (x, y), or nullptr. The mirror of collect_tile_occupants for the one
		// outcome that acts on a corpse. TILE-BASED and never id-based, for the same reason every other
		// footprint is (spells.md 4.56): a resurrection lands where the beat lands, so a body that is not on
		// the tile the cast reached is not raised by it.
		//
		// A corpse never straddles two tiles - death ends the step and the pose is held - so there is no share
		// to compute and no list to return: at most one body per tile.
		[[nodiscard]] client_session* dead_player_at(const std::string& map_name, int x, int y);

		// --- SUMMON CREATURE (#31; spells.md 4.50 item 7) ---
		//
		// Place ONE conjured creature at (x, y) for `caster`, or return nullptr with the reason in `note`.
		// Refuses on: an unknown creature template, an unknown map, an unwalkable or occupied tile, and the
		// caster's live-summon cap. The instance carries the CASTER'S FACTION (1999's m_cSide,
		// Game.cpp:19271) - without that a summon spawns as its template's own faction and turns on the person
		// who conjured it, which is the one behaviour no reading of "summon" allows.
		//
		// IT IS A PET SINCE 2026-09-08 (user: *"the summoned creature should attack what the summoner attacks
		// and should follow the summoner at least 2 tiles in toe"*). Three things make it one and no more than
		// three: an OWNERSHIP link (npc::summoner_character_id), a FOLLOW state (ai_state::follow) and TARGET
		// INHERITANCE (summons_engage). What it still is NOT is a source of experience - a summon's kill
		// credits nobody, exactly as before, because struck_by(const npc&) carries no session (see the note
		// there). That is a deliberate hold, not an oversight.
		//
		// IT IS PLACED NEAR THE SUMMONER AND NOT ON THE AIM (user, 2026-09-08: *"Summon creature spawns the
		// creature on the tile I am on. It should spawn on a free tile near the summoner"*). The aim tile is
		// therefore NOT a parameter of this function at all - the click chooses nothing for this spell, the
		// same answer Recall already gives for the same reason: a ground-aimed spell whose outcome is anchored
		// to the caster has nothing useful to read off the click.
		npc* summon_creature(const client_session& caster, const spell_outcome_def& outcome,
		                     const std::string& map_name, double now, std::string& note);
		// --- WHERE A CONJURED BODY GOES (user, 2026-09-08) ---
		//
		// THE SEARCH, PURE AND STATIC so self_test_summon_placement_search can drive every case - including
		// the boxed-in one, which cannot be built in play without walling a player in. Rings outward from
		// (origin_x, origin_y) by Chebyshev distance and answers the FIRST tile `is_free` accepts, writing it
		// to out_x / out_y; false when the whole radius is taken.
		//
		// RING 0 IS NEVER TESTED, and that is a statement of intent rather than an optimisation: the summoner
		// is standing on it. That single tile is the entire bug this function exists to fix, and skipping it
		// by construction means no predicate anywhere can accidentally allow it back.
		//
		// NEAREST FIRST, then a fixed reading order within a ring. Deterministic on purpose: a random pick
		// would make the boxed-in case flaky to reproduce and the self-test unpinnable, and it buys nothing -
		// the one-body-per-tile rule already stops a second summon taking the first one's tile.
		//
		// `is_free` IS THE CALLER'S, and everything that makes a tile unfit lives inside it: passable ground
		// (NOT merely walkable - a summon standing on water is the same fault a field cell on water was) and
		// unoccupied by any live body, the summoner included. None of that is a dial; only the radius is.
		[[nodiscard]] static bool find_free_tile_near(int origin_x, int origin_y, int radius,
		                                              const std::function<bool(int, int)>& is_free, int& out_x,
		                                              int& out_y);
		// THE PLACEMENT RULE ITSELF (the user: two players must never occupy the same tile), shared by every
		// path that puts a player on a tile - world entry, warp/teleport/revive/recall arrival, standing up
		// in place. Land on (x, y) as given if `is_free` accepts it (the common case - no search at all);
		// otherwise fall back to find_free_tile_near. false only when neither (x, y) nor anything within
		// radius of it is free, in which case out_x/out_y are left untouched and the caller must refuse.
		[[nodiscard]] static bool resolve_landing_tile(int x, int y, int radius,
		                                               const std::function<bool(int, int)>& is_free,
		                                               int& out_x, int& out_y);
		// THE CAST GATE for the placement, and it is a gate for the same reason 4.46's ward gate is: mana is
		// spent a whole wind-up later, so refusing HERE costs the player nothing and holds the arm, while
		// discovering it at resolution would spend the mana and conjure nothing - the silent nothing this
		// project keeps finding. True when this spell summons and the caster has nowhere to put it.
		//
		// Only a spell carrying a `summon` outcome is judged at all; every other cast passes straight through.
		[[nodiscard]] bool summon_placement_blocked(const client_session& caster,
		                                            const spell_definition& spell) const;
		// How many creatures this CHARACTER currently has alive. Walks m_npcs, which is the only place a
		// summon exists - they are never persisted, so there is no second count to reconcile against.
		//
		// KEYED ON THE CHARACTER, not the object id: an object id is minted fresh by every world enter, so a
		// cap keyed on one would let a caster relog and hold another full set of summons while the first set
		// was still standing. Same reasoning as npc::summoner_character_id and ground_field.
		[[nodiscard]] int live_summon_count(std::int64_t caster_character_id) const;
		// The live session of a character id, or nullptr while they are not in the world. The durable
		// counterpart to find_session: a summon holds a character id and has to re-resolve its owner every
		// decision tick, because the owner may have logged out, relogged (new object id) or warped away.
		[[nodiscard]] client_session* find_session_by_character(std::int64_t character_id);

		// --- THE PET RULES, ALL THREE PURE SO THEY CAN BE PINNED WITHOUT A WORLD ---
		//
		// WHAT A FOLLOWING SUMMON SHOULD DO THIS DECISION TICK. Named rather than returned as a bool because
		// "stay where you are" and "your owner is gone" are two different answers that both mean "do not
		// close", and the second one changes the creature's whole behaviour for the rest of its life.
		enum class follow_intent
		{
			orphaned, // no summoner in this world on this map: stop being a pet (see decide_npc)
			hold,     // within the heel distance - stand and let them come to you
			close,    // the gap opened past the heel distance - path toward them
		};
		[[nodiscard]] static follow_intent summon_follow_intent(bool owner_present, int gap_to_owner,
		                                                        int follow_distance);
		// HOW MANY STEPS OF A PLANNED PATH A FOLLOWER KEEPS. A follow path is planned to the OWNER'S OWN TILE
		// (which is occupied - the pathfinder reads terrain, not bodies) and then has its tail dropped, so the
		// summon stops `follow_distance` steps short instead of walking into its owner's back. Dropping steps
		// rather than aiming at a computed tile is what makes it work around a corner: the trimmed path stops
		// at the corner rather than at a tile the summon cannot reach.
		[[nodiscard]] static std::size_t follow_path_keep(std::size_t path_length, int follow_distance);
		// MUST THIS SUMMON BREAK OFF ITS CHASE? A summon's leash is anchored to its SUMMONER rather than to
		// its spawn tile, which is the whole difference between a pet and a monster: a monster that strays
		// goes home, a pet that strays goes back to its owner. An absent owner never leashes - the orphan rule
		// in decide_npc has already turned it back into an ordinary creature by then.
		[[nodiscard]] static bool summon_chase_leashed(bool owner_present, int gap_to_owner, int leash_tiles);

		// --- WHY A CHASE ENDS (.claude/design/plans/spells.md 4.67) ---
		//
		// FIVE REASONS AND ONE EXIT. This was four reasons written inline as `!target_ok || target_leashed ||
		// we_strayed`, and concealment is the fifth. It is NAMED rather than returned as a bool for the same
		// reason follow_intent is: the reasons are not interchangeable to a reader of the log, and the one
		// that was just added is the only one anybody will ever want to see happen.
		//
		// PURE AND STATIC so the precedence can be pinned without a world - which matters because the order is
		// a real decision and not an accident. A target that is GONE is reported as gone even when it was also
		// concealed a moment ago: "lost to concealment" is a claim about a live entity that walked away
		// invisible, and saying it about a corpse or a logout would make the log lie about the spell.
		enum class chase_drop_reason
		{
			keep,        // nothing has changed: still chasing
			target_lost, // gone, dead, or on another map
			concealed,   // it is still there, we simply cannot see it any more (Invisibility, #32)
			leashed,     // the target has run beyond our leash
			strayed,     // WE have wandered too far from our anchor
		};
		[[nodiscard]] static chase_drop_reason resolve_chase_drop(bool target_ok, bool target_concealed,
		                                                          bool target_leashed, bool we_strayed);

		// --- TARGET INHERITANCE (*"should attack what the summoner attacks"*) ---
		//
		// WHY a summon did or did not adopt the thing its owner just touched. Named for the same reason
		// aim_tolerance_result is: "it did not inherit" has five separate causes and a bool tells a reader
		// none of them, while three of the five are refusals that exist to stop a specific bug.
		enum class inherit_verdict
		{
			accept,           // take it
			not_my_summoner,  // this summon belongs to somebody else
			owner_is_target,  // the owner hurt themselves (their own field, a self-cast): never turn on them
			sibling_is_target,// the target is another summon of the SAME owner: never turn on a littermate
			too_soon,         // combat.spells.summon_retarget_delay_ms has not elapsed since the last inherit
			defense_disabled, // a defensive inherit while combat.spells.summon_defends_summoner is off
		};
		// PURE, and it takes ids rather than pointers precisely so the whole truth table can be driven with
		// nothing but numbers. `target_owner_character` is the character that owns the TARGET when the target
		// is itself a summon, and 0 when it is not - which is what makes the sibling refusal decidable here
		// instead of at the call site.
		[[nodiscard]] static inherit_verdict summon_inherit_verdict(std::int64_t summon_owner_character,
		                                                            std::int64_t engager_character,
		                                                            std::uint32_t target_id,
		                                                            std::uint32_t engager_object_id,
		                                                            std::int64_t target_owner_character,
		                                                            bool defensive, bool defends_enabled,
		                                                            double now, double next_inherit_time);
		// Hand every one of `owner`'s live summons the target their owner just engaged. `defensive` says which
		// half of the rule fired: false = the owner ATTACKED that entity, true = that entity attacked the
		// OWNER. Both funnel through the two apply_health_delta overloads, which is the single place in the
		// server every blow already passes through - so a spell, a swing, a field tick and a status tick all
		// inherit by the same rule, with no per-site hook to fall out of step.
		void summons_engage(const client_session& owner, std::uint32_t target_id, bool defensive, double now);
		// A summon standing where its own summoner is trying to step gets out of the way. The step that found
		// it is STILL REJECTED (blocked_entity, which the client is licensed to re-path on) - the one-body-
		// per-tile invariant is not negotiable, and the move validator, the creature settle test and the spell
		// step-occupancy rule all rest on it. What this does is make the retry succeed: the summon is given a
		// one-tile path off the contested tile and told to take it now. Without it a follower parks in a
		// doorway and walls its owner in, which is the classic pet bug.
		void nudge_summon_aside(const client_session& owner, int x, int y, double now);

		// --- RESURRECTION (#94; spells.md 4.50 item 8) ---
		//
		// MAY this caster raise this body? PURE and static so the rule can be pinned without a world, because
		// every one of its answers is invisible in play: a resurrection that silently does nothing and one that
		// was never cast look identical from both ends of the spell.
		[[nodiscard]] static bool may_resurrect(std::uint32_t caster_id, const std::string& caster_map,
		                                        std::uint32_t target_id, const std::string& target_map,
		                                        bool target_dead, bool target_entered);
		// PUT THE QUESTION. Stamps the offer onto the dead player's session and sends `resurrect_offer` to
		// THAT SESSION ALONE - never a broadcast, and nothing at all to the caster, who watches the body stand
		// up or does not. A second offer replaces the first rather than being refused, so one cast on a body
		// cannot LOCK it against every other caster for the length of the window.
		void offer_resurrection(client_session& target, const client_session& caster, double now);
		// THE ANSWER. Re-validates the standing offer (a reply naming no offer is a forged one and is dropped,
		// exactly as 1999 treated it) and raises the player WHERE THEY LIE. Returns false (the offer is still
		// spent, and the target stays dead) on the same rare case revive_player_in_place refuses on: the
		// death tile and everything near it are held by someone else.
		bool accept_resurrection(client_session& target, double now);
		// The `resurrect_answer` arm: yes calls accept_resurrection, no clears the offer, and either answer
		// naming NO standing offer is dropped and logged. The client sends no offer id and needs none - the
		// session says who is answering and a dead player holds exactly one offer. Not gated on `dead` by the
		// router: an answer from a player who revived while the prompt was up is stale, not forged.
		void handle_resurrect_answer(client_session& target, const hb::shared::net::resurrect_answer& answer,
		                             double now);
		// Raise a dead player at their own tile - the death location, never the recall point (the user's own
		// wording). Deliberately NOT revive_player: that one warps home at full hp, and the whole point of
		// this spell is that it does neither. Returns false (and leaves the player dead) when the death tile
		// and everything within tile_recovery_radius_tiles of it is held by someone else - a corpse does not
		// block a tile, so a live player can claim it while this one lies there.
		[[nodiscard]] bool revive_player_in_place(client_session& session, double now);
		// Per-tick sweep: lapse offers whose window has closed. Silent - nothing was spent by the person who
		// did not answer.
		void expire_resurrect_offers(double now);

		// --- SCAN (#67; spells.md 4.60) ---
		//
		// Answer the CASTER ALONE with one entity's hp and mp, as a `spell_scan_result`. Observers see the cast
		// happen and never the numbers, which is 1999's own split (Game.cpp:19379-19398) and not one we had to
		// invent. The VALUES ride and the name rides RAW; the client composes the sentence from a lang.json
		// template, because a formatted line built here would be the pre-resolved localized text our rule
		// forbids - which is the one respect in which 4.60's "needs no new packet" could not hold.
		void send_scan_result(client_session& caster, std::uint32_t target_id, const std::string& target_name,
		                      int hp, int max_hp, int mp, int max_mp);
		// How much of an entity mid-step between (from) and (dest) is standing on (x, y) at `now`
		// (spells.md 4.4b). Returns p on the destination and 1 - p on the origin, so the two sum to 1; 0 for
		// any other tile. `started`/`ends` bound the step: when they are equal, or already past, p is 1 and the
		// entity is wholly on its destination, which is what every settled or never-moved entity reports.
		[[nodiscard]] static double step_occupancy(int dest_x, int dest_y, int from_x, int from_y, double started,
		                                           double ends, int x, int y, double now);
		// THE ANTI-SPEEDHACK BUDGET'S ONE LINE OF ARITHMETIC, pulled out so the rule has a single definition
		// the self-test can drive. A step arriving at `now` is admitted when `now >= ready_at`; this returns
		// where the budget stands after charging it. The clamp is the bucket's ceiling: the budget is pushed
		// forward from wherever it stood, but never from further back than move_burst_steps floors behind
		// real time, so idling banks an allowance of exactly that size and no more.
		[[nodiscard]] static double advance_move_budget(double ready_at, double now, double floor_seconds);
		// THE CAST GATE'S STAT BACKSTOP, as a pure verdict: which of the three requirements the character
		// fails FIRST, or nullopt when all three are met. Extracted so the ORDER is a testable rule rather
		// than the incidental shape of an if-chain - the wire carries one code, a character can fail more
		// than one requirement at once, and which one they are told about is a decision (see the caller's
		// gate 4 comment for why it is INT -> level -> SPI). Returns int_too_low / level_too_low /
		// spirit_too_low. Pure: six integers, no session and no world.
		[[nodiscard]] static std::optional<hb::shared::net::notice_code> stat_gate_notice(
			int intelligence, int level, int spirit, int required_int, int required_level, int required_spirit);
		// Everything the magic shop's learn gate decides on, gathered by handle_spell_learn so the decision
		// itself needs no session, no shop and no world.
		struct spell_learn_gate_input
		{
			bool shop_open = false;     // a spell shop is open with the named NPC and the player is still in range
			bool sold_here = false;     // that shop lists the spell (false for a spell id the catalog lacks)
			bool known = false;         // the spell is already in the character's book
			bool for_sale = false;      // spells.buyable
			int intelligence = 0;       // session.stats.intelligence - the value the cast gate reads
			int required_int = 0;
			int spirit = 0;             // session.stats.spirit
			int required_spirit = 0;
			std::int64_t gold = 0;      // player_gold
			std::int64_t price = 0;     // spells.learn_cost
		};
		// THE MAGIC SHOP'S LEARN GATE, as a pure verdict (.claude/design/plans/completed/magic-shop.md sect. 8). Checks in this
		// order and answers the FIRST failure: not_available, already_known, not_for_sale, int_too_low,
		// spirit_too_low, not_enough_gold - else `learned`, meaning "debit and grant". STATS BEFORE GOLD, the
		// reverse of 1999, so a player short on both hears about the one gold cannot fix. INT and SPI compare
		// with `<`, exactly as stat_gate_notice does, so meeting a requirement exactly passes both gates alike.
		// Level is not an input: required_level is neither shown nor gated in v1 (level_too_low is reserved).
		[[nodiscard]] static hb::shared::game::spell_learn_result spell_learn_gate(const spell_learn_gate_input& input);

	public:
#ifdef DEF_CLAUDE_TESTING
		// SELF-TEST for the beat occupancy rule (spells.md 4.4b), reachable from `worldserver --self-test`.
		// step_occupancy is pure arithmetic over a step window - no world, no map, no session - and the four
		// cases plus the sum-to-one property ARE the safety argument for the graze, so they are checked here
		// rather than re-argued from a play session every time the rule is touched. Logs one 'self-test ok' /
		// 'self-test FAIL' line per case, in the shape app.cpp's run_self_test already uses, and returns
		// whether every case passed.
		[[nodiscard]] static bool self_test_step_occupancy();
		// THE ANTI-SPEEDHACK BUDGET, which is the rule a play session is least able to judge and the one that
		// already shipped wrong. Its two halves pull against each other - refuse a client stepping faster than
		// a human can, accept a human whose steps ARRIVED bunched because the server or the network held them -
		// and both failures are quiet: too strict rubber-bands an honest player a few times a minute (the
		// report this came out of), too loose lets a speedhacker walk at double speed and looks like nothing at
		// all from inside the game. So the cases are pinned here: a normal run cadence never refused over a long
		// walk, a burst after a stall accepted up to the allowance and refused past it, a sustained flood held
		// to the floor's own rate, and a slowing status stretching all of it by the same factor. Pure: a budget,
		// a floor and a list of arrival times, no world and no session.
		[[nodiscard]] static bool self_test_move_rate_budget();
		// THE WEIGHTED PICK-ONE, checked at its boundaries rather than by sampling. Create Food's whole point is
		// a 50/50 between two items, and a walk that is off by one still LOOKS plausible over a handful of casts
		// - so the ticket range is driven exhaustively instead, where a skew is arithmetic rather than luck.
		[[nodiscard]] static bool self_test_roll_group_pick();
		// MULTI-STRIKE's two invariants (spells.md 4.48), both pure and both invisible in a screenshot:
		// the splash is CLIPPED to the scatter square, and overlapping splashes are NOT deduplicated. A
		// regression in either looks like an ordinary spell that hits slightly wrong, which is the sort of
		// thing a play session rationalises rather than catches. Also pins is_multi_strike()'s truth table,
		// which is the whole acceptance test for the change ("every existing row is unchanged").
		[[nodiscard]] static bool self_test_multi_strike_footprint();
		// The CORRIDOR's per-step footprint: the splash square unioned with the 1999 plus. Pure geometry over
		// a spell's line columns and one radius, so it runs here rather than in a play session - and its two
		// failure modes are both invisible from inside the game. A splash of 0 that no longer reproduces the
		// old tiles IN THE OLD ORDER silently moves every line spell in the catalogue; a splash that is ADDED
		// to the plus instead of unioned with it emits the spine's five tiles twice per step, and since a
		// corridor's duplicates are applied rather than de-duplicated, that is a quiet doubling of the damage
		// on exactly the tiles a target is most likely to be standing on.
		[[nodiscard]] static bool self_test_line_splash_footprint();
		// THE SPLASH PERCENTAGE'S ARITHMETIC (spell_outcomes.splash_damage_pct). Pure, and pinned here for the
		// two boundaries that are invisible from inside a game. 100 must return the roll UNTOUCHED - that
		// identity is the acceptance test for the whole feature, and a rounding change that made it merely
		// "almost equal" would move every seeded spell at once. And a non-zero percentage must never round a
		// real splash down to 0, which would look exactly like the "there is no splash damage" report this
		// column exists to answer, while 0 itself must still mean no splash at all. A play session cannot tell
		// a 1 that should have been a 1 from a 0 that should have been a 1.
		[[nodiscard]] static bool self_test_splash_damage_share();
		// THE SPEED COMPOSITION, which is the one rule here that cannot be checked in play at all. Chill is the
		// only status authoring speed_modifier_factor today and the same status never applies twice, so a
		// running game can reach exactly one case - the single 0.667 - and every other one (an increase, an
		// increase against a reduction, two reductions compounding) needs a second authored status that does
		// not exist yet. A self-test is the only proof those behave. It is also the rule most likely to be
		// re-litigated - this is its third shape - so the cases are pinned here as the record of what was
		// decided rather than left to be re-derived from a comment.
		[[nodiscard]] static bool self_test_speed_composition();
		// THE ONE-TILE TOLERANCE (spells.md 4.56), which is bounded client trust and therefore the rule with the
		// most to lose from a quiet off-by-one: one tile too generous and the aim follows a target who ran, one
		// tile too mean and a nameplate click stops landing on anyone walking. Neither reads as a bug in play -
		// both read as "spells feel a bit sticky / a bit slippery" - so the four decisions and the range
		// re-check are pinned here instead. Pure: four tiles and a range, no world and no session.
		[[nodiscard]] static bool self_test_aim_tolerance();
		// THE REGEN WEIGHT MAPS, whose whole content is a claim about percentages - "MAG is 65% of MP regen" -
		// and percentages are exactly the sort of claim a play session cannot check. Every failure mode here is
		// a number that is merely CLOSE: shares that no longer sum to the cap, a stat contributing its raw value
		// instead of its ramp, level ramped against the stat cap so a level 1 character sits below the floor, or
		// a single-stat pool (SP) quietly halved because the code expected a partner to share with. None of those
		// crash, none of them look wrong on a bar that is filling, and one of them - HP and SP being byte-for-byte
		// what they were before the maps - is the acceptance test for the change not having touched two pools it
		// was not asked to touch. Pure: weight maps, a stat block and two caps, no world and no session.
		[[nodiscard]] static bool self_test_regen_stat_weighting();
		// PERSISTENT GROUND FIELDS (.claude/design/plans/ground_fields.md), and the three rules in it that a play
		// session is worst at judging:
		//
		//   THE PLACEMENT GATES + THE 64-CELL CLAMP. A field refused a tile looks exactly like a field that
		//   was never that big - there is nothing on screen that says "two of these five cells were refused
		//   because the tile cannot be stood on" - so a gate that silently stopped firing would read as art.
		//   THE WALL'S GEOMETRY is the sharpest of these: it must be PERPENDICULAR to the cast, and a wall
		//   laid ALONG the cast instead is still five tiles of fire that still burns people.
		//   THE STACKING RULES (6a/6b/6c). "One per tile per GROUP, newest wins" and "two DIFFERENT fields
		//   both tick" are opposite answers to nearly the same question, and getting them the wrong way round
		//   produces a spell that hits twice while drawing once - the exact lie 4.33 exists to prevent, and
		//   invisible from inside the game because the picture is the half that looks right.
		//   THE EMPTY BEAT SCHEDULE. A place_field cast is the FIRST spell_cast_resolved to ship with zero
		//   beats, and the failure mode of a writer that mishandles 0 is a malformed message rather than a
		//   wrong number - which a play session finds only by the client falling over.
		//
		//   WHO A TICK MAY STRIKE, which since 2026-09-07 includes THE CASTER THEMSELVES with safe attack ON.
		//   That one is invisible twice over: the wrong answer is a player standing unharmed in their own
		//   fire, which is indistinguishable from the rule never having been written, and the natural
		//   "simplification" of deleting the caster branch quietly restores the exemption through the
		//   permission gate (a player is same-faction with themselves, so the verdict is needs_force).
		//
		// Pure: geometry, a shape, a group key and a beat count. No world, no map, no session.
		[[nodiscard]] static bool self_test_ground_field_rules();

		// A PERIODIC STATUS TICK ANNOUNCES ITS DAMAGE. Poison is the first periodic status ever shipped and
		// it took health in total silence until 2026-09-07, because broadcast_spell_hit was reachable only
		// from the spell resolver - so a player watched their HP fall with no number over their head and
		// concluded the damage only happened inside the cloud. The failure mode is MISSING FEEDBACK for a
		// mechanic that is working, which no amount of playing distinguishes from the mechanic not running.
		//
		// Pins the shape of the message a tick sends, including the three fields a tick has no natural
		// answer for (cast_id, spell_id, element) - each is a deliberate 0/none, and each would look like an
		// oversight to a later reader with nothing to say otherwise. Pure: it builds the message and reads
		// it back, no world and no victim.
		[[nodiscard]] static bool self_test_status_tick_readout();
		// THE ROLL AND THE TOOLTIP ARE ONE FORMULA (spells.md 4.74). Every roll of a band is driven through the
		// server's post-dice arithmetic and compared with the band a client computes from the cache row, round-tripped
		// through the real codec, against the stat array the server sends - plus Great Heal's and Heal's figures from
		// world.db 0113's own table. A tooltip that disagrees with the roll is believed, not reported: a heal that
		// lands higher than its row reads as a lucky roll.
		[[nodiscard]] static bool self_test_outcome_magnitude_scaling();
		// THE CHAIN OF COMMAND (spells.md 4.74): field -> caster -> status -> tick. A status a field applies names the
		// FIELD'S CASTER, and its tick's spell_hit names that caster as caster_id - which is the whole of why a
		// caster sees damage they dealt through a field the world now owns. Also pins that the status records the
		// field, the placing cast and the spell, so the chain can be walked back from the status end.
		[[nodiscard]] static bool self_test_status_chain_of_command();
		// THE STATUS SWEEP'S TWO RULES THAT A PLAY SESSION MISREADS (spells.md 4.74). A chasing, mid-step creature
		// keeps taking ticks - the user saw a chasing NPC's poison "stop" and the log showed the ticks never had, so
		// nothing may ever add a movement gate. And a tick at the damage floor pays 0 and announces nothing, which is
		// exactly what made that working poison look stopped; burn, with no floor, pays in full and can kill.
		[[nodiscard]] static bool self_test_status_tick_sweep_rules();
		// A HARMFUL STATUS IS AN ATTACK (spells.md 4.77), driven through the helpers apply_health_delta and both
		// status resolvers call, on real sessions: a harmful status on a same-faction player opens the victim's
		// window exactly as a blow does; a beneficial status, a self-application, a status that changed nothing and
		// an author with no live session open nothing; answering with one is retaliation; and the field path marks
		// as the cast path does. Every failure here is invisible in play until somebody is branded for killing the
		// player who paralyzed them.
		[[nodiscard]] static bool self_test_status_application_aggression();
		// A TICKING STATUS'S STRENGTH RIDES THE WIRE (spells.md 4.78). The interval's two conversions are swept for an
		// exact round trip over every authored value to a minute; build_status_effects fills magnitude and tick_ms from
		// the live status; and the message round-trips through the real serialize and parse - a non-periodic 0 / 0 entry
		// beside the ticking ones, fields wider than a u16, at the agreed nineteen bytes an entry. A field that only
		// compiled would read as a status tooltip printing its tokens raw.
		[[nodiscard]] static bool self_test_status_effects_wire();
		// DEATH SHEDS EVERY STATUS NOT FLAGGED TO PERSIST (spells.md 4.79), through the function kill_player and
		// kill_creature call: a non-persisting status goes, on a player and on a creature, on each death path by name; a
		// flagged status survives; the set broadcast after the death, round-tripped, is exactly the survivors; a corpse
		// refuses a survivor's tick while its clock runs; and a body that stands up starts from that set.
		[[nodiscard]] static bool self_test_death_sheds_statuses();
		// A STATUS THAT AUTHORS A MAGNITUDE NEVER LANDS BELOW 1 (spells.md 4.78; the SQL agent's finding). A sliver-share
		// cast of a magnitude-10 Burn lands at 1 rather than 0, the graze still stands above the floor, a row authoring no
		// magnitude still lands at 0, and a sliver landing on a live magnitude-18 Poison leaves it ticking at 1 instead of
		// zeroing it through the overwrite.
		[[nodiscard]] static bool self_test_status_magnitude_floor();
		// A RE-CAST KEEPS THE STRONGEST AND THE LONGEST (spells.md 4.81), through reapply_active_status: a weaker re-cast
		// leaves magnitude and expiry; a stronger but shorter one raises the magnitude and keeps the longer expiry; a
		// weaker but longer one keeps the magnitude and takes the longer expiry; the source and tick interval follow the
		// kept magnitude, the newer application's on a tie; no re-cast postpones a due tick; the sentinel orders; stacks
		// stay; overwrite is exactly what it was; and no code the enum does not name runs as any policy.
		[[nodiscard]] static bool self_test_status_reapply_strongest();

		// THE FOUR ACTION GATES' COMPOSITION (spells.md 4.50 items 15, 16, 19). Hold Person, Paralyze and
		// Inhibition Casting are DATA on gates that already existed - the whole of their mechanics is which
		// booleans their row sets - so what is actually worth pinning is that the composition never loses one:
		// an OR, per gate, independent of every other gate and of the speed factor beside it. A regression
		// here would read in play as "Paralyze lets you swing sometimes", which is exactly the sort of thing a
		// session rationalises as lag. And it is the ONLY way to reach a two-status case at all: none of the
		// three shares an exclusive_group, none stacks with itself, and no seeded pair overlaps.
		[[nodiscard]] static bool self_test_status_gate_composition();
		// BREAKS-ON-DAMAGE (world.db 0096), and specifically its THREE-WAY reading of a health delta. The
		// harmful case is the one a play session sees; the other two are invisible and are the ones that go
		// wrong. A heal must not break a hold - Hold Person on a healer's target would end the moment the
		// healer landed a cast - and a ZERO delta must not either, because a peace-stance swing and a swing
		// inside a no-damage zone both take that path and land nothing. Also pins the pairing that IS the
		// design: the same blow that breaks Hold Person leaves Paralyze standing.
		[[nodiscard]] static bool self_test_damage_break_rule();
		// THE TWO ACTION-BREAK COLUMNS (world.db 0104), driven as the whole 3x3 grid of cause against column.
		// Three near-identical booleans read by three near-identical call sites is precisely the shape a
		// copy-paste wires to the wrong one, and the result compiles, runs, and produces a concealment that
		// ends on the wrong action - which a play session experiences as "invisibility is flaky" and does not
		// report, because by the time they notice they are visible they have done several things. Also pins
		// the default row (breaks on nothing, which is what an unmigrated world.db reads) and the
		// independence of cast from attack, which is the reason there are two columns rather than one.
		[[nodiscard]] static bool self_test_action_break_rules();
		// AN INDEFINITE STATUS (user, 2026-09-08: Invisibility "doesn't expire. It is indefinite"). The
		// sentinel is 0.0 and the sweep used to compare `expires_at <= now` inline, so an unbounded status was
		// applied, broadcast and swept inside a single 2 ms poll - which from a client is not "it expired
		// early", it is "the spell does nothing". Pins BOTH directions, because the other failure is equally
		// silent: a guard that made every status immortal would look like a well-buffed server. Also pins
		// expiry_outlasts, where the sentinel breaks the ordering - a 60-second reapply must not put a clock
		// on an indefinite status, and an indefinite one must lift the clock off a timed one.
		[[nodiscard]] static bool self_test_indefinite_status_lifetime();
		// WHERE A CONJURED BODY GOES (user, 2026-09-08: *"It should spawn on a free tile near the summoner"*).
		// The bug was a creature placed on the AIM tile, so a caster clicking their own feet got a wolf on top
		// of themselves; the assertion that answers it is "the origin tile is never chosen". Its other cases
		// cannot be built in play at all - boxing a caster in needs terrain nobody has authored - and the
		// nearest-first property is the one that would degrade quietly: a search that ran the rings in the
		// wrong order would still find a tile, just a needlessly distant one, which reads as a quirk.
		[[nodiscard]] static bool self_test_summon_placement_search();
		// TWO PLAYERS MUST NEVER OCCUPY THE SAME TILE (the user, 2026-09-15), the rule resolve_landing_tile
		// gives every player-placement path (world entry, warp/teleport/revive/recall arrival, standing up
		// in place): land where asked if it is free, the nearest free tile within radius if not, refuse only
		// if nothing near it is free either. Pinned against the measured shape of the bug it fixes - a whole
		// packed row, not just one taken tile - because that is the case a smaller radius would pass while
		// still leaving players stacked one row over.
		[[nodiscard]] static bool self_test_landing_tile_search();
		// A SOCKET THAT NEVER ENTERS HAD NO TIMEOUT (found 2026-09-15; reworked from an idle-reset design to a
		// fixed deadline the same day - an idle reset let a trickle of traffic, valid or malformed, keep a
		// socket open forever, which is exactly the gap this exists to close). Pins pre_entry_timed_out's
		// boundary: not yet due at accept or exactly at the deadline, due one moment past it, and never due
		// once a world_enter_request has been received no matter how stale the accept stamp is left - other
		// traffic arriving first does NOT push the deadline out.
		[[nodiscard]] static bool self_test_pre_entry_timeout();
		// BERSERK'S OUTPUT FACTOR (spells.md 4.50 item 18), whose every failure mode is a number that is
		// merely close. The identity at 1.0 is the acceptance test for the change not having moved a single
		// live damage number - every status seeded today leaves the column at its default, so if 1.0 is not
		// byte-for-byte the input then EVERY swing and EVERY spell in the game just moved. The product is
		// pinned because two boons must compound rather than one winning (the opposite of defense_bonus's
		// sum), and the absence of a floor is pinned because a factor of 0.0 means "deals nothing" and a
		// well-meant max(1, ...) here would silently make that unreachable.
		//
		// IT TAKES THE CATALOG because its Berserk fixture is now READ from world.db rather than restated as a
		// literal. The literal it replaced said 1.5, migration 0099 shipped 2.0, and the assertion went on
		// passing while its comment said the opposite of the seeded row - arithmetic over a literal reads no
		// row, so it can never notice. The composition rules below it use a synthetic factor that claims to
		// name nothing; only the shipped-row block consults the catalog, and it SKIPS (with a warning, not a
		// failure) on a database whose status_effect_damage_modifiers seed has not been applied yet.
		[[nodiscard]] static bool self_test_damage_output_composition(const spell_service& spells);
		// THE 4.73b ACCEPTANCE IDENTITY, OVER THE SHIPPED CATALOG AND THE REAL WALKS (world.db 0112). The model
		// re-keyed Magic Protection from `magic` to `elemental`, moved the swing from `physical` to {melee,
		// physical}, and retired the cast floor, and the promise that went with it is that NO PLAYER-VISIBLE
		// DAMAGE NUMBER MOVED. Each half is pinned by name, against every spell rather than a sample: Magic
		// Protection and Absolute Magic Protection still reduce every spell and a status tick by exactly their
		// authored share, once; Berserk still multiplies a swing and reaches no spell; Arrow Protection reaches
		// nothing at all; and a bare `melee` - the call the removed one-type form would have allowed - reaches no
		// Berserk row. Widening or re-keying a match is exactly the change that breaks these silently. SKIPS,
		// logged, when the database does not ship all four statuses.
		[[nodiscard]] static bool self_test_damage_type_model(const spell_service& spells);
		// THE NO-DAMAGE-ZONE TRUTH TABLE (spells.md 4.57). Eight rows, and the one that matters is the row
		// that did not work: offensive + zone forbids + flagged castable must be ALLOWED. That flag was
		// migrated in world.db 0081 and read by nothing, so the gate answered the same way with it set and
		// unset - a difference no play session can see today either, because all 79 maps allow damage and no
		// compiled map carries a nodamage tile. A self-test is the only thing that can reach this rule at all.
		[[nodiscard]] static bool self_test_no_damage_zone_gate();
		// THE ONE POINT ON THE PROTECTION CURVE WHERE A STATUS RIDER STOPS (the poison-cloud bug, user
		// 2026-09-08). Two rules meet here and both are invisible in play until somebody is standing in a cloud
		// with a ward up: composition never reaches immunity by stacking, and a remainder of exactly zero stops
		// a rider that every lesser remainder still lets through. The failure this pins fails in the direction
		// of a PASS - a rider landing on an immune target looks exactly like a rider working - and it drained
		// 102 hp off a player whose every log line read IMMUNE. Pure and static, so it drives the real fold and
		// the real predicate rather than a fixture's copy of the arithmetic.
		[[nodiscard]] static bool self_test_status_immunity_gate();
		// THE RESURRECTION ELIGIBILITY RULE (spells.md 4.50 item 8). Every one of its answers is INVISIBLE in
		// play: the spell puts a question to somebody else's client, so from the caster's side a refusal and a
		// prompt nobody answered look identical, and from the corpse's side a rule that let the wrong caster
		// through looks exactly like one that did not. It is also the gate on a state change nothing else in
		// the server can produce - raising the dead somewhere other than a town spawn - so a term quietly
		// dropped here is a player standing up on the wrong map with no way to tell it happened wrongly.
		[[nodiscard]] static bool self_test_resurrect_eligibility();
		// THE DEATH ACTION LOCK, AND WHAT REOPENS IT (2026-09-09). player::can_start refuses every action
		// change while the dying animation runs, which is right - a body mid-fall must not be interrupted by a
		// stray step - and is released by ONE thing only: entity::advance() eventually setting
		// action_finished(). The server never called advance(), so the lock never opened, and the whole visible
		// consequence was a wire flag: a resurrected player's start_action(run) was refused, is_running() kept
		// reading the dying action, and every entity_moved went out with running = 0 while the steps landed at
		// run cadence - a walk animation at a run's pace on every observer's screen, cured only by a relog.
		// Nothing in the server could see it, because refusing an action change is exactly what the rule is
		// for. This drives the PURE rule with no world at all: the same death/revive cycle, once with the clock
		// ticked and once without, so the fix is pinned as the CLOCK rather than as a special case in revive.
		[[nodiscard]] static bool self_test_death_action_lock();
		// THE CAST GATE'S STAT BACKSTOP AND ITS REPORTING ORDER (2026-09-09). The three requirements were
		// tested together and answered with one code for months, so a character short on level or on SPI was
		// told their INTELLIGENCE was too low - a fault that is invisible from the server (the cast is
		// correctly refused, every time) and only ever shows up as a sentence a player reads and disbelieves.
		// Resurrection is the live case and it is pinned by name here: INT 100 / SPI 200, cast by INT 200 /
		// SPI 10, must say spirit_too_low. The ORDER is checked as hard as the verdicts, because it is the
		// half a future edit is most likely to reshuffle without noticing: the wire carries ONE code, so the
		// order IS the message whenever a character fails more than one requirement at once.
		[[nodiscard]] static bool self_test_stat_gate_notice();
		// THE MAGIC SHOP'S LEARN GATE AND ITS ORDER (magic-shop.md sect. 8). Every refusal in order, walked by
		// starting with every gate failing and fixing one at a time; stats before gold, pinned by the plan's own
		// character (INT 90, 10,000 gold) asking for Armor Break (INT 97, 20,000) and hearing int_too_low; and
		// the spell_learn_result wire values the client codes against.
		[[nodiscard]] static bool self_test_spell_learn_gate();
		// THE MAGIC SHOP'S THREE MESSAGES, byte for byte: the payload size of each, a round trip carrying a -1
		// not-for-sale price, the max_spell_shop_rows cap, a truncated learn request refused rather than read as
		// spell 0, and the frozen message ids and offering kind.
		[[nodiscard]] static bool self_test_spell_shop_wire();
		// CONFUSE LANGUAGE'S SCRAMBLER (spells.md 4.50 item 22). Everything pinned here is a property of the
		// TRANSPORT, not of the gibberish: same length, spaces in place, lowercase ASCII only, and actually
		// different from the input. The line has already passed the byte cap and the printable-ASCII gate by
		// the time it is scrambled, so a jumble that broke either of those would put a message on the wire the
		// receiver's own validation could refuse - a disconnect rather than a spell. The "actually different"
		// assertion is the one that says the spell WORKS: every other property is satisfied by returning the
		// input unchanged, which is the silent nothing this project keeps finding.
		[[nodiscard]] static bool self_test_chat_jumble();
		// SAFE ATTACK MODE'S SELF-SKIP, as a truth table over every outcome kind (the Cancellation bug). The
		// rule it replaces tested the SPELL'S CATEGORY, which is a different question from "will this hurt
		// me", and the gap between the two made every self-cast Cancellation vanish silently for every player.
		// A category test cannot be pinned by anything - it is one boolean off a row - so the fix is only
		// durable as a per-KIND rule, and this is that rule. The unclassified-kind row is the important one:
		// it asserts the DIRECTION a future outcome fails in, and "not harm" is the direction that fails
		// visibly.
		[[nodiscard]] static bool self_test_self_harm_rule();
		// THE SUMMON'S HEEL (user, 2026-09-08). Every failure mode here is a pet that looks *approximately*
		// right in play, which is the worst kind: a heel distance off by one reads as "it follows a bit close"
		// rather than as a bug, and a path trimmed by the wrong number of steps puts the follower on its
		// owner's tile - where the one-body-per-tile rule refuses the step, so the summon simply stops moving
		// and looks like it lost interest. The ORPHAN answer is the one nothing in a play session can reach
		// deliberately at all: it needs the summoner to log out inside the summon's own lifetime window.
		//
		// It also pins the LEASH ANCHOR, which is the whole difference between a pet and a monster. A summon
		// leashed to its spawn tile (the tile it was conjured on) walks home while its owner walks away; the
		// assertion that an ABSENT owner never leashes is what stops the orphan rule and the leash rule from
		// both firing on the same tick and arguing.
		[[nodiscard]] static bool self_test_summon_follow_rule();
		// TARGET INHERITANCE'S TRUTH TABLE (*"should attack what the summoner attacks"*). Three of its six
		// verdicts are refusals guarding a specific bug, and none of the three can be reached reliably from a
		// play session: turning on your OWN summoner (the owner stands in their own fire field, so the damage
		// funnel reports them as both the source and the victim), turning on a LITTERMATE (two summons of one
		// caster, one of them caught by the owner's splash), and the RETARGET FLOOR (a summoner alternating
		// swings between two creatures faster than the floor allows). Each of the three produces a pet that
		// attacks the wrong thing occasionally, which is exactly what a session rationalises as "the AI is a
		// bit dumb". The DEFENSIVE row is pinned because it is the half the user never asked for and the one
		// most likely to be switched off: the rule must answer differently when the dial is off and identically
		// when it is on.
		[[nodiscard]] static bool self_test_summon_target_inheritance();
		// WHY A CHASE ENDS, AND IN WHAT ORDER (spells.md 4.67). Two of the five verdicts are cheap to reach in
		// a play session and three are not, and the one this exists for is CONCEALMENT: a creature must let go
		// of a target that goes invisible to it, which is the behaviour the user reported missing twice. The
		// PRECEDENCE is pinned as hard as the verdicts, because it is the half that decides what the log SAYS -
		// a target that is gone must never be reported as "lost to concealment", or the line becomes evidence
		// for a spell that did nothing. Only the DECISION is driven here; what the creature does next
		// (`returning` for a monster, `follow` for a pet) needs a world and is checked in play.
		[[nodiscard]] static bool self_test_chase_drop_reasons();
		// THE DELETE GUARD'S TWO WIRE MESSAGES AND ITS VERDICT (standards wave, 2026-09-16): the payload size of
		// character_presence_request / _response, a round trip of each, a truncated message refused, the frozen
		// ids 0x0103 / 0x0104 inside the inter-server block, the block's edges as is_interserver_message reads
		// them, and presence_verdict's table - where the one row that matters is that an entered session wins
		// over a reservation, because both can hold at once for the moment a claim is in flight.
		[[nodiscard]] static bool self_test_character_presence();
		// THE WHOLE-SECOND GROUND WINDOWS (standards wave, 2026-09-16). Every failure here is an item that
		// despawns or unlocks a moment EARLY - the one direction a player can see - or a boot that trusts a
		// deadline a smaller config or a moved clock has made absurd. Pinned: dropped_at floors, both deadlines
		// ceil and so never undercut the configured length, an exact second is not pushed a second late, an
		// unowned item carries no protect deadline at all, and the load-time clamp pulls a far deadline back to
		// "now plus the configured window" while leaving an honest one untouched.
		[[nodiscard]] static bool self_test_ground_item_windows();
#endif

	private:
		// WHAT THE ONE-TILE TOLERANCE DECIDED, named rather than returned as a bool because the three "the aim
		// did not move" outcomes are three different statements and the resolution record has to tell them
		// apart - "it never moved", "it ran too far" and "it stepped out of my range" are three different
		// answers to "why did that land where it did".
		enum class aim_tolerance_result
		{
			on_aim,           // the target is still on the tile the release named
			moved,            // within the tolerance: the aim takes the target's new tile
			beyond_tolerance, // further than the tolerance: the aim is held where it was given
			beyond_range,     // within the tolerance, but the new tile is outside cast_range_tiles
		};
		// THE TOLERANCE RULE ITSELF, as a pure function of the aim tile, the target's tile now, the caster's
		// tile and the spell's range - so the rule can be driven exhaustively by self_test_aim_tolerance()
		// rather than argued from a play session. It decides ONLY; the caller moves the aim and writes the
		// record. The caller is also responsible for having matched the entity BY ID first: identity is not a
		// question about tiles and this function cannot ask it.
		[[nodiscard]] static aim_tolerance_result resolve_aim_tolerance(int aim_x, int aim_y, int target_x,
		                                                                int target_y, int caster_x, int caster_y,
		                                                                int cast_range_tiles);
		// Which member of a non-zero roll_group a ticket in [1, total weight] lands on, walking the outcomes in
		// their catalog order (ordinal, then id). PURE - the randomness is the caller's ticket - so the pick is
		// testable and reproducible from a log line. Returns the winning spell_outcomes.id, or 0 when the group
		// has no member with a positive weight. A roll_weight of 0 occupies no part of the range.
		[[nodiscard]] static int pick_roll_group_winner(const std::vector<spell_outcome_def>& outcomes,
		                                               int roll_group, int ticket);
		// The tiles one outcome lands on, given the aim point. Reads spell_outcomes.radius and the spells
		// LINE columns - NEVER spells.area_x_tiles / area_y_tiles, which are the client's ground preview and a
		// different authority (spells.md 4.32). Appends; does not clear.
		//
		// `sources` is filled IN LOCKSTEP with `tiles` and says which of them is the outcome's IMPACT tile
		// (spell_service.h's direct-versus-splash block): the anchor for the four point/area targets, and
		// every Bresenham STEP tile for a corridor. Decided here rather than by the caller because this is the
		// last place that still knows which tile came from where - the flattened list cannot be asked.
		void collect_outcome_tiles(const client_session& caster, const spell_definition& spell,
		                           const spell_outcome_def& outcome, int aim_x, int aim_y,
		                           std::vector<hb::shared::game::tile_coord>& tiles,
		                           std::vector<tile_source>& sources) const;
		// --- MULTI-STRIKE (spells.md 4.48). The path collect_outcome_tiles is NOT on. ---
		//
		// Where a multi-strike outcome's scatter square sits: the CASTER's tile for a caster-centred target,
		// the resolved aim for every other. Split out so the two consumers below cannot disagree about it.
		[[nodiscard]] static hb::shared::game::tile_coord multi_strike_anchor(const client_session& caster,
		                                                                     const spell_outcome_def& outcome,
		                                                                     int aim_x, int aim_y);
		// ROLLS THE STRIKE POINTS, once per cast per outcome - strike_count tiles drawn uniformly from the
		// scatter square around the anchor. THE ROLL HAPPENS EXACTLY ONCE and the list it fills feeds BOTH the
		// beats and the scheduled applications, because the picture and the damage have to describe the same
		// tiles (the identity 4.4a protects, one level up). A point that falls off the map is DROPPED and
		// counted into dropped_off_map rather than clamped inward, which would pile a volley onto the map edge
		// and report a footprint the spell never had. A null map cannot bounds-check, so nothing is dropped and
		// the ordinary tile sweep discards the lot exactly as it does today. Appends; does not clear.
		void roll_strike_points(const client_session& caster, const spell_outcome_def& outcome, int aim_x,
		                        int aim_y, const hb::shared::game::map_data* map,
		                        std::vector<strike_point>& strikes, int& dropped_off_map);
		// THE MULTI-STRIKE FOOTPRINT: each strike's own splash square, CLIPPED to the outcome's damaged area,
		// which is the strike_box_radius() box - max(scatter_radius, splash_radius) around the anchor (PM,
		// 2026-09-07 - it is what makes "a 3x3 area with splash per strike" a shape rather than a
		// contradiction, and what lets a scatter-0 volley still spread). PURE, and deliberately so: it is the
		// one piece of this feature whose faults are silent, so the self-test drives it directly.
		//
		// IT TAKES THE TWO AUTHORED NUMBERS AND DERIVES THE BOX ITSELF, rather than being handed a box. Both
		// are already parameters, so deriving here costs nothing and means no call site can pass a box that
		// disagrees with the rule - which is the failure this function exists to make impossible.
		//
		// DUPLICATES ARE KEPT, and that is the feature rather than an oversight: two strikes covering one tile
		// really do hit whoever stands there twice, which is what "splash damage per strike" means. The hit
		// caps on the pending cast are what bound it, not a set here. Appends; does not clear.
		//
		// `sources` is filled IN LOCKSTEP with `tiles` - one entry per tile pushed - because a flattened tile
		// list can no longer say when its tile is due (the strike carries its own delay) nor whether it is an
		// IMPACT tile or one of the splashed tiles around one. The two vectors are one value split in half for
		// cache reasons, so they are appended and cleared together and the caller indexes them with the same
		// subscript.
		//
		// THE IMPACT TILE OF A VOLLEY IS EACH STRIKE'S OWN TILE, one per strike, and a tile that is one
		// strike's impact and another's splash is pushed twice with two different answers - which is correct,
		// because they are two applications and a target standing there takes one full hit and one splash.
		static void collect_strike_footprint(const std::vector<strike_point>& strikes, int splash_radius,
		                                     hb::shared::game::tile_coord anchor, int scatter_radius,
		                                     std::vector<hb::shared::game::tile_coord>& tiles,
		                                     std::vector<tile_source>& sources);
		// WHEN ONE BEAT OR APPLICATION IS DUE, as the single expression BOTH consumers read - the wire beat's
		// offset_ms and the scheduled_application's deadline are this same number, which is the whole of 4.4a.
		//
		// Two terms, and they are different physics. `ramped_ms` is the FLIGHT: how far the tile is from the
		// caster, at the spell's own beat_step_ms. `roll_index * strike_step_ms` is the THROW: when this
		// strike left, in roll order (4.48). They add, they never substitute.
		//
		// CLAMPED TO THE WIRE FIELD, which is why this is a function rather than a `+`. Each term alone is
		// clamped at load, but a legal step multiplied by a legal roll index can still exceed a u16 - a long
		// volley reaches the ceiling where a scatter alone never could - and past it two strikes collapse onto
		// one offset, so `clamped` is set and the caller says so in the resolution record. PURE and static:
		// the ceiling is the half of this that cannot be seen in play, so the self-test drives it directly.
		[[nodiscard]] static int strike_beat_offset_ms(int ramped_ms, int roll_index, int strike_step_ms,
		                                              bool& clamped);
		// The 1999 corridor: walk the Bresenham line from the caster for steps line_start_tiles ..
		// line_length_tiles, covering line_width_tiles as a PLUS at each step, and stop once a step lands
		// within one tile of the aim point. Consecutive steps overlap, so an entity in the corridor really is
		// rolled more than once - that is the mechanic, not a bug.
		//
		// `splash_radius` IS spell_outcomes.radius, honoured on a corridor since 2026-09-07 (it was read by
		// nothing here before, which is the whole of the "Blizzard has no splash damage" report). Each step
		// additionally carries a SQUARE of that half-extent, UNIONED with the plus rather than pushed on top
		// of it - within one step no tile is ever emitted twice, because a corridor's duplicates are applied
		// and not de-duplicated. 0 reproduces the previous tiles in the previous order exactly. The loader
		// bounds it (max_line_splash_radius); this only guards a negative.
		//
		// PURE, and static since the splash arrived: it reads nothing but its arguments, and the self-test
		// drives it directly rather than standing up a world to ask what shape a corridor is.
		//
		// AND THE LINE IS THE DIRECT DAMAGE (user, 2026-09-07): `sources` marks the STEP TILE of each step as
		// the impact and everything else the step paints - the other eight tiles of its square, and the plus's
		// arms - as splash. It is recorded here because the union is lossy: one step's tile sits inside the
		// next step's square, so no later pass can tell a spine tile from a splashed one.
		static void collect_line_tiles(int from_x, int from_y, int to_x, int to_y,
		                               const spell_definition& spell, int splash_radius,
		                               std::vector<hb::shared::game::tile_coord>& tiles,
		                               std::vector<tile_source>& sources);
		// Roll one outcome's payload for this caster: the flat range, then hb::shared::game::scaled_magnitude - the
		// caster's scale_stat above scale_floor, and the bonus AFTER the scaling. Only the dice are here; everything
		// after them is shared with the client's tooltip, so the two cannot disagree (spells.md 4.74).
		[[nodiscard]] int roll_outcome_magnitude(const spell_outcome_def& outcome, const stat_block& caster);
		// One outcome row's magnitude as the shared formula takes it: the unit a spell cache row carries per band.
		[[nodiscard]] static hb::shared::game::magnitude_band magnitude_band_of(const spell_outcome_def& outcome);
		// EVERYTHING roll_outcome_magnitude DOES AFTER THE DICE, for one given roll. PURE and static, so
		// self_test_outcome_magnitude_scaling can drive every roll of a band and compare it with the band a client
		// computes from the cache row.
		[[nodiscard]] static int scaled_outcome_roll(const spell_outcome_def& outcome, const stat_block& caster,
		                                             int rolled);
		// The entered player / live creature standing on this tile, or nullptr. The resolver's counterpart to
		// tile_occupied, which answers only whether a tile is taken.
		[[nodiscard]] client_session* player_at(const std::string& map_name, int x, int y);
		[[nodiscard]] npc* npc_at(const std::string& map_name, int x, int y);
		// Broadcast a spell_hit to every entered client that already knows the CASTER or the TARGET (plus
		// those two themselves). A union of two streamed sets, exactly like broadcast_attack, and for the same
		// reason: a geometric test can address an observer that was never told about one of the two entities.
		void broadcast_spell_hit(const hb::shared::net::spell_hit& event);
		// --- A RESISTED NON-DAMAGE OUTCOME SAYS SO (user, 2026-09-08: *"But it should say resisted"*) ---
		//
		// The per-target chance roll (spell_outcomes.chance_pct) is shared by EVERY outcome kind, but until
		// now only `damage` reached a spell_hit - so a resisted Scan, heal, status, restore, drain, teleport,
		// durability hit or item grant produced a line in the server log and NOTHING AT ALL on any screen. The
		// user cast Scan twice, resisted twice, and could not tell a working spell from a broken one.
		//
		// It reuses `spell_hit_result::resisted`, which already exists, already rides the wire and is already
		// rendered by the client as the word "Resisted" over the target's head - so this is one call at each
		// silent branch and NO wire change. The client's own readout rule (in_game_screen: show_number =
		// local_is_involved) is what keeps a bystander from learning that somebody scanned somebody, so the
		// broadcast can be the same broadcast every other resist uses rather than a caster-only special case.
		//
		// amount 0 and killed 0 are the honest values: nothing was applied and nothing died. `splash` is taken
		// from the application because a splash tile can resist exactly as a direct one can.
		void announce_resisted(std::uint32_t cast_id, std::uint32_t caster_id, std::uint32_t target_id,
		                       int spell_id, int element, bool direct);
		// --- THE SAME SILENCE, THE OTHER CAUSE: A RIDER THE VICTIM'S WARD STOPPED (user, 2026-09-08) ---
		//
		// A status rider refused because the victim is fully protected against the aspect is NOT a resist and
		// must not say so. A resist is luck - the chance roll went against the caster and the same cast on the
		// same target could land next second; an immunity is a STATE the victim is holding, and telling them
		// "resisted" invites them to try again at exactly the thing that cannot work. The damage outcome has
		// drawn that distinction since the aura wave (spell_hit_result::immune); the status branches did not
		// exist on this axis at all until the poison-cloud bug (see protection_blocks_status).
		//
		// SAME SHAPE, SAME WIRE, SAME CLIENT WORD as announce_resisted - both forward to announce_no_payload
		// below, so there is exactly one place that decides what a payloadless spell_hit looks like.
		void announce_immune(std::uint32_t cast_id, std::uint32_t caster_id, std::uint32_t target_id,
		                     int spell_id, int element, bool direct);
		// THE ONE BODY BEHIND BOTH ANNOUNCEMENTS. Every field but `result` is identical between a resist and an
		// immunity - amount 0, killed 0, splash from the application - so the two differ by one enum value and
		// share everything else rather than being two hand-kept copies that can drift apart.
		void announce_no_payload(hb::shared::game::spell_hit_result result, std::uint32_t cast_id,
		                         std::uint32_t caster_id, std::uint32_t target_id, int spell_id, int element,
		                         bool direct);
		// THE spell_hit A PERIODIC STATUS TICK SENDS. Split out of tick_status_effects and made STATIC because
		// three of its fields - cast_id, spell_id, element - are questions a tick genuinely has no answer to,
		// and a deliberate 0 is indistinguishable from a forgotten one unless something pins it:
		// self_test_status_tick_readout does. `applied` is the health actually taken (never the roll), and
		// status_tick_announcement calls this only when that is above zero, so a floored tick draws nothing at all.
		[[nodiscard]] static hb::shared::net::spell_hit make_status_tick_hit(std::uint32_t victim_id,
		                                                                     std::uint32_t source_id,
		                                                                     int applied, bool killed);

		// WHETHER A TICK SAYS ANYTHING AT ALL: nothing when it took no health, make_status_tick_hit when it did. PURE
		// and static, and the sweep calls nothing else to announce a tick - so self_test_status_tick_sweep_rules pins
		// the rule the sweep runs: a tick at the damage floor pays 0 and draws nothing over anybody's head.
		[[nodiscard]] static std::optional<hb::shared::net::spell_hit> status_tick_announcement(
			std::uint32_t victim_id, std::uint32_t source_id, int applied, bool killed);
		// WHAT A TICK OF `amount` TAKES from a body at `current_hp` under a status whose damage_floor_hp is
		// `floor_hp`: all of it at floor 0 (burn - its ticks kill), and never past the floor above 0 (poison's 1,
		// which never kills). `amount` is already what the victim's wards left of the roll. PURE and static, for the
		// same test.
		[[nodiscard]] static int status_tick_payable(int amount, int floor_hp, int current_hp);
		// HAS THIS PERIODIC STATUS COME DUE? Advances its clock when it has. Handed the status and the time and
		// NOTHING about who carries it, so no answer here can depend on whether the carrier is moving.
		[[nodiscard]] static bool status_tick_comes_due(active_status& live, double now);
		// DOES THIS CREATURE'S STATUS LIST TICK THIS SWEEP? Alive is the whole answer. It is a function rather than an
		// inline `if (dead)` because the user reported that a chasing NPC's poison stopped, and the live log showed
		// the ticks never had - they paid 0 at poison's 1-hp floor. The sweep has no movement gate, and
		// self_test_status_tick_sweep_rules pins a chasing, mid-step creature here so that nothing ever adds one.
		[[nodiscard]] static bool creature_takes_status_ticks(const npc& subject);
		// THE PLAYER'S TWIN (spells.md 4.79): alive is the whole answer here too. Needed once a status could outlive its
		// carrier's death - a corpse holding a surviving periodic status would otherwise be struck at 0 hp, which
		// apply_health_delta reads as a second kill. Neither gate stops the sweep walking the list: a corpse's survivors
		// keep their clocks and expire on them, and only the ticks are refused.
		[[nodiscard]] static bool player_takes_status_ticks(const client_session& session);

		// --- statuses (.claude/design/plans/spell_effects.md sect. 7) ---
		// Apply one status to a list, honouring its exclusive_group and its reapply_policy (refuse / refresh /
		// overwrite / stack / strongest). Returns whether the list actually CHANGED, so the caller only broadcasts when
		// something moved - a refused reapply is silent by design.
		bool apply_status(std::vector<active_status>& statuses, const status_effect_definition& status,
		                  int magnitude, int duration_ms, int tick_ms, const status_source& source, double now);
		// WHERE A STATUS A CAST APPLIES CAME FROM, and where one a FIELD'S TICK applies did (spells.md 4.74). PURE
		// and static - self_test_status_chain_of_command drives both - and the two resolvers build what they hand
		// apply_status with nothing else, so the chain the test walks is the chain the world records.
		//
		// A FIELD'S STATUS NAMES THE FIELD'S CASTER: the field is the applicator and the caster is the author, and
		// the caster's client draws every tick by that id. The field, its placing cast and the spell ride beside it.
		[[nodiscard]] static status_source cast_status_source(const pending_cast& pending);
		[[nodiscard]] static status_source field_status_source(const ground_field& field);
		// The chain as the log prints it - "caster 5 spell 37 cast 12 field 3", every link always present and 0
		// meaning none - so one pattern finds a status's whole provenance on any apply or tick line.
		[[nodiscard]] static std::string describe_status_source(const status_source& source);
		// A TICK INTERVAL IN THE TWO UNITS IT LIVES IN (spells.md 4.78): the integer milliseconds a row authors and the
		// world-loop seconds a live status counts in. apply_status converts one way and build_status_effects the other,
		// and the pair must be exact inverses on every authored value or the wire would state a tick the row never said.
		// Both read 0 as not periodic. PURE and static so self_test_status_effects_wire sweeps the round trip.
		[[nodiscard]] static double status_tick_seconds_of(int tick_ms);
		[[nodiscard]] static std::uint32_t status_tick_wire_ms(double tick_seconds);
		// THE BEAT'S GRAZE: a roll scaled by the share of the body on the struck tile, rounded to nearest with NO floor -
		// a sliver of a small roll honestly pays 0. The one arithmetic the beat resolver's paid lambda runs, PURE and
		// static so self_test_status_magnitude_floor can show the 0 the floor below exists for.
		[[nodiscard]] static int graze_paid(int rolled, double share);
		// WHAT A STATUS'S MAGNITUDE LANDS AT (spells.md 4.78; the SQL agent's finding, 2026-09-10): a row that authors one
		// (authored_max above 0) never lands below status_tick_roll_min, whatever the graze left, and a row that authors
		// none lands at 0. Both resolvers call it before apply_status. PURE and static for the same test.
		[[nodiscard]] static int landed_status_magnitude(int authored_max, int scaled);
		// AN OVERWRITE REAPPLY, exactly as apply_status performs one: the arrival's magnitude, clock, cadence and
		// provenance replace the live instance's, and its stacks stay. PURE and static so self_test_status_magnitude_floor
		// lands a sliver on a live poison through the step that actually does it.
		static void overwrite_active_status(active_status& live, int magnitude, double expires_at, double tick_seconds,
		                                    const status_source& source, double now);
		// A STRONGEST REAPPLY (spells.md 4.81; user, 2026-09-10: "Keep the strongest and the longest"): the live instance
		// keeps the HIGHER magnitude and the LATER expiry, each decided on its own, so a re-cast only ever worsens the
		// status for its carrier. Whichever application supplies the magnitude kept - the arrival, on a tie - supplies the
		// source and the tick interval with it, and an arrival never pushes back a tick the live instance already has due.
		// Stacks stay. Returns whether anything moved. PURE and static so self_test_status_reapply_strongest drives it.
		[[nodiscard]] static bool strongest_active_status(active_status& live, int magnitude, double expires_at,
		                                                  double tick_seconds, const status_source& source, double now);
		// WHAT A REAPPLY DOES TO THE INSTANCE ALREADY CARRIED, by the status's reapply_policy: apply_status's whole
		// already-carried branch, moved out so the self-test drives the dispatch and not only its steps. A code the enum
		// does not name is refused and logged, asked of the integer before any cast. Returns whether anything moved.
		[[nodiscard]] static bool reapply_active_status(active_status& live, const status_effect_definition& status,
		                                                int magnitude, double expires_at, double tick_seconds,
		                                                const status_source& source, double now);
		// A NEWLY LANDED STATUS, exactly as apply_status adds one: the step that copies the provenance onto the live
		// instance. PURE and static for the chain-of-command test.
		[[nodiscard]] static active_status fresh_active_status(int status_effect_id, int magnitude, double expires_at,
		                                                       double tick_seconds, const status_source& source,
		                                                       double now);
		// The live status ALREADY HOLDING this status's exclusive slot, or nullptr. A rival is a DIFFERENT
		// status sharing the same non-zero exclusive_group - never the status itself, whose re-application is
		// reapply_policy's business and not this one's (spells.md 4.46). One authority for the question, read
		// by both halves of the rule: the cast gate that refuses before the mana, and apply_status, which is
		// where the rule is actually enforced whatever route reached it.
		[[nodiscard]] const status_effect_definition* live_exclusive_rival(
			const std::vector<active_status>& statuses, const status_effect_definition& status) const;
		// THE CAST GATE for 4.46's "one protection at a time". True when every entity this cast's
		// exclusive-group statuses could reach is already holding that slot, so the cast has nothing to add
		// and would only downgrade a live ward. Fills `why` with the blocking pair for the caller's log line.
		//
		// Deliberately NOT a general "would this cast do anything" test: it judges only outcomes whose
		// footprint is a single determinate tile, and it never refuses a cast that would ward somebody new.
		//
		// `safe_attack` is the caster's safe attack mode as this release carries it (spells.md 4.58). It is a
		// parameter rather than something read from the session because this gate has to answer the question
		// apply_spell_beat will answer LATER, under the mode the release was made with.
		[[nodiscard]] bool exclusive_ward_blocked(client_session& caster, const spell_definition& spell,
		                                          int aim_x, int aim_y, bool safe_attack, double now,
		                                          std::string& why);
		// Build the entity_status_effects message for one entity's live set (the COMPLETE set, never a delta).
		// Split out of broadcast_status_effects because stream_to needs the SAME message addressed to ONE
		// observer: a broadcast fires only when the set CHANGES, so without this an observer who walks into
		// range twenty seconds into a sixty-second shield would see nothing at all until it expired. Each entry
		// carries the live magnitude and the tick interval in whole milliseconds (spells.md 4.78).
		[[nodiscard]] static hb::shared::net::entity_status_effects build_status_effects(
			std::uint32_t object_id, const std::vector<active_status>& statuses, double now);
		// Tell every observer that knows this entity what is on it NOW - the COMPLETE current set, never a
		// delta. An empty list is how an expiry is announced; the client replaces its view wholesale.
		void broadcast_status_effects(std::uint32_t object_id, const std::vector<active_status>& statuses,
		                              double now);
		// The one per-tick status sweep: fire any due periodic tick, drop anything expired, and broadcast the
		// change. Walks only entities that HAVE a status, so it costs nothing in the common case.
		void tick_status_effects(double now);

		// --- what a status DOES to a number (.claude/design/plans/spells.md 4.39) ---
		// The two reads below are the first on this server: until them, a status could gate an ACTION
		// (gates_of) and nothing else. They compose differently and the difference is deliberate.
		//
		// The flat defence a set of statuses adds, SUMMED - same unit as items.defense, so it goes into
		// mitigated_damage() beside the worn total and needs no formula of its own. Two shields stack.
		[[nodiscard]] int status_defense_bonus(const std::vector<active_status>& statuses) const;
		// Does any status in this set scramble chat (status_effects.jumbles_chat; Confuse Language #42)? A
		// plain OR, so it is asked of the SPEAKER once per line and of each LISTENER once per delivery.
		//
		// ITS OWN QUERY RATHER THAN A status_gates FIELD, and that is deliberate: gates_of() walks the vector
		// and folds six things, and chat delivery wants exactly one of them for two different entities on a
		// path that has nothing else to do with actions. The four gate flags are asked together at an action;
		// this is asked alone at a message.
		[[nodiscard]] bool status_jumbles_chat(const std::vector<active_status>& statuses) const;
		// The scale a set of statuses puts on an incoming damage pass of ONE aspect: 1.0 changes nothing, 0.5
		// halves the hit, 0.0 is immunity. THE RETURN DID NOT CHANGE MEANING when the protection column
		// inverted in world.db 0078 - it is still simply what the rolled damage is multiplied by - only its
		// source did. Each live status contributes the fraction its modifier for this aspect LETS THROUGH,
		// (100 - protection) / 100, and a status with no entry for the aspect contributes nothing at all.
		//
		// A PASS CARRYING SEVERAL ASPECTS asks once per aspect and multiplies the answers (a bow shot is
		// {physical, arrow}); see shared/game/damage.h for why a pass carries a set and why an ELEMENTAL
		// pairing is a second pass rather than a third aspect. THAT IS WHAT THE aspect_set OVERLOAD BELOW
		// DOES, and it is one walk rather than N: a modifier row keys on exactly ONE aspect, so a row can
		// match at most one member of the set and folding every matching row in a single pass is the same
		// product, in the same order-independent way, as asking once per aspect. The single-aspect form is
		// the same call with a one-member set and is what the three melee sites use.
		//
		// PROTECTIONS COMPOSE BY MULTIPLYING WHAT THEY LET THROUGH, and adding them was considered and
		// rejected. Two 60s ADDED give 120 - immune, and then some, from two rows neither of which was meant
		// to be immunity. MULTIPLIED they leave 0.4 * 0.4 = 16% of the hit, which reads as 84% protected: each
		// protection takes its share of what the one before it left, so the product cannot leave 0..1 however
		// many are piled on. TOTAL IMMUNITY IS THEREFORE ONLY EVER REACHED BY A ROW THAT AUTHORS 100, never by
		// stacking, and that is the property worth keeping - immunity is a decision, not an arithmetic
		// accident. It is also the identical arithmetic to what this did before the inversion (the old code
		// multiplied taken/100, and taken IS 100 - protection), so not one live damage number moves.
		//
		// The four wards share exclusive_group 1, so two magic protections cannot co-exist TODAY - but 4.50
		// adds more statuses and this rule deliberately does not depend on that staying true.
		[[nodiscard]] double status_protection_scale(const std::vector<active_status>& statuses,
		                                             const hb::shared::game::aspect_set& carried) const;
		// THE SAME WALK OVER AN EXPLICIT CATALOG, static - the member above is exactly this with m_spells. It
		// exists so self_test_damage_type_model can drive the REAL walk over the SHIPPED statuses and every
		// shipped spell's set without standing up a world, which is the only way "no damage number moved" can be
		// asserted rather than restated.
		//
		// THERE IS NO ONE-TYPE FORM ANY MORE, and that is deliberate (spells.md 4.73b). It built a single-member
		// set from a bare code, which was harmless while every rule keyed on the code a call site named. Under
		// the model a bare code carries no closure: a swing handed `melee` alone matches no Berserk row (keyed on
		// `physical`), and a tick handed `magic` alone matches no Magic Protection (keyed on `elemental`). Every
		// caller passes a set - melee_pass_aspects(), magic_pass_aspects(), or a spell's own closure.
		[[nodiscard]] static double catalog_protection_scale(const spell_service& catalog,
		                                                     const std::vector<active_status>& statuses,
		                                                     const hb::shared::game::aspect_set& carried);
		// Fold one authored protection percentage into the running remainder. PURE and static, so the
		// composition rule above - multiplied remainders, immunity reachable only by an authored 100 - is
		// checkable without a world (self_test_status_immunity_gate drives it). The mirror of
		// fold_damage_output_factor on the other column, and clamped per row for the reason
		// status_protection_scale states: a row the catalog somehow admitted out of range must not be able to
		// make a remainder negative and flip the sign of a hit.
		[[nodiscard]] static double fold_protection_scale(double running, int protection_pct);
		// --- DOES A WARD THIS STRONG STOP A STATUS RIDER? PURE, static, and deliberately narrow ---
		//
		// TRUE AT FULL IMMUNITY AND NOWHERE ELSE. This is the boundary the status branches were missing until
		// the poison-cloud bug (user, 2026-09-08): standing in a Poison Cloud under Absolute Magic Protection
		// logged `damage ... x0.00 paid 0 IMMUNE` on ordinal 1 and then APPLIED the poison rider on ordinal 2,
		// once every second - so the damage was correctly blocked, the poison drained 102 hp, and because the
		// field re-applied the status every tick it could never expire either. Both resolvers had the identical
		// gap, so the same rider landed off Blizzard, Mass Fire Strike, Meteor Strike and all five electrocuted
		// spells on a target that had just taken exactly nothing.
		//
		// PARTIAL PROTECTION IS UNCHANGED AND THAT IS THE WHOLE DESIGN. A status cannot be scaled - there is no
		// such thing as being 50% poisoned - so letting 50% Magic Protection halve a rider's CHANCE would be
		// inventing a mechanic no row asked for, and halving its duration would be the same invention wearing a
		// different hat. The existing rule stands: a magnitude is a quantity and is grazed and scaled; whether
		// a status LANDS is not a quantity of anything. What that rule never considered is the END of the
		// range - at a remainder of zero the spell did not touch this target at all, and a spell that did
		// nothing cannot leave a rider behind. So this asks one question about one point, not about the curve.
		//
		// `<=` RATHER THAN `== 0.0`, and not out of float superstition: the remainder is a product of clamped
		// per-row factors and cannot legitimately go below zero, so a value that IS below zero means something
		// upstream is already wrong - and "stop the rider" is the safe answer to that, where letting it through
		// on a technicality is not. It is also the exact test the damage outcome has always used for `immune`,
		// so the two branches cannot disagree about what immunity is.
		//
		// IT ASKS ABOUT THE REMAINDER AND NOTHING ELSE, and the second term lives at the call sites: a rider is
		// stopped only where it is ALSO an affliction (outcome_harms_subject). That term is deliberately not
		// folded in here, because "does this outcome hurt its subject" already has exactly one answer in this
		// server and a copy of it inside a protection helper is how two answers begin. A ward that refused a
		// BOON would be this same bug pointing the other way, and it is not hypothetical:
		// `absolute_magic_protection` is itself a positive rider and the only seeded row authoring 100 on
		// `magic`, so a remainder-only gate would stop the ward from ever being refreshed.
		[[nodiscard]] static bool protection_blocks_status(double protection_scale);
		// --- AND THE OTHER HALF OF THE SAME RULE: A QUANTITY IS SCALED, NOT GATED (spells.md 4.68) ---
		//
		// THE ONE PLACE A PROTECTION REMAINDER MEETS A NUMBER. Round to nearest, halves away from zero, no
		// floor. It existed as the identical hand-written expression at the beat resolver's damage case and the
		// field tick's, and 4.68 needed a third at the periodic status tick - so it is a static instead, because
		// three copies of a rounding rule is how a ward starts rounding poison differently from fire.
		//
		// THE CONTRAST WITH protection_blocks_status ABOVE IS THE DESIGN, not an inconsistency (user,
		// 2026-09-08). A status is a STATE and cannot be 50% applied, so the rider question is a boundary test
		// at exactly zero. A tick is a QUANTITY, so it scales like every other quantity - and total immunity
		// then falls out of the general rule at a remainder of 0.0 rather than being bolted on beside it, which
		// is why 4.68 is deliberately NOT a `<= 0` gate on the tick.
		//
		// NO FLOOR IS LOAD-BEARING: a floor of 1 would leak damage through an absolute ward, and absoluteness is
		// the one thing magic_protection_pct_immune exists to express.
		[[nodiscard]] static int protection_scaled_damage(int amount, double protection_scale);

		// THE OTHER DIRECTION, AND IT IS BERSERK (spells.md 4.50 item 18). status_protection_scale asks what a
		// pass arriving AT this entity is reduced to; this asks what a pass this entity DEALS is scaled by.
		// Same table, same key, opposite column: status_effect_damage_modifiers.damage_modifier_factor, a
		// FACTOR where 1.0 is unchanged, above is harder and 0.0 deals nothing.
		//
		// IT WAS A DECLARED FORWARD SLOT UNTIL NOW - loaded, range-checked and read by nothing - and it is the
		// column Berserk turns live. A row on `physical` raises melee and touches no spell; a row on `elemental`
		// would raise every damaging spell and touch no swing. That split is the whole reason the user's "a
		// power up support spell for melee players" needs no melee-only code: the TYPE decides, and the three
		// melee sites carry melee_pass_aspects(), {melee, physical} (shared/game/damage.h).
		//
		// A PRODUCT, exactly like the speed factor and for the same reason - two boons compound rather than
		// one winning - and unlike defense_bonus, which sums because it is a quantity in armour's own unit.
		// Nothing composes today (Berserk is one status and cannot stack with itself), and that is a reason
		// to keep the rule simple rather than a reason to special-case it.
		//
		// EVERY CALLER PASSES A SET (world.db 0112): a swing its melee closure, a cast its spell's closure. THAT
		// DOES NOT LET BERSERK REACH A SPELL: its row keys on `physical`, no seeded spell declares `physical` or
		// anything under it, and the loader refuses a declaration that would - so a cast's set never contains it
		// (self_test_damage_type_model asserts that negative over every spell, because widening a key is exactly
		// the change that could break it).
		[[nodiscard]] double status_damage_output_scale(const std::vector<active_status>& statuses,
		                                                const hb::shared::game::aspect_set& carried) const;
		// The same walk over an explicit catalog, static, for the reason catalog_protection_scale gives - and
		// with no one-type form either, for the same reason.
		[[nodiscard]] static double catalog_damage_output_scale(const spell_service& catalog,
		                                                        const std::vector<active_status>& statuses,
		                                                        const hb::shared::game::aspect_set& carried);
		// Fold one authored damage factor into the running product. PURE, so the composition is checkable
		// without a world. NOTHING IS CLAMPED HERE: a row may author whatever world.db's CHECK (>= 0) admits,
		// and unlike speed there is no composed floor at all - damage has a genuine meaning at zero ("deals
		// nothing") and no division waiting downstream, so there is nothing to defend against.
		[[nodiscard]] static double fold_damage_output_factor(double running, double authored);
		// Apply a composed output factor to a rolled amount. PURE. Rounded to nearest and NOT floored at 1:
		// the mitigation floor is the DEFENDER'S rule (a swing always lands) and belongs to mitigated_damage,
		// which every melee site still calls afterwards. Putting a second floor here would mean a status
		// authoring 0.0 - "deals nothing" - still dealt 1, which is the one thing that value exists to say.
		[[nodiscard]] static int scale_damage_output(int raw, double factor);

		// --- a status that ENDS BECAUSE OF SOMETHING THAT HAPPENED TO OR BY ITS CARRIER ---
		//
		// THREE CAUSES, ONE MECHANISM, THREE COLUMNS (world.db 0096 breaks_on_damage; 0104 breaks_on_cast and
		// breaks_on_attack). None of them is a GATE: the carrier is never stopped from doing anything, they
		// simply lose the status by doing it. That is why none appears in status_gates, and why each is read
		// at the one site where the thing it names actually happens.
		//
		// AUTHORED PER STATUS AND NOT PER SPELL. Invisibility seeds all three, but a status is free to carry
		// any subset - a ward that survives your own blade but not a blow, a concealment that survives a cast
		// - and each of those is a seeded row rather than a code change. That was the whole point of shaping
		// Invisibility's two new conditions as columns rather than as an `if (status_id == invisible)`.
		// ALL THREE FIRE AT THE MOMENT THE WORLD CAN SEE THE ACT, which is the principle that keeps the family
		// coherent and is worth stating because two of them fire before their act has finished. `attack` fires
		// when the swing is COMMITTED, not when a blow lands - a peace-stance swing breaks it and deals
		// nothing. `cast` fires when the INCANTATION STARTS, not when the cast is spent - arming already draws
		// a rune circle and the spell's name for every observer (decision 4.35), so an armed-then-cancelled
		// cast breaks it and nothing was ever cast. Only `damage` names a completed event, because being hit
		// has no earlier visible moment to name.
		enum class status_break_cause : std::uint8_t
		{
			damage, // the carrier took a harmful blow   (breaks_on_damage)
			cast,   // the carrier began an incantation  (breaks_on_cast)
			attack, // the carrier committed an attack   (breaks_on_attack)
		};
		// WHICH COLUMN A CAUSE READS. PURE and static so self_test_action_break_rules can drive the whole
		// 3x3 grid without a world, and that grid is the point: three causes and three columns is exactly the
		// shape a copy-paste wires to the wrong one, and a concealment that broke on the wrong action would
		// read in play as "invisibility is flaky" rather than as a bug. An unknown cause reads FALSE - it
		// breaks nothing - because a new cause must fail toward leaving statuses alone.
		[[nodiscard]] static bool status_breaks_on(const status_effect_definition& definition,
		                                           status_break_cause cause);
		// Drop every live status whose catalog row carries the column this cause reads. Returns whether the
		// list CHANGED, so the caller broadcasts only when something moved - and the caller must broadcast
		// through broadcast_status_effects rather than build the message itself, because that is where the
		// concealment reconcile hangs (an entity whose invisibility just broke has to be re-streamed to its
		// enemies in the same beat, or it stays unseen with no status left to explain why).
		//
		// A STATUS WHOSE CATALOG ROW WENT AWAY IS LEFT ALONE, matching every other walk over a live list:
		// guessing that an unknown row was breakable would delete a status on a content edit.
		bool break_statuses_for(std::vector<active_status>& statuses, status_break_cause cause) const;
		// THE DAMAGE CAUSE, which keeps its own entry point because it is the one with a rule in front of it.
		// Called from BOTH apply_health_delta overloads, on the harmful branch and nowhere else: that is the
		// single funnel every blow in the world already passes through (a claw, a blade, a spell outcome, a
		// status tick, the debug kill), which is the same argument that put the cast-cancel there rather than
		// a hook per damage site (spells.md 4.35a2).
		//
		// IT IS DELIBERATELY BLIND TO WHO DEALT THE BLOW, and that is the one thing about it that must not be
		// "tidied" into agreement with its neighbours. Standing in your own poison cloud IS taking damage, so
		// it breaks a concealment exactly as an enemy's arrow does. The self-damage guard three blocks below
		// it in apply_health_delta - the one that keeps a caster out of their own PvP record and keeps their
		// summons off them - answers the opposite question and must never be extended over this call.
		bool break_statuses_on_damage(std::vector<active_status>& statuses, int delta) const;
		// THE RULE ITSELF, pure: does THIS health delta break a status carrying breaks_on_damage? Only a
		// NEGATIVE delta does. A heal leaves a hold alone, and so does a delta of ZERO - a peace-stance swing
		// and a swing inside a no-damage zone both announce a motion and land nothing, so neither is the
		// "released by damage" the spec means. Byte-for-byte the same three-way reading the cast cancel
		// already uses one line above it, and it is pinned here because the zero case is invisible in play:
		// a hold that popped on a harmless swing looks exactly like a hold that expired early.
		[[nodiscard]] static bool damage_breaks_status(int delta, bool breaks_on_damage);
		// Break every status the CAST cause reads, and answer whether anything went. Called from exactly one
		// place: the point in handle_spell_arm where the WIND-UP starts - below all five aimless gates, so a
		// refused arm breaks nothing, and above the spell_cast_begin broadcast, so the caster is re-streamed
		// to their enemies before those enemies are handed a rune circle.
		//
		// IT IS THE ARM AND NOT THE SPEND (user, 2026-09-08), which is the one thing about this call that must
		// not be "corrected" back toward its name. The column reads as though it wanted the release path; the
		// incantation is what observers actually SEE, so an armed-then-cancelled cast breaks the status and
		// nothing was cast at all. Everything downstream of the arm - a cancel, a release refused at an aim
		// gate, a fizzle, a resist - happens to a caster who has already been seen starting.
		bool break_statuses_on_cast(std::vector<active_status>& statuses) const;
		// Break every status the ATTACK cause reads. Called from exactly one place: the point in handle_attack
		// where the swing is committed (last_attack_seconds is stamped), below every validation gate, so a
		// refused swing breaks nothing and a peace-stance one - which still swings - breaks it.
		bool break_statuses_on_attack(std::vector<active_status>& statuses) const;

		// --- A STATUS THAT OUTLIVES ITS CARRIER'S DEATH (spells.md 4.79; world.db 0116) ---
		//
		// DEATH CLEARS EVERY STATUS, and the one exception is DATA: a row whose persists_through_death is 1 survives. It
		// is not a fourth break cause beside the three above - a death is not something the carrier does, or has done to
		// it, that a status reacts to; it is the end of every status, and the column is a row's way out of that.
		//
		// Does this catalog row survive its carrier's death? Only one that says so. An unknown row (nullptr) does NOT,
		// the opposite of break_statuses_for's reading, and both fail toward their column's zero. PURE and static so
		// self_test_death_sheds_statuses drives it.
		[[nodiscard]] static bool status_survives_death(const status_effect_definition* definition);
		// THE SHED ITSELF: drop every live status that does not survive death, keeping the survivors in their order,
		// and answer whether the list CHANGED - so the caller broadcasts only when something went, and does so through
		// broadcast_status_effects, where the concealment reconcile hangs. Called from exactly two places, kill_player
		// and kill_creature, which every death in the world reaches through apply_health_delta. STATIC, with the catalog
		// handed in as a lookup, so the self-test drives the function the kills call rather than a copy of it.
		[[nodiscard]] static bool shed_statuses_at_death(
			std::vector<active_status>& statuses,
			const std::function<const status_effect_definition*(int)>& status_of);

		// --- INDEFINITE STATUSES: expires_at 0.0 means "until something ends it" (user, 2026-09-08) ---
		//
		// HAS THIS STATUS RUN OUT? PURE and static. The naive `expires_at <= now` that stood in the sweep is
		// TRUE for an indefinite status on the very first tick after it lands, so an unbounded status did not
		// merely fail to work - it was applied, broadcast, and swept away within one poll, which on a client
		// looks like the spell doing nothing at all. That is the failure this function exists to make
		// impossible to write again, and it is why the sentinel is never compared inline anywhere.
		[[nodiscard]] static bool status_expired(double expires_at, double now);
		// DOES `candidate` OUTLAST `current`? PURE and static. The reapply policies that must never SHORTEN a
		// live status (refresh, stack) ask this instead of `>`, because the sentinel breaks the ordering: 0.0
		// compares below every real deadline while MEANING later than all of them. Without it, re-casting an
		// indefinite Invisibility on somebody who already had it would compare 0.0 > 0.0, answer no, and be a
		// harmless no-op by luck - while a TIMED reapply over an indefinite one would answer yes and quietly
		// put a sixty-second clock on a status that had none.
		[[nodiscard]] static bool expiry_outlasts(double candidate, double current);
		// The value that MEANS indefinite, named once so no site writes a bare 0.0 and no reader has to guess.
		static constexpr double status_indefinite_expiry = 0.0;

		// --- NPC dialogue (working/reference/historical/docs/plans/npc-dialogue.md) ---
		// Open an interaction: validate the target (a live, interactable creature on this map, relationship
		// not enemy, within npc_interaction_range_tiles), roll a greeting, set the session's conversation to
		// the offering menu, and reply npc_interact_open. Invalid requests are dropped silently (like combat).
		void handle_npc_interact(client_session& session, const hb::shared::net::npc_interact_request& request);
		// The player picked an offering button: only `talk` acts this slice (enter the tree at talk_node_id and
		// reply npc_talk_state); shop offerings arrive as shop_open_request instead (the client routes by
		// kind); quest rows are accepted-but-inert until their slices land.
		void handle_npc_offering(client_session& session, const hb::shared::net::npc_offering_request& request);
		// The player picked a choice in the current node: branch -> move to next_node_id + npc_talk_state;
		// close -> end the conversation.
		void handle_npc_choice(client_session& session, const hb::shared::net::npc_choice_request& request);
		// End the session's conversation (if any): clear the state - an open shop included - and, when notify
		// is true, tell the client (npc_interact_end). notify=false only when the client is already gone.
		void end_npc_interaction(client_session& session, bool notify);
		// The player pressed Leave/Escape (npc_leave_request): ends the conversation, telling the client, only
		// when the request names the NPC this session is talking to; anything else is ignored.
		void handle_npc_leave(client_session& session, const hb::shared::net::npc_leave_request& request);
		// Force-end every session's conversation with this creature (it died/despawned).
		void end_npc_interactions_with(std::uint32_t npc_guid);
		// Whether the session still stands within conversation range of its NPC; called after each accepted
		// move so walking away ends the conversation like the plan demands.
		void enforce_npc_interaction_range(client_session& session);

		// --- shops (.claude/design/plans/completed/shop-dialog.md) ---
		// The player picked a Shop offering inside an open interaction: validate exactly like a talk offering
		// (same NPC, offering owned by it, kind shop), resolve shop_id -> the shop, and reply shop_open with
		// the capability flags + buyable stock + the character's buy-back pool. Sets session.shop_id.
		void handle_shop_open(client_session& session, const hb::shared::net::shop_open_request& request);
		// Buy N of a ware: the shop stocks it, it is buyable, the gold covers it, and the bag has room ->
		// debit gold, grant the items at full durability, snapshot the inventory.
		void handle_shop_buy(client_session& session, const hb::shared::net::shop_buy_request& request);
		// Sell an owned bag item: sellable (sell_price > 0, never currency) -> remove it, credit the gold,
		// track a buy-back row while the pool has room, audit-log, snapshot + shop_state.
		void handle_shop_sell(client_session& session, const hb::shared::net::shop_sell_request& request);
		// Buy a tracked sale back at the shared marked-up price: debit gold, re-grant the items, delete the
		// row, snapshot + shop_state.
		void handle_shop_buyback(client_session& session, const hb::shared::net::shop_buyback_request& request);
		// Repair one damaged owned item (or, with repair_all, every damaged one) at the shared cost formula:
		// the shop can_repair and the gold covers it -> restore durability, debit gold, snapshot.
		void handle_shop_repair(client_session& session, const hb::shared::net::shop_repair_request& request);
		// The shop every action must run against: the session has one open AND the player is still within
		// interaction range of its NPC (re-validated per action, as the plan demands). nullptr otherwise.
		[[nodiscard]] const shop_definition* validate_shop_action(client_session& session,
		                                                          std::uint32_t npc_guid);
		// The character's buy-back pool (newest first, capped at the shared pool max), as the wire rows.
		[[nodiscard]] std::vector<hb::shared::net::shop_sold_row> load_buyback_rows(
			const client_session& session);
		// Queue a shop_state carrying the current buy-back pool (after a sell / buy-back changed it).
		void send_shop_state(client_session& session);
		// The session's interaction partner, re-validated: alive, on the player's map and within
		// npc_interaction_range_tiles. When it is not, the interaction is ENDED (npc_interact_end) and nullptr
		// returned. The one copy of the rule the move-driven auto-end and every shop action share.
		[[nodiscard]] const npc* in_range_interaction_partner(client_session& session);

		// --- the Wizard Tower magic shop (.claude/design/plans/completed/magic-shop.md sect. 8) ---
		// The player picked a Spell Shop offering inside an open interaction: the offering is this NPC's and of
		// kind spell_shop, the player is in range, spell_shop_id names a loaded spell shop -> set session.spell_shop_id
		// (closing any item shop) and reply spell_shop_open. Invalid requests are dropped silently.
		void handle_spell_shop_open(client_session& session,
		                            const hb::shared::net::spell_shop_open_request& request);
		// The player asked to learn a spell: gather spell_learn_gate_input, answer the first refusal with
		// spell_learned, or grant the spell charging spells.learn_cost (inventory_update, then spell_learned).
		void handle_spell_learn(client_session& session, const hb::shared::net::spell_learn_request& request);
		// The spell shop a learn must run against: one is open with this NPC and the player is still in range
		// (re-validated per request, ending the interaction when not). nullptr otherwise.
		[[nodiscard]] const spell_shop_definition* validate_spell_shop_action(client_session& session,
		                                                                      std::uint32_t npc_guid);

		// --- gold + inventory mutation helpers (shared by the shop handlers) ---
		// The gold the character carries (the summed quantity of every currency stack in the bag).
		[[nodiscard]] std::int64_t player_gold(const client_session& session) const;
		// Remove `amount` gold from the character's bag stacks, in bag order. False (and untouched) when the
		// character cannot cover it. Plans, writes and applies through the three helpers below, not transacted.
		bool spend_gold(client_session& session, std::int64_t amount);
		// One currency stack a gold debit touches: what is LEFT of it afterwards (0 = spent, its row removed).
		struct gold_debit_step
		{
			std::uint64_t guid = 0;
			std::int64_t left = 0;
		};
		// Which stacks a debit of `amount` takes and what each keeps, in bag order, touching nothing. nullopt
		// when the character cannot cover it; empty for an amount <= 0.
		[[nodiscard]] std::optional<std::vector<gold_debit_step>> plan_gold_debit(const client_session& session,
		                                                                          std::int64_t amount) const;
		// Write a planned debit to player.db alone. Attempts every step; false when any write failed or touched
		// no row, so a transacted caller can roll the whole debit back.
		[[nodiscard]] bool write_gold_debit(const std::vector<gold_debit_step>& plan, hb::shared::util::unix_seconds now);
		// Apply a planned debit to the session's in-memory inventory (call only once it is persisted).
		void apply_gold_debit(client_session& session, const std::vector<gold_debit_step>& plan);
		// Add `amount` gold to the character's bag (merged into an existing stack, or minted).
		void grant_gold(client_session& session, std::int64_t amount);
		// Grant `quantity` of a definition into the bag at `durability` (merge stackables, mint the rest),
		// fanning fresh rows around the bag centre like a pickup. Returns the count actually granted (0 when
		// a mint failed); a partial grant still returns the landed count (the paid-for goods that fit are
		// kept, and the caller charges for exactly that many).
		int grant_item(client_session& session, const item_definition& def, int quantity, int durability);

		// --- durability (.claude/design/plans/completed/shop-dialog.md, phase 2a) ---
		// Wear one point off the attacker's equipped weapon after a landed hit (no-op bare-handed or on an
		// indestructible weapon). Breaking it (0) auto-unequips it.
		void apply_weapon_wear(client_session& session);
		// Wear one point off ONE random worn destructible piece after the player takes a hit.
		void apply_armor_wear(client_session& session);
		// Shared wear core: decrement by `amount`, persist, and - at 0 - break the item (auto-unequip +
		// notice + snapshot + observer re-skin).
		void wear_item(client_session& session, hb::shared::net::inventory_item& item, int amount);

		// --- chat (.claude/design/plans/completed/chat_system.md) ---
		// One line a player claims to have said: validate it (known channel, within the byte cap, non-empty
		// after trimming, printable ASCII only, and never faction from a traveler), spend a rate-limit token,
		// then broadcast it to everyone entitled to hear it - THE SPEAKER INCLUDED, because the client never
		// echoes its own line. Every failure DROPS the line, logs at debug, records it in the moderation log
		// and sends the speaker a chat_rejected saying which rule refused it.
		void handle_chat(client_session& session, const hb::shared::net::chat_send_request& request, double now);
		// Refuse one line: record it in the moderation log AND tell the speaker why. The two are one call so
		// that a rejection path added later cannot log the refusal and forget the notice - a refusal the
		// player cannot see is exactly the invisible failure this notice exists to end. `raw_text` is the
		// untrimmed line, which is what the log wants; the notice carries no text at all.
		void reject_chat(client_session& session, std::uint8_t channel, std::string_view raw_text,
		                 chat_reject_reason reason);
		// Route one validated line by its channel: say reaches every observer that already knows the speaker's
		// entity (plus the speaker), faction reaches the speaker's whole side plus every traveler, server-wide.
		// Returns how many players it actually reached (the moderation log's "recipients").
		[[nodiscard]] int broadcast_chat(const client_session& speaker, const hb::shared::net::chat_message& line);
		// SCRAMBLE ONE LINE BEYOND READING (Confuse Language #42; spells.md 4.50 item 22, world.db 0101).
		//
		// PURE AND SEEDED, so a self-test can pin it without a world, a session or the roller - and so the same
		// line jumbles the same way for every recipient of one broadcast, which is what lets the caller build
		// the scrambled copy ONCE instead of per listener.
		//
		// WHAT SURVIVES: the byte LENGTH and the SPACES, and nothing else. Word shape is deliberately kept so
		// the result still reads as somebody talking rather than as a transmission error - the user asked for
		// speech nobody can understand, not for the line to disappear. Every other byte becomes a lowercase
		// ASCII letter, which is total: there is no residual signal in a letter's identity, its case or its
		// punctuation. The 1999 handler kept spaces for the same reason (HGServer/Game.cpp:9730).
		//
		// LENGTH-PRESERVING IS ALSO A SAFETY PROPERTY: the line has already passed the byte cap and the
		// printable-ASCII check by the time it reaches here, and a same-length all-lowercase result cannot
		// fail either one afterwards.
		[[nodiscard]] static std::string jumble_chat_text(std::string_view text, std::uint32_t seed);
		// Refill this player's chat bucket for the elapsed time and take one token. False when the bucket is
		// empty, which is the rate-limit breach - the caller drops the line.
		[[nodiscard]] bool take_chat_token(client_session& session, double now);
		// Record one line in the moderation log (.claude/design/plans/completed/chat_system.md phase 8) - EVERY line, accepted
		// or refused, because a spam or abuse investigation wants to see what was throttled. `channel` is the
		// raw wire byte (so an unknown value is recorded as such) and `text` is RAW, exactly as it arrived.
		// recipients is 0 for a rejection. Buffered, never fsync'd, and its failure never affects delivery.
		void log_chat_line(const client_session& session, std::uint8_t channel, std::string_view text,
		                   chat_reject_reason reason, int recipients);

		[[nodiscard]] std::size_t population() const;

		// Force-push driver (.claude/design/plans/partial/cache-system.md, phase 4): re-read the world-enter cache resources from
		// world.db, and if any hash changed since the last check, push the fresh bytes (cache_update) to every
		// connected client so a live data edit (e.g. an item localization) applies without a relogin. Paced by
		// cache_recheck_interval_seconds. Chosen over a server console command because the dev servers run
		// headless under the supervisor (no interactive console).
		void recheck_cache(double now);

		// --- injected databases + services (owned by app.cpp; outlive this runtime) ---
		hb::shared::db::database& m_player;
		hb::shared::db::database& m_gamedata; // live runtime state: the persisted creature population
		hb::shared::db::database& m_world;    // static authoring db (map/creature/item defs + the localization cache)
		hb::shared::net::cache_service m_cache; // world-enter cache authority (loc_item/effect/map/creature)
		map_service& m_maps;
		creature_service& m_creatures; // static creature templates + spawn definitions
		item_service& m_items;         // static base item definitions (resolves item_id -> display_id at entry)
		dialogue_service& m_dialogue;  // static NPC dialogue definitions (offerings / greetings / talk tree)
		shop_service& m_shops;         // static shop definitions (capability flags + buyable listings)
		spell_service& m_spells;       // static spell catalog + outcome sets + the shared status catalog
		spell_shop_service& m_spell_shops; // static spell shop definitions + their spell listings
		sky_service& m_sky;            // the server-owned day-night clock + per-map weather simulation
		chat_log& m_chat_log;          // the JSONL moderation record; never read by the game, never sent to a player

		// --- tunable config, snapshotted at construction (worldserver.json) ---
		combat_config m_combat;        // tunable HP/MP/SP pool formulas, hand damage, regen, caps
		leveling_config m_leveling;    // the exp-curve shape + the curve/reward multipliers
		ground_item_config m_ground;   // ground-item + inventory tunables (per-tile cap, lifetime, owner window, cap)
		level_table m_levels;          // the per-level requirement table, built from m_leveling at construction

		// --- construction parameters kept for reference, and the preload -> enter-game handoff ---
		pending_entries m_pending;
		std::uint16_t m_interserver_port = 0;
		std::uint16_t m_game_port = 0;
		std::size_t m_max_players = 0;

		// --- durable id allocators (each has its own non-overlapping range; see the base constants above) ---
		std::uint32_t m_next_object_id = 1; // 0 = no object (players count up from 1)
		std::uint32_t m_next_creature_guid = creature_guid_base; // durable creature ids (own range)
		std::uint32_t m_next_ground_item_id = ground_item_id_base; // durable ground-item ids (own range)
		std::uint32_t m_next_cast_id = 1; // per-cast id tying a resolve and its hits together (0 = no cast)

		// --- the spell beat schedule in flight ---
		// casts that have fired and whose beats are still arriving (spells.md 4.4a). Short-lived - a schedule
		// spans at most the footprint's depth times the spell's own beat_step_ms - and self-retiring, so nothing
		// outside advance_pending_casts ever has to prune it.
		std::vector<pending_cast> m_pending_casts;

		// --- tick clock + the hitch report's per-phase timing ---
		// THE CURRENT TICK'S TIME, stamped once at the top of every loop iteration. Every simulation path takes
		// `now` as a parameter and that stays the rule - passing it is what makes a beat's time explicit and
		// testable. This exists for the one shape that cannot: stream_to, which is reached from a dozen
		// visibility call sites that carry no clock and have no reason to, and which now has to state how long
		// a status the observer is seeing for the first time has left to run.
		double m_now_seconds = 0.0;
		double m_last_despawn_seconds = 0.0; // monotonic time of the last ground-item despawn sweep
		double m_last_world_save_seconds = 0.0; // monotonic time of the last periodic world save
		double m_last_respawn_seconds = 0.0;    // monotonic time of the last respawn refill pass
		double m_last_sim_seconds = 0.0;        // monotonic time of the last simulation step (gated to tick_interval)
		double m_last_cache_recheck_seconds = 0.0; // monotonic time of the last cache SLICE (one resource of the
		                                           // force-push sweep; see cache_service::recheck_next)
		double m_last_clock_push_seconds = 0.0;    // monotonic time of the last world_clock broadcast
		// WHAT THE LAST TICK SPENT before it got round to servicing clients, per phase, in seconds. Written by
		// run() and read only by the hitch warning in service_clients, which reports them when the tick ran
		// long. They exist because the fault they were added for - a repeating stall that surfaced as spurious
		// movement rejections - could not be attributed from the log at all: every line in it was on time, and
		// only arithmetic across two of them showed that the loop's own clock had fallen behind. A phase that
		// did not run this tick reads 0.
		double m_phase_sim_seconds = 0.0;
		double m_phase_cache_seconds = 0.0;
		double m_phase_sky_seconds = 0.0;
		double m_phase_resolver_seconds = 0.0;

		// --- creature respawn + rng bookkeeping ---
		// per-spawn respawn countdown: spawn_id -> earliest time its next instance may roll (set when the spawn
		// is first noticed under its limit; absent = at limit / not counting down).
		std::unordered_map<int, double> m_spawn_respawn_time;
		hb::shared::util::rng m_roll; // the one creature rng: stat rolls, spawn tiles, wander goals + stays

		// --- network listeners + live entity populations ---
		hb::shared::net::tcp_listener m_interserver_listener;
		std::vector<hb::shared::net::connection> m_peers;
		hb::shared::net::tcp_listener m_game_listener;
		std::vector<client_session> m_clients;
		std::vector<npc> m_npcs;

		// --- ground items + ground fields (gamedata.ground_items; fields are in-memory only) ---
		std::vector<ground_item> m_ground_items; // live items lying on the world's tiles (gamedata.ground_items)
		// --- PERSISTENT GROUND FIELDS (ground_fields.md 3). Purely in memory - no gamedata table. ---
		std::vector<ground_field> m_ground_fields;
		std::vector<ground_field_cell> m_ground_field_cells;
		std::uint32_t m_next_field_id = ground_field_id_base;
		std::uint32_t m_next_field_cell_id = ground_field_cell_id_base;
		// ONE FIELD HITS ONE ENTITY AT MOST ONCE PER SWEEP (ground_fields.md 6c). Held as a member rather than
		// a local so the 20 Hz sweep does not allocate a hash set on every iteration; cleared at the TOP of
		// tick_ground_fields, which is what scopes it to one sweep. Keys are pack_field_hit_key(field, entity).
		//
		// IT IS THE ONLY CAP A FIELD HAS, and it is the STRADDLE cap: an entity mid-step is on two tiles at
		// once, so two cells of one wall would otherwise both find them. The three spells.max_hits_per_target_*
		// caps are CAST-scoped, live on pending_cast, and deliberately do NOT apply here - a field is the
		// object the cast left behind and it ticks thirty times.
		std::unordered_set<std::uint64_t> m_field_hits_this_sweep;
	};

} // namespace hb::server
