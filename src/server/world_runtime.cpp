#include "world_runtime.h"

#include "shared/game/dialogue.h"
#include "shared/game/item.h"
#include "shared/game/relationship.h"
#include "shared/game/shop.h"
#include "shared/game/spawn.h"
#include "shared/game/spell.h"
#include "shared/net/ports.h"
#include "shared/net/timing.h"
#include "shared/util/log.h"
#include "shared/util/precise_sleep.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <variant>

namespace hb::server
{

	namespace
	{

		// world tick cadence - the ~20 TPS reference point (.claude/design/decisions.md); scaffolding only. The SIMULATION
		// advances at this rate; network IO is polled far faster (network_poll_interval) so requests are received
		// + replied to promptly and a client's request only WAITS on the sim, never on the socket read.
		constexpr auto tick_interval = std::chrono::milliseconds(50);
		constexpr auto network_poll_interval = std::chrono::milliseconds(2);
		constexpr int max_accepts_per_tick = 8;

		// Ceiling on the delta handed to advance_entities() in one sim step. The animation clock is fed the REAL
		// elapsed time so the server walks the same milliseconds the client does (entity.h), and real elapsed can
		// be arbitrarily large after a debugger break, a machine sleep or a long stall - so it is clamped. One
		// second is ~20 nominal ticks and comfortably longer than the longest one-shot any kind owns (the player's
		// dying action is 640 ms), so nothing a clamp swallows can leave an action unfinished; it only stops a
		// multi-minute stall from being poured into the phase clock in a single call.
		constexpr double max_advance_step_seconds = 1.0;

		// How often the whole world's live state is flushed to the database (every entered player's position).
		// A safety net against crashes/power loss between the authoritative disconnect saves; 4 minutes keeps
		// the write load trivial while bounding how much progress a hard kill could lose.
		constexpr double world_save_interval_seconds = 240.0;

		// Anti-speedhack floor: the minimum real time between two accepted steps. Below the run cadence
		// (0.304 s/tile) with margin for network jitter, so legitimate walking/running passes and a client
		// stepping faster than humanly possible is rejected. (The original used a ~200 ms floor.)
		constexpr double min_move_interval_seconds = 0.18;

		// --- WHY THE FLOOR IS A BUDGET AND NOT A MINIMUM GAP (user report 2026-09-08) ---
		//
		// The floor's only measurement is when a step ARRIVES, and arrival time is a proxy for send time only
		// while jitter is small. It is not: a server hitch or a network stall holds two client steps back and
		// then delivers them together, and a plain "this step is less than the floor after the last one" test
		// reads that pair as a speedhack. The user hit exactly that while walking normally - five refusals in
		// 170 steps, every one of them inside the same ~0.5 s window of a repeating 5 s cadence, two of them
		// with a real gap of 36 ms and 79 ms after a stall that had just swallowed 700-900 ms.
		//
		// So the gap test is replaced by a token bucket: a step may run the budget at most this many steps
		// AHEAD of real time, and the budget refills at one second per second. The SUSTAINED rate is bounded
		// exactly as it was (one step per min_move_interval_seconds, forever), which is the whole anti-cheat
		// value of the gate; what changes is that a short arrival burst spends banked allowance instead of
		// being refused. Two steps is the smallest allowance that covers one dropped tick's worth of bunching
		// and still refuses a client that simply floods steps.
		constexpr double move_burst_steps = 2.0;

		// A tick whose work pushed `service_clients` this far past the tick's own opening timestamp is a HITCH
		// worth a line in the log: at this size it is long enough to bunch a walking player's steps and to be
		// felt as a stutter. 50 ms is one whole simulation tick - the point at which the loop has missed a beat
		// rather than merely run late. The warning names the phase that ate it, because the fault this exists to
		// catch (a 5 s periodic stall manufacturing move rejections) was diagnosable only by arithmetic on log
		// timestamps until it did.
		constexpr double loop_hitch_warn_seconds = 0.05;

		// The runtime's monotonic clock as plain seconds - the one reading every `now` in this file comes from.
		// Sampled at the top of a tick for the SIMULATION, and again per incoming request for its ARRIVAL time;
		// the two are the same number only on a tick that did no work, and the difference between them is what
		// the hitch warning reports.
		[[nodiscard]] double monotonic_seconds()
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		// Divisor turning a "percent of max hunger" tuning value into an actual hunger-point cost/gain
		// (percent_of_max * max_hunger / 100). Shared by the eat-food gain and the regen hunger cost.
		constexpr double hunger_percent_divisor = 100.0;

		// The hard ceiling on a passive-regen interval cut, whatever combat.regen.<pool>.interval_cut_max is
		// authored as: a regen tick never fires more than ten times faster than its rolled base wait. The weight
		// map's own total is already clamped to 1.0, so with a sane config this never binds - it is the guard on
		// the authored CAP itself, which is the one number in the chain that nothing else bounds.
		constexpr double regen_interval_cut_limit = 0.90;

		// Interest radius in tiles: an entity is streamed to a client while within this Chebyshev distance of
		// the client's own character. At the locked 1.25x zoom the visible view is 25x19 tiles (~13-tile
		// half-extent from the centered player), so 20 keeps entities known a comfortable margin before they
		// reach the view edge, while distant players are never streamed.
		constexpr int aoi_radius_tiles = 20;

		// Static objects stream within a larger radius than entities because the client draws objects out to
		// 1.5x its tile-render radius so large objects (tall trees, buildings) do not blip in as they overhang
		// into view. At the locked 1.25x zoom that client object-render radius is ceil(14 * 1.5 * 1.25) = 27
		// tiles, so the server streams a few tiles past it. (Also used for teleport-tile streaming; they are
		// ground tiles with no overhang, so 30 is more than enough there.) A wider zoom would need this raised.
		constexpr int object_aoi_radius_tiles = 30;

		// NPC simulation: an npc only thinks while a player is within this range (dormancy culling - idle
		// NPCs cost nothing), and re-evaluates its behaviour / re-plans at most this often.
		constexpr int npc_activation_radius_tiles = aoi_radius_tiles + 4;
		constexpr double npc_decision_interval_seconds = 0.5;
		constexpr int npc_wander_goal_attempts = 8; // tries to find a passable random wander tile before idling
		constexpr int creature_spawn_tile_attempts = 12; // random tries to place a fresh spawn before the anchor
		constexpr int npc_spawn_search_radius = 4; // if the rect + anchor are blocked, search this far out for a tile

		// THE SAME RECOVERY RADIUS FOR EVERY PLAYER-PLACEMENT PATH - world entry, warp/teleport/revive/recall
		// arrival, and standing up in place - the ring search that finds a free tile near one that is already
		// held, per the user's rule that two players must never occupy the same tile. Sized past the incident
		// that surfaced the bug (2026-09-15: 1000 fresh characters landed on just 26 tiles of one row, ~38
		// players per tile, because every fresh character resolves to the same starting-map initial point).
		// A SMALLER RADIUS WAS TRIED AND REJECTED (the user, 2026-09-15): 12 covers at most ~625 tiles before
		// terrain and live NPCs thin that out, and a crowded town - or the very 1000-bot burst that found this
		// bug - would still have had hundreds of players refused entry outright rather than merely searched
		// for a moment longer. 30 is the user's chosen ceiling: refusal now means nothing is free in a 61x61
		// area around the destination, not merely nothing in the first ring or two of it. The ring search is
		// nearest-first (find_free_tile_near), so a one-tile nudge - the overwhelming majority of cases - still
		// costs one ring's worth of checking; the wider ceiling only changes what a GENUINELY packed area can
		// still resolve before giving up. See resolve_landing_tile's own comment for the per-call search cost.
		constexpr int tile_recovery_radius_tiles = 30;

		// wander feel: when a creature finishes a path it rests, then rolls this chance to STAY on the tile
		// (idle one more delay before re-rolling) instead of immediately wandering on - so roaming is unhurried.
		constexpr double creature_wander_stay_chance = 0.25;
		// respawn refill: how often the pass runs, and the random jitter added on top of a spawn's respawn_delay_ms
		// so a kill is replaced after a delay in [respawn_delay_ms, respawn_delay_ms + jitter] - the original's
		// roughly-random respawn feel (general spawns ~2-5s, the training dummy ~1s, set in the spawn data).
		constexpr double respawn_check_interval_seconds = 0.5;
		constexpr int respawn_jitter_ms = 3000;
		// how often the ground-item despawn sweep runs (each item carries its own absolute despawn_at; a 1s cadence
		// is plenty for a 5-minute lifetime and keeps the per-tick cost off the hot loop).
		constexpr double ground_despawn_check_interval_seconds = 1.0;
		// approximate centre of the client inventory panel (logical px; the panel is the chest art, ~314x251). A
		// picked-up item lands here so it appears in the MIDDLE of the bag, not the top corner; the client clamps it
		// in-bounds (panel pixel bounds are a client concept). Several pickups fan out slightly so they do not
		// perfectly overlap.
		constexpr int inventory_center_x = 157;
		constexpr int inventory_center_y = 125;
		constexpr int pickup_fan_step = 16;    // spacing of the fan-out grid around the centre
		constexpr int pickup_fan_columns = 5;  // the fan wraps every this many slots; the middle column
		                                       // (pickup_fan_columns / 2) is the one that sits on the centre
		// The panel z the bag stack may reach. It is the WIRE's bound, not a layout one: inventory_item::pos_z is
		// a u8, so a deeper stack could not be described to the client whatever the panel would allow.
		constexpr int inventory_pos_z_max = std::numeric_limits<std::uint8_t>::max();
		// item_location enum codes (item.h) as the u8 the wire and player_items.location store; hoisted here so the
		// inventory handlers (build_worn / equip / unequip / drop / bag counts) all compare against one definition.
		constexpr auto location_equipped = static_cast<std::uint8_t>(hb::shared::game::item_location::equipped);
		constexpr auto location_inventory = static_cast<std::uint8_t>(hb::shared::game::item_location::inventory);
		// floor on a creature's on-tile rest: one server tick (50ms). A rest shorter than a tick cannot be
		// represented - the glide-end stop and the next step would land on the same tick and the rest would
		// vanish (continuous glide). The authored move_delay_ms is used verbatim ABOVE this floor; this is a
		// simulation-time validity clamp, not a tuning scale (all seeded values are far larger, 375ms+).
		constexpr double min_step_pause_seconds = 0.05;

		// melee combat reach (tiles, Chebyshev). Bare-hand basic attacks are always adjacent (1). The dash is a
		// move+attack from exactly this far: it steps the player one tile toward the target (to adjacent) and
		// strikes. The critical's reach is data-driven (combat.crit_attack_range) - the only attack that reaches
		// farther than the hand. This grace is subtracted from the swing-speed floor to absorb server-tick
		// quantization + client frame jitter, so a swing the client paced to its animation always lands.
		constexpr int hand_melee_reach_tiles = 1;
		constexpr int dash_distance_tiles = 2;
		constexpr double attack_swing_grace_seconds = 0.15;
		// Grace on the PLAYER stop signal (entity_stopped). A player's steps are CONTINUOUS - unlike a creature,
		// which deliberately rests between steps (min_step_pause_seconds) - so the next move_request only arrives
		// about half a round trip after the previous slide ended. Declaring the stop the instant the slide
		// finishes would therefore emit an entity_stopped between EVERY pair of steps of an ordinary walk, and
		// every observer would see the remote flick to a stand and back for a frame or two, every tile. Waiting
		// this long for a further step costs a barely perceptible tail of walk animation on a genuine stop, and
		// removes the per-step flicker entirely. Comfortably under the run cadence (0.304 s/tile), so a walker
		// whose steps keep arriving never trips it.
		constexpr double player_stop_grace_seconds = 0.15;
		// minimum creature attack cadence when engaged (the original floors the varied attack delay here)
		constexpr double creature_attack_min_seconds = 0.6;
		// the most the random variance shaves off a creature's attack cadence (original: subtract up to ~700ms)
		constexpr int creature_attack_variance_ms = 700;
		// attack_request.attack_type values
		constexpr std::uint8_t attack_type_basic = 0;
		constexpr std::uint8_t attack_type_dash = 1;
		constexpr std::uint8_t attack_type_critical = 2;
		// attack_request.stance values (a basic swing in peace stance is animation-only - zero damage)
		constexpr std::uint8_t stance_peace = 0;
		// Floor between two ACCEPTED explicit stance changes from one client (stance_change_request). OURS, not the
		// original's - the 1999 protocol had no such message, so there is no number to inherit. It exists only to
		// bound the broadcast: every accepted flip streams an entity_status_changed to every observer, and a
		// modified client could otherwise alternate the pose every frame and make one player's keyboard into a
		// broadcast amplifier. A repeat of the stance already held costs nothing at all (adopt_combat_stance
		// no-ops), so this only ever throttles genuine alternation, well above any human toggle rate.
		constexpr double stance_change_min_interval_seconds = 0.25;
		// Floor between two ACCEPTED turns in place from one client (facing_change_request). OURS as well - the 1999
		// protocol carried no turn message either, so there is no cadence to inherit. The client throttles its own
		// right-hold to ~10/s (in_game_screen's facing_throttle_seconds, the original's turn rate); this is the
		// server's half of that bargain, because a modified client will not throttle and a turn is the cheapest
		// message in the protocol to flood - a dragged mouse produces one per frame and every accepted one fans out
		// to every observer that can see the turner.
		//
		// Set at HALF the client's cadence rather than equal to it. Turns the client spaced 0.1 s apart can bunch on
		// the wire and arrive closer together, so a floor at the client's own rate would refuse legitimate turns
		// whenever the network hiccuped - and a swallowed turn is exactly the failure this feature exists to remove.
		// At 0.05 a per-frame flood is still cut to a fifth of a 60 Hz client's output. Two turns that land in the
		// SAME network poll share one `now`, so the second is refused whatever the floor is; harmless, because a held
		// right button re-sends 0.1 s later and the last request wins.
		constexpr double facing_change_min_interval_seconds = 0.05;
		// experience reward shaping: a creature's "effective hp" (how much it really takes to kill) is its raw hp
		// lifted by how much its defense blunts each hit - ehp = hp * (1 + defense/softness). A larger softness
		// makes defense matter less; this value keeps a typical low-level defense a modest (~10-30%) bump, so the
		// exp band tracks hp first and defense second. The instance's effective hp positions it within its
		// template's authored [experience_min, experience_max] band (the band's extremes ARE the hp/defense roll
		// extremes), so a tough roll pays more than a weak one of the same kind.
		constexpr double creature_defense_softness = 50.0;
		// durability wear (.claude/design/plans/completed/shop-dialog.md, phase 2a): points shaved off the attacker's equipped
		// weapon per LANDED hit, and off one random worn piece per hit TAKEN. Tunable; at the flat 1000
		// durability an item survives ~1000 combat events before it breaks and needs a blacksmith repair.
		constexpr int weapon_wear_per_hit = 1;
		constexpr int armor_wear_per_hit = 1;
		// spells (.claude/design/plans/spells.md). The beat schedule's spacing is PER SPELL and lives on the catalog row
		// as spells.beat_step_ms - see spell_beat_step_fallback_ms in spell_service.h for what an unmigrated
		// database ramps at and for why one shared constant was the wrong shape. It is presentation pacing on
		// server-authored data: the client counts down a number that arrived on the wire, never one of its own.
		// milliseconds -> seconds, for the beat schedule's own arithmetic. Named because the whole point of 4.4a is
		// that a wire offset and a server deadline are THE SAME NUMBER in two units, and a bare 1000.0 in the middle
		// of that conversion is the one place a silent drift could hide.
		constexpr double milliseconds_per_second = 1000.0;
		// entity_status_effects carries stacks as a u8, so the live count is clamped to what the field can say.
		// A status_effects.max_stacks above this would be authored nonsense; the clamp is the wire's edge, not a
		// game rule (apply_status enforces the real cap from the catalog row).
		constexpr int max_wire_stacks = 255;
		// A status's magic_protection_pct is a PERCENTAGE and composes by multiplication, so the running scale is
		// a fraction and this is the divisor that turns one column into one. Named because a bare 100.0 in the
		// middle of a damage-mitigation product is exactly where a silent factor-of-100 hides.
		constexpr double percent_full = 100.0;
		// The cast-success roll. The 1999 formula reads the caster's magic-skill MASTERY plus (INT - 50)/2, and we
		// have no skill system yet - so mastery defaults to 100 and the mechanic is BUILT rather than deleted
		// (spells.md sect. 8, open question). At mastery 100 nothing fizzles, which is the honest consequence: the
		// day skills land, one constant becomes a stat lookup and the behaviour changes with no other edit.
		constexpr int spell_mastery_default = 100;
		constexpr int spell_int_roll_floor = 50;
		constexpr int spell_int_roll_divisor = 2;
		constexpr int spell_success_min_pct = 5;   // never certain failure - a floor, as the original had
		constexpr int spell_success_max_pct = 100; // the roll is dice(1, 100)
		// DIAGNOSTICS ONLY (resolve_spell_cast's record; no behaviour hangs off it). The most per-victim notes one
		// resolution record may carry. A resolution IS one log line, so an unbounded footprint over a crowd must not
		// be able to grow it without limit - past this many the record says how many notes it dropped instead.
		// Blizzard's worst case is a handful of victims rolled three times each, so this is never reached today.
		constexpr int spell_debug_max_victim_notes = 24;
		// DIAGNOSTICS ONLY, the same bound applied to a multi-strike outcome's strike list (spells.md 4.48). The
		// four spells 4.49 names author between three and six strikes, so a real volley prints in full and this is
		// only ever reached by an authoring accident - which is exactly the case the record must stay readable in.
		constexpr std::size_t spell_debug_max_strike_notes = 12;
		// The footprint size at which an outcome names ONE target the caster chose, which is the only shape the
		// exclusive-ward gate judges (spells.md 4.46). caster, target_entity and target_tile all produce exactly
		// this many tiles, and so does an area outcome of radius 0; anything wider reaches a set nobody picked
		// individually and is left alone.
		constexpr std::size_t determinate_footprint_tiles = 1;
		// HOW FAR A NAMED TARGET MAY HAVE DRIFTED and still pull the aim onto its new tile (spells.md 4.56). One
		// tile, in Chebyshev, so the eight neighbours of the tile the client named all count and nothing further
		// does.
		//
		// IT IS A TOLERANCE, NOT A CHASE, and the number is the whole difference between the two. The user's
		// reason, 2026-09-07: "That avoids having to lead your targets too much." One tile is enough that a
		// nameplate click lands on a walking target; two would make every spell homing, and walking two tiles has
		// to leave the spell on the ground that was aimed at or the aim means nothing.
		//
		// IT IS ALSO THE BOUND ON A DELIBERATE TRUST OF THE CLIENT. The client's claim about what was clicked is
		// accepted and granted when it is plausible - the entity really is at or beside the named tile, checked
		// here by id against our own world - because the alternative is that hitting a moving target is a skill of
		// LEADING, which rewards a low-latency connection rather than a player. Granting it to everyone equally is
		// what makes it fair. So the worst a lying client can buy itself is exactly one tile, which is the
		// tolerance being granted on purpose. Do not "harden" this into a stricter check (PM, 2026-09-07).
		constexpr int spell_target_tolerance_tiles = 1;
		// THERE IS NO AIM WINDOW, AND THIS IS WHERE ONE IS NOT TO BE PUT BACK (spells.md 4.35a, 2026-09-06).
		// `spell_arm_aim_window_ms` = 2000 lived here and was DELETED, not raised. It existed as the only escape
		// from a mis-click back when the contract carried no cancel; now that moving cancels, right-clicking
		// cancels and re-arming replaces, there is always an exit under the player's hand, and an armed spell
		// simply waits for its aim. A timer that disarms a player who is still deciding is a fault, not a bound.
		//
		// A CHANNELED spell would bound itself by its own channel duration, read from the spell row - never by a
		// constant here, and never by a window measured off the wind-up. NO SPELL IS CHANNELED TODAY, so nothing
		// implements it; this note exists so the aim window is not reintroduced as the place to hang it.

		// A NULL current_durability (player_items, ground_items, buyback_history) means "never initialised": the
		// instance enters play at its definition's full durability. It replaced a -1 sentinel in the same columns
		// (standards wave, 2026-09-16), so there is no negative value to test for any more - a stored number is a
		// real wear state, clamped into [0, max] on the way in.
		// chat (.claude/design/plans/completed/chat_system.md). Bytes stripped from BOTH ends of a line before it is judged
		// empty, so a wall of spaces is not a message.
		constexpr std::string_view chat_trim_bytes = " \t\r\n\v\f";
		// The printable ASCII window a chat line may carry, checked byte by byte after trimming. The whole
		// path is ASCII by design - emoji cross the wire as their literal ":shortcode:" text, never as
		// codepoints - so a byte outside this window means a malformed or hostile client, not a player.
		// Control bytes are refused alongside the high ones: an embedded newline would let a crafted line
		// forge a second "[Name]:" row in the faction log, which is exactly what the overlay's hanging
		// indent exists to prevent.
		constexpr std::uint8_t chat_printable_min = 0x20; // space
		constexpr std::uint8_t chat_printable_max = 0x7E; // '~'

		// Strip chat_trim_bytes from both ends of a chat line. Returns an empty view when nothing survives.
		[[nodiscard]] std::string_view trim_chat_text(std::string_view text)
		{
			const std::size_t first = text.find_first_not_of(chat_trim_bytes);
			if (first == std::string_view::npos)
			{
				return {};
			}
			return text.substr(first, text.find_last_not_of(chat_trim_bytes) - first + 1);
		}

		[[nodiscard]] bool known_contains(const std::vector<std::uint32_t>& ids, std::uint32_t id)
		{
			return std::find(ids.begin(), ids.end(), id) != ids.end();
		}

		// Walkability oracle over a loaded map for the server-side pathfinder (NPCs). Same rule as the client
		// (in-bounds AND not blocked AND not water) via the shared map_data::is_passable.
		class map_passability final : public hb::shared::game::passability
		{
		public:
			explicit map_passability(const hb::shared::game::map_data& map) : m_map(map) {}

			[[nodiscard]] bool is_walkable(int x, int y) const override { return m_map.is_passable(x, y); }

		private:
			const hb::shared::game::map_data& m_map;
		};

		void queue_entity_moved(hb::shared::net::connection& conn, std::uint32_t id,
		                        const hb::shared::game::entity& subject)
		{
			hb::shared::net::entity_moved message;
			message.object_id = id;
			message.x = subject.tile_x();
			message.y = subject.tile_y();
			message.direction = subject.facing();
			message.running = subject.is_running() ? 1 : 0;
			conn.queue_message(message.serialize());
		}

		std::int64_t as_int64(const hb::shared::db::value& column)
		{
			return std::get<std::int64_t>(column);
		}

		// A NULLABLE INTEGER COLUMN, READ AS STRICTLY AS as_int64 READS A PLAIN ONE: NULL is the one non-number
		// allowed through (as nullopt); a missing column or a cell of any other type still throws. Every nullable
		// player.db / gamedata.db integer goes through this - as_int64 on a NULL cell is a bad_variant_access that
		// takes the whole server down, which is exactly what a fresh character's NULL cur_hp would do at entry.
		std::optional<std::int64_t> as_nullable_int64(const hb::shared::db::value& column)
		{
			if (std::holds_alternative<std::nullptr_t>(column))
			{
				return std::nullopt;
			}
			return std::get<std::int64_t>(column);
		}

		// The value a nullable column is written with: the number, or NULL.
		hb::shared::db::value nullable_cell(const std::optional<std::int64_t>& stored)
		{
			if (stored.has_value())
			{
				return *stored;
			}
			return nullptr;
		}

		// WALL-CLOCK TIME (shared/util/unix_time.h). Every timestamp this file PERSISTS is whole Unix seconds; the
		// only millisecond wall clock left is the in-memory item-effect cooldown, and the monotonic loop clock
		// (monotonic_seconds, `now` in every handler) is a different clock altogether that is never persisted.
		// There used to be a now_epoch_ms() here whose comment said "player.db stores ms" - true of some columns
		// and not others, which is the ambiguity the standards wave removed.
		namespace unix_time = hb::shared::util;

		// THE WIRE HAS SEVEN STATS AND SO DOES THE SHARED FORMULA, and the two counts are one fact: a client computes its
		// tooltip bands by indexing the array this sends with hb::shared::game::primary_stat_of (spells.md 4.74).
		static_assert(hb::shared::net::character_stat_count == hb::shared::game::primary_stat_count,
		              "the wire's seven-stat array and the shared scaling formula must count the same stats");

		// the one canonical stat_block -> wire array mapping (str,vit,dex,int,mag,spi,agi), shared by every stats
		// message so a new/reordered stat is spelled out in exactly one place. That place is primary_stats_of
		// (combat_config.h), which the spell roll reads as well - so the array a client scales its tooltip on and the
		// stats the server scales the roll on cannot be laid out differently.
		std::array<std::uint16_t, hb::shared::net::character_stat_count> to_wire_stats(const stat_block& s)
		{
			const std::array<int, hb::shared::game::primary_stat_count> ordered = primary_stats_of(s);
			std::array<std::uint16_t, hb::shared::net::character_stat_count> wire{};
			for (std::size_t i = 0; i < wire.size(); ++i)
			{
				wire[i] = static_cast<std::uint16_t>(ordered[i]);
			}
			return wire;
		}

	} // namespace

	world_runtime::world_runtime(hb::shared::db::database& player, hb::shared::db::database& gamedata,
	                             hb::shared::db::database& world, map_service& maps, creature_service& creatures,
	                             item_service& items, dialogue_service& dialogue, shop_service& shops,
	                             spell_service& spells, spell_shop_service& spell_shops, sky_service& sky,
	                             chat_log& chat, const combat_config& combat, const leveling_config& leveling,
	                             const ground_item_config& ground, std::uint16_t interserver_port,
	                             std::uint16_t game_port, std::size_t max_players)
		: m_player(player), m_gamedata(gamedata), m_world(world), m_maps(maps), m_creatures(creatures),
		  m_items(items), m_dialogue(dialogue), m_shops(shops), m_spells(spells), m_spell_shops(spell_shops),
		  m_sky(sky), m_chat_log(chat),
		  m_combat(combat), m_leveling(leveling), m_ground(ground), m_interserver_port(interserver_port),
		  m_game_port(game_port), m_max_players(max_players)
	{
		// the world-enter cache: the client hash-validates its in-world copies (item/creature/npc-dialogue
		// structure + their localization slices) against the world server (.claude/design/plans/partial/cache-system.md).
		// Served from the same world.db the definitions were loaded from; recheck_cache re-hashes it on a
		// timer to force-push live edits. NPCs are in-world content, so the WORLD server owns npc_dialogue.
		const std::array<hb::shared::net::cache_resource, 12> cache_owned = {
			hb::shared::net::cache_resource::items, hb::shared::net::cache_resource::creatures,
			hb::shared::net::cache_resource::npc_dialogue, hb::shared::net::cache_resource::spells,
			hb::shared::net::cache_resource::status_effects,
			hb::shared::net::cache_resource::loc_item,
			hb::shared::net::cache_resource::loc_effect, hb::shared::net::cache_resource::loc_map,
			hb::shared::net::cache_resource::loc_creature, hb::shared::net::cache_resource::loc_dialogue,
			hb::shared::net::cache_resource::loc_spell, hb::shared::net::cache_resource::loc_status};
		const std::array<std::string, 1> cache_locales = {std::string(hb::shared::net::cache_default_locale)};
		if (!m_cache.load(m_world, cache_owned, cache_locales))
		{
			log::warning("cache: world-enter cache failed to load - clients fall back to raw internal names");
		}

		// precompute the per-level requirement table once; log the curve at a few milestones for review/tuning
		m_levels.build(m_leveling);
		hb::log::info("leveling: cap {}, curve base {:.1f} L^{:.2f} x{:.2f}, gained x{:.2f}", m_leveling.max_level,
		              m_leveling.base, m_leveling.exponent, m_leveling.curve_factor, m_leveling.gained_factor);
		for (const int level : {1, 5, 10, 20, 50, 100, m_leveling.max_level - 1})
		{
			if (level >= 1 && level < m_leveling.max_level)
			{
				hb::log::info("  level {:>3} -> next requires {} exp", level, m_levels.bracket(level));
			}
		}
	}

	std::size_t world_runtime::population() const
	{
		std::size_t entered = 0;
		for (const client_session& client : m_clients)
		{
			if (client.entered)
			{
				++entered;
			}
		}
		return entered;
	}

	hb::shared::net::preload_response world_runtime::handle_preload(
		const hb::shared::net::preload_request& request, double now)
	{
		using hb::shared::net::preload_result;
		hb::shared::net::preload_response response;
		response.ticket = request.ticket;

		// Confirm the character exists and belongs to the claimed account. The login server
		// already authenticated, but the world server never trusts that blindly.
		const auto character_rows = m_player.select(
			"characters", {"account_id"}, {{"id", static_cast<std::int64_t>(request.character_id)}}, 1);
		if (character_rows.empty())
		{
			log::warning("preload rejected: no character id {}", request.character_id);
			response.result = preload_result::character_not_found;
			return response;
		}
		if (as_int64(character_rows.front().at("account_id")) != static_cast<std::int64_t>(request.account_id))
		{
			log::warning("preload rejected: character {} not owned by account {}", request.character_id,
			             request.account_id);
			response.result = preload_result::character_not_found;
			return response;
		}

		// Stored position, falling back to the starting map's initial point when absent.
		std::string map_name{hb::shared::game::starting_map_name};
		int x = hb::shared::game::position_use_initial_point;
		int y = hb::shared::game::position_use_initial_point;
		int direction = hb::shared::game::default_spawn_direction;
		const auto position_rows =
			m_player.select("character_position", {"map_name", "x", "y", "direction"},
			                {{"character_id", static_cast<std::int64_t>(request.character_id)}}, 1);
		if (!position_rows.empty())
		{
			const auto& row = position_rows.front();
			map_name = std::get<std::string>(row.at("map_name"));
			x = static_cast<int>(as_int64(row.at("x")));
			y = static_cast<int>(as_int64(row.at("y")));
			direction = static_cast<int>(as_int64(row.at("direction")));
		}

		const auto spawn = m_maps.resolve_spawn(map_name, x, y, direction);
		if (!spawn.has_value())
		{
			response.result = preload_result::position_invalid;
			return response;
		}

		if (m_pending.size() + population() >= m_max_players)
		{
			log::warning("preload rejected: world full ({} in world, {} reserved)", population(),
			             m_pending.size());
			response.result = preload_result::world_full;
			return response;
		}

		pending_entry entry;
		entry.ticket = request.ticket;
		entry.account_id = static_cast<std::int64_t>(request.account_id);
		entry.character_id = static_cast<std::int64_t>(request.character_id);
		entry.character_name = request.character_name;
		entry.map_name = map_name;
		entry.spawn = *spawn;
		entry.deadline_seconds = now + hb::shared::net::preload_claim_timeout_seconds;
		m_pending.reserve(std::move(entry));

		log::info("preload reserved: '{}' (id {}) at ({},{}) on '{}' [ticket {}]", request.character_name,
		          request.character_id, spawn->x, spawn->y, map_name, request.ticket);
		response.result = preload_result::ok;
		return response;
	}

	void world_runtime::accept_peers()
	{
		for (int i = 0; i < max_accepts_per_tick; ++i)
		{
			hb::shared::net::tcp_socket incoming;
			if (m_interserver_listener.accept(incoming) != hb::shared::net::socket_result::ok)
			{
				break;
			}
			m_peers.emplace_back(std::move(incoming));
			log::info("login link connected ({} active)", m_peers.size());
		}
	}

	void world_runtime::dispatch_peer(hb::shared::net::connection& peer,
	                                  const hb::shared::net::message& received, double now)
	{
		using namespace hb::shared::net;

		const auto id = peek_message_id(received);
		if (!id.has_value())
		{
			return;
		}
		switch (*id)
		{
		case message_id::preload_request:
		{
			const auto request = preload_request::deserialize(received);
			if (!request.has_value())
			{
				log::warning("malformed preload_request - ignored");
				return;
			}
			peer.queue_message(handle_preload(*request, now).serialize());
			break;
		}
		case message_id::preload_cancel:
		{
			const auto request = preload_cancel::deserialize(received);
			if (!request.has_value())
			{
				log::warning("malformed preload_cancel - ignored");
				return;
			}
			m_pending.cancel(request->ticket);
			log::info("preload cancelled [ticket {}]", request->ticket);
			break;
		}
		case message_id::character_presence_request:
		{
			const auto request = character_presence_request::deserialize(received);
			if (!request.has_value())
			{
				// no reply: the login server times out and refuses the delete, which is the safe answer
				log::warning("malformed character_presence_request - ignored");
				return;
			}
			peer.queue_message(handle_character_presence(*request).serialize());
			break;
		}
		default:
			log::warning("unhandled inter-server message id 0x{:04x}", static_cast<std::uint16_t>(*id));
			break;
		}
	}

	hb::shared::net::character_presence world_runtime::presence_verdict(bool entered_session, bool pending_reservation)
	{
		using hb::shared::net::character_presence;
		if (entered_session)
		{
			return character_presence::in_world;
		}
		return pending_reservation ? character_presence::entering : character_presence::absent;
	}

	hb::shared::net::character_presence_response world_runtime::handle_character_presence(
		const hb::shared::net::character_presence_request& request) const
	{
		const auto character_id = static_cast<std::int64_t>(request.character_id);
		hb::shared::net::character_presence_response response;
		response.query_id = request.query_id;
		response.presence = presence_verdict(find_session_by_character(character_id) != nullptr,
		                                     m_pending.has_character(character_id));
		log::info("presence: character {} (account {}) is {} [query {}]", request.character_id, request.account_id,
		          response.presence == hb::shared::net::character_presence::in_world   ? "in the world"
		          : response.presence == hb::shared::net::character_presence::entering ? "entering (reserved)"
		                                                                                : "absent",
		          request.query_id);
		return response;
	}

	void world_runtime::service_peers(double now)
	{
		std::vector<hb::shared::net::message> received;
		for (auto peer = m_peers.begin(); peer != m_peers.end();)
		{
			received.clear();
			const bool alive = peer->pump_receive(received);
			for (const auto& incoming : received)
			{
				dispatch_peer(*peer, incoming, now);
			}
			if (!alive || !peer->flush())
			{
				peer->close();
				peer = m_peers.erase(peer);
				log::info("login link disconnected ({} active)", m_peers.size());
				continue;
			}
			++peer;
		}
	}

	void world_runtime::accept_clients()
	{
		for (int i = 0; i < max_accepts_per_tick; ++i)
		{
			hb::shared::net::tcp_socket incoming;
			if (m_game_listener.accept(incoming) != hb::shared::net::socket_result::ok)
			{
				break;
			}
			m_clients.push_back(client_session{hb::shared::net::connection(std::move(incoming)), false, 0, 0,
			                                   std::string{}, std::string{}, hb::shared::game::player{}, 0.0});
			// stamps the fixed pre-entry deadline now, not at its 0.0 default - see client_session::
			// accepted_at_seconds and world_enter_deadline_seconds.
			m_clients.back().accepted_at_seconds = m_now_seconds;
			log::info("client connected ({} session(s))", m_clients.size());
		}
	}

	hb::shared::net::world_enter_response world_runtime::handle_world_enter(
		client_session& session, const hb::shared::net::world_enter_request& request)
	{
		using hb::shared::net::world_enter_result;
		hb::shared::net::world_enter_response response;

		auto claimed = m_pending.claim(request.ticket);
		if (!claimed.has_value() || claimed->character_name != request.character)
		{
			log::warning("world enter rejected: bad/expired ticket or name mismatch [ticket {}]",
			             request.ticket);
			response.result = world_enter_result::bad_ticket;
			return response;
		}

		// TILE OCCUPANCY, CHECKED AGAIN HERE - NOT ONLY AT PRELOAD (the user's rule: two players must never
		// occupy the same tile). handle_preload's resolve_spawn validates the stored tile against MAP TERRAIN
		// ONLY - map_service has no notion of who is standing where - so nothing stopped two entries reserving,
		// and then both claiming, the same tile. That is exactly the shape a burst of logins measured
		// (2026-09-15: 1000 fresh characters landed on 26 tiles of one row, ~38 to a tile - the starting map's
		// single initial point, shared by every fresh character). Re-checked HERE, at CLAIM time, with the
		// same rule move validation enforces (tile_occupied): a dead player's corpse and a slain creature's
		// corpse do not hold their tile (1999 behavior), but every live player and live NPC on the destination
		// map does. The check and the placement below run in the same synchronous call with no yield between
		// them, so two entries claimed in the same tick are still resolved by processing order - the first
		// claims the tile, the second lands beside it - exactly the way a move's own tile-claim race works.
		const std::string& enter_map_name = claimed->map_name;
		const hb::shared::game::map_data* enter_map = m_maps.map_of(enter_map_name);
		int land_x = claimed->spawn.x;
		int land_y = claimed->spawn.y;
		const bool landed =
			enter_map != nullptr &&
			resolve_landing_tile(
				claimed->spawn.x, claimed->spawn.y, tile_recovery_radius_tiles,
				[this, enter_map, &enter_map_name](int x, int y)
				{ return enter_map->is_passable(x, y) && !tile_occupied(enter_map_name, x, y, 0); },
				land_x, land_y);
		if (!landed)
		{
			// NO EXISTING result value means "the tile is taken" (adding one is a wire change, out of scope
			// this round), so this refuses with server_error - the value an internal fault already uses, and
			// this genuinely is one: the world has nowhere left to put this character right now.
			log::warning("world enter rejected: no free tile within {} of ({},{}) on '{}' for character {} "
			             "('{}')",
			             tile_recovery_radius_tiles, claimed->spawn.x, claimed->spawn.y, claimed->map_name,
			             claimed->character_id, claimed->character_name);
			response.result = world_enter_result::server_error;
			return response;
		}
		if (land_x != claimed->spawn.x || land_y != claimed->spawn.y)
		{
			log::info("world enter: ({},{}) on '{}' was occupied - landed character {} ('{}') at ({},{}) "
			          "instead",
			          claimed->spawn.x, claimed->spawn.y, claimed->map_name, claimed->character_id,
			          claimed->character_name, land_x, land_y);
			claimed->spawn.x = land_x;
			claimed->spawn.y = land_y;
		}

		const auto rows = m_player.select(
			"characters",
			{"name", "sex", "skin", "hair_style", "hair_color", "underwear_color", "strength", "vitality",
			 "dexterity", "intelligence", "magic", "spirit", "agility", "unspent_stat_points", "level", "hunger",
			 "faction", "engagement", "criminal_count", "cur_hp", "cur_mp", "cur_sp", "experience"},
			{{"id", claimed->character_id}}, 1);
		if (rows.empty())
		{
			log::error("world enter: character {} no longer exists", claimed->character_id);
			response.result = world_enter_result::server_error;
			return response;
		}
		const auto& row = rows.front();

		hb::shared::game::appearance look;
		look.sex = static_cast<std::uint8_t>(as_int64(row.at("sex")));
		look.skin = static_cast<std::uint8_t>(as_int64(row.at("skin")));
		look.hair_style = static_cast<std::uint8_t>(as_int64(row.at("hair_style")));
		look.hair_color = static_cast<std::uint8_t>(as_int64(row.at("hair_color")));
		look.underwear_color = static_cast<std::uint8_t>(as_int64(row.at("underwear_color")));
		const auto name = std::get<std::string>(row.at("name"));
		const auto level = static_cast<std::uint16_t>(as_int64(row.at("level")));

		// derive the HP/MP/SP MAXIMA from the character's stats via the worldserver.json formulas. The CURRENT
		// pools are not derived - they are restored from the persisted cur_hp/cur_mp/cur_sp columns further down
		// (restore_pool), clamped to the maxima computed here. hunger is stored live state (full by default).
		stat_block stats;
		stats.strength = static_cast<int>(as_int64(row.at("strength")));
		stats.vitality = static_cast<int>(as_int64(row.at("vitality")));
		stats.dexterity = static_cast<int>(as_int64(row.at("dexterity")));
		stats.intelligence = static_cast<int>(as_int64(row.at("intelligence")));
		stats.magic = static_cast<int>(as_int64(row.at("magic")));
		stats.spirit = static_cast<int>(as_int64(row.at("spirit")));
		stats.agility = static_cast<int>(as_int64(row.at("agility")));
		stats.level = static_cast<int>(level);
		int unspent_points = static_cast<int>(as_int64(row.at("unspent_stat_points")));

		// anti-cheat: reject a character whose stored stats exceed the per-stat or total caps (corruption or a
		// hacked save). A normal character is always well within these.
		const int total_stats = stats.strength + stats.vitality + stats.dexterity + stats.intelligence +
		                        stats.magic + stats.spirit + stats.agility;
		const bool stat_over_cap = stats.strength > m_combat.stat_cap_per || stats.vitality > m_combat.stat_cap_per ||
		                           stats.dexterity > m_combat.stat_cap_per ||
		                           stats.intelligence > m_combat.stat_cap_per ||
		                           stats.magic > m_combat.stat_cap_per || stats.spirit > m_combat.stat_cap_per ||
		                           stats.agility > m_combat.stat_cap_per;
		if (stat_over_cap || total_stats > m_combat.stat_cap_total)
		{
			log::warning("world enter rejected: character {} stats exceed caps (total {} / cap {}, per-stat cap {})",
			             claimed->character_id, total_stats, m_combat.stat_cap_total, m_combat.stat_cap_per);
			response.result = world_enter_result::server_error;
			return response;
		}

		// reconcile the point economy so (base + allocated + unspent == earned) always holds. `earned` is the
		// creation grant plus points_per_level for each level gained; `allocated` is whatever sits above the base
		// floor across all seven stats. Correcting `unspent = earned - allocated` here means a character created
		// under the old 6-stat model (or leveled before points existed, or after a tuning change) picks up the
		// right pool on next login - and the charisma that was dropped in the migration is refunded into it. If a
		// character is somehow OVER-allocated (a tuning-down or a hacked save), we clamp the pool to 0 and leave
		// the stats intact (no forced respec); the persist on the next save banks the corrected pool.
		constexpr int base_total = static_cast<int>(hb::shared::net::character_stat_count) *
		                           hb::shared::net::character_stat_base;
		const int allocated = total_stats - base_total;
		const int earned = hb::shared::net::character_creation_points +
		                   m_leveling.points_per_level * std::max(0, stats.level - 1);
		const int reconciled_unspent = std::max(0, earned - allocated);
		if (reconciled_unspent != unspent_points)
		{
			log::info("world enter: character {} point reconcile (stored unspent {} -> {}; allocated {}, earned {})",
			          claimed->character_id, unspent_points, reconciled_unspent, allocated, earned);
			unspent_points = reconciled_unspent;
		}

		const int max_hp = m_combat.max_hp.evaluate(stats);
		const int max_mp = m_combat.max_mp.evaluate(stats);
		const int max_sp = m_combat.max_sp.evaluate(stats);
		const int hunger = static_cast<int>(as_int64(row.at("hunger")));

		const std::uint32_t object_id = m_next_object_id++;
		session.entered = true;
		session.character_id = claimed->character_id;
		session.account_id = claimed->account_id;
		session.name = name;
		session.map_name = claimed->map_name;
		session.entity.set_id(object_id);
		session.entity.set_tile(static_cast<std::int16_t>(claimed->spawn.x),
		                        static_cast<std::int16_t>(claimed->spawn.y));
		session.entity.set_direction(static_cast<std::uint8_t>(claimed->spawn.direction));
		session.entity.look() = look;
		// identity: team + PvP state from the character row (default traveler/civilian/innocent for now).
		const auto player_faction =
			static_cast<hb::shared::game::faction>(static_cast<std::uint8_t>(as_int64(row.at("faction"))));
		session.entity.set_faction(player_faction);
		session.entity.set_engagement(
			static_cast<hb::shared::game::engagement>(static_cast<std::uint8_t>(as_int64(row.at("engagement")))));
		// criminal_count (was is_criminal until the standards wave - it always held a COUNT, never a flag; the
		// column refuses a negative, and set_criminal_count floors at 0 as well)
		session.entity.set_criminal_count(static_cast<int>(as_int64(row.at("criminal_count"))));
		session.stats = stats; // kept for the vitals formulas + the HP-regen dice roll
		session.unspent_stat_points = unspent_points;
		// restore the persisted current pools (clamped to the freshly-derived max). NULL - a fresh character, whose
		// pools have never been saved - means "start at full". It replaced a -1 sentinel; the columns now refuse a
		// negative, and the floor at 0 below only guards a value this code did not write.
		const auto restore_pool = [](const std::optional<std::int64_t>& stored, int maximum)
		{
			return stored.has_value() ? std::clamp(static_cast<int>(*stored), 0, maximum) : maximum;
		};
		// session.stats was assigned above, so this derives the same maxes as the max_hp/mp/sp locals do; the
		// locals stay the clamp ceiling for restore_pool just below.
		recompute_max_pools(session);
		session.current_hp = restore_pool(as_nullable_int64(row.at("cur_hp")), max_hp);
		session.current_mp = restore_pool(as_nullable_int64(row.at("cur_mp")), max_mp);
		session.current_sp = restore_pool(as_nullable_int64(row.at("cur_sp")), max_sp);
		// no character ever enters the world dead: a death state is never persisted (save_player writes the
		// revived state), but as insurance against a crash between death and save, a loaded hp of 0 auto-revives
		// to full - so a player who died and dropped is always alive again at their next login.
		if (session.current_hp <= 0)
		{
			session.current_hp = max_hp;
		}
		// experience earned into the current level (per-level storage); clamp negatives away
		session.experience = static_cast<std::uint64_t>(std::max<std::int64_t>(0, as_int64(row.at("experience"))));
		session.hunger = hunger;
		session.max_hunger = m_combat.hunger_max;
		session.spawn_x = claimed->spawn.x; // respawn point for now (faction-home town comes later)
		session.spawn_y = claimed->spawn.y;

		// load the character's owned items from player.db. Each row's gameplay item_id is resolved to a
		// display_id (the client renders by icon) through the item definitions; an unknown item_id stays in the
		// database but is not served to the client (logged), honouring the cross-db reference contract
		// (0008_player_items.sql). Held in the session as the ready-to-send wire shape, sent right after entry.
		session.inventory.clear();
		for (const auto& item_row : m_player.select(
		         "player_items",
		         {"guid", "item_id", "quantity", "location", "pos_x", "pos_y", "pos_z", "current_durability"},
		         {{"character_id", claimed->character_id}}))
		{
			const int item_id = static_cast<int>(as_int64(item_row.at("item_id")));
			const item_definition* def = m_items.definition_of(item_id);
			if (def == nullptr)
			{
				log::warning("inventory: character {} owns unknown item_id {} (kept in db, not served)",
				             claimed->character_id, item_id);
				continue;
			}
			// the def lookup stays for validation (an unknown item_id is dropped above); the wire now carries only
			// the per-instance state - the client resolves the definition (display/enum/effect/names) from the
			// items cache by item_id (.claude/design/plans/partial/cache-system.md).
			hb::shared::net::inventory_item item;
			item.guid = static_cast<std::uint64_t>(as_int64(item_row.at("guid")));
			item.item_id = static_cast<std::uint32_t>(item_id);
			item.quantity = static_cast<std::uint32_t>(as_int64(item_row.at("quantity")));
			item.location = static_cast<std::uint8_t>(as_int64(item_row.at("location")));
			item.pos_x = static_cast<std::int16_t>(as_int64(item_row.at("pos_x")));
			item.pos_y = static_cast<std::int16_t>(as_int64(item_row.at("pos_y")));
			item.pos_z = static_cast<std::uint8_t>(as_int64(item_row.at("pos_z")));
			// durability: an uninitialised row (NULL, the column default) takes the definition's max ONCE and is
			// written back, so later wear counts down from a concrete number; anything else is clamped into
			// [0, max]. Indestructible definitions (max 0) stay 0/0 - the client shows no durability for those.
			const std::optional<std::int64_t> stored_durability = as_nullable_int64(item_row.at("current_durability"));
			int durability = def->max_durability;
			if (stored_durability.has_value())
			{
				durability = static_cast<int>(*stored_durability);
			}
			else
			{
				m_player.update("player_items", {{"current_durability", static_cast<std::int64_t>(durability)}},
				                {{"guid", static_cast<std::int64_t>(item.guid)}});
			}
			durability = std::clamp(durability, 0, def->max_durability);
			item.current_durability = static_cast<std::uint16_t>(durability);
			item.max_durability = static_cast<std::uint16_t>(def->max_durability);
			// --- THE SYSTEM RULE, ENFORCED AT THE ONE PLACE DATA ENTERS FROM OUTSIDE ---
			//
			// A BROKEN ITEM IS NEVER WORN (the user, 2026-09-08: "The auto-unequip should be at system level
			// because we don't want players walking around with broken armor and still using them").
			// wear_item already unequips the moment durability reaches zero, so no wear path can produce this
			// state - but the DATABASE can, and it is the one input this server does not author: a row edited
			// by hand, a migration that lowered a definition's max_durability, or a character saved by a build
			// older than the auto-unequip rule.
			//
			// STATE, NOT A REFUSAL. Repairing it here means every reader downstream - defence, the weapon
			// pick, the worn overlay, the client's own bag - sees one consistent world in which a broken item
			// simply is not equipped, instead of each of them having to remember to ask. The equip gate
			// already refuses a broken item, so this closes the only remaining way into the state.
			if (item.location == location_equipped && item.max_durability > 0 && item.current_durability == 0)
			{
				item.location = location_inventory;
				m_player.update("player_items",
				                {{"location", static_cast<std::int64_t>(location_inventory)},
				                 {"last_updated", unix_time::to_db(unix_time::now_unix_seconds())}},
				                {{"guid", static_cast<std::int64_t>(item.guid)}});
				log::info("durability: character {} entered wearing BROKEN item guid {} - auto-unequipped on "
				          "load (a broken item is never worn)",
				          claimed->character_id, item.guid);
			}
			session.inventory.push_back(item);
		}
		log::info("inventory: character {} loaded {} item(s)", claimed->character_id, session.inventory.size());

		// the character's spell BOOK (player.db character_spells) - the single source of truth for what this
		// character knows. Validated against the catalog here: a row naming a spell that no longer EXISTS is
		// deleted, and a row whose requirement is merely unmet is left alone (spells.md 4.14). Statuses are
		// NOT loaded, because they are not persisted at all - a relog sheds them, matching the original.
		session.statuses.clear();
		session.cast_armed = false;
		session.cast_released = false;
		load_character_spells(session);

		response.result = world_enter_result::ok;
		response.object_id = object_id;
		response.map_name = claimed->map_name;
		response.x = claimed->spawn.x;
		response.y = claimed->spawn.y;
		response.direction = static_cast<std::uint8_t>(claimed->spawn.direction);
		response.look = look;
		response.name = name;
		response.level = level;
		// experience into the current level + the next level's requirement (0 at the cap), so the client's bar is
		// a pure ratio with no curve of its own. bracket() returns 0 past the cap, which the client reads as "full".
		response.experience = session.experience;
		response.experience_next = m_levels.bracket(static_cast<int>(level));
		// the seven primary stats (canonical order) + the unspent pool, so the Character sheet can show them and
		// the Level-Up dialog can spend from the pool.
		response.stats = to_wire_stats(stats);
		response.unspent_stat_points = static_cast<std::uint16_t>(unspent_points);
		// allocation limits, streamed from server config so the client's allocate UI is bounded by the same
		// numbers the server enforces (tuning them needs no client rebuild).
		response.stat_base = static_cast<std::uint16_t>(hb::shared::net::character_stat_base);
		response.stat_cap = static_cast<std::uint16_t>(m_combat.stat_cap_per);
		response.stat_points_per_level = static_cast<std::uint16_t>(m_leveling.points_per_level);
		response.stat_max_level = static_cast<std::uint16_t>(m_levels.max_level());
		response.hp = session.current_hp;
		response.max_hp = max_hp;
		response.mp = session.current_mp;
		response.max_mp = max_mp;
		response.sp = session.current_sp;
		response.max_sp = max_sp;
		response.hunger = hunger;
		response.max_hunger = m_combat.hunger_max;
		response.attack_swing_ms = m_combat.attack_swing_ms;       // the client times its swing animation to this
		response.crit_attack_range = m_combat.crit_attack_range;   // the critical's reach (mirrors the server)
		// the bare-hand range + STR bonus (basis points) so the Character sheet can show the player's potential
		// damage range with the same formula the server rolls (see handle_attack). Clamped into the u16 wire field.
		response.hand_damage_min = static_cast<std::uint16_t>(std::max(0, m_combat.hand_damage_min));
		response.hand_damage_max = static_cast<std::uint16_t>(std::max(0, m_combat.hand_damage_max));
		response.str_damage_bonus_bp = static_cast<std::uint16_t>(
			std::clamp(std::lround(m_combat.str_damage_bonus_max * 1000.0), 0L, 65535L));
		response.defense_k = static_cast<std::uint16_t>(std::clamp(m_combat.defense_k, 0, 65535));
		response.defense_cap_pct =
			static_cast<std::uint16_t>(std::clamp(std::lround(m_combat.defense_cap * 100.0), 0L, 100L));
		response.faction = static_cast<std::uint8_t>(session.entity.get_faction());
		response.engagement = static_cast<std::uint8_t>(session.entity.get_engagement());
		response.criminal_count = session.entity.get_criminal_count();
		response.damage_allowed = m_maps.damage_allowed(claimed->map_name) ? 1 : 0;

		// THE POOL FIGURES HERE ARE THE MAXIMA AND THE LABELS SAY SO. They used to read `hp {} mp {} sp {}` while
		// printing max_hp/max_mp/max_sp, and that has already produced one confident wrong reading of a live
		// session's mana (2026-09-06). Current/maximum, in that order, so the line answers the question it looks
		// like it is answering.
		log::info("player entered: '{}' (object {}) at ({},{}) on '{}' [hp {}/{} mp {}/{} sp {}/{} hunger {}/{}]",
		          name, object_id, claimed->spawn.x, claimed->spawn.y, claimed->map_name, session.current_hp,
		          max_hp, session.current_mp, max_mp, session.current_sp, max_sp, hunger, m_combat.hunger_max);
		return response;
	}

	bool world_runtime::pre_entry_timed_out(bool enter_request_received, double accepted_at_seconds, double now,
	                                        double timeout_seconds)
	{
		// A WORLD_ENTER_REQUEST THAT HAS LANDED RETIRES THIS DEADLINE FOR GOOD - this predicate exists to reap
		// a connection that never even tries to enter, never to time out one that has. It is FIXED from accept:
		// nothing but that one message's receipt moves it, so a trickle of other traffic cannot hold a
		// connection open past it.
		return !enter_request_received && (now - accepted_at_seconds) > timeout_seconds;
	}

	void world_runtime::service_clients(double tick_now)
	{
		// THE HITCH REPORT, and the reason this function no longer trusts the tick's timestamp at all.
		//
		// `tick_now` is sampled at the TOP of the loop iteration, before the simulation tick, the cache
		// recheck, the sky and the pending-cast/teleport resolvers. On a tick that does real work it is
		// already stale by the time a request is dispatched here - and every gate that asks "how long since
		// the last one?" was measuring against it, so a slow tick made every request on it look like it had
		// arrived at the START of the stall. That is not a rounding error: a 5 s periodic stall was refusing
		// a normally-walking player's steps as too_fast with real gaps of 363-588 ms against a 180 ms floor
		// (user report 2026-09-08), because both timestamps in that subtraction came from the tick and only
		// one of them was late.
		//
		// The simulation still runs on the tick's stamp - it must, or a fixed-step sim is no longer fixed -
		// but a REQUEST is timed by when it was serviced, which is the closest this loop can get to when it
		// arrived. That is measured per message rather than once per drain, so two requests drained together
		// after a stall do not share a timestamp either.
		const double service_lag = monotonic_seconds() - tick_now;
		if (service_lag >= loop_hitch_warn_seconds)
		{
			log::warning("world: tick hitch - {:.0f} ms of work before servicing clients (sim {:.0f} ms, "
			             "cache recheck {:.0f} ms, sky {:.0f} ms, resolvers {:.0f} ms)",
			             service_lag * milliseconds_per_second, m_phase_sim_seconds * milliseconds_per_second,
			             m_phase_cache_seconds * milliseconds_per_second,
			             m_phase_sky_seconds * milliseconds_per_second,
			             m_phase_resolver_seconds * milliseconds_per_second);
		}

		std::vector<hb::shared::net::message> received;
		for (auto client = m_clients.begin(); client != m_clients.end();)
		{
			received.clear();
			const bool alive = client->conn.pump_receive(received);
			bool drop = false;
			if (!client->entered && !client->enter_request_received)
			{
				// PEEKS THIS TICK'S BATCH FOR THE REQUEST BEFORE THE DEADLINE IS CHECKED, not after - a
				// world_enter_request that arrived in the same tick the fixed deadline trips must still count
				// as received; checking the deadline first and only noticing the request afterward would drop
				// a connection whose request genuinely made it in time. No OTHER message in the batch counts
				// (cache-sync included) - only this id retires the deadline (world_enter_deadline_seconds).
				for (const auto& incoming : received)
				{
					if (hb::shared::net::peek_message_id(incoming) == hb::shared::net::message_id::world_enter_request)
					{
						client->enter_request_received = true;
						break;
					}
				}
			}
			if (pre_entry_timed_out(client->enter_request_received, client->accepted_at_seconds, tick_now,
			                        hb::shared::net::world_enter_deadline_seconds))
			{
				// NAMELESS ON PURPOSE FOR NOW: tcp_socket exposes no remote-address accessor today (checked -
				// nothing in this codebase logs a peer's IP at any layer), so there is nothing truer to print
				// than the session count. Queued for the networking split (.claude/design/plans/network-dual-connection.md
				// 3.11) rather than added here - the session count is fine for now (PM ruling, 2026-09-15).
				log::warning("world: closing pre-entry session - no world_enter_request within {:.0f}s of "
				             "connecting ({} session(s) open)",
				             hb::shared::net::world_enter_deadline_seconds, m_clients.size());
				drop = true;
			}
			for (const auto& incoming : received)
			{
				// this request's ARRIVAL time - see the block comment above. One clock read per message.
				const double now = monotonic_seconds();
				const auto id = hb::shared::net::peek_message_id(incoming);
				if (id.has_value() && hb::shared::net::is_interserver_message(*id))
				{
					// THE INTER-SERVER BLOCK NEVER ARRIVES ON A GAME SOCKET. A client that sends a preload or a
					// presence query is forging the login server's half of the protocol; it is refused here,
					// before any branch below can interpret it, and never answered. The connection is left open
					// - dropping it would be a new behaviour for a message that simply has no meaning here.
					log::warning("world: refused inter-server message 0x{:04x} on a client connection (character {})",
					             static_cast<std::uint16_t>(*id), client->character_id);
					continue;
				}
				if (id == hb::shared::net::message_id::cache_sync_request)
				{
					// world-enter cache phase: answer the client's hash-validation for the in-world resources
					// (loc_item/effect/map/creature). Stateless, so it is allowed before OR after world entry -
					// the client primes its cache during the loading screen, before the first inventory snapshot.
					if (const auto request = hb::shared::net::cache_sync_request::deserialize(incoming))
					{
						client->conn.queue_message(m_cache.handle(*request).serialize());
					}
					continue;
				}
				if (client->entered)
				{
					// in-world: route by message id (movement + melee attacks; more actions in later slices)
					if (id == hb::shared::net::message_id::move_request)
					{
						if (const auto move = hb::shared::net::move_request::deserialize(incoming))
						{
							handle_move(*client, *move, now);
						}
					}
					else if (id == hb::shared::net::message_id::attack_request)
					{
						if (const auto attack = hb::shared::net::attack_request::deserialize(incoming))
						{
							handle_attack(*client, *attack, now);
						}
					}
					else if (id == hb::shared::net::message_id::stance_change_request)
					{
						// the player drew or sheathed their weapon. Until this message existed the pose was
						// client-local and the server could only infer it from a swing, so a player who drew and
						// then stood still stayed in a peace pose on every other screen.
						if (const auto stance = hb::shared::net::stance_change_request::deserialize(incoming))
						{
							handle_stance_change(*client, *stance, now);
						}
					}
					else if (id == hb::shared::net::message_id::facing_change_request)
					{
						// the player turned IN PLACE (right-hold to face the cursor). Facing had only ever
						// reached observers as a field on entity_moved, so a turn that was not part of a step
						// went nowhere and every other client kept drawing that player facing the way they
						// last walked.
						if (const auto facing = hb::shared::net::facing_change_request::deserialize(incoming))
						{
							handle_facing_change(*client, *facing, now);
						}
					}
					else if (id == hb::shared::net::message_id::spell_arm_request)
					{
						// STEP 1: the player selected a spell. Run the five aimless gates and, on success,
						// start the wind-up and root them. A refusal comes back as action_notice; an
						// anti-cheat refusal is silent + logged.
						if (const auto arm = hb::shared::net::spell_arm_request::deserialize(incoming))
						{
							handle_spell_arm(*client, *arm, now);
						}
					}
					else if (id == hb::shared::net::message_id::spell_release_request)
					{
						// STEP 2: the player clicked a target. Run the four aim gates against the ARMED
						// spell and schedule the resolution for the end of the wind-up.
						if (const auto release = hb::shared::net::spell_release_request::deserialize(incoming))
						{
							handle_spell_release(*client, *release, now);
						}
					}
					else if (id == hb::shared::net::message_id::spell_cancel_request)
					{
						// THE PLAYER LET GO of the aim (the right-click). Before this existed the abandon was
						// client-only: the screen dropped the cast while the server kept the caster armed and
						// rooted, and then silently dropped the next arm - so the spell book went dead with no
						// notice of any kind (spells.md 4.35c).
						//
						// No payload to validate: the session says who, and the server cancels whatever THAT
						// caster has armed. A cancel with nothing armed is a plain no-op (cancel_cast returns
						// immediately) rather than an error, because a client that right-clicks just as its
						// cast resolves has done nothing wrong.
						if (hb::shared::net::spell_cancel_request::deserialize(incoming))
						{
							cancel_cast(*client, std::nullopt);
						}
					}
					else if (id == hb::shared::net::message_id::server_time_request)
					{
						// clock sync + latency probe: reply with the server's unix time, echoing the token
						// so the client can match the reply and measure the round-trip
						if (const auto request = hb::shared::net::server_time_request::deserialize(incoming))
						{
							hb::shared::net::server_time_response response;
							response.unix_seconds = static_cast<std::uint64_t>(
								std::chrono::duration_cast<std::chrono::seconds>(
									std::chrono::system_clock::now().time_since_epoch())
									.count());
							response.client_token = request->client_token;
							client->conn.queue_message(response.serialize());
						}
					}
					else if (id == hb::shared::net::message_id::pickup_request)
					{
						// pick up the top item on the player's tile (server re-resolves the authoritative top)
						if (const auto pickup = hb::shared::net::pickup_request::deserialize(incoming))
						{
							handle_pickup(*client, *pickup);
						}
					}
					else if (id == hb::shared::net::message_id::drop_item_request)
					{
						// drop one owned bag item onto the player's own tile
						if (const auto drop_req = hb::shared::net::drop_item_request::deserialize(incoming))
						{
							handle_drop(*client, *drop_req);
						}
					}
					else if (id == hb::shared::net::message_id::inventory_move_request)
					{
						// the player dragged an owned item to a new panel position: persist it
						if (const auto move = hb::shared::net::inventory_move_request::deserialize(incoming))
						{
							handle_inventory_move(*client, *move);
						}
					}
					else if (id == hb::shared::net::message_id::equip_request)
					{
						if (const auto req = hb::shared::net::equip_request::deserialize(incoming))
						{
							handle_equip(*client, *req);
						}
					}
					else if (id == hb::shared::net::message_id::unequip_request)
					{
						if (const auto req = hb::shared::net::unequip_request::deserialize(incoming))
						{
							handle_unequip(*client, *req);
						}
					}
					else if (id == hb::shared::net::message_id::use_item_request)
					{
						// use one owned consumable (double-clicked): run its effect + consume a unit
						if (const auto req = hb::shared::net::use_item_request::deserialize(incoming))
						{
							handle_use_item(*client, *req, now);
						}
					}
					else if (id == hb::shared::net::message_id::revive_request)
					{
						// the dead player chose to revive: warp home at full hp. Ignored unless actually dead.
						if (hb::shared::net::revive_request::deserialize(incoming) && client->dead)
						{
							revive_player(*client, now);
						}
					}
					else if (id == hb::shared::net::message_id::resurrect_answer)
					{
						// the dead player answered a standing resurrection offer. NOT gated on `dead` here -
						// handle_resurrect_answer and accept_resurrection re-check that and everything else,
						// because a player who revived by their own hand while the prompt was up has given an
						// answer that stopped applying rather than a forged one, and the two need different
						// treatment.
						if (const auto req = hb::shared::net::resurrect_answer::deserialize(incoming))
						{
							handle_resurrect_answer(*client, *req, now);
						}
					}
					else if (id == hb::shared::net::message_id::allocate_stats_request)
					{
						// the player applied a batch of staged stat-point spends from the Level-Up dialog
						if (const auto req = hb::shared::net::allocate_stats_request::deserialize(incoming))
						{
							handle_allocate_stats(*client, *req);
						}
					}
					else if (id == hb::shared::net::message_id::npc_interact_request)
					{
						// the player clicked an interactable NPC: validate + roll a greeting + open the menu
						if (const auto req = hb::shared::net::npc_interact_request::deserialize(incoming))
						{
							handle_npc_interact(*client, *req);
						}
					}
					else if (id == hb::shared::net::message_id::npc_offering_request)
					{
						// the player picked an offering button (talk enters the talk tree)
						if (const auto req = hb::shared::net::npc_offering_request::deserialize(incoming))
						{
							handle_npc_offering(*client, *req);
						}
					}
					else if (id == hb::shared::net::message_id::npc_choice_request)
					{
						// the player picked a choice inside the current talk node (branch or close)
						if (const auto req = hb::shared::net::npc_choice_request::deserialize(incoming))
						{
							handle_npc_choice(*client, *req);
						}
					}
					else if (id == hb::shared::net::message_id::npc_leave_request)
					{
						// the player pressed Leave/Escape: end the conversation (acknowledged either way)
						if (const auto req = hb::shared::net::npc_leave_request::deserialize(incoming);
						    req.has_value() && client->talk_npc_guid != 0 && client->talk_npc_guid == req->npc_guid)
						{
							end_npc_interaction(*client, true);
						}
					}
					else if (id == hb::shared::net::message_id::shop_open_request)
					{
						// the player picked a Shop offering inside an open NPC interaction
						if (const auto req = hb::shared::net::shop_open_request::deserialize(incoming))
						{
							handle_shop_open(*client, *req);
						}
					}
					else if (id == hb::shared::net::message_id::shop_buy_request)
					{
						if (const auto req = hb::shared::net::shop_buy_request::deserialize(incoming))
						{
							handle_shop_buy(*client, *req);
						}
					}
					else if (id == hb::shared::net::message_id::shop_sell_request)
					{
						if (const auto req = hb::shared::net::shop_sell_request::deserialize(incoming))
						{
							handle_shop_sell(*client, *req);
						}
					}
					else if (id == hb::shared::net::message_id::shop_buyback_request)
					{
						if (const auto req = hb::shared::net::shop_buyback_request::deserialize(incoming))
						{
							handle_shop_buyback(*client, *req);
						}
					}
					else if (id == hb::shared::net::message_id::shop_repair_request)
					{
						if (const auto req = hb::shared::net::shop_repair_request::deserialize(incoming))
						{
							handle_shop_repair(*client, *req);
						}
					}
					else if (id == hb::shared::net::message_id::spell_shop_open_request)
					{
						// the player picked a Spell Shop offering inside an open NPC interaction (magic-shop.md 8)
						if (const auto req = hb::shared::net::spell_shop_open_request::deserialize(incoming))
						{
							handle_spell_shop_open(*client, *req);
						}
					}
					else if (id == hb::shared::net::message_id::spell_learn_request)
					{
						if (const auto req = hb::shared::net::spell_learn_request::deserialize(incoming))
						{
							handle_spell_learn(*client, *req);
						}
					}
					else if (id == hb::shared::net::message_id::chat_send_request)
					{
						// the player said something: validate + rate-limit it, then broadcast it back out to
						// everyone entitled to hear it (this speaker included - the client never self-echoes)
						if (const auto req = hb::shared::net::chat_send_request::deserialize(incoming))
						{
							handle_chat(*client, *req, now);
						}
					}
#ifdef DEF_CLAUDE_TESTING
					else if (id == hb::shared::net::message_id::debug_kill_request)
					{
						// DEBUG: "kill the character I am playing", so that anything gated on death can be
						// reached at all. Only from an entered session (this whole chain is the entered branch -
						// pre-entry accepts nothing but world_enter_request) and only from a LIVING one; a corpse
						// asking to die again is ignored. Debug builds only, both sides.
						if (hb::shared::net::debug_kill_request::deserialize(incoming) && !client->dead)
						{
							handle_debug_kill(*client, now);
						}
					}
#endif
					continue;
				}
				// pre-entry: only a valid world-enter is accepted; anything else is ignored. client->
				// enter_request_received was already set by the id-peek at the top of this tick's block the
				// moment this message was seen in the batch - a malformed body here does not un-set it; receipt
				// alone retired the fixed deadline, and whether entry itself succeeds is handle_world_enter's
				// business from here.
				const auto request = hb::shared::net::world_enter_request::deserialize(incoming);
				if (!request.has_value())
				{
					continue;
				}
				client->conn.queue_message(handle_world_enter(*client, *request).serialize());
				if (client->entered)
				{
					announce_enter(*client); // exchange appearances with everyone already in range
					// send the character's initial inventory snapshot (a full-state message; later re-sent on
					// any change). queued right after the enter response, on the same flush.
					hb::shared::net::inventory_update inventory;
					inventory.items = client->inventory;
					client->conn.queue_message(inventory.serialize());
					// THE CHARACTER'S SPELL BOOK, as one spell_learned per known spell.
					//
					// This closes a real hole in the frozen contract (spells.md 4.32), which carries no "here is
					// your book" message at all: the spells cache tells the client what spells EXIST, and nothing
					// told it which ones THIS character has learned - so the book could not gate a row and the
					// client could not arm a cast it would be allowed to make. Reusing spell_learned rather than
					// adding a message keeps the contract frozen: from the client's side each line means "you
					// have this spell", which is exactly what it means on acquisition.
					//
					// It does not violate 4.17. That rule says this message NEVER REVOKES - and it never does
					// here either; a spell whose required_int is no longer met is still sent, still learned, and
					// is greyed by the client from its own INT against the cached required_int. Castability stays
					// DERIVED and is never stored or transmitted.
					for (const std::string& known : client->known_spells)
					{
						const spell_definition* def = m_spells.definition_of_name(known);
						if (def == nullptr)
						{
							continue; // load_character_spells already dropped and logged the orphans
						}
						hb::shared::net::spell_learned learned;
						learned.spell_id = static_cast<std::uint16_t>(def->id);
						learned.result =
							static_cast<std::uint8_t>(hb::shared::game::spell_learn_result::learned);
						client->conn.queue_message(learned.serialize());
					}
					// the sky as it stands right now: the world clock + this map's weather, so the
					// newcomer's first frame already lives under the correct light and rain. the phase
					// durations ride along so the client can pace its own advance from the first frame
					// instead of waiting for the first periodic push.
					const sky_service::phase_durations phases = m_sky.wire_phase_durations();
					client->conn.queue_message(
						hb::shared::net::world_clock{.time_scaled = m_sky.time_scaled(),
						                             .day_seconds = phases.day_seconds,
						                             .night_seconds = phases.night_seconds}
							.serialize());
					hb::shared::net::map_weather weather;
					weather.map_name = client->map_name;
					const sky_service::sky_levels levels = m_sky.levels_of(client->map_name);
					weather.clouds = levels.clouds;
					weather.weather = levels.weather;
					client->conn.queue_message(weather.serialize());
				}
				else
				{
					drop = true; // a rejected enter: send the reason, then drop the connection
				}
			}
			if (!alive || !client->conn.flush() || drop)
			{
				if (client->entered)
				{
					save_player(*client);    // persist the final position before the session is gone
					announce_leave(*client); // tell nearby clients this entity is gone
				}
				client->conn.close();
				client = m_clients.erase(client);
				log::info("client session closed ({} session(s))", m_clients.size());
				continue;
			}
			++client;
		}
	}

	void world_runtime::handle_move(client_session& session, const hb::shared::net::move_request& request,
	                                double now)
	{
		namespace game = hb::shared::game;

		// snap-back reject: tell the client our authoritative tile/facing so it reconciles, and WHY. The reason
		// is what separates an occupancy loss (someone took the tile first - the client may re-path around them
		// and keep walking) from an authority correction (our simulation disagreed - accept the snap, do not
		// re-plan). Only blocked_entity and blocked_terrain authorize a re-path; everything else is accepted
		// as-is, so an unclassified path can never fake one.
		const auto reject = [&](hb::shared::net::move_reject_reason reason)
		{
			hb::shared::net::move_reject response;
			response.sequence = request.sequence;
			response.x = session.entity.tile_x();
			response.y = session.entity.tile_y();
			response.direction = session.entity.facing();
			response.reason = reason;
			session.conn.queue_message(response.serialize());
			log::debug("move reject: object {} seq {} reason {} (claimed {},{} -> {},{})", session.entity.id(),
			           request.sequence, static_cast<int>(reason), request.from_x, request.from_y, request.to_x,
			           request.to_y);
		};

		// 0. dead: a killed player is immovable until they revive. Snap back any move (a well-behaved client
		//    already locks input while dead; this is the authority against a hacked one).
		if (session.dead)
		{
			reject(hb::shared::net::move_reject_reason::immobile);
			return;
		}

		// 0a. locked: a player who has committed to a teleport tile cannot move until the teleport resolves
		//    (it fires once the slide finishes; a rejection clears this). Snap back any move until then.
		if (session.teleport_pending)
		{
			reject(hb::shared::net::move_reject_reason::immobile);
			return;
		}

		// 0b. staggered: while a hit's flinch plays, the player cannot move (the client locks input + plays the
		//     flinch; the server enforces it too). Snap back any move attempted during the stagger. Its OWN
		//     reason now, not immobile: dead and teleport-pending are state locks a client must wait to be
		//     released from, while a stagger clears itself in well under a second, and only a client that can
		//     tell them apart can choose to retry rather than abandon the journey.
		if (now < session.flinch_until)
		{
			reject(hb::shared::net::move_reject_reason::staggered);
			return;
		}

		// 0c. CASTING: MOVING CANCELS THE CAST, and then the step proceeds as an ordinary move (spells.md
		//     4.35b). This gate used to reject with `immobile`, which rooted the caster with no way out - the
		//     user hit it in real play, and it is the whole reason 4.35 exists. The 1999 convention is the
		//     other one: you move, you lose the cast. No mana is refunded because none was ever spent; mana
		//     goes at resolution, so an abandoned wind-up costs nothing but the time.
		//
		//     The cancel fires on the REQUEST ARRIVING, before the rest of the validation, so a step that is
		//     refused further down (bad origin, blocked terrain, a lost tile race) still ends the cast. That
		//     is deliberate and it is the safer half of the trade: the client abandons its own cast the moment
		//     the player asks to move, so a server that kept the cast on a refused step would be holding a
		//     rooted caster the client had already let go of - exactly the desync 4.35 is closing. Losing a
		//     wind-up on a step into a wall is a cost the player can see; an invisible root is not.
		//
		//     Every observer's rune circle is retracted by spell_cast_cancelled from inside cancel_cast, so
		//     nothing is left burning on a remote screen.
		cancel_cast(session, std::nullopt);

		// 0d. a status that blocks movement (status_effects.blocks_move - a paralyze). The client may grey its
		//     own controls for feel, but it NEVER blocks an action on the strength of believing an entity is
		//     paralyzed: the server refuses the request regardless, exactly as every other gate here works.
		const status_gates move_gates = gates_of(session.statuses);
		if (move_gates.blocks_move)
		{
			reject(hb::shared::net::move_reject_reason::immobile);
			return;
		}

		// 1. the claimed origin must match where the server has the character (anti-desync / anti-cheat)
		if (request.from_x != session.entity.tile_x() || request.from_y != session.entity.tile_y())
		{
			reject(hb::shared::net::move_reject_reason::bad_origin);
			return;
		}
		// 2. the destination must be a single adjacent tile, and the facing must match that step
		const int dx = request.to_x - request.from_x;
		const int dy = request.to_y - request.from_y;
		if (dx < -1 || dx > 1 || dy < -1 || dy > 1 || (dx == 0 && dy == 0))
		{
			reject(hb::shared::net::move_reject_reason::out_of_range);
			return;
		}
		const game::direction step_dir = game::direction_from_delta(dx, dy);
		if (step_dir != static_cast<game::direction>(request.direction))
		{
			// the step and the facing the client claimed for it disagree - a MALFORMED request, not a world
			// state the client could route around. Its own reason now (bad_facing): never a re-path, because
			// there is nothing to route around, but no longer indistinguishable from "the server did not
			// classify this" - a client or a log reading unspecified could not tell a protocol fault from an
			// unclassified path.
			reject(hb::shared::net::move_reject_reason::bad_facing);
			return;
		}
		// 3. the destination must be standable on this map (in-bounds, not blocked, not water)
		const game::map_data* map = m_maps.map_of(session.map_name);
		if (map == nullptr)
		{
			// the session names a map the server does not hold: a server-side state fault, not terrain. A
			// re-path would only fail again, so this is an authority correction - and it now says which fault
			// it is (map_unavailable), because a player frozen in place by this is a server bug and it should
			// not have to be diagnosed from an unclassified reject.
			reject(hb::shared::net::move_reject_reason::map_unavailable);
			return;
		}
		if (!map->is_passable(request.to_x, request.to_y))
		{
			reject(hb::shared::net::move_reject_reason::blocked_terrain);
			return;
		}
		// 4. anti-speedhack: the step is charged to a movement BUDGET that refills at one second per second
		//    and may run at most move_burst_steps floors ahead of real time (see move_burst_steps). A status
		//    that slows the entity (status_effects.speed_modifier_factor; 0.667 = acts 50% longer) STRETCHES
		//    the floor by the same factor - which is what "acts slower" means for a player, since the server
		//    simply admits steps less often and the client's own animation is unchanged - and the burst
		//    allowance stretches with it, being measured in floors.
		//
		//    The budget is only SPENT on an accepted step (further down, beside the other step clocks), so
		//    losing a tile race still costs the player nothing.
		const double move_floor = move_floor_of(session);
		if (now < session.move_ready_at_seconds)
		{
			// EVERY NUMBER IN THE TEST, because the report that produced this gate could not be diagnosed
			// without them: the wall-clock gap in the log said 588 ms against a 180 ms floor, and the only
			// way to see that the server's own clock disagreed was to subtract two log timestamps by hand.
			// A refusal is rare and already logs a line, so this costs nothing that matters.
			log::debug("move too fast: object {} seq {} - now {:.3f}, ready at {:.3f} (short by {:.0f} ms), "
			           "floor {:.0f} ms, speed scale {:.3f}, last step {:.3f}",
			           session.entity.id(), request.sequence, now, session.move_ready_at_seconds,
			           (session.move_ready_at_seconds - now) * milliseconds_per_second,
			           move_floor * milliseconds_per_second, move_gates.speed_scale,
			           session.last_move_seconds);
			reject(hb::shared::net::move_reject_reason::too_fast);
			return;
		}
		// 5. tile-claim: the destination must not already be held by another entity (player or npc). Two
		//    movers racing for one tile are resolved by processing order - the first to be serviced claims
		//    it, the second is rejected and snaps back. This is the ONE rejection the client can actually
		//    recover from: it learns the tile is taken, re-paths around the winner, and keeps its journey.
		//    (Swap/follow stalls build on this.)
		if (tile_occupied(session.map_name, request.to_x, request.to_y, session.entity.id()))
		{
			// --- THE CLASSIC PET BUG, AND WHY THE INVARIANT IS NOT THE THING THAT GIVES (user, 2026-09-08) ---
			//
			// A follower that parks in a doorway walls its owner in. The tempting fix is to let a summon share
			// a tile with its summoner, and that is the wrong half to bend: one body per tile is what the move
			// validator, the creature settle test, tile_occupied and the spell step-occupancy rule all rest
			// on, and two entities on one tile would surface as four unrelated bugs somewhere else.
			//
			// So the STEP IS STILL REFUSED - and blocked_entity is precisely the reject the client is licensed
			// to re-path on, which is what makes this work. What changes is that the summon is told to get out
			// of the way NOW, so the retry a moment later finds the tile free. A pet yields to its owner; it
			// does not phase through them.
			nudge_summon_aside(session, request.to_x, request.to_y, now);
			reject(hb::shared::net::move_reject_reason::blocked_entity);
			return;
		}

		// accept: advance the authoritative tile/facing to the validated destination, confirm, and stream
		// the step to every nearby client. A character out of stamina is FORCED TO WALK: an exhausted (0 SP)
		// player can no longer run, so a requested run is downgraded to a walk here (authoritative). The client
		// mirrors this rule in its prediction, so a 0-SP player predicts the walk and there is no run/walk mismatch.
		const bool running = request.running != 0 && session.current_sp > 0;
		session.entity.set_direction(request.direction);
		// the tile being VACATED, recorded before start_move overwrites it: the logical tile snaps to the
		// destination here, and a spell beat landing mid-step needs both halves of the straddle (spells.md 4.4b)
		session.step_from_x = session.entity.tile_x();
		session.step_from_y = session.entity.tile_y();
		session.entity.start_move(step_dir, running);
		// DELIBERATE: only an ACCEPTED step charges the movement budget. A rejected one does not, so a player
		// who lost a tile race may retry (and re-path) immediately instead of being throttled for losing. This
		// mirrors the original's m_bIsMoveBlocked, which suppressed the next move-frequency check for exactly
		// the same reason. Do not "tidy" this by moving the charge above the validation.
		spend_move_budget(session, now, move_floor);
		// the player is "fully on" the destination tile only once this step's slide finishes. Creatures gate
		// their strikes on this (no hitting a target that has merely committed to entering the tile).
		session.settled_at_seconds = now + session.entity.action_duration(session.entity.action());
		hb::shared::net::move_confirm response;
		response.sequence = request.sequence;
		session.conn.queue_message(response.serialize());
		log::debug("move ok: object {} seq {} -> ({},{})", session.entity.id(), request.sequence,
		           request.to_x, request.to_y);
		broadcast_move(session);
		// walking away from a conversation partner ends the conversation once the step crosses the range
		enforce_npc_interaction_range(session);
		// running spends stamina (fractional per tile, carried as a debt so 1-SP-per-2-tiles accumulates), and each
		// SP actually spent nibbles hunger (again debt-carried). Both rates are worldserver.json-tunable. Walking is
		// free. When either pool actually changes, stream the new stamina + hunger to the owner. (A 0-SP request
		// was already downgraded to a walk above, so this only fires when there is stamina to spend.)
		if (running)
		{
			session.last_run_seconds = now; // pause SP regen while running (it resumes a short window after)
			// only accrue debt while there is SP to actually spend, so it can never grow without bound at 0 SP (which
			// would let a later refill from a level-up / eating be drained in a single tile).
			if (session.current_sp > 0)
			{
				session.run_sp_debt += m_combat.run_stamina_per_tile;
				const int sp_to_spend = std::min(session.current_sp, static_cast<int>(session.run_sp_debt));
				if (sp_to_spend > 0)
				{
					session.run_sp_debt -= sp_to_spend;
					session.current_sp -= sp_to_spend;
					session.hunger_debt += sp_to_spend * m_combat.hunger_percent_per_stamina;
					const int hunger_to_spend = std::min(session.hunger, static_cast<int>(session.hunger_debt));
					if (hunger_to_spend > 0)
					{
						session.hunger_debt -= hunger_to_spend;
						session.hunger -= hunger_to_spend;
					}
					// a pool that just hit 0 drops its leftover fractional debt, so refilling it later (level-up,
					// eating) is not instantly re-drained by stale debt.
					if (session.current_sp == 0) session.run_sp_debt = 0.0;
					if (session.hunger == 0) session.hunger_debt = 0.0;
					send_player_vitals(session);
				}
			}
		}

		// teleport: stepping onto a teleport tile STARTS a teleport, but the warp/rejection is deferred until
		// the client's render slide finishes (the player is then fully on the tile). Record it and lock the
		// player; resolve_pending_teleports completes it once teleport_resolve_seconds passes. The lock is set
		// AFTER the step is accepted, so the step itself confirms and the client slides onto the tile.
		if (const auto teleport = m_maps.teleport_at(session.map_name, request.to_x, request.to_y))
		{
			const hb::shared::game::entity_action slide_action =
				running ? hb::shared::game::entity_action::run
				        : hb::shared::game::entity_action::walk_peace;
			session.teleport_pending = true;
			session.pending_teleport = *teleport;
			// the slide duration comes from the moving player's own timing table (the session entity is a
			// player); action_duration replaces the removed free action_duration_seconds(entity_action)
			session.teleport_resolve_seconds =
				now + session.entity.action_duration(static_cast<std::uint8_t>(slide_action));
		}
	}

	double world_runtime::move_floor_of(const client_session& session) const
	{
		return min_move_interval_seconds * gates_of(session.statuses).speed_scale;
	}

	double world_runtime::advance_move_budget(double ready_at, double now, double floor_seconds)
	{
		// `now - floor * move_burst_steps` is the bucket's floor: however long the player has stood still, the
		// budget never resumes from further back than that, so idling banks exactly move_burst_steps steps of
		// allowance and never more. Without the clamp a player who stopped for a minute would carry a minute of
		// credit and could cross a map in one drain.
		return std::max(ready_at, now - floor_seconds * move_burst_steps) + floor_seconds;
	}

	std::optional<hb::shared::net::notice_code> world_runtime::stat_gate_notice(int intelligence, int level,
	                                                                           int spirit, int required_int,
	                                                                           int required_level,
	                                                                           int required_spirit)
	{
		// ONE CODE FITS ON THE WIRE, so this returns the FIRST unmet requirement and the order is the whole
		// content of the function. The reasoning for INT -> level -> SPI is at the caller (gate 4 of
		// handle_spell_arm); what lives here is that the order is a rule with a name, driven by
		// self_test_stat_gate_notice, rather than the accident of how an if-chain happened to be written.
		if (intelligence < required_int)
		{
			return hb::shared::net::notice_code::int_too_low;
		}
		if (level < required_level)
		{
			return hb::shared::net::notice_code::level_too_low;
		}
		if (spirit < required_spirit)
		{
			return hb::shared::net::notice_code::spirit_too_low;
		}
		return std::nullopt;
	}

	hb::shared::game::spell_learn_result world_runtime::spell_learn_gate(const spell_learn_gate_input& input)
	{
		using hb::shared::game::spell_learn_result;
		// ONE RESULT FITS ON THE WIRE, so the order below is the whole content of the function
		// (magic-shop.md sect. 8), pinned by self_test_spell_learn_gate. Availability first: nothing about a spell
		// is worth saying to a player with no shop open that sells it.
		if (!input.shop_open || !input.sold_here)
		{
			return spell_learn_result::not_available;
		}
		if (input.known)
		{
			return spell_learn_result::already_known; // 1999 stayed silent here
		}
		if (!input.for_sale)
		{
			return spell_learn_result::not_for_sale;
		}
		// STATS BEFORE GOLD, the reverse of 1999: a player short on both hears about the one gold cannot fix.
		// The same `<` as stat_gate_notice, so the shop and the cast gate agree on what meeting a number means.
		if (input.intelligence < input.required_int)
		{
			return spell_learn_result::int_too_low;
		}
		if (input.spirit < input.required_spirit)
		{
			return spell_learn_result::spirit_too_low;
		}
		if (input.gold < input.price)
		{
			return spell_learn_result::not_enough_gold;
		}
		return spell_learn_result::learned;
	}

	void world_runtime::spend_move_budget(client_session& session, double now, double floor_seconds)
	{
		session.move_ready_at_seconds = advance_move_budget(session.move_ready_at_seconds, now, floor_seconds);
		// the step clock itself, which is NOT the anti-speedhack test: perform_warp collapses settled_at onto
		// it to end a step in flight, and the reject log quotes it.
		session.last_move_seconds = now;
	}

	bool world_runtime::within_interest(const std::string& map_a, int ax, int ay, const std::string& map_b,
	                                    int bx, int by) const
	{
		if (map_a.empty() || map_a != map_b)
		{
			return false;
		}
		return hb::shared::game::chebyshev_distance(ax, ay, bx, by) <= aoi_radius_tiles;
	}

	bool world_runtime::tile_occupied(const std::string& map_name, int x, int y,
	                                  std::uint32_t exclude_id) const
	{
		for (const client_session& other : m_clients)
		{
			if (!other.entered || other.dead || other.entity.id() == exclude_id || other.map_name != map_name)
			{
				continue; // a dead player is a corpse - it does not block the tile (1999 behavior)
			}
			if (other.entity.tile_x() == x && other.entity.tile_y() == y)
			{
				return true;
			}
		}
		for (const npc& other : m_npcs)
		{
			// a slain creature is a corpse too - it does not block the tile either. Without this skip a body
			// held its tile for the whole corpse_linger window (1.5s), so killing a monster in a doorway walled
			// it off; the original kept corpses in a separate m_sDeadOwner field for exactly this reason.
			if (other.dead || other.entity.id() == exclude_id || other.map_name != map_name)
			{
				continue;
			}
			if (other.entity.tile_x() == x && other.entity.tile_y() == y)
			{
				return true;
			}
		}
		return false;
	}

	bool world_runtime::stream_to(client_session& observer, std::uint32_t subject_id,
	                              const std::string& subject_map, const hb::shared::game::entity& subject,
	                              const std::string& subject_name, hb::shared::net::entity_kind kind,
	                              int attack_delay_ms)
	{
		// INVISIBILITY IS A RANGE TEST (spells.md 4.50 item 20). A concealed subject is treated by this whole
		// function exactly as one standing outside the interest radius - so the enemy who was watching them is
		// sent entity_vanished by the `known` branch below, and an enemy who walks up is never sent anything at
		// all. There is no second code path, no flag on the wire and nothing for a modified client to ignore.
		//
		// THE CHEAP TEST FIRST: m_concealed_ids is empty for every world in which nobody has cast the spell,
		// and this runs once per (observer, subject) pair on every step anybody takes.
		const bool in_range = within_interest(observer.map_name, observer.entity.tile_x(),
		                                      observer.entity.tile_y(), subject_map, subject.tile_x(),
		                                      subject.tile_y()) &&
		                      !concealed_from(observer, subject_id, subject);
		const bool known = known_contains(observer.known_ids, subject_id);
		if (in_range)
		{
			if (known)
			{
				return true; // already visible - the caller may follow up with a moved
			}
			hb::shared::net::entity_appeared message;
			message.kind = kind;
			message.object_id = subject_id;
			message.x = subject.tile_x();
			message.y = subject.tile_y();
			message.direction = subject.facing();
			message.look = subject.look();           // meaningful for players
			message.display_id = subject.display_id(); // meaningful for creatures (0 for players)
			message.attack_delay_ms = static_cast<std::uint16_t>(attack_delay_ms); // creature swing speed (0 players)
			message.name = subject_name;
			// identity for the observer's relationship() (cursor frame + nameplate color). faction + invulnerable
			// live on every entity; engagement + criminal are player-only (read off the player subclass).
			message.faction = static_cast<std::uint8_t>(subject.get_faction());
			message.invulnerable = subject.is_invulnerable() ? 1 : 0;
			const auto* as_player = dynamic_cast<const hb::shared::game::player*>(&subject);
			if (as_player != nullptr)
			{
				message.engagement = static_cast<std::uint8_t>(as_player->get_engagement());
				message.criminal_count = as_player->get_criminal_count();
			}
			// players carry their worn equipment so the newly-seeing observer draws the on-character overlay; it
			// seeds the observer's per-entity cache (entity_equipment_updated overrides it after an equip change).
			// The dead flag lets an observer entering range AFTER the killing blow still see a corpse (the client
			// streams it straight into the held dying pose) - true for a dead player awaiting revive OR a lingering
			// creature body not yet reaped.
			if (kind == hb::shared::net::entity_kind::player)
			{
				if (const client_session* owner = find_session(subject_id))
				{
					message.dead = owner->dead ? 1 : 0;
					message.worn = build_worn(*owner);
				}
			}
			else if (const npc* body = find_npc(subject_id))
			{
				message.dead = body->dead ? 1 : 0;
				// the creature TEMPLATE id lets the client resolve the localized name from the creatures cache
				// (disambiguating shared art like the guard templates); the name string itself is not sent for
				// creatures (the client localizes via the id).
				message.creature_id = static_cast<std::uint16_t>(body->creature_id);
				message.name.clear();
			}
			observer.conn.queue_message(message.serialize());
			observer.known_ids.push_back(subject_id);
			// WHAT IS ON THEM, immediately after WHO THEY ARE. entity_status_effects is broadcast only when a
			// status set CHANGES, so without this an observer who walks into range twenty seconds into a
			// sixty-second shield sees no aura at all until it expires - and then sees the empty-set message
			// that announces the expiry, which is the worst possible half-truth. Queued for players AND
			// creatures (a buffed guard is as visible as a buffed player), on the same flush as the
			// appearance, and only for a subject that actually carries something: the empty case is the
			// common one and it already means "nothing on them" client-side, so sending it would be a
			// per-appearance packet that says what the client already assumes.
			//
			// ZERO WIRE CHANGE by construction - it reuses the message that already exists rather than
			// widening entity_appeared, exactly as the pose does with entity_status_changed just below.
			const std::vector<active_status>* live = nullptr;
			if (const client_session* owner = find_session(subject_id))
			{
				live = &owner->statuses;
			}
			else if (const npc* body = find_npc(subject_id))
			{
				live = &body->statuses;
			}
			if (live != nullptr && !live->empty())
			{
				observer.conn.queue_message(
					build_status_effects(subject_id, *live, m_now_seconds).serialize());
			}
			if (as_player != nullptr)
			{
				// entity_appeared carries every mutable identity field EXCEPT the peace/combat POSE, which has no
				// room on it - so the pose follows immediately as a status message on the same flush. Without it a
				// player who walks into view with their weapon already drawn is drawn standing in peace until they
				// happen to swing, which is exactly the legibility the status channel exists to fix. The rest of
				// the fields repeat what appeared just said, which is harmless: the message carries the whole set
				// by design, and a full set cannot desync.
				hb::shared::net::entity_status_changed status;
				status.object_id = subject_id;
				status.faction = message.faction;
				status.engagement = message.engagement;
				status.criminal_count = message.criminal_count;
				status.combat_stance = as_player->is_combat_stance() ? 1 : 0;
				status.dead = message.dead;
				observer.conn.queue_message(status.serialize());
			}
			return false; // freshly appeared this call
		}
		if (known)
		{
			hb::shared::net::entity_vanished message;
			message.object_id = subject_id;
			observer.conn.queue_message(message.serialize());
			std::erase(observer.known_ids, subject_id);
		}
		return false;
	}

	bool world_runtime::concealed_from_viewer(const hb::shared::game::combatant_identity& viewer,
	                                          std::uint32_t viewer_id, std::uint32_t subject_id,
	                                          const hb::shared::game::combatant_identity& subject) const
	{
		namespace game = hb::shared::game;

		if (m_concealed_ids.empty() || viewer_id == subject_id)
		{
			// NOBODY IS HIDDEN FROM THEMSELVES, and the identity test is not merely defensive: a session never
			// appears in its own known_ids, but restream_subject walks every client and would otherwise ask
			// the question of the carrier about themselves.
			return false;
		}
		if (m_concealed_ids.find(subject_id) == m_concealed_ids.end())
		{
			return false;
		}
		// THE SHARED RELATIONSHIP, not a faction compare. "Enemy" here must mean exactly what the client's
		// nameplate and cursor mean by it, criminal rule 0 included - a criminal viewer has no friends, so a
		// criminal cannot be hidden from by anyone, and an invisible criminal is hidden from everyone. Both of
		// those fall out of compute_relationship for free and neither would from a faction test.
		//
		// AND IT IS THE VIEWER -> SUBJECT DIRECTION, which is not symmetric: rule 0 makes a criminal see every
		// entity as an enemy without making every entity see the criminal as one. Asking it the other way round
		// would hide an ordinary player from a criminal, which is the opposite of what the brand costs.
		return game::compute_relationship(viewer, subject) == game::relationship::enemy;
	}

	bool world_runtime::concealed_from(const client_session& observer, std::uint32_t subject_id,
	                                   const hb::shared::game::entity& subject) const
	{
		namespace game = hb::shared::game;

		if (m_concealed_ids.empty())
		{
			return false; // the hot-path early out, before either identity is built
		}
		const auto* as_player = dynamic_cast<const game::player*>(&subject);
		return concealed_from_viewer(game::identity_of_player(observer.entity), observer.entity.id(),
		                             subject_id,
		                             as_player != nullptr ? game::identity_of_player(*as_player)
		                                                  : game::identity_of_creature(subject));
	}

	void world_runtime::refresh_concealment(std::uint32_t object_id,
	                                        const std::vector<active_status>& statuses)
	{
		const bool now_concealed = gates_of(statuses).concealed;
		const bool was_concealed = m_concealed_ids.find(object_id) != m_concealed_ids.end();
		if (now_concealed == was_concealed)
		{
			return; // the common case by an enormous margin - every status change that is not this spell
		}
		if (now_concealed)
		{
			m_concealed_ids.insert(object_id);
		}
		else
		{
			m_concealed_ids.erase(object_id);
		}
		// THE SET IS UPDATED BEFORE THE RE-STREAM, because stream_to reads it. Vanishing and re-appearing is
		// the whole visible behaviour of this spell on an enemy's screen, and it happens here rather than at
		// the outcome that applied the status - so the expiry sixty seconds later takes the identical path
		// with no second implementation to keep in step.
		restream_subject(object_id);
		log::debug("invisibility: entity {} is now {} to its enemies", object_id,
		           now_concealed ? "HIDDEN" : "visible");
	}

	void world_runtime::restream_subject(std::uint32_t subject_id)
	{
		// Resolve the subject once, then reconcile every observer against it. A player and a creature are both
		// legal subjects: nothing seeds hides_from_enemies on a creature today, but the column is on the shared
		// status catalog and a concealed guard must not fall through a player-only path.
		if (const client_session* owner = find_session(subject_id))
		{
			const std::string map = owner->map_name;
			const std::string name = owner->name;
			for (client_session& observer : m_clients)
			{
				if (!observer.entered || observer.entity.id() == subject_id)
				{
					continue;
				}
				// re-resolved inside the loop: stream_to takes non-const references and the subject is one of
				// the sessions this loop walks, so the pointer is re-fetched rather than held across it
				const client_session* subject = find_session(subject_id);
				if (subject == nullptr)
				{
					return;
				}
				stream_to(observer, subject_id, map, subject->entity, name,
				          hb::shared::net::entity_kind::player);
			}
			return;
		}
		if (npc* body = find_npc(subject_id))
		{
			for (client_session& observer : m_clients)
			{
				if (!observer.entered)
				{
					continue;
				}
				stream_to(observer, subject_id, body->map_name, body->entity, body->internal_name,
				          hb::shared::net::entity_kind::creature, body->attack_delay_ms);
			}
		}
	}

	void world_runtime::broadcast_to_observers_of(std::uint32_t subject_id,
	                                              const hb::shared::net::message& packed, bool include_subject)
	{
		for (client_session& observer : m_clients)
		{
			if (!observer.entered)
			{
				continue;
			}
			// a session never appears in its OWN known_ids, so the subject is addressed by identity
			const bool is_subject = observer.entity.id() == subject_id;
			if ((is_subject && include_subject) || (!is_subject && known_contains(observer.known_ids, subject_id)))
			{
				observer.conn.queue_message(packed);
			}
		}
	}

	void world_runtime::broadcast_move(client_session& mover)
	{
		const std::uint32_t mover_id = mover.entity.id();
		for (client_session& other : m_clients)
		{
			if (&other == &mover || !other.entered)
			{
				continue;
			}
			// the mover stepped -> other sees the step (or a fresh appearance / vanish on a range change)
			if (stream_to(other, mover_id, mover.map_name, mover.entity, mover.name,
			              hb::shared::net::entity_kind::player))
			{
				queue_entity_moved(other.conn, mover_id, mover.entity);
			}
			// the mover's own view of the (stationary) other player: appeared / vanished on a range change
			stream_to(mover, other.entity.id(), other.map_name, other.entity, other.name,
			          hb::shared::net::entity_kind::player);
		}
		// the mover's view of every npc may also change as it crosses their interest range
		for (npc& other : m_npcs)
		{
			stream_to(mover, other.entity.id(), other.map_name, other.entity, other.internal_name,
			          hb::shared::net::entity_kind::creature, other.attack_delay_ms);
		}
		// the mover's view of static objects, teleport tiles, and ground items also changes as it moves
		stream_objects(mover);
		stream_teleports(mover);
		stream_ground_items(mover);
		stream_ground_fields(mover);
		// a step went out to observers, so a stop must eventually follow it (settle_stopped_players sends it
		// once this step's slide finishes and no further step has replaced it). A dead player's pose is the
		// dying animation and must never be settled back to a stand.
		mover.moving_streamed = !mover.dead;
	}

	void world_runtime::broadcast_player_stopped(client_session& mover)
	{
		// make the authoritative pose match (it stopped), so a newcomer streaming it in also sees it at rest.
		// start_rest is stance-aware, so a combat-stance player settles into the combat stand, not the peace one.
		mover.entity.start_rest();
		hb::shared::net::entity_stopped message;
		message.object_id = mover.entity.id();
		// the mover already knows it stopped (it never predicted a further step), so this is observers only
		broadcast_to_observers_of(mover.entity.id(), message.serialize(), false);
	}

	void world_runtime::settle_stopped_players(double now)
	{
		for (client_session& session : m_clients)
		{
			if (!session.entered || !session.moving_streamed ||
			    now < session.settled_at_seconds + player_stop_grace_seconds)
			{
				continue;
			}
			session.moving_streamed = false;
			if (session.dead)
			{
				continue; // a corpse holds its dying pose - never settle it back to a stand
			}
			broadcast_player_stopped(session);
		}
	}

	void world_runtime::broadcast_npc_move(npc& subject)
	{
		const std::uint32_t subject_id = subject.entity.id();
		for (client_session& observer : m_clients)
		{
			if (!observer.entered)
			{
				continue;
			}
			if (stream_to(observer, subject_id, subject.map_name, subject.entity, subject.internal_name,
			              hb::shared::net::entity_kind::creature, subject.attack_delay_ms))
			{
				queue_entity_moved(observer.conn, subject_id, subject.entity);
			}
		}
	}

	void world_runtime::broadcast_npc_stopped(npc& subject)
	{
		// make the authoritative pose match (it stopped), so a newcomer streaming it in also sees it at rest
		subject.entity.start_rest();
		hb::shared::net::entity_stopped message;
		message.object_id = subject.entity.id();
		broadcast_to_observers_of(subject.entity.id(), message.serialize(), false);
	}

	void world_runtime::announce_enter(client_session& newcomer)
	{
		for (client_session& other : m_clients)
		{
			if (&other == &newcomer || !other.entered)
			{
				continue;
			}
			stream_to(newcomer, other.entity.id(), other.map_name, other.entity, other.name,
			          hb::shared::net::entity_kind::player);
			stream_to(other, newcomer.entity.id(), newcomer.map_name, newcomer.entity, newcomer.name,
			          hb::shared::net::entity_kind::player);
		}
		for (npc& other : m_npcs)
		{
			stream_to(newcomer, other.entity.id(), other.map_name, other.entity, other.internal_name,
			          hb::shared::net::entity_kind::creature, other.attack_delay_ms);
		}
		stream_objects(newcomer);
		stream_teleports(newcomer);
		stream_ground_items(newcomer);
		stream_ground_fields(newcomer);
#ifdef DEF_CLAUDE_TESTING
		stream_creature_spawns(newcomer);
#endif
	}

#ifdef DEF_CLAUDE_TESTING
	void world_runtime::stream_creature_spawns(client_session& observer)
	{
		// DEBUG: send every spawn region on the observer's map (home anchor + spawn rectangle) so the client
		// can draw the spawn-tint overlay. Spawns are static, so this is a one-shot dump per map entry.
		for (const creature_spawn_def& spawn : m_creatures.spawns())
		{
			if (spawn.map_name != observer.map_name)
			{
				continue;
			}
			hb::shared::net::creature_spawn_region message;
			message.anchor_x = static_cast<std::int16_t>(spawn.point_x);
			message.anchor_y = static_cast<std::int16_t>(spawn.point_y);
			message.rect_x = static_cast<std::int16_t>(spawn.range_width > 0 ? spawn.range_x : spawn.point_x);
			message.rect_y = static_cast<std::int16_t>(spawn.range_height > 0 ? spawn.range_y : spawn.point_y);
			message.rect_w = static_cast<std::int16_t>(spawn.range_width > 0 ? spawn.range_width : 1);
			message.rect_h = static_cast<std::int16_t>(spawn.range_height > 0 ? spawn.range_height : 1);
			observer.conn.queue_message(message.serialize());
		}
	}
#endif

	void world_runtime::stream_objects(client_session& observer)
	{
		std::vector<map_object_instance> in_range;
		m_maps.objects_in_interest(observer.map_name, observer.entity.tile_x(), observer.entity.tile_y(),
		                           object_aoi_radius_tiles, in_range);

		// appeared: in range now, not yet known
		std::unordered_set<std::uint32_t> in_range_ids;
		in_range_ids.reserve(in_range.size());
		for (const map_object_instance& object : in_range)
		{
			in_range_ids.insert(object.object_id);
			if (known_contains(observer.known_object_ids, object.object_id))
			{
				continue;
			}
			hb::shared::net::object_appeared message;
			message.object_id = object.object_id;
			message.display_id = object.display_id;
			message.x = static_cast<std::int16_t>(object.x);
			message.y = static_cast<std::int16_t>(object.y);
			observer.conn.queue_message(message.serialize());
			observer.known_object_ids.push_back(object.object_id);
		}

		// vanished: known but no longer in range (swap-erase; order does not matter)
		for (std::size_t i = 0; i < observer.known_object_ids.size();)
		{
			const std::uint32_t id = observer.known_object_ids[i];
			if (in_range_ids.contains(id))
			{
				++i;
				continue;
			}
			hb::shared::net::object_vanished message;
			message.object_id = id;
			observer.conn.queue_message(message.serialize());
			observer.known_object_ids[i] = observer.known_object_ids.back();
			observer.known_object_ids.pop_back();
		}
	}

	void world_runtime::stream_teleports(client_session& observer)
	{
		std::vector<map_teleport> in_range;
		m_maps.teleports_in_interest(observer.map_name, observer.entity.tile_x(), observer.entity.tile_y(),
		                             object_aoi_radius_tiles, in_range);

		// appeared: in range now, not yet known. Teleport tiles are keyed by their packed (x<<16|y) tile.
		std::unordered_set<std::uint32_t> in_range_keys;
		in_range_keys.reserve(in_range.size());
		for (const map_teleport& teleport : in_range)
		{
			const std::uint32_t key = (static_cast<std::uint32_t>(teleport.x) << 16) |
			                          static_cast<std::uint32_t>(teleport.y);
			in_range_keys.insert(key);
			if (known_contains(observer.known_teleport_tiles, key))
			{
				continue;
			}
			hb::shared::net::teleport_tile_appeared message;
			message.x = static_cast<std::int16_t>(teleport.x);
			message.y = static_cast<std::int16_t>(teleport.y);
			observer.conn.queue_message(message.serialize());
			observer.known_teleport_tiles.push_back(key);
		}

		// vanished: known but no longer in range (swap-erase; order does not matter)
		for (std::size_t i = 0; i < observer.known_teleport_tiles.size();)
		{
			const std::uint32_t key = observer.known_teleport_tiles[i];
			if (in_range_keys.contains(key))
			{
				++i;
				continue;
			}
			hb::shared::net::teleport_tile_vanished message;
			message.x = static_cast<std::int16_t>((key >> 16) & 0xffffu);
			message.y = static_cast<std::int16_t>(key & 0xffffu);
			observer.conn.queue_message(message.serialize());
			observer.known_teleport_tiles[i] = observer.known_teleport_tiles.back();
			observer.known_teleport_tiles.pop_back();
		}
	}

	bool world_runtime::teleport_allowed(const client_session& session, const map_teleport& teleport) const
	{
		// No requirements yet: every teleport is allowed. This is the single future hook where per-teleport
		// and map-entry requirements (level gates, items, faction, etc.) will be checked.
		static_cast<void>(session);
		static_cast<void>(teleport);
		return true;
	}

	bool world_runtime::perform_warp(client_session& session, const map_teleport& teleport)
	{
		// Resolve the destination, reusing spawn validation: dest_x/dest_y of -1 -> the dest map's initial
		// point; otherwise that exact tile (facing south, the spawn default - the teleport table has no
		// direction column). An invalid/blocked destination aborts the warp (the player simply stays put).
		// Returns whether the warp actually landed - callers that must not proceed on an abort (revive) check it.
		constexpr int default_facing = static_cast<int>(hb::shared::game::direction::south);
		const auto spawn = m_maps.resolve_spawn(teleport.dest_map, teleport.dest_x, teleport.dest_y, default_facing);
		if (!spawn)
		{
			log::warning("teleport aborted: '{}' -> {} ({},{}) is not a valid destination", session.name,
			             teleport.dest_map, teleport.dest_x, teleport.dest_y);
			return false;
		}

		// TILE OCCUPANCY - THE ONE CHOKEPOINT EVERY PLAYER-FACING MAP CHANGE GOES THROUGH. resolve_spawn just
		// validated the destination against MAP TERRAIN; it has no notion of who is already standing there.
		// This is the only function that moves a player onto a warp destination - resolve_pending_teleports
		// (a teleport tile), revive_player (the home-town revive) and recall_player (the Recall spell's
		// teleport outcome) all land here - so fixing occupancy once here covers all three. Same rule move
		// validation enforces (tile_occupied), same fallback world entry uses (resolve_landing_tile): land on
		// the resolved tile if free, the nearest free tile within radius if not, and abort - exactly as an
		// unresolvable destination already does above - if nothing is free at all.
		const hb::shared::game::map_data* dest_map_data = m_maps.map_of(teleport.dest_map);
		int dest_x = spawn->x;
		int dest_y = spawn->y;
		const bool landed =
			dest_map_data != nullptr &&
			resolve_landing_tile(
				spawn->x, spawn->y, tile_recovery_radius_tiles,
				[this, dest_map_data, &teleport, &session](int x, int y)
				{
					return dest_map_data->is_passable(x, y) &&
					       !tile_occupied(teleport.dest_map, x, y, session.entity.id());
				},
				dest_x, dest_y);
		if (!landed)
		{
			// ABORT, THE SAME WAY AN UNRESOLVABLE DESTINATION ALREADY DOES JUST ABOVE: nothing about the
			// session has changed yet, so every existing caller's handling (revive_player stays dead,
			// recall_player logs and does nothing, a teleport tile simply does not fire) is exactly right
			// with no new result value needed.
			log::warning("teleport aborted: '{}' -> {} ({},{}) has no free tile within {} of it - every "
			             "candidate is occupied",
			             session.name, teleport.dest_map, spawn->x, spawn->y, tile_recovery_radius_tiles);
			return false;
		}
		if (dest_x != spawn->x || dest_y != spawn->y)
		{
			log::info("teleport: '{}' -> {} ({},{}) was occupied - landed at ({},{}) instead", session.name,
			          teleport.dest_map, spawn->x, spawn->y, dest_x, dest_y);
		}

		const std::string from_map = session.map_name;

		// a warp is the hardest possible walk-away: end any open NPC conversation before leaving the map
		end_npc_interaction(session, true);
		// and break off any wind-up. A cast that resolved after the warp would draw its corridor from the
		// caster's NEW tile toward a target tile on the map they just left - which is not a subtle bug, it is
		// a spell landing in the wrong world.
		//
		// KEEPS its notice, unlike the player-initiated cancels (spells.md 4.35f): a warp takes the cast away
		// without the player asking, so it owes them an explanation. The observers' circles come down either
		// way - cancel_cast always broadcasts spell_cast_cancelled.
		cancel_cast(session, hb::shared::net::notice_code::cast_interrupted);

		// Drop the player from the OLD map's observers FIRST, while the session still names the old map.
		announce_leave(session);

		// Switch map and SNAP the player to the destination (no slide), standing and facing the spawn dir.
		session.map_name = teleport.dest_map;
		session.entity.set_tile(static_cast<std::int16_t>(dest_x), static_cast<std::int16_t>(dest_y));
		session.entity.set_direction(static_cast<std::uint8_t>(spawn->direction));
		// start_rest, not start_action(stand_peace): the rest pose is stance-aware, so a player who warps with
		// their weapon drawn arrives in the combat stand rather than being silently disarmed by the teleport.
		session.entity.start_rest();
		// the snap ends any step that was in flight - there is nothing left to send a stop for, and the old
		// map's observers were just told the player vanished.
		session.moving_streamed = false;
		// AND THE STEP CLOCK GOES WITH IT. set_tile already dropped the render slide; without this the session
		// still claimed to be sliding onto a tile on the map it just left, which left a warped player briefly
		// un-strikeable (creatures gate on settled_at_seconds) and would let a spell beat find half of them on
		// a tile they are no longer near (spells.md 4.4b). Collapsing settled onto last_move is what "no step in
		// flight" means to step_occupancy - and it deliberately does NOT touch last_move_seconds itself, which
		// is the anti-speedhack floor and has nothing to do with where the player is standing.
		session.settled_at_seconds = session.last_move_seconds;
		session.step_from_x = session.entity.tile_x();
		session.step_from_y = session.entity.tile_y();

		// The interest sets all reference OLD-map subjects/objects/tiles - clear them so the new map streams
		// fresh, and reset the blocked-teleport log so it is once-per-tile per visit.
		session.known_ids.clear();
		session.known_object_ids.clear();
		session.known_teleport_tiles.clear();
		session.logged_blocked_teleports.clear();
		// AND THE FIELD CELLS, which known_ground_item_ids DELIBERATELY IS NOT - see client_session's comment.
		// The item omission self-heals into one redundant vanish per stale id; a field cell's vanish carries a
		// REASON, so a stale id surviving a warp would eventually be reported as `expired` and play a fire's
		// death animation for a wall on a map the player has left. Same shape of omission, worse consequence.
		session.known_field_cell_ids.clear();

		// Tell the client to load the new map and reset its world state BEFORE the new AOI streams arrive.
		hb::shared::net::world_warp warp;
		warp.map_name = session.map_name;
		warp.x = static_cast<std::int16_t>(dest_x);
		warp.y = static_cast<std::int16_t>(dest_y);
		warp.direction = static_cast<std::uint8_t>(spawn->direction);
		warp.damage_allowed = m_maps.damage_allowed(session.map_name) ? 1 : 0;
		session.conn.queue_message(warp.serialize());
		// the destination's sky rides the same flush, so the arrival fades in under the right weather
		hb::shared::net::map_weather weather;
		weather.map_name = session.map_name;
		const sky_service::sky_levels levels = m_sky.levels_of(session.map_name);
		weather.clouds = levels.clouds;
		weather.weather = levels.weather;
		session.conn.queue_message(weather.serialize());

		// Re-establish the new map's AOI and persist the new authoritative position immediately. announce_enter
		// streams everything in range to the (effectively new) arrival: other players + npcs, AND the static
		// objects + teleport tiles (it calls stream_objects + stream_teleports itself), so the new map fills in.
		announce_enter(session);
		save_player(session);

		log::info("teleport: '{}' warped {} -> {} ({},{})", session.name, from_map, session.map_name, dest_x,
		          dest_y);
		return true;
	}

	void world_runtime::resolve_pending_teleports(double now)
	{
		// A teleport set by handle_move fires only once the mover's render slide has finished, so the player
		// is fully on the tile before it warps. Players only - npcs have no session and never set this. Until
		// it resolves the player stays locked (handle_move rejects its moves): allowed -> warp (re-snaps it
		// onto the destination); rejected -> clear the lock so the player is free again, logging once per tile.
		for (client_session& session : m_clients)
		{
			if (!session.entered || !session.teleport_pending || now < session.teleport_resolve_seconds)
			{
				continue;
			}
			const map_teleport teleport = session.pending_teleport;
			session.teleport_pending = false;
			if (teleport_allowed(session, teleport))
			{
				perform_warp(session, teleport);
			}
			else
			{
				const std::uint32_t key =
					(static_cast<std::uint32_t>(teleport.x) << 16) | static_cast<std::uint32_t>(teleport.y);
				if (session.logged_blocked_teleports.insert(key).second)
				{
					log::info("teleport blocked: '{}' at {} ({},{}) -> {} (requirements not met)", session.name,
					          session.map_name, teleport.x, teleport.y, teleport.dest_map);
				}
			}
		}
	}

	void world_runtime::announce_leave(const client_session& leaver)
	{
		const std::uint32_t leaver_id = leaver.entity.id();
		// A LEAVER IS NOT CONCEALED, they are GONE. Statuses are not persisted (active_status.h), so a
		// concealed player who logs out and back in returns visible - and leaving the id in the set would make
		// the streamer keep asking a relationship question about an entity that no longer exists. Object ids
		// are never reused within a server run, so this is hygiene rather than a correctness fix; it is done
		// anyway because "the set only holds live concealed entities" is a much easier invariant to keep true
		// than to reason about.
		m_concealed_ids.erase(leaver_id);
		for (client_session& other : m_clients)
		{
			if (&other == &leaver || !other.entered || !known_contains(other.known_ids, leaver_id))
			{
				continue;
			}
			hb::shared::net::entity_vanished message;
			message.object_id = leaver_id;
			other.conn.queue_message(message.serialize());
			std::erase(other.known_ids, leaver_id);
		}
	}

	void world_runtime::save_player(const client_session& session)
	{
		if (!session.entered || session.character_id == 0)
		{
			return;
		}
		// snapshot the authoritative instance and persist what is durable (its world position). As the
		// entity gains stats/inventory, persist those here too from the same snapshot.
		//
		// A DEAD player is never persisted as a death state (user rule): write the state they will revive INTO -
		// full hp at the faction-home town spawn - so the next login loads them alive at home (the auto-revive
		// for a player who logged out / disconnected while dead). A live player persists its real position + hp.
		std::string save_map = session.map_name;
		int save_x = session.entity.tile_x();
		int save_y = session.entity.tile_y();
		int save_dir = session.entity.facing();
		int save_hp = session.current_hp;
		if (session.dead)
		{
			save_hp = session.max_hp;
			constexpr int default_facing = static_cast<int>(hb::shared::game::direction::south);
			const map_teleport home = revive_destination(session);
			if (const auto spawn = m_maps.resolve_spawn(home.dest_map, home.dest_x, home.dest_y, default_facing))
			{
				save_map = home.dest_map;
				save_x = spawn->x;
				save_y = spawn->y;
				save_dir = spawn->direction;
			}
			// unresolvable home: fall through with full hp at the current tile - still a valid live state (not a
			// death state), just not relocated home (resolve_spawn logs the reason).
		}
		const std::int64_t affected = m_player.update(
			"character_position",
			{{"map_name", save_map},
			 {"x", static_cast<std::int64_t>(save_x)},
			 {"y", static_cast<std::int64_t>(save_y)},
			 {"direction", static_cast<std::int64_t>(save_dir)}},
			{{"character_id", session.character_id}});
		// persist the current vital pools too (loaded back at the next world-enter). Position is the primary
		// record, so its result drives the log below.
		// the PvP identity is written back alongside them. handle_world_enter has always LOADED engagement +
		// the criminal count and put them on the wire, but nothing ever wrote them, so a change made in-world
		// lived only until the session ended. (The count's column was is_criminal until the standards wave
		// renamed it criminal_count, 2026-09-16 - it always held a count.) The pools are always written as
		// numbers: NULL is only ever the fresh-character state, and a saved session is never fresh.
		m_player.update("characters",
		                {{"cur_hp", static_cast<std::int64_t>(save_hp)},
		                 {"cur_mp", static_cast<std::int64_t>(session.current_mp)},
		                 {"cur_sp", static_cast<std::int64_t>(session.current_sp)},
		                 {"hunger", static_cast<std::int64_t>(session.hunger)},
		                 {"level", static_cast<std::int64_t>(session.stats.level)},
		                 {"experience", static_cast<std::int64_t>(session.experience)},
		                 {"engagement", static_cast<std::int64_t>(session.entity.get_engagement())},
		                 {"criminal_count", static_cast<std::int64_t>(session.entity.get_criminal_count())}},
		                {{"id", session.character_id}});
		// persist the stat block + unspent pool alongside (banks the world-enter reconciliation + any allocation).
		persist_stats(session);
		if (affected < 0)
		{
			log::warning("save position failed for character {} ('{}')", session.character_id, session.name);
		}
		else
		{
			log::debug("saved position: character {} -> '{}' ({},{}) dir {}{}", session.character_id, save_map,
			           save_x, save_y, save_dir, session.dead ? " (dead -> revived state)" : "");
		}
	}

	void world_runtime::persist_stats(const client_session& session)
	{
		if (!session.entered || session.character_id == 0)
		{
			return;
		}
		m_player.update("characters",
		                {{"strength", static_cast<std::int64_t>(session.stats.strength)},
		                 {"vitality", static_cast<std::int64_t>(session.stats.vitality)},
		                 {"dexterity", static_cast<std::int64_t>(session.stats.dexterity)},
		                 {"intelligence", static_cast<std::int64_t>(session.stats.intelligence)},
		                 {"magic", static_cast<std::int64_t>(session.stats.magic)},
		                 {"spirit", static_cast<std::int64_t>(session.stats.spirit)},
		                 {"agility", static_cast<std::int64_t>(session.stats.agility)},
		                 {"unspent_stat_points", static_cast<std::int64_t>(std::max(0, session.unspent_stat_points))}},
		                {{"id", session.character_id}});
	}

	void world_runtime::save_all_players()
	{
		std::size_t saved = 0;
		for (const client_session& session : m_clients)
		{
			if (session.entered)
			{
				save_player(session);
				++saved;
			}
		}
		if (saved != 0)
		{
			log::info("world save: persisted {} player position(s)", saved);
		}
	}

	std::vector<hb::shared::net::inventory_item>::iterator
	world_runtime::find_inventory_item(client_session& session, std::uint64_t guid)
	{
		return std::find_if(session.inventory.begin(), session.inventory.end(),
		                    [&](const hb::shared::net::inventory_item& item) { return item.guid == guid; });
	}

	void world_runtime::handle_inventory_move(client_session& session,
	                                          const hb::shared::net::inventory_move_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot rearrange the bag - only revive
		}
		// only an item this character actually owns (loaded into the session at entry) may be moved
		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end())
		{
			log::warning("inventory move from character {} for unowned item guid {} (ignored)",
			             session.character_id, request.guid);
			return;
		}
		found->pos_x = request.pos_x;
		found->pos_y = request.pos_y;
		found->pos_z = request.pos_z;
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		m_player.update("player_items",
		                {{"pos_x", static_cast<std::int64_t>(request.pos_x)},
		                 {"pos_y", static_cast<std::int64_t>(request.pos_y)},
		                 {"pos_z", static_cast<std::int64_t>(request.pos_z)},
		                 {"last_updated", now}},
		                {{"guid", static_cast<std::int64_t>(request.guid)}});
	}

	void world_runtime::send_inventory_snapshot(client_session& session)
	{
		hb::shared::net::inventory_update snapshot;
		snapshot.items = session.inventory;
		session.conn.queue_message(snapshot.serialize());
	}

	std::vector<hb::shared::net::worn_item> world_runtime::build_worn(const client_session& session) const
	{
		std::vector<hb::shared::net::worn_item> worn;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_equipped)
			{
				continue;
			}
			// the display_id + slot are DEFINITIONAL (no longer on the slimmed inventory_item); resolve them from
			// the item definition, which observers still need on the wire to draw the on-character overlay.
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def == nullptr)
			{
				continue;
			}
			hb::shared::net::worn_item piece;
			piece.display_id = static_cast<std::uint16_t>(def->display_id);
			piece.equip_position = static_cast<std::uint8_t>(def->equip_position);
			worn.push_back(piece);
		}
		return worn;
	}

	void world_runtime::broadcast_equipment_change(client_session& player)
	{
		hb::shared::net::entity_equipment_updated message;
		message.object_id = player.entity.id();
		message.worn = build_worn(player);
		// the changer itself gets the authoritative inventory_update; only OTHER observers that already see
		// this player need the visual update
		broadcast_to_observers_of(player.entity.id(), message.serialize(), false);
	}

	void world_runtime::broadcast_entity_hp(client_session& subject)
	{
		hb::shared::net::entity_hp hp;
		hp.object_id = subject.entity.id();
		hp.hp = subject.current_hp;
		hp.max_hp = subject.max_hp;
		// the subject drives its own bar; observers need it to read a fight at all (a damage number says how
		// much was taken, never how much is left)
		broadcast_to_observers_of(subject.entity.id(), hp.serialize(), true);
	}

	void world_runtime::broadcast_status(const client_session& subject)
	{
		hb::shared::net::entity_status_changed status;
		status.object_id = subject.entity.id();
		status.faction = static_cast<std::uint8_t>(subject.entity.get_faction());
		status.engagement = static_cast<std::uint8_t>(subject.entity.get_engagement());
		status.criminal_count = subject.entity.get_criminal_count();
		status.combat_stance = subject.entity.is_combat_stance() ? 1 : 0;
		status.dead = subject.dead ? 1 : 0;
		// the subject receives it too: its OWN engagement / criminal flag also had no update channel, so every
		// relationship verdict its client computed against everyone else went stale from world entry onward.
		broadcast_to_observers_of(subject.entity.id(), status.serialize(), true);
	}

	void world_runtime::adopt_combat_stance(client_session& session, bool combat)
	{
		if (session.entity.is_combat_stance() == combat)
		{
			return;
		}
		// mid-slide safe: set_combat_stance swaps a stand/walk for its same-timing counterpart, so neither the
		// tile slide nor the gait restarts.
		session.entity.set_combat_stance(combat);
		broadcast_status(session);
	}

	void world_runtime::handle_stance_change(client_session& session,
	                                         const hb::shared::net::stance_change_request& request, double now)
	{
		// The player drew or sheathed their weapon. The server is authoritative and this is where it decides,
		// so the gates are the ones a swing already passes - reused deliberately, because a state that forbids
		// swinging forbids re-gripping the weapon for the same reason.
		//
		// 1. DEAD. A corpse holds the dying pose until it revives; nothing else may overwrite it.
		if (session.dead)
		{
			return;
		}
		// 2. STAGGERED. While a hit's flinch plays the player cannot act - the same lock handle_move enforces.
		if (now < session.flinch_until)
		{
			return;
		}
		// 3. MID-SWING. Not the reduced swing FLOOR handle_attack paces requests by (that floor is shortened by
		//    a grace so a client-paced swing always lands); the full authoritative swing duration, because the
		//    question here is whether the blow is still in flight, not whether another may be requested yet.
		if (now - session.last_attack_seconds < static_cast<double>(m_combat.attack_swing_ms) / milliseconds_per_second)
		{
			return;
		}
		// 4. FLOOD. Bound how often an accepted flip can broadcast (see stance_change_min_interval_seconds).
		//    Checked LAST so it only ever throttles requests that would otherwise have been accepted.
		if (now - session.last_stance_change_seconds < stance_change_min_interval_seconds)
		{
			return;
		}
		// DELIBERATELY not gated on being fully settled on a tile. .claude/design/combat_design.md ("Resolved forks" 3)
		// lists the stance toggle among the actions that start only when the actor is not mid-slide, but
		// player::set_combat_stance was since built to be mid-slide safe on purpose - it swaps a walk for its
		// same-timing counterpart so the gait never restarts - specifically so the toggle has no delay. Gating
		// it here would mean a walking player could never draw, which is worse than the doc is right. Reported.
		const bool combat = request.combat_stance != stance_peace;
		if (session.entity.is_combat_stance() == combat)
		{
			return; // already in that pose: nothing to adopt, nothing to broadcast, no floor to stamp
		}
		session.last_stance_change_seconds = now;
		adopt_combat_stance(session, combat);
	}

	void world_runtime::broadcast_facing(const client_session& subject)
	{
		hb::shared::net::entity_facing_changed message;
		message.object_id = subject.entity.id();
		message.direction = subject.entity.facing();
		// OBSERVERS ONLY - no echo back to the turner. Unlike the stance (which the client asks for and then
		// renders whatever comes back), the client applies its own turn the instant it sends it, so an echo would
		// only tell it what it already drew. That is also why a refusal is silent: there is no reject for this
		// message and none is wanted. A client whose turn we declined simply keeps drawing a facing the server
		// never adopted until its next step's entity_moved (or a move_reject's authoritative direction) puts it
		// back in step - which costs nothing, because facing gates no mechanic on this server.
		broadcast_to_observers_of(subject.entity.id(), message.serialize(), false);
	}

	void world_runtime::handle_facing_change(client_session& session,
	                                         const hb::shared::net::facing_change_request& request, double now)
	{
		// The player turned in place. This is deliberately the THINNEST gate list on any request the server
		// accepts, because a turn is not an action here: facing gates no mechanic (handle_attack computes its own
		// facing from the target's tile, reach is Chebyshev, and there is no flank or back-attack rule), and
		// entity::set_direction touches only the direction index - it never restarts the action or its timer - so
		// a turn can neither interrupt an animation nor buy the turner anything. The 1999 game let a player turn
		// freely and this keeps that: an over-gated turn eats input at the moments a player most wants one.

		// 1. MALFORMED. entity::set_direction wraps with a modulo, so an out-of-range byte would silently land as
		//    a valid-but-wrong facing. 0-7 is the whole encoding, so anything else is a broken or modified client
		//    rather than a player - refuse it outright instead of folding it into a direction nobody asked for.
		if (request.direction >= static_cast<std::uint8_t>(hb::shared::game::direction_count))
		{
			log::debug("facing rejected: object {} claimed direction {} (outside 0-{})", session.entity.id(),
			           static_cast<int>(request.direction), static_cast<int>(hb::shared::game::direction_count) - 1);
			return;
		}
		// 2. DEAD. A corpse holds its dying pose until it revives, facing included - entity_appeared streams a
		//    body straight into that held pose, so a corpse that turned would be a state change nothing else on
		//    the server can produce and nothing on the client expects.
		if (session.dead)
		{
			return;
		}
		// DELIBERATELY NOT gated on STAGGERED or MID-SWING, though handle_stance_change refuses both. A stance
		// flip changes what the player IS (the pose they hold and swing from) and a swing is an action with a
		// cooldown; a turn changes neither, and neither the flinch nor the swing animation is disturbed by it
		// because set_direction leaves the action alone. Refusing here would swallow the turn while being hit and
		// between swings - the two moments a player most wants to turn - to buy nothing but a flinch that cannot
		// change which way it faces.
		//
		// DELIBERATELY NOT gated on MOVING either, even though the client sends this only while stopped
		// (in_game_screen's right-hold requires !is_moving() and no engaged target). The client's "stopped" is its
		// own PREDICTED slide ending, and that precedes the server's settled_at_seconds by roughly the one-way
		// latency, because the server only starts the slide when the move_request lands. So a legitimate turn
		// taken the instant a walk ends routinely arrives while the server still has the player mid-slide, and any
		// accurate mid-slide gate would refuse it about half the time. Tolerating it costs nothing: a modified
		// client that turns mid-slide only makes ITSELF appear to slide sideways to observers, and its next step's
		// entity_moved carries that step's own facing and overwrites it.

		// 3. NO-OP: a request for the facing the entity already holds. The client's right-hold re-sends every
		//    0.1 s for as long as the button is down, so a player holding still asks for the same direction over
		//    and over - fanning that out to every observer would be pure waste. Checked before the floor so a
		//    repeat can never consume it, and safe to drop because nothing depends on the echo (broadcast_facing).
		if (session.entity.facing() == request.direction)
		{
			return;
		}
		// 4. FLOOD. Last, so it only ever throttles a request that would otherwise have been accepted.
		if (now - session.last_facing_change_seconds < facing_change_min_interval_seconds)
		{
			return;
		}
		session.last_facing_change_seconds = now;
		session.entity.set_direction(request.direction);
		// the new facing is authoritative from here: save_player persists entity.facing(), so the turn is banked
		// by the periodic world save and the disconnect save with no schema change of its own.
		broadcast_facing(session);
	}

	void world_runtime::handle_equip(client_session& session, const hb::shared::net::equip_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot change equipment - only revive
		}
		namespace game = hb::shared::game;
		constexpr auto pos_two_hand = static_cast<std::uint8_t>(game::equip_position::two_hand);
		constexpr auto pos_left_hand = static_cast<std::uint8_t>(game::equip_position::left_hand);
		constexpr auto pos_right_hand = static_cast<std::uint8_t>(game::equip_position::right_hand);

		// the worn SLOT is definitional (no longer on the slimmed inventory_item); resolve it from the item def
		const auto equip_slot_of = [&](const hb::shared::net::inventory_item& item) -> std::uint8_t
		{
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			return def != nullptr ? static_cast<std::uint8_t>(def->equip_position)
			                      : static_cast<std::uint8_t>(game::equip_position::none);
		};

		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end())
		{
			log::warning("equip from character {} for unowned item guid {} (ignored)", session.character_id,
			             request.guid);
			return;
		}
		const std::uint8_t slot = equip_slot_of(*found);
		if (slot == static_cast<std::uint8_t>(game::equip_position::none))
		{
			log::warning("equip: character {} item guid {} has no equip slot (ignored)", session.character_id,
			             request.guid);
			return;
		}
		if (found->location == location_equipped)
		{
			return; // already worn
		}
		// gender gate: a sex-locked garment (e.g. the female-only Skirt) cannot be worn by the other sex. The client
		// blocks this up front too (the flag rides the item cache); this is the authority/anti-cheat backstop.
		if (const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		    def != nullptr && !game::sex_can_wear(def->sex_restriction, session.entity.look().sex))
		{
			log::warning("equip: character {} cannot wear sex-restricted item guid {} (restriction {}, sex {})",
			             session.character_id, request.guid, def->sex_restriction,
			             static_cast<int>(session.entity.look().sex));
			return;
		}
		// broken gate (.claude/design/plans/completed/shop-dialog.md): a 0-durability item is unusable until repaired. The client
		// blocks this up front too (durability rides the inventory snapshot); this is the authority backstop.
		if (found->max_durability > 0 && found->current_durability == 0)
		{
			send_action_notice(session, hb::shared::net::notice_code::item_broken);
			log::info("equip: character {} tried to equip broken item guid {} (rejected)", session.character_id,
			          request.guid);
			return;
		}

		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		// a displaced piece returns to the bag at its PRESERVED slot: equipping only ever flips `location`, so the
		// item's pos_x/pos_y/pos_z still hold the bag coordinates it had before it was worn. Flip location only -
		// rewriting the coords here is what used to dump it to the top-left.
		const auto return_to_bag = [&](hb::shared::net::inventory_item& item)
		{
			item.location = location_inventory;
			m_player.update("player_items",
			                {{"location", static_cast<std::int64_t>(location_inventory)}, {"last_updated", now}},
			                {{"guid", static_cast<std::int64_t>(item.guid)}});
		};

		// free the destination slot, resolving two-hand vs one-hand / off-hand conflicts: a two-hand weapon and
		// either hand are mutually exclusive, and a slot already occupied is vacated first.
		for (hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.guid == found->guid || item.location != location_equipped)
			{
				continue;
			}
			const std::uint8_t occupied = equip_slot_of(item);
			const bool same_slot = occupied == slot;
			const bool two_hand_clash = (slot == pos_two_hand &&
			                             (occupied == pos_left_hand || occupied == pos_right_hand)) ||
			                            ((slot == pos_left_hand || slot == pos_right_hand) &&
			                             occupied == pos_two_hand);
			if (same_slot || two_hand_clash)
			{
				return_to_bag(item);
			}
		}

		found->location = location_equipped;
		m_player.update("player_items",
		                {{"location", static_cast<std::int64_t>(location_equipped)}, {"last_updated", now}},
		                {{"guid", static_cast<std::int64_t>(request.guid)}});
		log::info("inventory: character {} equipped item guid {} to slot {}", session.character_id, request.guid,
		          static_cast<int>(slot));
		send_inventory_snapshot(session);
		broadcast_equipment_change(session); // observers re-skin the now-armed player
	}

	void world_runtime::handle_unequip(client_session& session, const hb::shared::net::unequip_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot change equipment - only revive
		}
		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end() || found->location != location_equipped)
		{
			log::warning("unequip from character {} for item guid {} that is not equipped (ignored)",
			             session.character_id, request.guid);
			return;
		}
		// flip location back to the bag ONLY: pos_x/pos_y/pos_z were preserved through the equip (equip writes
		// only `location`), so the item returns to the exact slot it left from. Do not touch the coords here.
		found->location = location_inventory;
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		m_player.update("player_items",
		                {{"location", static_cast<std::int64_t>(location_inventory)}, {"last_updated", now}},
		                {{"guid", static_cast<std::int64_t>(request.guid)}});
		log::info("inventory: character {} unequipped item guid {}", session.character_id, request.guid);
		send_inventory_snapshot(session);
		broadcast_equipment_change(session); // observers drop the piece from the player's overlay
	}

	void world_runtime::handle_use_item(client_session& session, const hb::shared::net::use_item_request& request,
	                                    double now)
	{
		namespace game = hb::shared::game;
		if (session.dead)
		{
			return; // a dead player cannot drink/use items - only revive
		}
		constexpr auto on_use = static_cast<int>(game::effect_trigger::on_use);
		constexpr auto no_effect = static_cast<int>(game::item_effect::none);

		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end())
		{
			log::warning("use from character {} for unowned item guid {} (ignored)", session.character_id,
			             request.guid);
			return;
		}
		const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		if (def == nullptr || def->effect_type != on_use || def->effect_id == no_effect)
		{
			// not a usable item (no on_use effect): the client should not have offered "use". Ignore silently.
			return;
		}
		// broken gate: a 0-durability item cannot be used until repaired (consumables are indestructible today,
		// so this guards the future destructible-usable item alongside the equip gate).
		if (found->max_durability > 0 && found->current_durability == 0)
		{
			send_action_notice(session, hb::shared::net::notice_code::item_broken);
			return;
		}

		// per-EFFECT cooldown (the cooldown lives on the effect, so every item running it shares one): reject
		// while it is still cooling down, with a brief notice to the player. Its clock is the wall clock in
		// milliseconds - the one millisecond wall clock left, and in memory only - which is NOT the monotonic
		// loop `now` the effect itself runs on, hence the two names.
		const unix_time::unix_millis now_ms = unix_time::now_unix_millis();
		const effect_definition* eff = m_items.effect_of(def->effect_id);
		const int cooldown_ms = eff != nullptr ? eff->cooldown_ms : 0;
		unix_time::unix_millis& ready_at = session.effect_cooldown_until_ms[def->effect_id];
		if (now_ms < ready_at)
		{
			send_action_notice(session, hb::shared::net::notice_code::on_cooldown);
			return;
		}

		// run the effect, arm the cooldown, then consume one usage of the unit and re-send the inventory
		apply_item_effect(session, *def, now);
		ready_at = now_ms + std::chrono::milliseconds(cooldown_ms);
		consume_item_usage(session, *found, *def, std::chrono::floor<std::chrono::seconds>(now_ms));
		send_inventory_snapshot(session);
		log::info("inventory: character {} used item guid {} (effect {})", session.character_id, request.guid,
		          def->effect_id);
	}

	void world_runtime::apply_item_effect(client_session& session, const item_definition& def, double now)
	{
		namespace game = hb::shared::game;
		switch (static_cast<game::item_effect>(def.effect_id))
		{
		case game::item_effect::heal:
		{
			// roll [value1, value2] inclusive and hand it to THE health path as a positive delta: it clamps to
			// the pool and streams the new HP so the client's bar updates. A roll at full HP heals 0 but still
			// spends the potion (authentic). Healing shares the damage function on purpose - the two outcome
			// kinds are one vocabulary, and a heal that grew its own entry point would be the second path this
			// refactor exists to prevent.
			const int amount = m_roll.range(def.effect_value1, def.effect_value2);
			apply_health_delta(session, amount, health_source{}, nullptr, now);
			log::info("effect: character {} healed {} -> hp {}/{}", session.character_id, amount,
			          session.current_hp, session.max_hp);
			break;
		}
		case game::item_effect::satiate_hunger:
		{
			// roll [value1, value2] as a PERCENT of max hunger and add it, clamped to the max, then stream the new
			// hunger so the client's bar updates. Eating at full hunger restores 0 but still spends the food.
			const int percent = m_roll.range(def.effect_value1, def.effect_value2);
			const int gain = std::max(0, static_cast<int>(session.max_hunger * percent / hunger_percent_divisor));
			session.hunger = std::min(session.max_hunger, session.hunger + gain);
			send_player_vitals(session);
			log::info("effect: character {} ate for +{}% ({}) -> hunger {}/{}", session.character_id, percent, gain,
			          session.hunger, session.max_hunger);
			break;
		}
		case game::item_effect::none:
		default:
			break;
		}
	}

	void world_runtime::send_player_vitals(client_session& session)
	{
		hb::shared::net::vitals_update vitals;
		vitals.mp = session.current_mp;
		vitals.max_mp = session.max_mp;
		vitals.sp = session.current_sp;
		vitals.max_sp = session.max_sp;
		vitals.hunger = session.hunger;
		vitals.max_hunger = session.max_hunger;
		session.conn.queue_message(vitals.serialize());
	}

	void world_runtime::consume_item_usage(client_session& session, hb::shared::net::inventory_item& item,
	                                       const item_definition& def, unix_time::unix_seconds now)
	{
		// max_usage is how many activations one unit survives. The per-instance usage_count lives in player_items
		// (server-only, never on the wire): read it, count this activation, and when it reaches max_usage destroy
		// one unit - a stack loses one and the next unit starts fresh, the last unit's row is deleted. max_usage
		// <= 0 means "spend the whole unit every use" (a single-use item that never tracks partial charges).
		// NOTE: usage_count is not yet carried through drop/pickup (ground_items defaults it to 0), so a partly
		// used multi-charge unit dropped on the ground resets - harmless while every consumable is max_usage 1.
		const std::int64_t guid = static_cast<std::int64_t>(item.guid);
		const std::vector<hb::shared::db::row> rows =
			m_player.select("player_items", {"usage_count"}, {{"guid", guid}});
		int usage_count = rows.empty() ? 0 : static_cast<int>(as_int64(rows.front().at("usage_count")));
		++usage_count;
		const bool unit_spent = def.max_usage <= 0 || usage_count >= def.max_usage;
		if (!unit_spent)
		{
			m_player.update("player_items",
			                {{"usage_count", static_cast<std::int64_t>(usage_count)},
			                 {"last_updated", unix_time::to_db(now)}},
			                {{"guid", guid}});
			return;
		}
		if (item.quantity > 1)
		{
			item.quantity = static_cast<std::uint32_t>(item.quantity - 1);
			m_player.update("player_items",
			                {{"quantity", static_cast<std::int64_t>(item.quantity)},
			                 {"usage_count", static_cast<std::int64_t>(0)},
			                 {"last_updated", unix_time::to_db(now)}},
			                {{"guid", guid}});
			return;
		}
		// the last unit is gone: delete the row and drop it from the live inventory (capture the guid by value
		// first - the erase invalidates `item`)
		const std::uint64_t remove_guid = item.guid;
		m_player.remove("player_items", {{"guid", guid}});
		std::erase_if(session.inventory,
		              [&](const hb::shared::net::inventory_item& owned) { return owned.guid == remove_guid; });
	}

	int world_runtime::bag_item_count(const client_session& session) const
	{
		int count = 0;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location == location_inventory)
			{
				++count;
			}
		}
		return count;
	}

	int world_runtime::bag_item_load(const client_session& session) const
	{
		// the cap counts every carried item, so a STACK contributes its full quantity (not one per row) - unlike
		// bag_item_count above, which counts rows for the panel-slot fan-out. Currency (gold) is the exception: it
		// stacks freely and never counts toward the bag cap.
		using hb::shared::game::item_type;
		int load = 0;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_inventory)
			{
				continue;
			}
			// item_type is definitional (no longer on the slimmed inventory_item); resolve it from the def so
			// currency (gold) can be excluded from the cap. An unknown def counts as a normal item (conservative).
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def != nullptr && static_cast<item_type>(def->item_type) == item_type::currency)
			{
				continue;
			}
			load += item.quantity;
		}
		return load;
	}

	world_runtime::bag_slot world_runtime::next_bag_slot(const client_session& session) const
	{
		// THE FAN: successive acquisitions walk a pickup_fan_columns-wide grid centred on the panel, so a run of
		// pickups spreads out instead of stacking on one pixel. bag_item_count is the ROW count (a stack is one
		// row), which is what makes the walk advance once per visible icon.
		const int slot_index = bag_item_count(session);
		bag_slot slot;
		slot.x = inventory_center_x +
		         ((slot_index % pickup_fan_columns) - pickup_fan_columns / 2) * pickup_fan_step;
		slot.y = inventory_center_y +
		         ((slot_index / pickup_fan_columns) - pickup_fan_columns / 2) * pickup_fan_step;
		// ON TOP OF EVERYTHING ALREADY IN THE BAG, so the newest item draws over the rest rather than under it.
		for (const hb::shared::net::inventory_item& owned : session.inventory)
		{
			if (owned.location == location_inventory)
			{
				slot.z = std::max(slot.z, static_cast<int>(owned.pos_z) + 1);
			}
		}
		slot.z = std::min(slot.z, inventory_pos_z_max);
		return slot;
	}

	void world_runtime::send_action_notice(client_session& session, hb::shared::net::notice_code code)
	{
		hb::shared::net::action_notice notice;
		notice.code = static_cast<std::uint16_t>(code);
		session.conn.queue_message(notice.serialize());
	}

	hb::shared::net::ground_item_appeared world_runtime::make_ground_item_appeared(const ground_item& item) const
	{
		hb::shared::net::ground_item_appeared message;
		message.ground_instance_id = item.instance_id;
		message.x = static_cast<std::int16_t>(item.x);
		message.y = static_cast<std::int16_t>(item.y);
		message.z = static_cast<std::uint16_t>(item.z);
		message.item_id = static_cast<std::uint32_t>(item.item_id);
		// THE WIRE STILL SPEAKS OBJECT IDS AND MILLISECONDS (protocol.h, ground_item_appeared): the stored owner is
		// a CHARACTER, so it is sent as that character's live object id - or 0 while they are offline, which is
		// the accepted at-most-one-window mismatch the protocol comment describes. The deadline is sent whether or
		// not the owner is online, since it is the same instant either way.
		if (item.owner_character_id.has_value())
		{
			if (const client_session* owner = find_session_by_character(*item.owner_character_id))
			{
				message.owner_id = owner->entity.id();
			}
		}
		if (item.owner_protect_until.has_value())
		{
			message.owner_protect_until = unix_time::to_wire_millis(*item.owner_protect_until);
		}
		message.quantity = static_cast<std::uint32_t>(item.quantity);
		// display_id + internal name are DEFINITIONAL - the client resolves them from the items cache by item_id
		return message;
	}

	world_runtime::ground_item_windows world_runtime::ground_windows_for(unix_time::unix_millis now,
	                                                                     std::chrono::milliseconds lifetime,
	                                                                     std::chrono::milliseconds owner_protect,
	                                                                     bool owned)
	{
		ground_item_windows windows;
		windows.dropped_at = std::chrono::floor<std::chrono::seconds>(now);
		windows.despawn_at = unix_time::deadline_after(now, lifetime);
		if (owned)
		{
			windows.owner_protect_until = unix_time::deadline_after(now, owner_protect);
		}
		return windows;
	}

	bool world_runtime::clamp_ground_windows(ground_item& item, unix_time::unix_millis now,
	                                         std::chrono::milliseconds lifetime,
	                                         std::chrono::milliseconds owner_protect)
	{
		bool clamped = false;
		const unix_time::unix_seconds latest_despawn = unix_time::deadline_after(now, lifetime);
		if (item.despawn_at > latest_despawn)
		{
			item.despawn_at = latest_despawn;
			clamped = true;
		}
		if (item.owner_protect_until.has_value())
		{
			const unix_time::unix_seconds latest_protect = unix_time::deadline_after(now, owner_protect);
			if (*item.owner_protect_until > latest_protect)
			{
				item.owner_protect_until = latest_protect;
				clamped = true;
			}
		}
		return clamped;
	}

	void world_runtime::load_ground_items()
	{
		m_ground_items.clear();
		std::size_t resumed = 0;
		std::size_t removed = 0;
		std::size_t clamped = 0;
		const unix_time::unix_millis now = unix_time::now_unix_millis();
		const std::chrono::milliseconds lifetime{m_ground.lifetime_ms};
		const std::chrono::milliseconds owner_protect{m_ground.owner_protect_ms};
		for (const hb::shared::db::row& row : m_gamedata.select("ground_items", {}, {}))
		{
			ground_item item;
			item.instance_id = static_cast<std::uint32_t>(as_int64(row.at("ground_instance_id")));
			item.item_id = static_cast<int>(as_int64(row.at("item_id")));
			item.map_name = std::get<std::string>(row.at("map"));
			item.x = static_cast<int>(as_int64(row.at("x")));
			item.y = static_cast<int>(as_int64(row.at("y")));
			item.z = static_cast<int>(as_int64(row.at("z")));
			item.quantity = static_cast<int>(as_int64(row.at("quantity")));
			if (const std::optional<std::int64_t> durability = as_nullable_int64(row.at("current_durability")))
			{
				item.current_durability = static_cast<int>(*durability);
			}
			item.owner_character_id = as_nullable_int64(row.at("owner_character_id"));
			item.dropped_at = unix_time::unix_seconds_from_db(as_int64(row.at("dropped_at")));
			item.despawn_at = unix_time::unix_seconds_from_db(as_int64(row.at("despawn_at")));
			if (const std::optional<std::int64_t> protect = as_nullable_int64(row.at("owner_protect_until")))
			{
				item.owner_protect_until = unix_time::unix_seconds_from_db(*protect);
			}
			// resolve the definition (cross-db, validated here like player_items): an unknown id is removed. The
			// boot reference sweep (reference_sweep.cpp) has already deleted such rows before this runs, so this
			// is the backstop for a definition that failed item_service's own load rather than a missing row.
			const item_definition* def = m_items.definition_of(item.item_id);
			if (def == nullptr)
			{
				log::warning("ground item {}: unknown item_id {} (removed)", item.instance_id, item.item_id);
				m_gamedata.remove("ground_items",
				                  {{"ground_instance_id", static_cast<std::int64_t>(item.instance_id)}});
				++removed;
				continue;
			}
			item.display_id = def->display_id;
			item.item_name = def->item_name;
			if (clamp_ground_windows(item, now, lifetime, owner_protect))
			{
				// persisted too, so the clamp is made once rather than re-made (and re-logged) at every boot
				std::optional<std::int64_t> protect;
				if (item.owner_protect_until.has_value())
				{
					protect = unix_time::to_db(*item.owner_protect_until);
				}
				m_gamedata.update("ground_items",
				                  {{"despawn_at", unix_time::to_db(item.despawn_at)},
				                   {"owner_protect_until", nullable_cell(protect)}},
				                  {{"ground_instance_id", static_cast<std::int64_t>(item.instance_id)}});
				++clamped;
			}
			if (item.instance_id >= m_next_ground_item_id)
			{
				m_next_ground_item_id = item.instance_id + 1; // keep the allocator past every persisted id
			}
			m_ground_items.push_back(std::move(item));
			++resumed;
		}
		log::info("ground items: resumed {} item(s), removed {} with unknown definitions, clamped {} deadline(s) "
		          "past the configured window",
		          resumed, removed, clamped);
	}

	void world_runtime::stream_ground_items(client_session& observer)
	{
		namespace game = hb::shared::game;
		const int ox = observer.entity.tile_x();
		const int oy = observer.entity.tile_y();

		// appeared: in range now, not yet known. Stream EVERY item in range (not just tile tops) so the client
		// can reveal the next item the instant a top is taken.
		std::unordered_set<std::uint32_t> in_range_ids;
		in_range_ids.reserve(m_ground_items.size());
		for (const ground_item& item : m_ground_items)
		{
			if (item.map_name != observer.map_name)
			{
				continue;
			}
			if (game::chebyshev_distance(ox, oy, item.x, item.y) > object_aoi_radius_tiles)
			{
				continue;
			}
			in_range_ids.insert(item.instance_id);
			if (known_contains(observer.known_ground_item_ids, item.instance_id))
			{
				continue;
			}
			observer.conn.queue_message(make_ground_item_appeared(item).serialize());
			observer.known_ground_item_ids.push_back(item.instance_id);
		}

		// vanished: known but no longer in range (swap-erase; order does not matter)
		for (std::size_t i = 0; i < observer.known_ground_item_ids.size();)
		{
			const std::uint32_t id = observer.known_ground_item_ids[i];
			if (in_range_ids.contains(id))
			{
				++i;
				continue;
			}
			hb::shared::net::ground_item_vanished message;
			message.ground_instance_id = id;
			observer.conn.queue_message(message.serialize());
			observer.known_ground_item_ids[i] = observer.known_ground_item_ids.back();
			observer.known_ground_item_ids.pop_back();
		}
	}

	void world_runtime::broadcast_ground_item_vanished(std::uint32_t instance_id)
	{
		hb::shared::net::ground_item_vanished message;
		message.ground_instance_id = instance_id;
		for (client_session& observer : m_clients)
		{
			if (observer.entered && known_contains(observer.known_ground_item_ids, instance_id))
			{
				observer.conn.queue_message(message.serialize());
				std::erase(observer.known_ground_item_ids, instance_id);
			}
		}
	}

	void world_runtime::keep_or_remove_owned_stack(client_session& session,
	                                               std::vector<hb::shared::net::inventory_item>::iterator found,
	                                               int remaining, unix_time::unix_seconds now)
	{
		const std::int64_t guid = static_cast<std::int64_t>(found->guid);
		if (remaining <= 0)
		{
			m_player.remove("player_items", {{"guid", guid}});
			session.inventory.erase(found);
		}
		else
		{
			found->quantity = static_cast<std::uint32_t>(remaining);
			m_player.update("player_items",
			                {{"quantity", static_cast<std::int64_t>(remaining)}, {"last_updated", unix_time::to_db(now)}},
			                {{"guid", guid}});
		}
	}

	std::uint32_t world_runtime::spawn_ground_item(const std::string& map_name, int x, int y,
	                                               const item_definition& def, int quantity,
	                                               std::optional<int> durability,
	                                               std::optional<std::int64_t> owner_character_id)
	{
		// THE ONE WAY AN ITEM REACHES THE GROUND. It was inlined in handle_drop and is now shared, because a
		// spell that places an item on a tile (the 1999 Create Food) is the second caller and two of these would
		// be two places to get the z-stack, the per-tile cap, the despawn clock and the observer streaming
		// subtly different. Everything ABOVE the placement - which owned stack to split, whether a worn piece
		// left the equipped set, whose bag snapshot to resend - stays with the caller, because none of it is
		// true of a conjured item.
		//
		// Returns the placed ground_instance_id, or 0 when the tile's stack is already at its cap (the caller
		// answers that however suits it - a notice, a log line, a resolution note).
		int on_tile = 0;
		int top_z = -1;
		for (const ground_item& existing : m_ground_items)
		{
			if (existing.map_name == map_name && existing.x == x && existing.y == y)
			{
				++on_tile;
				top_z = std::max(top_z, existing.z);
			}
		}
		if (on_tile >= m_ground.per_tile_max)
		{
			return 0;
		}

		// WHOLE-SECOND WINDOWS from one wall-clock reading (ground_windows_for): the deadlines ceil, so neither
		// the despawn nor the owner window is ever shorter than worldserver.json asks for.
		const ground_item_windows windows =
			ground_windows_for(unix_time::now_unix_millis(), std::chrono::milliseconds{m_ground.lifetime_ms},
			                   std::chrono::milliseconds{m_ground.owner_protect_ms}, owner_character_id.has_value());
		ground_item item;
		item.instance_id = m_next_ground_item_id++;
		item.item_id = def.id;
		// display_id + internal name are DEFINITIONAL (they are not on the slimmed inventory_item), so they are
		// resolved from the definition here rather than carried in by every caller
		item.display_id = def.display_id;
		item.item_name = def.item_name;
		item.map_name = map_name;
		item.x = x;
		item.y = y;
		item.z = top_z + 1; // the new top of the tile's stack
		item.quantity = quantity;
		item.current_durability = durability;
		item.owner_character_id = owner_character_id; // the owning CHARACTER; nullopt = free for all
		item.dropped_at = windows.dropped_at;
		item.despawn_at = windows.despawn_at;
		item.owner_protect_until = windows.owner_protect_until; // set exactly when there is an owner

		std::optional<std::int64_t> stored_durability;
		if (item.current_durability.has_value())
		{
			stored_durability = static_cast<std::int64_t>(*item.current_durability);
		}
		std::optional<std::int64_t> stored_protect;
		if (item.owner_protect_until.has_value())
		{
			stored_protect = unix_time::to_db(*item.owner_protect_until);
		}
		m_gamedata.insert("ground_items",
		                  {{"ground_instance_id", static_cast<std::int64_t>(item.instance_id)},
		                   {"item_id", static_cast<std::int64_t>(item.item_id)},
		                   {"map", item.map_name},
		                   {"x", static_cast<std::int64_t>(item.x)},
		                   {"y", static_cast<std::int64_t>(item.y)},
		                   {"z", static_cast<std::int64_t>(item.z)},
		                   {"quantity", static_cast<std::int64_t>(item.quantity)},
		                   {"current_durability", nullable_cell(stored_durability)},
		                   {"owner_character_id", nullable_cell(item.owner_character_id)},
		                   {"dropped_at", unix_time::to_db(item.dropped_at)},
		                   {"despawn_at", unix_time::to_db(item.despawn_at)},
		                   {"owner_protect_until", nullable_cell(stored_protect)}});
		const std::uint32_t placed_id = item.instance_id;
		m_ground_items.push_back(std::move(item));

		// stream it to every observer in range on that map (the placer included) by reconciling their sets
		for (client_session& observer : m_clients)
		{
			if (observer.entered && observer.map_name == map_name)
			{
				stream_ground_items(observer);
			}
		}
		return placed_id;
	}

	void world_runtime::handle_drop(client_session& session, const hb::shared::net::drop_item_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot drop items onto the world - only revive
		}
		// any owned item the character carries may be dropped - a bag item, or an EQUIPPED one (dragging gear off
		// the character onto the ground drops it; its equip slot is freed implicitly).
		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end())
		{
			log::warning("drop from character {} for unowned item guid {} (ignored)", session.character_id,
			             request.guid);
			return;
		}
		const bool was_equipped = (found->location == location_equipped);

		const int dx = session.entity.tile_x();
		const int dy = session.entity.tile_y();

		// the definition, needed for the display id and the internal name the ground item carries
		const int item_id_local = static_cast<int>(found->item_id);
		const int quantity_local = static_cast<int>(found->quantity);
		const item_definition* def = m_items.definition_of(item_id_local);
		if (def == nullptr)
		{
			log::warning("drop from character {} for item {} with no definition (ignored)", session.character_id,
			             item_id_local);
			return;
		}

		// how many to drop: the client's picked amount, clamped to what the stack holds; 0 (or over) = the whole
		// stack. A partial drop splits the stack - the source keeps the remainder, only `drop_qty` leaves.
		int drop_qty = static_cast<int>(request.quantity);
		if (drop_qty <= 0 || drop_qty > quantity_local)
		{
			drop_qty = quantity_local;
		}
		const bool drop_all = drop_qty >= quantity_local;

		// PLACE FIRST, then take it out of the bag. The order matters: a tile already at its per-tile cap
		// refuses the placement, and the item must still be in the player's hands when it does - taking it away
		// first and then failing would destroy it. wear travels with the dropped instance, so a broken item
		// cannot be laundered back to full through the ground (a partial drop's remainder keeps the same wear -
		// stacked items never wear anyway); the owner is the dropper's CHARACTER, sent to clients as its live
		// object id, which the client fades for non-owners.
		const std::uint32_t placed = spawn_ground_item(session.map_name, dx, dy, *def, drop_qty,
		                                               static_cast<int>(found->current_durability),
		                                               session.character_id);
		if (placed == 0)
		{
			send_action_notice(session, hb::shared::net::notice_code::ground_tile_full);
			return;
		}
		// split the source: a full drop removes the row + inventory entry; a partial drop keeps the remainder
		keep_or_remove_owned_stack(session, found, drop_all ? 0 : quantity_local - drop_qty,
		                           unix_time::now_unix_seconds());
		send_inventory_snapshot(session); // the bag (and, if it was worn, the equipped set) lost the item
		if (was_equipped)
		{
			broadcast_equipment_change(session); // it left the worn set: observers drop the on-character overlay
		}
		log::info("ground items: character {} dropped {}x item guid {} at {} ({},{}) instance {} (kept {})",
		          session.character_id, drop_qty, request.guid, session.map_name, dx, dy, placed,
		          drop_all ? 0 : quantity_local - drop_qty);
	}

	void world_runtime::handle_pickup(client_session& session, const hb::shared::net::pickup_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot pick up items - only revive
		}
		// a status that blocks picking up (status_effects.blocks_pickup). IT ANSWERS NOW: the compromise this
		// used to make - stay silent rather than say something untrue, because the frozen notice_code set had
		// no "a status is stopping you" value and item_gone would have claimed the item vanished - was ended by
		// notice_code::status_forbids, which is the value that was missing. Nothing seeded today sets
		// blocks_pickup, so this is a rule that answers correctly the first time it can fire rather than one
		// that had to be caught failing in play.
		if (gates_of(session.statuses).blocks_pickup)
		{
			log::debug("pickup refused: player {} is gated by a status", session.entity.id());
			send_action_notice(session, hb::shared::net::notice_code::status_forbids);
			return;
		}
		static_cast<void>(request.ground_instance_id); // the server re-resolves the authoritative top, ignoring it

		// THE WHOLE BODY OF THIS HANDLER MOVED INTO take_top_ground_item, AND THE MOVE IS THE POINT.
		// Possession (#26) is a REMOTE pickup - the user: "as if they were standing on the tile and using
		// pickup" - so the two must be the same code or they will disagree about bag caps, stack merging, the
		// currency exemption, durability restoration and the vanish broadcast within a month. What is left here
		// is the two things that are true of a HAND pickup and of nothing else: it happens on your own tile,
		// and blocks_pickup gates it.
		std::string detail;
		static_cast<void>(take_top_ground_item(session, session.map_name, session.entity.tile_x(),
		                                       session.entity.tile_y(), true, detail));
	}

	bool world_runtime::take_top_ground_item(client_session& session, const std::string& map_name, int x,
	                                         int y, bool enforce_owner_window, std::string& detail)
	{
		namespace game = hb::shared::game;
		const int px = x;
		const int py = y;

		// re-resolve the TOP (highest z) item on the named tile
		ground_item* top = nullptr;
		for (ground_item& item : m_ground_items)
		{
			if (item.map_name == map_name && item.x == px && item.y == py &&
			    (top == nullptr || item.z > top->z))
			{
				top = &item;
			}
		}
		if (top == nullptr)
		{
			detail = "nothing on the tile";
			send_action_notice(session, hb::shared::net::notice_code::item_gone);
			return false;
		}

		const unix_time::unix_millis now_ms = unix_time::now_unix_millis();
		const std::int64_t now = unix_time::to_db(std::chrono::floor<std::chrono::seconds>(now_ms)); // row stamps
		// owner window: before owner_protect_until, only the owning CHARACTER may take it. Compared by character
		// id, so a relogged owner keeps their claim - which an object-id comparison could not honour.
		//
		// POSSESSION RESPECTS IT TOO (enforce_owner_window is true at both call sites today, and the parameter
		// exists so that decision is visible rather than assumed). "It's like a thief spell" is about reaching
		// past DISTANCE and past whoever is standing on the loot - not about defeating the few seconds a kill's
		// own drops belong to the killer. Letting a spell bypass it would make the window meaningless, since
		// the spell is cheaper than walking there. If the user wants the theft to be total, this is the one
		// argument to flip and it needs no other change.
		if (enforce_owner_window && top->owner_character_id.has_value() &&
		    *top->owner_character_id != session.character_id && top->owner_protect_until.has_value() &&
		    now_ms < *top->owner_protect_until)
		{
			detail = "still inside the owner's protection window";
			send_action_notice(session, hb::shared::net::notice_code::not_owner_yet);
			return false;
		}
		const item_definition* def = m_items.definition_of(top->item_id);
		if (def == nullptr)
		{
			detail = "the ground instance names an item that is not in the catalog";
			send_action_notice(session, hb::shared::net::notice_code::item_gone);
			return false;
		}
		// bag cap: stacks count toward it by quantity, so refuse a pickup that would push the carried total past the
		// cap (no partial pickup yet - it is all-or-nothing). CURRENCY (gold) is the exception: it stacks freely and
		// is always pickable, never blocked by a full bag.
		const bool is_currency = def->item_type == static_cast<int>(hb::shared::game::item_type::currency);
		if (!is_currency && bag_item_load(session) + static_cast<int>(top->quantity) > m_ground.inventory_item_max)
		{
			detail = "the taker's bag is full";
			send_action_notice(session, hb::shared::net::notice_code::inventory_full);
			return false;
		}

		// stack merging: top up existing bag stacks of the same item before minting a new one (stackable items
		// only - max_stack 1 never merges, -1 = unlimited). Re-picking-up what you dropped, or a partial pickup,
		// coalesces back into your existing stack instead of littering the bag with a duplicate; only the leftover
		// that overflows the stacks (or a non-stacking item) mints a fresh instance. Compute the distribution
		// first (no writes), so a mint failure below leaves the bag AND the ground item untouched for a retry.
		// the merge cap for an "unlimited" (max_stack < 0) item like gold: quantity rides the wire as u32, so this is
		// just a sane ceiling that keeps the int arithmetic below well clear of overflow (gold in the billions).
		constexpr int unlimited_stack_cap = 1'000'000'000;
		int remaining = static_cast<int>(top->quantity);
		std::vector<std::pair<std::uint64_t, int>> merges; // (existing stack guid, amount to add)
		if (def->max_stack != 1)
		{
			const int cap = def->max_stack < 0 ? unlimited_stack_cap : def->max_stack;
			for (const hb::shared::net::inventory_item& owned : session.inventory)
			{
				if (remaining <= 0)
				{
					break;
				}
				if (owned.location != static_cast<std::uint8_t>(game::item_location::inventory) ||
				    static_cast<int>(owned.item_id) != top->item_id)
				{
					continue;
				}
				const int room = cap - static_cast<int>(owned.quantity);
				if (room <= 0)
				{
					continue;
				}
				const int add = std::min(room, remaining);
				merges.emplace_back(owned.guid, add);
				remaining -= add;
			}
		}

		// the picked instance's durability: uninitialised (NULL) enters at the definition's full durability,
		// anything else is restored exactly as it was dropped (a broken item stays broken)
		const int pickup_durability = top->current_durability.has_value()
		                                  ? std::clamp(*top->current_durability, 0, def->max_durability)
		                                  : def->max_durability;

		// mint the leftover FIRST (the failure-prone op). land it in the MIDDLE of the bag, fanning successive
		// pickups out in a small grid about the centre so they do not perfectly overlap (next_bag_slot - the
		// same placement a shop purchase and a conjured grant get).
		std::int64_t new_guid = -1;
		bag_slot slot;
		if (remaining > 0)
		{
			slot = next_bag_slot(session);
			new_guid = m_player.insert(
				"player_items",
				{{"account_id", session.account_id},
				 {"character_id", session.character_id},
				 {"item_id", static_cast<std::int64_t>(top->item_id)},
				 {"quantity", static_cast<std::int64_t>(remaining)},
				 {"location", static_cast<std::int64_t>(game::item_location::inventory)},
				 {"pos_x", static_cast<std::int64_t>(slot.x)},
				 {"pos_y", static_cast<std::int64_t>(slot.y)},
				 {"pos_z", static_cast<std::int64_t>(slot.z)},
				 {"current_durability", static_cast<std::int64_t>(pickup_durability)},
				 {"obtained_when", now},
				 {"last_updated", now}});
			if (new_guid < 0)
			{
				log::warning("pickup: character {} could not mint a player_items row (insert failed)",
				             session.character_id);
				detail = "the player_items insert failed";
				send_action_notice(session, hb::shared::net::notice_code::item_gone);
				return false; // nothing mutated yet - the ground item stays put for a retry
			}
		}

		// apply the merges to the existing stacks (in-memory + player.db)
		for (const auto& [merge_guid, add] : merges)
		{
			for (hb::shared::net::inventory_item& owned : session.inventory)
			{
				if (owned.guid == merge_guid)
				{
					owned.quantity = static_cast<std::uint32_t>(static_cast<int>(owned.quantity) + add);
					m_player.update(
						"player_items",
						{{"quantity", static_cast<std::int64_t>(owned.quantity)}, {"last_updated", now}},
						{{"guid", static_cast<std::int64_t>(merge_guid)}});
					break;
				}
			}
		}

		// the leftover that did not merge becomes a fresh bag entry
		if (new_guid >= 0)
		{
			// per-instance state only; the client resolves the definition from the items cache by item_id
			hb::shared::net::inventory_item bag_item;
			bag_item.guid = static_cast<std::uint64_t>(new_guid);
			bag_item.item_id = static_cast<std::uint32_t>(top->item_id);
			bag_item.quantity = static_cast<std::uint32_t>(remaining);
			bag_item.location = static_cast<std::uint8_t>(game::item_location::inventory);
			bag_item.pos_x = static_cast<std::int16_t>(slot.x);
			bag_item.pos_y = static_cast<std::int16_t>(slot.y);
			bag_item.pos_z = static_cast<std::uint8_t>(slot.z);
			bag_item.current_durability = static_cast<std::uint16_t>(pickup_durability);
			bag_item.max_durability = static_cast<std::uint16_t>(def->max_durability);
			session.inventory.push_back(bag_item);
		}

		// remove the ground item from the world (db + live list), and tell every observer who knew it
		const int picked_qty = static_cast<int>(top->quantity);
		const std::uint32_t removed_id = top->instance_id;
		m_gamedata.remove("ground_items", {{"ground_instance_id", static_cast<std::int64_t>(removed_id)}});
		std::erase_if(m_ground_items,
		              [&](const ground_item& g) { return g.instance_id == removed_id; });
		broadcast_ground_item_vanished(removed_id);

		send_inventory_snapshot(session);
		detail = std::format("took {}x '{}' (instance {}, {} merged, {} in a new stack)", picked_qty,
		                     def->item_name, removed_id, picked_qty - remaining, remaining);
		log::info("ground items: character {} picked up {}x ground item {} at {} ({},{}) ({} merged, {} in a "
		          "new stack)",
		          session.character_id, picked_qty, removed_id, map_name, px, py, picked_qty - remaining,
		          remaining);
		return true;
	}

	void world_runtime::despawn_ground_items()
	{
		if (m_ground_items.empty())
		{
			return;
		}
		const unix_time::unix_millis now = unix_time::now_unix_millis();
		for (std::size_t i = 0; i < m_ground_items.size();)
		{
			if (now < m_ground_items[i].despawn_at)
			{
				++i;
				continue;
			}
			const std::uint32_t id = m_ground_items[i].instance_id;
			m_gamedata.remove("ground_items", {{"ground_instance_id", static_cast<std::int64_t>(id)}});
			broadcast_ground_item_vanished(id); // observers drop it; does not touch m_ground_items
			m_ground_items[i] = std::move(m_ground_items.back());
			m_ground_items.pop_back();
			// do not advance i: the swapped-in element still needs checking
		}
	}

	world_runtime::client_session* world_runtime::find_session(std::uint32_t object_id)
	{
		for (client_session& client : m_clients)
		{
			if (client.entered && client.entity.id() == object_id)
			{
				return &client;
			}
		}
		return nullptr;
	}

	const world_runtime::client_session* world_runtime::find_session_by_character(std::int64_t character_id) const
	{
		for (const client_session& client : m_clients)
		{
			if (client.entered && client.character_id == character_id)
			{
				return &client;
			}
		}
		return nullptr;
	}

	npc* world_runtime::find_npc(std::uint32_t object_id)
	{
		for (npc& subject : m_npcs)
		{
			if (subject.entity.id() == object_id)
			{
				return &subject;
			}
		}
		return nullptr;
	}

	int world_runtime::mitigated_damage(int raw, int defense) const
	{
		if (raw <= 0)
		{
			return 0;
		}
		if (defense <= 0)
		{
			return std::max(1, raw); // no defense (or none yet, e.g. players pre-armor) - full damage, floored at 1
		}
		// defense removes a FRACTION of the hit, capped: mitigation = min(cap, def/(def+k)). This replaces the old
		// flat subtraction, so a high-defense target is tanky but never immune - a hit always lands for >= 1.
		const double mitigation =
			std::min(m_combat.defense_cap, static_cast<double>(defense) / (defense + m_combat.defense_k));
		return std::max(1, static_cast<int>(std::lround(raw * (1.0 - mitigation))));
	}

	int world_runtime::player_defense(const client_session& session) const
	{
		int defense = 0;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_equipped)
			{
				continue;
			}
			// A BROKEN PIECE PROTECTS NOBODY (the user, 2026-09-08: "we don't want players walking around with
			// broken armor and STILL USING THEM"). The auto-unequip at wear_item and the load-time repair mean
			// this should be unreachable - and it is written anyway, because "unreachable" here rests on every
			// current path and not on a rule. THIS line is the rule; the unequip is the tidiness.
			if (item.max_durability > 0 && item.current_durability == 0)
			{
				continue;
			}
			// the item definition's defense is 0 for anything but armor (item_service enforces the rule), so this
			// naturally sums only worn armor.
			if (const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id)))
			{
				defense += def->defense;
			}
		}
		// plus whatever a live status is lending them (Defense Shield and its greater form). Folded in HERE
		// rather than at the two call sites so a player's defence has exactly one definition and a future
		// third reader cannot get a different answer than melee does. It can go NEGATIVE if a debuff ever
		// authors one, so the total is floored at 0 - mitigated_damage reads a negative defence as "no
		// defence" anyway, but a negative total leaking into a character sheet would be a different bug.
		return std::max(0, defense + status_defense_bonus(session.statuses));
	}

	bool world_runtime::is_retaliating_against(client_session& subject, std::uint32_t aggressor_id, double now)
	{
		// One walk that both answers the question and drops what has expired, so a long session cannot
		// accumulate marks: the surviving list only ever holds the players currently in a fight with this one.
		// Object ids come from a monotonic counter that is never reused within a server run
		// (m_next_object_id++ in handle_world_enter), so a mark left by a player who has since disconnected can
		// name nobody else - it simply never matches again and ages out.
		bool retaliating = false;
		auto keep = subject.aggressors.begin();
		for (auto mark = subject.aggressors.begin(); mark != subject.aggressors.end(); ++mark)
		{
			if (mark->expires_at_seconds <= now)
			{
				continue; // the window closed: forget it
			}
			if (mark->aggressor_id == aggressor_id)
			{
				retaliating = true;
			}
			*keep = *mark;
			++keep;
		}
		subject.aggressors.erase(keep, subject.aggressors.end());
		return retaliating;
	}

	void world_runtime::note_pvp_aggression(client_session& victim, client_session& aggressor, double window_seconds,
	                                        double now)
	{
		if (window_seconds <= 0.0)
		{
			return; // the window is configured off: nobody is ever exempt, so there is nothing worth recording
		}
		const double expiry = now + window_seconds;

		// Is this blow RETALIATION? If the striker already holds a live mark naming the player they just hit,
		// then that player threw the first punch - so this does not make the striker an aggressor, it refreshes
		// the striker's own exemption and the fight stays one fight. Without this branch the second blow of
		// every exchange would mark BOTH sides, the first attacker would be exempt too, and "the first attacker
		// is the criminal" would decide nothing at all.
		if (is_retaliating_against(aggressor, victim.entity.id(), now))
		{
			for (aggression_mark& mark : aggressor.aggressors)
			{
				if (mark.aggressor_id == victim.entity.id())
				{
					mark.expires_at_seconds = expiry;
					break;
				}
			}
			return;
		}

		// An unprovoked blow: the striker becomes (or remains) this victim's aggressor of record, and every
		// further blow pushes the window out again - a long beating never runs the victim's right to answer it
		// out from under them. Deliberately recorded for ANY player-on-player damage, not only the same-faction
		// case .claude/design/combat_design.md phrases the rule around: the record costs nothing, and keeping it
		// unconditional is what makes the exemption still correct when an operator lifts a PvP gate.
		// drop the victim's closed windows before appending, so the list stays the size of the fight rather
		// than of the session
		std::erase_if(victim.aggressors,
		              [now](const aggression_mark& mark) { return mark.expires_at_seconds <= now; });
		for (aggression_mark& mark : victim.aggressors)
		{
			if (mark.aggressor_id == aggressor.entity.id())
			{
				mark.expires_at_seconds = expiry;
				return;
			}
		}
		victim.aggressors.push_back(aggression_mark{aggressor.entity.id(), expiry});
		log::debug("pvp aggression: player {} struck player {} unprovoked - {} may answer for {:.0f}s with no brand",
		           aggressor.entity.id(), victim.entity.id(), victim.entity.id(), window_seconds);
	}

	bool world_runtime::harm_is_self_inflicted(const health_source& source, std::uint32_t victim_id)
	{
		// By ID, not by pointer: a status tick or a field whose caster is gone carries a causer id with no session,
		// and a pointer comparison there would silently be no comparison. Id 0 is "nothing caused this".
		return source.id != 0 && source.id == victim_id;
	}

	void world_runtime::note_harm_aggression(client_session& victim, const health_source& source, bool harmed,
	                                         double window_seconds, double now)
	{
		// Recorded on HARM, not on the swing: a peace-stance or no-damage-zone attack harms nobody, so it makes nobody
		// an aggressor and buys nobody the right to answer it. The record decides nothing on its own - it is read only
		// when one of the two lands a killing blow (judge_player_kill). A source holding no live session - a creature,
		// or a player who has logged out - is recorded against nobody, because there is no session to hold the mark.
		if (!harmed || source.player == nullptr || harm_is_self_inflicted(source, victim.entity.id()))
		{
			return;
		}
		note_pvp_aggression(victim, *source.player, window_seconds, now);
	}

	void world_runtime::note_status_aggression(client_session& victim, client_session* author,
	                                           const status_source& source, bool affliction, bool applied,
	                                           double window_seconds, double now)
	{
		// --- A HARMFUL STATUS IS AN ATTACK (user, 2026-09-10; spells.md 4.77) ---
		//
		// "Yes, a harmful status is an attack." Before this a status that takes no health - paralyze, confusion, a
		// poison already at its 1-hp floor - opened no window at all, and a victim who killed the caster after an
		// earlier window had lapsed could be branded for defending themselves. It is 4.74's chain of command carried
		// into PvP: the caster answers for what their statuses do.
		//
		// IT INVENTS NOTHING. Every term below is the blow's, because this hands the blow's own rule
		// (note_harm_aggression) a status-shaped harm:
		//
		//   THE SOURCE  the status's recorded author holding their live session - the very health_source the damage
		//               row on the same resolver hands a player victim: {&caster, caster_id} on a cast,
		//               {find_session(field.caster_id), field.caster_id} on a field. A creature or a logged-out
		//               author holds no session and marks nobody, as their blow would not.
		//   SELF        an author applying a status to themselves is not their own aggressor, by the same id test.
		//   FACTION     not a term, exactly as for a blow. Both resolvers ask attack_permission_of BEFORE any outcome
		//               of an offensive spell resolves, so a traveler, an enemy-faction civilian and an invulnerable
		//               target never reach this line, any more than a forbidden blow reaches apply_health_delta. A
		//               non-offensive spell skips that gate for its damage rows too, so the two still agree. Past the
		//               gate a same-faction victim and an enemy-faction one are marked alike, as a blow marks them.
		//   LANDED      a blow that pays 0 opens nothing, and its status twin is a status that changed nothing. A
		//               RESISTED or IMMUNE rider never gets here - both resolvers stop before apply_status, just as
		//               the damage beside it pays 0 - and a reapply the status's policy refuses comes back `applied`
		//               false. A refresh, an overwrite or a stack did change the victim, and refreshes the window as a
		//               second blow does.
		//   BOON        a positive status is not harm (outcome_harms_subject), so a ward is never an attack.
		note_harm_aggression(victim, health_source{author, source.caster_id}, affliction && applied, window_seconds,
		                     now);
	}

	void world_runtime::judge_player_kill(client_session& killer, client_session& victim, double now)
	{
		namespace game = hb::shared::game;

		// WHERE THIS RULE COMES FROM. The 1999 server decides it in ClientKilledHandler
		// (working/reference/original/HGServer/Game.cpp:16070-16155), which routes a player-on-player kill to one of
		// three handlers by the victim's town and criminal count: ApplyPKpenalty (Game.cpp:24877 - the brand),
		// PK_KillRewardHandler (Game.cpp:24964 - a bounty for killing a criminal) or EnemyKillRewardHandler
		// (Game.cpp:24989 - the war kill). Note that ApplyPKpenalty ALSO guards itself: Game.cpp:24886 returns
		// unless the victim's location is aresden/elvine/elvhunter/arehunter, so the traveler branch at
		// Game.cpp:16073-16077 calls it and it does nothing - killing a traveler never actually branded anyone.
		// Our traveler_immunity gate reaches the same end by not letting the blow land at all.
		//
		// WHERE IT DIFFERS. The original has NO aggression record and NO retaliation exemption of any kind:
		// working/reference/original/HGServer/Client.h carries no attacker/aggressor field, and nothing in the kill path
		// asks who swung first. Its only near-relative is the safe-attack-mode escape at Game.cpp:24885, which
		// forgives a kill made with friendly-fire disabled - an accident clause, not self-defense. The exemption
		// below is OURS, from the user's rule ("the first attacker is the criminal") and the window recorded in
		// .claude/design/combat_design.md "Resolved forks" 1.
		if (victim.entity.is_criminal())
		{
			return; // hunting a branded player is sanctioned, never murder (the original pays a bounty here)
		}
		if (victim.entity.get_faction() == game::faction::traveler)
		{
			return; // a traveler is not a protected citizen - the original's ApplyPKpenalty refuses this too
		}
		if (is_retaliating_against(killer, victim.entity.id(), now))
		{
			// SELF-DEFENSE. This victim struck the killer first and the mutual-combat window is still open, so
			// the killing blow closes a fight they started. The brand belongs to whoever opened it.
			log::info("pvp kill: player {} ({}) killed player {} ({}) inside the mutual-combat window - no brand",
			          killer.entity.id(), killer.name, victim.entity.id(), victim.name);
			return;
		}
		// The brand condition itself (.claude/design/combat_design.md section 1 "criminal"): a same-faction victim, or
		// any victim who never opted into PvP. The civilian half is normally unreachable - the symmetric
		// civilian_immunity gate stops an enemy-faction civilian being damaged at all - so it only bites once an
		// operator turns that gate off, which is exactly when it is needed.
		const bool same_faction = killer.entity.get_faction() == victim.entity.get_faction();
		const bool victim_opted_out = victim.entity.get_engagement() == game::engagement::civilian;
		if (!same_faction && !victim_opted_out)
		{
			return; // an enemy-faction combatant: a legitimate war kill (the original's EnemyKillRewardHandler)
		}

		killer.entity.set_criminal_count(killer.entity.get_criminal_count() +
		                                 m_combat.criminal.brand_per_kill);
		// say it to the killer AND to everyone watching them: the brand changes their nameplate, opens them as a
		// target to anyone, and (through compute_relationship's criminal-viewer rule) turns every keeper hostile
		// to them. A flag nobody can see is not a punishment.
		broadcast_status(killer);
		// bank it now rather than at the next world save. A brand is rare, consequential and earned - losing one
		// to a crash would be a fairness fault, not a lost convenience.
		save_player(killer);
		log::info("pvp kill: player {} ({}) murdered player {} ({}) - criminal count now {}", killer.entity.id(),
		          killer.name, victim.entity.id(), victim.name, killer.entity.get_criminal_count());
	}

	world_runtime::health_source world_runtime::struck_by(client_session& attacker)
	{
		return health_source{&attacker, attacker.entity.id()};
	}

	world_runtime::health_source world_runtime::struck_by(const npc& attacker)
	{
		// a creature attacker contributes only its id: it earns no experience, is never judged for murder, and
		// is not a session anything can be credited to
		return health_source{nullptr, attacker.entity.id()};
	}

	bool world_runtime::apply_health_delta(client_session& victim, int delta, const health_source& source,
	                                       const hb::shared::net::attack_event* swing, double now)
	{
		namespace game = hb::shared::game;

		// A change is HARMFUL when it takes health away and RESTORATIVE when it gives some back. Zero is
		// neither, and it is a real case rather than a degenerate one: a peace-stance swing and a swing in a
		// no-damage zone both land no blow, yet both still announce the motion and still refresh the bar.
		const bool harmful = delta < 0;
		const bool restorative = delta > 0;

		if (harmful)
		{
			// taking a blow closes any conversation the victim was holding - the chat ends the moment something
			// connects, whatever connected: a monster, another player, or (later) a spell landing on them
			end_npc_interaction(victim, true);
			// AND IT BREAKS ANY CAST THE VICTIM WAS HOLDING (spells.md 4.35a2). Being hit is one of the six
			// things that end an armed cast, and this is the one place it can be written once: every damage
			// site in the world - a creature's claw, another player's blade, a spell outcome, a status tick,
			// the debug kill - already funnels its blow through here, so a hook per site would be five copies
			// of one rule waiting to fall out of step. Only a NEGATIVE delta qualifies: a heal leaves the
			// wind-up alone, and so does a zero blow (a peace-stance swing, or one inside a no-damage zone),
			// which lands nothing and so takes nothing away.
			//
			// It KEEPS its notice, unlike the player-initiated cancels (spells.md 4.35f): the world took this
			// cast, the player did not choose to drop it, and without the notice their spell would simply
			// evaporate for no visible reason. Same code death and a warp use.
			//
			// Cancelled BEFORE the health is applied, so a lethal blow cancels exactly once: this call empties
			// the cast state, and the kill_player below - which cancels for its own reasons - then finds
			// nothing armed and returns without broadcasting a second retraction or printing a second notice.
			// It also means the caster's own resolved spell can never cancel its own arm on the self-damage
			// path: resolve_pending_casts clears cast_armed before it resolves, so there is nothing left here
			// for the resulting outcome to take.
			cancel_cast(victim, hb::shared::net::notice_code::cast_interrupted);

			// AND IT RELEASES ANY HOLD THAT BREAKS ON DAMAGE (world.db 0096; spells.md 4.50 item 15). Hold
			// Person is the whole reason this exists - "released by damage", against Paralyze which is not -
			// and it belongs HERE for exactly the reason the cast cancel one line above does: this is the
			// single funnel every blow already passes through, so a hook per damage site would be five copies
			// of one rule. It is the same three-way reading of the delta, too: a heal and a zero blow leave the
			// hold standing.
			//
			// BROADCAST IMMEDIATELY rather than at the end, so the victim's icon bar and everyone else's view
			// of their body lose the hold in the same message order the hp bar arrives in. If the blow turns
			// out to be lethal, kill_player sheds the set and broadcasts what survived a moment later - both
			// messages carry the COMPLETE set, so the second simply supersedes the first and neither is wrong.
			if (break_statuses_on_damage(victim.statuses, delta))
			{
				// SAYING SO, in the same family as the attack break and the cast break. The third way a status
				// ends was the only silent one, which is why a concealed window closing in the live log had no
				// recorded cause at all and had to be chased down in the source. The CAUSER is named as well as
				// the blow, because "who broke it" is the first question asked of a hold or a concealment that
				// ended - and unlike the other two sites the victim did not do it to themselves.
				log::debug("statuses: player {} broke a status by taking {} damage from {}", victim.entity.id(),
				           -delta, source.id);
				broadcast_status_effects(victim.entity.id(), victim.statuses, now);
			}
		}

		victim.current_hp = std::clamp(victim.current_hp + delta, 0, victim.max_hp);
		// only a change that does not RESTORE can kill. That reading (rather than "harmful and at zero") keeps
		// a heal at 0 hp from ever being mistaken for a death, and still lets a blow that takes exactly what is
		// left kill - which is what the debug kill is.
		const bool killed = !restorative && victim.current_hp <= 0;

		// --- SELF-DAMAGE IS NOT PvP, AND MUST NEVER ENTER THE PvP RECORD ---
		//
		// A player can now hurt themselves for real: they stand in their own fire field (apply_field_cell_tick)
		// or take their own self-targeted offensive spell. Without this the aggression record would list a
		// player as THEIR OWN aggressor, and judge_player_kill would be asked to rule on a murder where the
		// killer and the victim are one person. It happens to survive that today only by accident - the
		// self-mark makes is_retaliating_against answer true, so the brand is skipped as "self-defense" - and
		// that accident evaporates the moment mutual_combat_window_seconds is configured to 0, at which point
		// dying in your own field would BRAND YOU A MURDERER for killing yourself. Killing yourself is not a
		// crime and self-defense is not the reason; the reason is that there is no second party at all.
		//
		// Keyed on the ID rather than on the session pointer so it holds for a source that carries a causer id
		// with no live session (a status tick, a field whose caster is gone), where the pointer is null and the
		// comparison would silently be no comparison.
		const bool self_inflicted = harm_is_self_inflicted(source, victim.entity.id());
		// open (or refresh) the mutual-combat window between these two. The rule lives in note_harm_aggression so a
		// harmful STATUS is judged by the same words as this blow (spells.md 4.77) rather than by a copy of them.
		note_harm_aggression(victim, source, harmful, m_combat.criminal.mutual_combat_window_seconds, now);
		if (harmful && !killed)
		{
			// a surviving hit staggers the player: their moves are rejected while the hit animation plays (the
			// client also plays the flinch + locks input). Match the block to the player's hit-animation duration.
			victim.flinch_until =
				now + victim.entity.action_duration(static_cast<std::uint8_t>(game::entity_action::hit));
		}
		// --- TARGET INHERITANCE, BOTH HALVES, FOR A PLAYER VICTIM (user, 2026-09-08) ---
		//
		// THE OFFENSIVE HALF is the same rule the creature overload states: the attacker's summons take
		// whatever their owner just harmed, and here the thing harmed is another player.
		//
		// THE DEFENSIVE HALF is the case the user did NOT name, and it is answered YES - a bodyguard that
		// watches its owner get hit is not a bodyguard. It is behind combat.spells.summon_defends_summoner so
		// it can be switched off without a rebuild, precisely because it is the half nobody asked for.
		//
		// SELF-INFLICTED DAMAGE FIRES NEITHER, and that is what `self_inflicted` is already doing for the PvP
		// record two blocks up: a player standing in their own fire field is reported here as both the source
		// and the victim, so without it the defensive half would set a caster's whole pack on the caster.
		// summon_inherit_verdict refuses it a second time (owner_is_target) - two locks, because this one is a
		// pet mauling its owner and it must not depend on either lock alone.
		if (harmful && !killed && !self_inflicted)
		{
			if (source.player != nullptr)
			{
				summons_engage(*source.player, victim.entity.id(), false, now);
			}
			if (source.id != 0)
			{
				summons_engage(victim, source.id, true, now);
			}
		}

		// ANNOUNCE, then push the bar, then die - the order every inline site used, and the order the wire
		// depends on: the killed flag rides the motion, so a death broadcast that overtook the blow would play
		// the corpse before the swing that made it.
		if (swing != nullptr)
		{
			hb::shared::net::attack_event event = *swing;
			// the damage DEALT, not the amount that fit: overkill reports in full, exactly as it always has
			event.damage = harmful ? -delta : 0;
			event.killed = killed ? 1 : 0;
			broadcast_attack(event);
		}
		// the victim's bar AND every observer's copy of it - a damage number says how much was taken, only this
		// says how much is left. Sent for every call, blow or not, because that is what the inline sites did.
		broadcast_entity_hp(victim);

		if (killed)
		{
			if (source.player != nullptr && !self_inflicted)
			{
				// judge the kill BEFORE the death is applied: judge_player_kill reads the victim's criminal count
				// and faction as they stood when the blow landed, and kill_player is about to shed one count off
				// that same victim (the death decay). Judging afterwards would let a criminal victim's last count
				// expire into innocence and turn a bounty into a murder.
				//
				// A SELF-KILL IS NEVER JUDGED: burning to death in your own field is a death, not a murder, and
				// there is no second party for the brand to belong to (see the note above the aggression record).
				judge_player_kill(*source.player, victim, now);
			}
			kill_player(victim, now);
		}
		return killed;
	}

	bool world_runtime::apply_health_delta(npc& victim, int delta, const health_source& source,
	                                       const hb::shared::net::attack_event* swing, double now)
	{
		namespace game = hb::shared::game;

		const bool harmful = delta < 0;
		const bool restorative = delta > 0;

		// A CREATURE'S HOLD BREAKS ON THE SAME SIGNAL A PLAYER'S DOES. Hold Person's spec is "the player or
		// entity" (spells.md 4.50 item 15), and a creature's statuses go through their own gates in the AI
		// loop - so leaving this out would give a held creature an unbreakable hold while a held player's
		// broke, from one column, with nothing on screen to say why. Broadcast before the health call so the
		// order matches the player overload; a lethal blow's kill_creature sheds and re-announces the set.
		if (harmful && break_statuses_on_damage(victim.statuses, delta))
		{
			// The creature half of the same line, so the two overloads are as symmetrical in the log as they
			// are in the code - a held creature that is freed by a blow has to be as visible as a held player.
			log::debug("statuses: creature {} broke a status by taking {} damage from {}", victim.entity.id(),
			           -delta, source.id);
			broadcast_status_effects(victim.entity.id(), victim.statuses, now);
		}

		victim.current_hp = std::clamp(victim.current_hp + delta, 0, victim.max_hp);
		const bool killed = !restorative && victim.current_hp <= 0;

		if (harmful && !killed)
		{
			// a surviving hit staggers the creature: it cannot move or strike while its hit animation plays (the
			// client plays that flinch on the impact). Match the block to the creature's hit duration.
			victim.flinch_until =
				now + victim.entity.action_duration(static_cast<std::uint8_t>(game::creature_action::hit));
			// retaliation (combat_design sec.10): a creature with NO target yet acquires its attacker on first
			// damage and fights back - single-target, no tag-team (a second attacker cannot steal it while it
			// is already chasing). It retaliates if it can wander (mobile wildlife) OR is aggressive (a town /
			// neutral guard, which may stand its post yet still fight when struck). The PURELY passive fixtures
			// (the practice dummy: wander 0 AND not aggressive) stay a still target. Chase/leash resets it when
			// the attacker is lost. Damage from NOBODY (source id 0) gives it nothing to turn on, so it does not.
			//
			// A SUMMON NEVER RETALIATES AGAINST ITS OWN SUMMONER, and this is a reachable case rather than a
			// theoretical one: an owner's field, splash or corridor lands on whatever is standing beside them,
			// and a pet fighting at their side is the thing most likely to be standing there. Without this
			// line a caster's own fire wall would turn their summon on them - the pet equivalent of the bug
			// ground_field found when a caster walked out of their own flames.
			const bool struck_by_own_summoner =
				victim.is_summon() && source.player != nullptr &&
				source.player->character_id == victim.summoner_character_id;
			if (source.id != 0 && !struck_by_own_summoner && victim.target_id == 0 &&
			    victim.state != npc::ai_state::chase && (victim.wander_radius > 0 || victim.is_aggressive))
			{
				victim.target_id = source.id;
				victim.state = npc::ai_state::chase;
				victim.path.clear();
				victim.path_index = 0;
				victim.next_decision_time = now; // re-plan toward the attacker immediately
			}
		}
		// --- TARGET INHERITANCE, THE OFFENSIVE HALF (*"should attack what the summoner attacks"*) ---
		//
		// HERE, in the damage funnel, rather than in handle_attack - because "engaged" has five entrances and
		// this is the one they all pass through: a melee swing, a spell outcome, a field cell tick, a status
		// tick and the debug kill. A hook in the attack handler would have covered the swing and quietly
		// missed every spell, which is the half of the game a summoner actually plays.
		//
		// It also gets the DEFINITION of engagement right for free: `harmful` is a negative delta, so a
		// peace-stance swing (zero damage) and a swing inside a no-damage zone set nobody's pet on anybody -
		// which is correct, because neither of those is an attack that landed.
		//
		// NOT ON THE KILLING BLOW. The victim is still `dead == false` at this point (kill_creature runs
		// below), so without the guard a lethal hit would set every summon on a body that is about to become
		// a corpse - they would spend a decision tick pathing at it and drop it as invalid on the next one.
		if (harmful && !killed && source.player != nullptr)
		{
			summons_engage(*source.player, victim.entity.id(), false, now);
		}

		if (swing != nullptr)
		{
			hb::shared::net::attack_event event = *swing;
			event.damage = harmful ? -delta : 0;
			event.killed = killed ? 1 : 0;
			broadcast_attack(event);
		}
		// NO entity_hp for a creature: its hp has never been streamed (there are no creature health bars yet),
		// and inventing the push here would be a wire change wearing a refactor's clothes.

		if (killed)
		{
			if (source.player != nullptr)
			{
				// award the killer this instance's worth (computed from its rolled difficulty), then drop it. Gold
				// drops are authored (gold_min/max) but not granted yet - there is no inventory/currency system, so
				// a kill pays experience only for now. A creature that kills a creature is paid nothing.
				const creature_template* tmpl = m_creatures.template_of(victim.creature_id);
				if (tmpl != nullptr)
				{
					grant_experience(*source.player, creature_experience_award(victim, *tmpl));
				}
			}
			kill_creature(victim, now);
		}
		return killed;
	}

	int world_runtime::apply_pool_delta(client_session& subject, hb::shared::game::stat_pool pool, int delta)
	{
		namespace game = hb::shared::game;

		// HP IS NOT ROUTED HERE, deliberately. apply_health_delta is not "the same arithmetic on a different
		// field": it kills, judges a murder, cancels an armed cast, ends a conversation, staggers the victim and
		// broadcasts the bar to every observer. Duplicating even the clamp here would be the start of a second
		// HP path, which is exactly what the shared damage funnel exists to prevent - so this refuses and the
		// caller sends an hp change to apply_health_delta instead.
		int* current = nullptr;
		int maximum = 0;
		switch (pool)
		{
		case game::stat_pool::mp:
			current = &subject.current_mp;
			maximum = subject.max_mp;
			break;
		case game::stat_pool::sp:
			current = &subject.current_sp;
			maximum = subject.max_sp;
			break;
		case game::stat_pool::hp:
			log::warning("pools: player {} - an hp change reached apply_pool_delta; hp belongs to "
			             "apply_health_delta and nothing was applied",
			             subject.entity.id());
			return 0;
		case game::stat_pool::none:
			return 0;
		}

		// WHAT WAS ACTUALLY APPLIED, not what was asked for: a restore into a full pool legitimately applies 0
		// (and still spends the mana - the same rule a potion drunk at full health follows), and a drain can
		// only ever take what is there. Reporting the requested number instead would make the log and the
		// player's bar disagree.
		const int before = *current;
		*current = std::clamp(before + delta, 0, maximum);
		const int applied = *current - before;
		if (applied != 0)
		{
			// MP and SP are OWNER-PRIVATE on this wire - they travel in vitals_update and are never broadcast
			// the way entity_hp is - so this is the whole announcement, and there is no observer half to send.
			send_player_vitals(subject);
		}
		return applied;
	}

	int world_runtime::apply_pool_delta(npc& subject, hb::shared::game::stat_pool pool, int delta)
	{
		namespace game = hb::shared::game;

		// A creature carries mp (npc.h) and carries NO sp at all. An sp change on one therefore applies nothing
		// rather than inventing a pool the entity does not have - the caller reports the miss.
		if (pool != game::stat_pool::mp)
		{
			return 0;
		}
		const int before = subject.current_mp;
		subject.current_mp = std::clamp(before + delta, 0, subject.max_mp);
		// no stream: a creature's mp has never been on the wire, and pushing it here would be a wire change
		// wearing a refactor's clothes (the same reasoning the creature hp path already records).
		return subject.current_mp - before;
	}

	void world_runtime::handle_attack(client_session& session, const hb::shared::net::attack_request& request,
	                                  double now)
	{
		namespace game = hb::shared::game;

		// dead: a killed player cannot swing until they revive (the client locks input; enforced here too)
		if (session.dead)
		{
			return;
		}

		// an armed cast roots the caster and occupies them: a cast is not interruptible by the caster's own
		// swing, so an attack request during one is simply dropped (the client should not send it).
		if (session.cast_armed)
		{
			return;
		}
		// a status that blocks attacking (status_effects.blocks_attack). IT ANSWERS NOW, where it used to be
		// silent on the ground that the client "already knows it is afflicted" - which was never true of the
		// player's own attempt to swing, and is not true of the affliction either (the client agent reports
		// that `inhibited` has no icon symbol at all). notice_code::status_forbids is the value that was
		// missing; it names the rule rather than the action, so this gate, the two cast gates and the pickup
		// gate all use the one code.
		//
		// It stays SILENT for the two refusals above it, which are different in kind: `dead` and `cast_armed`
		// are states the client already renders and drives its own input lock from.
		const status_gates attack_gates = gates_of(session.statuses);
		if (attack_gates.blocks_attack)
		{
			log::debug("attack refused: player {} is gated by a status", session.entity.id());
			send_action_notice(session, hb::shared::net::notice_code::status_forbids);
			return;
		}

		// swing-speed floor: a player may not swing again until (the swing duration minus a small grace) has
		// elapsed. The grace absorbs server-tick quantization + client frame jitter so a swing the client paced
		// to its animation ALWAYS lands (no "swing twice, one registers" race); 600ms swing - 150ms grace =
		// 450ms, which also matches the original's anti-speedhack attack floor. Dropped silently if too soon.
		// A slowing status stretches the floor by speed_scale, the same way it stretches the movement floor.
		const double swing_floor_seconds =
			std::max(0.0, static_cast<double>(m_combat.attack_swing_ms) / milliseconds_per_second -
			                  attack_swing_grace_seconds) *
			attack_gates.speed_scale;
		if (now - session.last_attack_seconds < swing_floor_seconds)
		{
			return;
		}

		// The per-swing stance LATCH. stance_change_request is now the primary channel for the pose, but this
		// stays: a client that swings while claiming a stance is telling the truth about the stance whether or
		// not its explicit message arrived, so this is the safety net for a stance_change_request that was
		// refused, dropped, or never sent. Adopt it as the authoritative pose and stream the change before the
		// swing resolves, so the weapon comes out on the same flush as the blow. Deliberately AFTER the swing
		// floor: a hostile client can then flip the stance at most once per swing interval, which is what bounds
		// how often THIS path can broadcast (the explicit path has its own floor). It is also deliberately
		// before the target checks - the player really is in that stance whether or not the swing is valid.
		adopt_combat_stance(session, request.stance != stance_peace);

		// Resolve the target: a CREATURE first (the common case), else another PLAYER. A player may never
		// target itself - find_session would happily hand back the attacker and it would swing at its own body.
		npc* target_npc = find_npc(request.target_id);
		client_session* target_player = nullptr;
		if (target_npc == nullptr && request.target_id != session.entity.id())
		{
			target_player = find_session(request.target_id);
		}
		if (target_npc == nullptr && target_player == nullptr)
		{
			// say so: an unresolvable target used to vanish in complete silence, which is what made a swing at
			// a player look like a client bug for as long as this handler was creature-only.
			log::debug("attack dropped: player {} named unresolvable target {}", session.entity.id(),
			           request.target_id);
			return;
		}

		// One flattened view of whichever kind resolved, so every gate below is written once and the two kinds
		// can never drift. Only applying the damage branches on kind.
		const bool target_is_player = target_player != nullptr;
		const game::entity& target_entity =
			target_is_player ? static_cast<const game::entity&>(target_player->entity) : target_npc->entity;
		const std::string& target_map = target_is_player ? target_player->map_name : target_npc->map_name;
		const bool target_dead = target_is_player ? target_player->dead : target_npc->dead;
		// a player's defense is its worn armour plus any status lending it (player_defense sums both); a
		// creature carries a flat template roll, so its status bonus is added here. Read BEFORE the blow
		// lands, so this hit is mitigated by the armour - and the shield - that was actually on.
		const int target_defense =
			target_is_player ? player_defense(*target_player)
			                 : std::max(0, target_npc->defense + status_defense_bonus(target_npc->statuses));

		// a corpse is not a target, and neither is anything standing on another map
		if (target_dead || target_map != session.map_name)
		{
			return;
		}

		// PERMISSION. A separate question from the relationship (which only drives cursors and nameplates):
		// an invulnerable keeper is never damaged; a traveler and a civilian are shielded from player damage
		// by the two symmetric PvP gates; a same-faction or non-hostile target needs the force modifier. The
		// rule lives in shared/game/relationship.h so this gate and the client's cursor cannot disagree, and
		// this side is the authority - the client's version is only an affordance.
		const game::attack_permission permission = game::attack_permission_of(
			game::identity_of_player(session.entity),
			target_is_player ? game::identity_of_player(target_player->entity)
			                 : game::identity_of_creature(target_npc->entity),
			m_combat.pvp);
		if (permission == game::attack_permission::forbidden)
		{
			log::debug("attack refused: player {} may not damage target {} (permission gate)", session.entity.id(),
			           request.target_id);
			return;
		}
		// SAFE ATTACK MODE (spells.md 4.58), and this is an INVERSION of the gate that stood here. It used to
		// read `ctrl_attack == 0` - protection was the default and Ctrl forced through it. It now reads the
		// player's persistent safe mode, sampled at the swing, and the bit means the opposite: 1 protects.
		// The gate itself is unchanged in shape, which is the point - one line decides friendly fire for
		// melee, and the cast path decides it with the same bit read the same way.
		if (permission == game::attack_permission::needs_force && request.safe_attack != 0)
		{
			return; // a neutral/friendly target is protected while safe mode is on; the swing is dropped
		}

		// dealing combat ends any open NPC conversation (the keeper stops talking to a brawler)
		end_npc_interaction(session, true);

		// resolve the swing position by attack type (server-authoritative; a forged/stale out-of-range request
		// is dropped). NOTE: the original's skill-mastery requirement for dash/critical is nullified here - we
		// have no skill system yet, so gating on it would disable them entirely.
		//  - DASH (the original DEF_OBJECTATTACKMOVE): a two-tile lunge. Only from EXACTLY the dash distance;
		//    step the player one tile toward the target (to adjacent), commit + broadcast that move, then strike
		//    from the new position. Move-then-attack, faithful to the original.
		//  - CRITICAL: reaches crit_attack_range - the only attack that overrides the 1-tile hand reach.
		//  - BASIC: adjacent only (hand reach = 1).
		int reach = game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(),
		                                     target_entity.tile_x(), target_entity.tile_y());
		if (request.attack_type == attack_type_dash)
		{
			if (reach != dash_distance_tiles)
			{
				return; // a dash is exactly a two-tile lunge; any other distance is not a valid dash
			}
			const int dx = (target_entity.tile_x() > session.entity.tile_x()) -
			               (target_entity.tile_x() < session.entity.tile_x());
			const int dy = (target_entity.tile_y() > session.entity.tile_y()) -
			               (target_entity.tile_y() < session.entity.tile_y());
			const int step_x = session.entity.tile_x() + dx;
			const int step_y = session.entity.tile_y() + dy;
			const game::map_data* map = m_maps.map_of(session.map_name);
			if (map == nullptr || !map->is_passable(step_x, step_y) ||
			    tile_occupied(session.map_name, step_x, step_y, session.entity.id()))
			{
				// the lunge tile is blocked: cancel and snap the client (which predicted the lunge) back.
				// DELIBERATELY unspecified rather than blocked_terrain/blocked_entity: this is not a step of a
				// journey, it is a cancelled attack, and blocked_* is the client's licence to RE-PATH - which
				// would turn a refused swing into the player walking somewhere they never asked to go.
				hb::shared::net::move_reject snap;
				snap.sequence = 0;
				snap.x = session.entity.tile_x();
				snap.y = session.entity.tile_y();
				snap.direction = session.entity.facing();
				snap.reason = hb::shared::net::move_reject_reason::unspecified;
				session.conn.queue_message(snap.serialize());
				return;
			}
			// the lunge is a real one-tile step, so it records its origin exactly as a walk does (spells.md 4.4b)
			session.step_from_x = session.entity.tile_x();
			session.step_from_y = session.entity.tile_y();
			session.entity.start_move(game::direction_from_delta(dx, dy), false);
			// AND IT IS CHARGED TO THE MOVEMENT BUDGET LIKE ANY OTHER TILE. The lunge is a tile change the
			// player did not walk, so without this a dash + step would cover two tiles with one step's worth of
			// budget - and a dash chain would be a speedhack the movement gate never sees. It logs its own line
			// for the same reason: the dash was suspected of skewing a move-timing measurement precisely because
			// it moved a player a tile and left nothing in the log.
			spend_move_budget(session, now, move_floor_of(session));
			log::debug("move ok (dash): object {} -> ({},{})", session.entity.id(), step_x, step_y);
			// the dash slide travels the tile over the swing's duration (the client blends move+attack), so the
			// player counts as "still arriving" until then and creatures cannot strike it mid-lunge
			session.settled_at_seconds = now + static_cast<double>(m_combat.attack_swing_ms) / milliseconds_per_second;
			broadcast_move(session);
			reach = hand_melee_reach_tiles; // now adjacent to the target
		}
		else
		{
			const int max_reach = (request.attack_type == attack_type_critical) ? m_combat.crit_attack_range
			                                                                     : hand_melee_reach_tiles;
			if (reach < hand_melee_reach_tiles || reach > max_reach)
			{
				return;
			}
		}

		session.last_attack_seconds = now;
		// THE ATTACKER'S OUTPUT FACTOR, READ BEFORE THE BREAK BELOW CAN TOUCH THE SET (Berserk, spells.md 4.50
		// item 18). It is used a long way down, inside the damage block, and hoisting the READ here is the
		// only thing that keeps this path's answer to "which statuses judge this action?" the same as the cast
		// path's: the ones that were on you when you COMMITTED it. A status carrying both a damage factor and
		// breaks_on_attack - nothing seeds that pair today - would otherwise lose its boon on the very swing
		// that spent it, which is the opposite of what breaking on an action means.
		// THE SWING CARRIES {melee, physical} (world.db 0112; spells.md 4.73b), NOT A BARE CODE. Berserk's row is on
		// `physical` and reaches the swing through that closure; `melee` rides along so a future Melee-only rule
		// is a seed row rather than a code change. A bare `melee` would match no Berserk row at all.
		const double attacker_output_scale =
			status_damage_output_scale(session.statuses, game::melee_pass_aspects());
		// --- THE SWING IS NOW COMMITTED, AND THAT IS WHAT BREAKS A CONCEALMENT (world.db 0104
		//     breaks_on_attack) ---
		//
		// EVERY RETURN ABOVE THIS LINE IS A SWING THAT NEVER HAPPENED: dead, mid-cast, gated by a status,
		// inside the swing floor, an unresolvable or forbidden target, a target out of reach, a dash from the
		// wrong distance. None of those plays an animation and none of them costs a cooldown, so none of them
		// is an attack. This line is where the swing becomes real - the cooldown stamp is the commitment -
		// which makes it the one honest place to read the column.
		//
		// A PEACE-STANCE SWING AND A SWING IN A NO-DAMAGE ZONE BOTH REACH HERE AND BOTH BREAK IT. They are
		// decided a few lines below, they land no damage, and they still swing: the arm comes up, the
		// animation broadcasts, and everyone watching sees who did it. breaks_on_damage reads exactly the same
		// swing as harmless and leaves a hold standing; that disagreement is intended, because one column asks
		// what was TAKEN and this one asks what was DONE.
		//
		// BEFORE THE BLOW RATHER THAN AFTER IT, AND THAT ORDER IS LOAD-BEARING. broadcast_attack reaches only
		// observers who KNOW the attacker, and an enemy is not told a concealed entity exists at all - so a
		// break that ran after the swing would leave the victim taking damage from nobody, with the swing
		// animation dropped on the floor and the attacker appearing afterwards out of nowhere. Breaking here
		// re-streams the attacker first, so the victim is told who they are and THEN watches them swing.
		//
		// It is also after the dash step, so the entity the victim is told about already stands on the tile
		// the blow is thrown from rather than on the one it lunged out of.
		if (break_statuses_on_attack(session.statuses))
		{
			log::debug("statuses: player {} broke a status by attacking target {}", session.entity.id(),
			           request.target_id);
			broadcast_status_effects(session.entity.id(), session.statuses, now);
		}
		// face the target so the swing animation points the right way (recomputed after a possible dash step)
		const game::direction face = game::direction_from_delta(
			target_entity.tile_x() - session.entity.tile_x(), target_entity.tile_y() - session.entity.tile_y());
		session.entity.set_direction(static_cast<std::uint8_t>(face));

		// stance gates damage for EVERY attack type: in peace stance an attack is a restrained, animation-only
		// motion that deals zero damage (per .claude/design/combat_design.md) - that includes the dash (it still lunges,
		// it just lands no blow). Combat stance lands real damage. The swing always plays + consumes the cooldown.
		const bool peace_attack = request.stance == stance_peace;

		// zone gate: combat damage is suppressed where the whole map forbids it (a building / safe town,
		// world.db maps.damage_allowed) or the attacker's/target's specific tile is a no-damage pad. The swing
		// still plays + consumes the cooldown; it just does no harm (same as a peace-stance basic). The client
		// also hides the attack cursor in such zones; this server no-op is the authority/anti-cheat.
		const game::map_data* attack_map = m_maps.map_of(session.map_name);
		const bool zone_blocks =
			!m_maps.damage_allowed(session.map_name) ||
			(attack_map != nullptr &&
			 (attack_map->is_nodamage(session.entity.tile_x(), session.entity.tile_y()) ||
			  attack_map->is_nodamage(target_entity.tile_x(), target_entity.tile_y())));
		const bool no_damage = peace_attack || zone_blocks;

		int damage = 0;
		if (!no_damage)
		{
			// the damage range: the equipped WEAPON's range when one is worn (an equipped item whose definition is
			// item_type::weapon with a real range), else the bare-hand range (worldserver.json). The weapon range
			// REPLACES bare hand - not additive. Deliberately a flat uniform roll for now; stat/skill/crit scaling
			// (gated by weapon sub-type) is a later slice.
			int dmg_min = m_combat.hand_damage_min;
			int dmg_max = m_combat.hand_damage_max;
			for (const hb::shared::net::inventory_item& worn : session.inventory)
			{
				if (worn.location != location_equipped)
				{
					continue;
				}
				// A BROKEN WEAPON SWINGS AS A BARE HAND - the other half of the same system rule as
				// player_defense's skip. Falling through to the hand range is exactly right: the piece is
				// still in the slot only if some path put it there, and "still using them" is what the rule
				// forbids. See the note in player_defense for why this is written rather than assumed
				// unreachable.
				if (worn.max_durability > 0 && worn.current_durability == 0)
				{
					continue;
				}
				const item_definition* weapon_def = m_items.definition_of(static_cast<int>(worn.item_id));
				if (weapon_def != nullptr &&
				    weapon_def->item_type == static_cast<int>(hb::shared::game::item_type::weapon) &&
				    weapon_def->damage_max > 0)
				{
					dmg_min = weapon_def->damage_min;
					dmg_max = weapon_def->damage_max;
					break;
				}
			}
			// roll the weapon/hand range, apply the STR melee bonus (one of the three equal damage thirds: base
			// weapon / STR / future mods), add the dash/critical flat bonus, then percentage defense mitigation.
			// STR scales the roll by (1 + str_frac), ramping from +0% at the base stat floor to +str_damage_bonus_max
			// at the per-stat cap. There is NO hit roll yet - every swing lands - because weapon-skill mastery is
			// the hit-ratio input and it belongs to the skills effort (building it now would mean building it twice).
			const double str_frac = stat_ramp(session.stats.strength) * m_combat.str_damage_bonus_max;
			int total = static_cast<int>(std::lround(m_roll.range(dmg_min, dmg_max) * (1.0 + str_frac)));
			if (request.attack_type == attack_type_dash) total += m_combat.dash_flat_bonus;
			else if (request.attack_type == attack_type_critical) total += m_combat.critical_flat_bonus;
			// BERSERK, AND THE FIRST TIME A MELEE SITE HAS EVER NAMED AN ASPECT (spells.md 4.50 item 18;
			// shared/game/damage.h said `physical` was "declared and unreachable" until now). The status
			// scales what the ATTACKER deals, so it goes on the raw total and NOT on the mitigated result -
			// the defender's armour still takes its fraction of a berserker's blow, which is what keeps
			// Berserk a damage boon rather than an armour-piercer nobody asked for.
			//
			// ABOVE mitigated_damage AND BELOW THE FLAT BONUSES, so a dash or a critical is scaled too: the
			// bonus is part of what this swing deals, and a berserker's dash landing exactly as hard as a
			// calm one's would read as the status not working on the attack players use it with.
			//
			// THE FACTOR ITSELF WAS READ AT THE SWING COMMIT, not here: breaks_on_attack may have emptied a
			// status out of the set between the two points, and the swing is judged under what was on the
			// attacker when they threw it. See the hoisted read above.
			total = scale_damage_output(total, attacker_output_scale);
			damage = mitigated_damage(total, target_defense);

			// WEAR, both sides, before the blow is handed over. Deliberately OUTSIDE apply_health_delta: armour
			// and a weapon wear because METAL MET METAL, which is a property of a physical swing rather than of
			// losing health - a spell (which the original does not even let armour reduce) must not inherit it
			// by standing on the shared path. Both still happen before the swing is announced, as they always did.
			if (target_is_player)
			{
				// a hit taken wears one random worn piece; a piece worn to 0 breaks and auto-unequips
				apply_armor_wear(*target_player);
			}
			// a landed hit wears the attacker's equipped weapon (.claude/design/plans/completed/shop-dialog.md, phase 2a); at 0 it
			// breaks and auto-unequips, so the NEXT swing is bare-handed until a blacksmith repairs it
			apply_weapon_wear(session);
		}

		// the MOTION this blow is announced with. Its damage and killed fields are stamped by apply_health_delta
		// from the delta it actually applied, so the number on the wire can never disagree with the number dealt.
		hb::shared::net::attack_event event;
		event.attacker_id = session.entity.id();
		event.target_id = target_entity.id();
		event.attack_type = request.attack_type;
		event.hit = no_damage ? 0 : 1; // peace basic / no-damage zone: no landed hit -> no damage number
		// echo the stance, not no_damage: observers need to know which MOTION played, and a combat swing in a
		// no-damage zone is still a real swing (it just harms nobody)
		event.stance = request.stance;

		// THE one health path (.claude/design/plans/spells.md sect. 5, phase 0): it applies the number, records the PvP
		// aggression, staggers or retaliates, announces the swing, pushes the bar, and carries out the death -
		// the experience a creature kill pays and the criminal judgement a player kill earns included. Nothing
		// about taking damage or dying is written at this call site any more. A no-damage swing is the SAME
		// call with a zero delta, so the announcement and the bar refresh cannot be forgotten on that branch.
		if (target_is_player)
		{
			apply_health_delta(*target_player, -damage, struck_by(session), &event, now);
		}
		else
		{
			apply_health_delta(*target_npc, -damage, struck_by(session), &event, now);
		}
	}

	void world_runtime::begin_creature_swing(npc& subject, const hb::shared::game::entity& victim, double now)
	{
		namespace game = hb::shared::game;

		// next strike cadence: the creature's attack ATime (attack_delay_ms, == its move ATime in the original)
		// with random variance shaved off and a floor, mirroring the original's NpcProcess attack timing - so a
		// slow creature does not strike like a metronome and the effective rate sits in the ~0.6-ATime range.
		// a slowing status (status_effects.speed_modifier_factor) stretches the cadence by the reciprocal of the
		// factor - the 1999 freeze's "+50% action time", which THAT game applied to NPCs and only to NPCs. We
		// no longer do: the same scale gates a player's move floor and attack floor, so a chilled player is
		// slowed exactly as a chilled creature is.
		const double varied_ms =
			static_cast<double>(subject.attack_delay_ms) - m_roll.range(0, creature_attack_variance_ms);
		subject.next_attack_time = now +
		                           std::max(creature_attack_min_seconds, varied_ms / milliseconds_per_second) *
		                               gates_of(subject.statuses).speed_scale;
		// face the victim so the swing reads correctly on observers
		const game::direction face = game::direction_from_delta(victim.tile_x() - subject.entity.tile_x(),
		                                                        victim.tile_y() - subject.entity.tile_y());
		subject.entity.set_direction(static_cast<std::uint8_t>(face));
	}

	void world_runtime::creature_attack(npc& subject, client_session& target, double now)
	{
		namespace game = hb::shared::game;

		// charge the cadence and turn to face: identical whether the victim is a player or another creature
		begin_creature_swing(subject, target.entity, now);

		// roll the creature's per-strike damage (its template range), then percentage mitigation by the player's
		// total worn-armor defense (0 if unarmoured) - the same formula creatures use.
		// A CREATURE'S SWING IS A MELEE HIT TOO, {melee, physical}, and it reads the same output scale a player's
		// does: Hold Person's spec is "the player or entity", and a status that raises damage output has no
		// reason to be player-only either. Nothing seeds a creature with Berserk today, so this multiplies by
		// exactly 1.0 - but the three melee sites carry the identical set, which is the only way they cannot
		// drift apart later.
		const int damage = mitigated_damage(
			scale_damage_output(m_roll.range(subject.damage_min, subject.damage_max),
			                    status_damage_output_scale(subject.statuses, game::melee_pass_aspects())),
			player_defense(target));
		// a hit taken wears one random worn piece (.claude/design/plans/completed/shop-dialog.md, phase 2a); a piece worn to 0
		// breaks and auto-unequips, dropping its defense until it is repaired. Outside the health path for the
		// same reason it is in handle_attack: armour wears against a weapon, not against damage.
		apply_armor_wear(target);

		hb::shared::net::attack_event event;
		event.attacker_id = subject.entity.id();
		event.target_id = target.entity.id();
		event.attack_type = attack_type_basic;
		event.hit = 1;
		// the shared health path: applies the damage, ends any conversation the blow interrupted, staggers the
		// player, announces the swing, pushes the bar to the player and every observer, and kills at 0 hp.
		apply_health_delta(target, -damage, struck_by(subject), &event, now);
	}

	void world_runtime::creature_attack_creature(npc& subject, npc& victim, double now)
	{
		namespace game = hb::shared::game;

		// same attack cadence and facing as a strike against a player (begin_creature_swing)
		begin_creature_swing(subject, victim.entity, now);

		// roll damage, then percentage mitigation by the VICTIM creature's defense (its template roll plus any
		// status lending it defence), so a guard actually wears a monster down instead of chipping 1s off a
		// high-defense target
		const int damage = mitigated_damage(
			scale_damage_output(m_roll.range(subject.damage_min, subject.damage_max),
			                    status_damage_output_scale(subject.statuses, game::melee_pass_aspects())),
			std::max(0, victim.defense + status_defense_bonus(victim.statuses)));

		hb::shared::net::attack_event event;
		event.attacker_id = subject.entity.id();
		event.target_id = victim.entity.id();
		event.attack_type = attack_type_basic;
		event.hit = 1;
		// the shared health path: applies the damage, staggers the victim and lets it RETALIATE against its
		// attacker (so a guard and a monster trade blows rather than one being a punching bag), announces the
		// swing, and kills at 0 hp. A creature killer is credited nothing - only a player earns experience.
		apply_health_delta(victim, -damage, struck_by(subject), &event, now);
	}

	void world_runtime::broadcast_attack(const hb::shared::net::attack_event& event)
	{
		// THE union of two STREAMED sets, not a geometric test. The old rule (within AOI of the attacker tile
		// OR of the target tile) could address an observer that was within range of the target and outside
		// range of the attacker, handing it an attack_event naming an attacker id it had never been told
		// about. known_ids is also implicitly map-scoped - stream_to vanishes a subject the moment the
		// observer's map changes - so the separate map filter the geometry needed is gone with it.
		const hb::shared::net::message serialized = event.serialize();
		for (client_session& observer : m_clients)
		{
			if (!observer.entered)
			{
				continue;
			}
			// the two participants are addressed by identity: neither appears in its own known_ids. A zero
			// attacker_id (the debug kill's "nobody struck them") matches no session and no known id, so the
			// event degrades cleanly to observers of the target.
			const std::uint32_t self = observer.entity.id();
			const bool sees = self == event.attacker_id || self == event.target_id ||
			                  known_contains(observer.known_ids, event.attacker_id) ||
			                  known_contains(observer.known_ids, event.target_id);
			if (sees)
			{
				observer.conn.queue_message(serialized);
			}
		}
	}

	void world_runtime::kill_creature(npc& subject, double now)
	{
		// stop all AI and switch the authoritative pose to dying. The dying animation is driven on clients by
		// the killed flag of the attack_event that dropped it; the creature stays streamed (a corpse playing
		// out its death) until reap_dead_creatures retires it after the dying animation has had time to play.
		subject.dead = true;
		subject.dead_since = now;
		subject.target_id = 0;
		subject.state = npc::ai_state::wander;
		subject.path.clear();
		subject.path_index = 0;
		subject.moving_streamed = false;
		subject.entity.start_action(hb::shared::game::creature_action::dying);
		// statuses die with the creature: a corpse must not keep an aura burning on every observer's screen
		// while it plays out its death, and the reap that follows would remove the entity without ever having
		// said the status was gone.
		//
		// EVERY STATUS EXCEPT ONE ITS CATALOG ROW FLAGS TO PERSIST (status_effects.persists_through_death, world.db
		// 0116; spells.md 4.79). The same shed kill_player makes, through the same function, so a creature and a player
		// can never disagree about what survives. Every creature death reaches it: a melee blow (a player's handle_attack
		// or a creature's creature_attack_creature), a spell beat, a field tick and a status tick all apply their blow
		// through apply_health_delta, which calls this on the kill. Broadcast only when the set CHANGED - the message is
		// the complete set, and observers already hold one nothing was taken from.
		const auto status_of = [this](int status_effect_id)
		{
			return m_spells.status_of(status_effect_id);
		};
		if (shed_statuses_at_death(subject.statuses, status_of))
		{
			broadcast_status_effects(subject.entity.id(), subject.statuses, now);
		}
		// a dead NPC stops mid-sentence: force-end every conversation held with it
		end_npc_interactions_with(subject.entity.id());
		log::debug("creature {} killed", subject.entity.id());
	}

	std::uint64_t world_runtime::creature_experience_award(const npc& subject, const creature_template& tmpl) const
	{
		// ZERO IN THE DATA IS A STATEMENT, NOT A SMALL NUMBER (.claude/design/bugs/0018). A template authored
		// experience_max = 0 grants nothing, and it returns here - before the band arithmetic and, crucially,
		// before the floor of 1 below, which used to overrule the author and pay 1 per kill. The floor stays
		// for every creature that DOES grant experience: it exists so a genuinely small computed award never
		// rounds away to nothing, which is a different job from overriding a declared zero. experience_max is
		// the value trusted here rather than the pair - the schema orders min <= max, so a max of 0 forces a
		// min of 0, and if a row ever disagreed the ceiling is still the honest reading of "grants nothing".
		if (tmpl.experience_max == 0)
		{
			return 0;
		}

		// Within one template, damage and crit are fixed - only hp and defense roll per instance - so an
		// instance's difficulty (and thus its share of the exp band) is its effective hp: raw hp lifted by how
		// much its defense blunts each incoming hit. The band's extremes are the roll extremes, so the worst
		// roll lands at experience_min and the best at experience_max.
		const auto effective_hp = [](double hp, double defense)
		{
			return std::max(1.0, hp) * (1.0 + std::max(0.0, defense) / creature_defense_softness);
		};
		const double ehp = effective_hp(subject.max_hp, subject.defense);
		const double ehp_min = effective_hp(tmpl.hp_min, tmpl.defense_min);
		const double ehp_max = effective_hp(tmpl.hp_max, tmpl.defense_max);

		// position the instance in its band [0,1] (a zero-width band -> the band's floor), map into the authored
		// [experience_min, experience_max], then apply the per-kill reward multiplier. Always worth at least 1.
		double position = 0.0;
		if (ehp_max > ehp_min) position = std::clamp((ehp - ehp_min) / (ehp_max - ehp_min), 0.0, 1.0);
		const double span = static_cast<double>(std::max(0, tmpl.experience_max - tmpl.experience_min));
		const double base = static_cast<double>(tmpl.experience_min) + position * span;
		const std::int64_t award = std::llround(base * m_leveling.gained_factor);
		return static_cast<std::uint64_t>(std::max<std::int64_t>(1, award));
	}

	void world_runtime::recompute_max_pools(client_session& session)
	{
		session.max_hp = m_combat.max_hp.evaluate(session.stats);
		session.max_mp = m_combat.max_mp.evaluate(session.stats);
		session.max_sp = m_combat.max_sp.evaluate(session.stats);
	}

	void world_runtime::grant_experience(client_session& session, std::uint64_t amount)
	{
		const int old_level = session.stats.level;
		int level = session.stats.level;
		std::uint64_t into = session.experience + amount;
		bool leveled = false;

		// advance through every level the new total crosses. bracket(level) is the requirement to LEAVE `level`
		// and returns 0 at/after the cap, which both stops the loop and marks "no further progress to bank".
		for (std::uint64_t need = m_levels.bracket(level); need > 0 && into >= need; need = m_levels.bracket(level))
		{
			into -= need;
			++level;
			leveled = true;
		}
		if (level >= m_levels.max_level())
		{
			level = m_levels.max_level();
			into = 0; // a capped character banks no overflow - the bar sits full with nothing more to earn
		}

		session.stats.level = level;
		session.experience = into;

		if (leveled)
		{
			// the pool formulas carry a level term, so a new level raises the maxes; a level-up also full-heals
			// (the original restores the pools on advance). current = max for all three.
			recompute_max_pools(session);
			session.current_hp = session.max_hp;
			session.current_mp = session.max_mp;
			session.current_sp = session.max_sp;
			// grant the level-up stat points for every level actually gained (a multi-level jump grants them all).
			session.unspent_stat_points += (level - old_level) * m_leveling.points_per_level;
			log::info("player {} ({}) reached level {} (hp {} mp {} sp {}, +{} stat points -> {} unspent)",
			          session.entity.id(), session.name, level, session.max_hp, session.max_mp, session.max_sp,
			          (level - old_level) * m_leveling.points_per_level, session.unspent_stat_points);
		}

		// always push the result: the bar moves on every kill, and a level-up also carries the new vital pools.
		hb::shared::net::entity_experience update;
		update.object_id = session.entity.id();
		update.level = static_cast<std::uint16_t>(level);
		update.experience = session.experience;
		update.experience_next = m_levels.bracket(level);
		update.hp = session.current_hp;
		update.max_hp = session.max_hp;
		update.mp = session.current_mp;
		update.max_mp = session.max_mp;
		update.sp = session.current_sp;
		update.max_sp = session.max_sp;
		session.conn.queue_message(update.serialize());

		// a level-up also changes the unspent pool (and the maxes), which the exp message does not carry - push
		// the authoritative stat state so the Character sheet's stats + unspent count stay live without a re-enter.
		if (leveled)
		{
			send_stats_updated(session);
		}
	}

	void world_runtime::send_stats_updated(client_session& session)
	{
		hb::shared::net::stats_updated update;
		update.stats = to_wire_stats(session.stats);
		update.unspent_stat_points = static_cast<std::uint16_t>(std::max(0, session.unspent_stat_points));
		update.hp = session.current_hp;
		update.max_hp = session.max_hp;
		update.mp = session.current_mp;
		update.max_mp = session.max_mp;
		update.sp = session.current_sp;
		update.max_sp = session.max_sp;
		session.conn.queue_message(update.serialize());
	}

	void world_runtime::handle_allocate_stats(client_session& session,
	                                          const hb::shared::net::allocate_stats_request& request)
	{
		// A dead player cannot allocate (they can do nothing until revived); silently ignore.
		if (session.dead)
		{
			return;
		}
		// The deltas arrive in canonical stat order. Bind them to the live stat fields so validation + apply read
		// as one list rather than seven near-identical branches.
		int* const targets[hb::shared::net::character_stat_count] = {
		    &session.stats.strength, &session.stats.vitality,     &session.stats.dexterity, &session.stats.intelligence,
		    &session.stats.magic,    &session.stats.spirit,       &session.stats.agility};

		// Validate the WHOLE batch before touching anything (atomic all-or-nothing). Reject: any negative delta
		// (refund/respec is reserved wire, not enabled), a total spend past the unspent pool, or any stat pushed
		// over the per-stat cap. On any rejection, re-send the unchanged truth so the client's staged UI reverts.
		int spent = 0;
		bool valid = true;
		for (std::size_t i = 0; i < hb::shared::net::character_stat_count; ++i)
		{
			const int delta = request.deltas[i];
			if (delta < 0)
			{
				valid = false; // refund/respec not enabled yet
				break;
			}
			if (*targets[i] + delta > m_combat.stat_cap_per)
			{
				valid = false; // would exceed the per-stat cap
				break;
			}
			spent += delta;
		}
		if (!valid || spent > session.unspent_stat_points)
		{
			log::warning("player {} ({}) sent an invalid stat allocation (spent {}, unspent {}) - rejected",
			             session.entity.id(), session.name, spent, session.unspent_stat_points);
			send_stats_updated(session); // re-sync the client to the unchanged authoritative state
			return;
		}
		if (spent == 0)
		{
			return; // an empty batch: nothing to do, and no need to churn the wire
		}

		// apply the validated batch, draw down the pool, then recompute the max pools (their formulas carry the
		// stats). current is PRESERVED (a bigger max does not top you up); clamp current down only if a max ever
		// shrank (it never does on a spend, but the clamp keeps the invariant regardless).
		for (std::size_t i = 0; i < hb::shared::net::character_stat_count; ++i)
		{
			*targets[i] += request.deltas[i];
		}
		session.unspent_stat_points -= spent;
		recompute_max_pools(session);
		session.current_hp = std::min(session.current_hp, session.max_hp);
		session.current_mp = std::min(session.current_mp, session.max_mp);
		session.current_sp = std::min(session.current_sp, session.max_sp);

		// persist immediately so a spend survives a crash before the next cadence save, then push the new truth.
		persist_stats(session);
		send_stats_updated(session);
		log::info("player {} ({}) allocated {} stat point(s); {} unspent remain", session.entity.id(), session.name,
		          spent, session.unspent_stat_points);
	}

	void world_runtime::kill_player(client_session& session, double now)
	{
		namespace game = hb::shared::game;
		// Mark the session dead: it stays where it fell, immovable and unable to act, until the player triggers a
		// revive (revive_request) or disconnects (the save writes the revived state). The killing blow's
		// attack_event (killed = 1) already went out, so observers play the dying animation; switch the
		// authoritative pose to dying so a newly-streamed observer also sees a corpse. No warp, no heal.
		session.dead = true;
		session.current_hp = 0;
		session.teleport_pending = false; // a pending teleport is void once dead
		session.moving_streamed = false;  // no stop for the last step: the corpse holds the dying pose instead
		// a corpse finishes no cast, and its statuses die with it. Both are cleared BEFORE the status broadcast
		// below so one flush carries the death and the post-death status set, rather than leaving a frozen
		// corpse burning an aura on every observer's screen. The cast's rune circle is retracted by the
		// spell_cast_cancelled that cancel_cast broadcasts, and death KEEPS its notice - it is not something the
		// player chose to do to their own cast (spells.md 4.35f).
		//
		// EVERY STATUS EXCEPT ONE ITS CATALOG ROW FLAGS TO PERSIST (status_effects.persists_through_death, world.db
		// 0116; spells.md 4.79: "Except for statuses that may, in the future, persist through death"). The exception is
		// DATA and no row sets it today, so a death still empties the set. What survives is what a revive stands up
		// with: neither revive_player nor revive_player_in_place touches the list, both resolvers refuse to land a
		// status on a corpse, and the sweep refuses a corpse its ticks (player_takes_status_ticks).
		//
		// THE ONE PLACE A PLAYER'S DEATH SHEDS STATUSES, and every death reaches it: a melee blow (a player's
		// handle_attack or a creature's creature_attack), a spell beat, a field tick, a status tick and the debug
		// kill all apply their blow through apply_health_delta, which calls this on the kill - and nothing else in the
		// server marks a player dead.
		cancel_cast(session, hb::shared::net::notice_code::cast_interrupted);
		const auto status_of = [this](int status_effect_id)
		{
			return m_spells.status_of(status_effect_id);
		};
		if (shed_statuses_at_death(session.statuses, status_of))
		{
			broadcast_status_effects(session.entity.id(), session.statuses, now);
		}
		session.entity.start_action(game::entity_action::dying);
		// THE CRIMINAL COUNTER'S ONLY DECAY. A criminal sheds exactly one count each time they die, whatever
		// killed them - the original does it in ApplyCombatKilledPenalty
		// (working/reference/original/HGServer/Game.cpp:25223-25224 and 25234-25235), which ClientKilledHandler calls on
		// both the player-killed and the creature-killed path (Game.cpp:16156-16224). There is NO decay with
		// time and none with play: apart from this, the only writes to m_iPKCount in the whole 1999 server are
		// the increment on a branded kill (Game.cpp:24891), the zero at character creation (Client.cpp:49) and
		// the load from the character file (Game.cpp:6662). Applied before the broadcast below so one
		// entity_status_changed carries both the death and the new count.
		if (m_combat.criminal.decay_on_death && session.entity.is_criminal())
		{
			session.entity.set_criminal_count(session.entity.get_criminal_count() - 1);
			log::info("player {} ({}) died a criminal - count now {}", session.entity.id(), session.name,
			          session.entity.get_criminal_count());
			// banked immediately, for the same reason the brand is: the counter is the only thing a criminal
			// can work off, and a crash that reinstated a count they had already paid for would be worse than
			// the write. Only a criminal's death pays for this - an ordinary death writes nothing extra.
			save_player(session);
		}
		// say it OUT LOUD to everyone watching. The killing blow's attack_event carries killed = 1, but only to
		// observers that could see the blow - anyone who streamed the player in afterwards, or who was watching
		// the victim but not the attacker, never learned they died and simply saw them stop moving.
		broadcast_status(session);
		log::info("player {} ({}) was killed and awaits revive", session.entity.id(), session.name);
	}

#ifdef DEF_CLAUDE_TESTING
	void world_runtime::handle_debug_kill(client_session& session, double now)
	{
		// DEBUG-ONLY death on request (debug_kill_request). It takes exactly the same route a creature's lethal
		// blow takes - apply_health_delta with the whole remaining pool as the delta - so there is no second
		// death routine here to drift, and the resulting state is indistinguishable from a real death, which is
		// the entire value of the hook. This is also the site that shaped the signature: it is the ONLY caller
		// today with no attacker at all, and the one that proves a source may be empty.
		//
		// Nothing struck this player, so the event carries the "no entity" id, the same sentinel chat_message
		// uses for a speaker that is not a visible entity. A client that cannot resolve the attacker plays no
		// swing, which is exactly right here: the victim just dies, on their own screen and on every observer's.
		constexpr std::uint32_t attacker_none = 0;
		constexpr std::uint8_t flag_yes = 1; // attack_event's hit flag (killed is stamped by the health path)

		const int damage = session.current_hp; // the blow takes exactly what is left, so the number adds up

		hb::shared::net::attack_event event;
		event.attacker_id = attacker_none;
		event.target_id = session.entity.id();
		event.attack_type = attack_type_basic;
		event.hit = flag_yes;

		// say so loudly: a character that dies with no creature anywhere near it is otherwise an unexplainable
		// line in the log, and this is the only thing that produces one.
		log::debug("testing kill honoured for player {} ('{}') on request - no attacker, {} hp removed",
		           session.entity.id(), session.name, damage);
		apply_health_delta(session, -damage, health_source{}, &event, now);
	}
#endif

	map_teleport world_runtime::revive_destination(const client_session& session) const
	{
		namespace game = hb::shared::game;
		// The FACTION-HOME town's initial spawn point: Aresden -> 'aresden', Elvine -> 'elvine', and a traveler
		// (everyone, until faction selection lands) -> the starting map. If a faction's home map is not loaded,
		// fall back to the starting map so a revive always resolves somewhere valid.
		std::string home_map(game::starting_map_name);
		switch (session.entity.get_faction())
		{
		case game::faction::aresden: home_map = "aresden"; break;
		case game::faction::elvine: home_map = "elvine"; break;
		case game::faction::traveler:
		case game::faction::neutral:
		case game::faction::enemy:
		default: break; // traveler (and any non-town faction): the starting map
		}
		if (!m_maps.is_active(home_map))
		{
			home_map = std::string(game::starting_map_name); // unknown/unloaded home: fall back to the start map
		}
		map_teleport home{};
		home.dest_map = home_map;
		home.dest_x = game::position_use_initial_point;
		home.dest_y = game::position_use_initial_point;
		return home;
	}

	void world_runtime::revive_player(client_session& session, double now)
	{
		// Restore full hp and warp to the home-town spawn. Reuse the warp path: it resolves the initial point
		// (-1,-1), switches/reloads the map, snaps + re-streams, sets a standing pose, and persists the position.
		// Clear dead BEFORE the warp so perform_warp's re-stream (announce_enter) shows home-area observers a LIVE
		// player, not a corpse (entity_appeared now carries the dead flag). If the home spawn cannot resolve,
		// perform_warp aborts before it changes anything, so revert to dead - the player stays a corpse and the
		// Revive request can be retried (and the client, which clears its own dead state only on the world_warp,
		// is not left soft-locked with the server thinking it is alive).
		session.current_hp = session.max_hp;
		session.dead = false;
		const map_teleport home = revive_destination(session);
		if (!perform_warp(session, home))
		{
			session.dead = true;    // no valid home spawn: remain a corpse, Revive stays available
			session.current_hp = 0;
			log::error("revive: home spawn for player {} ('{}') did not resolve - staying dead",
			           session.entity.id(), session.name);
			return;
		}
		// A REVIVE IS NOT A STEP, so it does not spend the budget - it RESETS it. The player has just been put
		// down somewhere else by the server, and starting them with a full burst allowance would let them cross
		// two tiles the instant they materialise; starting them mid-budget would throttle a step they have every
		// right to take. One floor from now is neither.
		session.move_ready_at_seconds = now + move_floor_of(session);
		session.last_move_seconds = now;
		session.settled_at_seconds = now;
		// A STANDING RESURRECTION OFFER DIES WITH THE CORPSE IT WAS MADE TO. Without this the offer outlives the
		// body: a player raised by the Revive button keeps the caster's offer for the rest of its window, and if
		// they die AGAIN inside it a stale "yes" would raise them off an offer made for a death that is over -
		// on a different map, from a caster who may be nowhere near. accept_resurrection's own re-validation
		// cannot see that, because every term it checks (an offer stands, it has not lapsed, the target is dead)
		// is true again by then. Clearing at the point they stop being dead is what makes the offer mean the
		// death it was cast on. Silent: the client closes its own prompt when its countdown ends or the player
		// stands up, and expire_resurrect_offers is silent for the same reason.
		session.resurrect_offer_caster_id = 0;
		session.resurrect_offer_expires_seconds = 0.0;
		session.resurrect_offer_caster_name.clear();

		// refresh the player's hp bar (perform_warp repositions but does not touch hp) - and every observer's
		broadcast_entity_hp(session);
		// and say they are ALIVE again. Without this a revived player stayed a corpse on every screen that had
		// been watching the body for the rest of the session: the warp only re-streams observers at the
		// DESTINATION, and there was no other channel for the dead flag.
		broadcast_status(session);

		log::info("player {} ({}) revived at the '{}' initial point", session.entity.id(), session.name,
		          home.dest_map);
	}

	void world_runtime::recall_player(client_session& session)
	{
		// warp a LIVE player to a RANDOM spawn point of their faction-home town - the Recall spell's teleport
		// outcome (spells.md 4.50 item 6; the debug Escape binding this started as was retired 2026-09-15 once
		// the spell shipped - see the message_id enum's 0x00B5 note). Reuses the warp path (map switch + AOI
		// re-stream + persist); hp/death are untouched. If the town has more than one spawn point we pick one
		// at random, else the single one (or the initial-point sentinel as a last resort when none are
		// enumerable).
		map_teleport dest = revive_destination(session); // the faction-home map, initial-point sentinel by default
		const std::vector<spawn_point> points = m_maps.spawn_points_of(dest.dest_map);
		if (!points.empty())
		{
			const int pick = m_roll.range(0, static_cast<int>(points.size()) - 1);
			dest.dest_x = points[static_cast<std::size_t>(pick)].x;
			dest.dest_y = points[static_cast<std::size_t>(pick)].y;
		}
		if (!perform_warp(session, dest))
		{
			log::error("recall: town spawn for player {} ('{}') did not resolve on '{}'", session.entity.id(),
			           session.name, dest.dest_map);
			return;
		}
		log::info("player {} ({}) recalled to a '{}' spawn ({},{})", session.entity.id(), session.name,
		          dest.dest_map, dest.dest_x, dest.dest_y);
	}

	// --- SUMMON CREATURE (#31; .claude/design/plans/spells.md 4.50 item 7) ---

	int world_runtime::live_summon_count(std::int64_t caster_character_id) const
	{
		// A DEAD SUMMON DOES NOT COUNT, the same reading respawn_creatures uses for a spawn's cap: a corpse
		// awaiting the reaper is not a creature standing in the world, and counting one would charge the caster
		// for a summon that is already gone for as long as the corpse lingers.
		//
		// A CHARACTER WITH NO ID OWNS NOTHING. 0 is npc::summoner_character_id's "not a summon" sentinel, so
		// counting it would answer "every ordinary creature in the world" for a caller that lost its id.
		if (caster_character_id == 0)
		{
			return 0;
		}
		return static_cast<int>(
			std::count_if(m_npcs.begin(), m_npcs.end(), [caster_character_id](const npc& subject) {
				return subject.summoner_character_id == caster_character_id && !subject.dead;
			}));
	}

	world_runtime::client_session* world_runtime::find_session_by_character(std::int64_t character_id)
	{
		if (character_id == 0)
		{
			return nullptr; // 0 is the "no character" sentinel, and it matches nobody (ground_field's reading)
		}
		for (client_session& client : m_clients)
		{
			if (client.entered && client.character_id == character_id)
			{
				return &client;
			}
		}
		return nullptr;
	}

	// --- THE THREE PET RULES, PURE (user, 2026-09-08) ---

	world_runtime::follow_intent world_runtime::summon_follow_intent(bool owner_present, int gap_to_owner,
	                                                                 int follow_distance)
	{
		if (!owner_present)
		{
			// NO OWNER IN THIS WORLD ON THIS MAP. Answered FIRST, ahead of any distance, because a gap
			// measured against somebody who is not there is not a small gap - it is not a gap at all. The
			// caller turns this into "stop being a pet" (decide_npc), which is reversible: a summoner who logs
			// back in inside the summon's lifetime is recognised again, because the link is a character id.
			return follow_intent::orphaned;
		}
		// AT the heel distance is already close enough. Written as `<=` rather than `<` so the user's *"at
		// least 2 tiles in toe"* means a summon standing exactly 2 tiles behind is where it wants to be,
		// rather than one that closes to 1 and then reads as underfoot. 1999 agrees from the other side: it
		// closed only at a gap of 3 or more (Game.cpp:10366).
		return gap_to_owner <= follow_distance ? follow_intent::hold : follow_intent::close;
	}

	std::size_t world_runtime::follow_path_keep(std::size_t path_length, int follow_distance)
	{
		// DROP THE TAIL. The path was planned to the owner's OWN tile - which is occupied, because the
		// pathfinder reads terrain and not bodies - so walking all of it would end with the summon trying to
		// step onto its owner, being refused by the one-body-per-tile rule, and standing there looking like it
		// had lost interest. Dropping the last `follow_distance` steps stops it that many steps short.
		//
		// A NEGATIVE DISTANCE CANNOT EXTEND THE PATH: the config parser already refuses one, and this clamp is
		// the second lock, because "keep MORE steps than were planned" would walk the summon past its owner.
		const std::size_t drop = static_cast<std::size_t>(std::max(0, follow_distance));
		return path_length > drop ? path_length - drop : 0;
	}

	bool world_runtime::summon_chase_leashed(bool owner_present, int gap_to_owner, int leash_tiles)
	{
		// AN ABSENT OWNER NEVER LEASHES. The orphan rule has already turned this creature back into an
		// ordinary one by the time the question is asked, and answering "leashed" here as well would have two
		// rules acting on the same tick with different anchors - the summon would break off a fight it is
		// entitled to finish, for a reason that no longer exists.
		return owner_present && gap_to_owner > leash_tiles;
	}

	world_runtime::chase_drop_reason world_runtime::resolve_chase_drop(bool target_ok, bool target_concealed,
	                                                                   bool target_leashed, bool we_strayed)
	{
		// GONE FIRST, and the order is the rule rather than a style choice. Every other reason is a statement
		// about a target that is STILL THERE, so asking them of a target that has died, logged out or crossed
		// a map boundary would put a confident cause on a disappearance that had none. Concealment is the one
		// that suffers most from getting this wrong: "lost it to concealment" is the evidence line for
		// Invisibility working, and it must never be printed about a corpse.
		if (!target_ok)
		{
			return chase_drop_reason::target_lost;
		}
		// CONCEALMENT BEFORE THE TWO LEASHES, because it is the only one of the three the target CHOSE. A
		// player who casts Invisibility while being run down the edge of a leash is escaping by the spell, and
		// crediting the leash for it would hide the very thing 4.67 exists to make visible.
		if (target_concealed)
		{
			return chase_drop_reason::concealed;
		}
		if (target_leashed)
		{
			return chase_drop_reason::leashed;
		}
		if (we_strayed)
		{
			return chase_drop_reason::strayed;
		}
		return chase_drop_reason::keep;
	}

	world_runtime::inherit_verdict world_runtime::summon_inherit_verdict(std::int64_t summon_owner_character,
	                                                                     std::int64_t engager_character,
	                                                                     std::uint32_t target_id,
	                                                                     std::uint32_t engager_object_id,
	                                                                     std::int64_t target_owner_character,
	                                                                     bool defensive, bool defends_enabled,
	                                                                     double now, double next_inherit_time)
	{
		// WHOSE SUMMON IS THIS? First, and keyed on the character, so a caster who relogged mid-fight still
		// commands the pets they conjured before the relog. 0 on either side is "no character", which matches
		// nobody - an ordinary creature must never inherit anything.
		if (summon_owner_character == 0 || engager_character == 0 ||
		    summon_owner_character != engager_character)
		{
			return inherit_verdict::not_my_summoner;
		}
		// NEVER TURN ON YOUR OWN SUMMONER. This is reachable in play and not as an edge case: a player
		// standing in their own fire field is reported by the damage funnel as both the source and the victim,
		// so without this line the defensive half of the rule would set every one of their summons on them.
		if (target_id == engager_object_id)
		{
			return inherit_verdict::owner_is_target;
		}
		// NEVER TURN ON A LITTERMATE. The offensive half fires whenever the owner harms something, and an
		// owner's splash or field catches their own other summons - which would end with a caster's three
		// summons fighting each other while the thing that hit them walked away.
		if (target_owner_character != 0 && target_owner_character == summon_owner_character)
		{
			return inherit_verdict::sibling_is_target;
		}
		// THE HALF NOBODY ASKED FOR, and it is checked before the floor so that turning the dial off is a
		// clean "this never happens" rather than a rule that still consumes the retarget window.
		if (defensive && !defends_enabled)
		{
			return inherit_verdict::defense_disabled;
		}
		// THE RETARGET FLOOR. A summoner alternating swings between two creatures would otherwise flip their
		// pet's target on every blow and it would close on neither.
		if (now < next_inherit_time)
		{
			return inherit_verdict::too_soon;
		}
		return inherit_verdict::accept;
	}

	void world_runtime::summons_engage(const client_session& owner, std::uint32_t target_id, bool defensive,
	                                   double now)
	{
		namespace game = hb::shared::game;

		if (owner.character_id == 0 || target_id == 0)
		{
			return; // nothing to own the summons, or nothing for them to be set on
		}
		// THE FREE TEST FIRST. This runs off the damage funnel, which is the hottest shared path in the server
		// - every swing, every spell application, every field cell tick and every status tick passes through
		// it. A cap of 0 means summoning is OFF, and the configuration is read once at boot, so on a server
		// configured that way there cannot BE a summon and this returns without touching a thing.
		if (m_combat.spells.summon_max_per_caster <= 0)
		{
			return;
		}
		// EVERYTHING ABOUT THE TARGET, RESOLVED ONCE. All four facts below are properties of the target rather
		// than of each candidate summon, and resolving them inside the loop would walk both entity lists again
		// for every pet the caster owns.
		//
		// `target_owner_character` is what makes the sibling refusal decidable at all: it is non-zero only
		// when the target is ITSELF a summon, and then it names whose.
		std::int64_t target_owner_character = 0;
		std::string target_map;
		bool target_alive = false;
		game::combatant_identity foe{};
		if (const client_session* victim_player = find_session(target_id); victim_player != nullptr)
		{
			target_alive = !victim_player->dead;
			target_map = victim_player->map_name;
			foe = game::identity_of_player(victim_player->entity);
		}
		else if (const npc* victim_npc = find_npc(target_id); victim_npc != nullptr)
		{
			target_alive = !victim_npc->dead;
			target_map = victim_npc->map_name;
			target_owner_character = victim_npc->summoner_character_id;
			foe = game::identity_of_creature(victim_npc->entity);
		}
		if (!target_alive)
		{
			return; // a corpse is not something to be set on (and an id that resolved to nothing is not either)
		}
		const double floor_seconds =
			static_cast<double>(m_combat.spells.summon_retarget_delay_ms) / milliseconds_per_second;
		for (npc& summon : m_npcs)
		{
			if (summon.dead || !summon.is_summon())
			{
				continue;
			}
			const inherit_verdict verdict = summon_inherit_verdict(
				summon.summoner_character_id, owner.character_id, target_id, owner.entity.id(),
				target_owner_character, defensive, m_combat.spells.summon_defends_summoner, now,
				summon.next_inherit_time);
			if (verdict != inherit_verdict::accept)
			{
				continue;
			}
			// SAME MAP, and this is the summon's map against the TARGET'S map rather than against the owner's:
			// a summon that has been left behind on the map its owner just warped off is about to be orphaned
			// anyway, and setting it on something it can never path to would have it walk into a wall until
			// its lifetime ran out.
			if (summon.map_name != target_map)
			{
				continue;
			}
			// ALREADY ON IT: nothing to do, and deliberately no refresh of the retarget floor. The floor
			// bounds how often the target CHANGES; charging it for a confirmation would let a summoner who
			// keeps swinging at one creature freeze their pet's ability to switch when a second one arrives.
			if (summon.target_id == target_id)
			{
				continue;
			}
			// MAY IT ACTUALLY FIGHT THIS? The summon carries its owner's faction, so the shared permission gate
			// answers for it exactly as it does for any creature - and it is the summon's OWN permission, not
			// its owner's, that decides. An invulnerable keeper is the case that matters: a pet must never
			// swing at one, whatever its owner did.
			//
			// ONLY `forbidden` REFUSES, and `needs_force` is deliberately let through. needs_force means "this
			// is not hostile, so somebody has to say yes before it is struck" - and somebody did: the summoner
			// attacked it, which is the entire premise of inheritance. Requiring `allowed` would have read as
			// a pet that helps against enemy players and monsters but stands and watches while its owner
			// fights a deer, which is not what *"should attack what the summoner attacks"* says.
			//
			// It cannot be used to reach a PvP-immune player, and not because of this line: the two immunities
			// are symmetric, so neither the owner's blow nor the traveler's can land - and with no blow there
			// is no damage, so this function is never called for that pair at all.
			const game::combatant_identity self = game::identity_of_creature(summon.entity);
			if (game::attack_permission_of(self, foe, m_combat.pvp) == game::attack_permission::forbidden)
			{
				continue;
			}
			summon.target_id = target_id;
			summon.state = npc::ai_state::chase;
			summon.path.clear();
			summon.path_index = 0;
			summon.next_decision_time = now; // plan toward it on this tick, not on the next half-second
			summon.next_inherit_time = now + floor_seconds;
			log::debug("summon {} inherited target {} from character {} ({})", summon.entity.id(), target_id,
			           owner.character_id, defensive ? "defending" : "attacking");
		}
	}

	void world_runtime::nudge_summon_aside(const client_session& owner, int x, int y, double now)
	{
		namespace game = hb::shared::game;

		if (owner.character_id == 0)
		{
			return;
		}
		const game::map_data* map = m_maps.map_of(owner.map_name);
		if (map == nullptr)
		{
			return;
		}
		for (npc& summon : m_npcs)
		{
			if (summon.dead || !summon.is_summon() || summon.summoner_character_id != owner.character_id ||
			    summon.map_name != owner.map_name || summon.entity.tile_x() != x || summon.entity.tile_y() != y)
			{
				continue;
			}
			// PICK THE TILE THAT PUTS THE MOST GROUND BETWEEN US. Every free neighbour is a valid answer, so
			// the choice is made on the one thing that matters: stepping the summon FURTHER from its owner
			// rather than around them, so a corridor is cleared in the direction the owner is not walking.
			int best_x = 0, best_y = 0;
			int best_gain = 0;
			const int here_gap = game::chebyshev_distance(x, y, owner.entity.tile_x(), owner.entity.tile_y());
			for (int dy = -1; dy <= 1; ++dy)
			{
				for (int dx = -1; dx <= 1; ++dx)
				{
					if (dx == 0 && dy == 0)
					{
						continue;
					}
					const int step_x = x + dx;
					const int step_y = y + dy;
					if (!map->is_passable(step_x, step_y) ||
					    tile_occupied(owner.map_name, step_x, step_y, summon.entity.id()))
					{
						continue;
					}
					const int gain = game::chebyshev_distance(step_x, step_y, owner.entity.tile_x(),
					                                          owner.entity.tile_y()) -
					                 here_gap;
					if (best_gain == 0 || gain > best_gain)
					{
						best_gain = gain == 0 ? 1 : gain; // any free tile beats standing in the doorway
						best_x = step_x;
						best_y = step_y;
					}
				}
			}
			if (best_gain == 0)
			{
				continue; // boxed in: nothing this can do, and the owner's reject stands as it always did
			}
			// A ONE-TILE PATH, TAKEN NOW. tick_npcs walks `path` whatever state the creature is in, so this
			// needs no new state and cannot strand it: the very next decision tick re-derives the follow (or
			// chase) plan from scratch. The decision clock is pushed out one interval so decide_npc does not
			// clear this plan before it has been walked - a follower inside its heel distance clears its path.
			summon.path.assign(1, game::tile_coord{best_x, best_y});
			summon.path_index = 0;
			summon.next_step_time = now;
			summon.next_decision_time = std::max(summon.next_decision_time, now + npc_decision_interval_seconds);
			log::debug("summon {} yielded tile ({},{}) to its summoner (character {}) -> ({},{})",
			           summon.entity.id(), x, y, owner.character_id, best_x, best_y);
		}
	}

	bool world_runtime::find_free_tile_near(int origin_x, int origin_y, int radius,
	                                        const std::function<bool(int, int)>& is_free, int& out_x,
	                                        int& out_y)
	{
		// RING BY RING, NEAREST FIRST. `ring` is the Chebyshev distance from the origin, and it starts at 1
		// rather than 0 because the origin is the summoner's own tile - the single tile this whole search
		// exists to stop a creature landing on. A radius of 0 or less therefore searches nothing and answers
		// no, which is why the configuration refuses that value rather than accepting it as a tight setting.
		for (int ring = 1; ring <= radius; ++ring)
		{
			// The PERIMETER of the ring only. A full square walk would re-test every inner tile once per
			// ring - correct but quadratic in the radius for no gain, and it would also break the nearest-
			// first ordering by revisiting closer tiles after further ones have been rejected.
			for (int dy = -ring; dy <= ring; ++dy)
			{
				for (int dx = -ring; dx <= ring; ++dx)
				{
					if (std::max(std::abs(dx), std::abs(dy)) != ring)
					{
						continue; // an inner tile: a previous ring already asked about it
					}
					const int candidate_x = origin_x + dx;
					const int candidate_y = origin_y + dy;
					if (is_free(candidate_x, candidate_y))
					{
						out_x = candidate_x;
						out_y = candidate_y;
						return true;
					}
				}
			}
		}
		return false;
	}

	bool world_runtime::resolve_landing_tile(int x, int y, int radius,
	                                         const std::function<bool(int, int)>& is_free, int& out_x,
	                                         int& out_y)
	{
		// THE ONE RULE EVERY PLAYER-PLACEMENT PATH SHARES (world entry, warp/teleport/revive/recall arrival,
		// standing up in place): land exactly here if it is free - the overwhelmingly common case, and the
		// only one that costs no search at all - or on the nearest free tile within `radius` if it is not.
		// `is_free` is the caller's, same as find_free_tile_near's: it composes whatever "passable" and
		// "occupied" mean for that caller (map terrain + tile_occupied, with whatever exclude-id fits).
		//
		// THE SEARCH COST, AT tile_recovery_radius_tiles == 30: find_free_tile_near walks ring by ring, and a
		// SUCCESSFUL placement (the common case) stops at the first free ring - usually ring 1 - so this costs
		// one call to `is_free` per candidate ring tile until one passes, typically single digits. Only a
		// REFUSAL (every one of the 3,720 tiles in a 61x61 area around the destination is occupied or
		// impassable - 4*radius*(radius+1) ring tiles, matching the 61x61 - 1 origin count) pays the full
		// walk, and each `is_free` call here is one `map->is_passable` lookup (O(1)) plus one `tile_occupied`
		// scan (O(connected sessions + live NPCs), bounded by worldserver.json's max_players - 500 today - and
		// the world's spawn tables). That worst case is bounded in absolute terms and is NOT a per-tick cost:
		// it runs once per world-entry, warp or in-place revive, never in the movement hot path, so even a
		// genuinely boxed-in refusal is a one-off, not a recurring charge.
		if (is_free(x, y))
		{
			out_x = x;
			out_y = y;
			return true;
		}
		return find_free_tile_near(x, y, radius, is_free, out_x, out_y);
	}

	bool world_runtime::summon_placement_blocked(const client_session& caster,
	                                             const spell_definition& spell) const
	{
		namespace game = hb::shared::game;

		// ONLY A SPELL THAT SUMMONS IS JUDGED. Walked rather than flagged on the spell row, for the reason the
		// ward gate walks too: the outcome list is the authority on what a cast does, and a summary column
		// that disagreed with it would refuse casts that summon nothing.
		const bool summons = std::any_of(spell.outcomes.begin(), spell.outcomes.end(),
		                                 [](const spell_outcome_def& outcome)
		                                 {
			                                 return static_cast<game::outcome_kind>(outcome.kind) ==
			                                        game::outcome_kind::summon;
		                                 });
		if (!summons)
		{
			return false;
		}
		const game::map_data* map = m_maps.map_of(caster.map_name);
		if (map == nullptr)
		{
			return false; // no map to search: leave the refusal to the resolver, which says so in its note
		}
		int placed_x = 0;
		int placed_y = 0;
		return !find_free_tile_near(
			caster.entity.tile_x(), caster.entity.tile_y(), m_combat.spells.summon_placement_radius_tiles,
			[this, map, &caster](int x, int y)
			{ return map->is_passable(x, y) && !tile_occupied(caster.map_name, x, y, 0); },
			placed_x, placed_y);
	}

	npc* world_runtime::summon_creature(const client_session& caster, const spell_outcome_def& outcome,
	                                    const std::string& map_name, double now, std::string& note)
	{
		namespace game = hb::shared::game;

		// THE CANDIDATE LIST IS THE ROLL GROUP, and it needed no new mechanism at all (spells.md 4.50 item 7).
		// `roll_group` / `roll_weight` have been a weighted pick-one since world.db 0055 and Create Food has
		// used them since: N summon rows sharing one group, one winner per cast, each row naming its own
		// creature_id and its own weight. So by the time this function runs the choice is already made and
		// `outcome` IS the winner - there is nothing here to pick.
		//
		// THE SKILL FILTER IS NOT BUILT, deliberately and on the PM's instruction. The user's spec ends with
		// *"eventually a column specifying the skill level requirement"*, and `spell_outcomes.
		// required_skill_level` is already there as a dormant forward slot - but there is no skill table, no
		// skill id and no character skill row anywhere in this project, so there is nothing to compare it
		// against. What it will cost when skills exist is a REAL change to pick_roll_group_winner rather than a
		// line here: excluding candidates BEFORE the weighted walk redistributes the probability across the
		// survivors (dropping a weight-3 of 4 makes the remaining weight-1 certain), and the empty-eligible-set
		// case - a caster who qualifies for nothing in the group - is a decision nobody has taken.
		const creature_template* tmpl = m_creatures.template_of(outcome.creature_id);
		if (tmpl == nullptr)
		{
			note = std::format("skip - creature {} is not in the catalog", outcome.creature_id);
			return nullptr;
		}
		const int summon_cap = m_combat.spells.summon_max_per_caster;
		const int alive = live_summon_count(caster.character_id);
		if (alive >= summon_cap)
		{
			// THE CAP IS BOTH A BOUND ON THE WORLD AND A BALANCE DIAL, which is why it is authored in
			// worldserver.json combat.spells rather than compiled in. Without any cap a spammable INT 38 spell
			// adds a creature to the map on every cast, for the life of the server; WHICH cap is a power
			// question, and 1999 answered it with Magery/20 - a skill lookup this value stands in for.
			note = std::format("skip - caster already holds {} summon(s), cap {}", alive, summon_cap);
			return nullptr;
		}
		const game::map_data* map = m_maps.map_of(map_name);
		if (map == nullptr)
		{
			note = std::format("skip - '{}' is not a loaded map", map_name);
			return nullptr;
		}
		// --- WHERE IT GOES, AND THE AIM HAS NOTHING TO SAY ABOUT IT (user, 2026-09-08) ---
		//
		// THE SUMMONER IS THE ANCHOR: *"It should spawn on a free tile near the summoner"*. Summon Creature is
		// a ground-aimed spell, so before this the outcome placed the creature on the AIM tile - and a caster
		// clicking their own feet, which is the natural way to cast it, got a wolf conjured on top of
		// themselves. The click now chooses nothing for this spell at all, the same answer Recall gives.
		//
		// FREE MEANS TWO THINGS AND BOTH ARE CORRECTNESS, NOT TUNING:
		//
		//   is_passable, NOT is_walkable - which is a REAL change, and the fault it removes is the one the
		//   ground fields had before 0093's correction: is_walkable is "in bounds and not blocked" and says
		//   nothing about water, so a summon could be conjured standing on a lake. is_passable is the
		//   movement rule the client's pathfinder and this server's move validator both already use, so a
		//   summon can now only appear somewhere it could itself have walked to.
		//
		//   unoccupied by ANY live body, and exclude_id is 0 rather than the caster's - the summoner's own
		//   tile is exactly the tile that must be refused, so excluding them would restore the bug. One body
		//   per tile is an invariant the move validator already enforces, and violating it at conjure time is
		//   worse than at a step because nothing pushed the creature there.
		//
		// THE RADIUS IS THE ONLY DIAL (combat.spells.summon_placement_radius_tiles).
		int x = 0;
		int y = 0;
		if (!find_free_tile_near(caster.entity.tile_x(), caster.entity.tile_y(),
		                         m_combat.spells.summon_placement_radius_tiles,
		                         [this, map, &map_name](int tile_x, int tile_y)
		                         { return map->is_passable(tile_x, tile_y) &&
		                                  !tile_occupied(map_name, tile_x, tile_y, 0); },
		                         x, y))
		{
			// THE BOXED-IN CASE, and reaching it is normally impossible because summon_placement_blocked
			// refuses the cast at the release gate before a coin of mana is spent. It is still written, and
			// still says so, because the gate ran a WIND-UP ago: a second player or another creature can step
			// into the last free tile while the spell is being cast. That is a race rather than a rule, so it
			// is a note in the record and not a notice - a refusal arriving after the mana is spent reads as
			// a bug, which is the same argument place_ground_field and resurrect both make.
			note = std::format("skip - no free tile within {} of the summoner at ({},{})",
			                   m_combat.spells.summon_placement_radius_tiles, caster.entity.tile_x(),
			                   caster.entity.tile_y());
			return nullptr;
		}

		// A SYNTHETIC SPAWN DEF, so the instance is built by exactly the path every other creature is built by
		// (roll_creature -> init_npc_from_template): the same stat rolls, the same pacing derivation, the same
		// facing roll. id 0 is what makes it belong to NO spawn - nothing counts it against a spawn cap and
		// respawn_creatures will never try to replace it - and facing -1 is the monster default (random).
		creature_spawn_def conjured;
		conjured.id = 0;
		conjured.creature_id = tmpl->id;
		conjured.map_name = map_name;
		conjured.facing = -1;
		npc instance = roll_creature(conjured, *tmpl, x, y);
		// THE CASTER'S SIDE, which is 1999's own rule (Game.cpp:19271 passes m_cSide into bCreateNewNpc). It is
		// the difference between a summon and a monster: a creature spawned with its TEMPLATE'S faction is
		// hostile to everyone, so the first thing an Orc summoned by an Aresden mage would do is attack the
		// mage who summoned it. There is no reading of "summon" in which that is right.
		//
		// THE FACTION IS NOT OWNERSHIP - it only says who it will not attack. OWNERSHIP is the character id
		// below, and the two are separate on purpose: faction is a property of the creature that every
		// relationship test already reads, while ownership is a link to one particular player that only the
		// pet rules read.
		instance.entity.set_faction(caster.entity.get_faction());
		// --- OWNERSHIP (user, 2026-09-08) ---
		//
		// THE CHARACTER ID IS THE LINK, and the object id beside it is a log line and nothing more. An object
		// id is minted fresh by every world enter, so keying ownership on one would mean a summoner who
		// relogged inside their summon's 300-second window came back a stranger to their own pet: it would
		// stop following, stop inheriting, and stop counting against their cap - so relogging would be the way
		// to hold six summons at once. That is the same failure ground_field found on the caster of a fire
		// wall (relogging exempted you from your own wall), and it is fixed here the same way, before it can
		// be found again in play.
		instance.summoner_character_id = caster.character_id;
		// IT HEELS FROM THE MOMENT IT ARRIVES. roll_creature left it in `wander`, which for a conjured
		// creature means drifting around the tile it was cast on while its owner walks off - the behaviour the
		// user reported ("spawns as a basic entity and not an entity set to follow the summoner"). decide_npc
		// re-derives this every tick from whether the owner is still reachable, so this is only the starting
		// pose; an orphaned summon falls back to `wander` on its own.
		instance.state = npc::ai_state::follow;
		// ITS LIFETIME, from the outcome's own duration_ms - the same column apply_status uses for how long its
		// state lasts, read here for how long the creature lasts. 0 on the row means "the author did not say"
		// and takes the default; it does NOT mean forever, because forever is the accumulation the cap above
		// and this line both exist to prevent.
		const int lifetime_ms = outcome.duration_ms > 0 ? outcome.duration_ms
		                                                : m_combat.spells.summon_default_lifetime_ms;
		const double lifetime = static_cast<double>(lifetime_ms) / milliseconds_per_second;
		instance.expires_at_seconds = now + lifetime;
		// NOT PERSISTED - persist_new_creature is deliberately NOT called. A summon written to
		// gamedata.spawned_creatures would be restored by every reboot for the rest of the world's life, and
		// with no spawn to cap it nothing would ever remove it.
		m_npcs.push_back(std::move(instance));
		npc* placed = &m_npcs.back();
		// THE PLACED TILE IS IN THE NOTE because it is no longer the aim tile the caller already printed - the
		// record has to be able to say where a summon actually landed, and how far from its summoner it had to
		// go to find room.
		note = std::format("'{}' guid {} at ({},{}) for {:.0f}s ({} of {} alive)", placed->internal_name,
		                   placed->entity.id(), x, y, lifetime, alive + 1, summon_cap);
		return placed;
	}

	// --- RESURRECTION (#94; .claude/design/plans/spells.md 4.50 item 8) ---

	bool world_runtime::may_resurrect(std::uint32_t caster_id, const std::string& caster_map,
	                                  std::uint32_t target_id, const std::string& target_map, bool target_dead,
	                                  bool target_entered)
	{
		// FOUR TERMS, AND EACH ONE ANSWERS A DIFFERENT WAY OF GETTING THIS WRONG. Pure and static so the whole
		// table can be pinned without a world, because none of these answers is visible in play: the spell puts
		// a question to somebody ELSE'S client, so a refusal and an unanswered prompt look identical from the
		// caster's side.
		//
		//   entered  - a session that has not entered the world has no position and no client to ask.
		//   dead     - *"which can revive players when they are dead"*. A living target is not a target; this
		//              is the one term the 1999 handler also checks explicitly (Game.cpp:19977).
		//   not self - a corpse cannot cast, so a self-resurrection is unreachable through the cast path. It is
		//              refused anyway because unreachable-today is not the same as impossible, and the failure
		//              would be a player raising themselves for free from any future path that reaches here.
		//   same map - the beat resolves on the cast's own map (pending.map_name) and a body found on it is by
		//              construction on it, so this is a restatement rather than a filter. It is stated because
		//              the alternative - trusting the tile alone - is exactly how a cross-map resurrection
		//              would arrive the day anything else calls this.
		//
		// THERE IS DELIBERATELY NO FACTION TERM. Nothing in the user's spec limits who may be raised, the
		// answer belongs to the person being asked (that is what makes it a request rather than an
		// application), and a faction gate here would silently make the spell useless in the one place it
		// matters most - a mixed party, or a traveler.
		return target_entered && target_dead && target_id != caster_id && target_id != 0 && caster_id != 0 &&
		       caster_map == target_map;
	}

	void world_runtime::offer_resurrection(client_session& target, const client_session& caster, double now)
	{
		// A SECOND OFFER REPLACES THE FIRST (client_session::resurrect_offer_caster_id). Refusing instead would
		// turn one cast on a body into a LOCK on it - cast Resurrection on a corpse you have no intention of
		// raising and nobody else can raise it until the timer runs out - which is a griefing route, not a
		// rule. The newest offer is also the one whose caster is most likely still standing there.
		const bool replaced = target.resurrect_offer_caster_id != 0 &&
		                      now < target.resurrect_offer_expires_seconds;
		const int offer_ms = m_combat.spells.resurrect_offer_ms;
		const double offer_seconds = static_cast<double>(offer_ms) / milliseconds_per_second;
		target.resurrect_offer_caster_id = caster.entity.id();
		target.resurrect_offer_caster_name = caster.name;
		target.resurrect_offer_expires_seconds = now + offer_seconds;

		// THE PROMPT ITSELF, and it goes to ONE SESSION. *"It is a request revive not a forced revive"* (the
		// user) is a dialog on the dead player's screen - 1999's own flow, DEF_NOTIFY_RESURRECTPLAYER answered
		// by DEF_REQUEST_RESURRECTPLAYER_YES/NO (Game.cpp:11533 and 46853).
		//
		// NOTHING GOES TO THE CASTER, deliberately. From their side a refusal, a lapse and a target who alt-
		// tabbed are the same event - the body did not stand up - and inventing a notice to tell them apart
		// would hand out information about somebody else's choice that the spell does not owe them.
		//
		// THE NAME RIDES RAW. It is a character name: server-authored content, resolved (or shown raw) by the
		// client, never pre-localized here.
		hb::shared::net::resurrect_offer prompt;
		prompt.caster_id = caster.entity.id();
		prompt.caster_name = caster.name;
		prompt.expires_ms = static_cast<std::uint32_t>(offer_ms);
		target.conn.queue_message(prompt.serialize());

		log::info("resurrect: player {} ('{}') offers to raise player {} ('{}') at '{}' ({},{}) - {:.0f}s to "
		          "answer{}",
		          caster.entity.id(), caster.name, target.entity.id(), target.name, target.map_name,
		          target.entity.tile_x(), target.entity.tile_y(), offer_seconds,
		          replaced ? " (replaces a standing offer)" : "");
	}

	void world_runtime::handle_resurrect_answer(client_session& target,
	                                            const hb::shared::net::resurrect_answer& answer, double now)
	{
		// THE OFFER IS CHECKED BEFORE THE ANSWER IS READ, and that ordering is the anti-cheat rule rather than
		// tidiness: BOTH answers are dropped when no offer stands, so a modified client cannot use a "no" to
		// probe whether one does. 1999 disconnected for the same shape (Game.cpp:46868); our rule everywhere
		// else - handle_attack, the unlearned-spell gate - is the silent drop plus a log, so a forged message
		// teaches the sender nothing.
		if (target.resurrect_offer_caster_id == 0)
		{
			log::debug("resurrect answer dropped: player {} answered with no standing offer", target.entity.id());
			return;
		}
		if (answer.accept != 0)
		{
			// accept_resurrection re-validates EVERYTHING from scratch - the offer, its expiry and the target
			// still being dead - because the seconds between the prompt and the click are seconds in which any
			// of the three can have stopped being true.
			accept_resurrection(target, now);
			return;
		}
		// A REFUSAL IS AN ANSWER, so it clears the offer rather than leaving it to lapse. The difference is
		// visible: a body that said no can be offered again by the next caster immediately, instead of being
		// locked for the rest of a window nobody is waiting on any more.
		log::info("resurrect: player {} ('{}') declined player {}'s resurrection", target.entity.id(),
		          target.name, target.resurrect_offer_caster_id);
		target.resurrect_offer_caster_id = 0;
		target.resurrect_offer_expires_seconds = 0.0;
		target.resurrect_offer_caster_name.clear();
	}

	bool world_runtime::accept_resurrection(client_session& target, double now)
	{
		// THE OFFER IS RE-VALIDATED, NEVER TRUSTED. This is the function the consent reply will call, and a
		// reply is a client message: the 1999 server treated a YES with no standing offer as a hack and
		// disconnected for it (Game.cpp:46868). Our rule for the same shape is the silent drop plus a log -
		// what handle_attack and the unlearned-spell gate already do - so a modified client learns nothing.
		if (target.resurrect_offer_caster_id == 0)
		{
			log::debug("resurrect accept dropped: player {} has no standing offer", target.entity.id());
			return false;
		}
		if (now >= target.resurrect_offer_expires_seconds)
		{
			log::debug("resurrect accept dropped: player {} answered a lapsed offer", target.entity.id());
			target.resurrect_offer_caster_id = 0;
			return false;
		}
		if (!target.dead)
		{
			// They revived by their own hand while the prompt was up. Not a fault and not a hack - just an
			// answer to a question that stopped applying - so the offer is cleared and nothing happens.
			log::debug("resurrect accept ignored: player {} is already alive", target.entity.id());
			target.resurrect_offer_caster_id = 0;
			return false;
		}
		const std::uint32_t by = target.resurrect_offer_caster_id;
		const std::string by_name = target.resurrect_offer_caster_name;
		target.resurrect_offer_caster_id = 0;
		target.resurrect_offer_expires_seconds = 0.0;
		target.resurrect_offer_caster_name.clear();
		// THE OFFER IS SPENT EITHER WAY. revive_player_in_place re-checks the one thing accept_resurrection
		// cannot: whether the death tile (or anything near it) is still free. A caster whose target could not
		// stand up - the death tile is occupied and nothing is free nearby, both rare - watches the body stay
		// down, same as any resurrection nobody answered; the target's own Revive (home, full hp) remains
		// available and lands through perform_warp's own occupancy-aware placement.
		if (!revive_player_in_place(target, now))
		{
			log::info("resurrect: player {} ('{}') accepted player {} ('{}')'s resurrection but could not "
			          "stand up - no free tile near '{}' ({},{})",
			          target.entity.id(), target.name, by, by_name, target.map_name, target.entity.tile_x(),
			          target.entity.tile_y());
			return false;
		}
		log::info("resurrect: player {} ('{}') accepted player {} ('{}')'s resurrection and stood up at '{}' "
		          "({},{}) with {}/{} hp",
		          target.entity.id(), target.name, by, by_name, target.map_name, target.entity.tile_x(),
		          target.entity.tile_y(), target.current_hp, target.max_hp);
		return true;
	}

	bool world_runtime::revive_player_in_place(client_session& session, double now)
	{
		// *"They revive at their death location not their recall point"* (the user). So there is NO WARP here
		// at all, and that is the whole difference from revive_player: a dead player never moved - kill_player
		// leaves them exactly where they fell and the corpse holds its pose - so their current tile IS the
		// death location and standing them up needs no destination to resolve.
		//
		// WHICH ALSO MEANS THIS NEEDS NO SCHEMA. The death location only has to be PERSISTED for a player who
		// died, disconnected and came back, and that case cannot reach here: save_player writes a dead player
		// as the state they will revive INTO (full hp at the faction-home spawn), so they are already alive
		// somewhere else by the time anyone could cast on them. The persistence question is real, but it is a
		// question about that shipped auto-revive rule, not about this function. It is in the report.
		//
		// HALF HP by default, which is 1999's number on both of its resurrection paths (Game.cpp:19981, 46886)
		// and is what keeps this weaker than walking home: the Revive button gives FULL hp at the town spawn,
		// this gives half where you fell, and what you buy with the difference is not losing your position.
		// A CONFIG FRACTION rather than a compiled divisor (worldserver.json combat.spells) - it is the balance
		// dial of the whole spell, and the parser refuses anything outside (0, 1]. MP, SP and hunger are
		// deliberately untouched - our own revive_player does not touch them either, and 1999's wand topping all
		// three up is a divergence for the user to settle rather than one to smuggle in here.
		//
		// TILE OCCUPANCY - A CORPSE DOES NOT HOLD ITS TILE (tile_occupied, 1999 behavior), so a live player
		// can walk onto the exact tile this one died on while the body lies there. Standing up "in place"
		// without checking would put two live bodies on one tile, the one invariant the move validator, the
		// spell step-occupancy rule and now every other placement path rest on. Checked HERE - not earlier -
		// because only NOW, the moment the corpse is about to become a live body again, does the tile's
		// occupant actually matter.
		const int death_x = session.entity.tile_x();
		const int death_y = session.entity.tile_y();
		const hb::shared::game::map_data* map = m_maps.map_of(session.map_name);
		int stand_x = death_x;
		int stand_y = death_y;
		const bool landed =
			map != nullptr &&
			resolve_landing_tile(
				death_x, death_y, tile_recovery_radius_tiles,
				[this, map, &session](int x, int y)
				{ return map->is_passable(x, y) && !tile_occupied(session.map_name, x, y, session.entity.id()); },
				stand_x, stand_y);
		if (!landed)
		{
			log::warning("resurrect in place refused: no free tile within {} of the death tile ({},{}) on "
			             "'{}' for player {} ('{}') - staying dead",
			             tile_recovery_radius_tiles, death_x, death_y, session.map_name, session.entity.id(),
			             session.name);
			return false;
		}

		// FLOORED, not rounded, so the fraction reads the same way integer division did: a 0.5 of an odd max
		// gives the lower half, never the higher.
		session.current_hp = std::max(
			1, static_cast<int>(std::floor(static_cast<double>(session.max_hp) *
			                               m_combat.spells.resurrect_hp_fraction)));
		session.dead = false;
		// the same reset revive_player does, for the same reason - the body stands up here rather than being
		// moved, but it has still been immobile and its budget is still stale, so it restarts at one floor.
		session.move_ready_at_seconds = now + move_floor_of(session);
		session.last_move_seconds = now;
		session.settled_at_seconds = now;
		if (stand_x != death_x || stand_y != death_y)
		{
			// THE DEATH TILE WAS TAKEN WHILE THIS PLAYER WAS DOWN - rare (someone else had to walk onto a
			// corpse's exact tile), but the invariant is not negotiable. perform_warp is reused rather than a
			// bare set_tile because it is the one existing wire path that tells the OWNING client its new
			// position unprompted (world_warp) as well as re-streaming observers - no new message needed, and
			// the destination map is this player's own, so it is a same-map reposition, not a zone change.
			map_teleport nudge{};
			nudge.dest_map = session.map_name;
			nudge.dest_x = stand_x;
			nudge.dest_y = stand_y;
			if (!perform_warp(session, nudge))
			{
				// Cannot happen from a fresh occupancy check with no yield before it (nothing else can have
				// taken stand_x/stand_y in between on a single-threaded tick), but this guards the same
				// impossible case revive_player already guards: undo, stay dead, and let the body be raised
				// again on the next attempt.
				session.dead = true;
				session.current_hp = 0;
				log::error("resurrect in place: nudge to ({},{}) on '{}' failed unexpectedly for player {} "
				           "('{}') - staying dead",
				           stand_x, stand_y, session.map_name, session.entity.id(), session.name);
				return false;
			}
			log::info("resurrect in place: death tile ({},{}) on '{}' was occupied - player {} ('{}') stood "
			          "up at ({},{}) instead",
			          death_x, death_y, session.map_name, session.entity.id(), session.name, stand_x, stand_y);
		}
		else
		{
			session.entity.start_rest();
		}
		// EXACTLY THE TWO BROADCASTS revive_player SENDS, and for exactly its reasons: the hp bar on every
		// screen watching, and the dead flag itself - without the second, a revived player stayed a corpse on
		// every screen that had been watching the body, because entity_appeared's dead flag is only re-read on
		// a fresh stream and there is no warp here to trigger one.
		broadcast_entity_hp(session);
		broadcast_status(session);
		return true;
	}

	void world_runtime::expire_resurrect_offers(double now)
	{
		for (client_session& session : m_clients)
		{
			if (session.resurrect_offer_caster_id == 0 || now < session.resurrect_offer_expires_seconds)
			{
				continue;
			}
			// SILENT. Nothing was spent by the person who did not answer, and a notice telling a corpse that an
			// offer they ignored has lapsed is noise. The CASTER is not told either: they watched the body not
			// stand up, which is the whole of the information.
			log::debug("resurrect: player {}'s offer from player {} lapsed unanswered", session.entity.id(),
			           session.resurrect_offer_caster_id);
			session.resurrect_offer_caster_id = 0;
			session.resurrect_offer_expires_seconds = 0.0;
			session.resurrect_offer_caster_name.clear();
		}
	}

	// --- SCAN (#67; .claude/design/plans/spells.md 4.60) ---

	void world_runtime::send_scan_result(client_session& caster, std::uint32_t target_id,
	                                     const std::string& target_name, int hp, int max_hp, int mp,
	                                     int max_mp)
	{
		// ONE SMALL MESSAGE, TO ONE SESSION. 4.60 concluded the spell "needs no new packet" because 1999
		// answered down its ordinary client-message channel, and the REASONING behind that holds - the answer
		// goes to the CASTER ALONE, as a snapshot, and nothing is broadcast. What does not hold is the CHANNEL,
		// because neither of ours can carry it:
		//
		//   action_notice HAS NO PAYLOAD. It is a bare u16 code; four numbers and an entity id do not fit, and
		//                 widening it is a size change on a message every rejection path in the server uses.
		//   chat_message CARRIES FREE TEXT, which is precisely the thing our localization rule forbids the
		//                 server to compose. The original built " Player: %s HP:%d MP:%d." server-side; doing
		//                 that here would be a pre-resolved localized string on the wire. 1999 had no such rule.
		//
		// So the VALUES ride and the client composes them into a lang.json template. The name rides RAW for the
		// same reason: it is server-authored content - a character's name or a creature's internal_name - and
		// the client resolves it through its content cache or shows it raw.
		hb::shared::net::spell_scan_result result;
		result.target_id = target_id;
		result.target_name = target_name;
		result.hp = hp;
		result.max_hp = max_hp;
		result.mp = mp;
		result.max_mp = max_mp;
		caster.conn.queue_message(result.serialize());

		log::info("scan: player {} ('{}') scanned entity {} ('{}') - hp {}/{}, mp {}/{}", caster.entity.id(),
		          caster.name, target_id, target_name, hp, max_hp, mp, max_mp);
	}

	void world_runtime::reap_dead_creatures(double now)
	{
		for (auto it = m_npcs.begin(); it != m_npcs.end();)
		{
			// --- TWO WAYS A CREATURE LEAVES THE WORLD, AND THEY MEET HERE ---
			//
			// A FINISHED CORPSE: it died, its dying animation played, and the linger is over.
			// AN EXPIRED SUMMON: it never died at all - its conjured lifetime simply ran out (npc::
			// expires_at_seconds; spells.md 4.50 item 7).
			//
			// The second is NOT routed through kill_creature, deliberately. A summon running out of time is not
			// a kill: it must pay no experience, drop no loot and credit nobody, and every one of those is
			// something the death path does. What it shares with a reaped corpse is only the RETIREMENT - one
			// entity_vanished to everyone watching, then erase - so that is the only part it shares.
			const bool corpse_finished = it->dead && now - it->dead_since >= m_combat.corpse_linger_seconds;
			const bool summon_expired =
				!it->dead && it->expires_at_seconds > 0.0 && now >= it->expires_at_seconds;
			if (!corpse_finished && !summon_expired)
			{
				++it;
				continue;
			}
			if (summon_expired)
			{
				log::debug("summon: creature {} ('{}') conjured by character {} expired and vanished",
				           it->entity.id(), it->internal_name, it->summoner_character_id);
			}
			// retire it: tell every observer that knows it that it vanished, drop it from the persisted
			// population (so a reboot does not resurrect it), and erase it. Respawn on the spawn's timer is a
			// later slice; the spawn slot simply frees.
			const std::uint32_t id = it->entity.id();
			hb::shared::net::entity_vanished message;
			message.object_id = id;
			const hb::shared::net::message serialized = message.serialize();
			for (client_session& observer : m_clients)
			{
				if (observer.entered && known_contains(observer.known_ids, id))
				{
					observer.conn.queue_message(serialized);
					std::erase(observer.known_ids, id);
				}
			}
			// A SUMMON WAS NEVER PERSISTED, so there is no row to remove and asking for one is a database call
			// per expiry that can only ever match nothing. is_summon() is the whole test: summoner_character_id
			// is set on exactly the instances summon_creature skipped persist_new_creature for.
			if (!it->is_summon())
			{
				m_gamedata.remove("spawned_creatures", {{"guid", static_cast<std::int64_t>(id)}});
			}
			it = m_npcs.erase(it);
		}
	}

	// --- spells (.claude/design/plans/spells.md) ---

	world_runtime::status_gates world_runtime::gates_of(const std::vector<active_status>& statuses) const
	{
		namespace game = hb::shared::game;

		status_gates gates;
		// ONE RUNNING PRODUCT, because the column can point both ways (world.db 0078 replaced the action-time
		// percentage `speed_scale_pct` with `speed_modifier_factor`, a SPEED factor where 1.0 is normal, below
		// is slower and above is faster) and every live status multiplies into it. It starts at normal, so an
		// entity carrying nothing - and an entity carrying only statuses that leave the column at its 1.0
		// default - composes to exactly normal and no cadence moves.
		double composed = game::speed_modifier_factor_normal;
		for (const active_status& live : statuses)
		{
			const status_effect_definition* def = m_spells.status_of(live.status_effect_id);
			if (def == nullptr)
			{
				continue; // a status whose catalog row went away gates nothing; the sweep will expire it
			}
			gates = fold_action_gates(gates, *def);
			composed = fold_speed_factor(composed, def->speed_modifier_factor);
		}
		// ONE inversion for the whole entity, after every status has folded in.
		gates.speed_scale = speed_scale_of(composed);
		return gates;
	}

	world_runtime::status_gates world_runtime::fold_action_gates(status_gates running,
	                                                             const status_effect_definition& status)
	{
		// OR, SIX TIMES, AND NOTHING ELSE. A gate is a PERMISSION, so one status carrying it is enough and no
		// second status can hand it back - which is what makes Hold Person, Paralyze and Inhibition Casting
		// pure data (spells.md 4.50 items 15, 16, 19): blocks_move IS the hold, blocks_cast IS the silence, and
		// a row that sets both is a stronger hold without a line of code knowing either spell exists.
		//
		// THE GATES AND THE SPEED FACTOR ARE NOT THE SAME KIND OF THING and are deliberately folded apart. A
		// permission composes by disjunction; a quantity composes by a product (fold_speed_factor) or by a sum
		// (status_defense_bonus). Three compositions, three functions, and the difference between them is the
		// design rather than an inconsistency to be tidied away.
		running.blocks_move = running.blocks_move || status.blocks_move;
		running.blocks_attack = running.blocks_attack || status.blocks_attack;
		running.blocks_cast = running.blocks_cast || status.blocks_cast;
		running.blocks_pickup = running.blocks_pickup || status.blocks_pickup;
		// world.db 0101. Two more PERMISSIONS, folded the same way and for the same reason: concealment and a
		// reversed control scheme are states you are in or are not, and a second status must not be able to
		// undo the first one's.
		running.concealed = running.concealed || status.hides_from_enemies;
		running.inverts_movement = running.inverts_movement || status.inverts_movement;
		// --- THE KNOWLEDGE THAT OUTLIVED ITS CODE: THIS FOLD IS ALL-OR, AND THAT IS NOT A RULE ---
		//
		// Every line above is a disjunction, so a reader arriving today would reasonably conclude that
		// "fold every field the same way" is what this function means. IT IS NOT, and until world.db 0106
		// this function proved it: `cast_success_modifier_pct` (0101, Confusion) was a QUANTITY in
		// percentage points and was folded with `+=`, because two confusions have to be worse than one
		// while two silences are exactly as silent as one. 0106 moved Confusion onto `disguises_factions`
		// - the 1999 spell is a faction lie and nothing else - and the shift lost its last author, so the
		// field, this addend and the self-test that pinned `fold({&confusion, &confusion}) == -80` were all
		// removed with it. The column stays in world.db as a future capability; the C++ did not.
		//
		// SO THE NEXT QUANTITY ADDED TO status_gates MUST NOT COPY THE LINES ABOVE. A permission ORs, a
		// percentage-point quantity SUMS (as status_defense_bonus does), and a factor MULTIPLIES with a
		// single post-pass clamp (as fold_speed_factor does). Three composition rules, and picking the
		// wrong one is silent: an ORed quantity simply makes the second application free, which reads as a
		// balance decision nobody took. There is no live test guarding this any more, because there is no
		// live field to guard - this comment is the guard, and it is why it is this long.
		return running;
	}

	bool world_runtime::outcome_harms_subject(int kind, bool status_is_affliction)
	{
		namespace game = hb::shared::game;

		switch (static_cast<game::outcome_kind>(kind))
		{
		case game::outcome_kind::damage:
		case game::outcome_kind::drain_pool:
			// The two that take something away by construction. drain_pool is the signed twin of restore_pool
			// (4.38) and is only ever authored negative-going, which is what makes it a member here.
			return true;
		case game::outcome_kind::apply_status:
			// THE ONLY KIND WHOSE ANSWER IS IN THE ROW IT NAMES. status_effects.positive is exactly this
			// question already asked and answered by the content: 1 is a boon, 0 an affliction. Chilling
			// yourself with your own Blizzard is harm and safe mode still stops it; warding yourself is not.
			return status_is_affliction;
		case game::outcome_kind::place_field:
			// A HAZARD IS HARM, and it is listed for completeness rather than because it is reachable: a
			// place_field is applied above the occupant loop (it acts on the map, not on whoever is standing
			// there) and never reaches the self-skip. Answering it correctly anyway costs a line and means a
			// future refactor that DOES route it through here does not quietly open a hole.
			return true;
		case game::outcome_kind::none:
		case game::outcome_kind::heal:
		case game::outcome_kind::restore_pool:
		case game::outcome_kind::satiate_hunger:
		case game::outcome_kind::remove_status:
		case game::outcome_kind::create_item:
		case game::outcome_kind::summon:
		case game::outcome_kind::teleport:
		case game::outcome_kind::resurrect:
		case game::outcome_kind::scan_vitals:
		case game::outcome_kind::steal_ground_item:
		case game::outcome_kind::damage_durability:
			break;
		default:
			break;
		}
		// EVERY REMAINING KIND IS NOT HARM, and the default direction is chosen rather than inherited. An
		// unknown kind (a world.db newer than this binary) reaching here would be one the boot validator
		// already dropped, so the choice only decides what a future kind does before somebody classifies it -
		// and "the caster is not skipped" makes a new outcome VISIBLY wrong on a self-cast, where "silently
		// skipped" is precisely the failure mode this whole function exists to have ended.
		//
		// damage_durability IS LISTED AS NOT-HARM and that is deliberate: Armor Break's durability outcome
		// always travels beside a damage row, and that row is what safe mode protects the caster from. Making
		// the durability half harm as well would change nothing about which casts are skipped and would only
		// duplicate the decision in two places.
		return false;
	}

	double world_runtime::fold_speed_factor(double running, double authored)
	{
		// THE RULE, whole: an entity's speed factor is the PRODUCT of every live status's
		// speed_modifier_factor. Nothing selects, nothing wins, and nothing stops at normal (the user,
		// 2026-09-07: "All multiplications should be cumulative. i.e. speed at 1.0, and we get a reduction of
		// 50%, then speed is now 0.5 - if we get another 50% reduction it's 0.25 and so on. The multiplication
		// happens on the actual current value not the base value").
		//
		// SLOWS THEREFORE COMPOUND, and that is the chosen behaviour rather than an oversight: two 50%
		// reductions are 0.25 speed, not 0.5. An earlier shape had the worst factor win outright so that they
		// could not; that is gone rather than hedged. What stops the compounding running away is the single
		// floor in speed_scale_of, not anything here - a third 50% slow finds the product already at 0.25 and
		// changes nothing.
		//
		// INCREASES NEED NO SEPARATE RULE. A product handles any mix, so "the increase applies first, then the
		// reduction" is satisfied automatically: 1.5 * 0.667 is normal whichever order it is written in.
		//
		// TWO SLOWS MEANS TWO DIFFERENT STATUSES. Re-applying the same status never appends a second entry -
		// apply_status finds the existing one and lets its reapply_policy decide - so compounding needs two
		// distinct status rows that both author the column. Nothing does today: Chill is the only status
		// authoring it at all, and Haste (spells.md 4.50 item 17) is unbuilt, so every live number is unmoved
		// by this and self_test_speed_composition() is the only thing that reaches a composed case.
		//
		// PER STATUS, NOT PER STACK: a status carrying stacks = 3 folds in once, exactly as
		// status_defense_bonus counts a stacked shield once. `stacks` is a display count on the wire and
		// nothing numeric reads it; making speed its first consumer would be a design decision nobody has
		// taken.
		//
		// NOTHING IS CLAMPED HERE. A single row may author whatever the world.db CHECK (> 0) admits, and the
		// only bound in the whole composition is the one speed_scale_of() puts on the finished product.
		return running * authored;
	}

	double world_runtime::speed_scale_of(double composed_factor)
	{
		namespace game = hb::shared::game;

		// THE FLOOR, and it is a GAME RULE rather than a guard against the division below (the user,
		// 2026-09-07: "a minimum of 0.25 speed would avoid the full stop"). Because factors compound, enough
		// slows would otherwise approach a standstill; quarter speed is the slowest anything can be made by
		// stacking, so a third 50% slow on top of two changes nothing and a full stop stays the exclusive job
		// of blocks_move (Hold Person, Paralyze - spells.md 4.50 items 15-16).
		//
		// IT APPLIES ONCE, TO THE PRODUCT, never to an individual factor - which is why it lives here and not
		// in fold_speed_factor. ONE clamp with ONE reason: there is deliberately no second, defensive
		// epsilon-guard beside it, because 0.25 is nowhere near zero and the division below therefore cannot
		// see a pathological divisor whatever the statuses did. The clamp IS the safety, and it is the rule.
		//
		// The increase direction is unbounded on purpose - no maximum was asked for.
		const double applied = std::max(composed_factor, game::speed_modifier_factor_composed_minimum);
		// back into ACTION TIME, which is what every cadence multiplies by and the reciprocal of a speed: a
		// factor of 0.667 (the chilled entity) stretches an action to 1.5x its length, and the floor caps that
		// stretch at 4x. The conversion happens once, here, so not one call site has to know the column
		// changed shape.
		return game::speed_modifier_factor_normal / applied;
	}

	int world_runtime::status_defense_bonus(const std::vector<active_status>& statuses) const
	{
		// SUMMED, not multiplied - the third of the three composition rules fold_action_gates names, and the
		// difference from the speed factor above is the design rather than an inconsistency. A speed modifier is
		// a FACTOR, so it composes by a PRODUCT and its compounding is bounded once, by the floor in
		// speed_scale_of. (It did once compose by "the worst one wins"; that shape is gone - fold_speed_factor
		// states why - and this comment described it for a while after it was.) Defence is a QUANTITY in the
		// same unit as a worn breastplate, so two shields add exactly the way two pieces of armour do. The
		// mitigation curve (min(cap, def/(def+k))) already bounds the result, so nothing here needs a cap of its
		// own to stay safe.
		int bonus = 0;
		for (const active_status& live : statuses)
		{
			const status_effect_definition* def = m_spells.status_of(live.status_effect_id);
			if (def == nullptr)
			{
				continue; // a status whose catalog row went away grants nothing; the sweep will expire it
			}
			bonus += def->defense_bonus;
		}
		return bonus;
	}

	bool world_runtime::status_jumbles_chat(const std::vector<active_status>& statuses) const
	{
		// THE EARLY EXIT IS THE POINT. Almost every line in the world is spoken and heard by somebody carrying
		// no status at all, and for them this is an empty-vector test and nothing else.
		for (const active_status& live : statuses)
		{
			const status_effect_definition* def = m_spells.status_of(live.status_effect_id);
			if (def != nullptr && def->jumbles_chat)
			{
				return true;
			}
		}
		return false;
	}

	double world_runtime::status_protection_scale(const std::vector<active_status>& statuses,
	                                              const hb::shared::game::aspect_set& carried) const
	{
		return catalog_protection_scale(m_spells, statuses, carried);
	}

	double world_runtime::catalog_protection_scale(const spell_service& catalog,
	                                               const std::vector<active_status>& statuses,
	                                               const hb::shared::game::aspect_set& carried)
	{
		namespace game = hb::shared::game;

		// EACH PROTECTION TAKES ITS SHARE OF WHAT THE ONE BEFORE IT LEFT, so what they let through MULTIPLIES
		// rather than what they stop adding up. Two 30s leave 0.49 of the hit, not 0.40, and two 60s leave 0.16
		// rather than turning into an immunity neither row asked for. A protection of 100 leaves exactly 0.0
		// and the resolver reports that as spell_hit_result::immune rather than as a 0 that looks like a miss.
		//
		// The subtraction below is the whole inversion (world.db 0078): a modifier says how much is STOPPED and
		// this function needs how much GETS THROUGH. Clamped per row before the subtraction so an entry the
		// catalog somehow admitted out of range cannot make a factor negative and flip the sign of a hit.
		//
		// ONE PASS OVER THE STATUSES, ASKING MEMBERSHIP RATHER THAN EQUALITY, and that is the same answer as
		// asking once per aspect and multiplying. A bow shot is {physical, arrow}: a modifier row keys on
		// EXACTLY ONE aspect, so it can match at most one member of the set and is folded at most once
		// whichever way the question is put. Composing across aspects therefore uses the same
		// multiplied-remainders rule they already compose by WITHIN one aspect - so there is ONE composition
		// rule in the system rather than two, and the order the aspects are carried in cannot matter.
		//
		// A SPELL'S SET COMES FROM world.db 0112 (spell_service's aspect_closure, computed at load), so a Fireball
		// asks `fire` and `elemental` in this single walk: Magic Protection's row on `elemental` matches it once,
		// and a future Fire Protection row on `fire` needs no code to be written for it. NOTHING HERE WALKS A
		// PARENT - the closure already did, once, at boot.
		//
		// The MODIFIER LIST IS SPARSE: a status with no entry for any carried aspect protects against nothing
		// here, which is why the inner loop simply skips rather than defaulting.
		double scale = 1.0;
		for (const active_status& live : statuses)
		{
			const status_effect_definition* def = catalog.status_of(live.status_effect_id);
			if (def == nullptr)
			{
				continue;
			}
			for (const status_effect_definition::damage_modifier& modifier : def->damage_modifiers)
			{
				if (!carried.contains(modifier.aspect))
				{
					continue;
				}
				scale = fold_protection_scale(scale, modifier.protection_pct);
			}
		}
		return std::clamp(scale, 0.0, 1.0);
	}

	double world_runtime::fold_protection_scale(double running, int protection_pct)
	{
		namespace game = hb::shared::game;

		// THE WHOLE INVERSION, IN ONE LINE (world.db 0078): a row says how much is STOPPED and every caller
		// needs how much GETS THROUGH. Lifted out of the walk above so the composition rule is drivable by a
		// self-test - it is the exact mirror of fold_damage_output_factor on the other column of the same table,
		// and both exist for that reason.
		const int protection =
			std::clamp(protection_pct, game::magic_protection_pct_none, game::magic_protection_pct_immune);
		return running * static_cast<double>(game::magic_protection_pct_immune - protection) / percent_full;
	}

	bool world_runtime::protection_blocks_status(double protection_scale)
	{
		// ONE POINT, NOT A CURVE - the full argument is on the declaration in world_runtime.h and is not
		// repeated here, because the thing a reader needs at THIS line is that the narrowness is deliberate:
		// a partial ward changes nothing about a rider, and only a remainder of zero stops one.
		return protection_scale <= 0.0;
	}

	int world_runtime::protection_scaled_damage(int amount, double protection_scale)
	{
		// ONE ROUNDING RULE FOR EVERY QUANTITY A WARD TOUCHES. Round to nearest, halves away from zero, and NO
		// FLOOR - the floor is the whole point: a floor of 1 would leak damage through a remainder of 0.0, and
		// total immunity is the one thing that value exists to express. Lifted out of the three sites that had
		// written the identical expression by hand (the beat resolver's damage case, the field tick's, and the
		// periodic status tick) so a ward cannot round one kind of damage differently from another - which is
		// exactly the drift spells.md 4.68 asks against by requiring a tick be scaled "exactly as a spell's
		// damage outcome is scaled".
		//
		// The remainder is already clamped to 0..1 by status_protection_scale, so this cannot amplify.
		return static_cast<int>(std::lround(static_cast<double>(amount) * protection_scale));
	}

	double world_runtime::status_damage_output_scale(const std::vector<active_status>& statuses,
	                                                 const hb::shared::game::aspect_set& carried) const
	{
		return catalog_damage_output_scale(m_spells, statuses, carried);
	}

	double world_runtime::catalog_damage_output_scale(const spell_service& catalog,
	                                                  const std::vector<active_status>& statuses,
	                                                  const hb::shared::game::aspect_set& carried)
	{
		namespace game = hb::shared::game;

		// THE MIRROR OF status_protection_scale ABOVE, walking the same sparse list on the same key and
		// reading the OTHER column. Protection asks what a pass arriving at this entity is reduced to; this
		// asks what a pass this entity DEALS is multiplied by, which is Berserk (spells.md 4.50 item 18).
		//
		// THIS IS THE FIRST READ OF damage_modifier_factor EVER. It has been loaded and range-checked since
		// world.db 0078 and read by nothing at all - spell_service.h called it "a declared forward slot" in as
		// many words - so until Berserk's row is seeded this loop finds no entry, returns exactly 1.0, and not
		// one live damage number moves. That identity is the acceptance test for the whole change and is
		// pinned by self_test_damage_output_composition.
		//
		// SPARSE, SO NO ENTRY MEANS NO CHANGE. A status with no modifier row for any carried aspect
		// contributes nothing, which is why the inner loop skips rather than defaulting - the same contract
		// the protection walk relies on, and the reason a Berserk row on `physical` cannot touch a spell.
		//
		// THAT REASON SURVIVED THE MODEL (world.db 0112). A cast asks its whole closure, so the question "can
		// Berserk reach a spell" is answered by the DATA rather than by this loop: no seeded spell declares
		// `physical` or anything under it, and spell_service refuses a declaration that would, so no cast's set
		// contains it. self_test_damage_type_model asserts that negative over every shipped spell, because
		// widening the key is exactly the change that could hand every mage a berserker's damage without a
		// symptom anyone would notice.
		//
		// NOT CLAMPED, and the asymmetry with the protection walk above is deliberate. A protection is a
		// remainder and must stay inside 0..1 or a hit changes sign; an output factor has no upper bound
		// anybody asked for and a genuine meaning at zero. The per-row floor is applied at LOAD
		// (spell_service.cpp clamps to damage_modifier_factor_floor and says so), so nothing negative can
		// reach here to flip a blow into a heal.
		double scale = game::damage_modifier_factor_normal;
		for (const active_status& live : statuses)
		{
			const status_effect_definition* def = catalog.status_of(live.status_effect_id);
			if (def == nullptr)
			{
				continue; // a status whose catalog row went away scales nothing; the sweep will expire it
			}
			for (const status_effect_definition::damage_modifier& modifier : def->damage_modifiers)
			{
				if (!carried.contains(modifier.aspect))
				{
					continue;
				}
				scale = fold_damage_output_factor(scale, modifier.damage_modifier_factor);
			}
		}
		return scale;
	}

	double world_runtime::fold_damage_output_factor(double running, double authored)
	{
		// A PRODUCT, the same shape as fold_speed_factor and for the same stated reason: two boons COMPOUND
		// rather than one winning. Two +50% rows give 2.25x, not 1.5x. Nothing composes today - Berserk is one
		// status, max_stacks 1, so re-applying it resolves through reapply_policy into the same entry and can
		// never produce two live terms - and that is a reason to keep the rule to one line rather than a
		// reason to doubt it.
		//
		// NO FLOOR AND NO CEILING. Speed needs a composed minimum because enough slows approach a standstill
		// and there is a division waiting; damage has neither hazard, and 0.0 is a value a row may legitimately
		// author to mean "deals nothing".
		return running * authored;
	}

	int world_runtime::scale_damage_output(int raw, double factor)
	{
		// ROUNDED TO NEAREST, AND NOT FLOORED AT 1. The floor belongs to mitigated_damage, which is the
		// DEFENDER's rule ("a swing always lands for at least 1") and still runs afterwards on every melee
		// path. A second floor here would mean a status authoring 0.0 still dealt damage, and "deals nothing"
		// is the one thing that value exists to say - the same argument the spell path's magic mitigation
		// already makes for protection_pct 100.
		//
		// A factor of exactly 1.0 returns `raw` UNCHANGED rather than approximately unchanged, which is what
		// makes it safe to put this on every damage site before any row authors the column.
		if (raw <= 0)
		{
			return 0;
		}
		return static_cast<int>(std::lround(static_cast<double>(raw) * factor));
	}

	bool world_runtime::damage_breaks_status(int delta, bool breaks_on_damage)
	{
		// ONE NEGATIVE-ONLY READING, and it is deliberately the SAME one the cast cancel makes three lines
		// above its call site: harmful is delta < 0, and neither a heal nor a zero blow is harmful. A
		// peace-stance swing and a swing inside a no-damage zone both arrive here with a delta of 0 - they
		// announce a motion and land nothing - so neither releases a hold, which is what "released by damage"
		// means (spells.md 4.50 item 15).
		return breaks_on_damage && delta < 0;
	}

	bool world_runtime::status_breaks_on(const status_effect_definition& definition, status_break_cause cause)
	{
		// THREE CAUSES, THREE COLUMNS, AND NO CLEVERNESS. A switch rather than a table or a member pointer,
		// because the ONE failure this function exists to prevent is a cause reading the wrong column, and a
		// switch is the form in which that mistake is visible on the page. `default:` is deliberately absent -
		// the enum is closed, so adding a fourth cause is a compiler error here rather than a silent `false`
		// discovered in play.
		switch (cause)
		{
		case status_break_cause::damage:
			return definition.breaks_on_damage;
		case status_break_cause::cast:
			return definition.breaks_on_cast;
		case status_break_cause::attack:
			return definition.breaks_on_attack;
		}
		// An out-of-range value cast in from outside the enum: break NOTHING. A new cause must fail toward
		// leaving statuses alone, exactly as every absent column reads as its pre-migration default.
		return false;
	}

	bool world_runtime::break_statuses_for(std::vector<active_status>& statuses, status_break_cause cause) const
	{
		// A STATUS WHOSE CATALOG ROW WENT AWAY IS LEFT ALONE, matching every other walk here: it gates nothing
		// and scales nothing, and the expiry sweep will drop it if it ever had a clock. Guessing that an
		// unknown row was breakable would delete a status on a content edit.
		const std::size_t before = statuses.size();
		std::erase_if(statuses,
		              [this, cause](const active_status& live)
		              {
			              const status_effect_definition* def = m_spells.status_of(live.status_effect_id);
			              return def != nullptr && status_breaks_on(*def, cause);
		              });
		return statuses.size() != before;
	}

	bool world_runtime::break_statuses_on_damage(std::vector<active_status>& statuses, int delta) const
	{
		// THE SAME FUNNEL THE CAST CANCEL USES, and that is the whole placement argument (spells.md 4.35a2):
		// every blow in the world - a claw, a blade, a spell outcome, a periodic status tick, the debug kill -
		// already routes its health change through apply_health_delta, so this is one check in one place
		// rather than five copies of one rule waiting to fall out of step. A hold that only broke on melee
		// would be exactly that bug, and it would look like a balance quirk rather than a missing hook.
		//
		// THE DELTA IS PASSED IN RATHER THAN ASSUMED HARMFUL so that damage_breaks_status - the pure rule the
		// self-test drives - is the rule production actually runs, and not a second copy of it that can drift
		// from the caller's own `harmful` test. Asked with `true` for the column so it answers the DELTA half
		// alone; the column half is status_breaks_on's, one call below, per live status.
		if (!damage_breaks_status(delta, true))
		{
			return false; // a heal, or a zero blow: nothing was taken, so nothing is released
		}
		return break_statuses_for(statuses, status_break_cause::damage);
	}

	bool world_runtime::break_statuses_on_cast(std::vector<active_status>& statuses) const
	{
		// NO RULE IN FRONT OF IT, unlike damage. There is no "harmless cast" to filter out: by the time this
		// is called the cast is SPENT, and spending it is the whole event. What a cast then goes on to do -
		// land, resist, find nobody on the tile - is decided a wind-up later and cannot un-spend it.
		return break_statuses_for(statuses, status_break_cause::cast);
	}

	bool world_runtime::break_statuses_on_attack(std::vector<active_status>& statuses) const
	{
		// NO RULE IN FRONT OF IT EITHER, and here that is a DECISION rather than an absence. A peace-stance
		// swing and a swing inside a no-damage zone reach this line: they commit the swing, play the animation
		// and consume the cooldown, and this column is about the ACT. That is the deliberate opposite of
		// breaks_on_damage's zero-delta reading, and the two are supposed to disagree about the same swing -
		// a mimed punch frees nobody from a hold, and it still costs you your concealment.
		return break_statuses_for(statuses, status_break_cause::attack);
	}

	bool world_runtime::status_survives_death(const status_effect_definition* definition)
	{
		// ONLY A ROW THAT SAYS SO (status_effects.persists_through_death, world.db 0116; spells.md 4.79). The ruling is
		// "death clears every status" with the exception written as data, so the burden of proof sits on the survivor.
		//
		// A STATUS WHOSE CATALOG ROW WENT AWAY DOES NOT SURVIVE, the deliberate opposite of break_statuses_for, which
		// leaves such a status alone. Both defaults fail toward their column's zero: a break that guessed would DELETE a
		// status on a content edit, and a death that guessed would KEEP one past the event the ruling says ends them all.
		return definition != nullptr && definition->persists_through_death;
	}

	bool world_runtime::shed_statuses_at_death(std::vector<active_status>& statuses,
	                                           const std::function<const status_effect_definition*(int)>& status_of)
	{
		// erase_if keeps the survivors in the order they were applied, so the set a death announces lists them as the
		// set before it did, minus what went.
		const std::size_t before = statuses.size();
		std::erase_if(statuses,
		              [&status_of](const active_status& live)
		              { return !status_survives_death(status_of(live.status_effect_id)); });
		return statuses.size() != before;
	}

	bool world_runtime::status_expired(double expires_at, double now)
	{
		// AN INDEFINITE STATUS NEVER EXPIRES, and the sentinel is tested FIRST rather than folded into the
		// comparison, because the naive `expires_at <= now` is true for it on the very first sweep after it
		// lands. That is not a status that expires early - it is a status that is applied, broadcast, and
		// gone within one 2 ms poll, which from a client looks exactly like the spell not working at all.
		if (expires_at <= status_indefinite_expiry)
		{
			return false;
		}
		return expires_at <= now;
	}

	bool world_runtime::expiry_outlasts(double candidate, double current)
	{
		// THE SENTINEL BREAKS THE ORDERING, which is the entire reason this is a function. 0.0 sorts BELOW
		// every real deadline while MEANING later than all of them, so `>` gives the wrong answer in both
		// directions: it would let a 60-second reapply put a clock on an indefinite status, and it would stop
		// an indefinite reapply from lifting the clock off a timed one.
		if (current <= status_indefinite_expiry)
		{
			return false; // nothing outlasts forever - not even another forever, which changes nothing
		}
		if (candidate <= status_indefinite_expiry)
		{
			return true; // forever outlasts every deadline
		}
		return candidate > current;
	}

	void world_runtime::load_character_spells(client_session& session)
	{
		session.known_spells.clear();
		std::vector<std::int64_t> orphans;
		for (const auto& row : m_player.select("character_spells", {"id", "internal_spell_name"},
		                                       {{"character_id", session.character_id}}))
		{
			const auto* stored = std::get_if<std::string>(&row.at("internal_spell_name"));
			if (stored == nullptr || stored->empty())
			{
				continue;
			}
			if (m_spells.definition_of_name(*stored) == nullptr)
			{
				// NON-EXISTENCE, and only non-existence: the catalog no longer holds a spell by this name, so
				// the row references nothing and is dead weight. It is NEVER deleted because a REQUIREMENT is
				// unmet - losing the INT for a spell disables it, it does not unlearn it (spells.md 4.14 /
				// 4.17), and conflating the two would destroy a 43,000-gold purchase the moment a ring came off.
				orphans.push_back(as_int64(row.at("id")));
				continue;
			}
			session.known_spells.push_back(*stored);
		}
		for (const std::int64_t id : orphans)
		{
			log::warning("spells: character {} held row {} naming a spell no longer in the catalog - deleted",
			             session.character_id, id);
			m_player.remove("character_spells", {{"id", id}});
		}
		log::info("spells: character {} knows {} spell(s)", session.character_id, session.known_spells.size());
	}

	bool world_runtime::knows_spell(const client_session& session, const std::string& spell_name) const
	{
		return std::find(session.known_spells.begin(), session.known_spells.end(), spell_name) !=
		       session.known_spells.end();
	}

	bool world_runtime::grant_spell(client_session& session, const spell_definition& spell, std::int64_t gold_cost)
	{
		if (knows_spell(session, spell.spell_name))
		{
			return false; // already in the book; UNIQUE (character_id, internal_spell_name) would refuse it too
		}
		// THE DEBIT IS PLANNED BEFORE ANYTHING IS WRITTEN, and the session is touched only after the transaction
		// commits (magic-shop.md sect. 8: "a failed insert must not keep the gold"). Every early return inside the
		// block below leaves the guard uncommitted, so its destructor rolls back the gold rows already written -
		// and memory never saw them, so the two cannot disagree.
		const std::optional<std::vector<gold_debit_step>> debit = plan_gold_debit(session, gold_cost);
		if (!debit.has_value())
		{
			log::warning("spells: character {} cannot cover {} gold for '{}' - not granted", session.character_id,
			             gold_cost, spell.spell_name);
			return false;
		}
		{
			hb::shared::db::database::transaction guard(m_player);
			if (!write_gold_debit(*debit, unix_time::now_unix_seconds()))
			{
				log::error("spells: could not debit {} gold from character {} for '{}' - rolled back",
				           gold_cost, session.character_id, spell.spell_name);
				return false;
			}
			const std::int64_t row = m_player.insert(
				"character_spells", {{"account_id", session.account_id},
				                     {"character_id", session.character_id},
				                     {"internal_spell_name", spell.spell_name}});
			if (row < 0)
			{
				log::error("spells: could not persist '{}' for character {} - rolled back, no gold kept",
				           spell.spell_name, session.character_id);
				return false;
			}
			if (!guard.commit())
			{
				log::error("spells: could not commit '{}' (and {} gold) for character {}", spell.spell_name,
				           gold_cost, session.character_id);
				return false;
			}
		}
		apply_gold_debit(session, *debit);
		session.known_spells.push_back(spell.spell_name);
		if (gold_cost > 0)
		{
			send_inventory_snapshot(session); // the debit rides inventory_update, ahead of spell_learned
		}
		// ACQUISITION ONLY. This message never revokes (spells.md 4.17): castability is derived at cast time
		// from `learned AND int >= required_int`, so a stat that drops greys the book row and refuses the cast
		// without anything being unlearned.
		hb::shared::net::spell_learned learned;
		learned.spell_id = static_cast<std::uint16_t>(spell.id);
		learned.result = static_cast<std::uint8_t>(hb::shared::game::spell_learn_result::learned);
		session.conn.queue_message(learned.serialize());
		log::info("spells: character {} learned '{}'", session.character_id, spell.spell_name);
		return true;
	}

	void world_runtime::handle_spell_arm(client_session& session,
	                                     const hb::shared::net::spell_arm_request& request, double now)
	{
		namespace game = hb::shared::game;

		// STEP 1 OF TWO. The cast is split because the wind-up starts on the SELECT click, before an aim
		// exists (spells.md 4.32, amended; the 1999 flow at Client/Game.cpp:32491). This half runs the five
		// gates of spell_system.md 6.1 that need no aim - gates 6-9 need one and live in handle_spell_release.
		//
		// Two kinds of refusal live here and they are deliberately different: a gate a legitimate player can
		// hit answers with an action_notice, while an ANTI-CHEAT signal (a forged spell id, a cast of a spell
		// the character never learned) is dropped SILENTLY and logged - exactly as handle_attack does, so a
		// modified client learns nothing from the reply. Mana is NOT spent here; it is spent at resolution, so
		// every refusal below is free, and so is an arm the player later cancels or walks away from.
		//
		// EVERY early return below leaves the session with NOTHING ARMED, and no spell_cast_begin broadcast for
		// the spell being refused - so no observer gains a rune circle that has to be retracted, and no
		// concealment is broken (see the break block at the foot of this function: a refused arm gives nothing
		// away because no incantation was ever started).

		// A RE-ARM REPLACES THE ARM (spells.md 4.35d). This used to be a gate: a second arm while one was
		// already armed was dropped silently, which the client agent measured as the player clicking a spell
		// and NOTHING happening at all - no wind-up, no refusal, no notice - because the client had already
		// moved its own selection to the new spell while the server still held the old one.
		//
		// The cancel is UNCONDITIONAL and runs before every gate below, including the ones that will refuse
		// this arm. That ordering is the point: the client abandons its previous selection the instant the
		// player picks another row, so the only state the server may hold afterwards is the NEW cast or
		// nothing at all. Keeping the old arm alive behind a refused new one would leave the server rooting a
		// caster whose client has moved on, and the release that followed would name a spell the server does
		// not have armed - the exact silent dead-end this replaces.
		//
		// It also covers a cast that is already RELEASED and merely waiting out its wind-up: nothing has been
		// spent yet (mana goes at resolution), so there is nothing to refund and no reason to make that window
		// the one moment a player cannot change their mind.
		cancel_cast(session, std::nullopt);

		// 1. alive, entered, not flinching - and not gated by a status
		if (session.dead || now < session.flinch_until)
		{
			return;
		}
		if (gates_of(session.statuses).blocks_cast)
		{
			// THE ARM IS REFUSED AND NOTHING IS ARMED, so the client must drop the row it just lit. That used
			// to be said with cast_interrupted, which produced the right client behaviour off a false
			// statement - nothing was interrupted, because nothing had started. notice_code::status_forbids
			// says what is true, and the client reads its OWN arm state to decide what to do with it: `armed`
			// here (it armed optimistically and the server refused), so it disarms.
			log::debug("arm refused: player {} is silenced by a status - '{}' not armed", session.entity.id(),
			           request.spell_id);
			send_action_notice(session, hb::shared::net::notice_code::status_forbids);
			return;
		}

		// 2. the spell exists AND the character has learned it. Both halves are anti-cheat, so both are silent.
		const spell_definition* spell = m_spells.definition_of(static_cast<int>(request.spell_id));
		if (spell == nullptr)
		{
			log::debug("cast dropped: player {} named unknown spell {}", session.entity.id(), request.spell_id);
			return;
		}
		if (!knows_spell(session, spell->spell_name))
		{
			// The 1999 mastery gate, and it is SILENT + logged rather than a notice. 4.32 is internally
			// inconsistent here - it assigns spell_not_known = 10 in the notice list AND says "a cast of an
			// unlearned spell is dropped SILENTLY and logged, exactly as handle_attack does". The explicit rule
			// wins over the mere existence of a code: a legitimate client cannot reach this (the book knows what
			// the character knows, from the spell_learned burst at world entry), so anything arriving here is
			// modified or badly out of date, and telling it which spells exist is exactly the reconnaissance the
			// silent-drop rule exists to deny. The CODE stays defined for the acquisition path.
			log::debug("cast dropped: player {} does not know '{}'", session.entity.id(), spell->spell_name);
			return;
		}
		if (spell->behaviour == static_cast<int>(game::spell_behaviour::unimplemented))
		{
			// seeded but not built. Not a cheat - the book greys it, so a player only reaches this by racing a
			// content edit - and it is worth saying rather than swallowing.
			send_action_notice(session, hb::shared::net::notice_code::cast_failed);
			return;
		}

		// 3. cooldown
		const auto cooling = session.spell_cooldown_until.find(spell->id);
		if (cooling != session.spell_cooldown_until.end() && now < cooling->second)
		{
			send_action_notice(session, hb::shared::net::notice_code::spell_on_cooldown);
			return;
		}

		// 4. required_int / required_level / required_spirit. Defence in depth - the LEARN gate is the real one
		//    - but it is the only defence against a character who learned at 200 INT and then respecced down.
		//
		//    SPIRIT JOINED THE TERMS WITH world.db 0096 (spells.md 4.50 item 8): Resurrection is the first
		//    spell gated on a stat that is neither INT nor level, at the user's instruction and over
		//    Magic.cfg's INT 0. Every row shipped so far reads 0 here, and so does an unmigrated world.db, so
		//    adding the term moves nothing that exists today.
		//
		//    THE NOTICE USED TO SAY `int_too_low` FOR ALL THREE, deferred on the grounds that a spirit-specific
		//    value was a second wire change to agree with the client rather than something to take
		//    one-sidedly, and unreachable while nothing authored a spirit requirement. THAT DEFERRAL IS OVER
		//    (2026-09-09): world.db 0102 seeded Resurrection at INT 100 / SPI 200, so the predicted case went
		//    live and read as absurd rather than merely imprecise - a caster with INT 200 was told their
		//    intelligence was insufficient. The deferral's own condition was then met too: the split was taken
		//    WITH the client, both halves in one change set.
		//
		//    THREE CODES, NOT TWO. Two of the three terms lied, so fixing only SPI would have left `level`
		//    saying the same wrong thing for the first spell that gates on it. int_too_low keeps the value 18
		//    and merely narrows to INT; level_too_low and spirit_too_low are additive, which is why this needs
		//    no version negotiation on either side.
		//
		//    A CODE THE CLIENT CANNOT PHRASE USEFULLY IS WORSE THAN NO CODE - it lands as "something went
		//    wrong" - and that reasoning is why the split is into three NAMED STATS rather than into one
		//    generic "a requirement is unmet". Each of these three is a number the spell book already prints
		//    on the row, so the client has a real sentence to say for every one of them.
		//
		//    ORDER: INT -> level -> SPI, and only the FIRST unmet one is reported. A character can fail more
		//    than one at once and the wire carries a single code, so which one they hear is a choice:
		//      - INT FIRST because the spell book's lock reason already picks INT first where INT and SPI are
		//        both unmet, and the greyed row's tooltip and this notice answer the same question about the
		//        same character - two surfaces disagreeing is worse than either answer alone.
		//      - LEVEL BEFORE SPI because level is the one requirement a respec cannot reach. INT and SPI are
		//        the same kind of answer ("move points"); level is "come back later". Naming a stat while a
		//        level wall stands behind it sends the player to spend points that still will not let them
		//        cast.
		//    If the book ever greys on level too, it must use THIS order (it does not check level today - see
		//    the report; latent while every seeded spell reads required_level 0).
		const std::optional<hb::shared::net::notice_code> unmet =
		    stat_gate_notice(session.stats.intelligence, session.stats.level, session.stats.spirit,
		                     spell->required_int, spell->required_level, spell->required_spirit);
		if (unmet.has_value())
		{
			log::debug("cast refused: player {} fails a stat requirement for '{}' (notice {}) - "
			           "int {}/{} level {}/{} spi {}/{}",
			           session.entity.id(), spell->spell_name, static_cast<int>(*unmet),
			           session.stats.intelligence, spell->required_int, session.stats.level,
			           spell->required_level, session.stats.spirit, spell->required_spirit);
			send_action_notice(session, *unmet);
			return;
		}

		// 5. mana. CHECKED here, SPENT at resolution: an arm that is refused later, is cancelled, or fizzles
		//    the roll must not charge for a cast that never happened.
		if (session.current_mp < spell->mana_cost)
		{
			send_action_notice(session, hb::shared::net::notice_code::not_enough_mana);
			return;
		}

		// EVERY AIMLESS GATE PASSED. Arm the cast. The caster holds still for it - which is what lets every
		// observer's rune circle spawn at a fixed point - but that is now a CONSEQUENCE of the player choosing
		// not to move, never a lock: a move request cancels the cast and walks (spells.md 4.35b). The arm ends
		// when the player ends it, and only then.
		session.cast_armed = true;
		session.cast_released = false;
		session.cast_spell_id = spell->id;
		session.cast_target_id = 0; // no aim yet - it arrives on spell_release_request
		session.cast_tile_x = session.entity.tile_x();
		session.cast_tile_y = session.entity.tile_y();
		session.cast_resolve_seconds = now + static_cast<double>(spell->cast_ms) / milliseconds_per_second;
		session.cast_id = m_next_cast_id++;
		// There is no aim to face, so the caster takes the facing the client reported at arm time. Trusted
		// only as far as a FACING goes - set_direction wraps it into 0-7, so a forged value cannot land the
		// entity in an impossible state - and overwritten by the release when a real aim arrives.
		session.entity.set_direction(request.direction);
		// casting breaks off any open conversation, exactly as swinging does
		end_npc_interaction(session, true);

		// --- THE INCANTATION HAS STARTED, AND THAT IS WHAT BREAKS A CONCEALMENT (world.db 0104
		//     breaks_on_cast) ---
		//
		// AT THE WIND-UP, NOT AT THE SPEND (user, 2026-09-08). This used to sit in handle_spell_release,
		// between the last aim gate and the success roll, on the argument that the CAST is the giveaway and a
		// cast is not spent until the dice are thrown. That argument was answered by what the client actually
		// draws: decision 4.35 puts a rune circle at the caster's feet and the spell's name over their head
		// for EVERY observer the moment spell_cast_begin goes out, one line below this. A concealed caster
		// standing in a glowing circle is a lie the client is telling on the server's behalf, and it would be
		// read in play as a rendering bug rather than as a mechanic.
		//
		// SO AN ARMED-THEN-CANCELLED CAST NOW BREAKS IT, deliberately. You gave yourself away by beginning the
		// incantation; right-clicking it away does not put the light back. The same goes for a cast that is
		// armed and then walked away from, one refused at an AIM gate a wind-up later, and one that fizzles -
		// every one of those has already been seen being started.
		//
		// BELOW THE FIVE AIMLESS GATES AND NOT ABOVE THEM, which is the other half of the rule: an arm that is
		// refused - silenced by blocks_cast, an unknown or unlearned spell id, an unimplemented behaviour, a
		// cooldown, INT/level/spirit short, mana short - returns above this line with nothing armed and
		// nothing broadcast, so it starts no incantation and gives nothing away.
		//
		// BEFORE THE spell_cast_begin BROADCAST RATHER THAN AFTER IT, AND THAT ORDER IS LOAD-BEARING - the
		// same argument handle_attack makes about broadcast_attack. broadcast_to_observers_of reaches only
		// observers who KNOW this entity, and an enemy is never told a concealed entity exists at all, so a
		// break that ran after the broadcast would put a rune circle on the floor for nobody and then have the
		// caster appear out of nowhere with the wind-up already half gone. Breaking here re-streams the caster
		// first, so an enemy is told who they are and THEN watches them begin.
		//
		// AFTER THE ARM STATE IS SET, including set_direction, so the entity an enemy is freshly told about
		// already carries the facing it will hold for the whole wind-up rather than the one it had a moment
		// earlier - the same reason the attack path breaks after its dash step.
		//
		// THROUGH broadcast_status_effects, NOT build_status_effects. That function reconciles concealment
		// before it sends, so the caster is re-streamed to their enemies in the same beat the status leaves. A
		// player who broke invisibility and stayed unstreamed would be worse off than one who was never
		// invisible: unseen, with nothing on their own icon bar to say they still were.
		if (break_statuses_on_cast(session.statuses))
		{
			log::debug("statuses: player {} broke a status by winding up '{}'", session.entity.id(),
			           spell->spell_name);
			broadcast_status_effects(session.entity.id(), session.statuses, now);
		}

		hb::shared::net::spell_cast_begin begin;
		begin.caster_id = session.entity.id();
		begin.spell_id = static_cast<std::uint16_t>(spell->id);
		// The layout is frozen and unchanged, and at ARM time there is no aim - so the aim fields carry the
		// only honest answer available: no entity target, and the CASTER'S OWN TILE, which is where the rune
		// circle spawns anyway. The real aim reaches observers later, in spell_cast_resolved.
		begin.target_id = 0;
		begin.tile_x = static_cast<std::uint16_t>(std::max(0, static_cast<int>(session.entity.tile_x())));
		begin.tile_y = static_cast<std::uint16_t>(std::max(0, static_cast<int>(session.entity.tile_y())));
		begin.direction = session.entity.facing();
		// AUTHORITATIVE: every observer paces its rune circle and charge animation to THIS number, never to a
		// client constant. It rides the wire even while cast speed is static, because a future haste will vary
		// it per cast and the observer must never have to look the spell up to start an animation.
		begin.cast_ms = static_cast<std::uint16_t>(std::clamp(spell->cast_ms, 0, 0xffff));
		broadcast_to_observers_of(session.entity.id(), begin.serialize(), true);
		log::debug("cast armed: player {} wound up '{}' ({} ms) - holds until cast or cancelled",
		           session.entity.id(), spell->spell_name, spell->cast_ms);
	}

	namespace
	{

		// --- spell diagnostics: short names for the three enums the aim and resolution records print ---
		//
		// These exist ONLY so a log line reads 'line_caster_to_target' rather than '5'. They are local to this file
		// on purpose: a name table that leaves here becomes something the wire or the client might start depending
		// on, and these are debug spelling, not protocol.

		[[nodiscard]] std::string_view outcome_kind_name(int kind)
		{
			switch (static_cast<hb::shared::game::outcome_kind>(kind))
			{
			case hb::shared::game::outcome_kind::none: return "none";
			case hb::shared::game::outcome_kind::damage: return "damage";
			case hb::shared::game::outcome_kind::heal: return "heal";
			case hb::shared::game::outcome_kind::restore_pool: return "restore_pool";
			case hb::shared::game::outcome_kind::drain_pool: return "drain_pool";
			case hb::shared::game::outcome_kind::satiate_hunger: return "satiate_hunger";
			case hb::shared::game::outcome_kind::apply_status: return "apply_status";
			case hb::shared::game::outcome_kind::remove_status: return "remove_status";
			case hb::shared::game::outcome_kind::create_item: return "create_item";
			case hb::shared::game::outcome_kind::summon: return "summon";
			case hb::shared::game::outcome_kind::teleport: return "teleport";
			case hb::shared::game::outcome_kind::resurrect: return "resurrect";
			case hb::shared::game::outcome_kind::place_field: return "place_field";
			case hb::shared::game::outcome_kind::scan_vitals: return "scan_vitals";
			case hb::shared::game::outcome_kind::steal_ground_item: return "steal_ground_item";
			case hb::shared::game::outcome_kind::damage_durability: return "damage_durability";
			}
			return "unknown";
		}

		[[nodiscard]] std::string_view stat_pool_name(int pool)
		{
			switch (static_cast<hb::shared::game::stat_pool>(pool))
			{
			case hb::shared::game::stat_pool::none: return "none";
			case hb::shared::game::stat_pool::hp: return "hp";
			case hb::shared::game::stat_pool::mp: return "mp";
			case hb::shared::game::stat_pool::sp: return "sp";
			}
			return "unknown";
		}

		[[nodiscard]] std::string_view outcome_target_name(int target)
		{
			switch (static_cast<hb::shared::game::outcome_target>(target))
			{
			case hb::shared::game::outcome_target::caster: return "caster";
			case hb::shared::game::outcome_target::target_entity: return "target_entity";
			case hb::shared::game::outcome_target::target_tile: return "target_tile";
			case hb::shared::game::outcome_target::area_around_target: return "area_around_target";
			case hb::shared::game::outcome_target::area_around_caster: return "area_around_caster";
			case hb::shared::game::outcome_target::line_caster_to_target: return "line_caster_to_target";
			}
			return "unknown";
		}

		// The BEAT MODE as it appears in the resolution record, already carrying its leading space so the common
		// case costs the record nothing. per_tile is the historical behaviour and prints as blank; the three modes
		// that draw LESS than the footprint are named, because "it hurt me and I saw nothing" and "one spell drew
		// twenty five times" are both read off this line and neither is inferable from a short beat list
		// (spells.md 4.42).
		//
		// `direct_only` IS NAMED FOR THE SAME REASON THE OTHER TWO ARE, and it is the one whose beat count looks
		// most like a fault from outside: a 54-tile corridor that drew 6 beats reads as a cap or a de-duplication
		// gone wrong unless the line says the mode asked for exactly that. The count it should have drawn is
		// already on the same line - `splash_pct N (6 of 54 tiles direct)` - so the two together are the check.
		[[nodiscard]] std::string_view beat_mode_note(int mode)
		{
			switch (mode)
			{
			case beat_mode_none: return " UNDRAWN";
			case beat_mode_single_at_aim: return " ONE-BEAT-AT-AIM";
			case beat_mode_direct_only: return " DIRECT-ONLY";
			default: return "";
			}
		}

		// WHERE A VOLLEY'S STRIKES LANDED, as "(12,7)(14,9)(13,6)" for the resolution record (spells.md 4.48).
		// The tiles are the ONLY thing that explains a multi-strike cast's damage - the overlap that hit one
		// target twice is a fact about two coordinates and nothing else in the line carries it - so they are
		// listed rather than summarised into a count.
		//
		// Bounded like the victim notes and for the same reason: a resolution is ONE log line, and strike_count is
		// authored data that may be as large as max_strike_count. Past the cap the note says how many it did not
		// print, which is enough to tell a truncated list from a short volley.
		[[nodiscard]] std::string strike_list_note(const std::vector<strike_point>& strikes,
		                                           int strike_step_ms)
		{
			std::string note;
			std::size_t printed = 0;
			for (const strike_point& strike : strikes)
			{
				if (printed >= spell_debug_max_strike_notes)
				{
					note += std::format("(+{} more)", strikes.size() - printed);
					break;
				}
				// THE STAGGER IS PRINTED WITH THE TILE when the row authors one, because "why did those two land
				// together" is a question about the ROLL INDEX and nothing else in the line carries it - and a
				// volley whose strikes dropped off the map has holes in that sequence on purpose (4.48).
				note += strike_step_ms > 0
				            ? std::format("({},{})@{}ms", strike.tile.x, strike.tile.y,
				                          strike.roll_index * strike_step_ms)
				            : std::format("({},{})", strike.tile.x, strike.tile.y);
				++printed;
			}
			return note.empty() ? std::string("none") : note;
		}

		[[nodiscard]] std::string_view attack_permission_name(hb::shared::game::attack_permission permission)
		{
			switch (permission)
			{
			case hb::shared::game::attack_permission::allowed: return "allowed";
			case hb::shared::game::attack_permission::needs_force: return "needs_force";
			case hb::shared::game::attack_permission::forbidden: return "forbidden";
			}
			return "unknown";
		}

		// --- a tile as one hashable key ---
		//
		// x in the high half, y in the low. Written once and named because the resolver now packs a tile in two
		// places - the footprint sweep and the single beat a `single_at_aim` outcome drops on the aim - and two
		// hand-rolled copies of a shift-and-mask is exactly how a de-duplication set quietly stops de-duplicating.
		constexpr int tile_key_shift = 16;
		constexpr std::uint32_t tile_key_low_mask = 0xffffu;

		[[nodiscard]] constexpr std::uint32_t pack_tile_key(int tile_x, int tile_y)
		{
			return (static_cast<std::uint32_t>(tile_x) << tile_key_shift) |
			       (static_cast<std::uint32_t>(tile_y) & tile_key_low_mask);
		}

		// --- ONE STRIKE, PER TARGET, AS ONE HASHABLE KEY (spells.max_hits_per_target_per_strike) ---
		//
		// The victim's entity id in the low 32 bits, the roll index above it, the outcome index above that. All
		// three are needed and none is redundant: two outcomes roll their strikes INDEPENDENTLY, so "strike 3"
		// names a different projectile in each of them, and dropping the outcome would let one outcome's volley
		// spend another's budget.
		constexpr int strike_key_roll_shift = 32;
		constexpr int strike_key_outcome_shift = 48;
		constexpr std::uint64_t strike_key_field_mask = 0xffffu;

		[[nodiscard]] constexpr std::uint64_t pack_strike_key(std::size_t outcome_index, int roll_index,
		                                                      std::uint32_t victim_id)
		{
			return ((static_cast<std::uint64_t>(outcome_index) & strike_key_field_mask)
			        << strike_key_outcome_shift) |
			       ((static_cast<std::uint64_t>(roll_index) & strike_key_field_mask) << strike_key_roll_shift) |
			       static_cast<std::uint64_t>(victim_id);
		}

		// --- ONE FIELD, PER TARGET, AS ONE HASHABLE KEY (.claude/design/plans/ground_fields.md 6c) ---
		//
		// The victim's entity id in the low 32 bits, the FIELD id above it. Deliberately keyed by the field and
		// not by the CELL, because the thing being prevented is one field finding one entity twice in one sweep -
		// which is what happens to an entity mid-step, standing on two of a wall's cells at once. Keying by cell
		// would prevent nothing at all; keying by anything wider would stop two DIFFERENT fields from both
		// landing, and 6b says they both land.
		constexpr int field_hit_key_field_shift = 32;

		[[nodiscard]] constexpr std::uint64_t pack_field_hit_key(std::uint32_t field_id, std::uint32_t victim_id)
		{
			return (static_cast<std::uint64_t>(field_id) << field_hit_key_field_shift) |
			       static_cast<std::uint64_t>(victim_id);
		}

		// --- DO TWO FIELD CELLS WANT THE SAME SLOT? (ground_fields.md 6a) ---
		//
		// The "one per tile" key is (map, tile, field_group) - the map is compared by the caller, this is the
		// rest. Written as one named predicate rather than inline, because the SPELL ID IS THE OBVIOUS KEY AND IT
		// IS WRONG, and inline the mistake is a plausible-looking extra `&&` that nothing catches.
		//
		// The client matches its live effect instances BY EFFECT and the server does not know effects, so under a
		// spell_id key a Fire Wall cast over a Fire Field - which share the effect fire_column_2 - would draw ONE
		// flame on the shared tile and tick TWICE. A player seeing one fire and taking two fires' damage is
		// exactly the lie spells.md 4.33 exists to prevent. Fields that share an effect are authored to share a
		// group; different groups do not interact at all, which is 6b (a poison cloud and a fire wall on one tile
		// both tick, because a target standing in two hazards is standing in two hazards).
		[[nodiscard]] constexpr bool same_field_slot(int group_a, int x_a, int y_a, int group_b, int x_b, int y_b)
		{
			return group_a == group_b && x_a == x_b && y_a == y_b;
		}

		// THE PERPENDICULAR OF A FACING, as the tile step 90 degrees clockwise from it: (dx, dy) -> (-dy, dx) in
		// a grid where y grows DOWN. north (0,-1) -> east (1,0); north_east (1,-1) -> south_east (1,1).
		//
		// IT IS WHAT MAKES A WALL A WALL. The 1999 handler reached the same eight vectors through a hand-written
		// (rx, ry) table at Game.cpp:19557-19566, every row of which is the perpendicular axis - so a Fire Wall
		// lays ACROSS the cast rather than along it. Derived here instead of transcribed, because a table of
		// eight pairs is eight chances to typo one and the failure (a wall laid along the cast) is still five
		// tiles of fire that still burns people.
		[[nodiscard]] constexpr hb::shared::game::tile_delta perpendicular_of(hb::shared::game::direction facing)
		{
			const hb::shared::game::tile_delta forward = hb::shared::game::direction_delta(facing);
			return {-forward.dy, forward.dx};
		}

	} // namespace

	void world_runtime::handle_spell_release(client_session& session,
	                                         const hb::shared::net::spell_release_request& request, double now)
	{
		namespace game = hb::shared::game;

		// STEP 2 OF TWO: the aim finally arrived, so run the four gates of spell_system.md 6.1 that need one.
		// Every gate below can only refuse THIS CLICK, never the cast itself - the wind-up is real and still
		// running - so an aim refusal deliberately leaves the cast ARMED and the player free to click again, for
		// as long as they like (there is no aim window any more - spells.md 4.35a). Making a mis-click cost
		// another full wind-up would be a worse game and is not what the original did. The one exception is the
		// fizzle roll, which SPENDS the cast.

		// Nothing armed, or armed with a different spell. Neither is reachable from a correct client - the
		// book sends exactly what it armed - so both are anti-cheat signals and both are dropped SILENTLY and
		// logged, exactly as an unlearned cast is.
		if (!session.cast_armed || session.dead)
		{
			log::debug("release dropped: player {} has nothing armed", session.entity.id());
			return;
		}
		if (session.cast_released)
		{
			log::debug("release dropped: player {} already released cast {}", session.entity.id(),
			           session.cast_id);
			return;
		}
		if (static_cast<int>(request.spell_id) != session.cast_spell_id)
		{
			log::debug("release dropped: player {} released spell {} but armed {}", session.entity.id(),
			           request.spell_id, session.cast_spell_id);
			return;
		}
		const spell_definition* spell = m_spells.definition_of(session.cast_spell_id);
		if (spell == nullptr)
		{
			// the catalog changed under a live wind-up (a cache force-push after a content edit)
			cancel_cast(session, hb::shared::net::notice_code::cast_interrupted);
			return;
		}

		// 5b. INHIBITION CASTING, AND THE REASON THIS GATE EXISTS AT ALL (spells.md 4.50 item 19). blocks_cast
		//     has been checked at the ARM gate since the status wave shipped, and that alone does NOT deliver
		//     "disables the targetted player or entity from using any spells for 15s" - because an arm has no
		//     expiry (4.35a). A player who armed before the silence landed could simply hold the wind-up and
		//     release it whenever they liked, and the whole spell would do nothing to anyone who pre-armed.
		//     So the silence has to be asked again HERE, where a cast is actually spent.
		//
		//     NUMBERED WITH THE ARM'S GATES AND NOT WITH THE AIM'S, and it sits ABOVE all four of them, because
		//     it is a STATE question rather than an aim question - it re-asks the arm gate's own gate 1. A
		//     silenced player must be told they cannot cast before they are told their aim was out of range;
		//     answering out_of_range to someone who could not have cast at any range is the wrong answer given
		//     first, and the aim gates below deliberately order themselves by the same principle.
		//
		//     IT REFUSES THE CLICK AND HOLDS THE ARM, like the aim gates below it. Mana is spent at
		//     resolution, so nothing has been paid; the arm survives the 15 seconds and the next click casts
		//     it for free. That is deliberately NOT a cancel: 4.35a2 is the user's own exhaustive list of what
		//     ends an armed cast - cast, cancel, move, hit, die, log out - and "a status arrived" is not on it.
		//     A 15-second lockout that ATE the arm would be exactly the timer that list forbids, and the
		//     player still has three exits under their own hand (move, right-click, re-arm).
		//
		//     IT NOW ANSWERS, and the code it answers with is the point of that code existing. This gate was
		//     SILENT until notice_code::status_forbids was added, because every value in the frozen set said
		//     something untrue: cast_interrupted is the closest and the client DISARMS on it, which would
		//     leave this server holding an arm the client had dropped - the precise desync 4.35 exists to
		//     close. status_forbids carries no such instruction. The client decides from its OWN arm state,
		//     which is `released` here, so it walks back to `armed` and the two sides agree again - the same
		//     shape as every other aim refusal.
		//
		//     AND THE ICON BAR IS NOT A SUBSTITUTE, which is what the old note assumed. The client agent
		//     reports (2026-09-08) that `inhibited` has NO icon symbol and no aura in the catalogue, so a
		//     silenced player today has no visual indication of the silence at ALL - this notice is the only
		//     feedback that exists, not a redundant second one.
		//
		//     A CAST ALREADY RELEASED AND WINDING UP STILL LANDS. That window is at most one cast_ms and
		//     closing it would need the cancel this gate deliberately does not do - a spell already thrown
		//     lands, exactly as a Blizzard in the air lands after its caster is silenced.
		//
		//     WALKED ONCE, HELD, AND READ AGAIN AT THE SUCCESS ROLL. `gates` also carries the Confusion shift
		//     (world.db 0101), and the roll is a hundred lines below.
		//
		//     NOTHING BETWEEN THIS WALK AND THE ROLL CHANGES THE STATUS SET ANY MORE, and that is a change
		//     from how this read when 0104 landed. breaks_on_cast used to drop statuses just above the roll,
		//     which made the snapshot load-bearing: it was what kept a Confusion carrying that column applied
		//     to the very cast that broke it. The break moved to the WIND-UP (user, 2026-09-08), a whole
		//     cast_ms earlier than this line, so such a status is already gone before this walk runs and the
		//     cast that gave the caster away is rolled WITHOUT its penalty. Nothing seeds that pair - 0104
		//     puts breaks_on_cast on status 13 alone, and Confusion (world.db 0101) carries no break column -
		//     so this is a stated consequence rather than a live behaviour, and it is stated because the
		//     answer flipped and a reader of the old note would conclude the opposite.
		//
		//     The snapshot is still worth holding: it is one walk instead of two, and it keeps the silence
		//     gate and the roll judging the same set even if a future path drops a status between them.
		const status_gates gates = gates_of(session.statuses);
		if (gates.blocks_cast)
		{
			log::debug("release refused: player {} is silenced by a status - '{}' held armed, nothing spent",
			           session.entity.id(), spell->spell_name);
			send_action_notice(session, hb::shared::net::notice_code::status_forbids);
			return;
		}

		// THE PLAYER'S SAFE ATTACK MODE, READ ONCE HERE AND THEN CARRIED (spells.md 4.58). It is sampled at
		// the RELEASE for the same reason melee samples it at the swing (4.36): the release click is the cast's
		// swing, the moment the player commits to a target, and freezing the decision at the arm would freeze
		// one the player had not made yet.
		//
		// Read once into a local rather than at each use because it is then SNAPSHOT onto the cast below and
		// must be the same value everywhere - the aim gate, the ward gate and every beat that lands up to a
		// second later all judge one cast under one set of rules.
		const bool safe_attack = request.safe_attack != 0;

		// 6. the aim: an IN-BOUNDS tile of the caster's own map, within cast_range_tiles.
		//
		//    NOT walkable. That check was here and was WRONG (user decision, 2026-09-06): where a BODY may
		//    stand and where a SPELL may land are unrelated rules, and conflating them makes every terrain
		//    edge unplayable for a caster. Aiming PAST a target so a line spell's corridor passes through it
		//    is the standard use of a line spell, and the tile behind a target standing at the water's edge
		//    is water. Aim at water, at a wall, off a cliff, freely; the spell resolves there. Movement stays
		//    gated exactly as it was - handle_move is untouched.
		int aim_x = static_cast<int>(request.tile_x);
		int aim_y = static_cast<int>(request.tile_y);
		// AN ENTITY IS A WAY OF CHOOSING A TILE, never a target in its own right (spells.md 4.56). The client
		// picks pixel-perfectly against the sprite's hitmask - a standing humanoid's art covers tiles one to two
		// rows north of the tile it stands on, so 63% of a male's pickable rows resolve to a tile the target is
		// not on (client measurement, 2026-09-07) - and sends BOTH the id it hit and that entity's own tile.
		// The server resolves the id against its OWN entity list and uses ITS tile; the tile fields are the
		// fallback for a pick that named nobody, and are never trusted for a named entity.
		//
		// WHETHER AN UNRESOLVABLE ID IS A REFUSAL DEPENDS ON target_kind, and that split is the whole of the
		// contract on this side:
		//
		//   entity  - the spell IS about that entity, so an id naming nothing is a refusal (no_valid_target),
		//             exactly as it always was.
		//   ground  - the pick only CHOSE the tile, and the client already sent the entity's tile. An id that
		//             resolves to nothing (it died, logged out, or was never ours) falls back to that tile and
		//             the cast proceeds. Refusing here would turn a legal ground cast into a dropped click on
		//             the strength of an id the spell does not even need.
		const bool entity_aimed = spell->target_kind == static_cast<int>(game::spell_target::entity);
		client_session* target_player = nullptr;
		npc* target_npc = nullptr;
		// The id that ACTUALLY RESOLVED, which is what the one-tile tolerance re-reads at resolution. 0 once the
		// aim fell back to the tile, so a fallback can never be followed by a search for an entity that is not
		// there.
		std::uint32_t aimed_entity_id = 0;
		if (request.target_id != 0)
		{
			const bool aimed_at_self = request.target_id == session.entity.id();
			target_npc = find_npc(request.target_id);
			if (target_npc == nullptr && !aimed_at_self)
			{
				target_player = find_session(request.target_id);
			}
			if (target_npc != nullptr)
			{
				aim_x = target_npc->entity.tile_x();
				aim_y = target_npc->entity.tile_y();
				aimed_entity_id = request.target_id;
			}
			else if (target_player != nullptr)
			{
				aim_x = target_player->entity.tile_x();
				aim_y = target_player->entity.tile_y();
				aimed_entity_id = request.target_id;
			}
			else if (aimed_at_self)
			{
				// THE CASTER'S OWN ID, RESOLVED HERE rather than left as whatever tile the client sent. The pick
				// runs over our own sprite too since 4.56, so a self-aimed ward now arrives NAMED - and this was
				// the one named entity whose tile the server took on trust, because the branch above deliberately
				// never looks the caster up. That gap is what let the exclusive-ward gate below judge a tile the
				// caster was not standing on.
				//
				// It stays OUT of target_player on purpose: the permission gate must not be able to ask what our
				// relationship with ourselves is. The caster's exemption is can_target_self, applied per victim at
				// the beat, and it is not a permission question.
				aim_x = session.entity.tile_x();
				aim_y = session.entity.tile_y();
				aimed_entity_id = request.target_id;
			}
			else if (entity_aimed)
			{
				// Every refusal on this path answers the player with a notice and said NOTHING to the log, so a
				// cast that never reached resolution left only an unanswered 'cast armed' behind. Each one now
				// names itself; the arm is deliberately still held, exactly as before.
				log::debug("release refused: player {} aimed at unknown entity {}", session.entity.id(),
				           request.target_id);
				send_action_notice(session, hb::shared::net::notice_code::no_valid_target);
				return;
			}
			else
			{
				log::debug("release: player {} named unknown entity {} aiming '{}' - ground-aimed, so the cast "
				           "falls back to the sent tile ({}, {})",
				           session.entity.id(), request.target_id, spell->spell_name, aim_x, aim_y);
			}
		}
		if (spell->target_kind == static_cast<int>(game::spell_target::self))
		{
			aim_x = session.entity.tile_x();
			aim_y = session.entity.tile_y();
		}
		const game::map_data* map = m_maps.map_of(session.map_name);
		if (map == nullptr)
		{
			log::debug("release refused: player {} is on unknown map '{}'", session.entity.id(),
			           session.map_name);
			return; // a server-side state fault; nothing the player did
		}
		// IN BOUNDS ONLY. Range is checked FIRST so an out-of-range aim always answers out_of_range: when
		// passability was checked ahead of range, an out-of-range unwalkable tile answered no_valid_target and
		// the player was told the wrong thing.
		const int aim_reach =
			game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(), aim_x, aim_y);
		if (aim_reach > spell->cast_range_tiles)
		{
			log::debug("release refused: player {} aimed '{}' at ({}, {}) - {} tiles away, range {}",
			           session.entity.id(), spell->spell_name, aim_x, aim_y, aim_reach,
			           spell->cast_range_tiles);
			send_action_notice(session, hb::shared::net::notice_code::out_of_range);
			return;
		}
		if (!map->in_bounds(aim_x, aim_y))
		{
			log::debug("release refused: player {} aimed '{}' off the map at ({}, {})", session.entity.id(),
			           spell->spell_name, aim_x, aim_y);
			send_action_notice(session, hb::shared::net::notice_code::no_valid_target);
			return;
		}

		// 7. ZONE. An offensive spell is refused where the whole map forbids damage (world.db maps.
		//    damage_allowed) or the caster's / aim tile carries the per-tile no-damage flag. The rule lives at
		//    the ACTION gate, where the actor is known - never inside apply_health_delta, which sees damage
		//    ARRIVING and cannot tell whose action caused it (spells.md 4.31).
		//
		//    MEASURED while building this, not inherited: all 79 rows in world.db maps carry damage_allowed = 1,
		//    and a byte scan of the attributes plane of all 79 compiled maps in bin/server/maps - 3,122,376
		//    tiles - found ZERO carrying the nodamage (0x08) bit. So this gate is UNREACHABLE CONTENT today. It
		//    is written because the rule is settled, not because a test can prove it fires.
		//
		//    Creatures are NEVER zone-gated in either direction, deliberately: a keeper must be able to fight a
		//    hostile creature that wanders into town. That is why this gate lives here (a PLAYER's action) and
		//    nowhere near creature_attack / creature_attack_creature.
		//
		//    THE EXEMPTION COLUMN IS NOW READ (world.db 0081; spells.md 4.57). `spells.castable_in_no_damage_
		//    zone` was migrated, seeded 1 on eleven rows, and read by NOTHING - the whole source tree held one
		//    mention of it, a comment two lines below this one saying it was the intended exemption. So
		//    Cancellation, the spell the column was added for, was refused in a safe zone exactly as if the
		//    migration had never run. That is the bug 0018 pattern and hard rule 9's territory, and the fix is
		//    to READ it rather than to delete it: it is the user's settled ruling (an authored flag over a
		//    derived one), the seed already exists, and dropping a column costs an append-only migration to
		//    undo a decision nobody has reversed.
		//
		//    THE CONSEQUENCE IS THE USER'S AND IS RECORDED IN 4.57: every offensive-but-harmless spell becomes
		//    castable in a safe area. Today that is Cancellation; from 4.50 it is Hold Person, Paralyze,
		//    Inhibition Casting, Confusion and Mass Confusion - so a player can be held or silenced in town
		//    without a blow being struck. The zone exists to stop damage, not to stop offence.
		{
			const bool zone_forbids =
				!m_maps.damage_allowed(session.map_name) ||
				map->is_nodamage(session.entity.tile_x(), session.entity.tile_y()) ||
				map->is_nodamage(aim_x, aim_y);
			if (zone_refuses_spell(spell->category, zone_forbids, spell->castable_in_no_damage_zone))
			{
				log::debug("release refused: player {} - no-damage zone (map '{}' allows {}, caster tile {}, "
				           "aim tile {}, castable_in_no_damage_zone {})",
				           session.entity.id(), session.map_name,
				           m_maps.damage_allowed(session.map_name) ? 1 : 0,
				           map->is_nodamage(session.entity.tile_x(), session.entity.tile_y()) ? "nodamage"
				                                                                             : "ok",
				           map->is_nodamage(aim_x, aim_y) ? "nodamage" : "ok",
				           spell->castable_in_no_damage_zone ? 1 : 0);
				send_action_notice(session, hb::shared::net::notice_code::magic_forbidden);
				return;
			}
		}

		// 7b. A FIELD SPELL IS NOT CASTABLE WITH SAFE ATTACK MODE ON (user rule, 2026-09-07).
		//
		//     THE OTHER HALF OF THAT RULE - "nor in a safe zone" - IS GATE 7 ABOVE AND NEEDS NOTHING NEW.
		//     Every field spell is `category` offensive, and gate 7 already refuses every offensive spell
		//     where the map or either tile forbids damage. `spells.castable_in_no_damage_zone` (world.db
		//     0081) is the intended EXEMPTION column, seeded 0 on all six, so it would not open the gate even
		//     once the server reads it. Writing a second zone gate here would be a duplicate that can drift.
		//
		//     KEYED ON THE OUTCOME KIND, NEVER ON A LIST OF SPELLS. A spell is refused because it PLACES A
		//     FIELD, so the seventh field spell inherits the rule instead of having to remember it - the same
		//     reasoning that put the caster-damage rule on the field TICK rather than on each spell.
		//
		//     WHY THE TWO RULES ARE ONE RULE. A placed field burns everyone standing in it, its caster
		//     included, and nothing about a player's attack mode reaches it once it is on the ground
		//     (apply_field_cell_tick). Safe attack is a promise that what you are doing right now will not
		//     hurt the wrong person; a field cannot keep that promise, so the honest answer is to refuse the
		//     cast rather than to place a hazard that quietly ignores the mode.
		//
		//     REFUSED AT THE AIM GATE, so nothing is spent: mana is paid at resolution, a whole wind-up
		//     later, and every return above this line is free. The player toggles safe attack off and clicks
		//     again without paying a second wind-up.
		if (safe_attack && spell_places_a_field(*spell))
		{
			log::debug("release refused: player {} cannot cast '{}' - it places a ground field and safe attack "
			           "mode is on",
			           session.entity.id(), spell->spell_name);
			send_action_notice(session, hb::shared::net::notice_code::safe_mode_forbids);
			return;
		}

		// 8. PERMISSION, against an ENTITY-AIMED spell's named target only - a ground-aimed spell has nobody to
		//    ask about at request time, and its permission is applied per victim as the resolution finds them.
		//    The gate is the same compute_relationship / attack_permission_of pair melee already uses, plus the
		//    Ctrl rule, so a cursor and a cast can never disagree about who may be struck.
		//
		//    `entity_aimed` IS LOAD-BEARING AND IS NOT A TIDY-UP. Before 4.56 a ground-aimed spell arrived with
		//    target_id 0 always, so "a named target" and "an entity-aimed spell" were the same condition and the
		//    distinction cost nothing. Now the pick rides on EVERY spell, and without this term Blizzard aimed at
		//    an ally's tile - a legal, ordinary cast - would refuse the WHOLE cast on can_target_friendly 0, where
		//    it has always landed and skipped that one victim at the per-victim gate in apply_spell_beat. A ground
		//    spell's aim names a TILE; who is standing on it is the resolution's question, not the aim's.
		if (entity_aimed && spell->category == static_cast<int>(game::spell_category::offensive) &&
		    (target_player != nullptr || target_npc != nullptr))
		{
			const game::attack_permission permission = game::attack_permission_of(
				game::identity_of_player(session.entity),
				target_player != nullptr ? game::identity_of_player(target_player->entity)
				                         : game::identity_of_creature(target_npc->entity),
				m_combat.pvp);
			// TWO SKIPS, ORed, AND THEY ANSWER TWO DIFFERENT QUESTIONS (spells.md 4.58). A protectable target
			// is refused when EITHER says so:
			//
			//   safe_attack       - THE PLAYER's persistent safe attack mode, sampled at this release exactly
			//                       as melee samples it at the swing. This is the ally protection now, and it
			//                       is the only one that moves.
			//   can_target_friendly - THE SPELL's own reach: a row that cannot touch a friendly stays refused
			//                       whatever the player's mode says. The column keeps doing its job; migration
			//                       0082 seeds it 1 on all 34, so nothing today refuses on it - it is kept
			//                       live for the row that seeds 0 again.
			//
			// WHY THIS GATE STILL EXISTS WITH THE DATA UNIFORM. Without the safe_attack term, aiming an
			// offensive spell straight AT an ally with safe mode on would pass here and then be skipped
			// silently by the per-victim sweep - the player pays a wind-up and watches nothing happen. Melee
			// refuses that swing outright, so this refuses the cast outright, and both leave the arm held.
			if (permission == game::attack_permission::forbidden ||
			    (permission == game::attack_permission::needs_force &&
			     (safe_attack || !spell->can_target_friendly)))
			{
				log::debug("release refused: player {} may not aim '{}' at {} {} - permission={} "
				           "(safe_attack {}, can_target_friendly {})",
				           session.entity.id(), spell->spell_name, target_player != nullptr ? "player" : "npc",
				           request.target_id, attack_permission_name(permission), safe_attack ? 1 : 0,
				           spell->can_target_friendly ? 1 : 0);
				send_action_notice(session, hb::shared::net::notice_code::no_valid_target);
				return;
			}
		}

		// 8b. BAG ROOM, and it is here because of WHERE THE COST IS PAID. Mana is spent at resolution, up to a
		//     wind-up plus a beat later, and by then refusing a create_item would charge a player for a cast
		//     that produced nothing - the worst of the three full-bag answers. So the one case that can be
		//     judged honestly before the cost is judged here: an outcome that grants an item TO THE CASTER,
		//     against the caster's own bag, right now.
		//
		//     Deliberately narrow. It does NOT try to judge an ally-targeted grant (the recipient may not even
		//     be chosen yet, and their bag is theirs), and it cannot cover a bag that fills during the wind-up;
		//     apply_spell_beat re-checks and refuses those, which is the only honest thing left by then.
		//
		//     Like every other aim refusal on this path it leaves the cast ARMED: the player makes room and
		//     clicks again without paying a second wind-up. Quantities SUM, because every caster-targeted grant
		//     in one set lands together - except for a roll_group, where exactly one member is picked, so the
		//     group contributes its LARGEST member rather than all of them (a pessimistic gate would refuse a
		//     cast that would in fact have fitted).
		{
			int self_grant_quantity = 0;
			std::map<int, int> group_largest; // roll_group -> the largest single grant it can produce
			for (const spell_outcome_def& outcome : spell->outcomes)
			{
				if (outcome.kind != static_cast<int>(game::outcome_kind::create_item) ||
				    outcome.target != static_cast<int>(game::outcome_target::caster))
				{
					continue;
				}
				const item_definition* def = m_items.definition_of(outcome.item_id);
				if (def == nullptr || def->item_type == static_cast<int>(game::item_type::currency))
				{
					continue; // an unknown definition grants nothing; currency never counts against the bag
				}
				if (outcome.roll_group != 0)
				{
					int& largest = group_largest[outcome.roll_group];
					largest = std::max(largest, outcome.quantity);
				}
				else
				{
					self_grant_quantity += outcome.quantity;
				}
			}
			for (const auto& [group, largest] : group_largest)
			{
				static_cast<void>(group);
				self_grant_quantity += largest;
			}
			if (self_grant_quantity > 0 &&
			    bag_item_load(session) + self_grant_quantity > m_ground.inventory_item_max)
			{
				log::debug("release refused: player {} cannot cast '{}' - bag holds {}/{} and the cast would "
				           "grant {} more",
				           session.entity.id(), spell->spell_name, bag_item_load(session),
				           m_ground.inventory_item_max, self_grant_quantity);
				send_action_notice(session, hb::shared::net::notice_code::inventory_full);
				return;
			}
		}

		// 8c. ONE WARD AT A TIME (spells.md 4.46). A spell whose status belongs to an exclusive group is
		//     REFUSED while the target already carries a live member of that group - it is not allowed to
		//     replace it, because replacing is how a player re-casting the cheap Defense Shield over Greater
		//     silently drops from +30 defence to +15 with an aura still saying they are warded.
		//
		//     REFUSED HERE, AND THAT PLACEMENT IS THE POINT. 1999 refused the second cast too, but reached its
		//     no-effect branch AFTER deducting the mana (Game.cpp:19327), so the player paid, watched the
		//     animation, and got nothing with no message. Mana is spent in resolve_spell_cast, a whole wind-up
		//     later, so every return above this line and this one are free.
		//
		//     ABOVE THE ROLL, for the same reason every other aim gate is: the roll SPENDS the cast (the dice
		//     were thrown), while this refuses only the CLICK and leaves the arm held, so the player can aim at
		//     an ally who is not warded without paying a second wind-up.
		//
		//     The rule only means anything because there is NO EARLY REMOVAL - a ward runs its full duration
		//     and nothing the player does drops it. Without that, refusal would be a formality: drop the ward,
		//     cast the other. The intended escape is a Cancellation spell, and outcome_kind::remove_status
		//     already resolves, so it is a seeded row when it comes rather than code.
		{
			std::string blocked_by;
			if (exclusive_ward_blocked(session, *spell, aim_x, aim_y, safe_attack, now, blocked_by))
			{
				log::debug("release refused: player {} cannot cast '{}' - {}", session.entity.id(),
				           spell->spell_name, blocked_by);
				send_action_notice(session, hb::shared::net::notice_code::already_protected);
				return;
			}
		}

		// 8d. NOWHERE TO PUT IT (user, 2026-09-08). A summoning cast is refused while the caster has no free
		//     tile within the placement radius - boxed into a doorway, or standing in a crowd. REFUSED HERE
		//     for the reason 8c is: mana is spent at resolution, so this costs the player nothing and holds
		//     the arm, and they recover by taking one step rather than by paying another wind-up.
		//
		//     THE ALTERNATIVE WAS TO SPEND THE MANA AND CONJURE NOTHING, and that is the shape this project
		//     keeps finding as a bug rather than as a rule - it is 1999's own mistake at Game.cpp:19327, where
		//     the no-effect branch sits below the deduction. A refusal that arrives before anything is paid
		//     can say why; one that arrives after reads as the spell being broken.
		//
		//     IT IS NOT THE ENFORCEMENT. summon_creature searches again at resolution and refuses with a note
		//     if the ground closed up during the wind-up, exactly as apply_status re-checks the ward rule that
		//     8c gates. The gate is the player-facing half; the resolver is what makes it true on every route.
		//
		//     no_valid_target IS THE NEAREST HONEST EXISTING CODE - "the aim tile is out of bounds /
		//     impassable, or the target is not castable on". It is a compromise: what the player needs told is
		//     "there is no room around you", and a dedicated code would say that. Adding one is a WIRE change
		//     (the client localizes this enum out of lang.json), so it is proposed rather than taken.
		if (summon_placement_blocked(session, *spell))
		{
			log::debug("release refused: player {} cannot cast '{}' - no free tile within {} of ({}, {})",
			           session.entity.id(), spell->spell_name, m_combat.spells.summon_placement_radius_tiles,
			           session.entity.tile_x(), session.entity.tile_y());
			send_action_notice(session, hb::shared::net::notice_code::no_valid_target);
			return;
		}

		// --- THERE IS NO CONCEALMENT BREAK ON THIS PATH, AND ITS ABSENCE IS DELIBERATE ---
		//
		// breaks_on_cast (world.db 0104) used to fire HERE, between gate 8c and the roll below, on the reading
		// that the cast is the giveaway and a cast is not given away until it is spent. The user moved it to
		// the WIND-UP on 2026-09-08, and it now lives at the foot of handle_spell_arm - see that block for the
		// whole argument. The short version: arming already draws a rune circle and the spell's name for every
		// observer, so the concealment is gone a wind-up before this line is ever reached.
		//
		// NOTHING GOES HERE TO COVER THE GAP. By the time a release arrives, a carrier of breaks_on_cast has
		// already lost the status at the arm, so a second break on this path could only ever be a no-op that
		// looked like a rule. The release path's own contract is unchanged: every gate above refuses the CLICK
		// and holds the arm, and only the roll below spends the cast.

		// 9. the CAST-SUCCESS ROLL. A fizzle costs no mana - the 1999 behaviour, and the kinder one. The roll
		//    depends on a magic-skill mastery we do not have yet, so mastery defaults to 100 and INT
		//    contributes (INT - 50)/2 on top: the MECHANIC is built and the numbers are honest, rather than
		//    the mechanic being deleted and having to be rediscovered when skills land.
		//
		//    This is the ONE aim gate that SPENDS the cast rather than refusing the click: the dice were
		//    thrown, so the player disarms and re-arms rather than re-rolling. Everything above may be clicked
		//    again, as many times as the player likes, until they cast it or cancel it.
		//
		//    NO STATUS SHIFTS THIS ROLL ANY MORE, and the absence is deliberate. world.db 0101 added
		//    `status_effects.cast_success_modifier_pct` for Confusion (#62 / #71), read out of status_gates
		//    and added inside the clamp below. That was our invention: the 1999 original's own notify string
		//    says Confusion is "impossible to determine player allegience" (Client/Game.cpp:39302) - a
		//    faction lie and nothing else - so world.db 0106 moves the spell onto `disguises_factions` and
		//    the shift lost its only author. The COLUMN survives in world.db as a recorded future capability
		//    (the user, 2026-09-08: "It's a good thing to have for the future, so we can leave it but remove
		//    it from all consumers"); every consumer of it, this term included, was removed with 0106.
		//
		//    PUTTING IT BACK IS FOUR EDITS, not one: a field on status_effect_definition, a read in
		//    spell_service, an addend in fold_action_gates that SUMS rather than ORs (see that function -
		//    the composition rule is the part that is easy to get wrong), and a term here INSIDE this clamp,
		//    because spell_success_min_pct is a floor on the FINISHED chance and is what stops any pile of
		//    penalties making a cast certain to fail.
		const int success_chance = std::clamp(spell_mastery_default +
		                                          (session.stats.intelligence - spell_int_roll_floor) /
		                                              spell_int_roll_divisor,
		                                      spell_success_min_pct, spell_success_max_pct);
		if (m_roll.range(1, spell_success_max_pct) > success_chance)
		{
			log::debug("cast fizzled: player {} lost '{}' on the success roll (chance {}%)",
			           session.entity.id(), spell->spell_name, success_chance);
			cancel_cast(session, hb::shared::net::notice_code::cast_failed);
			return;
		}

		// EVERY gate passed. Record the aim against the armed cast and hand it to resolve_pending_casts.
		//
		// The resolution fires at cast_resolve_seconds, which was fixed at ARM time - so a release that
		// arrives mid-wind-up waits out the remainder rather than short-circuiting it. That is what keeps
		// cast_ms as authoritative as spell_cast_begin promised: a spell fires when it is WOUND UP, never as
		// fast as the player can click. A release after the wind-up already elapsed resolves on the next poll.
		session.cast_released = true;
		// THE RESOLVED ID, NOT THE REQUESTED ONE. An id that named nothing has already fallen back to the tile
		// above, and carrying it forward would send the tolerance search hunting an entity this server does not
		// have - which cannot move the aim, but would put a phantom in the resolution record.
		session.cast_target_id = aimed_entity_id;
		session.cast_tile_x = aim_x;
		session.cast_tile_y = aim_y;
		// THE SAFE MODE THIS CAST WAS RELEASED UNDER, held until resolve_spell_cast copies it onto the pending
		// cast. Kept here rather than re-read at resolution because the request is gone by then, and re-reading
		// a live toggle a wind-up later would let a player arm safely, release safely, and have the beats judged
		// by whatever the toggle says when they land.
		session.cast_safe_attack = safe_attack;
		// face the aim so the charge animation points the right way (the client predicted this; we are the
		// authority). A self-cast keeps the facing it already had.
		if (aim_x != session.entity.tile_x() || aim_y != session.entity.tile_y())
		{
			session.entity.set_direction(static_cast<std::uint8_t>(game::direction_from_delta(
				aim_x - session.entity.tile_x(), aim_y - session.entity.tile_y())));
		}
		log::debug("cast released: player {} aimed '{}' at ({}, {}) via {}, resolving in {} ms",
		           session.entity.id(), spell->spell_name, aim_x, aim_y,
		           aimed_entity_id != 0 ? std::format("entity {}", aimed_entity_id)
		                                : std::format("the sent tile ({}, {})", static_cast<int>(request.tile_x),
		                                              static_cast<int>(request.tile_y)),
		           static_cast<int>(std::max(0.0, session.cast_resolve_seconds - now) * milliseconds_per_second));
	}

	void world_runtime::cancel_cast(client_session& session,
	                                std::optional<hb::shared::net::notice_code> reason)
	{
		if (!session.cast_armed)
		{
			return;
		}
		session.cast_armed = false;
		session.cast_released = false;
		session.cast_spell_id = 0;
		session.cast_target_id = 0;
		session.cast_id = 0;
		if (!session.entered)
		{
			return;
		}
		// THE RETRACTION, and it is not optional on any route (spells.md 4.35e). spell_cast_begin started a
		// rune circle on every observer that could see the caster, and with the aim window gone a cancelled
		// cast has no natural end - the circle would simply burn forever. This message ends it, and it goes to
		// exactly the audience that got the begin, the caster's own client INCLUDED: the caster is the one
		// person guaranteed to be looking at it.
		hb::shared::net::spell_cast_cancelled cancelled;
		cancelled.caster_id = session.entity.id();
		broadcast_to_observers_of(session.entity.id(), cancelled.serialize(), true);
		// The notice is what SEPARATES the routes, which is why it is an optional rather than a fixed code.
		// A cancel the PLAYER caused - a move, a right-click, re-arming onto another spell - says nothing:
		// they just did it, their own client knows which one it was, and printing "your cast was broken off"
		// on every deliberate right-click is noise. A cancel the WORLD caused - death, a warp - still explains
		// itself, because from the player's side the cast vanished for no visible reason.
		if (reason.has_value())
		{
			send_action_notice(session, *reason);
		}
	}

	void world_runtime::resolve_pending_casts(double now)
	{
		for (client_session& session : m_clients)
		{
			if (!session.entered || !session.cast_armed)
			{
				continue;
			}
			// AN ARM THAT HAS NOT BEEN RELEASED IS NOT WAITING ON A CLOCK (spells.md 4.35a). There used to be
			// an expiry here, disarming a caster who had not clicked a target within spell_arm_aim_window_ms;
			// it is deleted. An armed spell waits for its aim indefinitely, because moving, right-clicking and
			// re-arming are all exits under the player's hand - so nothing can strand a caster, and a timer
			// could only take a spell away from someone who was still deciding where to put it.
			if (!session.cast_released)
			{
				continue;
			}
			// RELEASED, but the wind-up may still be running: a release that beat it waits out the remainder.
			if (now < session.cast_resolve_seconds)
			{
				continue;
			}
			const spell_definition* spell = m_spells.definition_of(session.cast_spell_id);
			if (spell == nullptr)
			{
				// the catalog changed under a live wind-up (a cache force-push after a content edit)
				cancel_cast(session, hb::shared::net::notice_code::cast_interrupted);
				continue;
			}
			session.cast_armed = false;
			session.cast_released = false;
			resolve_spell_cast(session, *spell, now);
		}
		// AND THE BEATS OF EVERY CAST ALREADY IN THE AIR. A resolve no longer applies anything itself - it
		// schedules, and this is the drain (spells.md 4.4a). It runs on the same 2 ms poll, so a beat lands
		// within a poll of its own offset rather than up to a 50 ms sim tick late, and it runs AFTER the loop
		// above so a cast that resolved this very iteration gets its t = 0 beats in the same pass.
		advance_pending_casts(now);
	}

	void world_runtime::collect_line_tiles(int from_x, int from_y, int to_x, int to_y,
	                                       const spell_definition& spell, int splash_radius,
	                                       std::vector<hb::shared::game::tile_coord>& tiles,
	                                       std::vector<tile_source>& sources)
	{
		namespace game = hb::shared::game;

		// The 1999 corridor, ported from CMisc::GetPoint2 + the ICE_LINEAR loop
		// (working/reference/original/HGServer/Misc.cpp:135-200, Game.cpp:18104-18503). Two details are load-bearing
		// and both are easy to get subtly wrong:
		//
		//   - the error term is RESET to zero before every step (`iErr = 0;` at the top of the loop body), so
		//     each step re-walks the line from the caster rather than continuing a running walk. Carrying the
		//     error forward would bend the corridor;
		//   - when the requested step count exceeds the line's own length the walk simply CLAMPS at the aim
		//     point. The break below normally fires first, so this rarely shows for Blizzard - but it is why
		//     max_hits_per_target_per_tick exists as a knob rather than being hard-coded off, since a spell
		//     with a large line_start would re-resolve the endpoint once per remaining step.
		//
		// CROSS-CHECKED 2026-09-06 against a faithful replication of GetPoint2 over all 4992 (dx, dy, step)
		// combinations Blizzard's geometry can produce: zero mismatches. A target standing on the aim tile
		// takes THREE rolls at Blizzard's seeded values - the corridor, the area and the aimed tile - which is
		// exactly the figure migration 0055 records for the 1999 behaviour.
		//
		// THE CROSS-CHECK IS ABOUT THE WALK, NOT ABOUT THE FOOTPRINT, and the distinction matters now that
		// `splash_radius` exists. The sequence of step tiles below is the 1999 line and must stay bit-exact;
		// what each step then PAINTS is ours, and the splash square widens it deliberately. A splash of 0
		// leaves both halves exactly where the cross-check found them.
		const int dx_total = to_x - from_x;
		const int dy_total = to_y - from_y;
		if (dx_total == 0 && dy_total == 0)
		{
			return; // aimed at your own feet: there is no corridor
		}
		const int x_inc = dx_total >= 0 ? 1 : -1;
		const int y_inc = dy_total >= 0 ? 1 : -1;
		const int dx = std::abs(dx_total);
		const int dy = std::abs(dy_total);
		const int half_width = std::max(0, spell.line_width_tiles);
		// THE PER-STEP SPLASH (spell_outcomes.radius; PM, 2026-09-07). Guarded the same way half_width is,
		// against a negative that the schema forbids and this function should not have to trust. The upper
		// bound is the LOADER's (max_line_splash_radius) and deliberately not repeated here - a clamp in two
		// places is two rules that can disagree, and the resolution record must describe the number that ran.
		const int splash = std::max(line_splash_none, splash_radius);

		for (int step = std::max(1, spell.line_start_tiles); step <= spell.line_length_tiles; ++step)
		{
			int walked_x = from_x;
			int walked_y = from_y;
			int error = 0;
			int taken = 0;
			if (dx > dy)
			{
				for (int index = 0; index <= dx && taken < step; ++index)
				{
					error += dy;
					if (error > dx)
					{
						error -= dx;
						walked_y += y_inc;
					}
					walked_x += x_inc;
					++taken;
				}
			}
			else
			{
				for (int index = 0; index <= dy && taken < step; ++index)
				{
					error += dx;
					if (error > dy)
					{
						error -= dy;
						walked_x += x_inc;
					}
					walked_y += y_inc;
					++taken;
				}
			}

			// --- THE PER-STEP FOOTPRINT: THE SPLASH SQUARE UNIONED WITH THE 1999 PLUS ---
			//
			// Two columns widen one corridor and they are read as a UNION, never concatenated (see
			// spell_service.h's corridor block). `radius` gives every step a square of half-extent `splash`;
			// `line_width_tiles` gives it a four-arm plus of half-extent `half_width`. Pushing both outright
			// would push each plus tile TWICE per step, and since a corridor tile's duplicates are APPLIED
			// rather than de-duplicated (see the sweep in resolve_spell_cast), that is a silent doubling of the
			// damage down the corridor's spine - a new rule wearing an old one's name.
			//
			// SO THE SQUARE GOES DOWN FIRST AND THE ARM LOOP STARTS PAST IT. An arm at distance `arm` is
			// already inside the square whenever arm <= splash, so only arms beyond it are pushed.
			//
			// SPLASH 0 IS THE OLD CODE, not an equivalent of it: the square degenerates to {walked_x,
			// walked_y}, the arm loop runs 1..half_width, and the tiles come out in exactly the order they
			// always did - which is what makes "every line spell is unchanged until a radius is seeded" a
			// property of the code rather than a claim about it.
			//
			// --- AND THE LINE IS THE DIRECT DAMAGE (user, 2026-09-07) ---
			//
			// *"those are line damage attacks, which means they should have a line of direct damage instead of
			// a single tile"*. So the impact is not one point but the whole walked path: exactly the tile this
			// step landed on is direct, and every other tile the step paints is splash. THE ARMS ARE SPLASH
			// TOO - that is the half worth stating out loud, because `line_width_tiles` looks like part of the
			// corridor rather than part of the spread, and a width-1 plus would otherwise quietly deal four
			// extra full hits per step.
			//
			// RECORDED HERE BECAUSE THE UNION IS LOSSY. Consecutive steps overlap heavily - step 3's own tile
			// sits inside step 4's square - so once the tiles are flattened, comparing coordinates cannot
			// separate a spine tile from a splashed one. Each push says what it is at the moment it is made.
			for (int splash_y = walked_y - splash; splash_y <= walked_y + splash; ++splash_y)
			{
				for (int splash_x = walked_x - splash; splash_x <= walked_x + splash; ++splash_x)
				{
					tiles.push_back({splash_x, splash_y});
					sources.push_back({0, splash_x == walked_x && splash_y == walked_y});
				}
			}
			for (int arm = splash + 1; arm <= half_width; ++arm)
			{
				// THE 1999 PLUS's four arms, in the order they have always been pushed (W, E, N, S) - the
				// order is asserted by the self-test because it is the order the applications are built in.
				// NEVER DIRECT: an arm is by definition off the walked line, and the loop starts past the
				// square, so none of these can be the step tile however wide either column is.
				const std::array<hb::shared::game::tile_coord, 4> arm_tiles = {{{walked_x - arm, walked_y},
				                                                                {walked_x + arm, walked_y},
				                                                                {walked_x, walked_y - arm},
				                                                                {walked_x, walked_y + arm}}};
				for (const hb::shared::game::tile_coord& arm_tile : arm_tiles)
				{
					tiles.push_back(arm_tile);
					sources.push_back({0, false});
				}
			}
			// stop once the walk has arrived within one tile of the aim point - the original's
			// `if ((abs(tX - dX) <= 1) && (abs(tY - dY) <= 1)) break;`
			if (game::chebyshev_distance(walked_x, walked_y, to_x, to_y) <= 1)
			{
				break;
			}
		}
	}

	void world_runtime::collect_outcome_tiles(const client_session& caster, const spell_definition& spell,
	                                          const spell_outcome_def& outcome, int aim_x, int aim_y,
	                                          std::vector<hb::shared::game::tile_coord>& tiles,
	                                          std::vector<tile_source>& sources) const
	{
		namespace game = hb::shared::game;

		// THE authority for an outcome's footprint is spell_outcomes.radius. spells.area_x_tiles /
		// area_y_tiles are NEVER read here - they are the CLIENT's ground preview and a different authority
		// (spells.md 4.32). Both carry a 3 for Blizzard and they are not the same number.
		//
		// AND THE CENTRE IS THE IMPACT TILE (spell_service.h's direct-versus-splash block). An area outcome is
		// one blast with a spread, so the tile it is centred on pays the roll in full and the rest of the
		// square pays splash_damage_pct percent of it. At radius 0 the square IS the centre and there is no
		// splash to speak of, which is why every single-tile row is unchanged by this whatever it authors.
		const auto rectangle = [&tiles, &sources](int centre_x, int centre_y, int radius)
		{
			for (int y = centre_y - radius; y <= centre_y + radius; ++y)
			{
				for (int x = centre_x - radius; x <= centre_x + radius; ++x)
				{
					tiles.push_back({x, y});
					sources.push_back({0, x == centre_x && y == centre_y});
				}
			}
		};
		// The three targets whose footprint is ONE tile. That tile is the impact by construction - a spell
		// aimed at a point has nothing else to splash onto - so this says `direct` rather than deriving it.
		const auto single_tile = [&tiles, &sources](int x, int y)
		{
			tiles.push_back({x, y});
			sources.push_back({0, true});
		};

		switch (static_cast<game::outcome_target>(outcome.target))
		{
		case game::outcome_target::caster:
			single_tile(caster.entity.tile_x(), caster.entity.tile_y());
			break;
		case game::outcome_target::target_entity:
		case game::outcome_target::target_tile:
			single_tile(aim_x, aim_y);
			break;
		case game::outcome_target::area_around_target:
			rectangle(aim_x, aim_y, outcome.radius);
			break;
		case game::outcome_target::area_around_caster:
			rectangle(caster.entity.tile_x(), caster.entity.tile_y(), outcome.radius);
			break;
		case game::outcome_target::line_caster_to_target:
			// `radius` REACHES THE CORRIDOR TOO, since 2026-09-07. It used to stop at the two area cases above
			// and a corridor row's radius was read by nothing at all, which is why Blizzard's authored splash
			// never appeared however the row was seeded (user; decision 4.50 item 1). Here it is the PER-STEP
			// square, unioned with the spell's own line_width_tiles plus - the same one number this switch
			// hands every other target, spent on the shape a corridor has.
			//
			// A CORRIDOR'S IMPACT IS ITS WHOLE LINE, not one point of it, so collect_line_tiles marks each
			// walked STEP tile direct and everything the step spreads around itself splash (user, 2026-09-07).
			// This is the one target where the impact is not a single tile.
			collect_line_tiles(caster.entity.tile_x(), caster.entity.tile_y(), aim_x, aim_y, spell,
			                   outcome.radius, tiles, sources);
			break;
		}
	}

	hb::shared::game::tile_coord world_runtime::multi_strike_anchor(const client_session& caster,
	                                                                const spell_outcome_def& outcome,
	                                                                int aim_x, int aim_y)
	{
		namespace game = hb::shared::game;

		// The outcome's own `target` already says which point it is about, and multi-strike changes nothing
		// about that - only about what happens AROUND it. So the two caster-centred targets scatter around the
		// caster and everything else scatters around the resolved aim, which is the same split
		// collect_outcome_tiles makes one function up.
		//
		// line_caster_to_target cannot arrive here: spell_service strips the multi-strike pair off a corridor
		// row at load, because a corridor has no single anchor to scatter around. The aim is the harmless
		// answer if it ever does, and it is chosen rather than asserted - a resolver is the wrong place to
		// die over an authoring fault the loader has already named.
		switch (static_cast<game::outcome_target>(outcome.target))
		{
		case game::outcome_target::caster:
		case game::outcome_target::area_around_caster:
			return {caster.entity.tile_x(), caster.entity.tile_y()};
		default:
			return {aim_x, aim_y};
		}
	}

	world_runtime::aim_tolerance_result world_runtime::resolve_aim_tolerance(int aim_x, int aim_y, int target_x,
	                                                                         int target_y, int caster_x,
	                                                                         int caster_y, int cast_range_tiles)
	{
		namespace game = hb::shared::game;

		// ORDER MATTERS, and it is the order the rule is stated in (spells.md 4.56). The tolerance is judged
		// against the AIM - what the client claimed - and the range against the CASTER, so the two tests answer
		// different questions and neither can stand in for the other.
		const int drift = game::chebyshev_distance(target_x, target_y, aim_x, aim_y);
		if (drift == 0)
		{
			return aim_tolerance_result::on_aim;
		}
		if (drift > spell_target_tolerance_tiles)
		{
			return aim_tolerance_result::beyond_tolerance;
		}
		// THE RANGE RE-CHECK, and it is here rather than at the caller because it is part of the decision, not
		// part of the reporting. The release gate measured the range against the tile the client named; the
		// tolerance is the only thing that can move an aim after that, so without this a target sitting at the
		// edge of range could step one tile further out and still be struck - the tolerance would be a free
		// tile of reach rather than a correction for a pixel-perfect pick.
		if (game::chebyshev_distance(caster_x, caster_y, target_x, target_y) > cast_range_tiles)
		{
			return aim_tolerance_result::beyond_range;
		}
		return aim_tolerance_result::moved;
	}

	int world_runtime::strike_beat_offset_ms(int ramped_ms, int roll_index, int strike_step_ms, bool& clamped)
	{
		// WIDENED BEFORE THE ADD, not after. Both terms are clamped to max_beat_offset_ms at load, so the sum
		// tops out around 2 x 65535 plus max_strike_count x 65535 - roughly 16.8 million, which fits an int
		// comfortably. The widening is here so that stays true if either ceiling is ever raised: an overflow
		// would wrap NEGATIVE and hand the schedule a beat due before the cast, which is the one failure of
		// this arithmetic that a clamp cannot catch afterwards.
		const std::int64_t stagger = static_cast<std::int64_t>(roll_index) * strike_step_ms;
		const std::int64_t total = static_cast<std::int64_t>(ramped_ms) + stagger;
		if (total > max_beat_offset_ms)
		{
			clamped = true;
			return max_beat_offset_ms;
		}
		return static_cast<int>(total);
	}

	void world_runtime::roll_strike_points(const client_session& caster, const spell_outcome_def& outcome,
	                                       int aim_x, int aim_y, const hb::shared::game::map_data* map,
	                                       std::vector<strike_point>& strikes, int& dropped_off_map)
	{
		const hb::shared::game::tile_coord anchor = multi_strike_anchor(caster, outcome, aim_x, aim_y);

		// A SQUARE, not a disc, because scatter_radius is a HALF-EXTENT like every other area this schema
		// carries - `radius` 1 is a 3x3 and so is a scatter of 1. Rolling x and y independently over
		// [-scatter, +scatter] draws uniformly from exactly that square, so the scatter box and the damage box
		// are the same SHAPE and share a centre, and the clip in collect_strike_footprint has only their two
		// sizes to reconcile.
		//
		// A scatter of 0 is legal and NOT degenerate: every strike lands on the anchor, strike_count of them
		// still resolve there, so a target on the anchor takes the volley in full (subject to the hit caps)
		// and, since 2026-09-07, strike_count SPRITES are drawn there rather than one - two strikes on one tile
		// now carry different offsets, so they are no longer the same beat. Its splash still spreads, too: the
		// damage box is max(scatter, radius), so a scatter-0 volley with radius 1 stacks N hits on the anchor
		// AND covers the full 3x3 around it, which is exactly Mass Lightning Arrow's authored shape.
		for (int strike = 0; strike < outcome.strike_count; ++strike)
		{
			const int tile_x = anchor.x + m_roll.range(-outcome.scatter_radius, outcome.scatter_radius);
			const int tile_y = anchor.y + m_roll.range(-outcome.scatter_radius, outcome.scatter_radius);
			if (map != nullptr && !map->in_bounds(tile_x, tile_y))
			{
				// DROPPED, NOT RE-ROLLED and not clamped. Re-rolling would bias the volley toward the map's
				// interior and turn a uniform scatter into a shape nobody authored; clamping would stack
				// strikes on the boundary tile. A footprint near a map edge legitimately runs off it - that is
				// already true of every area outcome - and the record says how many were lost.
				//
				// The roll index is NOT reused by the next survivor, which is what leaves a gap in the volley's
				// rhythm exactly where the lost strike would have been (see strike_point).
				++dropped_off_map;
				continue;
			}
			strikes.push_back({{tile_x, tile_y}, strike});
		}
	}

	void world_runtime::collect_strike_footprint(const std::vector<strike_point>& strikes, int splash_radius,
	                                             hb::shared::game::tile_coord anchor, int scatter_radius,
	                                             std::vector<hb::shared::game::tile_coord>& tiles,
	                                             std::vector<tile_source>& sources)
	{
		// THE OUTCOME'S WHOLE DAMAGED AREA IS max(scatter, splash) and every splash is clipped into it (PM,
		// 2026-09-07, amending the same day's scatter-only box). Computed once, outside the loop, because it is
		// a property of the OUTCOME and not of any one strike - a per-strike box would be a different rule
		// wearing the same name.
		//
		// THE MAX IS WHAT LETS A CONCENTRATED VOLLEY STILL SPREAD. At scatter 0 every strike lands on the
		// anchor, so a scatter-only box would be one tile and clip the splash away entirely - "multiple hits on
		// a single tile but spread damage as well" (user, on Mass Lightning Arrow) would be unsatisfiable.
		// Where the scatter is the wider of the two, which is every row seeded to date, this is the same box
		// the scatter-only rule produced and no tile moves.
		const int box_radius = strike_box_radius(scatter_radius, splash_radius);
		const int box_min_x = anchor.x - box_radius;
		const int box_max_x = anchor.x + box_radius;
		const int box_min_y = anchor.y - box_radius;
		const int box_max_y = anchor.y + box_radius;

		for (const strike_point& strike : strikes)
		{
			// The clip is applied to the LOOP BOUNDS rather than tested per tile, so a strike in the corner of
			// the box walks only the tiles it may reach. Same tiles either way; this one cannot forget the
			// test on a later edit.
			const int from_x = std::max(strike.tile.x - splash_radius, box_min_x);
			const int to_x = std::min(strike.tile.x + splash_radius, box_max_x);
			const int from_y = std::max(strike.tile.y - splash_radius, box_min_y);
			const int to_y = std::min(strike.tile.y + splash_radius, box_max_y);
			for (int y = from_y; y <= to_y; ++y)
			{
				for (int x = from_x; x <= to_x; ++x)
				{
					// NO de-duplication. Two strikes overlapping one tile push it twice and it is applied
					// twice - "splash damage per strike" is the request, and collapsing the overlap would
					// quietly make a volley worth less the tighter it lands. The hit caps bound it instead.
					//
					// EACH TILE REMEMBERS WHOSE STRIKE IT IS, pushed in lockstep. Two entries for one tile are
					// now genuinely different applications rather than merely duplicated ones: they carry
					// different roll indices, so they fall due at different offsets and count against
					// different per-strike budgets.
					//
					// AND WHETHER IT IS THAT STRIKE'S OWN TILE. *"Each 'strike' i.e. each beat, should have a
					// single tile of base damage ... with splash damage if specified"* (user, 2026-09-07), so
					// N strikes are N impacts and the squares around them are the spread. A tile covered by
					// two strikes is pushed twice and each entry answers for ITS OWN strike, which is the
					// correct reading and not a rounding of it: a target standing where strike 2 landed and
					// inside strike 5's square takes one full hit and one splash, not two of either.
					tiles.push_back({x, y});
					sources.push_back({strike.roll_index, x == strike.tile.x && y == strike.tile.y});
				}
			}
		}
	}

	int world_runtime::pick_roll_group_winner(const std::vector<spell_outcome_def>& outcomes, int roll_group,
	                                          int ticket)
	{
		// THE WEIGHTED WALK, kept pure so it is testable: the caller draws the ticket in [1, total weight] and
		// this says which member it landed on. Members are visited in the order the catalog sorted them into
		// (ordinal, then id), so one ticket always names one outcome and the pick is reproducible from the log.
		//
		// A member with roll_weight 0 occupies no part of the range and can never win, however the ticket falls.
		// Returns 0 when the group has no positive weight at all, or when the group does not exist.
		for (const spell_outcome_def& outcome : outcomes)
		{
			if (outcome.roll_group != roll_group)
			{
				continue;
			}
			ticket -= std::max(0, outcome.roll_weight);
			if (ticket <= 0)
			{
				return outcome.id;
			}
		}
		return 0;
	}

#ifdef DEF_CLAUDE_TESTING
	// THE THREE SELF-TESTS THAT COULD NOT LEAVE THIS FILE. The other twenty moved to
	// world_runtime_self_test.cpp on 2026-09-08 (.claude/design/plans/cleanup_backlog.md 3a) because they touch
	// nothing that is private to this translation unit. These three do, and the whole value of that cut was
	// that it cost ZERO promotions - so they stay here rather than dragging an anonymous-namespace symbol
	// into a shared header to follow them. Each one names its anchor below.
	//
	// PINNED HERE BY: spell_target_tolerance_tiles (anonymous namespace above). The test asserts the
	// tolerance IS one tile, which is the point of it - the constant and its assertion belong together.
	bool world_runtime::self_test_aim_tolerance()
	{
		hb::shared::util::self_test_checks check;

		// A CASTER, A NAMED AIM TWO TILES EAST, AND A COMFORTABLE RANGE - so every case below turns on the
		// tolerance alone and the range only bites in the group that sets out to test it.
		constexpr int caster_x = 10;
		constexpr int caster_y = 10;
		constexpr int aim_x = 12;
		constexpr int aim_y = 10;
		constexpr int wide_range = 13; // the seeded cast_range_tiles of all but one spell in world.db
		const auto decide = [](int target_x, int target_y, int range)
		{ return resolve_aim_tolerance(aim_x, aim_y, target_x, target_y, caster_x, caster_y, range); };

		// THE NUMBER ITSELF, pinned first. Every case below describes a ONE-tile tolerance, so if the constant
		// ever moves this line is what says the cases describe the old rule rather than silently failing four
		// of them and reading as a broken tolerance.
		check(spell_target_tolerance_tiles == 1, "aim tolerance: the tolerance is one tile");

		check(decide(aim_x, aim_y, wide_range) == aim_tolerance_result::on_aim,
		      "aim tolerance: a target still on the named tile holds the aim");
		check(decide(aim_x + 1, aim_y, wide_range) == aim_tolerance_result::moved,
		      "aim tolerance: one tile orthogonally moves the aim");
		check(decide(aim_x + 1, aim_y + 1, wide_range) == aim_tolerance_result::moved,
		      "aim tolerance: one tile DIAGONALLY moves the aim (Chebyshev, not Manhattan)");
		check(decide(aim_x - 1, aim_y, wide_range) == aim_tolerance_result::moved,
		      "aim tolerance: one tile back toward the caster moves the aim");
		check(decide(aim_x + 2, aim_y, wide_range) == aim_tolerance_result::beyond_tolerance,
		      "aim tolerance: two tiles is past the tolerance and holds the aim");
		check(decide(aim_x + 2, aim_y + 2, wide_range) == aim_tolerance_result::beyond_tolerance,
		      "aim tolerance: two tiles diagonally is past the tolerance");

		// THE RANGE RE-CHECK, which is the half that never existed before: an aim that has ALREADY passed the
		// release gate is being moved, so the new tile has to be judged again. A target at the very edge of
		// range stepping one tile further out must not be followed.
		constexpr int tight_range = 2; // the aim above sits exactly at this reach from the caster
		check(decide(aim_x + 1, aim_y, tight_range) == aim_tolerance_result::beyond_range,
		      "aim tolerance: a step out of range holds the aim rather than extending reach");
		check(decide(aim_x, aim_y + 1, tight_range) == aim_tolerance_result::moved,
		      "aim tolerance: a step that stays within range is still followed");
		check(decide(aim_x - 1, aim_y, tight_range) == aim_tolerance_result::moved,
		      "aim tolerance: a step toward the caster is always in range");

		// PRECEDENCE between the two refusals, pinned because they overlap: a target who ran three tiles east is
		// both past the tolerance AND out of a tight range, and the record must name the tolerance - that is the
		// reason the aim was held, and "out of range" would send the reader looking at cast_range_tiles.
		check(decide(aim_x + 3, aim_y, tight_range) == aim_tolerance_result::beyond_tolerance,
		      "aim tolerance: past the tolerance is reported ahead of out of range");

		// A ZERO-RANGE SPELL (nothing seeds it today, but cast_range_tiles 0 is legal): the aim can only ever be
		// the caster's own tile, so ANY step off it is out of range and nothing is ever followed.
		check(resolve_aim_tolerance(caster_x, caster_y, caster_x, caster_y, caster_x, caster_y, 0) ==
		          aim_tolerance_result::on_aim,
		      "aim tolerance: a zero-range aim on the caster's own tile holds");
		check(resolve_aim_tolerance(caster_x, caster_y, caster_x, caster_y + 1, caster_x, caster_y, 0) ==
		          aim_tolerance_result::beyond_range,
		      "aim tolerance: a zero-range spell follows nobody off the caster's tile");

		return check.ok();
	}

	// PINNED HERE BY: pack_tile_key (anonymous namespace above) - the tile-key packer the whole spell
	// resolver dedupes on. Promoting a key packer to a shared header is the cost the spells seam was
	// rejected for.
	bool world_runtime::self_test_line_splash_footprint()
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;

		// A CORRIDOR WHOSE WALK IS KNOWN BY HAND, so every assertion below is about the FOOTPRINT and never
		// about the Bresenham line (which has its own cross-check against the 1999 source). Due east, aimed far
		// past the last resolved step, so the "stop within one tile of the aim" break never fires and the walk
		// is exactly steps 1, 2, 3 at (101,100), (102,100), (103,100).
		constexpr int from_x = 100;
		constexpr int from_y = 100;
		constexpr int far_aim_x = 140;
		constexpr int steps_walked = 3;
		spell_definition line_spell;
		line_spell.line_start_tiles = 1;
		line_spell.line_length_tiles = steps_walked;
		line_spell.line_width_tiles = 1;

		std::vector<game::tile_coord> tiles;
		std::vector<tile_source> sources;
		const auto walk = [&](int width, int splash)
		{
			line_spell.line_width_tiles = width;
			tiles.clear();
			sources.clear();
			collect_line_tiles(from_x, from_y, far_aim_x, from_y, line_spell, splash, tiles, sources);
		};
		// HOW MANY OF THE COLLECTED TILES ARE IMPACTS. The corridor is the one shape whose impact is not a
		// single tile - it is the whole walked path (user, 2026-09-07) - so the count is the assertion.
		const auto direct_count = [&sources]
		{
			return std::count_if(sources.begin(), sources.end(),
			                     [](const tile_source& source) { return source.direct; });
		};

		// --- SPLASH 0 IS THE OLD CODE, ORDER INCLUDED ---
		//
		// This is the acceptance test for the whole change: every line spell in the catalogue keeps its exact
		// footprint until a radius is seeded on it. Asserted as the ORDER of a step's five tiles and not merely
		// as their count, because the order is what the applications are pushed in - a footprint that agrees as
		// a set but not as a sequence is a different schedule wearing the right total.
		constexpr int plus_tiles = 5;
		walk(1, line_splash_none);
		check(tiles.size() == steps_walked * plus_tiles,
		      "corridor: splash 0 with width 1 paints the 1999 five-tile plus at every step");
		check(tiles.size() >= plus_tiles && tiles[0] == game::tile_coord{from_x + 1, from_y} &&
		          tiles[1] == game::tile_coord{from_x, from_y} &&
		          tiles[2] == game::tile_coord{from_x + 2, from_y} &&
		          tiles[3] == game::tile_coord{from_x + 1, from_y - 1} &&
		          tiles[4] == game::tile_coord{from_x + 1, from_y + 1},
		      "corridor: splash 0 emits centre, W, E, N, S in exactly the pre-splash order");

		// A WIDTH OF 0 IS THE BARE LINE, and a splash of 0 must not widen it back - the degenerate square is
		// the centre tile the walk already stands on, not a tile more.
		walk(0, line_splash_none);
		check(tiles.size() == steps_walked, "corridor: width 0 and splash 0 paint the bare line, one per step");

		// --- THE UNION, WHICH IS THE WHOLE OF THE CHANGE ---
		//
		// A radius-1 square IS the width-1 plus plus its four diagonal corners, so the step's footprint is 9
		// tiles - NEVER 14 with the plus's five counted twice. The count is the assertion that catches the
		// double-count, because a corridor's duplicates are applied rather than de-duplicated: 13 or 14 here is
		// a silent doubling of the damage on the spine.
		constexpr int square_1_tiles = 9;
		walk(1, 1);
		check(tiles.size() == steps_walked * square_1_tiles,
		      "corridor: splash 1 over width 1 is 9 tiles per step - the plus unioned with its corners");
		// AND NO TILE TWICE WITHIN ONE STEP, asserted directly rather than inferred from the count, so a future
		// edit that pushes a duplicate and drops an unrelated tile cannot pass on arithmetic alone.
		std::unordered_set<std::uint32_t> first_step;
		for (int index = 0; index < square_1_tiles; ++index)
		{
			first_step.insert(pack_tile_key(tiles[index].x, tiles[index].y));
		}
		check(first_step.size() == square_1_tiles,
		      "corridor: a step's splash square emits each of its tiles exactly once");
		// The square is centred on the STEP TILE, not on the caster or the aim.
		bool centred = true;
		for (int index = 0; index < square_1_tiles; ++index)
		{
			centred = centred && std::abs(tiles[index].x - (from_x + 1)) <= 1 &&
			          std::abs(tiles[index].y - from_y) <= 1;
		}
		check(centred, "corridor: the splash square is centred on its own step tile");

		// --- THE ARMS THAT REACH PAST THE SQUARE STILL EXIST ---
		//
		// line_width_tiles is not retired by radius, only subsumed where radius is the wider of the two. At
		// width 2 over splash 1 the square covers arms at distance 1 and the four arms at distance 2 remain:
		// 9 + 4 = 13.
		constexpr int square_1_with_outer_arms = 13;
		walk(2, 1);
		check(tiles.size() == steps_walked * square_1_with_outer_arms,
		      "corridor: a width beyond the splash keeps the arms the square does not cover");
		// AND THE SUBSUMED CASE: a splash at or above the width leaves the arm loop with nothing to do, so a
		// wider plus adds not one tile. This is the case Blizzard lands in the moment a radius is seeded on it.
		walk(1, 2);
		constexpr int square_2_tiles = 25;
		check(tiles.size() == steps_walked * square_2_tiles,
		      "corridor: a splash at or above the width subsumes the plus entirely");

		// --- THE GUARDS ---
		//
		// A negative splash is refused by the schema and clamped by the loader; the resolver must still not
		// invert its own loop bounds if one ever reaches it.
		walk(1, -3);
		check(tiles.size() == steps_walked * plus_tiles,
		      "corridor: a negative splash reads as none rather than emptying the step");
		// Aimed at the caster's own feet there is no line at all, and a splash must not conjure one - a square
		// around a step that was never walked would drop damage on the caster's own tile.
		tiles.clear();
		sources.clear();
		collect_line_tiles(from_x, from_y, from_x, from_y, line_spell, 2, tiles, sources);
		check(tiles.empty(), "corridor: a zero-length aim paints nothing, splash or no splash");

		// --- THE LINE IS THE DIRECT DAMAGE, THE SPREAD AROUND IT IS SPLASH (user, 2026-09-07) ---
		//
		// *"those are line damage attacks, which means they should have a line of direct damage instead of a
		// single tile"*. So one impact per STEP, however wide the step is painted - and every assertion here
		// is a count, because a corridor that marked too many tiles direct would simply deal full damage over
		// its whole width and look, from inside the game, like a corridor working correctly.
		//
		// EVERY LENGTHS-AND-WIDTHS CASE, not one: the split has to survive both columns moving, since it is
		// the union of the square and the plus that loses which tile came from where.
		// BLOODY SHOCK WAVE'S SHAPE, and it is the one that is easy to call inert and is NOT: radius 0 means
		// the square degenerates to the step tile, but line_width_tiles still paints four ARMS per step and
		// those are splash. A radius-0 corridor WITH a width is not a corridor without splash tiles, so the
		// percentage bites on it - which is exactly the case a seeding pass is most likely to write off.
		walk(1, line_splash_none);
		check(sources.size() == tiles.size(),
		      "corridor: every collected tile carries exactly one source entry");
		check(direct_count() == steps_walked &&
		          static_cast<std::size_t>(direct_count()) * plus_tiles == tiles.size(),
		      "corridor: splash 0 marks the step tile direct and the 1999 plus's four arms splash");
		// BLIZZARD'S OWN SHAPE, and the case the rule was written for: radius 1 over width 1, where the arm
		// loop starts past the square and contributes nothing at all. Nine tiles per step, ONE of them direct.
		walk(1, 1);
		check(direct_count() == steps_walked,
		      "corridor: splash 1 marks one impact per step and the square's other eight tiles splash");
		// A BARE LINE HAS NO SPLASH AT ALL: width 0 and splash 0 paint one tile per step and every one of
		// them is that step's impact, so the percentage is genuinely inert on such a row.
		walk(0, line_splash_none);
		check(direct_count() == steps_walked && tiles.size() == static_cast<std::size_t>(steps_walked),
		      "corridor: a bare line is all impact and has nothing to splash onto");
		// AND THE WIDTH BEYOND THE SPLASH stays splash too - the arms the square does not cover are still
		// off the walked line, so widening the corridor never adds a second impact to a step.
		walk(2, 1);
		check(direct_count() == steps_walked,
		      "corridor: arms reaching past the splash square are splash, never a second impact");

		// --- ONE LINE, NOT THREE: THE `direct_only` BEAT MODE OVER A REAL CORRIDOR (user, 2026-09-08) ---
		//
		// *"Earth Shock Wave is supposed to be a single line of continuously repeated art unlike blizzards."*
		// A radius-1 corridor's footprint is a band THREE TILES WIDE (asserted above as 9 tiles per step), and
		// under `per_tile` all three rows draw - so the artefact the user counted is not three outcomes, it is
		// one outcome's own splash square. This section is the fix stated as an assertion: over the SAME
		// collected footprint, `direct_only` draws the spine and nothing else.
		//
		// DRIVEN THROUGH beat_mode_draws_tile RATHER THAN THROUGH resolve_spell_cast, deliberately. The
		// predicate is the entire rule the sweep applies per tile, and reaching the sweep itself would need a
		// session, a map, a cast and a schedule - none of which this is about. What the test must not do is
		// re-derive "direct" from coordinates: it reads the same tile_source the collector filled and the
		// resolver reads, so a collector that stopped marking the spine would fail here rather than be
		// compensated for.
		const auto beats_drawn = [&](int mode)
		{
			std::size_t drawn = 0;
			for (std::size_t index = 0; index < tiles.size(); ++index)
			{
				drawn += beat_mode_draws_tile(mode, sources[index].direct) ? 1u : 0u;
			}
			return drawn;
		};

		// BLIZZARD'S AND EARTH SHOCK WAVE'S SHARED GEOMETRY - radius 1 over width 1, nine tiles per step - and
		// the two readings of it side by side. This IS the divergence: one storm dropping ice across the band,
		// one wave travelling along its spine, off one identical footprint.
		walk(1, 1);
		check(beats_drawn(beat_mode_per_tile) == tiles.size(),
		      "beat mode: `per_tile` still draws every tile of the corridor - Blizzard's storm is unchanged");
		check(beats_drawn(beat_mode_direct_only) == static_cast<std::size_t>(steps_walked),
		      "beat mode: `direct_only` draws ONE beat per walked step - one line, not the three-wide band");
		// AND NOT ONE SPLASH TILE, asserted per tile rather than inferred from the count: a mode that drew the
		// right NUMBER of beats on the wrong tiles would draw a line that is not the corridor's.
		bool splash_never_drawn = true;
		bool every_step_drawn = true;
		for (std::size_t index = 0; index < tiles.size(); ++index)
		{
			if (!sources[index].direct)
			{
				splash_never_drawn =
					splash_never_drawn && !beat_mode_draws_tile(beat_mode_direct_only, sources[index].direct);
			}
			else
			{
				every_step_drawn =
					every_step_drawn && beat_mode_draws_tile(beat_mode_direct_only, sources[index].direct);
			}
		}
		check(splash_never_drawn, "beat mode: `direct_only` draws no beat on a splashed tile");
		check(every_step_drawn, "beat mode: `direct_only` draws a beat on every impact tile, missing none");

		// THE SWEEP SURVIVES, which is the whole look of the spell and the half a beat COUNT cannot show. A
		// beat's offset is Chebyshev distance from the CASTER times spells.beat_step_ms, so the line only
		// sweeps if its drawn tiles sit at DISTINCT and increasing distances. The corridor's spine does: step
		// N's tile is N tiles along the walk. Asserted over the drawn set itself, because a mode that drew the
		// spine of a corridor running some other way would still pass every count above and land all at once.
		int expected_reach = 0;
		bool ramp_is_a_sweep = true;
		for (std::size_t index = 0; index < tiles.size(); ++index)
		{
			if (!beat_mode_draws_tile(beat_mode_direct_only, sources[index].direct))
			{
				continue;
			}
			++expected_reach;
			ramp_is_a_sweep =
				ramp_is_a_sweep &&
				game::chebyshev_distance(from_x, from_y, tiles[index].x, tiles[index].y) == expected_reach;
		}
		check(ramp_is_a_sweep && expected_reach == steps_walked,
		      "beat mode: `direct_only`'s beats ramp one tile at a time from the caster, so the line SWEEPS");

		// A BARE LINE IS THE INERT CASE and it is worth pinning: with no splash to narrow, `direct_only` and
		// `per_tile` draw the identical picture. The mode narrows a corridor's spread, never its spine, so
		// authoring it on a row that has no spread changes nothing at all.
		walk(0, line_splash_none);
		check(beats_drawn(beat_mode_direct_only) == beats_drawn(beat_mode_per_tile) &&
		          beats_drawn(beat_mode_direct_only) == static_cast<std::size_t>(steps_walked),
		      "beat mode: on a bare line `direct_only` and `per_tile` are the same picture");

		// BLOODY SHOCK WAVE'S SHAPE - radius 0 WITH a width, so the square degenerates and the four arms per
		// step are splash. `direct_only` is not inert here: it drops the arms and keeps the spine.
		walk(1, line_splash_none);
		check(beats_drawn(beat_mode_direct_only) == static_cast<std::size_t>(steps_walked) &&
		          beats_drawn(beat_mode_per_tile) == static_cast<std::size_t>(steps_walked) * plus_tiles,
		      "beat mode: `direct_only` drops the 1999 plus's arms and keeps the walked line");

		// A CORRIDOR THAT STARTS AWAY FROM THE CASTER STILL SWEEPS, and this is the seeded geometry rather
		// than a corner: Blizzard and Earth Shock Wave both author line_start_tiles 2, so the spine's first
		// tile is TWO out and the ramp's first beat is at 2 x beat_step_ms, not at one. What the sweep needs
		// is not that the beats start at 1 but that consecutive spine tiles are ONE tile apart - which is what
		// keeps them one beat_step_ms apart - so it is asserted here at the offset the real rows produce.
		constexpr int line_start_away = 2;
		line_spell.line_start_tiles = line_start_away;
		walk(1, 1);
		int reach_away = line_start_away - 1;
		bool sweeps_from_the_start = true;
		for (std::size_t index = 0; index < tiles.size(); ++index)
		{
			if (!beat_mode_draws_tile(beat_mode_direct_only, sources[index].direct))
			{
				continue;
			}
			++reach_away;
			sweeps_from_the_start =
				sweeps_from_the_start &&
				game::chebyshev_distance(from_x, from_y, tiles[index].x, tiles[index].y) == reach_away;
		}
		check(sweeps_from_the_start && reach_away == steps_walked,
		      "beat mode: a corridor starting 2 tiles out draws consecutive spine tiles, so it sweeps too");
		line_spell.line_start_tiles = 1;

		// --- AND THE OTHER THREE MODES ARE BIT-FOR-BIT WHAT THEY WERE, WHICH IS THE ACCEPTANCE TEST ---
		//
		// Every seeded row in the catalogue authors 0, 1 or 2, and 0085 exists because a beat-mode change had
		// an unnoticed blast radius. So the old rule is written out as a literal - the sweep drew a tile if and
		// only if the mode was `per_tile`, whatever the tile was - and the new predicate is required to agree
		// with it on every one of those three modes, for BOTH answers to `direct`. Only the fourth value may
		// differ, and it is excluded by name rather than by an inequality so that adding a fifth mode later
		// cannot silently slip through this check.
		bool old_modes_unchanged = true;
		for (const int mode : {beat_mode_none, beat_mode_per_tile, beat_mode_single_at_aim})
		{
			for (const bool direct : {false, true})
			{
				old_modes_unchanged =
					old_modes_unchanged && beat_mode_draws_tile(mode, direct) == (mode == beat_mode_per_tile);
			}
		}
		check(old_modes_unchanged,
		      "beat mode: none / per_tile / single_at_aim draw exactly what they always did, direct or splash");
		// AND THE SET IS FOUR WIDE NOW, not three - a loader that still repaired 3 to per_tile would turn
		// every authored `direct_only` row back into the three-wide band with only a boot warning to say so.
		check(is_known_beat_mode(beat_mode_direct_only) && !is_known_beat_mode(beat_mode_direct_only + 1),
		      "beat mode: `direct_only` is a known mode and the set is still closed above it");

		return check.ok();
	}

	// PINNED HERE BY: same_field_slot and pack_field_hit_key (anonymous namespace above) - the ground-field
	// slot identity and the once-per-sweep hit key.
	bool world_runtime::self_test_ground_field_rules()
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		std::vector<game::tile_coord> offsets;
		bool truncated = false;
		const auto has = [&offsets](int dx, int dy)
		{
			return std::any_of(offsets.begin(), offsets.end(),
			                   [dx, dy](const game::tile_coord& t) { return t.x == dx && t.y == dy; });
		};

		// --- THE RECT: FULL TILE COUNTS, NOT HALF-EXTENTS ---
		//
		// This is the ONE place in this schema where a size column is a count rather than a half-extent, so
		// the failure mode is a Poison Cloud authored 3x3 that lays a 7x7 - a spell three times too big that
		// still looks like a cloud on screen. Pinned at both a 3 and a 5 so an off-by-one in the centring
		// cannot pass by luck at one value.
		collect_field_cell_offsets(field_shape_rect, 3, 3, game::direction::south, offsets, truncated);
		check(offsets.size() == 9 && !truncated, "field rect: 3x3 is NINE cells (a count, not a half-extent)");
		check(has(-1, -1) && has(0, 0) && has(1, 1) && !has(2, 0),
		      "field rect: 3x3 spans -1..+1 on both axes and no further");
		collect_field_cell_offsets(field_shape_rect, 5, 5, game::direction::south, offsets, truncated);
		check(offsets.size() == 25 && has(-2, -2) && has(2, 2) && !has(3, 0),
		      "field rect: 5x5 is 25 cells spanning -2..+2");
		// A NON-SQUARE RECT, because width and height are two columns and swapping them is a silent fault:
		// a 5x1 wall-shaped rect and a 1x5 one are both "5 cells" and only one of them is what was authored.
		collect_field_cell_offsets(field_shape_rect, 5, 1, game::direction::south, offsets, truncated);
		check(offsets.size() == 5 && has(-2, 0) && has(2, 0) && !has(0, 1),
		      "field rect: 5x1 lays along x, not y - width and height are not interchangeable");
		// THE EVEN CASE, which cannot be centred exactly. The extra cell goes on the POSITIVE side; pinned
		// here because it is the only arbitrary choice in the geometry and a future reader would otherwise
		// re-decide it the other way with nothing to catch them.
		collect_field_cell_offsets(field_shape_rect, 4, 1, game::direction::south, offsets, truncated);
		check(offsets.size() == 4 && has(-1, 0) && has(2, 0) && !has(-2, 0),
		      "field rect: an even width puts the extra cell on the POSITIVE side (-1..+2)");

		// --- THE WALL IS PERPENDICULAR TO THE CAST (.claude/design/effects/staged.md:117-120) ---
		//
		// THE SHARPEST RULE IN THE WHOLE FEATURE, and the one least visible in play: a wall laid ALONG the
		// cast instead of across it is still five tiles of fire that still burns people, so nothing in the
		// game reports it - and the client draws its staged wall in facing space from the SAME direction, so
		// the drawn pattern and the damaged pattern would silently describe two different lines.
		collect_field_cell_offsets(field_shape_wall, 5, 1, game::direction::north, offsets, truncated);
		check(offsets.size() == 5, "field wall: a 5-wide wall is five cells");
		check(has(-2, 0) && has(0, 0) && has(2, 0) && !has(0, 1) && !has(0, -1),
		      "field wall: cast NORTH lays EAST-WEST - across the cast, never along it");
		collect_field_cell_offsets(field_shape_wall, 5, 1, game::direction::east, offsets, truncated);
		check(has(0, -2) && has(0, 2) && !has(1, 0) && !has(-1, 0),
		      "field wall: cast EAST lays NORTH-SOUTH");
		// THE DIAGONALS, which the 1999 handler reached through a hand-written eight-row (rx, ry) table and
		// which we derive instead. A wall cast north-east runs north-west to south-east.
		collect_field_cell_offsets(field_shape_wall, 3, 1, game::direction::north_east, offsets, truncated);
		check(offsets.size() == 3 && has(-1, -1) && has(0, 0) && has(1, 1),
		      "field wall: cast NORTH-EAST lays NW-SE (the perpendicular holds on the diagonals too)");
		// `field_height` IS UNREAD ON A WALL. A wall is a line; a second dimension on it would be a rectangle
		// wearing a wall's name, and the column is authored 1 on Fire Wall precisely so nobody has to wonder.
		collect_field_cell_offsets(field_shape_wall, 3, 9, game::direction::north, offsets, truncated);
		check(offsets.size() == 3, "field wall: field_height is UNREAD - a wall is a line, not a rectangle");

		// --- THE 64-CELL CLAMP: A BOUND ON THE WIRE, NOT A GAME RULE ---
		//
		// Every cell is its own ground_field_appeared, so a mis-authored 40x40 is 1600 messages to every
		// observer in range in one frame. The clamp must FIRE and must SAY it fired - a field that is quietly
		// two thirds of its authored size looks exactly like a field that was authored that size.
		collect_field_cell_offsets(field_shape_rect, 40, 40, game::direction::south, offsets, truncated);
		check(offsets.size() == static_cast<std::size_t>(max_field_cells) && truncated,
		      "field clamp: a 40x40 stops at max_field_cells and reports that it was truncated");
		collect_field_cell_offsets(field_shape_rect, 8, 8, game::direction::south, offsets, truncated);
		check(offsets.size() == static_cast<std::size_t>(max_field_cells) && !truncated,
		      "field clamp: exactly max_field_cells is NOT truncated (the bound is inclusive)");
		// SHAPE 0 LAYS NOTHING. The boot validator drops a shapeless place_field row, so this is the second
		// gate: even if one reached here it must place no hazard rather than a guessed one.
		collect_field_cell_offsets(field_shape_none, 5, 5, game::direction::south, offsets, truncated);
		check(offsets.empty() && !truncated, "field shape 0: places no cells at all, and never a guessed shape");

		// --- 6a: THE 'ONE PER TILE' KEY IS THE GROUP, NEVER THE SPELL ID ---
		//
		// Pinned as the key ARITHMETIC rather than as a placement, because the fault it prevents is a picture
		// that lies: a Fire Wall cast over a Fire Field shares the effect fire_column_2, so under a spell_id
		// key the tile would draw ONE flame and tick TWICE. Two different spells in one group must collide;
		// two spells in different groups must not.
		constexpr int group_fire = 1;
		constexpr int group_poison = 2;
		// Fire Wall and Fire Field are two DIFFERENT spells sharing one group, because they share the effect
		// fire_column_2. They must collide on a tile - one flame drawn, one tick taken.
		check(same_field_slot(group_fire, 10, 10, group_fire, 10, 10),
		      "field slot: two different fire spells share a group, so they contest the same tile (6a)");
		// And the half that must NOT collide. Keyed by spell id these would be "different" and both would
		// stand; keyed by group they are different hazards and both correctly stand - same outcome here, but
		// the fire case above is where the two keys disagree, so both are pinned together.
		check(!same_field_slot(group_fire, 10, 10, group_poison, 10, 10),
		      "field slot: fire and poison are different groups - both may hold one tile and both tick (6b)");
		check(!same_field_slot(group_fire, 10, 10, group_fire, 11, 10),
		      "field slot: one group on two different tiles does not contest anything");

		// --- 6c: ONE FIELD HITS ONE ENTITY AT MOST ONCE PER SWEEP, AND TWO FIELDS BOTH LAND ---
		//
		// The straddle cap, and the two halves are opposite answers to nearly the same question. Driven
		// through the real key function, because the fault is a key that is too wide (two different fields
		// silently sharing one budget, so a player standing in a fire AND a poison takes only one of them)
		// or too narrow (keyed by cell, which prevents nothing at all).
		constexpr std::uint32_t field_a = ground_field_id_base + 1;
		constexpr std::uint32_t field_b = ground_field_id_base + 2;
		constexpr std::uint32_t victim = 4242;
		constexpr std::uint32_t other_victim = 4243;
		std::unordered_set<std::uint64_t> sweep;
		check(sweep.insert(pack_field_hit_key(field_a, victim)).second,
		      "field sweep: the first cell of a field claims its victim");
		check(!sweep.insert(pack_field_hit_key(field_a, victim)).second,
		      "field sweep: a SECOND cell of the SAME field does not hit the same victim again (the straddle)");
		check(sweep.insert(pack_field_hit_key(field_b, victim)).second,
		      "field sweep: a DIFFERENT field still lands on the same victim (6b - both hazards apply)");
		check(sweep.insert(pack_field_hit_key(field_a, other_victim)).second,
		      "field sweep: the same field still lands on a different victim");

		// --- THE EMPTY BEAT SCHEDULE, WHICH THIS FEATURE MAKES A NORMAL CASE FOR THE FIRST TIME ---
		//
		// A spell whose only outcome is a place_field collects no tiles and draws no beats, so
		// spell_cast_resolved ships with zero of them. The failure mode is a MALFORMED MESSAGE rather than a
		// wrong number, which a play session finds only by the client falling over - so the writer's clamp
		// and the round trip are driven here instead of assumed. (The client agent separately verified its
		// reader returns early on an empty offsets list.)
		check(std::vector<hb::shared::net::spell_beat>().size() < hb::shared::net::max_spell_beats,
		      "empty beats: the beat cap is a >= test, so 0 beats is never mistaken for a full list");
		hb::shared::net::spell_cast_resolved empty_resolve;
		empty_resolve.cast_id = 7;
		empty_resolve.caster_id = 9;
		empty_resolve.spell_id = 11;
		empty_resolve.aim_x = 13;
		empty_resolve.aim_y = 17;
		const std::optional<hb::shared::net::spell_cast_resolved> round_trip =
			hb::shared::net::spell_cast_resolved::deserialize(empty_resolve.serialize());
		check(round_trip.has_value() && round_trip->beats.empty(),
		      "empty beats: spell_cast_resolved with ZERO beats serializes and reads back cleanly");
		check(round_trip.has_value() && round_trip->cast_id == 7 && round_trip->aim_x == 13 &&
		          round_trip->aim_y == 17,
		      "empty beats: the fields AROUND the empty list survive the round trip");

		// --- THE WIRE SHAPE OF A FIELD CELL, round-tripped ---
		//
		// age_ms AND remaining_ms ARE u32 AND THIS IS WHAT PROVES IT. 30 s fits in a u16, which is exactly the
		// reasoning that shipped a status countdown as a u16 and made every status past ~65 s report a wrong
		// number (spells.md 4.41). A value past 65535 must survive; if either field is ever narrowed, this is
		// the check that stops it silently.
		hb::shared::net::ground_field_appeared appeared;
		appeared.field_cell_id = ground_field_cell_id_base + 5;
		appeared.field_id = ground_field_id_base + 3;
		appeared.x = 120;
		appeared.y = 240;
		appeared.spell_id = 42;
		appeared.age_ms = 90000;      // past a u16 on purpose
		appeared.remaining_ms = 70000; // and again
		appeared.caster_id = 555;
		const std::optional<hb::shared::net::ground_field_appeared> cell_trip =
			hb::shared::net::ground_field_appeared::deserialize(appeared.serialize());
		check(cell_trip.has_value() && cell_trip->field_cell_id == appeared.field_cell_id &&
		          cell_trip->field_id == appeared.field_id && cell_trip->x == 120 && cell_trip->y == 240 &&
		          cell_trip->spell_id == 42 && cell_trip->caster_id == 555,
		      "field wire: ground_field_appeared round-trips every id and its tile");
		check(cell_trip.has_value() && cell_trip->age_ms == 90000 && cell_trip->remaining_ms == 70000,
		      "field wire: age_ms and remaining_ms are u32 - a value past 65535 survives (spells.md 4.41)");
		hb::shared::net::ground_field_vanished vanished;
		vanished.field_cell_id = ground_field_cell_id_base + 5;
		vanished.reason = static_cast<std::uint8_t>(game::field_vanish_reason::left_area);
		const std::optional<hb::shared::net::ground_field_vanished> vanish_trip =
			hb::shared::net::ground_field_vanished::deserialize(vanished.serialize());
		check(vanish_trip.has_value() && vanish_trip->field_cell_id == vanished.field_cell_id &&
		          vanish_trip->reason == static_cast<std::uint8_t>(game::field_vanish_reason::left_area),
		      "field wire: ground_field_vanished carries its REASON - the field an item's vanish never needed");

		// --- A PLACED FIELD BURNS ITS OWN CASTER, SAFE ATTACK MODE OR NOT (user rule, 2026-09-07) ---
		//
		// THE HEADLINE CHECK IS THE FIRST ONE, and it is the one worth writing the rest around: an offensive
		// field, released with SAFE ATTACK ON, still strikes the caster standing in it. That is the exact
		// combination that used to skip - and the failure is a player standing unharmed in their own fire,
		// which looks identical to the rule never having been written.
		//
		// The three that follow are the promise NOT to have broken anything: safe attack still governs who
		// ELSE a field may strike, so the change is one victim wide. Without them "make fields fair" reads as
		// licence to strip the gate entirely, which would set allies on fire and brand their killer.
		constexpr bool offensive = true;
		constexpr bool support = false;
		constexpr bool safe_on = true;
		constexpr bool safe_off = false;
		constexpr bool friendly_ok = true;
		constexpr bool friendly_no = false;
		constexpr bool is_caster = true;
		constexpr bool not_caster = false;
		check(field_tick_may_strike(offensive, safe_on, friendly_no, is_caster,
		                            game::attack_permission::allowed),
		      "field caster: an offensive field strikes ITS OWN CASTER with safe attack ON - a placed field is "
		      "not an attack the player is making, so their attack mode does not reach it");
		// AND THE TRAP UNDER IT. Deleting the caster branch as a "simplification" does not restore the old
		// behaviour, it restores the EXEMPTION by another road: a player is same-faction with themselves, so
		// attack_permission_of hands back needs_force, which safe attack then refuses. Pinned by driving the
		// caster case with the verdict they would in fact receive.
		check(field_tick_may_strike(offensive, safe_on, friendly_no, is_caster,
		                            game::attack_permission::needs_force),
		      "field caster: the caster is struck even when their own permission verdict would be needs_force "
		      "- the caster branch is what makes that unreachable, and it is not redundant");
		check(!field_tick_may_strike(offensive, safe_on, friendly_no, not_caster,
		                            game::attack_permission::needs_force),
		      "field bystander: safe attack STILL protects a protectable third party - the rule moved one "
		      "victim, not the whole gate");
		check(field_tick_may_strike(offensive, safe_off, friendly_ok, not_caster,
		                            game::attack_permission::needs_force),
		      "field bystander: safe attack OFF plus can_target_friendly still lands on a protectable target");
		check(!field_tick_may_strike(offensive, safe_off, friendly_ok, not_caster,
		                            game::attack_permission::forbidden),
		      "field bystander: `forbidden` is refused whatever the mode says - it was never the player's to "
		      "decide");
		check(field_tick_may_strike(support, safe_on, friendly_no, not_caster,
		                            game::attack_permission::forbidden),
		      "field support: a NON-offensive field asks nobody - it reaches whoever stands on it");

		// --- THE SAFE-MODE CAST GATE IS KEYED ON THE OUTCOME KIND, NOT ON A LIST OF SPELLS (gate 7b) ---
		//
		// The failure this pins is the one that arrives LATER: the seventh field spell, authored by someone
		// who never read this file, being castable in safe mode because the gate was a name list. Driven
		// through the real predicate so a rewrite into "is this one of the six" fails here rather than in a
		// play session six months from now.
		spell_definition plain_spell;
		spell_outcome_def damage_row;
		damage_row.kind = static_cast<int>(game::outcome_kind::damage);
		plain_spell.outcomes.push_back(damage_row);
		check(!spell_places_a_field(plain_spell),
		      "safe-mode gate: an ordinary damage spell places no field, so safe attack mode never refuses it");
		spell_definition field_spell = plain_spell;
		spell_outcome_def placement_row;
		placement_row.kind = static_cast<int>(game::outcome_kind::place_field);
		field_spell.outcomes.push_back(placement_row);
		check(spell_places_a_field(field_spell),
		      "safe-mode gate: ONE place_field row anywhere in the set makes it a field spell - a spell that "
		      "burns on impact AND leaves a fire is still refused in safe mode");
		check(!spell_places_a_field(spell_definition{}),
		      "safe-mode gate: a spell with no outcomes at all places nothing and is never refused by it");

		return check.ok();
	}
#endif

	int world_runtime::roll_outcome_magnitude(const spell_outcome_def& outcome, const stat_block& caster)
	{
		// THE DICE, THEN THE SHARED FORMULA. The range is rolled here because the dice are the server's alone;
		// everything after the roll - the stat, the floor, the rate, the rounding and the bonus, in that order - is
		// hb::shared::game::scaled_magnitude, the function a client's tooltip computes its band with (spells.md
		// 4.74). This body used to hold that arithmetic itself, which is exactly how a tooltip and a roll come to
		// disagree. Seeded to reproduce the 1999 MAG/3.3 percent exactly, so no 1999 constant is read at runtime.
		return scaled_outcome_roll(outcome, caster, m_roll.range(outcome.magnitude_min, outcome.magnitude_max));
	}

	hb::shared::game::magnitude_band world_runtime::magnitude_band_of(const spell_outcome_def& outcome)
	{
		hb::shared::game::magnitude_band band;
		band.magnitude_min = outcome.magnitude_min;
		band.magnitude_max = outcome.magnitude_max;
		band.magnitude_bonus = outcome.magnitude_bonus;
		band.scale_stat = static_cast<hb::shared::game::stat_code>(outcome.scale_stat);
		band.scale_floor = outcome.scale_floor;
		band.scale_percent_per = outcome.scale_percent_per;
		return band;
	}

	int world_runtime::scaled_outcome_roll(const spell_outcome_def& outcome, const stat_block& caster, int rolled)
	{
		namespace game = hb::shared::game;

		// THE CASTER'S STATS AS THE WIRE LAYS THEM OUT, so the stat picked here is the stat a client's tooltip picks
		// from the array it was sent: one layout (primary_stats_of), one pick (primary_stat_of), one formula.
		const game::magnitude_band band = magnitude_band_of(outcome);
		const std::array<int, game::primary_stat_count> stats = primary_stats_of(caster);
		return game::scaled_magnitude(rolled, band, game::primary_stat_of(band.scale_stat, stats));
	}

	world_runtime::client_session* world_runtime::player_at(const std::string& map_name, int x, int y)
	{
		for (client_session& session : m_clients)
		{
			if (session.entered && !session.dead && session.map_name == map_name &&
			    session.entity.tile_x() == x && session.entity.tile_y() == y)
			{
				return &session;
			}
		}
		return nullptr;
	}

	npc* world_runtime::npc_at(const std::string& map_name, int x, int y)
	{
		for (npc& subject : m_npcs)
		{
			if (!subject.dead && subject.map_name == map_name && subject.entity.tile_x() == x &&
			    subject.entity.tile_y() == y)
			{
				return &subject;
			}
		}
		return nullptr;
	}

	void world_runtime::broadcast_spell_hit(const hb::shared::net::spell_hit& event)
	{
		const hb::shared::net::message packed = event.serialize();
		for (client_session& observer : m_clients)
		{
			if (!observer.entered)
			{
				continue;
			}
			const std::uint32_t self = observer.entity.id();
			// the union of "knows the caster" and "knows the target", plus those two themselves - neither
			// appears in its own known_ids. A geometric test could address an observer within range of the
			// target tile but not of the caster, handing it an event naming an entity it was never told about.
			if (self == event.caster_id || self == event.target_id ||
			    known_contains(observer.known_ids, event.caster_id) ||
			    known_contains(observer.known_ids, event.target_id))
			{
				observer.conn.queue_message(packed);
			}
		}
	}

	void world_runtime::announce_resisted(std::uint32_t cast_id, std::uint32_t caster_id,
	                                      std::uint32_t target_id, int spell_id, int element, bool direct)
	{
		// --- *"But it should say resisted"* (the user, 2026-09-08) ---
		//
		// The per-target chance roll is shared by every outcome kind, but until now only `damage` reached a
		// spell_hit - so a resisted Scan wrote one line in the server log and put NOTHING on any screen. The
		// user cast Scan twice, resisted twice, and could not tell a working spell from a broken one. That is
		// the fourth silent failure found in a day, and the shape of the fix is the same every time: the
		// mechanic was working and had no way to say so.
		//
		// NO NEW VOCABULARY. spell_hit_result::resisted already exists, already rides the wire and is already
		// drawn by the client as a word over the target's head. A scan-specific message or a new notice code
		// would have been a second channel saying what this one already says.
		announce_no_payload(hb::shared::game::spell_hit_result::resisted, cast_id, caster_id, target_id, spell_id,
		                    element, direct);
	}

	void world_runtime::announce_immune(std::uint32_t cast_id, std::uint32_t caster_id, std::uint32_t target_id,
	                                    int spell_id, int element, bool direct)
	{
		// --- *"If I have Absolute Magic Protection, the cloud should not apply poison"* (user, 2026-09-08) ---
		//
		// THE WORD MATTERS AS MUCH AS THE MECHANIC. A rider stopped by a ward is not a rider the victim got
		// lucky against, and announce_resisted would have told them it was - inviting them to stand there and
		// try again at the one thing that cannot change. `immune` is the word the DAMAGE outcome has drawn for
		// this exact victim state since the aura wave, so using it here means the client says the same word for
		// the same reason on both ordinals of one cloud tick rather than two words for one cause.
		announce_no_payload(hb::shared::game::spell_hit_result::immune, cast_id, caster_id, target_id, spell_id,
		                    element, direct);
	}

	void world_runtime::announce_no_payload(hb::shared::game::spell_hit_result result, std::uint32_t cast_id,
	                                        std::uint32_t caster_id, std::uint32_t target_id, int spell_id,
	                                        int element, bool direct)
	{
		hb::shared::net::spell_hit hit;
		hit.cast_id = cast_id;
		hit.caster_id = caster_id;
		hit.target_id = target_id;
		hit.spell_id = static_cast<std::uint16_t>(spell_id);
		hit.element = static_cast<std::uint8_t>(element);
		hit.result = static_cast<std::uint8_t>(result);
		// NOTHING WAS APPLIED AND NOTHING DIED, and both are stated rather than left at a default that happens
		// to be right: a resist and an immunity are both the ABSENCE of the payload, not a payload of zero, and
		// the client draws the word instead of the figure precisely because there is no figure.
		hit.amount = 0;
		hit.killed = 0;
		hit.splash = direct ? 0 : 1;
		broadcast_spell_hit(hit);
	}

	void world_runtime::resolve_spell_cast(client_session& session, const spell_definition& spell, double now)
	{
		namespace game = hb::shared::game;

		const std::uint32_t cast_id = session.cast_id;
		const std::uint32_t caster_id = session.entity.id();
		int aim_x = session.cast_tile_x;
		int aim_y = session.cast_tile_y;

		// retarget_each_tick: the target set is resolved FRESH at resolution, never captured at cast and
		// replayed - walking into a blizzard hurts and walking out saves you (spells.md 4.4). For an entity
		// target that means re-reading where it stands NOW; a target that died or logged out during the
		// wind-up leaves the aim on the tile it was last seen on, which is the honest answer.
		//
		// --- THE ONE-TILE TOLERANCE (spells.md 4.56), REPLACING AN UNBOUNDED CHASE ---
		//
		// This re-read used to take the target's current tile WHEREVER IT WAS, with no bound at all: a target
		// who ran ten tiles during a 1280 ms wind-up dragged the aim ten tiles after them, and - since the range
		// gate runs at RELEASE and nothing re-checked it here - dragged it clean past cast_range_tiles as well.
		// A resolution-time retarget has never re-checked the range, so a MOVING target already extends a
		// caster's reach today; that is a bug this bound closes, not a new restriction being invented.
		//
		// The rule, and it is by IDENTITY rather than occupancy - another entity standing on the named tile does
		// not satisfy it:
		//
		//   the named entity is ON the named tile   -> use the named tile (nothing moved)
		//   it is on a neighbour (Chebyshev <= 1)   -> use its NEW tile, provided that tile is still in range
		//   anything further, or gone               -> fall back to the named tile
		//
		// The fallback is deliberately never a refusal. The cast is paid for and the aim was legal when it was
		// given; a target who outran the tolerance leaves the spell on the ground the player pointed at, which
		// is exactly what "it is a tolerance, not a chase" means from the target's side.
		std::string aim_note;
		if (spell.retarget_each_tick && session.cast_target_id != 0)
		{
			int moved_x = 0;
			int moved_y = 0;
			bool alive = false;
			if (const npc* moved = find_npc(session.cast_target_id); moved != nullptr && !moved->dead)
			{
				moved_x = moved->entity.tile_x();
				moved_y = moved->entity.tile_y();
				alive = true;
			}
			else if (const client_session* other = find_session(session.cast_target_id);
			         other != nullptr && other->entered && !other->dead)
			{
				moved_x = other->entity.tile_x();
				moved_y = other->entity.tile_y();
				alive = true;
			}
			if (!alive)
			{
				aim_note = std::format(" | target {} gone, aim held", session.cast_target_id);
			}
			else
			{
				// THE DECISION is resolve_aim_tolerance's; the two distances are recomputed here for the RECORD
				// only, because a record that says "the aim was held" without saying how far the target had gone
				// answers nothing. Both are Chebyshev, the metric every other distance on the cast path uses, so
				// a diagonal step is one tile here exactly as it is to the range gate.
				const int drift = game::chebyshev_distance(moved_x, moved_y, aim_x, aim_y);
				const int reach = game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(),
				                                           moved_x, moved_y);
				switch (resolve_aim_tolerance(aim_x, aim_y, moved_x, moved_y, session.entity.tile_x(),
				                              session.entity.tile_y(), spell.cast_range_tiles))
				{
				case aim_tolerance_result::on_aim:
					// the common case, and it is worth saying out loud: the record must be able to distinguish
					// "did not move" from "the tolerance never ran".
					aim_note = std::format(" | target {} still on the aim", session.cast_target_id);
					break;
				case aim_tolerance_result::beyond_tolerance:
					aim_note =
						std::format(" | target {} drifted {} tiles to ({},{}) - past the {}-tile tolerance, aim held",
					                session.cast_target_id, drift, moved_x, moved_y, spell_target_tolerance_tiles);
					break;
				case aim_tolerance_result::beyond_range:
					aim_note =
						std::format(" | target {} moved to ({},{}), {} tiles out - beyond range {}, aim held",
					                session.cast_target_id, moved_x, moved_y, reach, spell.cast_range_tiles);
					break;
				case aim_tolerance_result::moved:
					aim_note =
						std::format(" | TOLERANCE moved the aim {} tile to target {} at ({},{}) from ({},{})", drift,
					                session.cast_target_id, moved_x, moved_y, aim_x, aim_y);
					aim_x = moved_x;
					aim_y = moved_y;
					break;
				}
			}
		}

		// MANA is spent HERE, at the point equivalent to the original's MAGIC_NOEFFECT label: a cast that
		// finds no valid target still costs mana, but one that fizzled the roll or failed a gate cost nothing
		// (that branch returned before this function was reached). spell_system.md 8.4.
		//
		// ONCE, AT THE START, AND NEVER PER BEAT. 4.4a moved WHEN a beat lands, not what a cast costs: the cast
		// is one act and the beats are how it arrives, so the cost and the cooldown are still paid at the
		// moment it fires - even for a schedule whose last beat is a second away, and even if the caster logs
		// out before it finishes.
		session.current_mp = std::max(0, session.current_mp - spell.mana_cost);
		send_player_vitals(session);
		if (spell.cooldown_ms > 0)
		{
			session.spell_cooldown_until[spell.id] =
				now + static_cast<double>(spell.cooldown_ms) / milliseconds_per_second;
		}

		// THE SCHEDULE, not the outcome. Nothing below applies anything: the footprint is decomposed into one
		// application per (outcome, tile) and each is stamped with the SAME offset the wire beat carries, so
		// the damage arrives with the picture instead of a second ahead of it (spells.md 4.4a). The pending
		// cast is deliberately self-contained - a copy of the spell, a snapshot of the caster's stats and
		// identity, its own map name - because every one of those can change or vanish inside the second the
		// beats take to land.
		pending_cast pending;
		pending.cast_id = cast_id;
		pending.caster_id = caster_id;
		pending.map_name = session.map_name;
		pending.spell = spell;
		pending.caster_stats = session.stats;
		pending.caster_identity = game::identity_of_player(session.entity);
		// SNAPSHOT, for exactly the reason caster_identity is one: a decision that governs who a cast may
		// strike must not change under the cast. The player is free to toggle safe mode while the beats are in
		// the air; the beats keep the mode the release was made under (spells.md 4.58).
		pending.safe_attack = session.cast_safe_attack;
		pending.aim_x = aim_x;
		pending.aim_y = aim_y;
		pending.started_at = now;

		// retarget_each_tick = 0 LOCKS THE BEATS TOO, and the lock is expressed as "every application is due at
		// offset 0" rather than as a second code path (spells.md 4.4a - a beat is the finer unit INSIDE a tick,
		// so a spell that says "capture the target set at cast" cannot coherently re-read it per beat). The
		// consequence is that flipping the column reproduces, byte for byte, the single instant resolution that
		// shipped before this existed: the same order, the same caps, the same occupants. The WIRE beat keeps
		// its real offset either way - that number is the visual's pacing and has nothing to do with when the
		// server resolves.
		const bool locked = !spell.retarget_each_tick;

		std::vector<hb::shared::game::tile_coord> tiles;
		// WHAT EACH TILE IN `tiles` CARRIES BESIDES ITS POSITION, one entry per entry, same subscript. It
		// exists because a flattened footprint can no longer answer two questions on its own: WHEN a tile is
		// due and whose hit budget it spends (the stagger made an offset a property of the STRIKE as well as
		// of the tile), and whether it is the outcome's IMPACT tile or one of the tiles splashed around one.
		// Filled by whichever collector produced the tiles, so the sweep never has to ask which branch ran.
		std::vector<tile_source> tile_sources;
		// A MULTI-STRIKE outcome's rolled strike points (spells.md 4.48), hoisted beside `tiles` so both are
		// reused across the outcome loop rather than reallocated per outcome. Empty for every single-strike
		// outcome, which is every row the four spells of 4.49 do not touch.
		std::vector<strike_point> strikes;
		std::vector<hb::shared::net::spell_beat> beats;
		// pack_tile_key'd tiles, so one DRAWN tile contributes one beat no matter how many outcomes reach it
		// or in which mode they reach it.
		std::unordered_set<std::uint32_t> beat_tiles;
		// WHO IS STANDING ON EACH TILE OF THE FOOTPRINT, packed tile -> entity id (0 = nobody), looked up once
		// per distinct in-bounds tile whether that tile is drawn or not. It feeds two things: the beat's anchor
		// when the tile IS drawn, and pending.anchored - the record's "everyone the instant resolution this
		// replaced could ever have struck" - either way. Driving anchored off the BEATS instead would make an
		// undrawn outcome's every victim log as WALKED-IN, since no beat ever named them (spells.md 4.42 is a
		// presentation flag, and the walk-in/walk-out record is about the DAMAGE footprint).
		std::unordered_map<std::uint32_t, std::uint32_t> tile_anchors;
		// a footprint near a map edge legitimately runs off it - the corridor and the area are rectangles, not
		// clipped shapes - so every tile is bounds-checked before it becomes a beat or an application. Sending an
		// off-map beat would draw a visual at a clamped (0, y) tile, which is not where the spell landed.
		const hb::shared::game::map_data* cast_map = m_maps.map_of(session.map_name);

		// --- THE RESOLUTION RECORD (debug output only; nothing below changes what a resolution DOES) ---
		//
		// Every `continue` in the loop that follows was silent, and so was every hit: a cast that drew a storm
		// over a creature and took nothing off it had NO answer anywhere in the log, so "why did that not take
		// damage" could only be guessed at. These accumulators answer it from the log alone.
		//
		// One cast is still ONE record, but it is now emitted when the LAST beat lands rather than here, since
		// that is the first moment the victims are all known. The tile sweep is summarised into counts - a
		// 60-tile corridor is a number, not 60 lines - and only the victims are spelled out, each naming the
		// outcome that found it, the beat offset it was struck on, how much of it was on the tile, and the
		// reason it was skipped or the damage it took.
		std::string outcome_notes;
		int tiles_collected = 0;
		int tiles_off_map = 0;
		bool beats_truncated = false;
		// set when a tile's ramped offset hit the u16 ceiling - see the clamp in the tile loop for why a
		// flattened far end has to be readable off the record instead of being inferred from equal offsets.
		bool offsets_clamped = false;

		// --- THE THREE THINGS A TILE IS WORTH, each written ONCE ---
		//
		// Lifted out of the sweep because `single_at_aim` (spells.md 4.42) now needs all three for a tile that
		// may not be in the footprint at all, and a second hand-written copy of any of them is a place the
		// picture and the damage can drift apart. In particular the OFFSET has to stay one expression: the
		// same number becomes the wire beat's offset_ms and the scheduled_application's deadline, and that
		// identity is the whole of 4.4a.

		// WHEN a tile is due, as a function of the tile ALONE - so every application on one tile shares one
		// offset whichever outcome contributed it, and a stable sort leaves a tile's applications in ordinal
		// order. The cadence is the spell's own (spells.beat_step_ms, 4.45), ramped by Chebyshev distance from
		// the CASTER, which is the only ordering that makes a storm sweep outward no matter which outcome
		// contributed the tile.
		//
		// The ceiling is the wire field's, and it clamps BOTH consumers together - so even a nonsense cadence
		// degrades to a flat far end rather than to a lie. It is said out loud in the record rather than left
		// to be inferred, because past the ceiling two tiles at different distances collapse onto one offset
		// and a schedule that reads as authored is not the one that ran.
		//
		// SINCE 2026-09-07 IT IS NO LONGER A FUNCTION OF THE TILE ALONE, and that is the whole of the stagger
		// reversal: a multi-strike outcome passes the strike's roll index, and `roll * strike_step_ms` is added
		// to the ramp (spell_outcome_def::strike_step_ms for why the derived stagger was not enough). Every
		// other caller passes roll 0 and gets exactly the old number, so nothing that is not a volley moves.
		auto beat_offset_of_tile = [&](int tile_x, int tile_y, int roll_index = 0, int strike_step_ms = 0)
		{
			const int reach =
				game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(), tile_x, tile_y);
			const int ramped_ms = reach * spell.beat_step_ms;
			return strike_beat_offset_ms(ramped_ms, roll_index, strike_step_ms, offsets_clamped);
		};

		// WHO is standing here AT THE RESOLVE. This is a beat's ANCHOR, never a hit list (spells.md 4.32):
		// whoever's destination tile this is right now, whether or not any outcome goes on to affect them. It
		// is deliberately NOT re-read when the beat lands - the client uses it to place a flinch and a number
		// onto a beat, and a schedule it can only receive once cannot name someone who has not arrived yet.
		//
		// Cached per distinct tile because two outcomes sharing a tile must not disagree about who was on it.
		// It does NOT touch pending.anchored: that set is the DAMAGE footprint's record, so it is filled by
		// the footprint sweep alone. A `single_at_aim` beat may legitimately land on a tile no outcome damages
		// (an area_around_caster set to draw once, say), and putting that bystander in `anchored` would make
		// the retirement line report them as having walked OUT of a spell that never reached them.
		auto occupant_of_tile = [&](std::uint32_t packed, int tile_x, int tile_y) -> std::uint32_t
		{
			if (const auto cached = tile_anchors.find(packed); cached != tile_anchors.end())
			{
				return cached->second;
			}
			const client_session* anchor_player = player_at(session.map_name, tile_x, tile_y);
			const npc* anchor_npc =
				anchor_player == nullptr ? npc_at(session.map_name, tile_x, tile_y) : nullptr;
			const std::uint32_t anchor_id = anchor_player != nullptr ? anchor_player->entity.id()
			                                : anchor_npc != nullptr  ? anchor_npc->entity.id()
			                                                         : 0;
			tile_anchors.emplace(packed, anchor_id);
			return anchor_id;
		};

		// THE ONLY PLACE A BEAT IS PUSHED, which is what makes the de-duplication a property of the CAST
		// rather than of one loop. Both drawing modes go through it, so a tile drawn by any visible outcome is
		// drawn exactly once and the two modes cannot disagree about the cap.
		//
		// THE SHARED SET IS THE POINT, not a compromise. When a `single_at_aim` outcome claims the aim tile and
		// a later `per_tile` outcome also covers it, the second one skips that ONE tile and draws all its
		// others - and nothing is lost, because a beat is a pure function of its tile (same offset, same
		// anchor, same variant) so the two would have been byte-identical. Exempting mode 2 from the set would
		// re-introduce the exact duplicate-gust the mode exists to remove; letting mode 2 have its own set
		// would draw the aim twice on any mixed set. Neither mode can suppress the other's OTHER tiles,
		// because the unit of suppression is a tile, never an outcome.
		//
		// The insert runs BEFORE the cap test so a tile the cap turned away is distinguishable from one that
		// was simply a repeat - a truncated beat list means the visual and the damage describe different
		// footprints, which was previously an invisible candidate cause. The cap bounds the VISUAL only.
		//
		// THE CAP IS THE ONLY THING THIS INNER HALF ENFORCES. De-duplication is the caller's question, because
		// since 2026-09-07 the two paths answer it differently and the difference is the point (see
		// emit_strike_beat).
		auto push_beat = [&](int tile_x, int tile_y, int offset_ms, std::uint32_t anchor_id)
		{
			if (beats.size() >= hb::shared::net::max_spell_beats)
			{
				beats_truncated = true;
				return;
			}
			hb::shared::net::spell_beat beat;
			beat.tile_x = static_cast<std::uint16_t>(tile_x);
			beat.tile_y = static_cast<std::uint16_t>(tile_y);
			beat.offset_ms = static_cast<std::uint16_t>(offset_ms);
			beat.variant = 0;
			beat.target_id = anchor_id;
			beats.push_back(beat);
		};
		auto emit_beat_on_tile = [&](std::uint32_t packed, int tile_x, int tile_y, int offset_ms,
		                             std::uint32_t anchor_id)
		{
			if (!beat_tiles.insert(packed).second)
			{
				return; // already drawn by an earlier outcome, in either mode
			}
			push_beat(tile_x, tile_y, offset_ms, anchor_id);
		};

		// --- A STRIKE'S BEAT, AND IT IS DELIBERATELY NOT DE-DUPLICATED (PM, 2026-09-07) ---
		//
		// THE STRIKE COUNT THE DATA AUTHORS IS THE SPRITE COUNT THE PLAYER SEES. That is the rule the whole
		// multi-strike feature exists to keep, and the shared tile set broke it: the user seeded Energy Strike
		// for 5 strikes over a 3x3 and counted 4 on screen. That is not a fault, it is arithmetic - 5 uniform
		// draws from 9 tiles cover 9 x (1 - (8/9)^5) = 4.06 distinct tiles on average - so the picture was
		// short by one about as often as not, and at the 8 strikes the ice spells are being seeded with it
		// would be short every single time.
		//
		// THE REASONING THAT JUSTIFIED THE DE-DUPLICATION HAS EXPIRED, which is why this is a new lambda
		// rather than a flag on the old one. It was sound: "a beat is a pure function of its tile (same
		// offset, same anchor, same variant) so the second would be byte-identical". With strike_step_ms that
		// sentence is false - two strikes on one tile now carry DIFFERENT offsets, because they were thrown at
		// different moments - so they are two distinct beats and both belong on the wire.
		//
		// IT NEITHER READS NOR CLAIMS `beat_tiles`, in both directions on purpose. Reading it would let an
		// earlier outcome's beat silently eat a strike and put the sprite count back below the strike count.
		// Claiming it would let a volley suppress a later per_tile outcome's beat on that tile - and that beat
		// is at the plain ramp offset, which a staggered strike no longer stands in for. The volley is simply
		// outside the tile de-duplication; every non-multi-strike path keeps it exactly as it was.
		auto emit_strike_beat = [&](int tile_x, int tile_y, int offset_ms, std::uint32_t anchor_id)
		{ push_beat(tile_x, tile_y, offset_ms, anchor_id); };

		// --- THE WEIGHTED PICK-ONE (spell_outcomes.roll_group / roll_weight) ---
		//
		// A non-zero roll_group is ONE outcome chosen from its members, not a chance per member: Create Food
		// grants Meat OR Bread, never both and never neither. The pick is resolved HERE, once per cast, before
		// a single tile is collected - not per tile and not per beat, both of which would re-roll a decision the
		// cast is supposed to have made once and could hand a player two loaves from one casting.
		//
		// A LOSER IS NOT SCHEDULED AT ALL, which is why this sits ahead of the loop rather than inside
		// apply_spell_beat: a skip at application time would still have contributed the loser's tiles to the
		// beat schedule, so the client would draw a visual for an outcome that never happens. The footprint the
		// observers see is the footprint that resolves.
		//
		// roll_weight 0 is legal (the CHECK allows it) and means "never picked". A group whose weights are all 0
		// picks nothing and every member is skipped; spell_service names that fault at boot, so it is loud
		// rather than silent.
		std::unordered_map<int, int> group_winner; // roll_group -> the winning spell_outcomes.id
		{
			std::map<int, int> group_weight; // ordered, so the log line reads in group order
			for (const spell_outcome_def& outcome : spell.outcomes)
			{
				if (outcome.roll_group != 0)
				{
					group_weight[outcome.roll_group] += std::max(0, outcome.roll_weight);
				}
			}
			for (const auto& [group, total] : group_weight)
			{
				if (total <= 0)
				{
					continue; // no member can be picked; every one of them is skipped below
				}
				// the TICKET is the only random part, which is why the walk itself is a pure function: the
				// self-test drives every ticket value a group can produce and checks the boundaries exactly,
				// so a skewed pick is caught rather than being mistaken for a run of bad luck.
				const int winner = pick_roll_group_winner(spell.outcomes, group, m_roll.range(1, total));
				if (winner != 0)
				{
					group_winner[group] = winner;
				}
			}
		}

		for (std::size_t outcome_index = 0; outcome_index < spell.outcomes.size(); ++outcome_index)
		{
			const spell_outcome_def& outcome = spell.outcomes[outcome_index];
			if (outcome.roll_group != 0)
			{
				const auto winner = group_winner.find(outcome.roll_group);
				if (winner == group_winner.end() || winner->second != outcome.id)
				{
					if (!outcome_notes.empty())
					{
						outcome_notes += ", ";
					}
					outcome_notes += std::format("o{} {} NOT PICKED (group {})", outcome.ordinal,
					                             outcome_kind_name(outcome.kind), outcome.roll_group);
					continue;
				}
			}
			// --- PLACE A PERSISTENT GROUND FIELD (.claude/design/plans/ground_fields.md) ---
			//
			// HANDLED HERE AND THEN SKIPPED ENTIRELY, above the footprint collection, and that placement is the
			// whole design of the outcome:
			//
			//   IT COLLECTS NO TILES, so it schedules no applications - a field is not a thing that lands on
			//   whoever is standing there at the resolve. It is an object left behind, and it acts on whoever
			//   is standing there a second later, and a second after that.
			//   IT EMITS NO BEATS, because THE CELLS ARE THE PICTURE. Each cell streams to observers as its own
			//   ground_field_appeared, which is a live object with a lifetime, where a beat is a one-shot
			//   render event that a player walking into view ten seconds later would never receive. The
			//   placement row is seeded emits_beats 0 to say so, and this `continue` is what makes that true
			//   rather than merely authored.
			//
			// AND THAT IS WHY spell_cast_resolved SHIPS ITS FIRST EMPTY BEAT VECTOR HERE. A spell whose only
			// outcome is a place_field collects nothing, draws nothing, and broadcasts a resolve carrying zero
			// beats. push_beat's cap is `beats.size() >= max_spell_beats`, which is false at 0, and the writer
			// serializes a 0 count - both are exercised by self_test_ground_field_rules rather than assumed.
			if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::place_field)
			{
				// THE RETURN IS DELIBERATELY NOT BRANCHED ON, and that IS the rule (ground_fields.md 9): a
				// zero-cell placement sends NO action_notice. Every gate the CAST has already passed - the aim
				// was in range, the tile was legal, permission was granted - so a refusal arriving after the
				// wind-up finished reads to the player as a bug rather than as a rule. The mana is spent and
				// the cast does nothing, exactly as in 1999; place_ground_field logs it at info and puts the
				// per-gate counts in the note below, so it stays answerable from the log.
				std::string field_note;
				place_ground_field(session, spell, outcome, aim_x, aim_y, cast_id, now, field_note);
				if (!outcome_notes.empty())
				{
					outcome_notes += ", ";
				}
				outcome_notes += std::format("o{} place_field{}", outcome.ordinal, field_note);
				continue;
			}

			// --- MULTI-STRIKE: N STRIKES SCATTERED IN A SQUARE, EACH SPLASHING (spells.md 4.48) ---
			//
			// THE ROLL HAPPENS HERE AND ONLY HERE, once per outcome per cast, and the list it fills is the sole
			// source for BOTH the beats emitted below and the applications scheduled at the bottom of the loop.
			// That identity is the same one 4.4a protects one level up - a second roll for the picture would
			// draw the volley in tiles the damage never touched, and it is the single most likely way this
			// feature goes wrong, so there is deliberately no second call site to get out of step.
			//
			// A SINGLE-STRIKE OUTCOME DOES NOT ENTER THIS PATH AT ALL. That is the acceptance test for the
			// whole change stated as code: strike_count 1 with scatter_radius 0 is every row written before the
			// columns existed, is_multi_strike says no, and the branch below is collect_outcome_tiles exactly
			// as it has always been - not a re-derivation of it that happens to agree.
			const bool multi_strike = is_multi_strike(outcome);
			strikes.clear();
			int strikes_off_map = 0;
			tiles.clear();
			tile_sources.clear();
			if (multi_strike)
			{
				roll_strike_points(session, outcome, aim_x, aim_y, cast_map, strikes, strikes_off_map);
				collect_strike_footprint(strikes, outcome.radius,
				                         multi_strike_anchor(session, outcome, aim_x, aim_y),
				                         outcome.scatter_radius, tiles, tile_sources);
			}
			else
			{
				// A NON-MULTI-STRIKE OUTCOME IS ONE STRIKE, roll 0 - which collect_outcome_tiles now fills
				// itself rather than being back-filled here, because the OTHER half of a tile_source is the
				// direct/splash answer and only the collector still knows it. That is also the honest reading
				// for the hit cap: an outcome that throws nothing separable threw one thing
				// (spells.max_hits_per_target_per_strike).
				collect_outcome_tiles(session, spell, outcome, aim_x, aim_y, tiles, tile_sources);
			}
			tiles_collected += static_cast<int>(tiles.size());
			// HOW MANY OF THEM ARE IMPACT TILES, counted for the record alone (below). It is the one number
			// that says the direct/splash split actually happened on this cast: "9 tiles, 9 direct" on a
			// radius-1 outcome is the split silently not applying, and it looks identical to a correct cast
			// from anywhere else in the log.
			const auto direct_tiles = std::count_if(tile_sources.begin(), tile_sources.end(),
			                                        [](const tile_source& source) { return source.direct; });

			// --- THE BEATS THIS OUTCOME DRAWS, AHEAD OF THE TILE SWEEP ---
			//
			// Two of the three shapes emit their beats from OUTSIDE the sweep, and for one reason: these are
			// the beats the outcome exists to draw, so they must not be the ones the beat cap turns away after
			// a wide `per_tile` outcome has already filled the list. The third shape (per_tile, single-strike)
			// draws in the sweep itself, one beat per damaged tile, which is the historical behaviour.
			std::string aim_beat_note(beat_mode_note(outcome.beat_mode));
			if (multi_strike)
			{
				// --- ONE BEAT PER STRIKE (PM, 2026-09-07; spells.md 4.48) ---
				//
				// The strikes ARE the picture, so the count the table authors is the count the player sees:
				// N strikes, N sprites, at the tiles the damage is about to land on. Not one beat per damaged
				// tile - that would draw each splash square as a field of little impacts and lose the volley -
				// and not one beat at the aim, which is a point the volley deliberately scattered away from.
				//
				// AHEAD OF THE TILE SWEEP for the same reason mode 2 is: these are the beats this outcome
				// exists to draw, and they must not be the ones the cap turns away after a wide earlier
				// outcome has filled the list.
				//
				// THE STAGGER IS AUTHORED, NOT DERIVED (spell_outcomes.strike_step_ms; reversed 2026-09-07).
				// It was derived from the distance ramp, which was cheap and wrong: inside a 5x5 the Chebyshev
				// reach differs by at most 2 tiles - about 80 ms at the seeded beat_step_ms of 40 - and the
				// user read that as simultaneous. Strike i is now due at its tile's ramp PLUS i * the authored
				// step, and the two terms go through one expression so the damage deadline moves with the beat.
				//
				// MODE 0 STILL MEANS DRAW NOTHING: an invisible outcome stays invisible however many strikes
				// it resolves. MODE 2 IS MEANINGLESS HERE - "one beat at the aim" cannot describe a volley
				// that is not at the aim - so the strike beats win and the record says the mode was ignored,
				// rather than silently collapsing the picture back to the point 4.48 exists to spread.
				//
				// MODE 3 IS ALREADY WHAT THIS BRANCH DOES, which is why it gets no note and no special case.
				// collect_strike_footprint marks each strike's own tile direct and its splash square splash,
				// so "one beat per impact tile" and "one beat per strike" name the same beats - a volley is a
				// set of single things travelling, which is exactly what the mode means. It is stated here
				// only so a reader does not go looking for the branch that handles it.
				std::string_view drawn_note = " UNDRAWN";
				if (outcome.beat_mode != beat_mode_none && cast_map != nullptr)
				{
					for (const strike_point& strike : strikes)
					{
						// ONE BEAT PER STRIKE, INCLUDING TWO ON ONE TILE. emit_strike_beat is outside the tile
						// de-duplication entirely (see its comment): two strikes that rolled the same tile were
						// byte-identical beats while the offset was a pure function of the tile, and with the
						// stagger they are not - they are two throws that land at two different moments, and
						// the player counts two sprites because five strikes must look like five strikes.
						const std::uint32_t packed_strike = pack_tile_key(strike.tile.x, strike.tile.y);
						emit_strike_beat(strike.tile.x, strike.tile.y,
						                 beat_offset_of_tile(strike.tile.x, strike.tile.y, strike.roll_index,
						                                     outcome.strike_step_ms),
						                 occupant_of_tile(packed_strike, strike.tile.x, strike.tile.y));
					}
					drawn_note = outcome.beat_mode == beat_mode_single_at_aim
					                 ? " (emits_beats 2 IGNORED - a volley is not one beat at the aim)"
					                 : std::string_view();
				}
				// WHERE THE STRIKES LANDED, spelled out, because "why did that hit me three times" has to be
				// answerable from this one line: the count, the square they were drawn from, the splash each
				// carried, the damage box they were clipped into, and the tiles they actually took. Without the
				// list the overlap that stacked the damage is invisible and the only remaining explanation is a
				// bug in the caps.
				//
				// THE BOX IS PRINTED EVEN THOUGH IT IS DERIVED, because it is the number that answers "why did
				// that reach me two tiles out when the scatter is 0" - and since it is max(scatter, splash),
				// which of the two authored it is not obvious from either alone.
				aim_beat_note = std::format(" | {} strikes at {} scatter {} splash {} box {} step {} ms{}{}",
				                            strikes.size(), strike_list_note(strikes, outcome.strike_step_ms),
				                            outcome.scatter_radius, outcome.radius,
				                            strike_box_radius(outcome.scatter_radius, outcome.radius),
				                            outcome.strike_step_ms,
				                            strikes_off_map > 0
				                                ? std::format(" ({} off-map)", strikes_off_map)
				                                : std::string(),
				                            drawn_note);
			}
			else if (outcome.beat_mode == beat_mode_single_at_aim)
			{
				// --- MODE 2: ONE BEAT, AT THE AIM (spells.md 4.42) ---
				//
				// An AREA-ONLY spell whose art depicts a single event - one gust, one meteor, one quake - had
				// no way to say so. `per_tile` drew Chill Wind's two radius-2 boxes as 25 little gusts, and
				// mode 0 could not help: mode 0 only works when something ELSE in the set still draws, and an
				// area-only spell's box IS its only outcome, so switching it off draws nothing at all (user,
				// 2026-09-06).
				//
				// OUTSIDE THE TILE LOOP, and that placement is not cosmetic. The aim tile is not guaranteed to
				// be IN the footprint - area_around_caster and a corridor that stops short both miss it - so a
				// tile-loop `if (tile == aim)` would silently draw nothing for those shapes. Taking the aim
				// directly means the mode means the same thing for every outcome_target there is.
				//
				// SINGLE-STRIKE ONLY, now that it is an `else`: on a multi-strike outcome "one beat at the
				// aim" is a contradiction - the volley scattered away from the aim on purpose - so the branch
				// above claims it and says in the record that the mode was ignored (4.48).
				//
				// The aim is the RESOLVED aim - the same aim_x/aim_y the schedule below is built from and the
				// same pair spell_cast_resolved carries, after retarget_each_tick has read a moving target
				// down to where it stands now. It is never recomputed here; the picture and the damage have to
				// agree about where the spell landed.
				//
				// Bounds-checked exactly as a footprint tile is: an off-map aim draws nothing rather than a
				// beat the client would place at a clamped (0, y). An EMPTY in-bounds aim is not a special
				// case at all - anchor 0 is "nobody is standing here", the beat draws, and the cast
				// legitimately hurts no one.
				if (cast_map == nullptr || !cast_map->in_bounds(aim_x, aim_y))
				{
					aim_beat_note = " ONE-BEAT-AT-AIM (aim off-map, nothing drawn)";
				}
				else
				{
					const std::uint32_t packed_aim = pack_tile_key(aim_x, aim_y);
					const int aim_offset_ms = beat_offset_of_tile(aim_x, aim_y);
					const std::uint32_t aim_anchor_id = occupant_of_tile(packed_aim, aim_x, aim_y);
					// Read BEFORE the emit, because the two reasons this outcome may add no beat are not the
					// same fact and both read as a short beat list: the aim was already drawn by an earlier
					// outcome (fine - the picture is still exactly one beat there, which is the intent), or the
					// beat cap turned it away (not fine - the visual and the damage now disagree).
					const bool aim_already_drawn = beat_tiles.find(packed_aim) != beat_tiles.end();
					const std::size_t beats_before = beats.size();
					emit_beat_on_tile(packed_aim, aim_x, aim_y, aim_offset_ms, aim_anchor_id);
					if (aim_already_drawn)
					{
						aim_beat_note = " ONE-BEAT-AT-AIM (aim already drawn)";
					}
					else if (beats.size() == beats_before)
					{
						aim_beat_note = " ONE-BEAT-AT-AIM (aim beat lost to the cap)";
					}
				}
			}

			// --- WHAT SHAPE THE CORRIDOR ACTUALLY WAS (PM, 2026-09-07) ---
			//
			// A tile COUNT cannot describe a corridor, because two columns widen it - spells.line_width_tiles
			// as a plus and spell_outcomes.radius as a square - and they are unioned, so 98 tiles is the same
			// number for a wide-splash short line and a narrow long one. Worse, the count is of tiles PUSHED,
			// and consecutive steps overlap heavily: at Blizzard's geometry a radius-1 corridor pushes up to 98
			// tiles onto at most 30 distinct ones, so a target on the spine is rolled six times. That overlap
			// is the mechanic, but it is invisible in the old line, and "why did that hit me six times" then
			// has no answer but a guess at the caps.
			//
			// BOTH NUMBERS, THEREFORE: pushed and distinct. Their ratio IS the overlap, which is the only thing
			// in this shape that multiplies damage without appearing anywhere else in the record. Built ONLY
			// for a corridor - it is the one target whose footprint is not a rectangle you can read off two
			// authored numbers - so no other outcome pays for the set.
			std::string corridor_note;
			if (!multi_strike && static_cast<game::outcome_target>(outcome.target) ==
			                         game::outcome_target::line_caster_to_target)
			{
				std::unordered_set<std::uint32_t> distinct_tiles;
				distinct_tiles.reserve(tiles.size());
				for (const hb::shared::game::tile_coord& tile : tiles)
				{
					distinct_tiles.insert(pack_tile_key(tile.x, tile.y));
				}
				corridor_note = std::format(" | corridor steps {}..{} width {} splash {} -> {} distinct",
				                            std::max(1, spell.line_start_tiles), spell.line_length_tiles,
				                            std::max(0, spell.line_width_tiles), outcome.radius,
				                            distinct_tiles.size());
			}

			// THE DIRECT/SPLASH SPLIT, on a DAMAGE outcome only - the one kind that reads the percentage, so
			// printing it on a heal or a status would advertise a control that does nothing there. Both halves
			// are stated: the authored percentage (the number a player will eventually see on the tooltip) and
			// how many of the collected tiles turned out to be impacts. Deliberately NOT called "splash" on
			// its own - `corridor_note` and the volley note already spend that word on spell_outcomes.radius,
			// which is a SIZE, and two different meanings under one label in one line is how a record stops
			// being readable.
			const std::string splash_note =
				static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::damage
					? std::format(" | splash_pct {} ({} of {} tiles direct)", outcome.splash_damage_pct,
					              direct_tiles, tiles.size())
					: std::string();

			if (!outcome_notes.empty())
			{
				outcome_notes += ", ";
			}
			// THE DRAWING MODE is stated rather than left to be inferred from a short beat list: an outcome
			// whose tiles hurt but never appear is exactly the thing a player reports as "it did nothing", and
			// a 25-tile outcome that drew once is the thing they report as "it looks right now" - the record
			// has to answer both from one line (spells.md 4.42).
			outcome_notes += std::format("o{} {}/{} tiles {}{}{}{}{}", outcome.ordinal,
			                             outcome_kind_name(outcome.kind), outcome_target_name(outcome.target),
			                             tiles.size(), corridor_note, splash_note, aim_beat_note,
			                             outcome.roll_group != 0
			                                 ? std::format(" PICKED (group {})", outcome.roll_group)
			                                 : std::string());

			// INDEXED, because a tile can no longer say two things about itself: `tile_sources` carries which
			// strike threw it - deciding both its offset and which per-strike hit budget it spends - and
			// whether it is that strike's own IMPACT tile or one of the tiles splashed around it. The two
			// vectors are filled in lockstep by whichever collector ran, so one subscript reads both.
			for (std::size_t tile_index = 0; tile_index < tiles.size(); ++tile_index)
			{
				const hb::shared::game::tile_coord& tile = tiles[tile_index];
				const tile_source& source = tile_sources[tile_index];
				const int tile_roll = source.strike_index;
				if (cast_map == nullptr || !cast_map->in_bounds(tile.x, tile.y))
				{
					++tiles_off_map;
					continue;
				}
				// THE SCHEDULE: at most one beat per DISTINCT tile this cast touches, timed by how far that
				// tile is from the CASTER. A storm sweeping outward is what the beat schedule has to describe,
				// and distance is the only ordering that produces it no matter which outcome contributed the
				// tile - an index into the tile list would restart at zero for every outcome and turn the area
				// into a raster scan, and an index within one outcome would spread a single corridor step's
				// five-tile plus over five beats. The cadence and the ceiling live in beat_offset_of_tile.
				//
				// ONE EXPRESSION, TWO CONSUMERS, and that identity IS 4.4a: this same number becomes the wire
				// beat's offset_ms and the scheduled_application's deadline a few lines below, so the damage
				// cannot drift away from the picture.
				//
				// THE STRIKE'S OWN STAGGER RIDES HERE TOO, through the same call the beat used, which is what
				// keeps 4.4a true now that the offset is not a function of the tile alone: a splash tile of
				// strike 3 is due when strike 3 lands, not when the first strike did.
				//
				// THE STEP IS GATED ON multi_strike AS WELL AS ON THE ROLL, which is one guard more than the
				// arithmetic needs - a single-strike outcome's roll is always 0, so the product is 0 whatever
				// the column says. It is deliberate: strike_step_ms is the gap BETWEEN strikes and means
				// nothing on a row that has only one, so a stray value on such a row must not become a delay
				// the moment anyone gives the single-strike branch a non-zero roll index.
				const int offset_ms =
					beat_offset_of_tile(tile.x, tile.y, tile_roll, multi_strike ? outcome.strike_step_ms : 0);
				const std::uint32_t packed = pack_tile_key(tile.x, tile.y);
				const std::uint32_t anchor_id = occupant_of_tile(packed, tile.x, tile.y);
				if (anchor_id != 0)
				{
					// the old target set, kept for the record only: everyone the instant resolution this
					// replaced could ever have struck. What the beats go on to FIND is compared against it
					// when the cast retires, which is what makes a walk-in and a walk-out readable off one
					// log line instead of being inferred from silence. Filled from the FOOTPRINT sweep, so it
					// stays a statement about the damage even when the picture is narrower than the damage.
					pending.anchored.insert(anchor_id);
				}

				// THE DRAWING MODE (spells.md 4.42). Two modes draw here and beat_mode_draws_tile is which:
				// `per_tile` on every tile, `direct_only` on this outcome's IMPACT tiles alone. `none` draws
				// nowhere, and `single_at_aim` already dropped its one beat above the loop - so both of them
				// skip the beat block ENTIRELY, the beat_tiles insert included. Claiming a tile and then
				// declining to draw it would make a later outcome on the same tile see a repeat and draw
				// nothing either, so a set's visual would silently depend on its ordinal order: Energy Bolt
				// survives only because its aimed outcome happens to be ordinal 1. Skipping outright keeps the
				// rule order-independent - a tile drawn by ANY visible outcome is drawn, and a tile only an
				// invisible one touches is not.
				//
				// A `direct_only` OUTCOME'S SKIPPED SPLASH TILES ARE SKIPPED THE SAME WAY, and that is the
				// half worth stating: they do not claim beat_tiles either, so a LATER `per_tile` outcome
				// covering the same ground still draws them. The mode narrows this outcome's own picture, it
				// does not reserve the tiles it declined.
				//
				// AND `direct_only` DRAWS FROM INSIDE THE SWEEP RATHER THAN AHEAD OF IT, unlike modes 2 and
				// the volley. Those two hoist their beats above the sweep so a wide earlier outcome cannot
				// spend the cap on them; this one cannot be hoisted, because its beats ARE footprint tiles and
				// the footprint is what the sweep is walking. It is a small exposure and a bounded one - the
				// direct set of a corridor is one tile per step, so a corridor long enough to be capped out
				// from under is far longer than cast_range allows.
				//
				// NOTE THE ABSENCE OF A `continue`: whatever the mode, the outcome falls straight through to
				// the application build below and is scheduled exactly as a per_tile one is. THE DAMAGE DOES
				// NOT FOLLOW THE PICTURE - every in-bounds tile of the footprint still gets its application,
				// with its caps, its chance roll and its occupancy graze. Collapsing the schedule here
				// alongside the beats would turn "damage you cannot see" into "no damage at all", which is the
				// one failure mode of this whole column that would look correct in a screenshot.
				//
				// A MULTI-STRIKE OUTCOME IS EXEMPT, whatever its mode: it already drew ONE BEAT PER STRIKE
				// above the sweep, and its footprint here is those strikes' splash squares. Drawing per tile
				// as well would put a sprite on every splashed tile - the field of little impacts that "N
				// strikes, N sprites" exists to replace - and would double-draw the strike tiles themselves.
				// The mode still decides whether it draws at all; it no longer decides the UNIT (4.48).
				if (!multi_strike && beat_mode_draws_tile(outcome.beat_mode, source.direct))
				{
					emit_beat_on_tile(packed, tile.x, tile.y, offset_ms, anchor_id);
				}

				// THE APPLICATION. Built for EVERY in-bounds tile, occupied or not - which is the change:
				// resolving an empty tile at t = 0 was the same as not scheduling it, but a tile that is empty
				// now may hold a creature when its beat lands 800 ms later, and that creature is standing under
				// the ice the player can see falling on it. Duplicates are deliberate: a corridor's consecutive
				// steps overlap, so an entity in the corridor really is rolled more than once - the mechanic,
				// not a bug (collect_line_tiles).
				scheduled_application application;
				application.outcome_index = outcome_index;
				application.tile_x = tile.x;
				application.tile_y = tile.y;
				application.offset_ms = locked ? 0 : offset_ms;
				// WHICH STRIKE THREW IT, kept even on a LOCKED spell whose offsets are all flattened to 0: the
				// per-strike hit cap is about which projectile hit you, not about when it arrived, so
				// collapsing the schedule must not also collapse the budgets into one.
				application.strike_index = tile_roll;
				// AND WHETHER IT IS AN IMPACT OR A SPLASH, carried unchanged from the collector. It is settled
				// HERE and not at the beat, because the footprint that could answer it is gone by then - the
				// list has been flattened, sorted by offset and mixed with every other outcome's tiles.
				application.direct = source.direct;
				pending.applications.push_back(application);
			}
		}

		// STABLE, and that is load-bearing. Ties keep insertion order, insertion order is outcome-ordinal major,
		// and every application on one tile ties - so damage still lands before a freeze on any given tile and a
		// target the corridor kills is never left as a frozen corpse (the reason the ordinal exists).
		std::stable_sort(pending.applications.begin(), pending.applications.end(),
		                 [](const scheduled_application& left, const scheduled_application& right)
		                 { return left.offset_ms < right.offset_ms; });
		const int schedule_span_ms =
			pending.applications.empty() ? 0 : pending.applications.back().offset_ms;
		// `aim_note` carries the target resolution (spells.md 4.56) so "why did that land a tile off my click"
		// is answerable from this one line: whether an entity was named, whether it had moved, and whether the
		// tolerance took its new tile, held the aim, or was refused by the range re-check.
		pending.schedule_note = std::format(
			"aim ({},{}) map '{}'{} | outcomes {} [{}] | tiles {} off-map {} | beats {}/{}{} | ramp {} ms/tile | "
			"schedule {} over {} ms{}{}",
			aim_x, aim_y, session.map_name, aim_note, spell.outcomes.size(), outcome_notes, tiles_collected,
			tiles_off_map, beats.size(), hb::shared::net::max_spell_beats,
			beats_truncated ? " CAP REACHED" : "", spell.beat_step_ms, pending.applications.size(),
			schedule_span_ms, offsets_clamped ? " OFFSET CEILING" : "",
			locked ? " LOCKED (retarget_each_tick 0)" : "");

		// ONE resolve broadcast carrying the whole beat schedule (spells.md 4.18), sent NOW even though the
		// beats have not landed yet - it is the client's copy of the schedule and it has to arrive before the
		// first beat does. Sent to everyone who can see the caster; per-observer beat CULLING (4.24) is
		// deliberately not implemented yet and is noted as such - Blizzard's footprint reaches at most
		// cast_range + area = 14 tiles from the caster, well inside any observer's tile-render radius, so there
		// is nothing to cull for the only spell that exists.
		hb::shared::net::spell_cast_resolved resolved;
		resolved.cast_id = cast_id;
		resolved.caster_id = caster_id;
		resolved.spell_id = static_cast<std::uint16_t>(spell.id);
		resolved.origin_x = static_cast<std::uint16_t>(std::max(0, static_cast<int>(session.entity.tile_x())));
		resolved.origin_y = static_cast<std::uint16_t>(std::max(0, static_cast<int>(session.entity.tile_y())));
		resolved.direction = session.entity.facing();
		// The RESOLVED aim - after the one-tile tolerance (spells.md 4.56) has either taken a named target's new
		// tile or held the tile the release named. So it is where the cast actually landed, never where the
		// click pointed, and picture and damage cannot disagree about it: this same aim built the beats above.
		// The client anchors aim-centred visuals to it and cannot infer it from the beats (see the struct
		// comment).
		resolved.aim_x = static_cast<std::uint16_t>(std::max(0, aim_x));
		resolved.aim_y = static_cast<std::uint16_t>(std::max(0, aim_y));
		resolved.beats = std::move(beats);
		broadcast_to_observers_of(caster_id, resolved.serialize(), true);

		session.cast_spell_id = 0;
		session.cast_target_id = 0;
		session.cast_id = 0;

		m_pending_casts.push_back(std::move(pending));
		if (locked)
		{
			// a locked spell resolves in this call, before anything else in the world can move, so its whole
			// footprint is judged against the instant the cast fired
			advance_pending_casts(now);
		}
	}

	double world_runtime::step_occupancy(int dest_x, int dest_y, int from_x, int from_y, double started,
	                                     double ends, int x, int y, double now)
	{
		namespace game = hb::shared::game;

		// p, the progress through the step in flight. A zero-length or already-elapsed window is a SETTLED
		// entity, and settled is deliberately the default: nothing that fails to record a step - a spawn, a
		// warp, a creature whose step_interval is still the unset sentinel - can leak a fractional occupancy
		// into the common case. The server has its own step clock precisely because entity::move_progress()
		// does not: the logical tile snaps on the step and the slide is render-only (entity.h:88), so that
		// fraction is not maintained on this side at all.
		const double span = ends - started;
		const double progress = span > 0.0 ? std::clamp((now - started) / span, 0.0, 1.0) : 1.0;
		if (x == dest_x && y == dest_y)
		{
			// the tile being ENTERED - or simply STOOD ON, which is the same statement with p = 1
			return progress;
		}
		// THE ORIGIN HALF OF THE STRADDLE, guarded twice. Once on the clock, so a settled entity contributes
		// nothing to the tile it left; and once on adjacency, so a snap that moved the entity without clearing
		// this - a warp, a rejected-step snap-back - cannot resurrect a tile it is no longer anywhere near.
		if (progress >= 1.0 || x != from_x || y != from_y)
		{
			return 0.0;
		}
		if (game::chebyshev_distance(from_x, from_y, dest_x, dest_y) != 1)
		{
			return 0.0;
		}
		// destination p + origin (1 - p) == 1 exactly, which is the property that makes a graze neither an
		// exploit nor a double punishment: nobody dodges a corridor by timing their steps onto a boundary,
		// and nobody is charged twice for standing on one (spells.md 4.4b).
		return 1.0 - progress;
	}

#ifdef DEF_CLAUDE_TESTING
	// PINNED HERE BY: min_move_interval_seconds and move_burst_steps (anonymous namespace at the top of this
	// file), the two anti-speedhack constants whose comments state why they are file-private rather than
	// config. The rest of the self-tests live in world_runtime_self_test.cpp; this one drives the budget
	// arithmetic against the very constants that define it, so it stays beside them.
	bool world_runtime::self_test_move_rate_budget()
	{
		hb::shared::util::self_test_checks check;

		// A WALK, AS THE GATE SEES IT: arrival times in, accept/reject out. `ready` is the session field, so
		// this is the gate's whole state - the same two lines handle_move runs, with nothing else in scope.
		const auto walk = [](double& ready, double now, double floor_seconds)
		{
			if (now < ready)
			{
				return false;
			}
			ready = advance_move_budget(ready, now, floor_seconds);
			return true;
		};

		constexpr double floor_seconds = min_move_interval_seconds;
		// the client's own run cadence (design: 0.304 s/tile). The floor sits below it ON PURPOSE, and that
		// margin is the only thing that makes an honest run pass at all.
		constexpr double run_cadence_seconds = 0.304;
		constexpr int long_walk_steps = 400;

		// 1. AN HONEST RUN IS NEVER REFUSED, and it is checked over a long walk rather than a few steps
		//    because the failure this replaces was rare: five refusals in 170 steps. A budget that leaked a
		//    few milliseconds per step would pass a five-step test and rubber-band a real player once a minute.
		{
			double ready = 0.0;
			int refused = 0;
			for (int step = 0; step < long_walk_steps; ++step)
			{
				if (!walk(ready, run_cadence_seconds * step, floor_seconds))
				{
					++refused;
				}
			}
			check(refused == 0, "move budget: a full run cadence is never refused over a long walk");
		}

		// 2. THE BURST THIS BUG WAS, in the shape the log recorded it: a stall swallows most of a second, the
		//    steps the player took during it arrive together, and the gate must take them. move_burst_steps
		//    is the allowance, so exactly that many extra steps land and the one after it does not.
		{
			double ready = 0.0;
			walk(ready, 0.0, floor_seconds);
			// walk normally for a while so the budget is where a moving player's actually is
			for (int step = 1; step < 10; ++step)
			{
				walk(ready, run_cadence_seconds * step, floor_seconds);
			}
			const double stalled_until = run_cadence_seconds * 9 + 0.6; // ~0.6 s of server hitch
			check(walk(ready, stalled_until, floor_seconds),
			      "move budget: the step that ends a stall is accepted");
			check(walk(ready, stalled_until + 0.036, floor_seconds),
			      "move budget: a step bunched 36 ms behind it is accepted (the reported case)");
			check(walk(ready, stalled_until + 0.040, floor_seconds),
			      "move budget: the allowance covers a second bunched step");
			check(!walk(ready, stalled_until + 0.044, floor_seconds),
			      "move budget: past the allowance the burst is refused");
		}

		// 3. THE ANTI-CHEAT HALF, which is the whole reason the gate exists: a client that simply sends steps
		//    as fast as it can must still be held to the floor's rate over any long window. The allowance
		//    lets it start slightly ahead, and that head start must not grow.
		{
			double ready = 0.0;
			constexpr double flood_interval_seconds = 0.01; // 100 steps/s of requests
			constexpr int flood_requests = 2000;            // 20 s of them
			int accepted = 0;
			for (int i = 0; i < flood_requests; ++i)
			{
				if (walk(ready, flood_interval_seconds * i, floor_seconds))
				{
					++accepted;
				}
			}
			const double window_seconds = flood_interval_seconds * flood_requests;
			const int rate_limit = static_cast<int>(window_seconds / floor_seconds);
			// the burst allowance is a fixed head start, not a rate: over 20 s it may add at most its own size
			check(accepted <= rate_limit + static_cast<int>(move_burst_steps) + 1,
			      "move budget: a flooding client is held to the floor's sustained rate");
			check(accepted >= rate_limit - 1, "move budget: the sustained rate is not throttled below the floor");
		}

		// 4. IDLING BANKS THE ALLOWANCE AND NOTHING MORE. Without the bucket's ceiling a player who stood
		//    still for a minute would carry a minute of credit and cross a map in a single drain - which is a
		//    worse bug than the one being fixed, and an invisible one, because it only fires after a pause.
		{
			double ready = 0.0;
			walk(ready, 0.0, floor_seconds);
			constexpr double idle_seconds = 60.0;
			int burst = 0;
			for (int i = 0; i < 100; ++i)
			{
				if (!walk(ready, idle_seconds, floor_seconds)) // every step at the SAME instant
				{
					break;
				}
				++burst;
			}
			// bounded on BOTH sides, and as a range rather than an equality because the last step of the burst
			// lands exactly on the budget's edge - which side of it a double falls on is not a rule worth
			// pinning. The rule is that a minute of idling buys the allowance and not a minute.
			check(burst <= static_cast<int>(move_burst_steps) + 1,
			      "move budget: a minute of standing still banks no more than the allowance");
			check(burst >= static_cast<int>(move_burst_steps),
			      "move budget: the banked allowance is actually there after a pause");
		}

		// 5. A SLOWING STATUS STRETCHES ALL OF IT BY THE SAME FACTOR, allowance included - the allowance is
		//    counted in floors precisely so a slowed player is not quietly given a bigger burst than a fast
		//    one. Checked at speed_scale 1.5, which is what a 0.667 speed_modifier_factor composes to.
		{
			constexpr double slowed_scale = 1.5;
			const double slowed_floor = min_move_interval_seconds * slowed_scale;
			double ready = 0.0;
			walk(ready, 0.0, slowed_floor);
			// the run cadence that passes at normal speed must now be refused: that IS "acts slower"
			check(!walk(ready, run_cadence_seconds * 0.5, slowed_floor),
			      "move budget: a slowing status refuses a step inside its stretched floor");
			check(walk(ready, slowed_floor, slowed_floor),
			      "move budget: a slowing status accepts a step at its stretched floor");
		}

		return check.ok();
	}
#endif

	void world_runtime::collect_tile_occupants(const std::string& map_name, int x, int y, double now,
	                                           std::vector<tile_occupancy>& occupants)
	{
		occupants.clear();
		for (client_session& client : m_clients)
		{
			if (!client.entered || client.dead || client.map_name != map_name)
			{
				continue;
			}
			const double share =
				step_occupancy(client.entity.tile_x(), client.entity.tile_y(), client.step_from_x,
				               client.step_from_y, client.last_move_seconds, client.settled_at_seconds, x, y, now);
			if (share > 0.0)
			{
				occupants.push_back(tile_occupancy{&client, nullptr, share});
			}
		}
		for (npc& subject : m_npcs)
		{
			if (subject.dead || subject.map_name != map_name)
			{
				continue;
			}
			// a creature's step is its GLIDE, step_interval long from the moment it started - not the whole
			// move cadence, which includes the rest it takes once it has arrived
			const double share = step_occupancy(subject.entity.tile_x(), subject.entity.tile_y(),
			                                    subject.step_from_x, subject.step_from_y,
			                                    subject.step_started_seconds,
			                                    subject.step_started_seconds + subject.step_interval, x, y, now);
			if (share > 0.0)
			{
				occupants.push_back(tile_occupancy{nullptr, &subject, share});
			}
		}
	}

	world_runtime::client_session* world_runtime::dead_player_at(const std::string& map_name, int x, int y)
	{
		// THE EXACT COMPLEMENT OF player_at, and the pair is deliberately two functions rather than one with a
		// flag: every caller in this server wants the living, and exactly one wants the dead. A shared function
		// with a bool would put the burden of remembering that on 30 call sites instead of on this one.
		//
		// NO STRADDLE and no share. Death ends the step (kill_player clears moving_streamed and the corpse
		// holds its dying pose), so a body is on exactly one tile and there is at most one per tile.
		for (client_session& session : m_clients)
		{
			if (session.entered && session.dead && session.map_name == map_name &&
			    session.entity.tile_x() == x && session.entity.tile_y() == y)
			{
				return &session;
			}
		}
		return nullptr;
	}

	void world_runtime::advance_pending_casts(double now)
	{
		// Indexed rather than ranged: applying a beat kills, brands and saves, and while none of that pushes a
		// pending cast today, an index survives a reallocation where a reference would not.
		for (std::size_t index = 0; index < m_pending_casts.size(); ++index)
		{
			pending_cast& pending = m_pending_casts[index];
			while (!pending.abandoned && pending.next < pending.applications.size())
			{
				const scheduled_application& application = pending.applications[pending.next];
				if (now < pending.started_at + application.offset_ms / milliseconds_per_second)
				{
					break; // sorted by offset, so the first one that is not due ends the drain
				}
				// THE CASTER IS FOUND FRESH, BY ID, FOR EVERY BEAT - never held. This is the whole answer to a
				// caster who dies, warps or disconnects mid-schedule, and it is why the pending cast stores an
				// id and not a pointer: m_clients is a vector, a disconnect erases from it, and a schedule that
				// outlives its caster by up to a second would otherwise be writing through freed memory.
				//
				//   DIED    - the session is still here, so the schedule runs on. Ice already in the air does
				//             not stop because the person who threw it fell over.
				//   WARPED  - the session is still here, and the schedule carries its OWN map name, so the
				//             beats keep landing on the map they were cast on rather than following the caster.
				//   LEFT    - abandoned. The remaining beats are dropped rather than applied with a null
				//             session, because a null session cannot be judged for a murder: letting them land
				//             would turn "pull the plug mid-storm" into an unbranded player kill.
				client_session* caster = find_session(pending.caster_id);
				if (caster == nullptr)
				{
					pending.abandoned = true;
					break;
				}
				apply_spell_beat(pending, application, *caster, now);
				++pending.next;
			}
		}

		// THE RECORD, one line per cast, emitted as the cast retires. It answers, without a rebuild: what the
		// cast swept, how much of that fell off the map, whether the beat cap truncated the visual schedule
		// (which would make the visual and the damage describe different footprints), and for every entity any
		// beat found - whether it was hit, on which beat, how much of it was there, or which single gate
		// dropped it.
		for (const pending_cast& pending : m_pending_casts)
		{
			if (!pending.abandoned && pending.next < pending.applications.size())
			{
				continue;
			}
			// WHO WAS IN THE FOOTPRINT AT THE RESOLVE BUT NO BEAT EVER REACHED - the walk-outs, and the only
			// half of 4.4a that silence would otherwise hide: a walk-in announces itself with a note, a
			// walk-out is the absence of one. Named here so the absence is stated rather than inferred.
			std::string walked_out;
			for (const std::uint32_t anchored_id : pending.anchored)
			{
				if (pending.found.contains(anchored_id))
				{
					continue;
				}
				walked_out += walked_out.empty() ? std::format("{}", anchored_id) : std::format(",{}", anchored_id);
			}
			log::debug("spell resolve: caster {} '{}' cast {} {}{} | victims: {}{}{}", pending.caster_id,
			           pending.spell.spell_name, pending.cast_id, pending.schedule_note,
			           pending.abandoned
			               ? std::format(" | ABANDONED after {}/{} (caster gone)", pending.next,
			                             pending.applications.size())
			               : std::string(),
			           pending.victim_notes.empty() ? std::string("none") : pending.victim_notes,
			           pending.victim_notes_dropped > 0
			               ? std::format(" (+{} more not shown)", pending.victim_notes_dropped)
			               : std::string(),
			           walked_out.empty() ? std::string()
			                              : std::format(" | WALKED-OUT (anchored, never reached): {}", walked_out));
		}
		std::erase_if(m_pending_casts, [](const pending_cast& pending)
		              { return pending.abandoned || pending.next >= pending.applications.size(); });
	}

	void world_runtime::apply_spell_beat(pending_cast& pending, const scheduled_application& application,
	                                     client_session& caster, double now)
	{
		namespace game = hb::shared::game;

		const spell_definition& spell = pending.spell;
		const spell_outcome_def& outcome = spell.outcomes[application.outcome_index];
		const std::uint32_t caster_id = pending.caster_id;

		const auto note_victim = [&pending](const std::string& note)
		{
			if (pending.victim_notes_kept >= spell_debug_max_victim_notes)
			{
				++pending.victim_notes_dropped;
				return;
			}
			if (!pending.victim_notes.empty())
			{
				pending.victim_notes += "; ";
			}
			pending.victim_notes += note;
			++pending.victim_notes_kept;
		};

		// WHERE A create_item OUTCOME PUTS WHAT IT MAKES, decided by its own outcome_target - the column that
		// already carries exactly this distinction everywhere else:
		//
		//   caster / target_entity  -> GRANT into that entity's bag (handled in the occupant loop below)
		//   target_tile / an area   -> PLACE on the ground at the tile (handled here, before the loop)
		//
		// The 1999 Create Food is the second shape and it is why this split exists: DEF_MAGICTYPE_CREATE
		// (Game.cpp:19282) refuses unless the aimed tile is move-allowed and then calls bSetItem(dX, dY) - the
		// food is dropped on the tile, at a distance, whether or not anyone is standing on it. A ground
		// placement therefore cannot live inside the occupant loop at all: its whole point is that it works on
		// an EMPTY tile, and the loop does not run for one.
		const bool grants_to_bag = outcome.target == static_cast<int>(game::outcome_target::caster) ||
		                           outcome.target == static_cast<int>(game::outcome_target::target_entity);
		if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::create_item && !grants_to_bag)
		{
			const std::string tile_label =
				std::format("tile ({},{}) o{} +{}ms", application.tile_x, application.tile_y, outcome.ordinal,
				            application.offset_ms);
			const item_definition* def = m_items.definition_of(outcome.item_id);
			const game::map_data* map = m_maps.map_of(pending.map_name);
			if (def == nullptr)
			{
				note_victim(std::format("{} skip create_item {} not in the item catalog", tile_label,
				                        outcome.item_id));
			}
			else if (map == nullptr || !map->is_walkable(application.tile_x, application.tile_y))
			{
				// THE 1999 GUARD, kept: an item may only be created where a body could stand. This is NOT the
				// aim rule (a spell may land on water or a wall - that was settled on 2026-09-06); it is a rule
				// about the ITEM, which has to be reachable by someone who wants to pick it up.
				note_victim(std::format("{} skip create_item - tile is not walkable", tile_label));
			}
			else
			{
				// NO OWNER, AND THEREFORE NO OWNER WINDOW: a conjured item is free for all from the moment it
				// lands, because nobody lost it and nobody has a prior claim on it the way a dropped item's
				// owner does. (This comment used to say the same while the call still stamped a protect
				// deadline beside the empty owner - harmless, since the gate needs an owner, but not what the
				// row now allows: gamedata.db sets owner_protect_until exactly when there is an owner.)
				const std::uint32_t placed =
					spawn_ground_item(pending.map_name, application.tile_x, application.tile_y, *def,
					                  outcome.quantity, def->max_durability, std::nullopt);
				note_victim(placed != 0 ? std::format("{} create_item '{}' x{} on the ground (instance {})",
				                                      tile_label, def->item_name, outcome.quantity, placed)
				                        : std::format("{} skip create_item '{}' - tile stack is full",
				                                      tile_label, def->item_name));
				if (placed != 0)
				{
					// AUDITED at info, like a shop purchase: an item entering the world out of nothing leaves
					// no other trace, and a duplication fault would otherwise be invisible.
					log::info("spell audit: caster {} CREATED {}x '{}' on the ground at {} ({},{}) via '{}' "
					          "cast {} (instance {})",
					          caster_id, outcome.quantity, def->item_name, pending.map_name, application.tile_x,
					          application.tile_y, spell.spell_name, pending.cast_id, placed);
				}
			}
			return; // a ground placement has no per-occupant half; nothing below applies to it
		}

		// --- THE OTHER TWO OUTCOMES THAT ARE NOT ABOUT WHO IS STANDING HERE ---
		//
		// Both resolve ABOVE the occupant loop for the same reason the ground create_item does, and each for a
		// different one of its two halves:
		//
		//   summon    - it puts something on an EMPTY tile. The loop does not run for one, and a summon that
		//               only worked where somebody was already standing would be the opposite of the spell.
		//   resurrect - its subject is a CORPSE, and collect_tile_occupants skips the dead on both sides. The
		//               one outcome whose whole point is a dead target is the one the occupant walk can never
		//               find, so it uses dead_player_at instead.
		//
		// NEITHER ROLLS chance_pct, matching the ground create_item directly above: the roll is documented as
		// the original's PER-TARGET resistance check and it is taken inside the occupant loop, where a target
		// exists to resist. A tile does not resist a summon, and a corpse does not resist being raised (1999's
		// resurrection path has no bCheckResistingMagicSuccess either - Game.cpp:19965). Scan is the outcome
		// that DOES resist, and it lives in the switch below where the roll is.
		//
		// The label is built LAZILY inside each branch rather than once above them: this function runs for
		// every beat of every cast, and formatting a string that only two rare outcome kinds ever read would
		// put an allocation on the hot path for nothing.
		const auto tile_label_of = [&application, &outcome]
		{
			return std::format("tile ({},{}) o{} +{}ms", application.tile_x, application.tile_y,
			                   outcome.ordinal, application.offset_ms);
		};
		// --- POSSESSION (#26): A REMOTE PICKUP, RESOLVED ON THE TILE (spells.md 4.50 item 29) ---
		//
		// THE THIRD OUTCOME THAT IS NOT ABOUT WHO IS STANDING HERE, and it is the user's own reasoning that
		// puts it here: "This includes when another player is standing on said item." Occupancy is explicitly
		// irrelevant, so this must resolve above the loop or a thief spell would fail on exactly the tile it is
		// most wanted for - and it must work on empty ground, where the loop does not run at all.
		//
		// IT ROLLS NO chance_pct, matching every other tile-level outcome: the roll is the original's PER-
		// TARGET resistance check, and a rucksack does not resist. The counterplay is the owner-protection
		// window and the caster's own bag space, both of which take_top_ground_item answers.
		//
		// THE CASTER IS THE TAKER, always, whatever the outcome's target column says. "Pulls it into THEIR
		// inventory" - the beneficiary of this spell is the person who cast it, and there is no shape of it in
		// which an item is pulled into a stranger's bag. outcome_target still decides which TILES are reached
		// (a radius would loot a square), which is the column doing its ordinary job.
		if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::steal_ground_item)
		{
			const std::string tile_label = tile_label_of();
			std::string detail;
			const bool took = take_top_ground_item(caster, pending.map_name, application.tile_x,
			                                       application.tile_y, true, detail);
			note_victim(std::format("{} possession: {}", tile_label, detail));
			if (took)
			{
				// AUDITED at info for the reason a shop purchase is: an item changed hands without either
				// party touching it, and a theft nobody can reconstruct from the log is a support ticket with
				// no evidence. The ground-item pickup line take_top_ground_item already writes says WHAT
				// moved; this one says it was a spell that moved it, and whose.
				log::info("spell audit: caster {} POSSESSED the top ground item at {} ({},{}) via '{}' cast {}",
				          caster_id, pending.map_name, application.tile_x, application.tile_y, spell.spell_name,
				          pending.cast_id);
			}
			return; // a tile theft has no per-occupant half
		}
		if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::summon)
		{
			const std::string tile_label = tile_label_of();
			std::string summon_note;
			// THE AIM IS NOT PASSED, and that is the fix rather than an omission (user, 2026-09-08). The
			// creature is placed on a free tile near the SUMMONER; the aim tile only names which occupant
			// loop this outcome ran under, which for a summon is nobody.
			const npc* placed = summon_creature(caster, outcome, pending.map_name, now, summon_note);
			note_victim(std::format("{} summon {}", tile_label, summon_note));
			if (placed != nullptr)
			{
				// AUDITED at info, exactly as a conjured ITEM is. A creature entering the world out of nothing
				// leaves no other trace either, and a cap that stopped working would otherwise be invisible
				// until the map was full.
				//
				// THE TILE IT LANDED ON, which since 2026-09-08 is NOT the aim: the audit has to name where a
				// body actually entered the world, and reading the aim here would print a tile the creature
				// is not standing on for every cast that had to search past the summoner's feet.
				log::info("spell audit: caster {} SUMMONED '{}' (creature {}) on '{}' ({},{}) via '{}' cast {} "
				          "- guid {}, {}/{} summons alive",
				          caster_id, placed->internal_name, placed->creature_id, pending.map_name,
				          placed->entity.tile_x(), placed->entity.tile_y(), spell.spell_name, pending.cast_id,
				          placed->entity.id(), live_summon_count(caster.character_id),
				          m_combat.spells.summon_max_per_caster);
			}
			return;
		}
		if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::resurrect)
		{
			const std::string tile_label = tile_label_of();
			client_session* body = dead_player_at(pending.map_name, application.tile_x, application.tile_y);
			if (body == nullptr)
			{
				// NOT a notice. Every gate the cast had to pass has already passed and the mana is spent, so a
				// refusal arriving after the wind-up reads as a bug rather than as a rule - the same reasoning
				// place_ground_field's zero-cell placement follows (ground_fields.md 9).
				note_victim(std::format("{} resurrect - no body on the tile", tile_label));
				return;
			}
			if (!may_resurrect(caster_id, pending.map_name, body->entity.id(), body->map_name, body->dead,
			                   body->entered))
			{
				note_victim(std::format("{} resurrect refused on player {}", tile_label, body->entity.id()));
				return;
			}
			offer_resurrection(*body, caster, now);
			note_victim(std::format("{} resurrect OFFERED to player {} ('{}'), {:.0f}s to answer", tile_label,
			                        body->entity.id(), body->name,
			                        static_cast<double>(m_combat.spells.resurrect_offer_ms) /
			                            milliseconds_per_second));
			return;
		}

		// WHO IS ON THIS TILE NOW - the point of the whole change. A moving entity is on TWO tiles at once, in
		// proportion to its progress through the step, so this can hand back more than one candidate and each
		// carries its own share (spells.md 4.4b).
		std::vector<tile_occupancy> occupants;
		collect_tile_occupants(pending.map_name, application.tile_x, application.tile_y, now, occupants);

		// IS THIS AN ATTACK? The one question safe attack mode hangs off (spells.md 4.58), and it is a property
		// of the cast rather than of a victim, so it is answered once. Both skips below consult it.
		const bool offensive = spell.category == static_cast<int>(game::spell_category::offensive);

		for (const tile_occupancy& who : occupants)
		{
			client_session* victim_player = who.player;
			npc* victim_npc = who.creature;
			const std::uint32_t victim_id =
				victim_player != nullptr ? victim_player->entity.id() : victim_npc->entity.id();
			// the common prefix of every victim note: WHO, WHERE, which outcome ordinal found them, which beat
			// of the schedule it was, and how much of them was standing there.
			//
			// NOT const, and the one thing that appends to it is the hit-cap block below: it stamps either the
			// hit number this application spent or NOT-A-HIT onto the prefix, so EVERY line that follows for
			// this application carries the budget answer rather than only the line the cap happened to refuse.
			pending.found.insert(victim_id);
			std::string label =
				std::format("{} {} ({},{}) o{} +{}ms x{:.2f}{}", victim_player != nullptr ? "player" : "npc",
				            victim_id, application.tile_x, application.tile_y, outcome.ordinal,
				            application.offset_ms, who.share,
				            pending.anchored.contains(victim_id) ? "" : " WALKED-IN");
			// THE GRAZE (spells.md 4.4b). Occupancy multiplies the MAGNITUDE and nothing else: not a duration,
			// not the chance roll, not whether a status applies at all - "30% frozen" is not a state. Rounded to
			// nearest, with NO floor, so a beat catching 5% of you deals 5% and a 5% share of a small roll can
			// legitimately come out at zero. A floor would put back, in miniature, the all-or-nothing edge this
			// decision exists to remove.
			const auto paid = [&who](int rolled)
			{ return graze_paid(rolled, who.share); };

			// A RESTORE OR A GRANT IS NOT A GRAZE, and this is the rule that says so. The occupancy share exists
			// because a damage corridor must not be dodgeable by timing a step onto a tile boundary; there is no
			// incentive to dodge a restore, so scaling one would only mean a walking ally gets a worse buff than
			// a standing one. A restore and an item grant are STATE CHANGES rather than quantities of damage -
			// the same reading apply_status already uses when it refuses to scale a duration or whether a status
			// lands at all - so they pay out in FULL.
			//
			// Paying full on every occupied tile would double an area restore over a straddling target (its two
			// shares sum to 1, so full-on-both is twice the intended amount). Hence the second half of the rule:
			// it lands on the entity's LOGICAL tile only. An entity is logically on exactly one tile - the
			// destination; the slide between them is render-only (entity.h:88) - so this resolves exactly once,
			// at full strength, and needs no share arithmetic to say so.
			const bool on_logical_tile =
				(victim_player != nullptr ? victim_player->entity.tile_x() : victim_npc->entity.tile_x()) ==
					application.tile_x &&
				(victim_player != nullptr ? victim_player->entity.tile_y() : victim_npc->entity.tile_y()) ==
					application.tile_y;

			// THE CASTER, STANDING IN THEIR OWN SPELL - two skips ORed, answering two different questions
			// (spells.md 4.58). Whichever fires, the caster is not touched by this beat:
			//
			//   can_target_self 0  - THE SPELL cannot reach its own caster at all. Migration 0082 seeds it 1 on
			//                        all 34, so nothing today skips on it; the term stays because it is the
			//                        column's job and a future row may seed 0 again.
			//   safe mode ON       - THE PLAYER asked not to be caught in their own area. This is the ally
			//                        protection reaching its most literal case: *"This also includes damaging
			//                        yourself"* (user, 2026-09-07). With safe mode OFF, your own Blizzard hurts
			//                        you, which is 1999 behaviour and the honest consequence of an area spell
			//                        that does not know who cast it.
			//
			// AND THE SECOND TERM IS SCOPED TO AN OUTCOME THAT CAN HARM YOU - not, as it used to be, to the
			// spell's CATEGORY. That test was the bug: Cancellation is category 1 (offensive, so that stripping
			// an enemy's wards goes through attack_permission_of) and every one of its outcomes is a
			// remove_status, which on yourself is the spell doing its job. Safe attack mode defaults ON, so
			// every self-cast Cancellation was skipped here, silently, for every player - the user reported it
			// as "Cancellation still does not allow me to remove my own statuses". Safe mode protects you from
			// HARM; see outcome_harms_subject for the whole rule and why category is no longer a term at all.
			//
			// The four wards still work for the same reason they did before - an apply_status naming a POSITIVE
			// status is not harm - but now they work because of what they DO rather than because of how their
			// row is categorised, which is what stops this bug arriving again from the other direction.
			const status_effect_definition* named_status =
				static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::apply_status
					? m_spells.status_of(outcome.status_effect_id)
					: nullptr;
			// AN UNKNOWN STATUS ROW READS AS AN AFFLICTION, which is the safe direction here: it means safe
			// mode still protects the caster from an outcome nobody can classify, rather than letting an
			// unresolvable row through onto them.
			const bool self_harm = outcome_harms_subject(outcome.kind,
			                                             named_status == nullptr || !named_status->positive);
			if (victim_id == caster_id && (!spell.can_target_self || (self_harm && pending.safe_attack)))
			{
				note_victim(std::format("{} skip self (can_target_self {}, safe_attack {}, harms {})", label,
				                        spell.can_target_self ? 1 : 0, pending.safe_attack ? 1 : 0,
				                        self_harm ? 1 : 0));
				continue;
			}

			// PERMISSION, per victim. The ground-aimed case has nobody to ask at request time, so the gate
			// runs here for everything the footprint finds - the same shared attack_permission_of melee
			// uses, so a cursor and a cast can never disagree about who may be struck. A friendly caught in
			// a splash is simply skipped rather than being struck "by accident".
			//
			// The ATTACKER side is the snapshot taken when the cast fired, not the caster as they stand now.
			// A beat that brands the caster a criminal must not change who the beats after it are allowed to
			// hit - one cast is judged under one set of rules.
			//
			// AND THE PROTECTABLE VICTIM IS NOW THE PLAYER'S CALL (spells.md 4.58). `needs_force` names a
			// target that is not hostile; whether that target is skipped is answered by the SAFE ATTACK MODE
			// the cast was released under, ORed with the spell's own can_target_friendly (which keeps its
			// meaning - the spell cannot reach a friendly - and is seeded 1 on all 34 by migration 0082, so
			// nothing today skips on it). `forbidden` is unaffected: safe mode off does not open a traveler, a
			// civilian or an invulnerable keeper.
			if (offensive && victim_id != caster_id)
			{
				const game::attack_permission permission = game::attack_permission_of(
					pending.caster_identity,
					victim_player != nullptr ? game::identity_of_player(victim_player->entity)
					                         : game::identity_of_creature(victim_npc->entity),
					m_combat.pvp);
				if (permission == game::attack_permission::forbidden ||
				    (permission == game::attack_permission::needs_force &&
				     (pending.safe_attack || !spell.can_target_friendly)))
				{
					// the permission VALUE, not just the fact of a refusal: 'forbidden' and 'needs_force'
					// are two different bugs (an invulnerable/immune target versus a non-hostile one the
					// caster's own safe mode is protecting), and they were indistinguishable.
					note_victim(std::format("{} skip permission={} (safe_attack {}, can_target_friendly {})",
					                        label, attack_permission_name(permission),
					                        pending.safe_attack ? 1 : 0, spell.can_target_friendly ? 1 : 0));
					continue;
				}
			}

			// --- THE HIT CAPS, AND THEY ARE A DAMAGE MECHANIC (user, 2026-09-07) ---
			//
			// READ THE ORDERING FIRST, because the ordering IS the bug this block exists to have fixed. The
			// caps sit ABOVE the outcome-kind switch and are GATED ON THE KIND, and both halves of that
			// sentence are load-bearing:
			//
			//   ABOVE THE SWITCH, because a refused hit must abandon the whole application - `continue` - and
			//                     a `case` inside the switch can only `break` out of the switch, which would
			//                     fall through to the code after it and resolve the application anyway;
			//   GATED ON THE KIND, because the budget counts HITS, and outcome_kind::damage is the only kind
			//                     that is one.
			//
			// Do not "simplify" this by dropping the gate and moving the block into the damage case. The gate
			// is the fix; the position is what makes the gate expressible.
			//
			// WHAT WAS WRONG. The three checks and the two increments used to run for EVERY kind, so an
			// apply_status, a remove_status, a heal and a damage all drew from ONE per-victim budget. With
			// world.db 0090 capping every spell at 3 that is fatal and unfixable by any column value: Mass Ice
			// Strike sorts its Chill rider last, the damage strikes eat all three hits first, and the rider
			// never fires - the spell's localized description would go on promising an effect the server had
			// quietly deleted (it would need a cap of 34 to survive). Cancellation is four remove_status
			// outcomes on one target, so a literal 3 left one ward standing after a spell that says it strips
			// them. Blizzard landed six applications on an aim-tile target and lost two of its damage rolls as
			// well. NO cap value repairs any of that; only counting the right thing does.
			//
			// HEAL, restore_pool AND create_item DO NOT SPEND EITHER, which is a decision rather than an
			// oversight. The columns are named for hits and a restore is not one; heal and restore_pool(hp)
			// are two DELIBERATELY REDUNDANT routes to the same pool (4.38), so charging one and not the other
			// would let an author dodge the cap by picking the other spelling, and charging both would clip a
			// multi-outcome restorative spell in exactly the way 0090 clips Mass Ice Strike. Every restorative
			// and granting path already carries its own once-per-beat throttle in on_logical_tile. If repeated
			// healing ever needs a ceiling it wants a column that SAYS so, not a borrowed damage budget.
			//
			// 0 still means uncapped, which is what Blizzard seeds: a target standing on the aim tile really is
			// rolled three times in 1999 (the corridor, the area and the aimed tile).
			const bool spends_hit_budget =
				static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::damage;
			if (spends_hit_budget)
			{
				// THE COUNTER LIVES ON THE PENDING CAST, so it spans every beat of this tick rather than one
				// beat or one tile. That is the difference between "five hits on you" and "five hits on you per
				// tile the storm covers". A STRADDLING target struck on both of its tiles takes two partial
				// hits totalling one full hit and spends TWO of its budget: counting each partial as one hit is
				// the flagged recommendation (4.4b) - charging the cap fractionally would be fairer and
				// fiddlier.
				int& taken = pending.hits_this_tick[victim_id];
				if (spell.max_hits_per_target_per_tick > 0 && taken >= spell.max_hits_per_target_per_tick)
				{
					note_victim(std::format("{} skip hit cap per_tick {} (taken {})", label,
					                        spell.max_hits_per_target_per_tick, taken));
					continue;
				}
				if (spell.max_hits_per_target_total > 0 && taken >= spell.max_hits_per_target_total)
				{
					note_victim(std::format("{} skip hit cap total {} (taken {})", label,
					                        spell.max_hits_per_target_total, taken));
					continue;
				}
				// --- AND THE PER-STRIKE CAP (spells.max_hits_per_target_per_strike; user, 2026-09-07) ---
				//
				// "The hits are per spawned projectile per target. So if a target is hit by multiple
				// projectiles, hits can be more than 2." A strike IS a spawned projectile, so this counter is
				// keyed by (outcome, strike, victim) and a target caught by five drops has five separate
				// budgets. The two caps above are cast-wide and still apply on top; the tightest of the three
				// wins. All three are gated by the same kind test, because all three read these same two
				// counters - fixing one and leaving the others would just move the bug.
				//
				// THE OUTCOME IS IN THE KEY, not just the strike index: two outcomes roll their strikes
				// independently, so "strike 3" names a different projectile in each and sharing a budget
				// between them would cap a spell by how many outcomes it happens to be written as.
				int& taken_this_strike = pending.hits_this_strike[pack_strike_key(
					application.outcome_index, application.strike_index, victim_id)];
				if (spell.max_hits_per_target_per_strike > 0 &&
				    taken_this_strike >= spell.max_hits_per_target_per_strike)
				{
					note_victim(std::format("{} skip hit cap per_strike {} (strike {} taken {})", label,
					                        spell.max_hits_per_target_per_strike, application.strike_index,
					                        taken_this_strike));
					continue;
				}
				// CHARGED HERE, ABOVE THE RESIST ROLL, and that is exact rather than approximate: a RESISTED
				// hit is still a hit that reached you, so it costs from every cap or a target could be pelted
				// indefinitely by a spell it keeps resisting. Nothing between this line and the roll below can
				// `continue`, so charging before the roll means precisely what charging after it used to mean -
				// and it keeps the checks and the spend inside the one block the kind gates, which is the only
				// arrangement in which the two cannot drift apart.
				++taken;
				++taken_this_strike;
				// THE SPEND, STAMPED ON EVERY LINE THIS APPLICATION GOES ON TO WRITE. A reader looking at a cap
				// of 3 and four things landing on one victim otherwise has no way to see which of them paid.
				label += std::format(" hit #{}", taken);
			}
			else
			{
				// THE OTHER HALF OF THE SAME READING, and the reason it is stamped rather than merely implied:
				// a status, a removal, a restore or a grant states on its own line that it took nothing from
				// the budget, so "cap 3, four outcomes landed on one target" reads as the answer instead of
				// looking like the cap silently failing.
				label += " NOT-A-HIT";
			}

			// the per-target chance roll. This is where the original's per-target resistance check lives:
			// it is DATA (spell_outcomes.chance_pct) rather than a hard-coded resist formula, because we
			// have no magic-resist stat to feed one and inventing a stat would be inventing a mechanic. A
			// failed roll is a RESISTED hit - zero damage, not reduced damage - and it is still announced,
			// so the client can say "resisted" rather than showing a silent nothing.
			const bool resisted = outcome.chance_pct < 100 && m_roll.range(1, 100) > outcome.chance_pct;

			switch (static_cast<game::outcome_kind>(outcome.kind))
			{
			case game::outcome_kind::damage:
			{
				const int rolled = resisted ? 0 : roll_outcome_magnitude(outcome, pending.caster_stats);
				// --- DIRECT OR SPLASH (spell_outcomes.splash_damage_pct; user, 2026-09-07) ---
				//
				// The FIRST reduction, ahead of the graze and the mitigation, and the order is the rule: this
				// says what the SPELL does to a tile that is not its impact point, the graze then says how
				// much of the victim was standing on that tile, and the mitigation says what the victim's own
				// statuses stopped. So a moving target in a splash tile pays roll x splash_pct x share x
				// protection - three independent statements, applied outermost-first, none of them competing
				// for the same job.
				//
				// SCALED FROM THIS APPLICATION'S OWN ROLL, never re-rolled: a splash hit is a fraction of what
				// that particular strike rolled, which keeps the variance honest (spell_service.h's
				// splash_scaled_magnitude, where the rounding and the non-zero floor are pinned).
				//
				// AN IMPACT TILE SKIPS THE ARITHMETIC ENTIRELY rather than passing 100 through it. `direct`
				// defaults to true everywhere it is set, so an application built without an opinion pays in
				// full and the pre-splash behaviour is what a mistake falls back to.
				// THE CASTER'S OWN OUTPUT SCALE, and it goes FIRST because it is a statement about the roll
				// rather than about where the roll landed (spells.md 4.50 item 18). The order below it is
				// unchanged and is still the rule: output scale -> splash percentage -> graze -> the victim's
				// protection. Four independent statements, outermost first, none competing for the same job.
				//
				// THE SPELL'S OWN TYPE SET (world.db 0112; spells.md 4.73b). It is the CLOSURE spell_service
				// computed at load - each declared element and its ancestors, with no cast floor - so Lightning
				// Bolt asks {lightning, elemental} here and Magic Missile asks {magic, elemental}. It comes off
				// pending.spell, which is the resolve-time COPY, so a content edit mid-flight cannot change what a
				// cast in the air carries.
				//
				// BERSERK STILL DOES NOT REACH THIS LINE, and the DATA says so rather than a constant: its row keys
				// on `physical`, no spell declares `physical` or anything under it, and the loader refuses a
				// declaration that would. "A power up support spell for melee players" is still delivered by the
				// type key and not by melee-only code.
				const double output_scale = status_damage_output_scale(caster.statuses, spell.aspects);
				const int rolled_output = scale_damage_output(rolled, output_scale);
				const int splashed = application.direct
					                     ? rolled_output
					                     : splash_scaled_magnitude(rolled_output, outcome.splash_damage_pct);
				const int grazed = paid(splashed);
				// MAGIC MITIGATION - and this step DID NOT EXIST before the aura wave (spells.md 4.39). A
				// damage spell went roll -> graze -> apply_health_delta with no reduction of any kind, not
				// even for armour, so a status protecting against magic had nothing to attach to. It is
				// invented here rather than transcribed: 1999's Protection From Magic was a binary
				// auto-resist (total immunity for 60 s at 35 mana), which is not shippable, so ours is a
				// percentage the data chooses.
				//
				// IT IS NOT ARMOUR. Worn defence deliberately does NOT reduce spell damage - that would be a
				// far larger balance decision than this milestone, and it would silently make every plate
				// wearer a mage-counter. Only a status blunts a spell, and only through magic_protection_pct.
				//
				// Rounded to nearest with NO FLOOR, matching the graze immediately above it rather than
				// melee's mitigated_damage (which floors at 1 so a swing always lands). A floor of 1 here
				// would let damage through a magic_protection_pct of 100, and TOTAL IMMUNITY IS THE ONE THING
				// THAT VALUE EXISTS TO EXPRESS. The no-floor rule follows the MEANING, not the old literal:
				// it used to be a column reading 0 that had to leak nothing, and world.db 0078 inverted which
				// end of the range that is. Every status seeded today leaves the column at 0, so this
				// multiplies by exactly 1.0 until a row says otherwise - the day one does, EVERY damage
				// spell changes, which is why it is flagged rather than merely written.
				const std::vector<active_status>& victim_statuses =
					victim_player != nullptr ? victim_player->statuses : victim_npc->statuses;
				// THE SAME SET THE OUTPUT SCALE ASKED, on the other side of the blow (world.db 0112). A fire spell
				// and an ice spell are distinguishable here: each carries its element plus `elemental`, so a future
				// Fire Protection is ONE seed row on `fire` and reduces every Fire spell without having been written
				// knowing which. Magic Protection catches every spell through `elemental` - one row, matched once -
				// where it used to catch them through a `magic` floor every cast carried.
				//
				// THE VARIABLE KEEPS ITS NAME. It is `magic_scale` in this function's log line, in
				// announce_immune's contract and in the field tick's mirror of it, and renaming it here alone
				// would only make the four read as different quantities. What it means is unchanged: the
				// remainder this victim's wards leave of THIS pass.
				const double magic_scale = status_protection_scale(victim_statuses, spell.aspects);
				const bool immune = !resisted && magic_scale <= 0.0;
				const int amount = protection_scaled_damage(grazed, magic_scale);
				// EXPERIENCE is a property of the PAYLOAD, not of the spell: 1999 paid it for the aimed
				// roll and never for splash. apply_health_delta pays it whenever a creature dies to a
				// source carrying a live player, so a splash outcome deliberately hands over a source with
				// the caster's ID but NO session pointer - retaliation and aggro still work (they read the
				// id), and the kill simply pays nothing. That is why this is two source values and not a
				// new parameter on the shared damage path.
				//
				// AND THE PAYLOAD IS NOW A PROPERTY OF THE APPLICATION, not only of the row (sql agent,
				// 2026-09-07). That rule used to be enforced by the SEEDING - a spell's direct roll and its
				// splash were two rows, one paying and one not - and migration 0084 collapses nine of those
				// pairs into a single row, which would hand every splashed tile the paying row's flag. So the
				// question is asked per application: takes_full_payload() is true on an impact tile, and on a
				// splashed tile only where the outcome authors no falloff (spell_service.h - it is why the
				// gate is not simply `direct`, which would strip the chill winds of nearly all their
				// experience). No row authors a falloff yet, so this is a no-op until 0084 lands.
				const health_source source =
					outcome.grants_experience && takes_full_payload(outcome.splash_damage_pct, application.direct)
						? struck_by(caster)
						: health_source{nullptr, caster_id};
				// the pool BEFORE the blow, so the record can state the delta that was actually applied
				// rather than the one that was rolled: a clamp at 0 and an overkill look identical from
				// the rolled magnitude alone. Both kill paths only MARK the victim dead (kill_creature /
				// kill_player never erase), so reading the pool back afterwards is safe.
				const int hp_before =
					victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
				bool killed = false;
				if (victim_player != nullptr)
				{
					// a player victim always carries the caster's session, whatever the outcome: it is what
					// records the PvP aggression and what lets judge_player_kill brand a murder. A splash
					// kill is still a kill, and it must still be judged.
					killed = apply_health_delta(*victim_player, -amount, health_source{&caster, caster_id},
					                            nullptr, now);
				}
				else
				{
					killed = apply_health_delta(*victim_npc, -amount, source, nullptr, now);
				}
				const int hp_after =
					victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
				// WHICH SIDE OF THE SPLIT THIS APPLICATION WAS ON, and by how much it was cut. The old line
				// read "rolled 8 grazed 8 paid 8" whether the tile was the impact or two tiles off it, which
				// is precisely why nobody could see that there was no splash at all - this whole change exists
				// because one line could not tell them apart. A direct hit says so and prints no reduction; a
				// splash names its percentage and shows the roll BEFORE and AFTER it, so the graze that
				// follows is visibly composed on top rather than confused with it, and "why did I take 2" is
				// answerable by reading left to right off one line.
				const std::string splash_label =
					application.direct ? std::string(" direct")
					                   : std::format(" splash {}%", outcome.splash_damage_pct);
				const std::string splash_cut =
					application.direct ? std::string() : std::format(" -> {}", splashed);
				// THE CASTER'S OUTPUT SCALE, PRINTED ONLY WHEN IT MOVED SOMETHING. Every status seeded today
				// leaves damage_modifier_factor at 1.0, so this segment is empty and the line is byte-for-byte
				// what it has always been; the day a Berserk row lands, "rolled 40 grazed 60" would otherwise
				// be an unexplained jump in the one line that exists to be read left to right.
				const std::string output_cut =
					output_scale == hb::shared::game::damage_modifier_factor_normal
						? std::string()
						: std::format(" output x{:.2f} -> {}", output_scale, rolled_output);
				note_victim(std::format("{} damage{} rolled {}{}{} grazed {} magic x{:.2f} paid {}{}{} hp "
				                        "{}->{} (applied {}){}",
				                        label, splash_label, rolled, output_cut, splash_cut, grazed, magic_scale,
				                        amount, resisted ? " resisted" : "", immune ? " IMMUNE" : "", hp_before,
				                        hp_after, hp_before - hp_after, killed ? " KILLED" : ""));
				hb::shared::net::spell_hit hit;
				hit.cast_id = pending.cast_id;
				hit.caster_id = caster_id;
				hit.target_id = victim_id;
				hit.spell_id = static_cast<std::uint16_t>(spell.id);
				hit.element = static_cast<std::uint8_t>(spell.element);
				// the three outcomes that all look like zero damage and are NOT the same thing: a failed
				// chance roll is 'resisted', a status scaling the hit to nothing is 'immune', and everything
				// else 'landed' (which may legitimately carry a 0 - a 5% graze of a small roll).
				hit.result = static_cast<std::uint8_t>(resisted  ? game::spell_hit_result::resisted
				                                       : immune ? game::spell_hit_result::immune
				                                                : game::spell_hit_result::landed);
				hit.killed = killed ? 1 : 0;
				// WHICH SIDE OF THE SPLIT, so the client can draw a splash number beside the centre column and
				// in a smaller font (user, 2026-09-07). It is the SAME bool the arithmetic above used, taken
				// off the application rather than re-derived from the amount - two half-strength hits and one
				// direct hit on a soft target can produce identical numbers, so the amount says nothing about
				// which this was.
				hit.splash = application.direct ? 0 : 1;
				hit.amount = amount;
				broadcast_spell_hit(hit);
				if (immune)
				{
					// THIS CAST HAS NOW SAID THE WORD FOR THIS VICTIM, so its status rider will not say it again
					// (pending_cast::announced_immune carries the whole argument). Recorded here rather than
					// inside the rider branch because the DAMAGE ordinal is the one that speaks first and the
					// rider is the duplicate, whatever order the ordinals happen to be authored in - a rider
					// sorted ahead of the damage would simply be the one that speaks.
					pending.announced_immune.insert(victim_id);
				}
				break;
			}
			case game::outcome_kind::heal:
			{
				if (resisted)
				{
					announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
					                  application.direct);
					note_victim(std::format("{} heal resisted", label));
					break;
				}
				const int amount = paid(roll_outcome_magnitude(outcome, pending.caster_stats));
				// THE POOL BEFORE AND AFTER, because the ANNOUNCED number must be what was actually done.
				// apply_health_delta clamps at max_hp, so a heal cast on someone already full rolls 34 and
				// applies 0 - and stamping the ROLL onto spell_hit drew a green "+34" for a heal that changed
				// nothing (user, 2026-09-06). This is the same read restore_pool's hp branch below already
				// does; heal was the one restorative path still reporting its roll.
				//
				// The message is still SENT at 0 rather than suppressed: spell_hit also carries the
				// resisted/immune result, and the client's own rule already draws no number for 0.
				const int hp_before =
					victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
				if (victim_player != nullptr)
				{
					apply_health_delta(*victim_player, amount, health_source{&caster, caster_id}, nullptr, now);
				}
				else
				{
					apply_health_delta(*victim_npc, amount, health_source{&caster, caster_id}, nullptr, now);
				}
				const int hp_after =
					victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
				const int restored = hp_after - hp_before;
				note_victim(std::format("{} heal {} (applied {}) hp {}->{}", label, amount, restored, hp_before,
				                        hp_after));
				hb::shared::net::spell_hit hit;
				hit.cast_id = pending.cast_id;
				hit.caster_id = caster_id;
				hit.target_id = victim_id;
				hit.spell_id = static_cast<std::uint16_t>(spell.id);
				hit.element = static_cast<std::uint8_t>(spell.element);
				hit.result = static_cast<std::uint8_t>(game::spell_hit_result::landed);
				hit.killed = 0;
				// `splash` STAYS 0 HERE, and that is a decision rather than an omission: the falloff is scoped
				// to the `damage` kind (spell_service.h's splash_damage_pct), so a restorative hit is never a
				// splash hit however wide the outcome that produced it. Quietly weakening the edge of an area
				// heal - and drawing it in a smaller font to say so - is a mechanic nobody asked for.
				hit.amount = -restored; // healing rides as a NEGATIVE amount (4.32)
				broadcast_spell_hit(hit);
				break;
			}
			case game::outcome_kind::apply_status:
			{
				if (resisted)
				{
					announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
					                  application.direct);
					note_victim(std::format("{} status {} resisted", label, outcome.status_effect_id));
					break;
				}
				const status_effect_definition* status = m_spells.status_of(outcome.status_effect_id);
				if (status == nullptr)
				{
					note_victim(std::format("{} skip status {} not in catalog", label,
					                        outcome.status_effect_id));
					break;
				}
				// a corpse takes no status: the corridor's damage lands on ordinal 1 and the freeze on
				// ordinal 2, which is exactly why the ordinal is load-bearing - a target the line killed
				// must not be left as a frozen corpse. The stable sort keeps that true per tile, since every
				// application on one tile shares one offset and therefore keeps its insertion order.
				const bool alive = victim_player != nullptr ? !victim_player->dead : !victim_npc->dead;
				if (!alive)
				{
					note_victim(std::format("{} skip status {} on a corpse", label,
					                        outcome.status_effect_id));
					break;
				}
				std::vector<active_status>& list =
					victim_player != nullptr ? victim_player->statuses : victim_npc->statuses;
				// --- AND A TARGET THE SPELL COULD NOT TOUCH TAKES NO RIDER (the user, 2026-09-08) ---
				//
				// THE SPELL DID NOTHING TO THIS TARGET, SO IT LEAVES NOTHING BEHIND. This branch gated on the
				// chance roll and on the corpse test and consulted protection NOWHERE, while the damage outcome
				// a few lines up computed the very same remainder for its own use - so a player under Absolute
				// Magic Protection took `damage ... x0.00 paid 0 IMMUNE` on ordinal 1 and the poison rider on
				// ordinal 2 of the same tick. Reported off a FIELD, but the gap was here too and identically, so
				// Blizzard's chill, Mass Fire Strike's and Meteor Strike's burn and all five electrocuted riders
				// were landing on targets that had just taken exactly zero.
				//
				// ITS OWN CALL, not a value borrowed from the damage case. `magic_scale` there is scoped to that
				// case's block and only exists because a damage row was present; an outcome set with a status and
				// no damage row - which nothing seeds today and nothing forbids - would compute it never. So the
				// question is asked where it is answered, and this branch is correct on its own.
				//
				// THE SPELL'S ASPECT SET, for the same reason the damage arithmetic gives and read from the
				// same place (world.db 0111). A rider and the damage beside it must be judged by the same
				// wards or the gate this branch exists to close reopens on one ordinal and not the other.
				//
				// --- AND IT STOPS AFFLICTIONS ONLY. A WARD IS NOT A WALL AGAINST YOUR OWN ALLIES ---
				//
				// A protection reduces HARM, so a boon it also refused would not be protection - it would be the
				// same class of bug as the one this gate closes, pointing the other way. And it is not
				// hypothetical: `absolute_magic_protection` is itself a positive apply_status rider (world.db
				// status 8, the only seeded row authoring 100 on `magic`), so a gate that read the remainder
				// alone would make the ward REFUSE ITS OWN RENEWAL - cast it once and you could never refresh
				// it, and every friendly Defense Shield, Berserk and Invisibility aimed at the warded player
				// would silently evaporate as well.
				//
				// outcome_harms_subject IS THE CLASSIFIER, not a local `!positive`. Inside this case the kind is
				// a constant and the call reduces to exactly that test - which is the point: "does this outcome
				// hurt its subject" already has ONE answer in this server (safe attack mode asks it), and asking
				// it a second way here is how the two start disagreeing.
				const bool affliction = outcome_harms_subject(outcome.kind, !status->positive);
				const double magic_scale = status_protection_scale(list, spell.aspects);
				if (affliction && protection_blocks_status(magic_scale))
				{
					// IMMUNE, NOT RESISTED, and the client draws the difference. announce_resisted would say the
					// victim was lucky; they were warded, and the damage row of this same tick already says
					// `immune` for the same cause.
					//
					// AND IT SAYS IT ONLY IF THE DAMAGE ROW HAS NOT ALREADY (user, 2026-09-08). "The damage row
					// already says immune for the same cause" was the sentence that should have stopped this
					// second announcement being written: one cause deserves one word, and the client draws one
					// floating label per spell_hit with no de-duplication, so a Poison Cloud's cast on a warded
					// player stacked two "Immune"s on the same head. THE FIRST refusal for this victim in this
					// cast speaks; the rest are dropped - which keeps a status-only spell's refusal (Poison,
					// Paralyze: no damage ordinal at all) as loud as it ever was, and that is the case that makes
					// this a dedupe rather than a suppression.
					//
					// THE LOG IS NOT DEDUPED. Both ordinals still state their own refusal below, because the
					// record has to say what happened to each one - it is the CLIENT that should go quiet.
					if (pending.announced_immune.insert(victim_id).second)
					{
						announce_immune(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
						                application.direct);
					}
					// AND IT IS RECORDED. A status that ends with nothing in the log is the shape of bug this
					// project keeps finding, so the skip states the remainder that caused it.
					note_victim(std::format("{} status {} SKIPPED - IMMUNE magic x{:.2f}", label,
					                        outcome.status_effect_id, magic_scale));
					break;
				}
				// the MAGNITUDE is grazed like any other; the DURATION is not, and neither is whether it
				// lands - a status is a state, not a quantity of a state (4.4b scales magnitudes). THAT HALF
				// STILL STANDS AND IS STILL THE RULE: a partial ward and a partial graze both leave the rider
				// entirely alone, because "50% poisoned" is not a state anything can be in and scaling a
				// duration or a chance by occupancy would invent a mechanic no row asked for. What it did not
				// consider is the END of the range, which the gate immediately above now answers: at a
				// remainder of zero the spell touched this target with nothing at all, and a spell that did
				// nothing cannot leave a rider behind. One boundary, not a curve - between the two, nothing
				// changes.
				const int scaled_magnitude =
					outcome.magnitude_max > 0 ? paid(roll_outcome_magnitude(outcome, pending.caster_stats)) : 0;
				// AND FLOORED WHERE THE ROW AUTHORS ONE (spells.md 4.78; the SQL agent's finding): the graze may
				// cut a status's magnitude but never to 0, which never ticks and - poison and burn overwrite on
				// reapply - would zero a live status the target already carried. landed_status_magnitude says why.
				const int magnitude = landed_status_magnitude(outcome.magnitude_max, scaled_magnitude);
				const int tick_ms = outcome.tick_ms > 0 ? outcome.tick_ms : status->default_tick_ms;
				// READ BEFORE, so the record can name WHICH refusal this was. The two are different findings
				// and were reported with one string: an exclusive-slot refusal means the target is already
				// warded by something else (4.46) and the cast gate normally catches it, so seeing one HERE
				// says the gate was bypassed - a second occupant of the tile, or someone warded during the
				// wind-up - which is precisely the case worth being able to read off the log.
				const status_effect_definition* rival = live_exclusive_rival(list, *status);
				// THE CHAIN OF COMMAND (spells.md 4.74), recorded on the status and printed on the record below. A cast
				// applies directly, so its chain is the caster, the cast and the spell.
				const status_source source = cast_status_source(pending);
				const bool applied =
					apply_status(list, *status, magnitude, outcome.duration_ms, tick_ms, source, now);
				// A HARMFUL STATUS IS AN ATTACK (spells.md 4.77): an affliction that landed on a PLAYER marks the
				// caster exactly as the damage row above does, through the same live session. A creature is not PvP.
				if (victim_player != nullptr)
				{
					note_status_aggression(*victim_player, &caster, source, affliction, applied,
					                       m_combat.criminal.mutual_combat_window_seconds, now);
				}
				if (applied)
				{
					broadcast_status_effects(victim_id, list, now);
				}
				note_victim(std::format(
					"{} [{}] status {} {} ({} ms)", label, describe_status_source(source), outcome.status_effect_id,
					applied ? "applied"
					        : (rival != nullptr
					               ? std::format("refused - '{}' holds exclusive group {}", rival->internal_name,
					                             status->exclusive_group)
					               : std::string("refused by reapply policy")),
					outcome.duration_ms));
				break;
			}
			case game::outcome_kind::remove_status:
			{
				// IT READS THE ROLL NOW, AND IT DID NOT BEFORE (2026-09-08). `chance_pct` is on every outcome
				// row, and this was the one kind whose resolver never consulted it - so a designer authoring a
				// 50% Cancellation would have got a dispel that landed every single time, with nothing
				// anywhere saying the column had been ignored. That is the exact shape of bug this project has
				// now found four times (roll_group, speed_scale_pct, castable_in_no_damage_zone and the two
				// illusion flags): a seeded column read by nobody, indistinguishable from one read correctly.
				//
				// INERT TODAY, deliberately. All sixteen seeded remove_status rows carry 100, so this changes
				// no live spell; it means the column starts working the day somebody authors it, instead of
				// starting to be debugged that day.
				if (resisted)
				{
					announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
					                  application.direct);
					note_victim(std::format("{} status {} removal resisted", label, outcome.status_effect_id));
					break;
				}
				std::vector<active_status>& list =
					victim_player != nullptr ? victim_player->statuses : victim_npc->statuses;
				const std::size_t before = list.size();
				std::erase_if(list, [&outcome](const active_status& live)
				              { return live.status_effect_id == outcome.status_effect_id; });
				const bool removed = list.size() != before;
				if (removed)
				{
					broadcast_status_effects(victim_id, list, now);
				}
				note_victim(std::format("{} status {} {}", label, outcome.status_effect_id,
				                        removed ? "removed" : "not carried"));
				break;
			}
			case game::outcome_kind::restore_pool:
			{
				if (resisted)
				{
					announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
					                  application.direct);
					note_victim(std::format("{} restore resisted", label));
					break;
				}
				if (!on_logical_tile)
				{
					// the straddle's other half. Not a miss - the same beat's application on the tile this
					// entity is logically standing on pays it in full.
					note_victim(std::format("{} skip restore off the logical tile", label));
					break;
				}
				const auto pool = static_cast<game::stat_pool>(outcome.pool);
				// NOT paid() - see on_logical_tile above: a restore reaches you or it does not.
				const int amount = roll_outcome_magnitude(outcome, pending.caster_stats);
				if (pool == game::stat_pool::hp)
				{
					// hp goes down THE health path, never a second one. The redundancy against outcome_kind
					// heal is deliberate (spells.md 4.38) - what is not acceptable is a second way to move hp,
					// so this is the same call heal makes, and it reports the same way.
					const int hp_before =
						victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
					if (victim_player != nullptr)
					{
						apply_health_delta(*victim_player, amount, health_source{&caster, caster_id}, nullptr,
						                   now);
					}
					else
					{
						apply_health_delta(*victim_npc, amount, health_source{&caster, caster_id}, nullptr, now);
					}
					const int hp_after =
						victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
					note_victim(std::format("{} restore hp {} (applied {}) {}->{}", label, amount,
					                        hp_after - hp_before, hp_before, hp_after));
					hb::shared::net::spell_hit hit;
					hit.cast_id = pending.cast_id;
					hit.caster_id = caster_id;
					hit.target_id = victim_id;
					hit.spell_id = static_cast<std::uint16_t>(spell.id);
					hit.element = static_cast<std::uint8_t>(spell.element);
					hit.result = static_cast<std::uint8_t>(game::spell_hit_result::landed);
					hit.killed = 0;
					hit.amount = -(hp_after - hp_before); // healing rides as a NEGATIVE amount (4.32)
					broadcast_spell_hit(hit);
					break;
				}
				// MP AND SP DO NOT REPORT THROUGH spell_hit, and that is a decision rather than an omission.
				// The frozen packet (4.32) carries no pool selector, so a negative amount on it means exactly
				// one thing to the client - a green HP heal number - and a stamina spell drawing "+14 health"
				// would be a lie about which bar moved. Worse, MP and SP are OWNER-PRIVATE on this wire (they
				// travel only in vitals_update, never broadcast the way entity_hp is), so putting the figure
				// on a broadcast message would leak a pool nothing else exposes. A `landed` hit with amount 0
				// would buy nothing but a spurious flinch (the client shows no number for 0).
				//
				// THE PLAYER STILL SEES IT WORK: apply_pool_delta streams vitals_update to the recipient, so
				// their stamina or mana bar moves the instant the beat lands, and every observer already sees
				// the spell's own beat visual from spell_cast_resolved. A floating "+N SP" number would need a
				// pool byte on spell_hit - a client + server pair change, proposed in the report, not taken
				// one-sidedly here.
				const int applied = victim_player != nullptr ? apply_pool_delta(*victim_player, pool, amount)
				                                            : apply_pool_delta(*victim_npc, pool, amount);
				note_victim(std::format("{} restore {} {} (applied {})", label, stat_pool_name(outcome.pool),
				                        amount, applied));
				break;
			}
			case game::outcome_kind::drain_pool:
			{
				// --- STAMINA DRAIN (#11): *"literally opposite of Stamina Recovery"* (spells.md 4.50 item 5) ---
				//
				// IT IS restore_pool WITH THE SIGN FLIPPED AND NOTHING ELSE, which is what apply_pool_delta was
				// deliberately written SIGNED for. There is no second pool path here and there must never be
				// one: the clamp, the "what was actually applied" read and the vitals push all live in that one
				// function, and a drain that reimplemented any of them would be free to disagree with the
				// restore about what a full or an empty pool means.
				//
				// BUT IT IS NOT A RESTORE IN ITS ARITHMETIC, and the two differences are the whole of this
				// case. Both come from the same question - is this a QUANTITY of harm, or a state change?
				//
				//   IT GRAZES (paid()), where a restore pays in full on the logical tile. The graze exists so a
				//   damage corridor cannot be dodged by timing a step onto a tile boundary (4.4b); that
				//   incentive is exactly as real for a drain as for a hit, and a restore is exempt only because
				//   nobody dodges a buff. Two half-shares of a straddling target sum to one full drain.
				//   IT FALLS OFF INTO SPLASH (splash_damage_pct), which the column's own note in
				//   spell_service.h singles this kind out as the one unbuilt kind that should read on the day
				//   it got a resolver. A drain is harm, and harm at the edge of an area is weaker harm; a
				//   restore is not, which is why the restore case deliberately does not read it.
				//
				// IT SPENDS NO HIT BUDGET, matching every non-`damage` kind (the block above the switch): the
				// caps count HITS and a drain is not one. Stamina Drain is single-target, so nothing is
				// reachable today either way - but the rule is the rule for the same reason it was for the
				// Chill rider, and a drain quietly eating a spell's damage budget would be that bug again.
				if (resisted)
				{
					announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
					                  application.direct);
					note_victim(std::format("{} drain resisted", label));
					break;
				}
				const auto pool = static_cast<game::stat_pool>(outcome.pool);
				if (pool == game::stat_pool::hp)
				{
					// UNREACHABLE - the boot validator drops a drain_pool row on hp, because draining hp is
					// DAMAGE and damage has a path this kind does not have (mitigation, the brand, the kill).
					// Restated here so the resolver says why rather than letting apply_pool_delta's generic
					// "an hp change reached apply_pool_delta" warning be the only explanation on the day some
					// future loader lets one through.
					note_victim(std::format("{} skip drain on hp - author it as outcome_kind::damage", label));
					break;
				}
				const int rolled = roll_outcome_magnitude(outcome, pending.caster_stats);
				const int splashed = application.direct
					                     ? rolled
					                     : splash_scaled_magnitude(rolled, outcome.splash_damage_pct);
				const int amount = paid(splashed);
				const int applied = victim_player != nullptr ? apply_pool_delta(*victim_player, pool, -amount)
				                                            : apply_pool_delta(*victim_npc, pool, -amount);
				// NO spell_hit, for exactly the reason the restore case gives for mp and sp: the frozen packet
				// carries no pool selector, so a number on it means "health" to the client and a stamina drain
				// reporting "-14 health" would be a lie about which bar moved. MP and SP are also OWNER-PRIVATE
				// on this wire (vitals_update only, never broadcast), so putting the figure on a broadcast
				// message would leak a pool nothing else exposes. The victim sees their own bar fall the
				// instant the beat lands, which apply_pool_delta streams.
				note_victim(std::format("{} drain {} {} (applied {}){}", label, stat_pool_name(outcome.pool),
				                        amount, -applied, application.direct ? "" : " SPLASH"));
				break;
			}
			case game::outcome_kind::teleport:
			{
				// --- RECALL (#12): *"similar to what escape on the client does right now, except it's an
				//     explicit spell"* (spells.md 4.50 item 6) ---
				//
				// IT IS THE SAME recall_player THE ESCAPE KEY USED TO CALL, deliberately and to the letter -
				// reusing rather than duplicating is what stops "the spell" and "the key" from being two
				// teleports that drift. It resolves the caster's faction-home town, picks a RANDOM spawn point
				// of it, and warps through perform_warp - map switch, AOI re-stream, persist.
				//
				// THE SERVER SIDE NO LONGER DEPENDS ON ESCAPE AT ALL, which is the other half of item 6: *"Once
				// this is implemented Escape should now do nothing except cancel things."* recall_request
				// (0x00B5) is retired (2026-09-15, this same change) rather than merely unread - the client
				// stopped sending it once the spell shipped, and the wire id is permanently dead (see the
				// message_id enum). This is now the ONLY caller of recall_player.
				//
				// A STATE CHANGE, NOT A QUANTITY - so it follows the restore's rule rather than the damage
				// rule: no graze (you are either moved or you are not) and once only, on the LOGICAL tile, or a
				// straddling target would be warped by both halves of their own step.
				if (resisted)
				{
					announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
					                  application.direct);
					note_victim(std::format("{} teleport resisted", label));
					break;
				}
				if (!on_logical_tile)
				{
					note_victim(std::format("{} skip teleport off the logical tile", label));
					break;
				}
				if (victim_player == nullptr)
				{
					// A creature has no home town and no recall point to resolve. Skipping is the honest
					// answer: warping it to the CASTER'S town would be this resolver inventing a destination
					// the data never named.
					note_victim(std::format("{} skip teleport on a creature (no recall point)", label));
					break;
				}
				// AFTER THIS LINE THE VICTIM IS SOMEWHERE ELSE, including possibly on another map, and the
				// beats still queued for this cast keep resolving on the map the cast was made on
				// (pending.map_name) - so a recalled target simply stops being found by them. That is the same
				// property a walked-out target already has and needs no special handling.
				const std::string from_map = victim_player->map_name;
				const int from_x = victim_player->entity.tile_x();
				const int from_y = victim_player->entity.tile_y();
				recall_player(*victim_player);
				note_victim(std::format("{} teleport '{}' ({},{}) -> '{}' ({},{})", label, from_map, from_x,
				                        from_y, victim_player->map_name, victim_player->entity.tile_x(),
				                        victim_player->entity.tile_y()));
				break;
			}
			case game::outcome_kind::scan_vitals:
			{
				// --- SCAN (#67): *"just something to ask the server what the entity's HP and MP values are"*
				//     (the user; spells.md 4.60) ---
				//
				// THE RESIST IS THE WHOLE OF ITS COUNTERPLAY and it is kept for that reason: the 1999 handler
				// gates the scan behind bCheckResistingMagicSuccess (Game.cpp:19379-19398), so a scan is never
				// guaranteed, and `resisted` here is the same per-target chance roll every other outcome uses.
				//
				// PLAYERS AND NPCS BOTH ANSWER, which the original also does - the NPC branch reads m_iMana
				// where the player branch reads m_iMP. A creature has no SP at all, and neither does the
				// answer: the user asked for HP and MP.
				//
				// THE CASTER ALONE HEARS IT. Observers see the cast happen (spell_cast_resolved's beats) and
				// never the numbers - 1999's own split, and the reason this needs no broadcast.
				//
				// NO GRAZE AND NO LOGICAL-TILE GATE, because neither means anything for a QUESTION: half of a
				// target still has one hp value, and reading it twice on a straddle would just send the same
				// answer twice. The de-duplication that matters is per-cast and is the single-target shape of
				// the spell itself.
				if (resisted)
				{
					announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
					                  application.direct);
					note_victim(std::format("{} scan RESISTED", label));
					break;
				}
				const int hp = victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
				const int max_hp = victim_player != nullptr ? victim_player->max_hp : victim_npc->max_hp;
				const int mp = victim_player != nullptr ? victim_player->current_mp : victim_npc->current_mp;
				const int max_mp = victim_player != nullptr ? victim_player->max_mp : victim_npc->max_mp;
				// THE NAME GOES RAW. It is SERVER-AUTHORED content - a character's own name, or a creature's
				// internal_name - and by rule it travels as the internal name and is resolved (or shown raw)
				// by the client, never pre-localized here.
				const std::string& subject_name =
					victim_player != nullptr ? victim_player->name : victim_npc->internal_name;
				send_scan_result(caster, victim_id, subject_name, hp, max_hp, mp, max_mp);
				note_victim(std::format("{} scan hp {}/{} mp {}/{}", label, hp, max_hp, mp, max_mp));
				break;
			}
			case game::outcome_kind::damage_durability:
			{
				// --- ARMOR BREAK (#66): "25% total per item durability on 3 random items" (spells.md 4.50
				//     item 31) ---
				//
				// TWO EXISTING COLUMNS CARRY THE WHOLE SPELL. magnitude is the PERCENT OF MAXIMUM durability
				// taken off each piece; quantity is how many worn pieces are picked. Both are DATA precisely
				// because both are what a balance pass would move - "so 4 strikes of this can potentially strip
				// an item off of the player" is the user reading 25 and 3 off a design, not off a C++ header.
				//
				// PERCENT OF MAXIMUM, NOT OF REMAINING, and that is what makes the user's arithmetic true. Off
				// the remaining value, 25% four times leaves 32% of the bar and strips nothing ever; off the
				// maximum it is a fixed quarter each time and the fourth strike breaks the piece. Their
				// sentence is the specification of which one this is.
				//
				// THE BREAK IS THE SYSTEM'S JOB, NOT THIS RESOLVER'S. wear_item is the one place durability
				// reaches zero, and unequipping there is a rule every source inherits (the user, 2026-09-08:
				// "The auto-unequip should be at system level because we don't want players walking around
				// with broken armor and still using them"). This outcome spends durability through that exact
				// path and does nothing about breakage itself - which is why "4 strikes strips an item" is a
				// consequence rather than a feature anybody had to write twice.
				if (resisted)
				{
					announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
					                  application.direct);
					note_victim(std::format("{} armor break RESISTED", label));
					break;
				}
				if (victim_player == nullptr)
				{
					// A CREATURE HAS NO EQUIPMENT. Its defence is a template number, not worn pieces, so there
					// is nothing here to wear down and nothing to unequip. Silent-but-noted rather than an
					// error: an area Armor Break sweeping a mixed crowd legitimately meets both kinds.
					note_victim(std::format("{} skip armor break on a creature (no worn equipment)", label));
					break;
				}
				if (!on_logical_tile)
				{
					// the straddle's other half - the same beat's application on the tile this player is
					// logically standing on does the wear in full. Durability is a STATE CHANGE, not a
					// quantity of damage, so it is never grazed (the rule apply_status and the restores use).
					note_victim(std::format("{} skip armor break off the logical tile", label));
					break;
				}
				// COLLECT, THEN WEAR - and the collection is by POINTER into the live inventory, exactly as
				// apply_armor_wear does. Gathering first is what lets the random pick be over the whole worn
				// set rather than a biased walk, and it is why an already-broken piece is excluded here rather
				// than being picked and then silently skipped by wear_item.
				std::vector<hb::shared::net::inventory_item*> worn;
				for (hb::shared::net::inventory_item& item : victim_player->inventory)
				{
					if (item.location == location_equipped && item.max_durability > 0 &&
					    item.current_durability > 0)
					{
						worn.push_back(&item);
					}
				}
				if (worn.empty())
				{
					note_victim(std::format("{} armor break found nothing destructible equipped", label));
					break;
				}
				// EVERY ITEM TYPE, not just armor. The user said "an attack on players equipped items" - a
				// weapon and a shield are equipped items, and apply_armor_wear's armor/clothing filter is
				// there because a MELEE BLOW lands on armour. A spell that shatters gear has no such reason to
				// spare the sword.
				const int percent = std::clamp(roll_outcome_magnitude(outcome, pending.caster_stats), 0,
				                               static_cast<int>(percent_full));
				// HOW MANY PIECES, capped at what is actually worn: a quantity of 3 on a player wearing two
				// pieces hits both once, never one of them twice. Enforced by REMOVING each pick from the
				// pool, which is also what makes "3 random items" mean three DIFFERENT items.
				const int wanted = std::max(1, outcome.quantity);
				const int picks = std::min(wanted, static_cast<int>(worn.size()));
				int broke = 0;
				int worn_count = 0;
				for (int pick = 0; pick < picks; ++pick)
				{
					const std::size_t index =
						static_cast<std::size_t>(m_roll.range(0, static_cast<int>(worn.size()) - 1));
					hb::shared::net::inventory_item* piece = worn[index];
					worn.erase(worn.begin() + static_cast<std::ptrdiff_t>(index));
					// AT LEAST ONE POINT whenever the spell landed and the percentage is non-zero: a 25% bite
					// out of a 3-durability trinket must not round to nothing and make the spell look broken on
					// exactly the cheapest gear.
					const int amount = std::max(percent > 0 ? 1 : 0,
					                            static_cast<int>(piece->max_durability) * percent /
					                                static_cast<int>(percent_full));
					if (amount <= 0)
					{
						continue;
					}
					// THE POINTER IS RE-READ AFTER THE CALL, not held across it: wear_item may unequip the
					// piece, which changes its location but never moves the vector (a break flips a field, it
					// does not erase an entry), so the reference stays valid - and this comment is here so a
					// future change that DOES erase is forced to notice.
					wear_item(*victim_player, *piece, amount);
					++worn_count;
					if (piece->current_durability == 0)
					{
						++broke;
					}
				}
				note_victim(std::format("{} armor break {}% off {} piece(s), {} broke", label, percent,
				                        worn_count, broke));
				break;
			}
			case game::outcome_kind::create_item:
			{
				// ONLY THE BAG-GRANTING FORM REACHES HERE. A tile-targeted create_item places an item on the
				// ground and has nothing to do with who is standing on the tile, so it was applied above the
				// occupant loop and returned - which is also why it is the only outcome that has to work on an
				// EMPTY tile, where this loop does not run at all.
				if (resisted)
				{
					announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
					                  application.direct);
					note_victim(std::format("{} create_item resisted", label));
					break;
				}
				if (victim_player == nullptr)
				{
					// a creature has no inventory to put it in, and spilling it on the floor instead would be
					// this resolver quietly deciding the spell meant something else
					note_victim(std::format("{} skip create_item on a creature (no inventory)", label));
					break;
				}
				if (!on_logical_tile)
				{
					note_victim(std::format("{} skip create_item off the logical tile", label));
					break;
				}
				const item_definition* def = m_items.definition_of(outcome.item_id);
				if (def == nullptr)
				{
					note_victim(std::format("{} skip create_item {} not in the item catalog", label,
					                        outcome.item_id));
					break;
				}
				// THE FULL BAG, and it is ALL OR NOTHING. The three options were spill to the ground, refuse,
				// and grant partially; this refuses, for the reasons the other two fail:
				//
				//   - a PARTIAL grant charges full mana for an arbitrary fraction with nothing to explain it,
				//     and it would silently become the rule the moment a stack half-fitted;
				//   - SPILLING would overrule the authored row. This outcome named an ENTITY as its target,
				//     which is precisely how a spell says "into their hands"; a spell that means "onto the
				//     floor" says so with a tile target and takes the ground path above. Falling back from one
				//     to the other would make the two indistinguishable in the data.
				//
				// Refusing matches what every other acquisition path in this server already does with a full
				// bag: the shop buy and the pickup both answer notice_code::inventory_full and grant nothing.
				// AND IT IS CHECKED TWICE: once at the release gate BEFORE the mana is spent (handle_spell_release,
				// for a caster-targeted grant, which is the case a player actually hits), and here for the two
				// the gate cannot honestly judge - an ALLY-targeted grant, and a bag that filled during the
				// wind-up. Reaching this line therefore means the cost was already paid, which is why the gate
				// exists at all.
				//
				// Currency is exempt from the cap exactly as it is on the pickup path: gold stacks freely and
				// never counts against the bag.
				const bool is_currency = def->item_type == static_cast<int>(game::item_type::currency);
				if (!is_currency &&
				    bag_item_load(*victim_player) + outcome.quantity > m_ground.inventory_item_max)
				{
					send_action_notice(*victim_player, hb::shared::net::notice_code::inventory_full);
					note_victim(std::format("{} skip create_item '{}' x{} - bag full ({}/{})", label,
					                        def->item_name, outcome.quantity, bag_item_load(*victim_player),
					                        m_ground.inventory_item_max));
					break;
				}
				const int granted = grant_item(*victim_player, *def, outcome.quantity, def->max_durability);
				if (granted > 0)
				{
					send_inventory_snapshot(*victim_player);
				}
				note_victim(std::format("{} create_item '{}' x{} (granted {})", label, def->item_name,
				                        outcome.quantity, granted));
				// AUDITED at info, like a shop purchase: this is an item entering the world out of nothing,
				// and a duplication fault would otherwise leave no trace anywhere.
				log::info("spell audit: '{}' (character {}) CREATED {}x '{}' via '{}' cast {}",
				          victim_player->name, victim_player->character_id, granted, def->item_name,
				          spell.spell_name, pending.cast_id);
				break;
			}
			case game::outcome_kind::none:
				// A COSMETIC OUTCOME, AND IT IS FINISHED (spells.md 4.50 item 4). `none` applies nothing BY
				// DESIGN - it exists so a spell can draw without doing anything, which is the only shape
				// Celebrating Light's firework can take, since beats are emitted per outcome and a set with no
				// outcomes resolves with zero beats (no sprite and no sound on the client).
				//
				// ITS OWN CASE, NOT THE `default` BELOW, and that is the whole point of writing it out. The
				// default says "has no resolver yet", which is true of drain_pool and summon and is a LIE here:
				// nothing is missing, and a per-victim note saying otherwise on every target of a firework
				// would send a later reader hunting for a resolver that must never exist.
				//
				// The BEAT it draws was already emitted at schedule time (resolve_spell_cast reads beat_mode
				// outside this switch), so there is genuinely nothing left to do here. Silent: an outcome that
				// applies nothing has nothing to report about a victim, and the boot validator has already
				// refused the one `none` row that would also draw nothing.
				break;
			default:
				// EVERY OUTCOME KIND NOW HAS A RESOLVER, so what reaches here is one of exactly two things and
				// neither is "not built yet":
				//
				//   satiate_hunger - an ITEM outcome that no spell may carry (the validator refuses it), held
				//                    in the shared enum only so the two vocabularies stay number-identical;
				//   an unknown code - a world.db newer than this binary, which the validator also drops.
				//
				// It stays as the honest second half of the boot validator either way: an outcome that did not
				// apply says so once, rather than silently pretending to have applied. The three kinds handled
				// ABOVE the occupant loop (create_item on a tile, summon, resurrect) never reach this switch at
				// all - they return before the loop runs.
				log::debug("spells: '{}' outcome {} kind {} has no resolver", spell.spell_name, outcome.id,
				           outcome.kind);
				note_victim(std::format("{} skip kind {} has no resolver", label,
				                        outcome_kind_name(outcome.kind)));
				break;
			}
		}
	}

	// --- PERSISTENT GROUND FIELDS (.claude/design/plans/ground_fields.md) ---

	void world_runtime::collect_field_cell_offsets(int shape, int width, int height,
	                                               hb::shared::game::direction facing,
	                                               std::vector<hb::shared::game::tile_coord>& offsets,
	                                               bool& truncated)
	{
		offsets.clear();
		truncated = false;
		// AN EVEN COUNT CANNOT BE CENTRED EXACTLY, and this is the whole of the arbitrary choice in this
		// geometry: the extra cell goes on the POSITIVE side. width 5 -> -2..+2, width 4 -> -1..+2, width 1 ->
		// 0..0. Stated once here and in spell_service.h's column comment so it cannot be re-decided differently
		// somewhere else. field_width / field_height are FULL TILE COUNTS, not half-extents - the one place in
		// this schema where that is true.
		const auto low = [](int count) { return -((count - 1) / 2); };
		const auto high = [&low](int count) { return count - 1 + low(count); };
		// THE CLAMP IS ON THE OFFSET LIST, not on the authored width and height (spell_service.h's
		// max_field_cells). Every cell becomes its own ground_field_appeared, so this is a bound on the WIRE:
		// a mis-authored 40x40 would be 1600 messages to every observer in range, in one frame. Stopping here
		// truncates the SHAPE rather than shrinking it evenly, which is deliberate - a truncated shape is
		// recognisable as truncated, while a silently scaled-down one looks authored.
		const auto push = [&offsets, &truncated](int dx, int dy)
		{
			if (offsets.size() >= static_cast<std::size_t>(max_field_cells))
			{
				truncated = true;
				return;
			}
			offsets.push_back({dx, dy});
		};

		switch (shape)
		{
		case field_shape_rect:
			for (int dy = low(height); dy <= high(height); ++dy)
			{
				for (int dx = low(width); dx <= high(width); ++dx)
				{
					push(dx, dy);
				}
			}
			break;
		case field_shape_wall:
		{
			// ACROSS THE CAST, never along it. `field_height` is deliberately unread on a wall - a wall is a
			// line, and a second dimension on it would be a rectangle wearing a wall's name.
			const hb::shared::game::tile_delta across = perpendicular_of(facing);
			for (int i = low(width); i <= high(width); ++i)
			{
				push(i * across.dx, i * across.dy);
			}
			break;
		}
		default:
			// field_shape_none, or a value the boot validator would have dropped the row for. Emitting nothing
			// is the safe direction: a field that places no cells does nothing, where a guessed shape would lay
			// real hazard on tiles nobody authored.
			break;
		}
	}

	bool world_runtime::spell_places_a_field(const spell_definition& spell)
	{
		namespace game = hb::shared::game;

		// ONE ROW IS ENOUGH. A set may hold a place_field beside ordinary damage - nothing forbids a spell that
		// burns on impact AND leaves a fire behind - and such a spell is still a field spell for the purposes
		// of the safe-mode gate, because the thing the gate objects to is the hazard it leaves on the ground.
		return std::any_of(spell.outcomes.begin(), spell.outcomes.end(),
		                   [](const spell_outcome_def& outcome)
		                   {
			                   return static_cast<game::outcome_kind>(outcome.kind) ==
			                          game::outcome_kind::place_field;
		                   });
	}

	bool world_runtime::zone_refuses_spell(int category, bool zone_forbids, bool castable_in_no_damage_zone)
	{
		namespace game = hb::shared::game;

		// THREE TERMS, ANDed, AND THE THIRD IS THE ONE THAT DID NOT EXIST IN CODE (spells.md 4.57).
		//
		//   category offensive          - a no-damage zone has no opinion about a heal or a ward. This term is
		//                                 unchanged and is why Cancellation is caught at all: it is genuinely
		//                                 offensive (it needs the permission gate and the criminal brand) and
		//                                 genuinely harmless, and `category` is a single value that cannot say
		//                                 both. That contradiction is the whole reason the column was added.
		//   zone_forbids                - the caller's world question: the map's damage_allowed, or either the
		//                                 caster's or the aim tile's per-tile nodamage bit.
		//   !castable_in_no_damage_zone - THE AUTHORED EXEMPTION. Default 0 = refused, so a spell nobody
		//                                 thought about is kept out of town and a forgotten flag costs a
		//                                 convenience rather than letting damage in.
		//
		// AN EXEMPT SPELL IS EXEMPT WHEREVER IT IS CAST. There is no partial answer - no "exempt from the map
		// flag but not the tile flag" - because the flag states a decision about the SPELL and the zone terms
		// are three spellings of one world state.
		return category == static_cast<int>(game::spell_category::offensive) && zone_forbids &&
		       !castable_in_no_damage_zone;
	}

	bool world_runtime::field_tick_may_strike(bool offensive, bool safe_attack, bool can_target_friendly,
	                                          bool victim_is_caster,
	                                          hb::shared::game::attack_permission permission)
	{
		namespace game = hb::shared::game;

		// THE CASTER, STANDING IN THEIR OWN FIELD. No question is asked and no flag is consulted: not
		// can_target_self, not safe attack, not the permission verdict. A placed field is a thing on the map,
		// not an attack its caster is making, so there is nothing here for an attack-mode toggle to exempt.
		// Removing this branch does NOT restore the old behaviour - it hands the caster back to the permission
		// gate, which answers needs_force against their own identity and exempts them again by another road.
		if (victim_is_caster)
		{
			return true;
		}
		// A NON-OFFENSIVE FIELD ASKS NOBODY. A healing or warding patch of ground reaches whoever stands on it,
		// exactly as the beat resolver treats a non-offensive cast.
		if (!offensive)
		{
			return true;
		}
		// EVERYBODY ELSE IS JUDGED EXACTLY AS THEY WERE. Safe attack still decides whether a field may strike a
		// protectable third party, from the snapshot taken at the release - one placement is judged under one
		// set of rules for its whole life, and only the CASTER'S half of that snapshot stopped mattering.
		if (permission == game::attack_permission::forbidden)
		{
			return false;
		}
		if (permission == game::attack_permission::needs_force && (safe_attack || !can_target_friendly))
		{
			return false;
		}
		return true;
	}

	const world_runtime::ground_field* world_runtime::find_ground_field(std::uint32_t field_id) const
	{
		for (const ground_field& field : m_ground_fields)
		{
			if (field.field_id == field_id)
			{
				return &field;
			}
		}
		return nullptr;
	}

	hb::shared::net::ground_field_appeared world_runtime::make_ground_field_appeared(
		const ground_field& field, const ground_field_cell& cell, double now)
	{
		hb::shared::net::ground_field_appeared message;
		message.field_cell_id = cell.cell_id;
		message.field_id = field.field_id;
		message.x = static_cast<std::int16_t>(cell.x);
		message.y = static_cast<std::int16_t>(cell.y);
		message.spell_id = static_cast<std::uint16_t>(field.spell_id);
		// AGE AND REMAINING ARE BOTH DERIVED FROM `now`, which is what lets ONE message serve placement and
		// stream-in. At placement now == placed_at, so age is 0 and the client plays the intro; to an observer
		// arriving at second 12 the same message carries 12000 and the client enters the repeating stage at
		// that offset instead of replaying an intro for a fire that has been burning since before they looked.
		//
		// Clamped at 0 rather than allowed to go negative: `now` is the sweep's clock and a cell can be read a
		// hair past its own expiry between the tick and the reap.
		const auto to_ms = [](double seconds)
		{
			return static_cast<std::uint32_t>(std::max(0.0, seconds) * milliseconds_per_second);
		};
		message.age_ms = to_ms(now - cell.placed_at);
		message.remaining_ms = to_ms(cell.expires_at - now);
		// PRESENTATION ONLY, and 0 when the caster is gone - the client must never treat this as a live lookup,
		// because a field outlives its caster by design.
		message.caster_id = find_session(field.caster_id) != nullptr ? field.caster_id : 0;
		return message;
	}

	void world_runtime::broadcast_ground_field_vanished(std::uint32_t cell_id,
	                                                    hb::shared::game::field_vanish_reason reason)
	{
		hb::shared::net::ground_field_vanished message;
		message.field_cell_id = cell_id;
		message.reason = static_cast<std::uint8_t>(reason);
		const hb::shared::net::message packed = message.serialize();
		for (client_session& observer : m_clients)
		{
			if (observer.entered && known_contains(observer.known_field_cell_ids, cell_id))
			{
				observer.conn.queue_message(packed);
				std::erase(observer.known_field_cell_ids, cell_id);
			}
		}
	}

	void world_runtime::stream_ground_fields(client_session& observer)
	{
		namespace game = hb::shared::game;
		const int ox = observer.entity.tile_x();
		const int oy = observer.entity.tile_y();
		const double now = m_now_seconds;

		// THE EXACT SHAPE OF stream_ground_items, and the differences are the two things a field has that an
		// item does not: the appeared message is time-dependent (age_ms), and the vanish carries a REASON.
		std::unordered_set<std::uint32_t> in_range_ids;
		in_range_ids.reserve(m_ground_field_cells.size());
		for (const ground_field_cell& cell : m_ground_field_cells)
		{
			const ground_field* field = find_ground_field(cell.field_id);
			if (field == nullptr || field->map_name != observer.map_name)
			{
				continue;
			}
			if (game::chebyshev_distance(ox, oy, cell.x, cell.y) > object_aoi_radius_tiles)
			{
				continue;
			}
			in_range_ids.insert(cell.cell_id);
			if (known_contains(observer.known_field_cell_ids, cell.cell_id))
			{
				continue;
			}
			observer.conn.queue_message(make_ground_field_appeared(*field, cell, now).serialize());
			observer.known_field_cell_ids.push_back(cell.cell_id);
		}

		// LEFT THE INTEREST AREA, WHICH IS NOT AN EXPIRY, and this is the whole reason `reason` is on the
		// message. The cell is still burning; it is simply out of view. Sending `expired` here would play the
		// outro - a wall dying on screen while it still burns behind the player who walked away.
		for (std::size_t i = 0; i < observer.known_field_cell_ids.size();)
		{
			const std::uint32_t id = observer.known_field_cell_ids[i];
			if (in_range_ids.contains(id))
			{
				++i;
				continue;
			}
			hb::shared::net::ground_field_vanished message;
			message.field_cell_id = id;
			message.reason = static_cast<std::uint8_t>(game::field_vanish_reason::left_area);
			observer.conn.queue_message(message.serialize());
			observer.known_field_cell_ids[i] = observer.known_field_cell_ids.back();
			observer.known_field_cell_ids.pop_back();
		}
	}

	std::size_t world_runtime::place_ground_field(client_session& caster, const spell_definition& spell,
	                                              const spell_outcome_def& outcome, int aim_x, int aim_y,
	                                              std::uint32_t cast_id, double now, std::string& note)
	{
		namespace game = hb::shared::game;

		// THE PAYLOAD IS COPIED, NEVER POINTED AT. The boot validator already proved this set exists and that
		// every row in it is legal for a field, so a null here means the catalog was rebuilt by a cache
		// force-push between that check and this cast - which is exactly the case pending_cast's spell copy
		// exists for, one level up and one second long. A field lives thirty times longer.
		const std::vector<spell_outcome_def>* payload = m_spells.outcome_set(outcome.field_outcome_set_id);
		if (payload == nullptr || payload->empty())
		{
			note = std::format(" | field NOT PLACED - outcome set {} is gone from the catalog",
			                   outcome.field_outcome_set_id);
			log::warning("fields: '{}' cast {} names field outcome set {} which is no longer in the catalog - "
			             "nothing placed",
			             spell.spell_name, cast_id, outcome.field_outcome_set_id);
			return 0;
		}
		const game::map_data* map = m_maps.map_of(caster.map_name);
		if (map == nullptr)
		{
			note = " | field NOT PLACED - no map";
			return 0;
		}

		// THE WALL'S AXIS IS direction_to(caster, aim), NOT cGetNextMoveDir AND NOT THE CASTER'S STORED FACING
		// (.claude/design/effects/staged.md:117-120, which settled this and binds this side). The client draws its
		// staged wall in facing space from the same direction, so the drawn pattern and the damaged pattern are
		// one list. A caster aiming at their own tile has no direction at all - direction_to answers `south`
		// for a zero delta - so the wall lays east-west there rather than refusing; it is a degenerate aim, not
		// an error, and it is named in the record.
		const bool degenerate_aim = aim_x == caster.entity.tile_x() && aim_y == caster.entity.tile_y();
		const game::direction facing =
			game::direction_to(caster.entity.tile_x(), caster.entity.tile_y(), aim_x, aim_y);

		std::vector<game::tile_coord> offsets;
		bool truncated = false;
		collect_field_cell_offsets(outcome.field_shape, outcome.field_width, outcome.field_height, facing,
		                           offsets, truncated);

		// --- THE PER-CELL GATES (ground_fields.md 9) ---
		//
		// APPLIED TO EACH CELL, because a field straddles boundaries a single aim tile cannot: the aim can pass
		// every gate the cast has while two of the wall's five cells are inside a building. This is the whole
		// reason the gates are here and not at the release.
		int refused_bounds = 0;
		int refused_blocked = 0;
		int refused_nodamage = 0;
		int replaced = 0;
		std::vector<game::tile_coord> keep;
		keep.reserve(offsets.size());
		for (const game::tile_coord& offset : offsets)
		{
			const int x = aim_x + offset.x;
			const int y = aim_y + offset.y;
			if (!map->in_bounds(x, y))
			{
				++refused_bounds;
				continue;
			}
			// BLOCKED TILES ARE REFUSED FOR ALL FOUR FIELD TYPES, diverging from 1999 which checked walkability
			// for FIRE alone (Game.cpp's DEF_MAGICTYPE_CREATE_DYNAMIC) - which is exactly why 1999 poison
			// clouds hang inside buildings and inside walls. A hazard on a tile nobody can enter cannot hurt
			// anybody and cannot be walked around either; it is scenery that lies about being dangerous.
			//
			// THE GATE'S PURPOSE IS "NO FIELD WHERE A PLAYER CANNOT STAND", so the predicate is the one
			// MOVEMENT uses - is_passable, which refuses blocked AND water - and not is_walkable, which
			// refuses blocked alone. ground_fields.md 9 names is_walkable and that was taken literally at
			// first; it put fire on water, a cell nothing can ever step onto, which is exactly the "scenery
			// that lies about being dangerous" the paragraph above exists to prevent. One predicate, one
			// question: can somebody be standing here to be burned?
			if (!map->is_passable(x, y))
			{
				++refused_blocked;
				continue;
			}
			// A NO-DAMAGE ZONE REFUSES THE CELL RATHER THAN NEUTERING IT. The alternative - place it and let
			// every tick resolve to nothing - would put a burning wall across a town gate that hurts no one,
			// which is a picture that lies in the other direction.
			if (map->is_nodamage(x, y))
			{
				++refused_nodamage;
				continue;
			}
			keep.push_back({x, y});
		}

		if (keep.empty())
		{
			// EVERY CELL REFUSED. The mana is already spent and the cast does nothing, exactly as in 1999.
			// LOGGED, AND NO NOTICE IS SENT: the cast's own gates all passed - the aim was legal, the range was
			// legal, the target tile was legal - so an action_notice arriving after the wind-up finished reads
			// to a player as a bug rather than as a refusal (ground_fields.md 9).
			note = std::format(" | field NOT PLACED - all {} cell(s) refused ({} off-map, {} not passable, {} "
			                   "no-damage zone)",
			                   offsets.size(), refused_bounds, refused_blocked, refused_nodamage);
			log::info("fields: '{}' cast {} by {} at ({},{}) on '{}' placed NOTHING - every one of its {} "
			          "cell(s) was refused ({} off-map, {} not passable, {} no-damage). The mana is spent and "
			          "the cast does nothing, which is the 1999 behaviour",
			          spell.spell_name, cast_id, caster.entity.id(), aim_x, aim_y, caster.map_name,
			          offsets.size(), refused_bounds, refused_blocked, refused_nodamage);
			return 0;
		}

		// --- 6a: ONE PER TILE PER GROUP, AND THE NEWEST WINS ---
		//
		// 1999 REFUSED THE NEW PLACEMENT (Game.cpp:25502). We diverge twice, deliberately. Refuse-the-new is
		// wrong - topping up your own dying wall would do nothing - and the client already shipped the right
		// rule (effects/staged.md 10a): "the tile's fire belongs to whoever placed it last", and re-igniting is
		// invisible because the instance resumes mid-loop.
		//
		// THE KEY IS (map, tile, field_group) AND NOT (map, tile, spell_id), which is the half that is easy to
		// get wrong. The client matches its live instances BY EFFECT and the server does not know effects, so
		// under a spell_id key a Fire Wall cast over a Fire Field would draw ONE flame (they share
		// fire_column_2) and tick TWICE - a player seeing one fire and taking two fires' damage, the exact lie
		// 4.33 exists to prevent. Fields sharing an effect are authored to share a group.
		//
		// 6b IS THE OPPOSITE ANSWER TO NEARLY THE SAME QUESTION AND IS DELIBERATE: two DIFFERENT fields
		// overlapping both tick, because a target standing in a poison cloud AND a fire wall is standing in two
		// hazards. Refusing that would be 4.46's one-ward exclusivity applied where it does not belong -
		// exclusivity exists to stop a player silently DOWNGRADING their own buff, and there is no such trap
		// here. Different group, no interaction at all.
		for (const game::tile_coord& tile : keep)
		{
			for (std::size_t i = 0; i < m_ground_field_cells.size();)
			{
				const ground_field_cell& existing = m_ground_field_cells[i];
				const ground_field* owner = find_ground_field(existing.field_id);
				if (owner == nullptr || owner->map_name != caster.map_name ||
				    !same_field_slot(owner->field_group, existing.x, existing.y, outcome.field_group, tile.x,
				                     tile.y))
				{
					++i;
					continue;
				}
				// `removed`, NOT `expired` - the cell is being taken off the tile early, so the client drops the
				// instance without playing an outro that would read as the fire burning out on its own.
				broadcast_ground_field_vanished(existing.cell_id, game::field_vanish_reason::removed);
				m_ground_field_cells[i] = m_ground_field_cells.back();
				m_ground_field_cells.pop_back();
				++replaced;
			}
		}
		// a field whose last cell was just replaced away has nothing left to own
		std::erase_if(m_ground_fields, [this](const ground_field& field)
		{
			return std::none_of(m_ground_field_cells.begin(), m_ground_field_cells.end(),
			                    [&field](const ground_field_cell& cell)
			                    { return cell.field_id == field.field_id; });
		});

		ground_field field;
		field.field_id = m_next_field_id++;
		field.caster_id = caster.entity.id();
		// THE DURABLE HALF OF "WHO CAST THIS". The object id above is minted per world enter and is what the
		// wire and the damage credit use; this is what the tick recognises the caster by, so a relog does not
		// hand them a pass through their own fire (ground_field's comment has the reasoning).
		field.caster_character_id = caster.character_id;
		field.cast_id = cast_id;
		field.map_name = caster.map_name;
		field.spell_id = spell.id;
		field.spell_name = spell.spell_name;
		field.element = spell.element;
		// AND ITS TYPE SET, snapshotted beside the element rather than looked up per tick (world.db 0112). The two
		// are not the same thing: `element` is the five-code DISPLAY value that picks the damage number's ink - a
		// lossy projection of this set - and this set is what the wards on whoever stands here judge.
		field.aspects = spell.aspects;
		field.field_group = outcome.field_group;
		field.tick_interval = static_cast<double>(outcome.tick_ms) / milliseconds_per_second;
		// THE THREE SNAPSHOTS, and they are the reason this struct is self-contained. The caster may log out
		// mid-life, the catalog may be force-pushed out from under the field by a content edit, and A BRAND
		// EARNED AT SECOND 3 MUST NOT CHANGE WHO A TICK AT SECOND 25 MAY STRIKE. Same reasoning as
		// pending_cast's, over thirty times the lifetime.
		field.caster_stats = caster.stats;
		field.caster_identity = game::identity_of_player(caster.entity);
		field.safe_attack = caster.cast_safe_attack;
		field.offensive = spell.category == static_cast<int>(game::spell_category::offensive);
		// spell.can_target_self IS NOT SNAPSHOT. A field reaches whoever is standing on the tile, its caster
		// included and unconditionally, so the flag has no reader here (apply_field_cell_tick says why).
		field.can_target_friendly = spell.can_target_friendly;
		field.payload = *payload;
		// READ OFF THE STRUCT BEFORE THE MOVE. Both are needed by the cell loop below and `field` is a moved-from
		// husk after the push - reaching back through m_ground_fields.back() would work today and would break
		// silently the moment anything else pushes a field between here and there.
		const std::uint32_t field_id = field.field_id;
		const double cell_tick_interval = std::max(0.0, field.tick_interval);
		m_ground_fields.push_back(std::move(field));

		// PER-CELL LIFETIME JITTER, reproducing 1999's iDice(1,4) * 1000 (Game.cpp:25543): each cell dies 1 to
		// 4 seconds past the authored lifetime, so a wall dies raggedly instead of the whole line blinking out
		// on one frame. Rolled per cell, which is what makes the raggedness visible at all.
		constexpr int field_jitter_min_seconds = 1;
		constexpr int field_jitter_max_seconds = 4;
		for (const game::tile_coord& tile : keep)
		{
			ground_field_cell cell;
			cell.cell_id = m_next_field_cell_id++;
			cell.field_id = field_id;
			cell.x = tile.x;
			cell.y = tile.y;
			cell.placed_at = now;
			cell.expires_at = now + static_cast<double>(outcome.duration_ms) / milliseconds_per_second +
			                  static_cast<double>(m_roll.range(field_jitter_min_seconds, field_jitter_max_seconds));
			// SEEDED ONE INTERVAL IN, never at `now`: a field that damages the instant it lands would make
			// walking THROUGH a wall cost a tick the moment your foot crosses the first cell and another on the
			// next, which is not what a one-second cadence means.
			cell.next_tick_at = now + cell_tick_interval;
			m_ground_field_cells.push_back(cell);
		}

		// STREAM IT, by reconciling every observer on the map - exactly what spawn_ground_item does for a fresh
		// drop, and for the same reason: the placer is one of those observers and must see their own field.
		for (client_session& observer : m_clients)
		{
			if (observer.entered && observer.map_name == caster.map_name)
			{
				stream_ground_fields(observer);
			}
		}

		note = std::format(" | field {} {} {}x{} facing {} -> {} cell(s){}{}{}{}{}", field_id,
		                   outcome.field_shape == field_shape_wall ? "wall" : "rect", outcome.field_width,
		                   outcome.field_shape == field_shape_wall ? 1 : outcome.field_height,
		                   static_cast<int>(facing), keep.size(),
		                   refused_bounds > 0 ? std::format(" ({} off-map)", refused_bounds) : std::string(),
		                   refused_blocked > 0 ? std::format(" ({} not passable)", refused_blocked)
		                                       : std::string(),
		                   refused_nodamage > 0 ? std::format(" ({} no-damage)", refused_nodamage)
		                                        : std::string(),
		                   replaced > 0 ? std::format(" ({} REPLACED, group {})", replaced, outcome.field_group)
		                                : std::string(),
		                   truncated ? std::format(" TRUNCATED at {} cells", max_field_cells)
		                   : degenerate_aim ? std::string(" (aim is the caster's own tile)")
		                                    : std::string());
		log::debug("fields: placed {} for '{}' cast {} by {} at ({},{}) on '{}'{}", field_id, spell.spell_name,
		           cast_id, caster.entity.id(), aim_x, aim_y, caster.map_name, note);
		return keep.size();
	}

	void world_runtime::tick_ground_fields(double now)
	{
		namespace game = hb::shared::game;

		if (m_ground_field_cells.empty())
		{
			return; // the common case costs one branch
		}
		// SCOPED TO ONE SWEEP: one field hits one entity at most once per pass (ground_fields.md 6c). Cleared
		// here rather than allocated per sweep, because this runs at 20 Hz.
		m_field_hits_this_sweep.clear();

		// INDEXED RATHER THAN RANGED, and the reason is advance_pending_casts': applying a tick kills, brands
		// and saves. Neither kill path erases anything (kill_player / kill_creature only MARK dead) and nothing
		// in a field tick places a field, so the vector cannot be reallocated under us today - but an index
		// survives a reallocation where a reference would not, and this is the sweep most likely to grow a new
		// side effect. The cell's own fields are copied into locals before the apply for the same reason.
		for (std::size_t index = 0; index < m_ground_field_cells.size(); ++index)
		{
			if (now < m_ground_field_cells[index].next_tick_at)
			{
				continue;
			}
			// A CELL PAST ITS EXPIRY DOES NOT GET A LAST TICK. The reap below is what removes it; without this
			// a cell whose tick and expiry fall in the same 50 ms window would damage from beyond its own life.
			if (now >= m_ground_field_cells[index].expires_at)
			{
				continue;
			}
			const ground_field* field = find_ground_field(m_ground_field_cells[index].field_id);
			if (field == nullptr)
			{
				continue; // orphaned cell; the reap below takes it
			}
			m_ground_field_cells[index].next_tick_at = now + std::max(0.0, field->tick_interval);
			const ground_field_cell cell = m_ground_field_cells[index];
			apply_field_cell_tick(*field, cell, now);
		}

		// THE REAP. Separate from the tick loop above so a cell that expires cannot be half-processed, and
		// AFTER it so a cell whose last tick was due this pass still gets it.
		for (std::size_t i = 0; i < m_ground_field_cells.size();)
		{
			if (now < m_ground_field_cells[i].expires_at &&
			    find_ground_field(m_ground_field_cells[i].field_id) != nullptr)
			{
				++i;
				continue;
			}
			// `expired` - and this is the one reason that PLAYS THE OUTRO. It is why the vanish carries a
			// reason at all: the same message with `left_area` must not, or walking away from a burning wall
			// would show it dying while it still burns.
			broadcast_ground_field_vanished(m_ground_field_cells[i].cell_id,
			                                game::field_vanish_reason::expired);
			m_ground_field_cells[i] = m_ground_field_cells.back();
			m_ground_field_cells.pop_back();
		}
		std::erase_if(m_ground_fields, [this](const ground_field& field)
		{
			return std::none_of(m_ground_field_cells.begin(), m_ground_field_cells.end(),
			                    [&field](const ground_field_cell& cell)
			                    { return cell.field_id == field.field_id; });
		});
	}

	void world_runtime::apply_field_cell_tick(const ground_field& field, const ground_field_cell& cell,
	                                          double now)
	{
		namespace game = hb::shared::game;

		const game::map_data* map = m_maps.map_of(field.map_name);
		if (map == nullptr)
		{
			return;
		}
		// THE CASTER IS LOOKED UP FRESH, BY ID, ON EVERY TICK - never held, exactly as advance_pending_casts
		// does it, and for a stronger version of the same reason: m_clients is a vector, a disconnect erases
		// from it, and a field outlives its caster by up to thirty seconds rather than one.
		//
		// A NULL CASTER DOES NOT ABANDON THE FIELD, and this is the ONE place a field must diverge from
		// pending_cast, which drops its remaining beats when the caster goes. Abandoning here would make
		// DISCONNECTING THE WAY TO CANCEL YOUR OWN FIELD and would make a wall vanish from under the feet of
		// everyone standing in it. A field is a poison that lives on the ground.
		client_session* caster = find_session(field.caster_id);

		// --- WHAT ONE CELL REACHES: the payload set applied AS IF THE CELL WERE THE AIM ---
		//
		// The union of every payload outcome's own footprint. `target_tile` is the cell itself;
		// `area_around_target` is a square of its `radius` around the cell (the boot validator refuses every
		// other target, because a field has no caster standing near it and no named entity to anchor against).
		//
		// ICE STORM IS WHY THE AREA CASE EXISTS: one drawn tornado on one cell, ticking a 5x5 around it - the
		// 1999 spell, and the one place here where the picture is deliberately narrower than the damage.
		//
		// DO NOT PORT 1999'S PER-OBJECT 3x3 (ground_fields.md 2). Its FIRE object damaged a 3x3 around EACH
		// object, so a 5-cell Fire Wall damaged a 7x3 region and a target at the wall's centre sat inside three
		// objects' 3x3s - three d6 a second, ~315 over 30 s, from a picture five tiles wide. A CELL DAMAGES ITS
		// OWN TILE; a wider tick is authored as data, on the payload row, where a reader can see it.
		int reach = 0;
		for (const spell_outcome_def& outcome : field.payload)
		{
			if (static_cast<game::outcome_target>(outcome.target) == game::outcome_target::area_around_target)
			{
				reach = std::max(reach, std::max(0, outcome.radius));
			}
		}
		// Does one payload row cover one tile of that union? Pure, and asked per (row, tile) rather than
		// pre-computed into a list, because the answer is two comparisons and a list would be a second length
		// to keep in step with the tiles.
		const auto covers = [&cell](const spell_outcome_def& outcome, int x, int y)
		{
			switch (static_cast<game::outcome_target>(outcome.target))
			{
			case game::outcome_target::target_tile:
				return x == cell.x && y == cell.y;
			case game::outcome_target::area_around_target:
				return game::chebyshev_distance(cell.x, cell.y, x, y) <= std::max(0, outcome.radius);
			default:
				return false; // refused at boot; belt and braces
			}
		};

		std::string victim_notes;
		int notes_kept = 0;
		int notes_dropped = 0;
		const auto note_victim = [&victim_notes, &notes_kept, &notes_dropped](const std::string& line)
		{
			if (notes_kept >= spell_debug_max_victim_notes)
			{
				++notes_dropped;
				return;
			}
			if (!victim_notes.empty())
			{
				victim_notes += "; ";
			}
			victim_notes += line;
			++notes_kept;
		};

		std::vector<tile_occupancy> occupants;
		for (int y = cell.y - reach; y <= cell.y + reach; ++y)
		{
			for (int x = cell.x - reach; x <= cell.x + reach; ++x)
			{
				if (!map->in_bounds(x, y))
				{
					continue;
				}
				collect_tile_occupants(field.map_name, x, y, now, occupants);
				for (const tile_occupancy& who : occupants)
				{
					// --- OCCUPANCY IS BINARY HERE, AND IT IS NOT THE GRAZE (ground_fields.md 5) ---
					//
					// `share > 0` is PRESENT and pays FULL magnitude. 4.4b's proportional graze deliberately
					// does NOT apply, even though this uses the identical collect_tile_occupants primitive, and
					// the temptation to unify the two WILL recur - so here is why both halves of 4.4b's
					// argument fail on a field:
					//
					//   NOTHING TO DODGE BY TIMING. A beat is an instant with a deadline, so an all-or-nothing
					//   test at that instant is exploitable. Crossing a 5-tile wall takes 2-3 seconds and is
					//   sampled 2-3 times regardless of sub-tile phase.
					//   THE SUM-TO-1 GUARANTEE IS ABOUT ONE EVENT. Across thirty samples it means nothing, and
					//   applying it would make a field WEAKER against a moving target and full-strength against
					//   a stationary one - inverting the design. A field is area denial; walking through it is
					//   supposed to cost you.
					client_session* victim_player = who.player;
					npc* victim_npc = who.creature;
					const std::uint32_t victim_id =
						victim_player != nullptr ? victim_player->entity.id() : victim_npc->entity.id();

					// --- A FIELD BURNS ITS OWN CASTER, AND SAFE ATTACK DOES NOT EXCUSE THEM ---
					//
					// (User rule, 2026-09-07, and it is general: it holds for every field spell there is and
					// every one there ever will be, which is why it lives on THE TICK and not on any spell.)
					//
					// THIS IS THE FIRST DAMAGE SOURCE IN THE GAME THAT IGNORES SAFE ATTACK MODE, so here is
					// why that is not an inconsistency to be tidied away later. SAFE ATTACK IS A PROPERTY OF
					// AN ATTACK THE PLAYER IS MAKING - a swing, a beat, a released cast. Once placed, a field
					// is no longer the caster's action: it is a thing on the map. A tick two seconds later is
					// not an attack the player is making, it is scenery being dangerous, and scenery does not
					// read anybody's attack mode. That is why the exemption does not belong here, and it is
					// also why safe attack keeps working exactly as it always did everywhere else - melee, the
					// beat resolver and every other spell are untouched.
					//
					// THE CASTER IS RECOGNISED BY CHARACTER ID, NOT OBJECT ID. An object id is minted per world
					// enter, so keying on it would let the caster relog into a new id, be judged as an ordinary
					// same-faction bystander (needs_force + the safe-attack snapshot) and walk their own fire
					// unharmed - relogging as the way to survive your own wall, the twin of the disconnect
					// exploit ground_field already refuses. On ANOTHER character they are correctly a third
					// party: a different character is a different person, and the field judges them as one.
					const bool victim_is_caster = victim_player != nullptr &&
					                              field.caster_character_id != 0 &&
					                              victim_player->character_id == field.caster_character_id;
					// PERMISSION, per victim, against the identity SNAPSHOT - so a brand the caster earned at
					// second 3 cannot change who a tick at second 25 is allowed to strike. Same shared
					// attack_permission_of melee and the beat resolver use, so a cursor, a swing, a cast and a
					// field can never disagree about who may be hit. NOT ASKED FOR THE CASTER: a player is
					// neither their own ally nor their own enemy, and the answer (needs_force, against their
					// own identity) would quietly hand the exemption straight back.
					game::attack_permission permission = game::attack_permission::allowed;
					if (field.offensive && !victim_is_caster)
					{
						permission = game::attack_permission_of(
							field.caster_identity,
							victim_player != nullptr ? game::identity_of_player(victim_player->entity)
							                         : game::identity_of_creature(victim_npc->entity),
							m_combat.pvp);
					}
					if (!field_tick_may_strike(field.offensive, field.safe_attack, field.can_target_friendly,
					                           victim_is_caster, permission))
					{
						continue;
					}
					// ONE FIELD, ONE ENTITY, ONE CLAIM PER SWEEP (ground_fields.md 6c). Claimed AFTER the skips
					// so a victim this cell was never going to touch does not burn the claim another cell of the
					// same field would have used.
					//
					// IT IS THE STRADDLE CAP AND NOTHING ELSE. An entity mid-step stands on two tiles, so two
					// cells of one wall would otherwise both find them. The three spells.max_hits_per_target_*
					// caps are CAST-scoped, live on pending_cast, and are deliberately NOT reused: a field is
					// the object the cast left behind and ticks thirty times, so a cast-scoped budget would be
					// spent in the first second and the field would go inert while still burning.
					if (!m_field_hits_this_sweep.insert(pack_field_hit_key(field.field_id, victim_id)).second)
					{
						continue;
					}

					const bool direct = x == cell.x && y == cell.y;
					std::string label = std::format("{} {} ({},{})", victim_player != nullptr ? "player" : "npc",
					                                victim_id, x, y);
					for (const spell_outcome_def& outcome : field.payload)
					{
						if (!covers(outcome, x, y))
						{
							continue;
						}
						const bool resisted =
							outcome.chance_pct < 100 && m_roll.range(1, 100) > outcome.chance_pct;
						switch (static_cast<game::outcome_kind>(outcome.kind))
						{
						case game::outcome_kind::damage:
						{
							const int rolled = resisted ? 0 : roll_outcome_magnitude(outcome, field.caster_stats);
							// NO GRAZE TERM. The splash falloff and the magic mitigation are both still here and
							// compose exactly as they do on a beat - the ONLY reduction a field drops is the
							// occupancy share, for the reasons above.
							//
							// AND NO CASTER OUTPUT SCALE EITHER (spells.md 4.50 item 18), which is a decision
							// and not an omission. A beat reads the caster's LIVE statuses because the caster
							// is a live session standing behind the spell; a field outlives its cast - it holds
							// a SNAPSHOT of the stats it was placed with (field.caster_stats) precisely because
							// the caster may have logged out, died, or walked to another map. Reading a factor
							// live here would mean a fire wall that burned harder whenever its author happened
							// to re-buff thirty seconds later, from the other side of the map. If a field ever
							// should carry its placer's boon, the honest form is another snapshot field beside
							// caster_stats, not a live lookup - and that is a schema change, not this one.
							const int splashed =
								direct ? rolled : splash_scaled_magnitude(rolled, outcome.splash_damage_pct);
							const std::vector<active_status>& victim_statuses =
								victim_player != nullptr ? victim_player->statuses : victim_npc->statuses;
							// THE FIELD'S SNAPSHOT SET - its placing spell's closure (world.db 0112) - read off the
							// field rather than out of the catalog for the same reason its payload is: the placing
							// spell may have been rebuilt, or gone, since the wall was laid.
							const double magic_scale = status_protection_scale(victim_statuses, field.aspects);
							const bool immune = !resisted && magic_scale <= 0.0;
							const int amount = protection_scaled_damage(splashed, magic_scale);
							// --- CRIMINAL BRANDING: WE BRAND ON THE KILL, AND A FIELD ADDS NO CODE FOR IT ---
							//
							// 1999 branded at PLACEMENT, per tile, before anything was standing in the field -
							// so standing a wall in a doorway was itself a crime there. We do not brand on
							// contact at all: a blow only records an aggression mark (note_pvp_aggression),
							// which exists solely to decide the self-defense exemption later, and the brand is
							// applied in judge_player_kill when someone actually dies.
							//
							// BOTH OF THOSE HAPPEN FOR FREE BECAUSE THIS GOES DOWN THE SHARED DAMAGE PATH. The
							// correct amount of field-specific branding code is zero; if this ever grows a
							// special case, that is the bug.
							//
							// THE CASTER'S SESSION IS WHAT CARRIES THE JUDGEMENT, so a field whose caster has
							// logged out kills UNBRANDED - the honest consequence of "a null session cannot be
							// judged for a murder" meeting "the field keeps ticking". Reported as a finding
							// rather than papered over: branding an absent player would need a write to their
							// stored character record, which is a schema question, not a resolver one.
							const health_source source =
								victim_player != nullptr
									? health_source{caster, field.caster_id}
									: (outcome.grants_experience &&
									   takes_full_payload(outcome.splash_damage_pct, direct) && caster != nullptr
											? struck_by(*caster)
											: health_source{nullptr, field.caster_id});
							const int hp_before =
								victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
							const bool killed =
								victim_player != nullptr
									? apply_health_delta(*victim_player, -amount, source, nullptr, now)
									: apply_health_delta(*victim_npc, -amount, source, nullptr, now);
							const int hp_after =
								victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
							note_victim(std::format("{} o{} damage{} rolled {} magic x{:.2f} paid {}{}{} hp "
							                        "{}->{}{}",
							                        label, outcome.ordinal,
							                        direct ? "" : std::format(" splash {}%",
							                                                  outcome.splash_damage_pct),
							                        rolled, magic_scale, amount, resisted ? " resisted" : "",
							                        immune ? " IMMUNE" : "", hp_before, hp_after,
							                        killed ? " KILLED" : ""));
							// --- AND AN IMMUNE FIELD TICK TELLS THE CLIENT NOTHING AT ALL (user, 2026-09-08) ---
							//
							// A CAST SAYS "IMMUNE" ONCE; A FIELD WOULD SAY IT THIRTY TIMES. That is the whole
							// difference and it is why this is a suppression here and only a dedupe on the cast
							// path. The user stood in a Cloud Kill under Absolute Magic Protection and got the
							// word twice a second for the field's whole life: *"I would say we don't need to see
							// immune for this"*, and the reasoning that settles which half is noise is theirs -
							// *"the status applies the damage not the cloud"*. On Cloud Kill the direct tick rolls
							// 2-13 while the poison it plants does far more, so labelling the minor half every
							// second is noise twice over.
							//
							// THE RULE IS "DO NOT ANNOUNCE WHAT DID NOT HAPPEN", and this file already applies it:
							// `heal` used to stamp its ROLL onto a spell_hit and drew a green +34 for a heal that
							// changed nothing, and was fixed by announcing what was APPLIED. Same rule.
							//
							// THE PLAYER IS NOT LEFT GUESSING - Absolute Magic Protection is on their status bar
							// with its own icon and countdown for the whole duration, which is where "you are
							// immune" belongs: continuously, rather than as a caption repeated every second on a
							// spell doing nothing to them.
							//
							// SCOPED TO IMMUNITY AND NOT TO "AMOUNT 0", deliberately. A RESISTED tick still
							// announces: a resist is LUCK, it differs from tick to tick, and there is no
							// continuous indicator anywhere telling the player they got lucky - so silencing it
							// would delete information rather than stop repeating it. A tick that does something
							// still announces it, so a partial ward scaling a tick to 3 draws 3.
							//
							// THE LOG IS UNTOUCHED. The line above still records every nullified tick with its
							// remainder; it is the client that goes quiet, not the record.
							if (immune)
							{
								break;
							}
							hb::shared::net::spell_hit hit;
							// THE FIELD ID IS THE CAST ID (ground_fields.md 8). The cast that placed this is
							// long retired, so there is no live cast to name; the client's handler already
							// tolerates an unknown cast and reads the damage number straight out.
							hit.cast_id = field.field_id;
							hit.caster_id = field.caster_id;
							hit.target_id = victim_id;
							hit.spell_id = static_cast<std::uint16_t>(field.spell_id);
							hit.element = static_cast<std::uint8_t>(field.element);
							hit.result = static_cast<std::uint8_t>(resisted  ? game::spell_hit_result::resisted
							                                       : immune ? game::spell_hit_result::immune
							                                                : game::spell_hit_result::landed);
							hit.killed = killed ? 1 : 0;
							hit.splash = direct ? 0 : 1;
							hit.amount = amount;
							broadcast_spell_hit(hit);
							break;
						}
						case game::outcome_kind::heal:
						{
							if (resisted)
							{
								announce_resisted(field.field_id, field.caster_id, victim_id, field.spell_id,
								                  field.element, direct);
								note_victim(std::format("{} o{} resisted", label, outcome.ordinal));
								break;
							}
							const int amount = roll_outcome_magnitude(outcome, field.caster_stats);
							const int hp_before =
								victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
							const health_source source{caster, field.caster_id};
							if (victim_player != nullptr)
							{
								apply_health_delta(*victim_player, amount, source, nullptr, now);
							}
							else
							{
								apply_health_delta(*victim_npc, amount, source, nullptr, now);
							}
							const int hp_after =
								victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
							note_victim(std::format("{} o{} heal {} (applied {})", label, outcome.ordinal, amount,
							                        hp_after - hp_before));
							hb::shared::net::spell_hit hit;
							hit.cast_id = field.field_id;
							hit.caster_id = field.caster_id;
							hit.target_id = victim_id;
							hit.spell_id = static_cast<std::uint16_t>(field.spell_id);
							hit.element = static_cast<std::uint8_t>(field.element);
							hit.result = static_cast<std::uint8_t>(game::spell_hit_result::landed);
							hit.amount = -(hp_after - hp_before); // healing rides as a NEGATIVE amount (4.32)
							broadcast_spell_hit(hit);
							break;
						}
						case game::outcome_kind::apply_status:
						{
							if (resisted)
							{
								announce_resisted(field.field_id, field.caster_id, victim_id, field.spell_id,
								                  field.element, direct);
								note_victim(std::format("{} o{} status {} resisted", label, outcome.ordinal,
								                        outcome.status_effect_id));
								break;
							}
							const status_effect_definition* status = m_spells.status_of(outcome.status_effect_id);
							if (status == nullptr)
							{
								// SAID OUT LOUD NOW, and it was the ONE skip on this branch that wrote nothing at
								// all (spotted while closing the immunity gap, 2026-09-08). Every other refusal
								// here names itself; a rider naming a status the catalog does not carry simply
								// vanished, which is indistinguishable from a field whose payload was never
								// seeded. Unreachable today - spell_service's load pass DROPS any outcome naming a
								// status_effect_id the catalog does not hold - so this costs nothing and closes a
								// blind spot rather than changing an outcome. The beat resolver has always said it.
								note_victim(std::format("{} o{} skip status {} not in catalog", label,
								                        outcome.ordinal, outcome.status_effect_id));
								break;
							}
							// A CORPSE TAKES NO STATUS, and the ORDINAL is what makes that reachable: a Fire Wall's
							// damage is ordinal 1 and its burn ordinal 2 (world.db 0113), so a victim the damage just
							// killed must not be left as a burning corpse. Same rule, same reason, as the beat
							// resolver's. It is the fire fields' rule now and not the clouds': since 0113 a Poison
							// Cloud's venom is its only row, so nothing ahead of it can kill anyone.
							const bool alive = victim_player != nullptr ? !victim_player->dead : !victim_npc->dead;
							if (!alive)
							{
								note_victim(std::format("{} o{} status {} skipped on a corpse", label,
								                        outcome.ordinal, outcome.status_effect_id));
								break;
							}
							std::vector<active_status>& list =
								victim_player != nullptr ? victim_player->statuses : victim_npc->statuses;
							// --- AND A WARD THAT STOPS THE CLOUD STOPS ITS RIDER (the user, 2026-09-08) ---
							//
							// THIS IS THE LINE THE BUG WAS REPORTED ON. A player standing in a Poison Cloud with
							// Absolute Magic Protection read, every single second: `o1 damage ... magic x0.00 paid 0
							// IMMUNE hp 581->581` and then `o2 status 6 applied (8000)`. The damage was blocked
							// exactly as designed and the poison landed anyway - 102 hp gone across thirteen ticks
							// whose every damage line said IMMUNE - and because a field re-applies its rider once a
							// second the poison could never expire either. Same gate, same reason, as the beat
							// resolver's; a rule that held for a cast and not for a field would only ever show up
							// as "wards work on spells but not on clouds".
							//
							// ITS OWN CALL. The remainder in the damage case above is scoped to that case and only
							// exists because this field HAS a damage row; a status-only field would compute it
							// never, so this branch asks the question itself and is correct alone.
							//
							// AFFLICTIONS ONLY, exactly as the beat resolver's gate - a ward reduces harm, and one
							// that refused a boon would be this same bug pointing the other way (a healing field
							// is authorable today: heal is already a legal field outcome kind). The full argument,
							// including why `absolute_magic_protection` would otherwise refuse its own renewal, is
							// on the beat resolver's gate.
							const bool affliction = outcome_harms_subject(outcome.kind, !status->positive);
							// The field's snapshot set, exactly as the damage case above - a rider and the
							// damage beside it are judged by the same wards or the gate reopens on one
							// ordinal and not the other (world.db 0112).
							const double magic_scale = status_protection_scale(list, field.aspects);
							if (affliction && protection_blocks_status(magic_scale))
							{
								// --- REFUSED, RECORDED, AND SILENT ON THE WIRE (user, 2026-09-08) ---
								//
								// This branch used to call announce_immune here, and it was the SECOND of the two
								// labels the user reported: *"It is also duplicated messages. I assume one for the
								// application and the poison damage"*. Both halves of a Cloud Kill tick refused,
								// both said so once a second, and neither is wanted. The damage case above carries
								// the full argument for why a FIELD is the one place the word goes away entirely
								// rather than being deduped down to one, as the cast path does.
								//
								// NOT DEDUPED AGAINST THE DAMAGE ORDINAL, because a status-only field is
								// authorable today and would then be the only thing left saying anything - a
								// dedupe would keep exactly the case the user called noise. A field does not
								// narrate its refusals at all: the victim's ward is on their status bar with a
								// countdown, and the log below has the whole story with its remainder.
								note_victim(std::format("{} o{} status {} SKIPPED - IMMUNE magic x{:.2f}", label,
								                        outcome.ordinal, outcome.status_effect_id, magic_scale));
								break;
							}
							// THE MAGNITUDE IS NOT GRAZED HERE EITHER, and a DURATION never was on any path - a
							// status is a state, not a quantity of a state. STILL TRUE, and the gate above does not
							// weaken it: a PARTIAL protection leaves the rider completely alone, because there is
							// no such thing as being half poisoned and scaling a chance or a duration by a ward
							// would invent a mechanic no row asked for. Only the boundary is different - at a
							// remainder of zero the tick did nothing at all to this victim, and a tick that did
							// nothing leaves no rider.
							const int rolled_magnitude =
								outcome.magnitude_max > 0 ? roll_outcome_magnitude(outcome, field.caster_stats) : 0;
							// THE SAME LANDING FLOOR AS THE CAST PATH (spells.md 4.78). No graze reaches a field's
							// magnitude and every row seeded today rolls above 0, so this changes nothing a field lands
							// now; it holds the rule on both resolvers, so a row authoring a magnitude_min of 0 cannot bring
							// the overwrite bug back here.
							const int magnitude = landed_status_magnitude(outcome.magnitude_max, rolled_magnitude);
							const int tick_ms = outcome.tick_ms > 0 ? outcome.tick_ms : status->default_tick_ms;
							// THE CHAIN OF COMMAND (spells.md 4.74). The status names the FIELD'S CASTER as its
							// source, so every tick it pays is drawn by the caster's client as damage they dealt;
							// and it names the field, the cast that placed it and the spell, so the chain can be
							// walked back from the status end. None of it needs the caster's session - the applier
							// here is a patch of ground that may outlive them.
							const status_source source = field_status_source(field);
							const bool applied =
								apply_status(list, *status, magnitude, outcome.duration_ms, tick_ms, source, now);
							// A HARMFUL STATUS IS AN ATTACK (spells.md 4.77), judged exactly as on the cast path: the
							// field's caster, through the session this tick already looked up, is marked as the damage
							// row above marks them - so a caster who has logged out marks nobody, on either row.
							if (victim_player != nullptr)
							{
								note_status_aggression(*victim_player, caster, source, affliction, applied,
								                       m_combat.criminal.mutual_combat_window_seconds, now);
							}
							if (applied)
							{
								broadcast_status_effects(victim_id, list, now);
								note_victim(std::format("{} [{}] o{} status {} applied ({} ms)", label,
								                        describe_status_source(source),
								                        outcome.ordinal, outcome.status_effect_id,
								                        outcome.duration_ms));
							}
							break;
						}
						case game::outcome_kind::remove_status:
						{
							// THE SAME HOLE THE CAST PATH HAD, closed the same way and on the same day: this
							// kind was the one resolver that never read `chance_pct`. Both paths, because a
							// rule that holds for a cast and not for a field is worse than one that holds for
							// neither - the difference would only ever show up as "dispel is unreliable inside
							// clouds".
							if (resisted)
							{
								announce_resisted(field.field_id, field.caster_id, victim_id, field.spell_id,
								                  field.element, direct);
								note_victim(std::format("{} o{} status {} removal resisted", label,
								                        outcome.ordinal, outcome.status_effect_id));
								break;
							}
							std::vector<active_status>& list =
								victim_player != nullptr ? victim_player->statuses : victim_npc->statuses;
							const std::size_t before = list.size();
							std::erase_if(list, [&outcome](const active_status& live)
							              { return live.status_effect_id == outcome.status_effect_id; });
							if (list.size() != before)
							{
								broadcast_status_effects(victim_id, list, now);
								note_victim(std::format("{} o{} status {} removed", label, outcome.ordinal,
								                        outcome.status_effect_id));
							}
							break;
						}
						case game::outcome_kind::restore_pool:
						{
							if (resisted)
							{
								announce_resisted(field.field_id, field.caster_id, victim_id, field.spell_id,
								                  field.element, direct);
								note_victim(std::format("{} o{} resisted", label, outcome.ordinal));
								break;
							}
							const auto pool = static_cast<game::stat_pool>(outcome.pool);
							const int amount = roll_outcome_magnitude(outcome, field.caster_stats);
							if (pool == game::stat_pool::hp)
							{
								// hp goes down THE health path, never a second one - the same call heal makes.
								const health_source source{caster, field.caster_id};
								if (victim_player != nullptr)
								{
									apply_health_delta(*victim_player, amount, source, nullptr, now);
								}
								else
								{
									apply_health_delta(*victim_npc, amount, source, nullptr, now);
								}
							}
							else
							{
								const int applied = victim_player != nullptr
								                        ? apply_pool_delta(*victim_player, pool, amount)
								                        : apply_pool_delta(*victim_npc, pool, amount);
								note_victim(std::format("{} o{} restore {} {} (applied {})", label,
								                        outcome.ordinal, stat_pool_name(outcome.pool), amount,
								                        applied));
							}
							break;
						}
						case game::outcome_kind::drain_pool:
						{
							// THE MIRROR OF THE CASE ABOVE, and it is here rather than in `default:` for the
							// same reason drain_pool exists at all (spells.md 4.50 item 5): apply_pool_delta is
							// signed, so a drain is a restore with the sign flipped and no second path. A
							// stamina-sapping cloud is a coherent field and nothing about the field context
							// changes what a drain means.
							//
							// NO SPLASH TERM AND NO GRAZE, unlike the cast path's drain. A field cell is not an
							// impact point with a falloff around it - every cell of a field is the same hazard,
							// which is why not one payload kind on this path reads splash_damage_pct - and a
							// field tick asks who is standing here NOW rather than resolving a moving footprint.
							if (resisted)
							{
								announce_resisted(field.field_id, field.caster_id, victim_id, field.spell_id,
								                  field.element, direct);
								note_victim(std::format("{} o{} resisted", label, outcome.ordinal));
								break;
							}
							const auto pool = static_cast<game::stat_pool>(outcome.pool);
							if (pool == game::stat_pool::hp)
							{
								// Unreachable - the boot validator drops a drain_pool row on hp, because
								// draining hp is DAMAGE and damage has a path this kind does not have. Stated
								// here so this switch never becomes the place someone adds a second one.
								break;
							}
							const int amount = roll_outcome_magnitude(outcome, field.caster_stats);
							const int applied = victim_player != nullptr
							                        ? apply_pool_delta(*victim_player, pool, -amount)
							                        : apply_pool_delta(*victim_npc, pool, -amount);
							note_victim(std::format("{} o{} drain {} {} (applied {})", label, outcome.ordinal,
							                        stat_pool_name(outcome.pool), amount, -applied));
							break;
						}
						default:
							// EVERY REMAINING KIND IS REFUSED AS A FIELD PAYLOAD AT BOOT - create_item and
							// place_field always were, and summon / resurrect / scan_vitals / teleport joined
							// them the day their resolvers were built (spell_service.cpp's field_payload_fault
							// says why for each). So reaching here means a world.db newer than this binary, or
							// satiate_hunger, which no spell may carry at all.
							//
							// At debug, because a field would say it once per tick for its whole life and a
							// warning would be thirty lines a cast.
							log::debug("fields: field {} '{}' payload outcome {} kind {} has no resolver",
							           field.field_id, field.spell_name, outcome.id,
							           outcome_kind_name(outcome.kind));
							break;
						}
					}
				}
			}
		}

		if (!victim_notes.empty())
		{
			// ONE LINE PER CELL TICK THAT ACTUALLY DID SOMETHING. A silent tick writes nothing at all, which is
			// what keeps a 25-cell Cloud Kill burning over empty ground off the log entirely.
			log::debug("field tick: {} '{}' cell {} ({},{}) on '{}' | {}{}", field.field_id, field.spell_name,
			           cell.cell_id, cell.x, cell.y, field.map_name, victim_notes,
			           notes_dropped > 0 ? std::format(" (+{} more not shown)", notes_dropped) : std::string());
		}
	}

	// --- statuses (.claude/design/plans/spell_effects.md sect. 7) ---

	bool world_runtime::apply_status(std::vector<active_status>& statuses,
	                                 const status_effect_definition& status, int magnitude, int duration_ms,
	                                 int tick_ms, const status_source& source, double now)
	{
		namespace game = hb::shared::game;

		// ZERO IS INDEFINITE (user, 2026-09-08: Invisibility "doesn't expire. It is indefinite. It does go
		// away on spell cast, attacking, taking damage or detect invisibility"). This line used to refuse it,
		// which meant an unbounded status could not be AUTHORED at all: seeding duration_ms 0 dropped the
		// application here silently, the spell landed nothing, and the boot validator refused the row on top.
		// Both of those changed with this, and the sweep below stopped comparing expires_at inline - all three
		// were required, and any one of them left out is an invisible failure rather than a compile error.
		//
		// A NEGATIVE DURATION IS STILL NOTHING. It is not "longer" and it is not "indefinite"; it is an
		// authoring mistake that would otherwise land as a deadline already in the past.
		if (duration_ms < 0)
		{
			return false;
		}
		bool changed = false;
		// EXCLUSIVE GROUPS FIRST, AND THE ARRIVAL LOSES (spells.md 4.46). Two statuses sharing a non-zero
		// group cannot coexist, and what happens when the second one arrives is now REFUSAL rather than the
		// replacement this used to do: it erased the live member and let the newcomer in, so re-casting the
		// cheap Defense Shield over Greater silently took a player from +30 defence to +15 with an aura still
		// glowing to say they were warded. A ward runs its full duration and nothing shortens it - there is no
		// early removal, by design, and the intended escape is a Cancellation spell (outcome_kind::
		// remove_status, which already resolves) rather than a cheaper cast of the same school.
		//
		// This is the ENFORCEMENT, not the player-facing half. handle_spell_release refuses the cast before
		// the mana is spent, which is what a player sees; this is what makes the rule true for every other
		// route into a status list - a second occupant of the aimed tile, a target who was warded during the
		// wind-up, or any future creature caster that never passes through the cast gate at all.
		if (const status_effect_definition* rival = live_exclusive_rival(statuses, status); rival != nullptr)
		{
			log::debug("statuses: '{}' refused - '{}' already holds exclusive group {}", status.internal_name,
			           rival->internal_name, status.exclusive_group);
			return false;
		}

		// The sentinel, never a computed `now + 0` - which would be a deadline that has already passed and
		// would be swept on the next poll. See active_status::expires_at.
		const double expires_at = duration_ms > 0 ? now + static_cast<double>(duration_ms) / milliseconds_per_second
		                                          : status_indefinite_expiry;
		const double status_tick_seconds = status_tick_seconds_of(tick_ms);
		const auto found = std::find_if(statuses.begin(), statuses.end(), [&status](const active_status& live)
		                                { return live.status_effect_id == status.id; });
		if (found == statuses.end())
		{
			if (statuses.size() >= hb::shared::net::max_active_statuses)
			{
				return changed; // the wire cannot carry more; refusing is better than carrying an invisible one
			}
			statuses.push_back(
				fresh_active_status(status.id, magnitude, expires_at, status_tick_seconds, source, now));
			return true;
		}

		// already carried: what happens next is the STATUS's decision, not the caster's - and reapply_active_status is
		// where that decision is made.
		return reapply_active_status(*found, status, magnitude, expires_at, status_tick_seconds, source, now);
	}

	double world_runtime::status_tick_seconds_of(int tick_ms)
	{
		// A ROW'S INTEGER MILLISECONDS TO WORLD-LOOP SECONDS, and 0 or less is "not periodic". This is the expression
		// apply_status always used; it is named so the wire's inverse below is pinned against it rather than a copy.
		return tick_ms > 0 ? static_cast<double>(tick_ms) / milliseconds_per_second : 0.0;
	}

	std::uint32_t world_runtime::status_tick_wire_ms(double tick_seconds)
	{
		// ROUNDED TO NEAREST, NEVER TRUNCATED (spells.md 4.78). The seconds came from an integer divided by
		// milliseconds_per_second, and most such quotients have no exact double - multiplied back, one can land a hair
		// under the integer it came from, which a truncating cast would send one millisecond short (measured: 372 of the
		// intervals from 1 ms to a minute, the first at 1001 ms). Rounding recovers the authored value exactly on every
		// interval self_test_status_effects_wire sweeps. Not periodic stays 0, and the clamp is only the u32's edge.
		if (tick_seconds <= 0.0)
		{
			return 0;
		}
		return static_cast<std::uint32_t>(std::clamp<std::int64_t>(std::llround(tick_seconds * milliseconds_per_second), 0,
		                                                            std::numeric_limits<std::uint32_t>::max()));
	}

	int world_runtime::graze_paid(int rolled, double share)
	{
		// NEAREST, WITH NO FLOOR - the beat resolver's graze, moved here unchanged so a test can reach it. A beat catching
		// 5% of a body deals 5%, and a 5% share of a small roll can honestly come out at 0; a floor here would put back,
		// in miniature, the all-or-nothing edge the occupancy share exists to remove. A STATUS's magnitude is the one
		// exception, and it is floored after this, in landed_status_magnitude - never in here.
		return static_cast<int>(std::lround(static_cast<double>(rolled) * share));
	}

	int world_runtime::landed_status_magnitude(int authored_max, int scaled)
	{
		// A ROW THAT AUTHORS A MAGNITUDE NEVER LANDS ONE BELOW THE SMALLEST A TICK CAN ROLL (the SQL agent's finding while
		// writing world.db 0115; spells.md 4.78). A 0 is not a weak status but a broken one: it never ticks, its tooltip
		// band cannot bind, and because poison and burn OVERWRITE on reapply, a 0 landing on a body already afflicted set
		// the live status to 0 for the rest of its duration - a glancing second cast cured the first. The graze stands
		// everywhere above the floor.
		//
		// A ROW THAT AUTHORS NONE STAYS AT 0: that 0 is the wire's "none", and flooring it would invent a magnitude no row
		// asked for.
		if (authored_max <= 0)
		{
			return 0;
		}
		return std::max(hb::shared::game::status_tick_roll_min, scaled);
	}

	active_status world_runtime::fresh_active_status(int status_effect_id, int magnitude, double expires_at,
	                                                 double tick_seconds, const status_source& source, double now)
	{
		active_status fresh;
		fresh.status_effect_id = status_effect_id;
		fresh.magnitude = magnitude;
		fresh.stacks = 1;
		fresh.expires_at = expires_at;
		fresh.tick_interval = tick_seconds;
		fresh.next_tick_at = tick_seconds > 0.0 ? now + tick_seconds : 0.0;
		fresh.source = source;
		return fresh;
	}

	void world_runtime::overwrite_active_status(active_status& live, int magnitude, double expires_at, double tick_seconds,
	                                            const status_source& source, double now)
	{
		live.magnitude = magnitude;
		live.expires_at = expires_at;
		live.tick_interval = tick_seconds;
		live.next_tick_at = tick_seconds > 0.0 ? now + tick_seconds : 0.0;
		// THE ARRIVAL'S PROVENANCE WITH IT (spells.md 4.74): after an overwrite the status on the victim IS the
		// arrival, so the chain has to name the arrival's field and spell as well as its caster.
		live.source = source;
	}

	bool world_runtime::strongest_active_status(active_status& live, int magnitude, double expires_at, double tick_seconds,
	                                            const status_source& source, double now)
	{
		// --- A RE-CAST KEEPS THE STRONGEST AND THE LONGEST (user, 2026-09-10; spells.md 4.81) ---
		//
		// Under overwrite a weak or grazing re-cast REPLACED a strong poison and a short one cut a long one short, so a
		// re-cast worked as a cure cheaper than Cure; the 4.78 floor stopped a graze zeroing a status, not weakening one.
		// Here each half takes the worse of the two for the carrier, and they are decided APART: a stronger but shorter
		// cast raises the magnitude and keeps the longer clock.
		const active_status before = live;

		// THE MAGNITUDE, AND WHAT RIDES WITH IT. The arrival has already been through landed_status_magnitude in both
		// resolvers, so a sliver arrives as 1 and loses to anything live. The source and the cadence belong to whichever
		// application supplied the magnitude kept - the credit and the tick belong to the poison actually doing the damage
		// - and on a tie that is the ARRIVAL, the newer of two equal poisons.
		if (magnitude >= live.magnitude)
		{
			live.magnitude = magnitude;
			live.source = source;
			live.tick_interval = tick_seconds;
			// NEVER LATER THAN A TICK ALREADY DUE. overwrite restarts the clock at now + interval, so arrivals landing
			// faster than a status's own interval push its next tick back every time, and a poison re-applied faster than
			// it ticks never ticks at all. That is a lighter status by another road, so a periodic arrival takes the SOONER
			// of its own first tick and the one the live instance already has scheduled.
			if (tick_seconds <= 0.0)
			{
				live.next_tick_at = 0.0; // the application kept does not tick
			}
			else if (before.next_tick_at > 0.0)
			{
				live.next_tick_at = std::min(before.next_tick_at, now + tick_seconds);
			}
			else
			{
				live.next_tick_at = now + tick_seconds;
			}
		}
		// THE EXPIRY, ON ITS OWN: the later of the two, through expiry_outlasts so the indefinite sentinel orders - a timed
		// arrival never puts a clock on an indefinite status, and an indefinite one lifts the clock off a timed one.
		if (expiry_outlasts(expires_at, live.expires_at))
		{
			live.expires_at = expires_at;
		}
		// STACKS ARE NOT TOUCHED; Poison and Burn author max_stacks 1.
		return live.magnitude != before.magnitude || live.expires_at != before.expires_at ||
		       live.tick_interval != before.tick_interval || live.next_tick_at != before.next_tick_at ||
		       live.source.caster_id != before.source.caster_id || live.source.spell_id != before.source.spell_id ||
		       live.source.cast_id != before.source.cast_id || live.source.field_id != before.source.field_id;
	}

	bool world_runtime::reapply_active_status(active_status& live, const status_effect_definition& status, int magnitude,
	                                          double expires_at, double tick_seconds, const status_source& source,
	                                          double now)
	{
		namespace game = hb::shared::game;

		// APPLY_STATUS'S ALREADY-CARRIED HALF, moved here whole so the self-test drives the dispatch and not only its steps
		// (spells.md 4.81). The four older cases are as they were in apply_status; strongest is the fifth.
		//
		// A CODE THE ENUM DOES NOT NAME IS REFUSED AND SAID, never run as a policy (hard rule 9). spell_service::load
		// disables any status authoring one, so no catalog row reaches this line; it holds the rule on every other route
		// to a definition. It is asked of the integer BEFORE the cast below, which would wrap 260 onto strongest - the enum
		// is a u8 - and would let 5 fall out of the switch as a refusal nobody was told about.
		if (!game::is_known_reapply_policy(status.reapply_policy))
		{
			log::error("statuses: '{}' (id {}) carries reapply_policy {}, which names no policy - the reapply is refused",
			           status.internal_name, status.id, status.reapply_policy);
			return false;
		}
		bool changed = false;
		switch (static_cast<game::reapply_policy>(status.reapply_policy))
		{
		case game::reapply_policy::refuse:
			// the 1999 default, and exactly what the ICE handler does: it applies only
			// `if (m_cMagicEffectStatus[ICE] == 0)`, so a second freeze on a frozen target is dropped. A
			// refused reapply is SILENT - nothing changed, so nothing is broadcast.
			return changed;
		case game::reapply_policy::refresh:
			// keep the magnitude that is already on them, extend the clock. Never SHORTEN it: a weak reapply
			// must not be able to cut a strong one short - and expiry_outlasts is what makes that true across
			// the indefinite sentinel, which sorts below every deadline while meaning later than all of them.
			// Invisibility is a `refresh` row, so re-casting it on yourself while already concealed lands here
			// and correctly changes nothing at all.
			if (expiry_outlasts(expires_at, live.expires_at))
			{
				live.expires_at = expires_at;
				changed = true;
			}
			return changed;
		case game::reapply_policy::overwrite:
			// OUTRIGHT, INCLUDING ACROSS THE SENTINEL IN BOTH DIRECTIONS. `overwrite` is the one policy whose
			// stated meaning is "the arrival wins", so a timed application over an indefinite one really does
			// put a clock on it, and an indefinite one over a timed one really does lift the clock off. That is
			// why this branch does NOT ask expiry_outlasts: doing so would quietly turn overwrite into refresh
			// for exactly the rows that most need the difference (poison was the overwrite row until 4.81).
			//
			// THE STEP ITSELF IS overwrite_active_status, where the self-test can reach it. The magnitude it writes has
			// already been through landed_status_magnitude in both resolvers, so an overwrite can weaken a live status but
			// can no longer set one to 0 (spells.md 4.78).
			overwrite_active_status(live, magnitude, expires_at, tick_seconds, source, now);
			return true;
		case game::reapply_policy::stack:
			if (live.stacks < status.max_stacks)
			{
				++live.stacks;
				changed = true;
			}
			// the same never-shorten rule refresh states, and the same sentinel-aware comparison
			if (expiry_outlasts(expires_at, live.expires_at))
			{
				live.expires_at = expires_at;
				changed = true;
			}
			return changed;
		case game::reapply_policy::strongest:
			// THE WORSE OF THE TWO FOR THE CARRIER, EACH HALF ON ITS OWN (spells.md 4.81): the higher magnitude and the
			// later expiry, with the source and cadence riding on the magnitude kept. strongest_active_status says why, and
			// answers whether anything moved - a re-cast weaker than and no longer than what is live changes nothing, so,
			// like a refused reapply, it broadcasts nothing.
			return strongest_active_status(live, magnitude, expires_at, tick_seconds, source, now);
		}
		return changed;
	}

	status_source world_runtime::cast_status_source(const pending_cast& pending)
	{
		// A CAST APPLIES DIRECTLY: no field in this chain, only the caster, the cast and its spell.
		return status_source{pending.caster_id, pending.spell.id, pending.cast_id, 0};
	}

	status_source world_runtime::field_status_source(const ground_field& field)
	{
		// THE FIELD'S CASTER, THE FIELD, AND THE CAST THAT PLACED IT. spell_id is the field's own snapshot of the
		// placing spell, never re-read from the catalog - which a reseed can move under a field still burning.
		return status_source{field.caster_id, field.spell_id, field.cast_id, field.field_id};
	}

	std::string world_runtime::describe_status_source(const status_source& source)
	{
		return std::format("caster {} spell {} cast {} field {}", source.caster_id, source.spell_id, source.cast_id,
		                   source.field_id);
	}

	const status_effect_definition* world_runtime::live_exclusive_rival(
		const std::vector<active_status>& statuses, const status_effect_definition& status) const
	{
		if (status.exclusive_group == 0)
		{
			// exclusive_group 0 is the DEFAULT and means "shares the slot with nothing" - freeze is in that
			// state and must go on stacking exactly as it does. Answering nullptr here is what keeps every
			// ungrouped status untouched by 4.46.
			return nullptr;
		}
		for (const active_status& live : statuses)
		{
			const status_effect_definition* other = m_spells.status_of(live.status_effect_id);
			// `other->id != status.id` is the whole reason this is not just a group test: re-applying the SAME
			// status is reapply_policy's decision, a seeded column, and pre-empting it in code would leave that
			// column dead on exactly the rows that authored it.
			if (other != nullptr && other->id != status.id && other->exclusive_group == status.exclusive_group)
			{
				return other;
			}
		}
		return nullptr;
	}

	bool world_runtime::exclusive_ward_blocked(client_session& caster, const spell_definition& spell,
	                                           int aim_x, int aim_y, bool safe_attack, double now,
	                                           std::string& why)
	{
		namespace game = hb::shared::game;

		// THE GATE for 4.46, and it is at the AIM rather than at resolution because of what the 1999 original
		// got wrong: Game.cpp:19327 reaches its no-effect branch AFTER deducting the mana, so a player paid 35,
		// watched the animation, and got nothing with no message. Refusing here costs nothing, says why, and
		// leaves the arm held so the next click re-aims for free.
		//
		// IT ONLY WORKS ON THE ID-RESOLVED AIM, and that is a precondition of the caller rather than a detail.
		// The four protections are GROUND-aimed rows (migration 0064), so before 4.56 the aim reaching here was
		// the tile under the CURSOR - one to two tiles north of the body for a standing humanoid - and this gate
		// then read the occupants of empty ground. It found nobody, refused nothing, and the player paid a full
		// wind-up to drop a ward on a tile their ally had never stood on. handle_spell_release now resolves every
		// named id, the caster's own included, to THAT ENTITY'S tile before calling this, so the occupants read
		// here are the ones the cast will actually reach.
		why.clear();
		std::vector<game::tile_coord> tiles;
		// COLLECTED AND DISCARDED. This gate asks only how BIG the footprint is - it refuses a cast whose
		// footprint is one determinate tile someone already warded - so which of the tiles is the impact and
		// which is splash says nothing about the question. It is taken because the collector fills it, not
		// because anything here reads it: an outcome that applies a status carries no damage to split.
		std::vector<tile_source> sources;
		std::vector<tile_occupancy> occupants;
		for (const spell_outcome_def& outcome : spell.outcomes)
		{
			if (static_cast<game::outcome_kind>(outcome.kind) != game::outcome_kind::apply_status)
			{
				continue;
			}
			if (outcome.roll_group != 0)
			{
				// A GROUPED OUTCOME IS A MAYBE, and this gate refuses only certainties. The weighted pick-one
				// is drawn in resolve_spell_cast, after this gate, so a member judged here might well lose and
				// never be applied - refusing on it would kill a cast that was going to work. The bag-room gate
				// above takes the same optimistic reading of a group for the same reason. No seeded spell puts
				// an apply_status in a roll_group today.
				continue;
			}
			const status_effect_definition* status = m_spells.status_of(outcome.status_effect_id);
			if (status == nullptr || status->exclusive_group == 0)
			{
				continue; // an unknown row applies nothing, and an ungrouped status shares its slot with nobody
			}
			if (is_multi_strike(outcome))
			{
				// A VOLLEY NAMES NOBODY, so it is never gated (spells.md 4.48 meeting 4.46). Its strikes are
				// rolled at RESOLVE, inside a square, and this gate runs at the AIM - so there is no target
				// here for "you already carry a protection" to be a statement about. Checked ahead of the
				// footprint test rather than relying on it, because collect_outcome_tiles does not know about
				// strikes: it would hand back the aim tile alone for a target_tile row and the gate would then
				// judge whoever happens to stand on a point the volley is about to scatter away from.
				continue;
			}
			tiles.clear();
			sources.clear();
			collect_outcome_tiles(caster, spell, outcome, aim_x, aim_y, tiles, sources);
			if (tiles.size() != determinate_footprint_tiles)
			{
				// A MULTI-TILE FOOTPRINT IS NOT GATED, deliberately. An area or corridor ward reaches a set
				// nobody has chosen one by one, and refusing the whole cast because one entity in it is already
				// warded would make such a spell unusable in exactly the crowd it exists for. The rule this
				// gate serves is "you already carry a protection", which is a statement about a target the
				// caster picked - so it is applied only where the caster picked one. No such spell is seeded
				// today; the four protections are all single-tile (migration 0064).
				continue;
			}
			occupants.clear();
			collect_tile_occupants(caster.map_name, tiles.front().x, tiles.front().y, now, occupants);

			// EVERY REACHABLE OCCUPANT MUST BE BLOCKED before the cast is refused, and the two degenerate cases
			// are the ones that matter:
			//
			//   NOBODY THERE  - an empty tile is a legal cast that wards nobody (migration 0064 says so in as
			//                   many words). reachable stays 0, so this is never a refusal.
			//   ONE OCCUPANT  - the ordinary case, where "all of them" is "them", and the player is told.
			//
			// A tile can legitimately hold two entities at once, since an entity mid-step is on its origin and
			// its destination in proportion (4.4b). If one of the two is unwarded the cast still has somewhere
			// to land, so it proceeds - and the warded one is protected from a downgrade by apply_status, which
			// refuses the arrival on its own.
			int reachable = 0;
			int blocked = 0;
			const status_effect_definition* first_rival = nullptr;
			std::uint32_t first_blocked_id = 0;
			for (const tile_occupancy& who : occupants)
			{
				const std::uint32_t victim_id =
					who.player != nullptr ? who.player->entity.id() : who.creature->entity.id();
				// MIRRORS THE RESOLVER'S OWN SKIPS, so the gate can only ever judge entities apply_spell_beat
				// would in fact have applied to. A gate that counted a victim the resolution skips would refuse
				// a cast that was going to work. The safe_attack terms are here for that reason and no other -
				// every ward seeded today is category 2, so neither of them can fire on current data; they are
				// what keeps this a MIRROR rather than a copy that has started to drift.
				const bool offensive = spell.category == static_cast<int>(game::spell_category::offensive);
				// THE MIRROR OF THE RESOLVER'S SELF-SKIP, updated with it. This loop only ever sees an
				// apply_status outcome (the enclosing loop skips every other kind), so the harm question
				// reduces to whether the status it names is an affliction - and a WARD is not, which is why a
				// self-cast ward has always been reachable here and still is.
				if (victim_id == caster.entity.id() &&
				    (!spell.can_target_self ||
				     (safe_attack && outcome_harms_subject(outcome.kind, !status->positive))))
				{
					continue;
				}
				if (offensive && victim_id != caster.entity.id())
				{
					const game::attack_permission permission = game::attack_permission_of(
						game::identity_of_player(caster.entity),
						who.player != nullptr ? game::identity_of_player(who.player->entity)
						                      : game::identity_of_creature(who.creature->entity),
						m_combat.pvp);
					if (permission == game::attack_permission::forbidden ||
					    (permission == game::attack_permission::needs_force &&
					     (safe_attack || !spell.can_target_friendly)))
					{
						continue;
					}
				}
				++reachable;

				const std::vector<active_status>& live =
					who.player != nullptr ? who.player->statuses : who.creature->statuses;
				const status_effect_definition* rival = live_exclusive_rival(live, *status);
				if (rival == nullptr && static_cast<game::reapply_policy>(status->reapply_policy) ==
				                            game::reapply_policy::refuse)
				{
					// THE SAME WARD, RE-CAST, AND THE COLUMN DECIDES IT - not this gate. reapply_policy is
					// seeded `refresh` on all four protections, so topping up the ward you already carry is
					// allowed and resets its clock; that is a data decision (migration 0061) and code must not
					// pre-empt it, or the column goes dead on the rows that authored it. A row seeded `refuse`
					// is the opposite instruction - apply_status would drop the arrival silently - so the gate
					// says so up front instead of charging for a cast that cannot change anything.
					const auto same = std::find_if(live.begin(), live.end(),
					                               [status](const active_status& carried)
					                               { return carried.status_effect_id == status->id; });
					if (same != live.end())
					{
						rival = status;
					}
				}
				if (rival != nullptr)
				{
					++blocked;
					if (first_rival == nullptr)
					{
						first_rival = rival;
						first_blocked_id = victim_id;
					}
				}
			}
			if (reachable > 0 && blocked == reachable && first_rival != nullptr)
			{
				why = std::format("'{}' would ward entity {} at ({}, {}), which already carries '{}' from "
				                  "exclusive group {}",
				                  status->internal_name, first_blocked_id, tiles.front().x, tiles.front().y,
				                  first_rival->internal_name, status->exclusive_group);
				return true;
			}
		}
		return false;
	}

	hb::shared::net::entity_status_effects world_runtime::build_status_effects(
		std::uint32_t object_id, const std::vector<active_status>& statuses, double now)
	{
		hb::shared::net::entity_status_effects message;
		message.object_id = object_id;
		message.statuses.reserve(std::min(statuses.size(), hb::shared::net::max_active_statuses));
		for (const active_status& live : statuses)
		{
			if (message.statuses.size() >= hb::shared::net::max_active_statuses)
			{
				break;
			}
			hb::shared::net::active_status_entry entry;
			entry.status_effect_id = static_cast<std::uint16_t>(live.status_effect_id);
			// remaining_ms is 64-bit on the wire (spells.md 4.41), so there is no saturation to explain and no
			// duration a countdown ring can be wrong about. It used to be a u16 and a status past ~65 s
			// reported a flatly wrong number, silently - the failure the widening exists to remove.
			//
			// AN INDEFINITE STATUS REPORTS 0, AND THAT IS AN AGREED ENCODING RATHER THAN A FALLBACK. The
			// client's icon bar already reads 0 as "no duration" and deliberately draws NO countdown pie for
			// it ("a dial that never moves reads as a broken widget"), and the status overlay's fade already
			// reads it as untimed - so an unbounded status needed no wire change, no new field and no new
			// message. Written as an explicit branch rather than left to `max(0, 0 - now)` arriving at the
			// same number by accident: the accident holds only while `now` is positive, and the meaning of
			// this value is worth stating where it is produced.
			const double remaining = live.expires_at <= status_indefinite_expiry
			                             ? 0.0
			                             : std::max(0.0, live.expires_at - now) * milliseconds_per_second;
			entry.remaining_ms = static_cast<std::uint64_t>(remaining);
			entry.stacks = static_cast<std::uint8_t>(std::clamp(live.stacks, 1, max_wire_stacks));
			// --- WHAT A TICKING STATUS TICKS FOR (spells.md 4.78) ---
			//
			// THE LIVE MAGNITUDE, never the catalogue's: it is the number each tick rolls against, fixed when the status
			// landed - already scaled by its applier's stat - and one poison lands at 12 while another lands at 18, which
			// is the whole reason it rides per entry. 0 is the contract's "none".
			entry.magnitude = static_cast<std::int32_t>(live.magnitude);
			// THE INTERVAL IN WHOLE MILLISECONDS, through status_tick_wire_ms - the exact inverse of the conversion
			// apply_status made, so the wire states the tick_ms the row authored. 0 is the contract's "not periodic".
			entry.tick_ms = status_tick_wire_ms(live.tick_interval);
			message.statuses.push_back(entry);
		}
		return message;
	}

	void world_runtime::broadcast_status_effects(std::uint32_t object_id,
	                                             const std::vector<active_status>& statuses, double now)
	{
		// CONCEALMENT IS RECONCILED HERE, AND HERE IS THE WHOLE REASON IT IS RELIABLE. This function's contract
		// is already "this entity's status set changed" - every apply, every removal, every expiry and every
		// death funnels through it - so hanging invisibility's appear/vanish reconcile off it means there is no
		// list of call sites to keep in step and no way to add a new status path that forgets to do it.
		//
		// BEFORE THE BROADCAST, not after: an enemy who just lost sight must be dropped from known_ids before
		// the set goes out, or they receive a status update for an entity they have been told vanished. In the
		// other direction stream_to sends the freshly-visible entity its own status set on appearance, so the
		// broadcast below is not the only thing that informs them.
		refresh_concealment(object_id, statuses);
		// The COMPLETE current set, always - the client replaces its view wholesale and never accumulates, so
		// an empty list is a valid and meaningful message: it is how an expiry is announced.
		broadcast_to_observers_of(object_id, build_status_effects(object_id, statuses, now).serialize(), true);
	}

	hb::shared::net::spell_hit world_runtime::make_status_tick_hit(std::uint32_t victim_id,
	                                                               std::uint32_t source_id, int applied,
	                                                               bool killed)
	{
		namespace game = hb::shared::game;

		hb::shared::net::spell_hit hit;
		hit.cast_id = 0; // there is no cast; 0 is already this project's word for that
		hit.caster_id = source_id;
		hit.target_id = victim_id;
		hit.spell_id = 0; // a status is not a spell
		// ELEMENT 0, WHICH IS NOW NAMED MAGIC (spells.md 4.73b renamed damage_element's 0 from `none`), and it is
		// the honest value twice over: the wards judge a tick as the Magic element (magic_pass_aspects, in the
		// sweep below), and the field is UNREAD here anyway - spell_id 0 is what tells the client this hit is not
		// a spell, and the client decides spell-versus-not by spell_id, never by the element.
		hit.element = static_cast<std::uint8_t>(game::damage_element::magic);
		hit.result = static_cast<std::uint8_t>(game::spell_hit_result::landed);
		hit.killed = killed ? 1 : 0;
		hit.splash = 0; // a tick has no footprint, so it is never the splashed part of one
		hit.amount = applied;
		return hit;
	}

	std::optional<hb::shared::net::spell_hit> world_runtime::status_tick_announcement(std::uint32_t victim_id,
	                                                                                 std::uint32_t source_id,
	                                                                                 int applied, bool killed)
	{
		// A TICK THAT TOOK NOTHING SAYS NOTHING - whether the floor, a ward or anything else zeroed it. A 0 would draw a
		// misleading 0 over the victim once a second; the server log (note_tick) still records every such tick.
		if (applied <= 0)
		{
			return std::nullopt;
		}
		return make_status_tick_hit(victim_id, source_id, applied, killed);
	}

	int world_runtime::status_tick_payable(int amount, int floor_hp, int current_hp)
	{
		// damage_floor_hp above 0 is poison's rule: its own ticks bring the victim to that floor and never past it. At 0
		// - burn's - a tick pays in full, and kills. The floor is asked of the WARDED amount rather than the roll,
		// because "never below the floor" is a question about the damage actually going to be taken; a nullified tick
		// is already 0 and gives the floor nothing to clamp.
		return floor_hp > 0 ? std::min(amount, std::max(0, current_hp - floor_hp)) : amount;
	}

	bool world_runtime::status_tick_comes_due(active_status& live, double now)
	{
		if (live.tick_interval <= 0.0 || live.next_tick_at <= 0.0 || now < live.next_tick_at)
		{
			return false; // not periodic, or not yet
		}
		live.next_tick_at = now + live.tick_interval;
		return true;
	}

	bool world_runtime::creature_takes_status_ticks(const npc& subject)
	{
		// ALIVE IS THE WHOLE TEST. kill_creature sheds a corpse's statuses, and one that survives the death takes no tick
		// on the body; every living state - wandering, chasing, returning, following, mid-step, flinching - ticks exactly
		// the same. The declaration says why a movement gate must never be added here.
		return !subject.dead;
	}

	bool world_runtime::player_takes_status_ticks(const client_session& session)
	{
		// THE PLAYER HALF OF THE SAME TEST, and alive is the whole of it too (spells.md 4.79). The player sweep never
		// needed one while a death emptied every list; a status that persists through death leaves a corpse carrying it,
		// and a tick paid to a body at 0 hp is a second kill.
		return !session.dead;
	}

	void world_runtime::tick_status_effects(double now)
	{
		// ONE sweep, and it touches only entities that actually carry a status - which is what makes it free in
		// the common case. This replaces the original's global DEF_DELAYEVENTTYPE_MAGICRELEASE event list,
		// which had to be scanned end to end to find one target's statuses.
		// one due tick, gathered during the walk and applied AFTER it. The separation is not tidiness: a tick
		// that kills runs kill_player / kill_creature, which SHED the victim's status vector and broadcast what
		// survived - and doing that while a range-for is walking that same vector invalidates the iterator.
		// That case is live, not hypothetical: burn has no damage_floor_hp (world.db 0088), and since 0113 Fire Wall and
		// Fire Field apply it as well as Mass Fire Strike and Meteor Strike - so a burn tick really does kill, after the
		// victim has stepped out of the fire, and its own caster included.
		struct due_tick
		{
			// THE ROLL AND WHAT THE WARD LEFT OF IT, both kept, because the log line has to be able to say
			// "rolled 7 magic x0.00 paid 0" - a nullified tick that recorded only its zero would be
			// indistinguishable from a status whose magnitude was never seeded (spells.md 4.68).
			int rolled = 0;
			int amount = 0;
			int floor_hp = 0;
			// WHO AND WHAT APPLIED THE STATUS (spells.md 4.74): the tick names source.caster_id, and the log line prints
			// the whole chain.
			status_source source;
			// THE STATUS'S OWN NAME for the record, not its id: a poison and a burn tick identically and the
			// log is the only place they can be told apart. A view into the catalog row rather than a copy -
			// the definition outlives the sweep and nothing here rehashes m_spells.
			std::string_view status_name;
		};
		std::vector<due_tick> due;

		// --- A PERIODIC TICK ANNOUNCES ITSELF, exactly as every other damage source does ---
		//
		// IT NEVER DID, AND NOTHING HAD EXPOSED IT: broadcast_spell_hit was reachable only from the spell
		// resolver, so a status that damages over time took health away in silence. Poison is the first
		// periodic status ever shipped, which is why "the mechanic is correct, the feedback is missing"
		// (user, 2026-09-07: damage after the cloud ended was real and invisible). NOT poison-specific and
		// not field-specific - burn has the same shape and inherits this.
		//
		// THE THREE FIELDS THAT HAVE NO OBVIOUS ANSWER, and what each one honestly is:
		//
		//   cast_id 0    - THERE IS NO CAST, and 0 is already this project's word for that (m_next_cast_id
		//                  starts at 1 precisely so 0 can mean "no cast"). The client looks a hit's cast up
		//                  to place it on that cast's beat schedule; finding none it falls through to
		//                  delay = 0, which is exactly right for a tick that has already landed. Inventing a
		//                  synthetic id would buy nothing and would collide with a real one the day the
		//                  ranges met.
		//   spell_id 0   - a status is not a spell. The applier may have been a spell, a potion or an item,
		//                  and the status catalogue is deliberately shared between all three; putting the
		//                  STATUS id in a field the client resolves against the SPELL catalogue would be a
		//                  lie that only shows up in a tooltip much later.
		//   element 0    - MAGIC, since spells.md 4.73b renamed code 0 (it was `none`). The status catalogue carries
		//                  no element column, the wards judge a tick as the Magic element, and the client decides
		//                  spell-versus-not by spell_id 0 and never reads the element of a tick at all.
		//
		// `landed`, ALWAYS: a tick is neither resisted nor immune - the resist roll happened once, when the
		// status was applied. And it is only ever sent for a tick that actually took health (the callers
		// apply nothing when `applied` is 0), so poison's damage_floor_hp stopping a tick dead cannot draw a
		// misleading 0 over anybody's head - AND THAT IS NOW ALSO HOW A WARDED TICK STAYS QUIET (4.68): a tick
		// the victim's magic protection scaled to nothing takes no health, so it announces nothing, and the
		// alternative - sending a 0, or sending `immune` once a second for the poison's whole duration - was
		// refused for the reason the user gave about the cloud: the ward is already on their status bar with its
		// own icon and countdown, and that is where "you are immune" belongs, continuously, rather than as a
		// caption repeated every second. The SERVER LOG still records every nullified tick (log::debug below).
		//
		// The message itself is built by make_status_tick_hit, which is static and pure so
		// self_test_status_tick_readout can pin every one of those answers without a world.
		const auto announce_status_tick = [this](std::uint32_t victim_id, std::uint32_t source_id, int applied,
		                                         bool killed)
		{
			// NOTHING AT ALL FOR A TICK THAT TOOK NOTHING - status_tick_announcement is where that rule lives, so the
			// self-test pins the function this line actually calls.
			if (const std::optional<hb::shared::net::spell_hit> hit =
			        status_tick_announcement(victim_id, source_id, applied, killed))
			{
				broadcast_spell_hit(*hit);
			}
		};

		// ONE LINE PER TICK THAT CAME DUE, whether it took health or not - and the "or not" is the point. A
		// nullified tick sends the client nothing at all, so if the record were also gated on `applied > 0`
		// there would be NO evidence anywhere that the tick happened, which is precisely the shape of the bug
		// this whole item exists to have fixed (102 hp gone while every damage line read IMMUNE). At debug for
		// the reason the field tick's line is: it is one line a second per afflicted entity, and only ever while
		// something is actually afflicted.
		const auto note_tick = [](std::string_view kind, std::uint32_t victim_id, std::string_view status_name,
		                          int rolled, double magic_scale, int applied, int hp_before, int hp_after,
		                          bool killed, const status_source& source)
		{
			// THE CHAIN OF COMMAND ON EVERY TICK (spells.md 4.74): which caster, spell, cast and field this status came
			// from, so a tick line alone walks it back to the field and the cast that placed it.
			log::debug("status tick: {} {} '{}' rolled {} magic x{:.2f} paid {} hp {}->{}{}{} [{}]", kind, victim_id,
			           status_name, rolled, magic_scale, applied, hp_before, hp_after,
			           applied == 0 && magic_scale <= 0.0 ? " NULLIFIED" : "", killed ? " KILLED" : "",
			           describe_status_source(source));
		};

		// takes_ticks IS THE CARRIER'S OWN GATE (player_takes_status_ticks / creature_takes_status_ticks) and damage
		// ANSWERS WHETHER ITS TICK KILLED. Both arrived with spells.md 4.79 and for one reason: a status can now outlive
		// its carrier's death, so an emptied list is no longer the sign of a kill, and a surviving periodic status must
		// not go on striking the body.
		const auto sweep = [&](std::vector<active_status>& statuses, std::uint32_t object_id, bool takes_ticks,
		                       auto&& damage)
		{
			if (statuses.empty())
			{
				return;
			}
			due.clear();
			// --- WHAT THE VICTIM'S OWN WARDS LEAVE OF A TICK (spells.md 4.68, user 2026-09-08) ---
			//
			// *"Absolute magic protection means absolute. It allows the player to ignore magic all together."*
			// The rider gate closed earlier the same day stopped a ward-refused status from ever LANDING; it did
			// nothing about a poison already burning, and this sweep consulted protection NOWHERE - so raising
			// Absolute Magic Protection over a live poison left it ticking at full strength, which is the 102 hp
			// the user measured while every damage line read IMMUNE.
			//
			// SCALED, NOT GATED, and that shape is the ruling rather than an implementation detail. At a
			// remainder of 0.0 the tick is zero, so absoluteness FALLS OUT of the general rule instead of being
			// a special case bolted on beside it - and the same line hands Magic Protection's 50% a halved
			// poison tick, which is what it already does to every other magic number. A `<= 0` gate would have
			// worked for the reported case and left that arbitrary exception standing.
			//
			// IT NULLIFIES, IT DOES NOT DISPEL. Nothing here touches the status: it stays in the list, keeps its
			// icon, and expires on its own schedule below, so a poison that outlives the ward resumes hurting
			// the moment the ward drops. Removing it would make every protection a cleanse, and cleansing is
			// Cancellation's job.
			//
			// A TICK CARRIES magic_pass_aspects(), {magic, elemental} - THE MAGIC ELEMENT'S SET, NOT A BARE CODE
			// (world.db 0112; spells.md 4.73b). A STATUS carries no type of its own - `status_effects` has no type
			// column - so there is nothing to read, and inventing one here would be code deciding a schema question.
			// A tick inherits nothing from the spell that applied it either: the status outlives the cast.
			//
			// IT WAS A BARE `magic` UNTIL 0112, AND STAYING BARE WOULD HAVE BEEN THE BUG. 0112 re-keys Magic
			// Protection and Absolute Magic Protection from `magic` onto the hidden `elemental` group, so a tick
			// asking `magic` alone would match neither ward - Absolute Magic Protection would stop nullifying a
			// poison already burning, which is the exact 102 hp fault 4.68 was written to close. The set carries
			// both codes, so a tick is judged the way it always was, on either database.
			//
			// When a status gains a type of its own, a poison carrying `earth` will be judged as Earth and nothing on
			// this line needs revisiting - only the value it is handed. Nothing slips past today: every periodic
			// status in the catalogue (poison, burn) is applied only through a spell outcome.
			//
			// COMPUTED LAZILY AND ONCE, on the first tick that actually comes due, because the overwhelmingly
			// common case is a sweep over an entity carrying a ward or a chill and no periodic status at all -
			// and that case must stay the empty walk it has always been.
			std::optional<double> magic_scale;
			for (active_status& live : statuses)
			{
				// PERIODIC TICKS (spell_effects.md sect. 7): roll [status_tick_roll_min, magnitude], then floor the victim
				// at the status's damage_floor_hp. POISON AND BURN ARE BOTH LIVE AND DIFFER EXACTLY THERE: poison's floor
				// is 1, so its own ticks bring a body to 1 hp and never past it (user, 2026-09-10: "Poison should not
				// kill entities"), while burn's is 0 and its ticks kill. The floor is the status's, never this sweep's.
				//
				// NOTHING ABOUT THE CARRIER IS ASKED HERE, and that is pinned (self_test_status_tick_sweep_rules): a
				// creature chasing, fleeing or mid-step ticks exactly as one standing still. "A chasing NPC's poison
				// stopped" was the 1-hp floor paying 0 - the live log showed the ticks never stopped.
				if (!status_tick_comes_due(live, now))
				{
					continue;
				}
				// A CORPSE TAKES NO TICK, AND ITS CLOCK KEEPS RUNNING (spells.md 4.79). The clock moved one line up whether
				// or not the carrier lives, so a periodic status that survived its carrier's death resumes on its own
				// cadence when the body stands up rather than firing a backlog tick the instant it does. Paying it instead
				// would strike a body at 0 hp, which apply_health_delta reads as a kill: a second death on one corpse,
				// judged and decayed a second time.
				if (!takes_ticks)
				{
					continue;
				}
				if (live.magnitude > 0)
				{
					const status_effect_definition* def = m_spells.status_of(live.status_effect_id);
					if (!magic_scale.has_value())
					{
						magic_scale =
							status_protection_scale(statuses, hb::shared::game::magic_pass_aspects());
					}
					const int rolled = m_roll.range(hb::shared::game::status_tick_roll_min, live.magnitude);
					due.push_back({rolled, protection_scaled_damage(rolled, *magic_scale),
					               def != nullptr ? def->damage_floor_hp : 0, live.source,
					               def != nullptr ? std::string_view(def->internal_name)
					                              : std::string_view("(unknown)")});
				}
			}
			for (const due_tick& tick : due)
			{
				// THE REMAINDER IS HANDED DOWN rather than recomputed, so the number the log prints is the same
				// one the amount was scaled by. It is always set here - `due` is only ever pushed to after it is
				// filled - and value_or keeps that a fact rather than an assumption.
				if (damage(tick, magic_scale.value_or(1.0)))
				{
					// THE TICK KILLED THE VICTIM, and the death has already shed the list and announced what survived. The
					// rest of the due ticks were gathered from a living body and are not paid to the corpse, and the expiry
					// below waits for the next sweep, which walks the corpse's survivors with the tick gate shut. This used
					// to ask statuses.empty(), the same question only while a death emptied every list: a status that
					// persists through death (spells.md 4.79) leaves it non-empty, and the next due tick would have struck
					// the corpse.
					return;
				}
			}
			const std::size_t before = statuses.size();
			// THROUGH status_expired, NEVER `live.expires_at <= now`. The inline comparison that used to be
			// here is TRUE for an indefinite status (expires_at 0.0) on the first sweep after it lands, so it
			// would apply, broadcast and delete an Invisibility inside one 2 ms poll - which on a client is
			// indistinguishable from the spell doing nothing.
			std::erase_if(statuses, [now](const active_status& live)
			              { return status_expired(live.expires_at, now); });
			if (statuses.size() != before)
			{
				// the COMPLETE current set, which is empty when the last status expired - that empty list IS
				// how an expiry is announced, and the client replaces its view wholesale from it
				broadcast_status_effects(object_id, statuses, now);
			}
		};

		for (client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue;
			}
			sweep(session.statuses, session.entity.id(), player_takes_status_ticks(session),
			      [&](const due_tick& tick, double magic_scale)
			      {
				      // THE FLOOR IS ASKED OF THE WARDED AMOUNT (status_tick_payable): tick.amount is already what the
				      // victim's magic protection left of the roll.
				      const int applied = status_tick_payable(tick.amount, tick.floor_hp, session.current_hp);
				      // READ BEFORE THE HEALTH CALL, both of them: a kill retires the body, so the id and the
				      // pool-before are taken while the session is unambiguously the victim. Reading the pool
				      // back AFTER is safe for the reason the beat resolver states - kill_player only MARKS
				      // dead and never erases - and it is the only way the line can state the delta that was
				      // applied rather than the one that was rolled.
				      const std::uint32_t victim_id = session.entity.id();
				      const int hp_before = session.current_hp;
				      bool killed = false;
				      if (applied > 0)
				      {
					      // --- A PLAYER A TICK KILLS IS JUDGED EXACTLY AS ONE THE SPELL KILLS (spells.md 4.74) ---
					      //
					      // THE SOURCE'S LIVE SESSION, looked up fresh by id the way the field tick looks up its
					      // caster. This used to be health_source{nullptr, ...} for every victim, and a null session is
					      // not a detail when the victim is a PLAYER: apply_health_delta records PvP aggression and
					      // judges a murder only through source.player, so a burn that killed a same-faction player
					      // branded nobody - while the Mass Fire Strike that lit it, or a Fire Wall's own strike, would
					      // have. The spell path's own rule is that a splash kill is still a kill and must still be
					      // judged, and a tick is that same kill arriving a few seconds later.
					      //
					      // WHAT IT DOES NOT CHANGE. A source who has logged out resolves to nothing and the kill goes
					      // unbranded, which is the consequence the field tick already documents (branding an absent
					      // player would be a write to their stored record). Object ids are never reused, so a stale
					      // source cannot resolve to somebody else. A player burning in their OWN fire is still judged
					      // by nobody: the id is their own, and apply_health_delta's self_inflicted test refuses both
					      // the aggression mark and the judgement. And a CREATURE victim, below, still takes no
					      // session, so a status kill still grants no experience (the user's ruling).
					      killed = apply_health_delta(session, -applied,
					                                  health_source{find_session(tick.source.caster_id),
					                                                tick.source.caster_id},
					                                  nullptr, now);
				      }
				      // AFTER the health call, never before: apply_health_delta pushes the bar and (on a kill) retires
				      // the body, and the wire order every other damage site uses is bar first, number second.
				      announce_status_tick(victim_id, tick.source.caster_id, applied, killed);
				      note_tick("player", victim_id, tick.status_name, tick.rolled, magic_scale, applied, hp_before,
				                session.current_hp, killed, tick.source);
				      return killed;
			      });
		}
		for (npc& subject : m_npcs)
		{
			// creature_takes_status_ticks is the whole TICK eligibility test, and it asks nothing about movement. It gates
			// the ticks and not the walk (spells.md 4.79): a corpse's list is empty unless a status survived the death, and
			// a survivor keeps its clock and expires on it while the corpse lingers, exactly as a player corpse's does.
			sweep(subject.statuses, subject.entity.id(), creature_takes_status_ticks(subject),
			      [&](const due_tick& tick, double magic_scale)
			      {
				      const int applied = status_tick_payable(tick.amount, tick.floor_hp, subject.current_hp);
				      const std::uint32_t victim_id = subject.entity.id();
				      const int hp_before = subject.current_hp;
				      bool killed = false;
				      if (applied > 0)
				      {
					      // NO SESSION FOR A CREATURE VICTIM, deliberately and unlike the player sweep above: on a
					      // creature, source.player is what PAYS EXPERIENCE, and a status kill grants none (the user's
					      // ruling). The id still reaches retaliation, so a creature a burn is killing turns on
					      // whoever lit it.
					      killed = apply_health_delta(subject, -applied, health_source{nullptr, tick.source.caster_id},
					                                  nullptr, now);
				      }
				      announce_status_tick(victim_id, tick.source.caster_id, applied, killed);
				      note_tick("npc", victim_id, tick.status_name, tick.rolled, magic_scale, applied, hp_before,
				                subject.current_hp, killed, tick.source);
				      return killed;
			      });
		}
	}

	// --- NPC dialogue (working/reference/historical/docs/plans/npc-dialogue.md) ---

	namespace
	{

		// THE faction gate for talking to an NPC: anything except a hostile may be interacted with (friendly OR
		// neutral), so the default traveler faction can talk to the neutral town keepers. The single most likely
		// rule to be tuned (e.g. to strict same-faction) - flip it here and nowhere else.
		[[nodiscard]] bool npc_interaction_allowed(const hb::shared::game::player& player,
		                                           const hb::shared::game::entity& npc_entity)
		{
			namespace game = hb::shared::game;
			return game::compute_relationship(game::identity_of_player(player),
			                                  game::identity_of_creature(npc_entity)) != game::relationship::enemy;
		}

	} // namespace

	void world_runtime::handle_npc_interact(client_session& session,
	                                        const hb::shared::net::npc_interact_request& request)
	{
		namespace game = hb::shared::game;
		if (session.dead)
		{
			return; // a corpse holds no conversations
		}
		npc* target = find_npc(request.npc_guid);
		if (target == nullptr || target->dead || target->map_name != session.map_name)
		{
			return; // unknown, dying, or elsewhere: drop silently (like a stale attack request)
		}
		const creature_template* tmpl = m_creatures.template_of(target->creature_id);
		if (tmpl == nullptr || !tmpl->interactable)
		{
			return; // not a talkable NPC
		}
		if (!npc_interaction_allowed(session.entity, target->entity))
		{
			return; // hostile: no chatting with the enemy
		}
		const int distance = game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(),
		                                              target->entity.tile_x(), target->entity.tile_y());
		if (distance > game::npc_interaction_range_tiles)
		{
			return; // too far: the client approaches first, so this only drops forged/stale requests
		}
		const std::vector<npc_greeting>& greetings = m_dialogue.greetings_of(target->creature_id);
		if (greetings.empty())
		{
			return; // interactable but nothing authored yet: nothing to show
		}
		// opening a new interaction implicitly abandons any previous one (one conversation at a time)
		end_npc_interaction(session, true);
		const npc_greeting& rolled =
			greetings[static_cast<std::size_t>(m_roll.range(0, static_cast<int>(greetings.size()) - 1))];
		session.talk_npc_guid = request.npc_guid;
		session.talk_node_id = 0; // 0 = the offering menu
		hb::shared::net::npc_interact_open open;
		open.npc_guid = request.npc_guid;
		open.greeting_id = static_cast<std::uint32_t>(rolled.id);
		session.conn.queue_message(open.serialize());
		log::info("npc talk: '{}' opened '{}' (guid {}), greeting '{}'", session.name, target->internal_name,
		          request.npc_guid, rolled.internal_name);
	}

	void world_runtime::handle_npc_offering(client_session& session,
	                                        const hb::shared::net::npc_offering_request& request)
	{
		namespace game = hb::shared::game;
		if (session.talk_npc_guid == 0 || session.talk_npc_guid != request.npc_guid)
		{
			return; // no open conversation with that NPC
		}
		npc* target = find_npc(request.npc_guid);
		if (target == nullptr || target->dead)
		{
			end_npc_interaction(session, true); // partner vanished under us
			return;
		}
		// the offering must be one of THIS creature's rows (a forged id for another NPC is dropped)
		const std::vector<npc_offering>& offerings = m_dialogue.offerings_of(target->creature_id);
		const auto found = std::find_if(offerings.begin(), offerings.end(),
		                                [&](const npc_offering& offering)
		                                { return offering.id == static_cast<int>(request.offering_id); });
		if (found == offerings.end())
		{
			return;
		}
		if (found->kind != static_cast<int>(game::offering_kind::talk))
		{
			return; // shop/quest/repair are later slices: accepted-but-inert rows
		}
		if (found->talk_node_id == 0 || m_dialogue.node_of(found->talk_node_id) == nullptr)
		{
			return; // a talk offering with no (valid) entry node: nothing to enter
		}
		session.talk_node_id = static_cast<std::uint32_t>(found->talk_node_id);
		hb::shared::net::npc_talk_state state;
		state.npc_guid = request.npc_guid;
		state.node_id = session.talk_node_id;
		session.conn.queue_message(state.serialize());
		log::info("npc talk: '{}' entered talk node {} on '{}'", session.name, found->talk_node_id,
		          target->internal_name);
	}

	void world_runtime::handle_npc_choice(client_session& session,
	                                      const hb::shared::net::npc_choice_request& request)
	{
		namespace game = hb::shared::game;
		if (session.talk_npc_guid == 0 || session.talk_npc_guid != request.npc_guid ||
		    session.talk_node_id == 0)
		{
			return; // no open conversation, or still on the offering menu (choices live inside nodes)
		}
		// the choice must belong to the node the conversation actually stands at
		const std::vector<npc_talk_choice>& choices = m_dialogue.choices_of(static_cast<int>(session.talk_node_id));
		const auto found = std::find_if(choices.begin(), choices.end(),
		                                [&](const npc_talk_choice& choice)
		                                { return choice.id == static_cast<int>(request.choice_id); });
		if (found == choices.end())
		{
			return;
		}
		switch (static_cast<game::talk_action>(found->action))
		{
		case game::talk_action::branch:
		{
			if (found->next_node_id == 0 || m_dialogue.node_of(found->next_node_id) == nullptr)
			{
				return; // a branch with no (valid) target: authoring hole, ignore the click
			}
			session.talk_node_id = static_cast<std::uint32_t>(found->next_node_id);
			hb::shared::net::npc_talk_state state;
			state.npc_guid = request.npc_guid;
			state.node_id = session.talk_node_id;
			session.conn.queue_message(state.serialize());
			log::info("npc talk: '{}' chose '{}' -> node {}", session.name, found->internal_name,
			          found->next_node_id);
			break;
		}
		case game::talk_action::close:
			log::info("npc talk: '{}' chose closing '{}'", session.name, found->internal_name);
			end_npc_interaction(session, true);
			break;
		default:
			break; // unknown action value (future authoring): ignore rather than guess
		}
	}

	void world_runtime::end_npc_interaction(client_session& session, bool notify)
	{
		if (session.talk_npc_guid == 0)
		{
			return;
		}
		if (notify)
		{
			hb::shared::net::npc_interact_end end;
			end.npc_guid = session.talk_npc_guid;
			session.conn.queue_message(end.serialize());
		}
		log::info("npc talk: '{}' ended conversation with guid {}", session.name, session.talk_npc_guid);
		session.talk_npc_guid = 0;
		session.talk_node_id = 0;
		session.shop_id = 0; // an open shop lives inside the interaction; ending it closes the shop too
		session.spell_shop_id = 0; // and so does an open spell shop
	}

	void world_runtime::end_npc_interactions_with(std::uint32_t npc_guid)
	{
		for (client_session& client : m_clients)
		{
			if (client.entered && client.talk_npc_guid == npc_guid)
			{
				end_npc_interaction(client, true);
			}
		}
	}

	void world_runtime::enforce_npc_interaction_range(client_session& session)
	{
		if (session.talk_npc_guid == 0)
		{
			return;
		}
		static_cast<void>(in_range_interaction_partner(session)); // ends the conversation when out of earshot
	}

	const npc* world_runtime::in_range_interaction_partner(client_session& session)
	{
		namespace game = hb::shared::game;
		const npc* target = find_npc(session.talk_npc_guid);
		if (target == nullptr || target->dead || target->map_name != session.map_name)
		{
			end_npc_interaction(session, true); // the partner vanished under us
			return nullptr;
		}
		const int distance = game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(),
		                                              target->entity.tile_x(), target->entity.tile_y());
		if (distance > game::npc_interaction_range_tiles)
		{
			end_npc_interaction(session, true); // walked out of earshot
			return nullptr;
		}
		return target;
	}

	// --- shops (.claude/design/plans/completed/shop-dialog.md) ---

	const shop_definition* world_runtime::validate_shop_action(client_session& session, std::uint32_t npc_guid)
	{
		if (session.dead || session.shop_id == 0 || session.talk_npc_guid == 0 ||
		    session.talk_npc_guid != npc_guid)
		{
			return nullptr; // no shop open with that NPC (stale/forged request)
		}
		// re-validate the player still stands within interaction range of the shop's NPC on EVERY action
		// (the move-driven auto-end already enforces this, but a request must never trust that race)
		if (in_range_interaction_partner(session) == nullptr)
		{
			return nullptr; // the shopkeeper vanished or the player walked out of trading range: ended
		}
		const shop_definition* shop = m_shops.shop_of(static_cast<int>(session.shop_id));
		if (shop == nullptr)
		{
			// the shop definition disappeared (live authoring edit): close the whole interaction
			end_npc_interaction(session, true);
			return nullptr;
		}
		return shop;
	}

	void world_runtime::handle_shop_open(client_session& session,
	                                     const hb::shared::net::shop_open_request& request)
	{
		namespace game = hb::shared::game;
		// mirrors handle_npc_offering: a shop opens INSIDE an already-open interaction with that NPC
		if (session.dead || session.talk_npc_guid == 0 || session.talk_npc_guid != request.npc_guid)
		{
			return;
		}
		npc* target = find_npc(request.npc_guid);
		if (target == nullptr || target->dead)
		{
			end_npc_interaction(session, true); // partner vanished under us
			return;
		}
		// the offering must be one of THIS creature's rows, and must actually be a shop offering
		const std::vector<npc_offering>& offerings = m_dialogue.offerings_of(target->creature_id);
		const auto found = std::find_if(offerings.begin(), offerings.end(),
		                                [&](const npc_offering& offering)
		                                { return offering.id == static_cast<int>(request.offering_id); });
		if (found == offerings.end() || found->kind != static_cast<int>(game::offering_kind::shop))
		{
			return;
		}
		const shop_definition* shop = m_shops.shop_of(found->shop_id);
		if (shop == nullptr)
		{
			log::warning("shop: offering {} on '{}' references unknown shop {} (ignored)", found->id,
			             target->internal_name, found->shop_id);
			return;
		}

		session.shop_id = static_cast<std::uint32_t>(shop->id);
		session.spell_shop_id = 0; // one shop at a time inside an interaction
		session.talk_node_id = 0; // the shop replaces any talk node the conversation stood at

		hb::shared::net::shop_open open;
		open.npc_guid = request.npc_guid;
		open.shop_id = static_cast<std::uint32_t>(shop->id);
		open.can_buy = shop->can_buy ? 1 : 0;
		open.can_sell = shop->can_sell ? 1 : 0;
		open.can_repair = shop->can_repair ? 1 : 0;
		for (const shop_item& listing : m_shops.items_of(shop->id))
		{
			if (open.stock.size() >= hb::shared::net::max_shop_stock)
			{
				break;
			}
			const item_definition* def = m_items.definition_of(listing.item_id);
			if (def == nullptr || def->buy_price < 0)
			{
				continue; // unknown or unbuyable listing: never offered
			}
			hb::shared::net::shop_stock_row row;
			row.item_id = static_cast<std::uint32_t>(listing.item_id);
			row.buy_price = def->buy_price;
			open.stock.push_back(row);
		}
		open.sold = load_buyback_rows(session);
		session.conn.queue_message(open.serialize());
		log::info("shop: '{}' opened '{}' (shop {}) at '{}' - {} ware(s), {} buy-back row(s)", session.name,
		          shop->internal_name, shop->id, target->internal_name, open.stock.size(), open.sold.size());
	}

	std::vector<hb::shared::net::shop_sold_row> world_runtime::load_buyback_rows(const client_session& session)
	{
		// the wrapper has no ORDER BY: read the character's rows whole and sort newest-first here (the pool
		// is capped at a dozen rows, so this is trivially cheap)
		struct pool_row
		{
			std::int64_t id = 0;
			int item_id = 0;
			int quantity = 1;
			int sale_value = 0;
			std::int64_t sold_at = 0;
		};
		std::vector<pool_row> rows;
		for (const hb::shared::db::row& record :
		     m_gamedata.select("buyback_history", {"id", "item_id", "quantity", "sale_value", "sold_at"},
		                       {{"account_id", session.account_id}, {"character_id", session.character_id}}))
		{
			pool_row row;
			row.id = as_int64(record.at("id"));
			row.item_id = static_cast<int>(as_int64(record.at("item_id")));
			row.quantity = static_cast<int>(as_int64(record.at("quantity")));
			row.sale_value = static_cast<int>(as_int64(record.at("sale_value")));
			row.sold_at = as_int64(record.at("sold_at"));
			if (m_items.definition_of(row.item_id) == nullptr)
			{
				log::warning("shop: buy-back row {} references unknown item {} (not served)", row.id, row.item_id);
				continue;
			}
			rows.push_back(row);
		}
		std::sort(rows.begin(), rows.end(),
		          [](const pool_row& a, const pool_row& b)
		          { return a.sold_at != b.sold_at ? a.sold_at > b.sold_at : a.id > b.id; });
		if (rows.size() > static_cast<std::size_t>(hb::shared::game::shop_buyback_pool_max))
		{
			rows.resize(static_cast<std::size_t>(hb::shared::game::shop_buyback_pool_max));
		}

		std::vector<hb::shared::net::shop_sold_row> sold;
		sold.reserve(rows.size());
		for (const pool_row& row : rows)
		{
			hb::shared::net::shop_sold_row wire;
			wire.buyback_id = static_cast<std::uint64_t>(row.id);
			wire.item_id = static_cast<std::uint32_t>(row.item_id);
			wire.quantity = static_cast<std::uint32_t>(std::max(1, row.quantity));
			wire.sale_value = row.sale_value;
			sold.push_back(wire);
		}
		return sold;
	}

	void world_runtime::send_shop_state(client_session& session)
	{
		hb::shared::net::shop_state state;
		state.npc_guid = session.talk_npc_guid;
		state.sold = load_buyback_rows(session);
		session.conn.queue_message(state.serialize());
	}

	// --- the Wizard Tower magic shop (.claude/design/plans/completed/magic-shop.md sect. 8) ---

	void world_runtime::handle_spell_shop_open(client_session& session,
	                                           const hb::shared::net::spell_shop_open_request& request)
	{
		namespace game = hb::shared::game;
		// mirrors handle_shop_open: a spell shop opens INSIDE an already-open interaction with that NPC
		if (session.dead || session.talk_npc_guid == 0 || session.talk_npc_guid != request.npc_guid)
		{
			return;
		}
		const npc* target = in_range_interaction_partner(session);
		if (target == nullptr)
		{
			return; // vanished, dead, another map or out of range: the interaction has been ended
		}
		// the offering must be one of THIS creature's rows, and must actually be a spell shop offering
		const std::vector<npc_offering>& offerings = m_dialogue.offerings_of(target->creature_id);
		const auto found = std::find_if(offerings.begin(), offerings.end(),
		                                [&](const npc_offering& offering)
		                                { return offering.id == static_cast<int>(request.offering_id); });
		if (found == offerings.end() || found->kind != static_cast<int>(game::offering_kind::spell_shop))
		{
			return;
		}
		const spell_shop_definition* shop = m_spell_shops.shop_of(found->spell_shop_id);
		if (shop == nullptr)
		{
			log::warning("spell shop: offering {} on '{}' references unknown spell shop {} (ignored)", found->id,
			             target->internal_name, found->spell_shop_id);
			return;
		}

		session.shop_id = 0; // one shop at a time inside an interaction
		session.spell_shop_id = static_cast<std::uint32_t>(shop->id);
		session.talk_node_id = 0; // the shop replaces any talk node the conversation stood at

		hb::shared::net::spell_shop_open open;
		open.npc_guid = request.npc_guid;
		open.spell_shop_id = static_cast<std::uint32_t>(shop->id);
		for (const spell_shop_listing& listing : m_spell_shops.spells_of(shop->id))
		{
			if (open.spells.size() >= hb::shared::net::max_spell_shop_rows)
			{
				break; // the load already warned about a list past the cap
			}
			const spell_definition* spell = m_spells.definition_of(listing.spell_id);
			if (spell == nullptr)
			{
				continue; // load drops these; guarded so a row can never name a spell the gate cannot find
			}
			hb::shared::net::spell_shop_row row;
			row.spell_id = static_cast<std::uint16_t>(spell->id);
			row.price = spell->buyable ? static_cast<std::int32_t>(spell->learn_cost)
			                           : hb::shared::net::spell_shop_price_not_for_sale;
			open.spells.push_back(row);
		}
		session.conn.queue_message(open.serialize());
		log::info("spell shop: '{}' opened '{}' (spell shop {}) at '{}' - {} spell(s)", session.name,
		          shop->internal_name, shop->id, target->internal_name, open.spells.size());
	}

	const spell_shop_definition* world_runtime::validate_spell_shop_action(client_session& session,
	                                                                       std::uint32_t npc_guid)
	{
		if (session.dead || session.spell_shop_id == 0 || session.talk_npc_guid == 0 ||
		    session.talk_npc_guid != npc_guid)
		{
			return nullptr; // no spell shop open with that NPC (stale/forged request)
		}
		// re-validated on EVERY learn, as the item shop re-validates every action
		if (in_range_interaction_partner(session) == nullptr)
		{
			return nullptr; // the teacher vanished or the player walked out of range: ended
		}
		const spell_shop_definition* shop = m_spell_shops.shop_of(static_cast<int>(session.spell_shop_id));
		if (shop == nullptr)
		{
			end_npc_interaction(session, true); // the definition disappeared under us
			return nullptr;
		}
		return shop;
	}

	void world_runtime::handle_spell_learn(client_session& session, const hb::shared::net::spell_learn_request& request)
	{
		using hb::shared::game::spell_learn_result;
		const spell_shop_definition* shop = validate_spell_shop_action(session, request.npc_guid);
		const spell_definition* spell = m_spells.definition_of(static_cast<int>(request.spell_id));

		// GATHER, THEN DECIDE. The verdict is spell_learn_gate's alone - a pure function pinned by
		// self_test_spell_learn_gate - so the order of refusals cannot drift with the shape of this handler.
		spell_learn_gate_input input;
		input.shop_open = shop != nullptr;
		input.sold_here = shop != nullptr && spell != nullptr && m_spell_shops.sells(shop->id, spell->id);
		if (spell != nullptr)
		{
			input.known = knows_spell(session, spell->spell_name);
			input.for_sale = spell->buyable;
			input.required_int = spell->required_int;
			input.required_spirit = spell->required_spirit;
			input.price = spell->learn_cost;
		}
		input.intelligence = session.stats.intelligence; // exactly the value the cast gate reads
		input.spirit = session.stats.spirit;
		input.gold = player_gold(session);

		spell_learn_result verdict = spell_learn_gate(input);
		if (verdict == spell_learn_result::learned)
		{
			// sold_here held, so spell is not null. grant_spell debits and records in one transaction and, on
			// success, has already sent inventory_update then spell_learned (learned).
			if (grant_spell(session, *spell, input.price))
			{
				log::info("shop audit: '{}' (character {}) LEARNED '{}' for {} gold at spell shop {}", session.name,
				          session.character_id, spell->spell_name, input.price, shop->id);
				return;
			}
			// every gate passed and the write did not land: nothing was kept, and no narrower code says why
			verdict = spell_learn_result::refused;
		}
		log::debug("spell shop: '{}' (character {}) refused spell {} - result {} (int {}/{} spi {}/{} gold {}/{})",
		           session.name, session.character_id, request.spell_id, static_cast<int>(verdict),
		           input.intelligence, input.required_int, input.spirit, input.required_spirit, input.gold,
		           input.price);
		hb::shared::net::spell_learned refusal;
		refusal.spell_id = request.spell_id;
		refusal.result = static_cast<std::uint8_t>(verdict);
		session.conn.queue_message(refusal.serialize());
	}

	void world_runtime::handle_shop_buy(client_session& session,
	                                    const hb::shared::net::shop_buy_request& request)
	{
		namespace game = hb::shared::game;
		const shop_definition* shop = validate_shop_action(session, request.npc_guid);
		if (shop == nullptr || !shop->can_buy)
		{
			return;
		}
		const int quantity =
			std::clamp(static_cast<int>(request.quantity), 1, game::shop_max_buy_quantity);
		// the ware must be part of THIS shop's listing (a forged item_id for another shop's stock is dropped)
		const std::vector<shop_item>& listings = m_shops.items_of(shop->id);
		const bool stocked = std::any_of(listings.begin(), listings.end(),
		                                 [&](const shop_item& listing)
		                                 { return listing.item_id == static_cast<int>(request.item_id); });
		const item_definition* def = m_items.definition_of(static_cast<int>(request.item_id));
		if (!stocked || def == nullptr || def->buy_price < 0)
		{
			return; // not stocked here / not buyable
		}
		// bag room: stacks count in full (mirror the pickup cap; currency is never buyable so no exemption)
		if (bag_item_load(session) + quantity > m_ground.inventory_item_max)
		{
			send_action_notice(session, hb::shared::net::notice_code::inventory_full);
			return;
		}
		const std::int64_t cost = static_cast<std::int64_t>(def->buy_price) * quantity;
		if (player_gold(session) < cost)
		{
			send_action_notice(session, hb::shared::net::notice_code::cannot_afford);
			return;
		}
		// grant first, then charge for exactly what landed (a mint failure mid-grant is a db fault; the
		// player is only ever charged for goods actually received)
		const int granted = grant_item(session, *def, quantity, def->max_durability);
		if (granted <= 0)
		{
			log::warning("shop: '{}' buy of {}x '{}' granted nothing (db fault?)", session.name, quantity,
			             def->item_name);
			return;
		}
		const std::int64_t charged = static_cast<std::int64_t>(def->buy_price) * granted;
		spend_gold(session, charged);
		send_inventory_snapshot(session);
		log::info("shop audit: '{}' (character {}) BOUGHT {}x '{}' for {} gold at shop {}", session.name,
		          session.character_id, granted, def->item_name, charged, shop->id);
	}

	void world_runtime::handle_shop_sell(client_session& session,
	                                     const hb::shared::net::shop_sell_request& request)
	{
		namespace game = hb::shared::game;
		const shop_definition* shop = validate_shop_action(session, request.npc_guid);
		if (shop == nullptr || !shop->can_sell)
		{
			return;
		}
		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end() || found->location != location_inventory)
		{
			return; // not owned / not a bag item (the Sell tab only accepts bag drags)
		}
		const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		if (def == nullptr)
		{
			return;
		}
		// currency can never be sold (selling gold for gold), and a worthless item has no sale (guard
		// sell_price > 0 so nothing is ever "sold for nothing")
		if (def->item_type == static_cast<int>(game::item_type::currency) || def->sell_price <= 0)
		{
			send_action_notice(session, hb::shared::net::notice_code::not_sellable);
			return;
		}

		// capture what is being sold, then split the stack: the client's picked amount, clamped to the stack
		// (0 or over = the whole stack, mirroring a drop). A partial sale keeps the remainder in the bag.
		const int item_id = static_cast<int>(found->item_id);
		const int stack = std::max(1, static_cast<int>(found->quantity));
		const int durability = static_cast<int>(found->current_durability);
		int quantity = static_cast<int>(request.quantity);
		if (quantity <= 0 || quantity > stack)
		{
			quantity = stack;
		}
		const bool sell_all = quantity >= stack;
		const std::int64_t credit = static_cast<std::int64_t>(def->sell_price) * quantity;
		const unix_time::unix_seconds now = unix_time::now_unix_seconds();
		keep_or_remove_owned_stack(session, found, sell_all ? 0 : stack - quantity, now);

		// track the sale for buy-back while the pool has room; a sale past the cap still sells, it is just
		// no longer recoverable (the client shows the pool full)
		const std::size_t pool_size =
			m_gamedata
				.select("buyback_history", {"id"},
		                {{"account_id", session.account_id}, {"character_id", session.character_id}})
				.size();
		const bool tracked = pool_size < static_cast<std::size_t>(game::shop_buyback_pool_max);
		if (tracked)
		{
			m_gamedata.insert("buyback_history", {{"account_id", session.account_id},
			                                      {"character_id", session.character_id},
			                                      {"item_id", static_cast<std::int64_t>(item_id)},
			                                      {"quantity", static_cast<std::int64_t>(quantity)},
			                                      {"sale_value", credit},
			                                      {"current_durability", static_cast<std::int64_t>(durability)},
			                                      {"sold_at", unix_time::to_db(now)}});
		}
		grant_gold(session, credit);
		send_inventory_snapshot(session);
		send_shop_state(session);
		log::info("shop audit: '{}' (character {}) SOLD {}x '{}' (guid {}) for {} gold at shop {}{}",
		          session.name, session.character_id, quantity, def->item_name, request.guid, credit, shop->id,
		          tracked ? "" : " [buy-back pool full - not tracked]");
	}

	void world_runtime::handle_shop_buyback(client_session& session,
	                                        const hb::shared::net::shop_buyback_request& request)
	{
		const shop_definition* shop = validate_shop_action(session, request.npc_guid);
		if (shop == nullptr)
		{
			return; // buy-back needs an open shop, but no specific capability (the pool is the character's)
		}
		const std::vector<hb::shared::db::row> rows = m_gamedata.select(
			"buyback_history", {"account_id", "character_id", "item_id", "quantity", "sale_value", "current_durability"},
			{{"id", static_cast<std::int64_t>(request.buyback_id)}}, 1);
		if (rows.empty())
		{
			return; // already bought back / never tracked
		}
		const hb::shared::db::row& row = rows.front();
		if (as_int64(row.at("account_id")) != session.account_id ||
		    as_int64(row.at("character_id")) != session.character_id)
		{
			log::warning("shop: '{}' requested buy-back row {} belonging to another character (ignored)",
			             session.name, request.buyback_id);
			return;
		}
		const int item_id = static_cast<int>(as_int64(row.at("item_id")));
		const int quantity = std::max(1, static_cast<int>(as_int64(row.at("quantity"))));
		const int sale_value = static_cast<int>(as_int64(row.at("sale_value")));
		const std::optional<std::int64_t> durability = as_nullable_int64(row.at("current_durability"));
		const item_definition* def = m_items.definition_of(item_id);
		if (def == nullptr)
		{
			// the definition is not loaded. Refused and left for the BOOT REFERENCE SWEEP, which deletes a
			// buy-back row whose item no longer exists in world.db (reference_sweep.cpp - the standards wave
			// reversed the old "the row stays" choice). Not deleted here: a definition item_service dropped at
			// load while its world.db row still exists is an authoring fault to fix, not a sale to destroy.
			return;
		}
		const std::int64_t price = hb::shared::game::shop_buyback_price(sale_value);
		if (player_gold(session) < price)
		{
			send_action_notice(session, hb::shared::net::notice_code::cannot_afford);
			return;
		}
		if (bag_item_load(session) + quantity > m_ground.inventory_item_max)
		{
			send_action_notice(session, hb::shared::net::notice_code::inventory_full);
			return;
		}
		const int restore_durability = durability.has_value()
		                                   ? std::clamp(static_cast<int>(*durability), 0, def->max_durability)
		                                   : def->max_durability;
		const int granted = grant_item(session, *def, quantity, restore_durability);
		if (granted <= 0)
		{
			log::warning("shop: '{}' buy-back of row {} granted nothing (db fault?)", session.name,
			             request.buyback_id);
			return;
		}
		if (granted < quantity)
		{
			// a partial grant only happens on a db fault mid-mint; the goods that landed are kept and the row
			// is consumed regardless (never resellable twice), logged loudly for the operator
			log::error("shop: buy-back row {} granted {}/{} units (db fault)", request.buyback_id, granted,
			           quantity);
		}
		spend_gold(session, price);
		m_gamedata.remove("buyback_history", {{"id", static_cast<std::int64_t>(request.buyback_id)}});
		send_inventory_snapshot(session);
		send_shop_state(session);
		log::info("shop audit: '{}' (character {}) BOUGHT BACK {}x '{}' for {} gold at shop {}", session.name,
		          session.character_id, granted, def->item_name, price, shop->id);
	}

	void world_runtime::handle_shop_repair(client_session& session,
	                                       const hb::shared::net::shop_repair_request& request)
	{
		namespace game = hb::shared::game;
		const shop_definition* shop = validate_shop_action(session, request.npc_guid);
		if (shop == nullptr || !shop->can_repair)
		{
			return; // only the blacksmith repairs (the client hides the tab elsewhere)
		}
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds

		// restore one item's durability in memory + player.db (the caller has validated + charged)
		const auto restore = [&](hb::shared::net::inventory_item& item)
		{
			item.current_durability = item.max_durability;
			m_player.update("player_items",
			                {{"current_durability", static_cast<std::int64_t>(item.max_durability)},
			                 {"last_updated", now}},
			                {{"guid", static_cast<std::int64_t>(item.guid)}});
		};
		// the shared client/server cost of repairing one owned item (0 = whole/indestructible/worthless)
		const auto cost_of = [&](const hb::shared::net::inventory_item& item) -> int
		{
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def == nullptr || item.location == static_cast<std::uint8_t>(game::item_location::storage))
			{
				return 0;
			}
			return game::shop_repair_cost(static_cast<int>(item.current_durability),
			                              static_cast<int>(item.max_durability), def->sell_price);
		};

		if (request.repair_all != 0)
		{
			// repair-all: the summed cost over every damaged equipped + carried item, all-or-nothing
			std::int64_t total = 0;
			int damaged = 0;
			for (const hb::shared::net::inventory_item& item : session.inventory)
			{
				const int cost = cost_of(item);
				if (cost > 0)
				{
					total += cost;
					++damaged;
				}
			}
			if (damaged == 0 || total <= 0)
			{
				return; // nothing to repair
			}
			if (player_gold(session) < total)
			{
				send_action_notice(session, hb::shared::net::notice_code::cannot_afford);
				return;
			}
			spend_gold(session, total);
			for (hb::shared::net::inventory_item& item : session.inventory)
			{
				if (cost_of(item) > 0)
				{
					restore(item);
				}
			}
			send_inventory_snapshot(session);
			log::info("shop audit: '{}' (character {}) REPAIRED ALL ({} item(s)) for {} gold at shop {}",
			          session.name, session.character_id, damaged, total, shop->id);
			return;
		}

		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end())
		{
			return;
		}
		const int cost = cost_of(*found);
		if (cost <= 0)
		{
			return; // whole, indestructible, or worthless: nothing to repair for nothing
		}
		if (player_gold(session) < cost)
		{
			send_action_notice(session, hb::shared::net::notice_code::cannot_afford);
			return;
		}
		spend_gold(session, cost);
		restore(*found);
		send_inventory_snapshot(session);
		log::info("shop audit: '{}' (character {}) REPAIRED item guid {} for {} gold at shop {}", session.name,
		          session.character_id, request.guid, cost, shop->id);
	}

	// --- gold + inventory mutation helpers (shared by the shop handlers) ---

	std::int64_t world_runtime::player_gold(const client_session& session) const
	{
		namespace game = hb::shared::game;
		std::int64_t total = 0;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_inventory)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def != nullptr && def->item_type == static_cast<int>(game::item_type::currency))
			{
				total += static_cast<std::int64_t>(item.quantity);
			}
		}
		return total;
	}

	bool world_runtime::spend_gold(client_session& session, std::int64_t amount)
	{
		if (amount <= 0)
		{
			return true; // nothing to charge (a free ware)
		}
		const std::optional<std::vector<gold_debit_step>> plan = plan_gold_debit(session, amount);
		if (!plan.has_value())
		{
			return false;
		}
		// NOT TRANSACTED, exactly as before the plan/write/apply split: the item shop writes every stack it can
		// and keeps the session in step with what it meant to write. A learn that must be all-or-nothing uses
		// the same three helpers inside a transaction instead (grant_spell).
		static_cast<void>(write_gold_debit(*plan, unix_time::now_unix_seconds()));
		apply_gold_debit(session, *plan);
		return true;
	}

	std::optional<std::vector<world_runtime::gold_debit_step>> world_runtime::plan_gold_debit(
		const client_session& session, std::int64_t amount) const
	{
		namespace game = hb::shared::game;
		std::vector<gold_debit_step> plan;
		if (amount <= 0)
		{
			return plan;
		}
		if (player_gold(session) < amount)
		{
			return std::nullopt;
		}
		std::int64_t remaining = amount;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (remaining <= 0)
			{
				break;
			}
			if (item.location != location_inventory)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def == nullptr || def->item_type != static_cast<int>(game::item_type::currency))
			{
				continue;
			}
			const std::int64_t take = std::min<std::int64_t>(remaining, static_cast<std::int64_t>(item.quantity));
			remaining -= take;
			plan.push_back(gold_debit_step{.guid = item.guid, .left = static_cast<std::int64_t>(item.quantity) - take});
		}
		return plan; // remaining is always 0 here, after the funds pre-check above
	}

	bool world_runtime::write_gold_debit(const std::vector<gold_debit_step>& plan, unix_time::unix_seconds now)
	{
		bool all_written = true;
		for (const gold_debit_step& step : plan)
		{
			const hb::shared::db::where by_guid{{"guid", static_cast<std::int64_t>(step.guid)}};
			const std::int64_t changed =
				step.left > 0 ? m_player.update("player_items",
				                                {{"quantity", step.left}, {"last_updated", unix_time::to_db(now)}}, by_guid)
				              : m_player.remove("player_items", by_guid);
			if (changed < 1)
			{
				// -1 is a failed statement; 0 is a stack memory holds and the database does not - either way the
				// debit did not land as planned
				log::error("gold: debit of stack guid {} (left {}) touched no player_items row", step.guid, step.left);
				all_written = false;
			}
		}
		return all_written;
	}

	void world_runtime::apply_gold_debit(client_session& session, const std::vector<gold_debit_step>& plan)
	{
		for (const gold_debit_step& step : plan)
		{
			if (step.left > 0)
			{
				const auto found =
					std::find_if(session.inventory.begin(), session.inventory.end(),
				                 [&](const hb::shared::net::inventory_item& owned) { return owned.guid == step.guid; });
				if (found != session.inventory.end())
				{
					found->quantity = static_cast<std::uint32_t>(step.left);
				}
				continue;
			}
			std::erase_if(session.inventory,
			              [&](const hb::shared::net::inventory_item& owned) { return owned.guid == step.guid; });
		}
	}

	void world_runtime::grant_gold(client_session& session, std::int64_t amount)
	{
		namespace game = hb::shared::game;
		if (amount <= 0)
		{
			return;
		}
		const item_definition* def = m_items.definition_of(game::gold_item_id);
		if (def == nullptr)
		{
			log::error("shop: gold item definition (id {}) missing - {} gold not granted", game::gold_item_id,
			           amount);
			return;
		}
		grant_item(session, *def, static_cast<int>(amount), 0); // currency never wears
	}

	int world_runtime::grant_item(client_session& session, const item_definition& def, int quantity,
	                              int durability)
	{
		namespace game = hb::shared::game;
		if (quantity <= 0)
		{
			return 0;
		}
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		// the same sane merge ceiling the pickup path uses for "unlimited" (max_stack < 0) items like gold
		constexpr int unlimited_stack_cap = 1'000'000'000;
		int remaining = quantity;

		// top up existing bag stacks first (stackable definitions only), exactly like a pickup merge
		if (def.max_stack != 1)
		{
			const int cap = def.max_stack < 0 ? unlimited_stack_cap : def.max_stack;
			for (hb::shared::net::inventory_item& owned : session.inventory)
			{
				if (remaining <= 0)
				{
					break;
				}
				if (owned.location != location_inventory || static_cast<int>(owned.item_id) != def.id)
				{
					continue;
				}
				const int room = cap - static_cast<int>(owned.quantity);
				if (room <= 0)
				{
					continue;
				}
				const int add = std::min(room, remaining);
				owned.quantity = static_cast<std::uint32_t>(static_cast<int>(owned.quantity) + add);
				m_player.update("player_items",
				                {{"quantity", static_cast<std::int64_t>(owned.quantity)}, {"last_updated", now}},
				                {{"guid", static_cast<std::int64_t>(owned.guid)}});
				remaining -= add;
			}
		}

		// mint what did not merge: one row for a stackable leftover, one row PER UNIT for non-stackables
		// (each dagger is its own instance), fanned around the bag centre like a pickup
		while (remaining > 0)
		{
			const int mint_quantity = def.max_stack != 1 ? remaining : 1;
			// re-asked EVERY iteration, not hoisted: a non-stackable grant mints one row per unit and each push
			// below advances bag_item_count, so hoisting would stack a whole batch of daggers on one pixel.
			const bag_slot slot = next_bag_slot(session);
			const std::int64_t new_guid = m_player.insert(
				"player_items",
				{{"account_id", session.account_id},
				 {"character_id", session.character_id},
				 {"item_id", static_cast<std::int64_t>(def.id)},
				 {"quantity", static_cast<std::int64_t>(mint_quantity)},
				 {"location", static_cast<std::int64_t>(game::item_location::inventory)},
				 {"pos_x", static_cast<std::int64_t>(slot.x)},
				 {"pos_y", static_cast<std::int64_t>(slot.y)},
				 {"pos_z", static_cast<std::int64_t>(slot.z)},
				 {"current_durability", static_cast<std::int64_t>(std::clamp(durability, 0, def.max_durability))},
				 {"obtained_when", now},
				 {"last_updated", now}});
			if (new_guid < 0)
			{
				log::warning("shop: could not mint a player_items row for '{}' (insert failed)", def.item_name);
				break; // grant what landed so far
			}
			hb::shared::net::inventory_item bag_item;
			bag_item.guid = static_cast<std::uint64_t>(new_guid);
			bag_item.item_id = static_cast<std::uint32_t>(def.id);
			bag_item.quantity = static_cast<std::uint32_t>(mint_quantity);
			bag_item.location = location_inventory;
			bag_item.pos_x = static_cast<std::int16_t>(slot.x);
			bag_item.pos_y = static_cast<std::int16_t>(slot.y);
			bag_item.pos_z = static_cast<std::uint8_t>(slot.z);
			bag_item.current_durability =
				static_cast<std::uint16_t>(std::clamp(durability, 0, def.max_durability));
			bag_item.max_durability = static_cast<std::uint16_t>(def.max_durability);
			session.inventory.push_back(bag_item);
			remaining -= mint_quantity;
		}
		return quantity - remaining;
	}

	// --- durability wear (.claude/design/plans/completed/shop-dialog.md, phase 2a) ---

	void world_runtime::apply_weapon_wear(client_session& session)
	{
		namespace game = hb::shared::game;
		for (hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_equipped)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def != nullptr && def->item_type == static_cast<int>(game::item_type::weapon))
			{
				wear_item(session, item, weapon_wear_per_hit);
				return; // one equipped weapon at most
			}
		}
	}

	void world_runtime::apply_armor_wear(client_session& session)
	{
		namespace game = hb::shared::game;
		// collect the worn DESTRUCTIBLE defensive pieces (armor/clothing) and wear one at random, so a full
		// set spreads its damage instead of grinding one boot to dust
		std::vector<hb::shared::net::inventory_item*> candidates;
		for (hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_equipped || item.max_durability == 0 || item.current_durability == 0)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def != nullptr && (def->item_type == static_cast<int>(game::item_type::armor) ||
			                       def->item_type == static_cast<int>(game::item_type::clothing)))
			{
				candidates.push_back(&item);
			}
		}
		if (candidates.empty())
		{
			return;
		}
		const std::size_t pick =
			static_cast<std::size_t>(m_roll.range(0, static_cast<int>(candidates.size()) - 1));
		wear_item(session, *candidates[pick], armor_wear_per_hit);
	}

	void world_runtime::wear_item(client_session& session, hb::shared::net::inventory_item& item, int amount)
	{
		if (item.max_durability == 0 || item.current_durability == 0 || amount <= 0)
		{
			return; // indestructible, or already broken (a broken item is never worn, but stay safe)
		}
		const int worn_to = std::max(0, static_cast<int>(item.current_durability) - amount);
		item.current_durability = static_cast<std::uint16_t>(worn_to);
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		m_player.update("player_items",
		                {{"current_durability", static_cast<std::int64_t>(worn_to)}, {"last_updated", now}},
		                {{"guid", static_cast<std::int64_t>(item.guid)}});
		if (worn_to > 0)
		{
			// stream the new durability so the client's tooltip / repair displays stay live
			send_inventory_snapshot(session);
			return;
		}
		// BROKEN: the item unequips itself the moment it breaks and stays unusable until repaired (the
		// equip/use gates refuse a 0-durability item). Location flips only - the bag spot is preserved.
		item.location = location_inventory;
		m_player.update("player_items",
		                {{"location", static_cast<std::int64_t>(location_inventory)}, {"last_updated", now}},
		                {{"guid", static_cast<std::int64_t>(item.guid)}});
		send_action_notice(session, hb::shared::net::notice_code::item_broken);
		send_inventory_snapshot(session);
		broadcast_equipment_change(session); // observers drop the broken piece from the player's overlay
		log::info("durability: character {} item guid {} BROKE (auto-unequipped)", session.character_id,
		          item.guid);
	}

	// --- chat (.claude/design/plans/completed/chat_system.md) ---

	void world_runtime::handle_chat(client_session& session, const hb::shared::net::chat_send_request& request,
	                                double now)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		// EVERY rejection below drops the line, logs at debug, records it in the moderation log AND sends the
		// speaker a chat_rejected naming the rule that refused it. The client mirrors most of these rules
		// locally - it caps its input at chat_text_size, consumes the channel prefix itself, refuses a
		// traveler's faction line and holds a 2 s send cooldown - so a legitimate player should trip none of
		// them. The notice goes out anyway, for exactly that reason: one that ARRIVES is proof the client's
		// own gate is missing, and that proof is the whole point. A rule enforced on one side only fails
		// invisibly, and the player watches their words vanish with nothing said. The checks here are the
		// authority either way.
		//
		// The moderation log takes every path too, rejections included - a spam or abuse investigation wants
		// to see what was throttled, and it is the cheapest signal there is. The text recorded is RAW (never
		// the trimmed copy), because a rejection is only interesting for what was actually sent. The notice
		// and the log are different jobs: the log is read by a human months later, the notice by the speaker
		// now, and they keep separate reason vocabularies.
		const auto channel_byte = static_cast<std::uint8_t>(request.channel);
		if (request.channel != net::chat_channel::say && request.channel != net::chat_channel::faction)
		{
			// the channel rides the wire as a raw byte, so an unknown value is reachable and must never
			// fall through into the routing below
			log::debug("chat dropped from '{}': unknown channel {}", session.name,
			           static_cast<std::uint8_t>(request.channel));
			reject_chat(session, channel_byte, request.text, chat_reject_reason::bad_channel);
			return;
		}
		if (request.text.size() > net::chat_text_size)
		{
			log::debug("chat dropped from '{}': {} bytes over the {}-byte cap", session.name,
			           request.text.size(), net::chat_text_size);
			reject_chat(session, channel_byte, request.text, chat_reject_reason::too_long);
			return;
		}
		const std::string_view trimmed = trim_chat_text(request.text);
		if (trimmed.empty())
		{
			log::debug("chat dropped from '{}': nothing left after trimming", session.name);
			reject_chat(session, channel_byte, request.text, chat_reject_reason::empty);
			return;
		}
		for (const char raw : trimmed)
		{
			const auto byte = static_cast<std::uint8_t>(raw);
			if (byte < chat_printable_min || byte > chat_printable_max)
			{
				log::debug("chat dropped from '{}': byte 0x{:02x} is outside printable ASCII", session.name,
				           static_cast<std::uint8_t>(byte));
				reject_chat(session, channel_byte, request.text, chat_reject_reason::not_printable);
				return;
			}
		}
		// --- who may speak (strongest gate first) ---
		if (session.dead)
		{
			// A dead player says NOTHING - both channels, no exception (the user's call, 2026-09-04, over a
			// proposal to allow faction so a corpse could call for a rez). Every other in-world handler already
			// refuses a corpse; chat was the last one that did not. The client now mirrors this rule as well -
			// the chat overlay refuses Enter while dead and shows a muted DEAD chip - so like every other gate
			// here the notice is unreachable in normal play, and only a modified client can provoke one.
			log::debug("chat dropped from '{}': a dead player may not speak on any channel", session.name);
			reject_chat(session, channel_byte, request.text, chat_reject_reason::dead);
			return;
		}
		const game::faction side = session.entity.get_faction();
		if (request.channel == net::chat_channel::faction && side == game::faction::traveler)
		{
			// a traveler READS both faction channels and speaks on neither; the input line already says so,
			// so reaching here means the client ignored it
			log::debug("chat dropped from '{}': a traveler may not speak on the faction channel", session.name);
			reject_chat(session, channel_byte, request.text, chat_reject_reason::traveler_faction);
			return;
		}
		if (!take_chat_token(session, now))
		{
			log::debug("chat dropped from '{}': rate limited (1 line per {}s, burst {})", session.name,
			           chat_rate_period_seconds, chat_rate_burst);
			reject_chat(session, channel_byte, request.text, chat_reject_reason::rate_limited);
			return;
		}
		net::chat_message line;
		line.speaker_id = session.entity.id(); // always the real entity id - a receiver that does not know
		                                       // it simply draws no bubble
		line.speaker_name = session.name;      // RAW: server-authored content is never localized on the wire
		line.channel = request.channel;
		line.speaker_side = static_cast<std::uint8_t>(side);
		line.text = std::string(trimmed); // shortcodes stay unresolved - substitution is a client render step
		const int recipients = broadcast_chat(session, line);
		// logged AFTER the broadcast so the record carries the real reach; the accepted text is the TRIMMED
		// line, which is what actually crossed the wire to the recipients
		log_chat_line(session, channel_byte, line.text, chat_reject_reason::accepted, recipients);
	}

	void world_runtime::reject_chat(client_session& session, std::uint8_t channel, std::string_view raw_text,
	                                chat_reject_reason reason)
	{
		namespace net = hb::shared::net;
		if (reason == chat_reject_reason::accepted)
		{
			return; // not a refusal - an accepted line is logged by handle_chat with its real reach
		}
		log_chat_line(session, channel, raw_text, reason, 0);
		// The moderation log's vocabulary and the wire's are deliberately separate: the log's names are read
		// by a human months later and are a contract with whatever parses those files, the wire's are read by
		// the client now. This switch is the only bridge between them, and it is written out in full rather
		// than defaulted so a reason added on either side shows up here as a missing case in review.
		net::chat_rejected notice;
		switch (reason)
		{
		case chat_reject_reason::rate_limited:
			notice.reason = net::chat_reject::rate_limited;
			break;
		case chat_reject_reason::too_long:
			notice.reason = net::chat_reject::too_long;
			break;
		case chat_reject_reason::not_printable:
			notice.reason = net::chat_reject::not_printable;
			break;
		case chat_reject_reason::empty:
			notice.reason = net::chat_reject::empty;
			break;
		case chat_reject_reason::traveler_faction:
			// the log names the RULE that fired, the wire names what the speaker lacks: one refusal, two
			// audiences, which is why neither vocabulary is derived from the other
			notice.reason = net::chat_reject::no_faction;
			break;
		case chat_reject_reason::bad_channel:
			notice.reason = net::chat_reject::bad_channel;
			break;
		case chat_reject_reason::dead:
			notice.reason = net::chat_reject::dead;
			break;
		case chat_reject_reason::accepted:
		default:
			return; // unreachable (guarded above), and an unmapped reason tells the speaker nothing false
		}
		// THE SPEAKER ONLY. A refusal is not content: nobody else needs to know, and broadcasting one would
		// hand a spammer an amplifier. It carries the reason and no text - the client still has what it typed.
		session.conn.queue_message(notice.serialize());
	}

	std::string world_runtime::jumble_chat_text(std::string_view text, std::uint32_t seed)
	{
		// THE ALPHABET IS NOT A TUNABLE. Hard rule 10 puts balance numbers in data, and this is neither a
		// number nor balance: the duration of the confusion and whether a status jumbles at all are both
		// columns (spell_outcomes.duration_ms, status_effects.jumbles_chat), and those are the two things a
		// designer would ever move. Which 26 letters the gibberish is drawn from is the ASCII alphabet.
		constexpr std::string_view alphabet = "abcdefghijklmnopqrstuvwxyz";
		// A tiny LCG rather than the server's roller: this function is PURE so a self-test can pin its output,
		// and taking m_roll would make the result depend on every other roll the frame happened to make. The
		// constants are Numerical Recipes' 32-bit LCG - it is scrambling chat, not generating keys.
		constexpr std::uint32_t lcg_multiplier = 1664525U;
		constexpr std::uint32_t lcg_increment = 1013904223U;
		std::string out;
		out.reserve(text.size());
		std::uint32_t state = seed;
		for (const char c : text)
		{
			if (c == ' ')
			{
				out.push_back(c); // word boundaries survive - see the header note on why
				continue;
			}
			state = state * lcg_multiplier + lcg_increment;
			// the high bits of an LCG are the good ones; the low bit alternates on every step and would make
			// every other letter of the output come from half the alphabet
			out.push_back(alphabet[(state >> 16) % alphabet.size()]);
		}
		return out;
	}

	int world_runtime::broadcast_chat(const client_session& speaker, const hb::shared::net::chat_message& line)
	{
		const hb::shared::net::message serialized = line.serialize();
		const std::uint32_t speaker_id = speaker.entity.id();
		const hb::shared::game::faction speaker_side = speaker.entity.get_faction();
		// --- CONFUSE LANGUAGE (#42), AND WHY IT LIVES HERE (spells.md 4.50 item 22; world.db 0101) ---
		//
		// THE JUMBLE IS APPLIED PER RECIPIENT AT DELIVERY, which is the one placement that can express the
		// user's spec: "jumbles the players incoming and outgoing chat messages". Two directions, two ends,
		// and only the delivery loop can see both at once -
		//
		//   OUTGOING - the SPEAKER carries it, so every listener gets the scrambled line;
		//   INCOMING - the LISTENER carries it, so every line they receive is scrambled, whoever spoke.
		//
		// 1999 DID IT AT THE SENDER (HGServer/Game.cpp:9730 rewrites the packet buffer in place before
		// routing), which can only ever implement the outgoing half - and does it by corrupting the one copy
		// everybody shares. Ours leaves `serialized` untouched and builds a second message for the listeners
		// that need one, so an unafflicted pair of players is byte-for-byte unaffected by somebody else's
		// confusion.
		//
		// THE SPEAKER'S OWN ECHO IS SCRAMBLED TOO, because a confused speaker satisfies both tests and the
		// client never echoes its own line locally - it draws what comes back. That matches 1999 (whose
		// sender-side corruption also reached the speaker) and it is the honest read of "impossible to see
		// what other players are saying anywhere".
		//
		// ONE SCRAMBLE PER LINE, NOT PER LISTENER. Two confused listeners see the same gibberish, which costs
		// one serialize instead of N and is indistinguishable from the alternative to anyone who is not
		// comparing screenshots. It is built LAZILY - the overwhelming majority of lines are spoken and heard
		// by nobody confused, and those pay nothing at all.
		const bool speaker_jumbles = status_jumbles_chat(speaker.statuses);
		std::optional<hb::shared::net::message> scrambled;
		const auto scrambled_message = [&]() -> const hb::shared::net::message&
		{
			if (!scrambled.has_value())
			{
				hb::shared::net::chat_message copy = line;
				// SEEDED FROM THE ROLLER ONCE PER LINE, so the same sentence said twice does not produce the
				// same gibberish twice - which it would if the seed came from the text.
				copy.text = jumble_chat_text(line.text, static_cast<std::uint32_t>(
				                                            m_roll.range(0, chat_jumble_seed_max)));
				scrambled = copy.serialize();
			}
			return *scrambled;
		};
		int recipients = 0;
		for (client_session& observer : m_clients)
		{
			if (!observer.entered)
			{
				continue;
			}
			bool hears = false;
			if (line.channel == hb::shared::net::chat_channel::say)
			{
				// A say bubble is an on-character overlay, so a recipient can only render it if it already
				// KNOWS the speaker's entity - the same gate broadcast_equipment_change uses for the other
				// on-character visual. That known set is the interest radius itself, reconciled by stream_to
				// on every step, so this reuses the existing notion of visibility rather than inventing a
				// second one. Faction is irrelevant here: say is the one channel both sides share.
				hears = &observer == &speaker || known_contains(observer.known_ids, speaker_id);
			}
			else
			{
				// faction: server-wide, never limited by map or sight. The speaker's own side hears it (which
				// covers the speaker), and a traveler reads BOTH sides' channels.
				const hb::shared::game::faction side = observer.entity.get_faction();
				hears = side == speaker_side || side == hb::shared::game::faction::traveler;
			}
			if (hears)
			{
				// EITHER END, and the OR is the whole rule: outgoing when the speaker carries it, incoming
				// when this listener does. Evaluated per listener because only the second half varies.
				const bool jumbled = speaker_jumbles || status_jumbles_chat(observer.statuses);
				observer.conn.queue_message(jumbled ? scrambled_message() : serialized);
				++recipients;
			}
		}
		log::debug("chat from '{}' on channel {}: {} recipient(s){}", speaker.name,
		           static_cast<std::uint8_t>(line.channel), recipients,
		           speaker_jumbles ? " (speaker is confused - every line jumbled)" : "");
		return recipients;
	}

	void world_runtime::log_chat_line(const client_session& session, std::uint8_t channel,
	                                  std::string_view text, chat_reject_reason reason, int recipients)
	{
		chat_log_entry entry;
		// The ACCOUNT id is the field that matters: bans are per account, and a character name is the
		// first thing a bad actor changes.
		entry.account_id = session.account_id;
		entry.character_id = session.character_id;
		entry.character = session.name;
		entry.side = session.entity.get_faction();
		entry.channel = channel;
		entry.map = session.map_name;
		entry.x = session.entity.tile_x();
		entry.y = session.entity.tile_y();
		entry.text = std::string(text);
		entry.reason = reason;
		entry.recipients = recipients;
		m_chat_log.write(entry);
	}

	bool world_runtime::take_chat_token(client_session& session, double now)
	{
		if (session.chat_tokens_seconds <= 0.0)
		{
			session.chat_tokens_seconds = now; // first line of the session: the bucket is already full
		}
		const double elapsed = std::max(0.0, now - session.chat_tokens_seconds);
		session.chat_tokens_seconds = now;
		session.chat_tokens = std::min(static_cast<double>(chat_rate_burst),
		                               session.chat_tokens + elapsed / chat_rate_period_seconds);
		if (session.chat_tokens < 1.0)
		{
			return false;
		}
		session.chat_tokens -= 1.0;
		return true;
	}

	world_runtime::client_session* world_runtime::nearest_player(const npc& subject, int radius)
	{
		client_session* best = nullptr;
		int best_distance = radius + 1;
		for (client_session& client : m_clients)
		{
			if (!client.entered || client.dead || client.map_name != subject.map_name)
			{
				continue; // a dead player is a corpse, never a valid target
			}
			const int distance = hb::shared::game::chebyshev_distance(
				client.entity.tile_x(), client.entity.tile_y(), subject.entity.tile_x(), subject.entity.tile_y());
			if (distance <= radius && distance < best_distance)
			{
				best_distance = distance;
				best = &client;
			}
		}
		return best;
	}

	npc* world_runtime::nearest_hostile_npc(const npc& subject, int radius)
	{
		namespace game = hb::shared::game;
		const game::combatant_identity self = game::identity_of_creature(subject.entity);
		npc* best = nullptr;
		int best_distance = radius + 1;
		for (npc& other : m_npcs)
		{
			if (&other == &subject || other.dead || other.map_name != subject.map_name)
			{
				continue;
			}
			if (game::compute_relationship(self, game::identity_of_creature(other.entity)) !=
			    game::relationship::enemy)
			{
				continue; // only creatures this one is hostile to (e.g. a guard -> an enemy monster)
			}
			const int distance = game::chebyshev_distance(other.entity.tile_x(), other.entity.tile_y(),
			                                              subject.entity.tile_x(), subject.entity.tile_y());
			if (distance <= radius && distance < best_distance)
			{
				best_distance = distance;
				best = &other;
			}
		}
		return best;
	}

	void world_runtime::spawn_npcs()
	{
		namespace game = hb::shared::game;

		// index the active spawn definitions by id: resume needs each instance's home anchor + behaviour
		// ranges (the persisted row stores only position + rolled stats), and the top-up walks them.
		std::unordered_map<int, const creature_spawn_def*> spawn_by_id;
		for (const creature_spawn_def& spawn : m_creatures.spawns())
		{
			spawn_by_id.emplace(spawn.id, &spawn);
		}

		// --- resume the persisted population (gamedata.spawned_creatures) ---
		// Unlike the original, the world's creatures persist across reboots: a live instance is restored at
		// its exact position with its rolled-once stats. Dead instances do not occupy a live slot (they
		// respawn on their timer, a later slice). The guid allocator is bumped past every persisted id.
		std::unordered_map<int, int> alive_per_spawn; // spawn_id -> count currently alive
		std::size_t resumed = 0;
		for (const hb::shared::db::row& row : m_gamedata.select("spawned_creatures", {}, {}))
		{
			const auto guid = static_cast<std::uint32_t>(as_int64(row.at("guid")));
			if (guid >= m_next_creature_guid)
			{
				m_next_creature_guid = guid + 1;
			}
			if (as_int64(row.at("dead")) != 0)
			{
				continue;
			}
			const int spawn_id = static_cast<int>(as_int64(row.at("spawn_id")));
			const int creature_id = static_cast<int>(as_int64(row.at("creature_id")));
			const creature_template* tmpl = m_creatures.template_of(creature_id);
			const auto spawn_found = spawn_by_id.find(spawn_id);
			if (tmpl == nullptr || spawn_found == spawn_by_id.end())
			{
				// a DEACTIVATED spawn (or a template creature_service refused): drop it from the live set but keep
				// the row, so reactivating the spawn resumes it. A spawn or template REMOVED from world.db never
				// reaches here - the boot reference sweep has already deleted that row (reference_sweep.cpp).
				continue;
			}

			npc instance;
			instance.map_name = std::get<std::string>(row.at("map"));
			init_npc_from_template(instance, *tmpl, *spawn_found->second);
			// the PERSISTED instance state (vs roll_creature's fresh roll): the rolled-once stats and the home on
			// the persisted position (its own patch), restored from gamedata.
			instance.max_hp = static_cast<int>(as_int64(row.at("max_hp")));
			instance.current_hp = static_cast<int>(as_int64(row.at("current_hp")));
			instance.max_mp = static_cast<int>(as_int64(row.at("max_mp")));
			instance.current_mp = static_cast<int>(as_int64(row.at("current_mp")));
			instance.defense = static_cast<int>(as_int64(row.at("defense")));
			instance.spawn_x = static_cast<int>(as_int64(row.at("x")));
			instance.spawn_y = static_cast<int>(as_int64(row.at("y")));
			instance.entity.set_id(guid);
			instance.entity.set_tile(static_cast<std::int16_t>(as_int64(row.at("x"))),
			                         static_cast<std::int16_t>(as_int64(row.at("y"))));
			instance.entity.set_direction(static_cast<std::uint8_t>(as_int64(row.at("direction"))));
			instance.entity.start_action(game::creature_action::stand);
			m_npcs.push_back(std::move(instance));
			++alive_per_spawn[spawn_id];
			++resumed;
		}

		// --- top each active spawn up to its limit with fresh, persisted rolls ---
		std::size_t fresh = 0;
		for (const creature_spawn_def& spawn : m_creatures.spawns())
		{
			const game::map_data* map = m_maps.map_of(spawn.map_name);
			if (map == nullptr)
			{
				continue;
			}
			int alive = alive_per_spawn[spawn.id];
			while (alive < spawn.spawn_limit)
			{
				// the creature is chosen per instance: a multi spawner weight-rolls a fresh pick each time
				const creature_template* tmpl = m_creatures.template_of(pick_spawn_creature(spawn));
				if (tmpl == nullptr)
				{
					break; // no usable creature (load validates ids, so this is a safety net)
				}
				const auto tile = pick_spawn_tile(spawn, *map);
				if (!tile)
				{
					break; // nowhere usable in this spawn's rectangle
				}
				npc instance = roll_creature(spawn, *tmpl, tile->x, tile->y);
				persist_new_creature(instance);
				m_npcs.push_back(std::move(instance));
				++alive;
				++fresh;
			}
		}

		log::info("world: creature population = {} ({} resumed, {} freshly spawned)", m_npcs.size(), resumed,
		          fresh);
	}

	int world_runtime::pick_spawn_creature(const creature_spawn_def& spawn)
	{
		if (!spawn.multi_creature)
		{
			return spawn.creature_id;
		}
		const std::vector<spawn_member>& members = m_creatures.members(spawn.id);
		if (members.empty())
		{
			return spawn.creature_id; // a multi spawner with no usable members falls back to its creature_id
		}
		int total = 0;
		for (const spawn_member& member : members)
		{
			total += member.weight;
		}
		int roll = m_roll.range(1, total);
		for (const spawn_member& member : members)
		{
			roll -= member.weight;
			if (roll <= 0)
			{
				return member.creature_id;
			}
		}
		return members.back().creature_id;
	}

	void world_runtime::init_npc_from_template(npc& instance, const creature_template& tmpl,
	                                           const creature_spawn_def& spawn)
	{
		namespace game = hb::shared::game;
		instance.internal_name = tmpl.internal_name;
		instance.creature_id = tmpl.id;
		instance.spawn_id = spawn.id;
		instance.wander_radius = tmpl.wander_distance;
		instance.aggro_radius = tmpl.sight_range;
		instance.attack_radius = tmpl.attack_range;
		instance.leash_radius = tmpl.chase_distance;
		instance.is_aggressive = tmpl.is_aggressive;
		instance.damage_min = tmpl.damage_min;
		instance.damage_max = tmpl.damage_max;
		instance.attack_delay_ms = tmpl.attack_delay_ms;
		// the team + keeper flag live ONLY on the shared entity (relationship() reads them on both sides).
		// Mirroring them HERE, in the one path both spawn + resume share, is what stops the resume path from
		// drifting from the fresh-spawn path - a missed mirror in resume streamed every creature as a traveler.
		instance.entity.set_display_id(tmpl.display_id);
		instance.entity.set_faction(static_cast<game::faction>(tmpl.faction));
		instance.entity.set_invulnerable(tmpl.invulnerable);
		// per-tile cadence is the original's ATime (world.db move_delay_ms): the creature slides for the short
		// walk animation (step_interval), then rests the REMAINDER of the cadence, so total time per tile ==
		// ATime. A fast creature whose cadence is shorter than the slide just rests the floor.
		instance.step_interval =
			instance.entity.action_duration(static_cast<std::uint8_t>(game::creature_action::walk));
		instance.step_pause = std::max(
			min_step_pause_seconds,
			static_cast<double>(tmpl.move_delay_ms) / milliseconds_per_second - instance.step_interval);
	}

	npc world_runtime::roll_creature(const creature_spawn_def& spawn, const creature_template& tmpl, int x,
	                                 int y)
	{
		namespace game = hb::shared::game;

		npc instance;
		instance.map_name = spawn.map_name;
		init_npc_from_template(instance, tmpl, spawn);

		// rolled-once instance stats (the shared strong rng, replacing the original's iDice)
		instance.max_hp = m_roll.range(tmpl.hp_min, tmpl.hp_max);
		instance.current_hp = instance.max_hp;
		instance.max_mp = m_roll.range(tmpl.mp_min, tmpl.mp_max);
		instance.current_mp = instance.max_mp;
		instance.defense = m_roll.range(tmpl.defense_min, tmpl.defense_max);

		// HOME on this creature's OWN spawn tile, not the spawn's shared anchor. Anchoring every creature of
		// a spawn to one point made them all wander around + return to that single tile, so a populous spawn
		// collapsed into a cluster that then jammed on each other. Homing on the individual tile keeps the
		// population spread across the spawn rectangle, each creature roaming its own patch.
		instance.spawn_x = x;
		instance.spawn_y = y;
		instance.entity.set_id(m_next_creature_guid++);
		instance.entity.set_tile(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
		// a fixed spawn facing pins the look (a named NPC faces its post); otherwise face a random direction
		// so a fresh monster group does not all stare the same way
		if (spawn.facing >= 0)
		{
			instance.entity.set_direction(static_cast<std::uint8_t>(spawn.facing));
		}
		else
		{
			instance.entity.set_direction(
				static_cast<std::uint8_t>(m_roll.range(0, static_cast<int>(game::direction_count) - 1)));
		}
		instance.entity.start_action(game::creature_action::stand);
		return instance;
	}

	npc* world_runtime::spawn_one(const creature_spawn_def& spawn, const hb::shared::game::map_data& map)
	{
		const creature_template* tmpl = m_creatures.template_of(pick_spawn_creature(spawn));
		if (tmpl == nullptr)
		{
			return nullptr;
		}
		const auto tile = pick_spawn_tile(spawn, map);
		if (!tile)
		{
			return nullptr; // nowhere passable in the spawn's rectangle/ring
		}
		npc instance = roll_creature(spawn, *tmpl, tile->x, tile->y);
		persist_new_creature(instance);
		m_npcs.push_back(std::move(instance));
		return &m_npcs.back();
	}

	void world_runtime::respawn_creatures(double now)
	{
		// living instances per spawn (a dead corpse awaiting reap does not count toward its cap)
		std::unordered_map<int, int> alive;
		for (const npc& subject : m_npcs)
		{
			if (!subject.dead)
			{
				++alive[subject.spawn_id];
			}
		}

		for (const creature_spawn_def& spawn : m_creatures.spawns())
		{
			const auto found = alive.find(spawn.id);
			const int count = found != alive.end() ? found->second : 0;
			if (count >= spawn.spawn_limit)
			{
				m_spawn_respawn_time.erase(spawn.id); // at cap: no countdown
				continue;
			}
			const auto timer = m_spawn_respawn_time.find(spawn.id);
			if (timer == m_spawn_respawn_time.end())
			{
				// just noticed it is under its cap: start the (jittered) respawn countdown
				const double delay =
					static_cast<double>(m_roll.range(spawn.respawn_delay_ms,
					                                 spawn.respawn_delay_ms + respawn_jitter_ms)) /
					milliseconds_per_second;
				m_spawn_respawn_time[spawn.id] = now + delay;
				continue;
			}
			if (now < timer->second)
			{
				continue; // still counting down
			}
			// the countdown elapsed: roll one fresh instance and stream it to nearby observers so it appears
			const hb::shared::game::map_data* map = m_maps.map_of(spawn.map_name);
			if (map != nullptr)
			{
				if (npc* fresh = spawn_one(spawn, *map))
				{
					for (client_session& observer : m_clients)
					{
						if (observer.entered)
						{
							stream_to(observer, fresh->entity.id(), fresh->map_name, fresh->entity,
							          fresh->internal_name, hb::shared::net::entity_kind::creature,
							          fresh->attack_delay_ms);
						}
					}
				}
			}
			// clear the timer; if still under cap, the next pass starts a fresh countdown (staggered respawns)
			m_spawn_respawn_time.erase(spawn.id);
		}
	}

	std::optional<hb::shared::game::tile_coord> world_runtime::pick_spawn_tile(
		const creature_spawn_def& spawn, const hb::shared::game::map_data& map)
	{
		// the spawn rectangle: (range_x, range_y) top-left, (range_width, range_height) extent. An empty
		// rectangle collapses to the single anchor tile.
		const int origin_x = spawn.range_width > 0 ? spawn.range_x : spawn.point_x;
		const int origin_y = spawn.range_height > 0 ? spawn.range_y : spawn.point_y;
		const int width = spawn.range_width > 0 ? spawn.range_width : 1;
		const int height = spawn.range_height > 0 ? spawn.range_height : 1;

		for (int attempt = 0; attempt < creature_spawn_tile_attempts; ++attempt)
		{
			const int x = origin_x + m_roll.range(0, width - 1);
			const int y = origin_y + m_roll.range(0, height - 1);
			if (map.is_passable(x, y) && !tile_occupied(spawn.map_name, x, y, 0))
			{
				return hb::shared::game::tile_coord{x, y};
			}
		}
		// fall back to the anchor tile if it is usable
		if (map.is_passable(spawn.point_x, spawn.point_y) &&
		    !tile_occupied(spawn.map_name, spawn.point_x, spawn.point_y, 0))
		{
			return hb::shared::game::tile_coord{spawn.point_x, spawn.point_y};
		}
		// the rectangle AND the anchor are blocked: search outward (nearest ring first) for an open tile. A
		// fixed-post NPC whose exact waypoint is an object - e.g. the wizard pinned to his desk - then stands
		// on the open tile in front of the post instead of failing to spawn at all.
		for (int radius = 1; radius <= npc_spawn_search_radius; ++radius)
		{
			for (int dy = -radius; dy <= radius; ++dy)
			{
				for (int dx = -radius; dx <= radius; ++dx)
				{
					const int ring = std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy);
					if (ring != radius)
					{
						continue; // only the outer ring at this radius (inner tiles were tried already)
					}
					const int x = spawn.point_x + dx;
					const int y = spawn.point_y + dy;
					if (map.is_passable(x, y) && !tile_occupied(spawn.map_name, x, y, 0))
					{
						return hb::shared::game::tile_coord{x, y};
					}
				}
			}
		}
		return std::nullopt;
	}

	void world_runtime::persist_new_creature(const npc& instance)
	{
		m_gamedata.insert("spawned_creatures",
		                  {{"guid", static_cast<std::int64_t>(instance.entity.id())},
		                   {"spawn_id", static_cast<std::int64_t>(instance.spawn_id)},
		                   {"creature_id", static_cast<std::int64_t>(instance.creature_id)},
		                   {"map", instance.map_name},
		                   {"x", static_cast<std::int64_t>(instance.entity.tile_x())},
		                   {"y", static_cast<std::int64_t>(instance.entity.tile_y())},
		                   {"direction", static_cast<std::int64_t>(instance.entity.facing())},
		                   {"max_hp", static_cast<std::int64_t>(instance.max_hp)},
		                   {"current_hp", static_cast<std::int64_t>(instance.current_hp)},
		                   {"max_mp", static_cast<std::int64_t>(instance.max_mp)},
		                   {"current_mp", static_cast<std::int64_t>(instance.current_mp)},
		                   {"defense", static_cast<std::int64_t>(instance.defense)}});
	}

	void world_runtime::save_all_creatures()
	{
		// flush each live instance's mutable state (position, facing, current hp/mp); the rolled-once maxes
		// and identity never change. Cheap for the current populations; a dirty flag is the future tuning.
		for (const npc& instance : m_npcs)
		{
			if (instance.dead)
			{
				continue; // a corpse is about to be reaped (its row removed) - never persist hp 0
			}
			m_gamedata.update("spawned_creatures",
			                  {{"x", static_cast<std::int64_t>(instance.entity.tile_x())},
			                   {"y", static_cast<std::int64_t>(instance.entity.tile_y())},
			                   {"direction", static_cast<std::int64_t>(instance.entity.facing())},
			                   {"current_hp", static_cast<std::int64_t>(instance.current_hp)},
			                   {"current_mp", static_cast<std::int64_t>(instance.current_mp)}},
			                  {{"guid", static_cast<std::int64_t>(instance.entity.id())}});
		}
	}

	void world_runtime::decide_npc(npc& subject, const hb::shared::game::map_data& map, double now)
	{
		namespace game = hb::shared::game;
		static_cast<void>(now);

		const map_passability passable(map);
		const game::tile_coord here{subject.entity.tile_x(), subject.entity.tile_y()};
		const game::tile_coord spawn{subject.spawn_x, subject.spawn_y};

		// --- WHO OWNS THIS CREATURE, RE-RESOLVED EVERY DECISION TICK (user, 2026-09-08) ---
		//
		// Re-resolved rather than cached, because all three of the things that break a pet's link are
		// invisible from the creature's side: the owner logs out, the owner relogs (a NEW object id - which is
		// exactly why the link is a character id and this lookup can still find them), and the owner warps to
		// another map. A summon cannot follow across a map boundary - there is no cross-map pathing and
		// teleporting a creature after its owner would be a whole mechanism - so an owner on another map
		// counts as ABSENT here, the same as one who logged out.
		//
		// It costs one walk of m_clients per SUMMON per half second, and nothing at all for every ordinary
		// creature in the world (is_summon() is a comparison against 0).
		client_session* owner = subject.is_summon() ? find_session_by_character(subject.summoner_character_id)
		                                            : nullptr;
		if (owner != nullptr && owner->map_name != subject.map_name)
		{
			owner = nullptr;
		}
		const bool owner_present = owner != nullptr;
		const int gap_to_owner =
			owner_present ? game::chebyshev_distance(here.x, here.y, owner->entity.tile_x(),
			                                         owner->entity.tile_y())
			              : 0;
		if (subject.is_summon() && !owner_present)
		{
			// --- ORPHANED: WHAT IS LEFT OF A PET WHOSE OWNER IS GONE ---
			//
			// It becomes an ORDINARY CREATURE of the caster's faction, anchored where it now stands, and lives
			// out whatever remains of its own expires_at_seconds. That is 1999's answer too - ReleaseFollowMode
			// puts a follower back to DEF_MOVETYPE_RANDOMWAYPOINT (Game.cpp:21112) rather than deleting it.
			//
			// THE ANCHOR IS RE-SEATED HERE, on the tile it is standing on, and that is the whole of the change.
			// Leaving spawn_x/spawn_y on the tile it was conjured on would send it walking back across the map
			// to a spot that means nothing to anybody; re-seating it makes the leash and the wander radius
			// describe where it actually is.
			//
			// IT DOES NOT TURN ON ANYONE. The faction is untouched, so it stays friendly to its owner's side -
			// an orphaned summon is a stray, never a monster. And it is REVERSIBLE: the link is a character id,
			// so a summoner who logs back in (or walks back onto the map) inside the summon's remaining
			// lifetime is recognised again and the branch below puts it straight back to heel.
			//
			// ONLY A HEELING SUMMON IS RE-ANCHORED. One that is orphaned MID-CHASE is left to finish its
			// fight: the chase-drop block below already falls back to the ordinary spawn-anchored leash the
			// moment the owner is gone, so it breaks off on its own, walks back to the tile it was conjured on
			// and wanders there. Re-seating the anchor under a live chase would move the very thing that chase
			// is being measured against, and the leash would never fire at all.
			if (subject.state == npc::ai_state::follow)
			{
				subject.spawn_x = here.x;
				subject.spawn_y = here.y;
				subject.state = npc::ai_state::wander;
				subject.path.clear();
				subject.path_index = 0;
				log::debug("summon {} lost its summoner (character {}) - wandering out its remaining lifetime",
				           subject.entity.id(), subject.summoner_character_id);
			}
		}
		else if (subject.is_summon() && subject.state == npc::ai_state::wander)
		{
			// RE-ADOPTED. The owner is back (a relog, or a walk back onto this map) and the summon has not
			// expired: it heels again. Costs nothing to allow and is the only behaviour that makes a
			// character-id link worth having over an object-id one.
			subject.state = npc::ai_state::follow;
			subject.path.clear();
			subject.path_index = 0;
		}

		// resolve the current target (a PLAYER object id OR another CREATURE guid) to its authoritative position +
		// map. The chase/leash/plan logic below cares only about WHERE the target is, not which kind it is.
		int target_x = 0, target_y = 0;
		bool target_valid = false;
		// CAN WE STILL SEE WHAT WE ARE CHASING? Resolved here, beside the position, because this is the only
		// place in decide_npc that holds the target as an OBJECT rather than as a pair of coordinates - and
		// concealment is a question about the entity, not about the tile. With nobody in the world concealed it
		// costs one empty-set test per creature that has a target at all - concealed_from_viewer's own early
		// out - plus two small POD identities, which is why they are built unconditionally rather than guarded.
		bool target_concealed = false;
		std::string target_map;
		if (subject.target_id != 0)
		{
			const game::combatant_identity viewer = game::identity_of_creature(subject.entity);
			if (client_session* target_player = find_session(subject.target_id);
			    target_player != nullptr && !target_player->dead)
			{
				// a live player: a valid target. A DEAD player (a corpse) resolves as invalid, so the chase-drop
				// below returns the creature to wander instead of pinning it on the body.
				target_valid = true;
				target_map = target_player->map_name;
				target_x = target_player->entity.tile_x();
				target_y = target_player->entity.tile_y();
				target_concealed = concealed_from_viewer(viewer, subject.entity.id(), target_player->entity.id(),
				                                         game::identity_of_player(target_player->entity));
			}
			else if (npc* target_creature = find_npc(subject.target_id);
			         target_creature != nullptr && !target_creature->dead)
			{
				target_valid = true;
				target_map = target_creature->map_name;
				target_x = target_creature->entity.tile_x();
				target_y = target_creature->entity.tile_y();
				// A CONCEALED CREATURE IS ASKED THE SAME QUESTION AS A CONCEALED PLAYER. Nothing seeds a
				// concealed creature today, but the concealment set is keyed on the object id and says nothing
				// about what kind of body it belongs to - so a summon carrying Invisibility one content edit
				// from now breaks pursuit exactly as its caster does, rather than being the one body in the
				// world the rule quietly skips.
				target_concealed = concealed_from_viewer(viewer, subject.entity.id(),
				                                         target_creature->entity.id(),
				                                         game::identity_of_creature(target_creature->entity));
			}
		}

		// while chasing, drop the target if it is gone, has CONCEALED itself from us, has run beyond the leash,
		// or we have strayed too far
		if (subject.state == npc::ai_state::chase)
		{
			const bool target_ok = target_valid && target_map == subject.map_name;
			// A SUMMON IS LEASHED TO ITS SUMMONER, NOT TO ITS SPAWN TILE, and that swap is the whole
			// difference between a pet and a monster. A creature is anchored to where it lives, so it goes
			// home when a fight drags it away; a pet's home is a person who is walking around, so anchoring it
			// to the tile it was conjured on would have it break off a fight beside its owner because the two
			// of them had wandered too far from where the spell was cast.
			const bool leashed_to_owner = subject.is_summon() && owner_present;
			const int leash = leashed_to_owner ? m_combat.spells.summon_leash_tiles : subject.leash_radius;
			const int anchor_x = leashed_to_owner ? owner->entity.tile_x() : subject.spawn_x;
			const int anchor_y = leashed_to_owner ? owner->entity.tile_y() : subject.spawn_y;
			const bool target_leashed =
				target_ok && game::chebyshev_distance(target_x, target_y, anchor_x, anchor_y) > leash;
			const bool we_strayed = leashed_to_owner
			                            ? summon_chase_leashed(owner_present, gap_to_owner, leash)
			                            : game::chebyshev_distance(here.x, here.y, anchor_x, anchor_y) > leash;
			// --- INVISIBILITY BREAKS AN EXISTING CHASE (.claude/design/plans/spells.md 4.67) ---
			//
			// THE FIFTH DROP REASON, and it goes THROUGH the existing exit rather than beside it. Everything
			// the other four reasons already get right - a monster walks home, a pet heels, the path is
			// cleared, target_valid is retracted so the planner below does not re-path at a target that is no
			// longer there - is behaviour a second exit would have had to copy and then keep in step forever.
			//
			// It asks the same question the acquisition gate asks one screen below, with the CREATURE as the
			// viewer: concealed_from_viewer is the single definition of "can this thing see that thing", so
			// pursuit and acquisition can never disagree about the same pair.
			const chase_drop_reason drop =
				resolve_chase_drop(target_ok, target_concealed, target_leashed, we_strayed);
			if (drop != chase_drop_reason::keep)
			{
				if (drop == chase_drop_reason::concealed)
				{
					// THE EVIDENCE LINE FOR THE SPELL. Concealment is the only one of the five drops that a
					// player deliberately causes and the only one with nothing else on screen to explain it -
					// the creature simply turns around - so without this the fix is unverifiable from a log and
					// a regression would read as "the AI got bored". It fires once per drop, and only while
					// somebody in the world is concealed at all.
					log::debug("npc {} lost target {} to concealment", subject.entity.id(), subject.target_id);
				}
				subject.target_id = 0;
				// A PET HEELS, IT DOES NOT GO HOME. `returning` paths to spawn_x/spawn_y, which for a summon
				// is a tile with no meaning; `follow` paths to the person it belongs to. An orphaned summon
				// has already been put back to `wander` above, so this branch only ever sees a live owner.
				subject.state = leashed_to_owner ? npc::ai_state::follow : npc::ai_state::returning;
				subject.path.clear();
				subject.path_index = 0;
				target_valid = false;
			}
		}

		// acquire a target while wandering: the nearest thing this creature is HOSTILE to (shared relationship())
		// within aggro range - a PLAYER or another CREATURE, whichever is closer. Enemy monsters (faction enemy)
		// aggress hostile players; town/neutral guards (and any aggressive creature) ALSO hunt hostile creatures
		// (a guard attacking an enemy monster) while leaving travelers + their own citizens alone. Passive
		// creatures (rabbit/cat - is_aggressive = 0) never start a chase on their own.
		//
		// A HEELING SUMMON ACQUIRES ON THE SAME TERMS, which is a KEEP rather than an addition: before it
		// followed anything, a summon sat in `wander` and hunted whatever its template's aggression and its
		// owner's faction made hostile to it. Moving it into `follow` and leaving this gate reading `wander`
		// alone would have silently taken that away, so a pet would have stood beside its owner ignoring the
		// enemy monster walking past. Inheritance ADDS to a summon's judgement; it does not replace it.
		if ((subject.state == npc::ai_state::wander || subject.state == npc::ai_state::follow) &&
		    subject.is_aggressive)
		{
			const game::combatant_identity self = game::identity_of_creature(subject.entity);
			// the nearest player is only a target if the creature is HOSTILE to it (so a guard ignores travelers);
			// drop a non-hostile one so a non-null `prey` always means "a valid hostile player in range".
			client_session* prey = nearest_player(subject, subject.aggro_radius);
			if (prey != nullptr &&
			    game::compute_relationship(self, game::identity_of_player(prey->entity)) !=
			        game::relationship::enemy)
			{
				prey = nullptr;
			}
			// INVISIBILITY (#32) HIDES FROM "enemy players OR ENTITIES" - the user's own words, so a creature
			// asks the same question a player's streamer asks. Dropped HERE at ACQUISITION and at the
			// CHASE-DROP above, and deliberately not in nearest_player: that function is also the DORMANCY
			// test, and letting an invisible player
			// put the world to sleep around them would freeze every creature they walked past - a far louder
			// tell than the one the spell removes.
			//
			// THIS GATE STOPS A CHASE FROM STARTING; THE CHASE-DROP ABOVE ENDS ONE ALREADY RUNNING, and the two
			// halves are deliberate (spells.md 4.67, the user twice: *"invisible loses it's meaning if you can
			// be seen and directly targetted"*, *"Also invis should break the chase"*). INVISIBILITY IS A
			// COMBAT ESCAPE - that is the specified spell, not a side effect of one.
			//
			// WHAT KEEPS IT HONEST IS ALREADY BUILT, and it is the reason an escape does not become an
			// advantage: breaks_on_attack and breaks_on_cast mean YOU CANNOT FIGHT FROM INSIDE IT. The moment
			// you swing or so much as wind up a cast you are visible again and this gate re-acquires you. So
			// the spell buys disengagement and never a free hit.
			//
			// IF IT PROVES TOO STRONG, THE DIAL IS THE MANA OR A RE-CAST COOLDOWN - never re-attaching the
			// chase. The user has ruled on the chase twice, and this comment exists so a later reader does not
			// re-derive the argument that was already overturned.
			if (prey != nullptr &&
			    concealed_from_viewer(self, subject.entity.id(), prey->entity.id(),
			                          game::identity_of_player(prey->entity)))
			{
				prey = nullptr;
			}
			// A SUMMON NEVER ACQUIRES ITS OWN SUMMONER, and this is not belt-and-braces - the faction alone
			// does not cover it. Rule 3 of compute_relationship reads a CRIMINAL player as an enemy to a
			// same-faction creature ("criminals are open"), so a branded caster's own pet would have hunted
			// them the moment it was conjured. Keyed on the character id, so it holds across a relog.
			if (prey != nullptr && subject.is_summon() && prey->character_id == subject.summoner_character_id)
			{
				prey = nullptr;
			}
			const int player_distance =
				prey != nullptr
					? game::chebyshev_distance(prey->entity.tile_x(), prey->entity.tile_y(), here.x, here.y)
					: std::numeric_limits<int>::max();
			npc* prey_npc = nearest_hostile_npc(subject, subject.aggro_radius);
			const int npc_distance =
				prey_npc != nullptr ? game::chebyshev_distance(prey_npc->entity.tile_x(), prey_npc->entity.tile_y(),
				                                               here.x, here.y)
				                    : std::numeric_limits<int>::max();
			std::uint32_t acquired = 0;
			if (prey != nullptr && player_distance <= npc_distance)
			{
				acquired = prey->entity.id();
				target_x = prey->entity.tile_x();
				target_y = prey->entity.tile_y();
			}
			else if (prey_npc != nullptr)
			{
				acquired = prey_npc->entity.id();
				target_x = prey_npc->entity.tile_x();
				target_y = prey_npc->entity.tile_y();
			}
			if (acquired != 0)
			{
				subject.target_id = acquired;
				subject.state = npc::ai_state::chase;
				subject.path.clear();
				subject.path_index = 0;
				target_valid = true;
				log::debug("npc {} acquired target {}", subject.entity.id(), subject.target_id);
			}
		}

		// (re)plan the path for the current state
		if (subject.state == npc::ai_state::chase && target_valid)
		{
			const int range = game::chebyshev_distance(here.x, here.y, target_x, target_y);
			if (range <= subject.attack_radius)
			{
				// within hitting distance: hold position (combat strikes from here) instead of pressing onto the
				// target's tile. Melee (range 1) holds adjacent; reach/ranged holds further.
				subject.path.clear();
				subject.path_index = 0;
			}
			else
			{
				subject.path = game::find_path(passable, here, {target_x, target_y});
				subject.path_index = 0;
			}
		}
		else if (subject.state == npc::ai_state::follow)
		{
			// --- THE HEEL (user: *"should follow the summoner at least 2 tiles in toe"*) ---
			//
			// It reuses the creature mover and the shared A* wholesale: this is a new INTENT, not a new
			// movement system. The only thing that is peculiar to following is where the path stops, and that
			// is the tail trim - plan to the owner's own tile (the pathfinder reads terrain, so an occupied
			// destination is not a problem for it) and then drop the last follow_distance steps.
			const follow_intent intent = summon_follow_intent(owner_present, gap_to_owner,
			                                                  m_combat.spells.summon_follow_distance_tiles);
			if (intent == follow_intent::close)
			{
				subject.path = game::find_path(passable, here, {owner->entity.tile_x(), owner->entity.tile_y()});
				subject.path.resize(follow_path_keep(subject.path.size(),
				                                     m_combat.spells.summon_follow_distance_tiles));
				subject.path_index = 0;
			}
			else
			{
				// AT HEEL (or orphaned, which the block at the top of this function has already converted into
				// `wander` - so in practice only `hold` reaches here). Stand: the owner is coming to us, or is
				// already here. No wander roll, which is the point of the state - a pet does not drift off.
				subject.path.clear();
				subject.path_index = 0;
			}
		}
		else if (subject.state == npc::ai_state::returning)
		{
			if (here == spawn)
			{
				subject.state = npc::ai_state::wander;
				subject.path.clear();
				subject.path_index = 0;
			}
			else
			{
				subject.path = game::find_path(passable, here, spawn);
				subject.path_index = 0;
				// the home anchor can be unreachable (authored on a blocked tile, or walled off): an empty
				// path means we are already as close as we can get, so settle here and resume wandering
				// instead of re-planning toward an unreachable home forever (which would also stop re-aggro).
				if (subject.path.empty())
				{
					subject.state = npc::ai_state::wander;
				}
			}
		}
		// the wander walk/stay choice is NOT made here: it is paced by the creature's own delay in tick_npcs
		// (plan_wander_path), so a roaming creature acts on its move cadence rather than the decision cadence.
	}

	void world_runtime::plan_wander_path(npc& subject, const hb::shared::game::map_data& map)
	{
		namespace game = hb::shared::game;
		const map_passability passable(map);
		const game::tile_coord here{subject.entity.tile_x(), subject.entity.tile_y()};

		// pick a random reachable tile within wander_radius of the spawn anchor and path there. Uses the same
		// rng as every other creature roll (m_roll) so there is one generator, not two.
		game::tile_coord goal{subject.spawn_x, subject.spawn_y};
		for (int attempt = 0; attempt < npc_wander_goal_attempts; ++attempt)
		{
			const int gx = subject.spawn_x + m_roll.range(-subject.wander_radius, subject.wander_radius);
			const int gy = subject.spawn_y + m_roll.range(-subject.wander_radius, subject.wander_radius);
			// avoid aiming at a tile another entity already holds, so neighbours do not converge on one spot
			if (map.is_passable(gx, gy) && !tile_occupied(subject.map_name, gx, gy, subject.entity.id()))
			{
				goal = {gx, gy};
				break;
			}
		}
		subject.path = game::find_path(passable, here, goal);
		subject.path_index = 0;
	}

	void world_runtime::advance_entities(double step_seconds)
	{
		namespace game = hb::shared::game;

		// THE SERVER'S HALF OF entity.h's TIMING CONTRACT. That header promises both sides walk the same
		// milliseconds so a one-shot action finishes at the same moment on each; until this existed the server
		// walked NONE, and every rule keyed on action_finished() was permanently false on the authoritative
		// side. See the declaration for the full failure it produced and the measured cost of the sweep.
		if (step_seconds <= 0.0)
		{
			return; // a zero or backwards delta (first tick, clock seeded) advances nothing
		}
		for (client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue; // a half-connected socket has no body in the world yet
			}
			session.entity.advance(step_seconds);
			// THE ONE REPAIR THE CLOCK ALONE DOES NOT MAKE. A revive landing INSIDE the dying animation (640 ms
			// for a player - entity_action.h) is still refused by can_start, because the body is genuinely still
			// falling; the revive paths call start_rest() once and never again, so the pose would stay `dying`
			// for an ALIVE player until their next step happened to be accepted. Standing them up on the frame
			// the fall completes is both the correct animation order and the only moment the gate allows it.
			if (!session.dead &&
			    session.entity.action() == static_cast<std::uint8_t>(game::entity_action::dying) &&
			    session.entity.action_finished())
			{
				session.entity.start_rest();
			}
		}
		for (npc& subject : m_npcs)
		{
			// creatures too: they carry the identical dying lock (creature.h), and a creature that is reaped and
			// respawned gets a fresh entity, so this is about a live one's one-shots rather than about corpses.
			subject.entity.advance(step_seconds);
		}
	}

	void world_runtime::tick_npcs(double now)
	{
		namespace game = hb::shared::game;
		for (npc& subject : m_npcs)
		{
			// a slain creature is an inert corpse playing out its dying animation: it neither thinks nor moves
			// nor strikes. reap_dead_creatures retires it once the linger elapses.
			if (subject.dead)
			{
				continue;
			}
			const game::map_data* map = m_maps.map_of(subject.map_name);
			if (map == nullptr)
			{
				continue;
			}
			// dormancy: only simulate npcs with a player nearby (idle npcs across the world cost nothing)
			if (nearest_player(subject, npc_activation_radius_tiles) == nullptr)
			{
				// if it goes dormant mid-glide, settle its authoritative pose to rest so it is never left
				// "walking" while frozen (no observer remains in range, so this is local state only - no
				// broadcast). Keeps the entity honest for future readers (combat, persistence).
				if (subject.moving_streamed)
				{
					subject.entity.start_rest();
					subject.moving_streamed = false;
				}
				continue;
			}

			if (now >= subject.next_decision_time)
			{
				decide_npc(subject, *map, now);
				subject.next_decision_time = now + npc_decision_interval_seconds;
			}

			// staggered by a hit: the creature cannot strike or step while its flinch plays (the step cadence is
			// pushed past the flinch so it resumes cleanly, with no catch-up burst, when the stagger ends).
			const bool flinching = now < subject.flinch_until;
			if (flinching)
			{
				subject.next_step_time = std::max(subject.next_step_time, subject.flinch_until);
			}

			// statuses on the creature (.claude/design/plans/spell_effects.md sect. 7). blocks_move / blocks_attack are
			// hard gates; `pace` stretches every cadence this creature sets from here on, which is what
			// status_effects.speed_modifier_factor means for an NPC - the 1999 freeze's "+50% action time", applied to
			// the schedule rather than to the animation. It costs one vector walk per active creature and the
			// vector is empty for every creature that has nothing on it.
			const status_gates npc_gates = gates_of(subject.statuses);
			const double pace = npc_gates.speed_scale;

			// melee strike: a chasing creature adjacent to its target hits on its own attack cadence (separate
			// from the step cadence, so a creature that has stopped to fight still swings). Passive creatures
			// never chase, so they never reach this; a creature only strikes a target within attack_radius.
			if (!flinching && !npc_gates.blocks_attack && subject.state == npc::ai_state::chase &&
			    subject.target_id != 0 && now >= subject.next_attack_time)
			{
				// the attacker must be fully on its tile (not mid-glide) before it may strike
				const bool creature_settled = now >= subject.next_step_time - subject.step_pause;
				const auto in_reach = [&](int tx, int ty)
				{
					return game::chebyshev_distance(subject.entity.tile_x(), subject.entity.tile_y(), tx, ty) <=
					       subject.attack_radius;
				};
				if (client_session* victim = find_session(subject.target_id))
				{
					// a PLAYER target also must be fully settled on its tile (settled_at_seconds), so a creature
					// never strikes a player that has merely committed to entering a tile. A player that has died
					// (mid-chase) is now a corpse: stop striking it (the chase resets to wander next decision tick).
					if (!victim->dead && victim->map_name == subject.map_name && creature_settled &&
					    now >= victim->settled_at_seconds &&
					    in_reach(victim->entity.tile_x(), victim->entity.tile_y()))
					{
						creature_attack(subject, *victim, now);
					}
				}
				else if (npc* victim_npc = find_npc(subject.target_id);
				         victim_npc != nullptr && !victim_npc->dead)
				{
					// a CREATURE target's "settled" is its own glide-end (next_step_time - step_pause)
					const bool victim_settled = now >= victim_npc->next_step_time - victim_npc->step_pause;
					if (victim_npc->map_name == subject.map_name && creature_settled && victim_settled &&
					    in_reach(victim_npc->entity.tile_x(), victim_npc->entity.tile_y()))
					{
						creature_attack_creature(subject, *victim_npc, now);
					}
				}
			}

			// the glide of the last step has finished: it has arrived and now rests on the tile (step_pause)
			// before the next step. Tell observers once so the remote leaves its walk animation for the rest.
			if (subject.moving_streamed && now >= subject.next_step_time - subject.step_pause)
			{
				broadcast_npc_stopped(subject);
				subject.moving_streamed = false;
			}

			// an action fires only at the creature's own cadence (next_step_time): a step glides + rests, a
			// stay-put rests, so every action is dictated by the creature delay.
			if (now >= subject.next_step_time)
			{
				if (npc_gates.blocks_move)
				{
					// rooted by a status: it neither steps nor re-plans, and its schedule is pushed a beat out
					// so it does not spin the branch every tick while it is held.
					subject.next_step_time = now + subject.step_pause * pace;
				}
				else if (subject.path_index < subject.path.size())
				{
					const game::tile_coord next = subject.path[subject.path_index];
					if (!map->is_passable(next.x, next.y) ||
					    tile_occupied(subject.map_name, next.x, next.y, subject.entity.id()))
					{
						// terrain or another entity blocks the next tile: drop the plan, re-check targeting,
						// and rest a beat before re-deciding (so a blocked creature does not spin every tick)
						subject.path.clear();
						subject.path_index = 0;
						subject.next_decision_time = now;
						subject.next_step_time = now + subject.step_pause * pace;
					}
					else
					{
						const game::direction dir = game::direction_from_delta(
							next.x - subject.entity.tile_x(), next.y - subject.entity.tile_y());
						// the tile being VACATED and when the glide began: start_move snaps the logical tile to
						// the destination, so a spell beat landing mid-glide has only half the straddle without
						// these (spells.md 4.4b). The glide itself runs for step_interval from here.
						subject.step_from_x = subject.entity.tile_x();
						subject.step_from_y = subject.entity.tile_y();
						subject.step_started_seconds = now;
						subject.entity.start_move(dir, false);
						++subject.path_index;
						// next step only after the glide AND the on-tile rest; the stop above fires at glide end.
						// Only the REST is stretched by a slowing status - the glide itself is the client's walk
						// animation, whose duration the client owns, so stretching it here would desync the two.
						subject.next_step_time = now + subject.step_interval + subject.step_pause * pace;
						broadcast_npc_move(subject);
						subject.moving_streamed = true;
					}
				}
				else if (subject.state == npc::ai_state::wander)
				{
					// path finished: roll to STAY on the tile (idle one more delay, then re-roll) or to wander
					// on to a fresh goal. Either way the next action is one creature delay out.
					if (m_roll.chance(creature_wander_stay_chance))
					{
						subject.next_step_time = now + subject.step_pause * pace;
					}
					else
					{
						plan_wander_path(subject, *map);
						// a found path steps next tick; an empty one (nowhere reachable) rests then re-rolls
						subject.next_step_time = subject.path_index < subject.path.size()
						                             ? now
						                             : now + subject.step_pause * pace;
					}
				}
				else
				{
					// chasing but adjacent/blocked, or returning with no path yet: rest a beat (decide_npc,
					// on its own cadence, re-plans the chase/return path)
					subject.next_step_time = now + subject.step_pause * pace;
				}
			}
		}
	}

	double world_runtime::ramp_fraction(int value, int floor_value, int cap_value)
	{
		// normalize a value onto 0..1 between a named floor and a named cap. At/below the floor -> 0, at/above the
		// cap -> 1. The span is floored at 1 so a degenerate config (cap at or below the floor) is a step, not a
		// division by zero.
		const double span = static_cast<double>(std::max(1, cap_value - floor_value));
		return std::clamp((value - floor_value) / span, 0.0, 1.0);
	}

	double world_runtime::stat_ramp(int stat) const
	{
		// normalize a stat onto 0..1 from the base floor (character_stat_base) to the per-stat cap: the shared ramp
		// behind STR melee scaling and pool regen.
		return ramp_fraction(stat, hb::shared::net::character_stat_base, m_combat.stat_cap_per);
	}

	double world_runtime::regen_weight_fraction(const regen_weights& weights, const stat_block& stats,
	                                            int stat_cap_per, int max_level)
	{
		constexpr int stat_floor = hb::shared::net::character_stat_base;
		// LEVEL RAMPS BETWEEN ITS OWN ENDS - 1 to max_level - not between the stat floor and the stat cap. Running
		// it through the stat ramp would put every character below level 10 at the bottom of it and a maxed one
		// only four fifths of the way up, which would make level's authored share mean something quite different
		// from every other term's.
		constexpr int level_floor = 1;
		double fraction = 0.0;
		for (const auto& [term, share] : weights.terms)
		{
			const std::optional<int> value = stat_term_value(term, stats);
			if (!value.has_value())
			{
				continue; // unrecognized (parse already warned); contributes nothing
			}
			// every stat ramps between the stat floor and the per-stat cap; `level` is the one term that does not
			// (see above), so it is the one term this asks about by name
			const bool is_level = term == "level";
			fraction += share * ramp_fraction(*value, is_level ? level_floor : stat_floor,
			                                  is_level ? max_level : stat_cap_per);
		}
		// the shares are meant to sum to 1.0 (parse warns when they do not), so this is already 0..1 for any sane
		// config. Clamped anyway: a cap that an authoring slip can exceed is not a cap.
		return std::clamp(fraction, 0.0, 1.0);
	}

	bool world_runtime::regen_pool(double now, int& current, int max, const regen_config& cfg, double& last,
	                               double& next, const stat_block& stats)
	{
		if (cfg.interval_max_ms <= 0)
		{
			return false;
		}
		// how much of each axis's cap this character has earned: a weighted sum of the 0..1 ramps of whichever
		// stats the pool's config names. Which stats those are - and what each is worth - is entirely data.
		const double amount_frac =
			regen_weight_fraction(cfg.amount, stats, m_combat.stat_cap_per, m_leveling.max_level);
		const double interval_frac =
			regen_weight_fraction(cfg.interval, stats, m_combat.stat_cap_per, m_leveling.max_level);
		// the randomized wait until the next tick: roll a base wait in [interval_min, interval_max], then shorten it
		// by the interval weights. So the interval is a genuine RANGE, tightened as the frequency stats climb.
		const auto roll_interval = [&]() -> double
		{
			const double cut = std::min(regen_interval_cut_limit, cfg.interval_cut_max * interval_frac);
			const double base_ms = static_cast<double>(m_roll.range(cfg.interval_min_ms, cfg.interval_max_ms));
			return std::max(0.5, base_ms * (1.0 - cut) / milliseconds_per_second);
		};
		if (last == 0.0) // seed on the first visit so a fresh enter waits a full interval before its first tick
		{
			last = now;
			next = roll_interval();
			return false;
		}
		if (now - last < next)
		{
			return false;
		}
		last = now;
		next = roll_interval();
		if (current >= max)
		{
			return false; // already full. An EMPTY pool (0) still regenerates - recovering from exhaustion is the
			              // whole point; the old "<= 0" guard here also froze a live player's emptied SP/MP at 0.
			              // HP's only-when-alive rule lives at the call site (regen_players) via session.dead.
		}
		const int base_amount = m_roll.range(cfg.amount_min, cfg.amount_max);
		const int amount =
			std::max(1, static_cast<int>(std::lround(base_amount * (1.0 + cfg.amount_bonus_max * amount_frac))));
		current = std::min(max, current + amount);
		return true;
	}

	void world_runtime::regen_players(double now)
	{
		// SP regen pauses briefly after a running step (regen only "while not running"); the window is config-driven
		const double run_regen_pause_seconds = m_combat.run_regen_pause_seconds;
		for (client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue;
			}
			const stat_block& s = session.stats;
			// WHICH STATS DRIVE WHICH POOL IS CONFIG NOW (combat.regen.<pool>.amount / .interval weight maps), so
			// every pool takes the same whole stat block and the answer lives in worldserver.json rather than here.
			// As seeded: HP is VIT for the amount, VIT + Spirit for the interval; MP is MAG-led on the amount and
			// Spirit-led on the interval (with a little INT and level); SP is Spirit alone on both.
			//
			// HP streams via entity_hp (which the client turns into the green heal float). A dead player is skipped
			// here (revive restores full HP); HP is the only pool that guards on death, so the guard lives at this
			// call site now that regen_pool refills empty pools. restored_any tracks whether ANY pool actually
			// gained a point this tick (for the hunger cost).
			bool restored_any = false;
			if (!session.dead &&
			    regen_pool(now, session.current_hp, session.max_hp, m_combat.regen_hp, session.last_hp_regen_seconds,
			               session.next_hp_regen_seconds, s))
			{
				broadcast_entity_hp(session);
				restored_any = true;
			}
			// MP and SP stream via vitals_update. SP only regenerates while not running; both now refill from 0
			// (an emptied pool must recover - the earlier "0 never regenerates" bug).
			bool vitals_changed = regen_pool(now, session.current_mp, session.max_mp, m_combat.regen_mp,
			                                 session.last_mp_regen_seconds, session.next_mp_regen_seconds, s);
			if (now - session.last_run_seconds >= run_regen_pause_seconds)
			{
				vitals_changed |= regen_pool(now, session.current_sp, session.max_sp, m_combat.regen_sp,
				                             session.last_sp_regen_seconds, session.next_sp_regen_seconds, s);
			}
			restored_any |= vitals_changed;
			// hunger cost of recovery: any regen tick that actually restored at least one stat spends 1% of max hunger,
			// charged ONCE for the tick (not per pool) - the gentlest reading of "recovering anything costs hunger",
			// consistent with hunger being the fuel for all regen. Bounded at the 0 floor: regen still fires at empty
			// hunger, it just cannot charge past the floor (the existing "hunger never goes negative" behavior stands).
			if (restored_any && session.hunger > 0)
			{
				const int regen_hunger_cost =
					static_cast<int>(session.max_hunger * m_combat.regen_hunger_percent / hunger_percent_divisor);
				if (regen_hunger_cost > 0)
				{
					session.hunger = std::max(0, session.hunger - regen_hunger_cost);
					vitals_changed = true; // hunger dropped -> stream it, even if only HP regenerated this tick
				}
			}
			if (vitals_changed)
			{
				send_player_vitals(session);
			}
		}
	}

	void world_runtime::recheck_cache(double now)
	{
		static_cast<void>(now);
		// ONE resource per call - see cache_service::recheck_next. The caller's cadence is sized so the whole
		// set still comes round every cache_recheck_interval_seconds.
		const std::vector<hb::shared::net::cache_update> updates =
			m_cache.recheck_next(m_world, std::string(hb::shared::net::cache_default_locale));
		if (updates.empty())
		{
			return; // the common case: no data edit since the last pass, nothing to push
		}
		// push each changed resource to every connected client (entered or on the loading screen); the client
		// stores + re-parses the bytes exactly as it would a cache_sync_response refresh.
		for (const hb::shared::net::cache_update& update : updates)
		{
			const hb::shared::net::message serialized = update.serialize();
			for (client_session& client : m_clients)
			{
				client.conn.queue_message(serialized);
			}
			log::info("cache: pushed resource {} (hash {:016x}) to {} client(s)", update.resource,
			          update.server_hash, m_clients.size());
		}
	}

	int world_runtime::run(double run_seconds)
	{
		if (!m_interserver_listener.listen(m_interserver_port))
		{
			log::error("world: inter-server listen failed on port {}", m_interserver_port);
			return 1;
		}
		log::info("world: inter-server channel listening on port {}", m_interserver_port);

		if (!m_game_listener.listen(m_game_port))
		{
			log::error("world: game listen failed on port {}", m_game_port);
			m_interserver_listener.close();
			return 1;
		}
		log::info("world: game port listening on port {}", m_game_port);

		// Build the live creature population from world.db creature_spawns, resuming the persisted gamedata
		// instances. tick_npcs() then wanders/chases them via the shared A*; the entity_stopped signal returns
		// a stopped remote to its rest pose (the gap that had NPCs disabled, user note 2026-06-14, now closed).
		spawn_npcs();

		// resume any persisted ground items (gamedata.ground_items); unlike creatures these are not
		// regenerable from world.db, so a wiped gamedata simply starts with a clean ground.
		load_ground_items();

		const auto started = std::chrono::steady_clock::now();
		// seed the periodic-save timer so the first world save happens one interval in, not immediately
		m_last_world_save_seconds = std::chrono::duration<double>(started.time_since_epoch()).count();
		bool running = true;
		while (running)
		{
			const auto tick_start = std::chrono::steady_clock::now();
			const double now = std::chrono::duration<double>(tick_start.time_since_epoch()).count();
			m_now_seconds = now; // for the few paths that cannot take it as a parameter (see the member)
			// this tick's phase costs, reported by the hitch warning in service_clients. Cleared here so a
			// phase that does not run this tick reports 0 rather than the last tick it did run.
			m_phase_sim_seconds = 0.0;
			m_phase_cache_seconds = 0.0;
			m_phase_sky_seconds = 0.0;
			m_phase_resolver_seconds = 0.0;

			// NETWORK every iteration (low latency): accept links + read/dispatch requests; service_clients
			// below flushes the replies. Decoupled from the sim, so a request waits on the simulation, never
			// on the socket read.
			accept_peers();
			accept_clients();
			service_peers(now);

			// SIMULATION on the fixed tick (20 Hz): NPC AI/movement, corpse reaping, respawns, teleport firing,
			// HP regen. Only the world STATE advances at this rate; the wire stays responsive. NPC broadcasts
			// queued here flush in the service_clients pass immediately after (same ordering as before).
			if (now - m_last_sim_seconds >= std::chrono::duration<double>(tick_interval).count())
			{
				const double sim_started = monotonic_seconds();
				// THE ANIMATION CLOCK FIRST, because everything below it that changes an action asks
				// can_start() - and can_start's one release (a finished one-shot) is set here. Fed the REAL
				// elapsed since the last sim step rather than the nominal tick, so the server walks the same
				// milliseconds the client does; clamped, and skipped entirely on the first pass, when
				// m_last_sim_seconds is still its 0.0 seed and the "elapsed" would be the machine's uptime.
				advance_entities(m_last_sim_seconds > 0.0
				                     ? std::min(now - m_last_sim_seconds, max_advance_step_seconds)
				                     : 0.0);
				tick_npcs(now);
				reap_dead_creatures(now); // finished corpses, and summons whose conjured lifetime ran out
				// A RESURRECTION OFFER IS THE ONLY SERVER STATE WITH A DEADLINE THAT NOTHING ELSE TOUCHES
				// (spells.md 4.50 item 8). It is on the 20 Hz sim tick rather than the 2 ms poll for the same
				// reason a field's cadence is: the window is 30 seconds, so 50 ms of sampling jitter is 0.17%
				// of it and invisible. Cheap while nobody is dead - it walks the session list and every live
				// player fails the first term.
				expire_resurrect_offers(now);
				if (now - m_last_respawn_seconds >= respawn_check_interval_seconds)
				{
					respawn_creatures(now); // refill spawns toward their cap after kills (the dummy + monsters return)
					m_last_respawn_seconds = now;
				}
				regen_players(now);             // slow base HP regen (entity_hp pushes flush in service_clients)
				// the ONE status sweep: fire any due periodic tick, expire what has run out, broadcast the
				// change. Walks only entities that actually carry a status, so it costs nothing while nothing
				// is afflicted - which is the common case (.claude/design/plans/spell_effects.md sect. 7).
				tick_status_effects(now);
				// --- THE SECOND SWEEP, AND ITS ORDER AGAINST THE FIRST IS LOAD-BEARING (ground_fields.md 4) ---
				//
				// A field walks HAZARD CELLS and asks who is standing on them; the status sweep above walks
				// ENTITIES THAT CARRY A STATUS, which is what makes it free while nothing is afflicted. The two
				// run in opposite directions, which is why this is a second sweep rather than a branch inside
				// that one - folding them would destroy that property for no gain.
				//
				// IT RUNS AFTER STATUSES, DELIBERATELY, for three reasons and in this order of weight:
				//
				//   1. EXPIRY BEFORE DAMAGE. tick_status_effects is where a status runs out. A ward that
				//      expires on this iteration is therefore gone before a field tick reads the victim's
				//      protections, so a status can never blunt a hit it no longer covers. Fields-first would
				//      give every expiring ward one free extra tick of protection.
				//   2. THE POISON RULE. A Poison Cloud applying poison in this sweep must not also have that
				//      poison ticked in the same window. Today apply_status seeds next_tick_at at
				//      `now + interval`, so both orderings happen to agree - but that agreement is a property
				//      of ONE line in apply_status, and the day a status seeds its first tick at `now` (an
				//      instant-damage poison), fields-first would double it. Ordering it here costs nothing
				//      and does not depend on that line staying as it is.
				//   3. RE-ENTRANCY. A field tick that kills runs kill_player / kill_creature, which SHED the
				//      victim's status vector. Running the status sweep first means it is never walking a
				//      vector a field is about to shed.
				//
				// It is on the 20 Hz sim tick rather than the 2 ms poll because a field's cadence is a full
				// second (spell_outcomes.tick_ms), so 50 ms of sampling jitter is 5% of one interval and
				// invisible - unlike a beat, where a 50 ms wait is a visible hitch between the animation and
				// the damage.
				tick_ground_fields(now);
				if (now - m_last_despawn_seconds >= ground_despawn_check_interval_seconds)
				{
					despawn_ground_items(); // retire ground items past their per-item despawn_at
					m_last_despawn_seconds = now;
				}
				m_last_sim_seconds = now;
				m_phase_sim_seconds = monotonic_seconds() - sim_started;
			}

			// ONE RESOURCE PER PASS, so the sweep costs what it always did but no single tick pays for all of
			// it. The slice interval is derived from the resource count rather than authored, so the FRESHNESS
			// promise above is the thing that is configured and adding a cache resource cannot quietly stretch
			// it. (max(1) guards a service with nothing loaded; the recheck is then a no-op anyway.)
			const double cache_slice_interval_seconds =
				hb::shared::net::cache_recheck_interval_seconds /
				static_cast<double>(std::max<std::size_t>(1, m_cache.recheck_resource_count()));
			if (now - m_last_cache_recheck_seconds >= cache_slice_interval_seconds)
			{
				const double cache_started = monotonic_seconds();
				recheck_cache(now); // force-push the next cache resource if its world.db data changed
				m_last_cache_recheck_seconds = now;
				m_phase_cache_seconds = monotonic_seconds() - cache_started;
			}

			const double sky_started = monotonic_seconds();
			// the sky: advance the day-night clock + every map's weather sim, then stream the results -
			// the clock to everyone on its push cadence, weather only to the maps that actually moved
			m_sky.update(now);
			if (now - m_last_clock_push_seconds >= m_sky.clock_push_seconds())
			{
				// the same phase durations the enter snapshot carries: the push is a RESYNC of a clock the
				// client is already advancing itself, so both sites must describe the same pace
				const sky_service::phase_durations phases = m_sky.wire_phase_durations();
				const hb::shared::net::message clock =
					hb::shared::net::world_clock{.time_scaled = m_sky.time_scaled(),
					                             .day_seconds = phases.day_seconds,
					                             .night_seconds = phases.night_seconds}
						.serialize();
				for (client_session& session : m_clients)
				{
					if (session.entered)
					{
						session.conn.queue_message(clock);
					}
				}
				m_last_clock_push_seconds = now;
			}
			for (const std::string& map_name : m_sky.consume_dirty())
			{
				hb::shared::net::map_weather weather;
				weather.map_name = map_name;
				const sky_service::sky_levels levels = m_sky.levels_of(map_name);
				weather.clouds = levels.clouds;
				weather.weather = levels.weather;
				const hb::shared::net::message packed = weather.serialize();
				for (client_session& session : m_clients)
				{
					if (session.entered && session.map_name == map_name)
					{
						session.conn.queue_message(packed);
					}
				}
			}
			if (m_sky.checkpoint_due(now))
			{
				m_sky.save(); // the periodic checkpoint IS the crash tolerance (no shutdown signal)
			}
			m_phase_sky_seconds = monotonic_seconds() - sky_started;

			const double resolvers_started = monotonic_seconds();
			// the chat moderation log: push the buffered records to the OS on its own ~1s cadence and roll
			// the day file at UTC midnight. Cheap per tick - it does real work about once a second, and
			// never fsyncs, so the chat path never waits on a disk.
			m_chat_log.update(now);

			// fire teleports whose mover finished sliding on the 2ms POLL (not the 50ms sim tick): a teleport that
			// is ready otherwise waited up to a full tick for the warp to land. Cheap (a timestamp check per
			// session); the warp + AOI it queues flush in the service_clients pass immediately below.
			resolve_pending_teleports(now);

			// send the STOP for every player whose last streamed step has finished sliding, on the same 2ms poll
			// and for the same reason: a stop that waits for the 50ms sim tick is a visible extra stride on every
			// observer's screen. Restores the original's DEF_OBJECTSTOP broadcast, which players never had.
			settle_stopped_players(now);

			// resolve every cast whose wind-up has elapsed, on the 2 ms POLL rather than the 50 ms sim tick and
			// for the same reason teleports and stops are: a resolve that waits a full tick is a visible hitch
			// between the charge animation ending and the spell landing. What it queues flushes immediately
			// below, in the same service_clients pass.
			resolve_pending_casts(now);
			m_phase_resolver_seconds = monotonic_seconds() - resolvers_started;

			service_clients(now); // flush queued messages + read/dispatch incoming client packets, every iteration
			if (now - m_last_world_save_seconds >= world_save_interval_seconds)
			{
				save_all_players();   // periodic safety-net flush of every live player position
				save_all_creatures(); // and the live creature population
				m_last_world_save_seconds = now;
			}
			const std::size_t expired = m_pending.sweep(now);
			if (expired != 0)
			{
				log::info("world: {} unclaimed reservation(s) expired", expired);
			}

			if (run_seconds > 0.0 &&
			    std::chrono::duration<double>(tick_start - started).count() >= run_seconds)
			{
				running = false;
				continue;
			}
			hb::shared::util::precise_sleep_until(tick_start + network_poll_interval);
		}

		log::info("world: shutting down ({} player(s), {} login link(s) open)", m_clients.size(),
		          m_peers.size());
		save_all_players();   // flush every live player position on a clean shutdown
		save_all_creatures(); // and the live creature population
		m_sky.save();         // and the clock + per-map weather, so the sky resumes where it left off
		m_chat_log.flush();   // and every buffered moderation record (the destructor flushes too, belt and braces)
		m_clients.clear();
		m_peers.clear();
		m_game_listener.close();
		m_interserver_listener.close();
		return 0;
	}

} // namespace hb::server
