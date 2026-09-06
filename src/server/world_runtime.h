#pragma once

#include "chat_log.h"
#include "combat_config.h"
#include "creature_service.h"
#include "dialogue_service.h"
#include "item_service.h"
#include "leveling.h"
#include "map_service.h"
#include "npc.h"
#include "pending_entries.h"
#include "shop_service.h"
#include "sky_service.h"

#include "shared/db/database.h"
#include "shared/game/player.h"
#include "shared/net/cache_service.h"
#include "shared/net/connection.h"
#include "shared/net/protocol.h"
#include "shared/net/tcp_socket.h"
#include "shared/util/claude_testing.h"
#include "shared/util/rng.h"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hb::server
{

// Durable id range for ground items (own range so it never collides with player ids - which count up
// from 1 - or creature guids at creature_guid_base). The ground_instance_id doubles as the wire id.
inline constexpr std::uint32_t ground_item_id_base = 0x30000000;

// Chat rate limit (design/plans/completed/chat_system.md): a per-player token bucket - one message every
// chat_rate_period_seconds, with up to chat_rate_burst tokens held in hand. The client holds its own
// 2 s cooldown on the send key, so a legitimate player never reaches this; a breach means a modified
// client, and the line is dropped - with a chat_rejected notice back to the speaker, because a
// refusal a player cannot see is a rule that fails invisibly. These live in the header rather than
// beside the other tick tunables because a fresh session starts with a full bucket.
inline constexpr double chat_rate_period_seconds = 2.0;
inline constexpr int chat_rate_burst = 3;

// Ground-item + inventory tunables, from the worldserver.json "ground_items" block (so non-technical
// edits need no rebuild). Defaults applied when a key is missing.
struct ground_item_config
{
	int per_tile_max = 12;       // max items stacked on one tile; a drop onto a full tile is rejected
	int lifetime_ms = 300000;    // a dropped item despawns this long after it lands (5 minutes)
	int owner_protect_ms = 15000; // the owner-only pickup head-start after a drop (15 seconds)
	int inventory_item_max = 50; // bag capacity: pickup is rejected at/above it (bag-located items only)
};

// The running world server: a fixed-rate tick loop that accepts the internal login <->
// world channel, validates and reserves enter-game preloads against the loaded maps, and
// expires unclaimed reservations. The client-facing game port and live player simulation
// arrive in later slices; this is the scaffolding tick (not the final tick-architecture
// decision, which design/decisions.md still defers).
class world_runtime
{
public:
	world_runtime(hb::shared::db::database& player, hb::shared::db::database& gamedata,
	              hb::shared::db::database& world, map_service& maps, creature_service& creatures,
	              item_service& items, dialogue_service& dialogue, shop_service& shops, sky_service& sky,
	              chat_log& chat, const combat_config& combat, const leveling_config& leveling,
	              const ground_item_config& ground, std::uint16_t interserver_port,
	              std::uint16_t game_port, std::size_t max_players);

	// Runs until run_seconds elapses (0 = run forever). Returns 0 on a clean exit, 1 if a
	// listener could not be opened.
	[[nodiscard]] int run(double run_seconds);

	// Validates and reserves a preload (also reachable directly for the self-test). now is
	// the current monotonic loop time in seconds.
	[[nodiscard]] hb::shared::net::preload_response handle_preload(
		const hb::shared::net::preload_request& request, double now);

private:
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
		double last_move_seconds = 0.0;   // monotonic time of the last accepted step (anti-speedhack floor)
		double settled_at_seconds = 0.0;  // time the player's current step finishes sliding onto its tile;
		                                  // creatures only strike a target that is fully settled (not gliding)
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
		// per-effect use cooldown: effect_id -> the earliest UTC epoch ms it may fire again. The cooldown is a
		// property of the EFFECT (item_effects.cooldown_ms), so all items running the same effect share one gate.
		std::unordered_map<int, std::int64_t> effect_cooldown_until;
		// live NPC conversation (design/plans/npc-dialogue.md) - transient, NEVER persisted: the creature guid
		// the player is talking to (0 = none) and where the conversation stands (0 = the offering menu, else
		// the current talk node id). One conversation at a time; auto-ended by movement out of range, combat,
		// a warp, the NPC dying, or disconnect.
		std::uint32_t talk_npc_guid = 0;
		std::uint32_t talk_node_id = 0;
		// the shop the interaction has open (design/plans/shop-dialog.md; 0 = none). Lives INSIDE the NPC
		// interaction: opened from a Shop offering on talk_npc_guid, cleared whenever the interaction ends
		// (leave, range break, combat, warp, NPC death, disconnect) - so every shop action is implicitly
		// range-guarded by the same rules a conversation is.
		std::uint32_t shop_id = 0;
		// chat rate limiting (design/plans/completed/chat_system.md), NEVER persisted: the tokens this player holds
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
	};

	// A live item lying on a world tile (gamedata.db ground_items). A tile holds a stack ordered by z; the
	// top (highest z) is the only one rendered and the only one a pickup takes. owner_id is the owning
	// character id (0 = free-for-all); before owner_protect_until only the owner may pick it up.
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
		int current_durability = -1;   // the dropped instance's wear, restored on pickup (-1 = full/unknown)
		std::int64_t owner_id = 0;            // owning character id (0 = free-for-all)
		std::int64_t dropped_at = 0;          // UTC epoch ms
		std::int64_t despawn_at = 0;          // UTC epoch ms (dropped_at + lifetime)
		std::int64_t owner_protect_until = 0; // UTC epoch ms; before it, only owner_id may pick up
	};

	void accept_peers();
	void service_peers(double now);
	void dispatch_peer(hb::shared::net::connection& peer, const hb::shared::net::message& received,
	                   double now);

	void accept_clients();
	void service_clients(double now);
	[[nodiscard]] hb::shared::net::world_enter_response handle_world_enter(
		client_session& session, const hb::shared::net::world_enter_request& request);
	// Validates a client's one-tile step against the authoritative state (origin match, adjacency,
	// standable destination, not occupied by another entity, anti-speedhack floor) and queues a confirm
	// or a snap-back reject. now is the current monotonic loop time in seconds.
	void handle_move(client_session& session, const hb::shared::net::move_request& request, double now);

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
	// Warp a player onto a teleport: resolve the destination (-1,-1 -> dest map initial point), drop the
	// player from the old map's observers, switch map + snap, reset the interest sets, tell the client to
	// load the new map, re-stream the new AOI, and persist. No-op (logged) if the destination is invalid.
	// Warp a player to a teleport destination (snap + re-stream + persist). Returns false when the destination
	// cannot resolve (the warp is aborted and nothing changes); revive_player relies on this to stay dead.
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
	                                std::int64_t now);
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
	// effect, consume one usage, and re-send the inventory.
	void handle_use_item(client_session& session, const hb::shared::net::use_item_request& request);
	// Run one item's use-effect on the user (dispatch on effect_id): heal rolls [value1, value2] into HP and
	// streams the new HP. Effects that change other state add their own cases here.
	void apply_item_effect(client_session& session, const item_definition& def);
	// Stream the player's private stamina + hunger pools to their own client (vitals_update). HP has its own
	// entity_hp channel; SP/hunger have no other incremental push, so running (spends SP) and eating (restores
	// hunger) call this after mutating the pools.
	void send_player_vitals(client_session& session);
	// Spend one activation of an owned item: bump the per-instance usage_count and, once it reaches max_usage,
	// destroy one unit (a stack loses one; the last unit's row + inventory entry are removed). Persists to db.
	void consume_item_usage(client_session& session, hb::shared::net::inventory_item& item,
	                        const item_definition& def, std::int64_t now);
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

	// --- the criminal brand (design/combat_design.md section 1 + Resolved fork 1) ---
	// Record that `aggressor` has just damaged `victim`, opening (or refreshing) the mutual-combat window
	// that lets the victim hit back without a brand. Suppressed when the striker is ITSELF retaliating
	// inside a live mark, which is what keeps the exemption one-sided: if both sides earned a mark, the
	// player who threw the first punch would be exempt too and "first attacker is the criminal" would mean
	// nothing.
	void note_pvp_aggression(client_session& victim, client_session& aggressor, double now);
	// Whether `subject` currently holds a live mark naming `aggressor_id` - i.e. that player struck them
	// first and the window has not closed. Drops expired marks as it walks the list.
	[[nodiscard]] bool is_retaliating_against(client_session& subject, std::uint32_t aggressor_id, double now);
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
	// Remove every ground item whose despawn_at has passed (a per-tick sweep, independent per item): delete
	// its row and broadcast its vanish to observers who knew it.
	void despawn_ground_items();
	// Send the player a brief action-rejection reason (drop onto a full tile, pickup with a full bag, ...).
	void send_action_notice(client_session& session, hb::shared::net::notice_code code);
	// Build the appeared-message for a ground item (the one place the wire shape is filled, shared by the
	// AOI stream and a fresh drop).
	[[nodiscard]] hb::shared::net::ground_item_appeared make_ground_item_appeared(const ground_item& item) const;
	// Tell every observer that already knows this item that it vanished, and forget it from their sets.
	void broadcast_ground_item_vanished(std::uint32_t instance_id);
	// Count the bag-located item ROWS a session owns (drives the pickup panel-slot fan-out; equipped/storage
	// excluded). NOT the cap metric - a stack is one row here regardless of quantity.
	[[nodiscard]] int bag_item_count(const client_session& session) const;
	// The bag's cap LOAD: the total carried item quantity (stacks count in full), currency (gold) excluded.
	// This is what the pickup cap (inventory_item_max) is measured against.
	[[nodiscard]] int bag_item_load(const client_session& session) const;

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
	// Tick one passive-regen pool for a session: on a randomized interval (shortened by the primary + secondary
	// regen stats), restore a rolled amount (scaled up by the primary stat). Advances last/next timers; returns
	// true when the pool actually gained this call (so the caller streams the change). secondary_stat < 0 = none.
	[[nodiscard]] bool regen_pool(double now, int& current, int max, const regen_config& cfg, double& last,
	                              double& next, int primary_stat, int secondary_stat);
	// Normalizes a stat onto 0..1 from the base floor (character_stat_base) to the per-stat cap - the shared
	// ramp behind STR melee damage scaling and pool regen. At/below the floor -> 0, at/above the cap -> 1.
	[[nodiscard]] double stat_ramp(int stat) const;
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
	// The live creature with this object id (== its guid), or nullptr.
	[[nodiscard]] npc* find_npc(std::uint32_t object_id);

	// --- combat (melee core) ---
	// Resolve a player's melee attack against a creature OR another player: validate the target (live,
	// vulnerable, on this map, within reach), the attacker's cooldown and the PvP permission gates, roll
	// hand damage minus the target's defense (min 1), apply it, broadcast the swing to every observer that
	// can see either party, and kill the target when it drops to 0. now is the loop time in seconds.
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
	// A creature strikes its acquired target (the adjacent player): roll its damage, apply to the player's
	// hp, broadcast the swing, push the new hp to the player's bar, and kill the player at 0 hp.
	void creature_attack(npc& subject, client_session& target, double now);
	// A creature strikes another creature (a guard hitting a monster): roll damage minus the victim's
	// defense, apply it, broadcast the swing, let the victim retaliate, and kill it at 0 hp.
	void creature_attack_creature(npc& subject, npc& victim, double now);
	// Broadcast an attack_event to every entered client that already knows the ATTACKER or the TARGET (plus
	// those two themselves - neither appears in its own known_ids). A union of two streamed sets, NOT a
	// geometric test: the old geometry could address an observer within range of the target tile but not of
	// the attacker, handing it an event naming an entity it had never been told about.
	void broadcast_attack(const hb::shared::net::attack_event& event);
	// Mark a creature dead at `now`: clear its AI/path and stamp dead_since so the dying linger can elapse
	// before reap_dead_creatures retires it. The dying animation itself is driven on clients by the killed
	// flag of the attack_event that dropped it.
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
	// animation on observers; the caller has already pushed the player's hp bar to 0.
	void kill_player(client_session& session, double now);
	// The home-town destination a revive sends a player to: the faction-home map's initial spawn point
	// (Aresden -> 'aresden', Elvine -> 'elvine', traveler/other -> the starting map), falling back to the
	// starting map when the home map is not loaded. Used by revive_player and by the dead-state save.
	[[nodiscard]] map_teleport revive_destination(const client_session& session) const;
	// Revive a dead player: clear the dead flag, restore full hp, and warp to revive_destination (the faction-
	// home town spawn), snapping + re-streaming there and refreshing the hp bar. Reuses the warp path.
	void revive_player(client_session& session, double now);
	// Recall a LIVE player to a random spawn point of their faction-home town (debug convenience, Escape). Reuses
	// the warp path; hp/death are untouched. A no-op message for a dead player (they must revive first).
	void recall_player(client_session& session);
#ifdef DEF_CLAUDE_TESTING
	// DEBUG (debug_kill_request): kill the requesting player on demand, because otherwise nothing gated on
	// player death can be reached at all - the dead chat gate, the revive flow, corpse rendering for
	// observers and the death UI all need a corpse, and the only way to make one is a creature's lethal blow
	// several maps from the town spawn. This is NOT a second death routine: it zeroes hp, emits the ordinary
	// attack_event (killed = 1) and the entity_hp push a lethal blow sends, then calls kill_player - so the
	// resulting state is indistinguishable from a real death, which is the whole value of the hook. Caller
	// gates it: entered sessions only, and never one already dead. Debug builds only.
	void handle_debug_kill(client_session& session, double now);
#endif
	// Retire creatures whose dying linger has elapsed: tell every observer that knows them they vanished and
	// erase them from the live population. (Respawn on the spawn timer is a later slice.)
	void reap_dead_creatures(double now);

	// --- NPC dialogue (design/plans/npc-dialogue.md) ---
	// Open an interaction: validate the target (a live, interactable creature on this map, relationship
	// not enemy, within npc_interaction_range_tiles), roll a greeting, set the session's conversation to
	// the offering menu, and reply npc_interact_open. Invalid requests are dropped silently (like combat).
	void handle_npc_interact(client_session& session, const hb::shared::net::npc_interact_request& request);
	// The player picked an offering button: only `talk` acts this slice (enter the tree at ref_id and
	// reply npc_talk_state); shop offerings arrive as shop_open_request instead (the client routes by
	// kind); quest rows are accepted-but-inert until their slices land.
	void handle_npc_offering(client_session& session, const hb::shared::net::npc_offering_request& request);
	// The player picked a choice in the current node: branch -> move to next_node_id + npc_talk_state;
	// close -> end the conversation.
	void handle_npc_choice(client_session& session, const hb::shared::net::npc_choice_request& request);
	// End the session's conversation (if any): clear the state - an open shop included - and, when notify
	// is true, tell the client (npc_interact_end). notify=false only when the client is already gone.
	void end_npc_interaction(client_session& session, bool notify);
	// Force-end every session's conversation with this creature (it died/despawned).
	void end_npc_interactions_with(std::uint32_t npc_guid);
	// Whether the session still stands within conversation range of its NPC; called after each accepted
	// move so walking away ends the conversation like the plan demands.
	void enforce_npc_interaction_range(client_session& session);

	// --- shops (design/plans/shop-dialog.md) ---
	// The player picked a Shop offering inside an open interaction: validate exactly like a talk offering
	// (same NPC, offering owned by it, kind shop), resolve ref_id -> the shop, and reply shop_open with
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

	// --- gold + inventory mutation helpers (shared by the shop handlers) ---
	// The gold the character carries (the summed quantity of every currency stack in the bag).
	[[nodiscard]] std::int64_t player_gold(const client_session& session) const;
	// Remove `amount` gold from the character's bag stacks (largest first). False (and untouched) when
	// the character cannot cover it.
	bool spend_gold(client_session& session, std::int64_t amount);
	// Add `amount` gold to the character's bag (merged into an existing stack, or minted).
	void grant_gold(client_session& session, std::int64_t amount);
	// Grant `quantity` of a definition into the bag at `durability` (merge stackables, mint the rest),
	// fanning fresh rows around the bag centre like a pickup. Returns the count actually granted (0 when
	// a mint failed); a partial grant still returns the landed count (the paid-for goods that fit are
	// kept, and the caller charges for exactly that many).
	int grant_item(client_session& session, const item_definition& def, int quantity, int durability);

	// --- durability (design/plans/shop-dialog.md, phase 2a) ---
	// Wear one point off the attacker's equipped weapon after a landed hit (no-op bare-handed or on an
	// indestructible weapon). Breaking it (0) auto-unequips it.
	void apply_weapon_wear(client_session& session);
	// Wear one point off ONE random worn destructible piece after the player takes a hit.
	void apply_armor_wear(client_session& session);
	// Shared wear core: decrement by `amount`, persist, and - at 0 - break the item (auto-unequip +
	// notice + snapshot + observer re-skin).
	void wear_item(client_session& session, hb::shared::net::inventory_item& item, int amount);

	// --- chat (design/plans/completed/chat_system.md) ---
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
	// Refill this player's chat bucket for the elapsed time and take one token. False when the bucket is
	// empty, which is the rate-limit breach - the caller drops the line.
	[[nodiscard]] bool take_chat_token(client_session& session, double now);
	// Record one line in the moderation log (design/plans/completed/chat_system.md phase 8) - EVERY line, accepted
	// or refused, because a spam or abuse investigation wants to see what was throttled. `channel` is the
	// raw wire byte (so an unknown value is recorded as such) and `text` is RAW, exactly as it arrived.
	// recipients is 0 for a rejection. Buffered, never fsync'd, and its failure never affects delivery.
	void log_chat_line(const client_session& session, std::uint8_t channel, std::string_view text,
	                   chat_reject_reason reason, int recipients);

	[[nodiscard]] std::size_t population() const;

	// Force-push driver (design/plans/partial/cache-system.md, phase 4): re-read the world-enter cache resources from
	// world.db, and if any hash changed since the last check, push the fresh bytes (cache_update) to every
	// connected client so a live data edit (e.g. an item localization) applies without a relogin. Paced by
	// cache_recheck_interval_seconds. Chosen over a server console command because the dev servers run
	// headless under the supervisor (no interactive console).
	void recheck_cache(double now);

	hb::shared::db::database& m_player;
	hb::shared::db::database& m_gamedata; // live runtime state: the persisted creature population
	hb::shared::db::database& m_world;    // static authoring db (map/creature/item defs + the localization cache)
	hb::shared::net::cache_service m_cache; // world-enter cache authority (loc_item/effect/map/creature)
	map_service& m_maps;
	creature_service& m_creatures; // static creature templates + spawn definitions
	item_service& m_items;         // static base item definitions (resolves item_id -> display_id at entry)
	dialogue_service& m_dialogue;  // static NPC dialogue definitions (offerings / greetings / talk tree)
	shop_service& m_shops;         // static shop definitions (capability flags + buyable listings)
	sky_service& m_sky;            // the server-owned day-night clock + per-map weather simulation
	chat_log& m_chat_log;          // the JSONL moderation record; never read by the game, never sent to a player
	combat_config m_combat;        // tunable HP/MP/SP pool formulas, hand damage, regen, caps
	leveling_config m_leveling;    // the exp-curve shape + the curve/reward multipliers
	ground_item_config m_ground;   // ground-item + inventory tunables (per-tile cap, lifetime, owner window, cap)
	level_table m_levels;          // the per-level requirement table, built from m_leveling at construction
	pending_entries m_pending;
	std::uint16_t m_interserver_port;
	std::uint16_t m_game_port;
	std::size_t m_max_players;
	std::uint32_t m_next_object_id = 1; // 0 = no object (players count up from 1)
	std::uint32_t m_next_creature_guid = creature_guid_base; // durable creature ids (own range)
	std::uint32_t m_next_ground_item_id = ground_item_id_base; // durable ground-item ids (own range)
	double m_last_despawn_seconds = 0.0; // monotonic time of the last ground-item despawn sweep
	double m_last_world_save_seconds = 0.0; // monotonic time of the last periodic world save
	double m_last_respawn_seconds = 0.0;    // monotonic time of the last respawn refill pass
	double m_last_sim_seconds = 0.0;        // monotonic time of the last simulation step (gated to tick_interval)
	double m_last_cache_recheck_seconds = 0.0; // monotonic time of the last cache data re-hash (force-push)
	double m_last_clock_push_seconds = 0.0;    // monotonic time of the last world_clock broadcast
	// per-spawn respawn countdown: spawn_id -> earliest time its next instance may roll (set when the spawn
	// is first noticed under its limit; absent = at limit / not counting down).
	std::unordered_map<int, double> m_spawn_respawn_time;
	hb::shared::util::rng m_roll; // the one creature rng: stat rolls, spawn tiles, wander goals + stays

	hb::shared::net::tcp_listener m_interserver_listener;
	std::vector<hb::shared::net::connection> m_peers;
	hb::shared::net::tcp_listener m_game_listener;
	std::vector<client_session> m_clients;
	std::vector<npc> m_npcs;
	std::vector<ground_item> m_ground_items; // live items lying on the world's tiles (gamedata.ground_items)
};

} // namespace hb::server
