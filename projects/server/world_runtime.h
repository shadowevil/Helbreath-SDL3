#pragma once

#include "map_service.h"
#include "npc.h"
#include "pending_entries.h"

#include "shared/db/database.h"
#include "shared/game/player.h"
#include "shared/net/connection.h"
#include "shared/net/protocol.h"
#include "shared/net/tcp_socket.h"

#include <cstdint>
#include <random>
#include <string>
#include <unordered_set>
#include <vector>

namespace hb::server
{

// The running world server: a fixed-rate tick loop that accepts the internal login <->
// world channel, validates and reserves enter-game preloads against the loaded maps, and
// expires unclaimed reservations. The client-facing game port and live player simulation
// arrive in later slices; this is the scaffolding tick (not the final tick-architecture
// decision, which docs/decisions.md still defers).
class world_runtime
{
public:
	world_runtime(hb::shared::db::database& player, map_service& maps, std::uint16_t interserver_port,
	              std::uint16_t game_port, std::size_t max_players);

	// Runs until run_seconds elapses (0 = run forever). Returns 0 on a clean exit, 1 if a
	// listener could not be opened.
	[[nodiscard]] int run(double run_seconds);

	// Validates and reserves a preload (also reachable directly for the self-test). now is
	// the current monotonic loop time in seconds.
	[[nodiscard]] hb::shared::net::preload_response handle_preload(
		const hb::shared::net::preload_request& request, double now);

private:
	// One game-port connection: a client that has connected and may or may not have claimed
	// its ticket yet. Once entered, the spawned player entity lives here.
	struct client_session
	{
		hb::shared::net::connection conn;
		bool entered = false;
		std::int64_t character_id = 0;
		std::string name;
		std::string map_name; // the map the character is on (for move validation against its tiles)
		hb::shared::game::player entity;
		double last_move_seconds = 0.0; // monotonic time of the last accepted step (anti-speedhack floor)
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
	               const hb::shared::game::entity& subject, const std::string& subject_name);
	// After mover stepped: reconcile every other player AND every npc against the mover and vice-versa.
	void broadcast_move(client_session& mover);
	// After an npc stepped: reconcile every player's view of it.
	void broadcast_npc_move(npc& subject);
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

	// --- teleportation ---
	// Whether a player may take this teleport. NO requirements yet (always true) - the single future hook
	// for per-teleport / map entry requirements.
	[[nodiscard]] bool teleport_allowed(const client_session& session, const map_teleport& teleport) const;
	// Warp a player onto a teleport: resolve the destination (-1,-1 -> dest map initial point), drop the
	// player from the old map's observers, switch map + snap, reset the interest sets, tell the client to
	// load the new map, re-stream the new AOI, and persist. No-op (logged) if the destination is invalid.
	void perform_warp(client_session& session, const map_teleport& teleport);
	// Completes any teleport whose mover has now finished sliding fully onto the tile (now >= the session's
	// teleport_resolve_seconds): allowed -> warp; rejected -> clear the lock and log once. Players only.
	void resolve_pending_teleports(double now);

	// --- persistence ---
	// Writes a session's authoritative position (map + tile + facing) back to its character_position
	// row. Called right before a player disconnects, on a periodic world-save timer, and at shutdown.
	// No-op for sessions that have not entered.
	void save_player(const client_session& session);
	// Saves every entered session's position (the periodic world save / shutdown flush).
	void save_all_players();

	// --- npc simulation ---
	void spawn_npcs();
	void tick_npcs(double now);
	// Re-evaluate one npc's behaviour state and (re)plan its path. now is the loop time in seconds.
	void decide_npc(npc& subject, const hb::shared::game::map_data& map, double now);
	// Nearest entered player on subject's map within `radius` tiles, or nullptr.
	[[nodiscard]] client_session* nearest_player(const npc& subject, int radius);
	// The entered session with this object id, or nullptr.
	[[nodiscard]] client_session* find_session(std::uint32_t object_id);

	[[nodiscard]] std::size_t population() const;

	hb::shared::db::database& m_player;
	map_service& m_maps;
	pending_entries m_pending;
	std::uint16_t m_interserver_port;
	std::uint16_t m_game_port;
	std::size_t m_max_players;
	std::uint32_t m_next_object_id = 1; // 0 = no object
	double m_last_world_save_seconds = 0.0; // monotonic time of the last periodic world save

	hb::shared::net::tcp_listener m_interserver_listener;
	std::vector<hb::shared::net::connection> m_peers;
	hb::shared::net::tcp_listener m_game_listener;
	std::vector<client_session> m_clients;
	std::vector<npc> m_npcs;
	std::mt19937 m_rng{0x6862}; // fixed seed: NPC wander is reproducible across runs (test-friendly)
};

} // namespace hb::server
