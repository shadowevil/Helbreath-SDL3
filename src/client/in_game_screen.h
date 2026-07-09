#pragma once

#include "ambient_director.h"
#include "camera.h"
#include "creature_hitmask.h"
#include "dialog.h"
#include "entity_renderer.h" // equipped_visual (the worn-piece unit build_worn yields)
#include "graphics_settings.h"
#include "inventory_dialog.h"
#include "inventory_panel.h" // panel_item (the shared item-surface unit) + the static item tooltip
#include "fireflies.h"
#include "light_emitters.h"
#include "map_environment.h"
#include "npc_dialogue_bar.h"
#include "weather.h"
#include "minimap.h"
#include "portrait.h"
#include "screen.h"
#include "light_source.h"
#include "shadow.h"
#include "tile_atlas.h"
#include "tile_variant.h"
#include "world_connection.h"

#include "shared/game/dialogue.h" // offering_kind (the talk-vs-shop offering click routing)
#include "shared/game/holiday.h"
#include "shared/game/map_file.h"
#include "shared/game/pathfinding.h"
#include "shared/game/player.h"
#include "shared/util/claude_testing.h"

#include <span>
#include <vector>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace hb::client
{

// A static map object placement: a stable display_id (into objects.pak / the object registry) at a
// tile. Server-owned - the client only ever receives these through the object_appeared stream; it
// never loads placements from files.
struct map_object
{
	std::uint16_t display_id = 0;
	int tile_x = 0;
	int tile_y = 0;
};

// A ground item the server streams into our interest area: an item lying on a tile, waiting to be picked
// up. A tile holds a stack ordered by z; only the TOP (highest z) item per tile is drawn and picked up.
// owner_id is the owning OBJECT id (matches the local player's id; 0 = free-for-all); before
// owner_protect_until (server epoch ms) a non-owner sees the icon faded. item_name is the INTERNAL name
// (title-cased for the Alt label; the cache localizes it later).
struct ground_item
{
	std::uint16_t display_id = 0;
	int tile_x = 0;
	int tile_y = 0;
	int z = 0;                              // per-tile stack layer; the client renders/picks only the top
	std::uint32_t item_id = 0;             // gameplay definition id (future cache key)
	std::uint32_t owner_id = 0;            // owning object id (0 = nobody / free-for-all)
	std::uint64_t owner_protect_until = 0; // server epoch ms; before it, non-owners see the icon faded
	std::uint32_t quantity = 1;            // u32 to match the wire (gold stacks reach millions)
	std::string item_name;                 // internal name (title-cased for the Alt label)
};

// A remote entity the server streams into our interest area - a player OR a creature/npc - stored
// polymorphically so the correct shared subclass drives its animation clock. is_creature selects the
// renderer (creature_renderer vs player_renderer): display_id alone cannot, since display_id 0 is both
// a real creature (slime) and the default for a player.
struct remote_entity
{
	std::unique_ptr<hb::shared::game::entity> sim; // the shared simulation entity (player or creature)
	std::string display_name;     // players: the streamed character name (its nameplate). Empty for creatures -
	                              // they resolve their localized name from creature_id via the creatures cache.
	std::uint16_t creature_id = 0; // creatures: the world.db template id (0 for players); keys the creatures
	                               // cache to the correct localized name, disambiguating shared art (guards).
	bool is_creature = false;
	// the player's worn equipment overlay (display_id + slot per piece) - the per-entity cache the user
	// described: seeded by entity_appeared, overridden by entity_equipment_updated, dropped when it vanishes.
	std::vector<panel_item> worn;
	bool dead = false;            // a creature that took its killing blow (playing the dying animation)
	double fade_elapsed = -1.0;   // corpse fade-out clock: < 0 = not fading; >= 0 counts up once the server
	                              // retires the corpse (entity_vanished), driving alpha 1 -> 0 then removal
};

// The minimal in-world screen. It opens a persistent connection to the world server,
// claims the single-use enter-game ticket (world_enter), and renders the spawned character
// standing at its spawn tile with a small map/position label. The character is a real
// shared entity drawn through entity_renderer (the same compositor the game uses on the
// map), NOT a UI doll - so nothing here is throwaway. Full map-tile rendering, movement,
// other entities, and the camera are later slices; this proves the hand-off lands a real
// player in the world.
class in_game_screen final : public screen
{
public:
	in_game_screen(screen_context& context, std::string world_host, std::uint16_t world_port,
	               std::string ticket, std::string character);

#ifdef DEF_CLAUDE_TESTING
	// Server-less client-side entry for rendering / perf tests: drops straight into <map_name> with no
	// world connection, at (spawn_x, spawn_y) or the map center when either is < 0. mode: "observer" =
	// debug whole-map overview (every tile), "full" / "2x2" / "1chunk" = that minimap zoom mode,
	// "" = the default (2x2).
	struct local_test
	{
		std::string map_name;
		std::string mode;
		int spawn_x = -1;
		int spawn_y = -1;
			hb::shared::game::holiday season = hb::shared::game::holiday::none; // verify a holiday overlay
	};
	in_game_screen(screen_context& context, local_test test);
#endif

	// leaving the world clears the positional-audio listener (menus play world sounds flat)
	~in_game_screen() override;

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void poll_network() override; // per-frame: send the latency probe + pump/dispatch the world socket
	void render(renderer& target) override;
	[[nodiscard]] bool fills_ui() const override { return true; } // the in-game UI fills the window (edge-anchored)
	// Relationship-aware cursor frame: hourglass while warping, sword over an attackable creature, friendly/
	// actionable over an ally or keeper, the animated grab hand over a ground item, else the default pointer.
	[[nodiscard]] int cursor_frame() const override;
	// The grab-hand frames are centre-anchored (their two sizes differ, so top-left anchoring would jump); the
	// other frames keep the pointer's top-left tip anchor.
	[[nodiscard]] bool cursor_centered() const override;

private:
	// True when the cursor's tile holds a ground item - drives the animated grab-hand cursor.
	[[nodiscard]] bool is_hovering_ground_item() const;
	enum class phase : std::uint8_t
	{
		connecting,
		entered,
		failed,
	};

	void apply_spawn(const hb::shared::net::world_enter_response& spawn);
	// The current map's localized display name from the content cache (key 'map.<internal>.name'), or the raw
	// internal identifier (m_map_name) until the cache delivers it. Resolved on demand so a live cache push
	// re-localizes the HUD/character-sheet/bigmap labels on the next frame (design/plans/cache-system.md).
	[[nodiscard]] std::string localized_map_name() const;
	// Entry could not complete (connect failed, denied, or the link dropped before spawn): mark the screen
	// failed and switch the still-open "entering" popup to the failure notice (Escape then returns to menu).
	void mark_enter_failed();
	// The server teleported the player to another map: snap the player to the destination, drop all
	// old-map world state (remote entities, objects, teleport tiles, predicted movement), and load the
	// new map. Mirrors the entry reset in apply_spawn; the player's object id is unchanged.
	void apply_warp(const hb::shared::net::world_warp& warp);
	// A warp arrived: start the teleport fade (fade to black, switch maps at full black via apply_warp,
	// fade back in - all within ~0.5s, input locked throughout). Drives m_warp_fade; the actual map
	// switch runs at the fade-out midpoint so the swap is hidden behind black.
	void begin_warp(const hb::shared::net::world_warp& warp);
	void load_world_map();
	// Draws the ground tiles in a radial step outward from the player. The radius is the RENDER
	// margin, not a visible edge: it reaches past the viewport so multi-tile objects and smooth
	// scrolling are covered and the player never sees where the drawn area ends. Returns the
	// number of tiles actually drawn (for the debug perf overlay).
	std::size_t draw_map(renderer& target);
	// Loads objects.pak (the object ART) once. Object PLACEMENTS are server-owned: m_map_objects is
	// filled purely from the object_appeared stream, never from any client-side file.
	void load_map_objects();
	// Draws the world content in ONE depth-sorted pass: every object within the render radius plus the
	// player and the other streamed entities, all ordered by anchor tile (y first, then x) so the
	// nearest-the-camera draws on top (the original's row-major object order). Entities are interleaved
	// with objects by tile position - a character below a tree overdraws it, above it is overdrawn.
	void draw_world_sorted(renderer& target, double extra_seconds);
	// Overlays a player's worn equipment on the body (over the same foot anchor). Takes the already-resolved
	// world models (build_worn output) so the caller resolves them once and shares the list with the under pass.
	void draw_player_equipment(const hb::shared::game::entity& subject,
	                           std::span<const equipped_visual> worn, int x, int y);
	// Draws the behind-the-body equipment (a cape when facing the camera) BEFORE the body, so the body then
	// occludes it. Same worn list as draw_player_equipment; the two bracket the body draw.
	void draw_player_equipment_under(const hb::shared::game::entity& subject,
	                                 std::span<const equipped_visual> worn, int x, int y);
	// Resolves a worn-item snapshot to the world models to overlay (skips pieces with no model pak).
	std::vector<equipped_visual> build_worn(std::span<const panel_item> equipped) const;
	// Registers every dialog (id -> factory) with the manager. Called from both constructors before any
	// open(), so only these explicitly-registered windows can ever be opened. Each factory builds AND wires
	// its instance, so opening by id is the single mint+wire point.
	void register_dialogs();
	// Dialog factories: build + wire a fresh instance. The manager calls these when an id is opened.
	[[nodiscard]] std::unique_ptr<dialog> make_inventory_dialog();       // bag: drag persist + equip + unequip-drop
	[[nodiscard]] std::unique_ptr<dialog> make_character_sheet_dialog(); // equipment doll + stats; unequip wired
	[[nodiscard]] std::unique_ptr<dialog> make_stat_allocate_dialog();   // Level-Up window: stage + submit a stat batch
	[[nodiscard]] std::unique_ptr<dialog> make_minimap_dialog();         // draggable corner minimap, pointed at m_minimap
	[[nodiscard]] std::unique_ptr<dialog> make_big_map_dialog();         // near-full-screen map (M), same LOD pyramid
	// World-drop seam: the broker calls this when an item is dropped on no dialog target. It drops on the
	// player's current tile. Only fires when released over the WORLD (not over an open window). When the
	// "warn before dropping" setting is on it opens the drop-confirm modal and defers to on_drop_confirm;
	// otherwise it drops immediately via perform_drop.
	bool drop_item_on_player_tile(const drag_payload& payload);
	// The quantity a bag/equipped item holds (0 if not found) - drives the "is this a stack?" branch that opens
	// the amount picker instead of the plain confirm.
	[[nodiscard]] int item_bag_quantity(std::uint64_t guid) const;
	// Actually drop the owned item: queue a drop_item_request for `quantity` of it and optimistically update the
	// bag / equipped lists (a partial drop decrements the stack; the whole stack is removed). The server's
	// inventory_update re-send corrects a rejected drop.
	void perform_drop(std::uint64_t guid, int quantity);
	// The drop-confirm modal's result: apply "don't ask again" (turns the warn setting off + persists) and, if
	// confirmed, drop the pending item.
	void on_drop_confirm(bool confirmed, bool dont_ask_again);
	// Open + configure the amount-picker for the pending item's stack (1..count).
	void open_drop_quantity(std::uint64_t guid);
	// The amount-picker modal's result: if confirmed, drop `quantity` of the pending item.
	void on_drop_quantity(bool confirmed, int quantity);
	// The confirmation prompt for an owned item ("Drop <name>?"), or a generic prompt when the name is unknown.
	[[nodiscard]] std::string drop_confirm_message(std::uint64_t guid) const;
	std::uint64_t m_pending_drop_guid = 0; // the item awaiting the drop-confirm modal's decision (0 = none)
	// Selling a stack reuses the same picker (its own callback): open it for the pending item, then on confirm
	// send the sell request for `quantity`. A single item sells at once with no picker.
	void open_sell_quantity(std::uint64_t guid);
	void on_sell_quantity(bool confirmed, int quantity);
	std::uint64_t m_pending_sell_guid = 0; // the stacked item awaiting the sell amount-picker's decision (0 = none)
	// Draws the combat-feedback overlay (above the world): each creature's name label and the floating
	// damage numbers. Drawn crisp in the UI layer, positioned from each creature's silhouette top.
	void draw_entity_overlays(renderer& target, double extra_seconds);
	// The horizontal scale from the 640-logical world view to the (possibly wider) UI width, so world-anchored
	// overlays (nameplates, damage numbers) sit over their entity in widescreen. Identity at 4:3 / letterbox.
	[[nodiscard]] float overlay_scale() const;
	// Whether ground-item name labels are currently shown (hold mode: while Alt is held; toggle mode: latched).
	[[nodiscard]] bool ground_names_visible() const;
	// Draws the Alt-revealed name label above each in-view ground tile (top item, ellipsis if stacked).
	void draw_ground_item_labels(renderer& target);
	// Ages the floating damage numbers (rise + fade) and drops expired ones.
	void update_damage_numbers(double step_seconds);
	// Spawns a floating damage number rising from a foot world position (combat outcome / debug trigger).
	void spawn_damage_number(int amount, double foot_world_x, double foot_world_y, bool is_heal = false);
	// The topmost remote CREATURE whose pixel-perfect silhouette the cursor (logical 640x480) lands on,
	// within the hit margin, or nullptr. Used for hover + targeting.
	[[nodiscard]] const hb::shared::game::entity* creature_at_cursor(int logical_x, int logical_y);
	// Whether the player may swing at this entity right now: a hostile (relationship enemy) is always
	// attackable; a neutral or same-faction target requires Ctrl held (the force-attack); an invulnerable
	// keeper is never attackable. Drives the cursor, the click-to-attack gate, and the hold-repeat together.
	[[nodiscard]] bool attackable_target(const hb::shared::game::entity& target) const;
	void leave_to_menu();
	// The Settings System-tab session actions. revive_character: ask the server to revive the dead player at
	// their home town (the warp home clears m_player_dead). switch_character: drop the world link and return to
	// character select (stay signed in). Logout reuses leave_to_menu (back to the main menu).
	void revive_character();
	void switch_character();
	// Local death: start the dying animation, freeze input, and drop any in-flight move/attack/pickup so the
	// player holds still until revive. Idempotent (guards on m_player_dead).
	void mark_local_player_dead();

	// --- click-to-move (Phase 4) ---
	// In-bounds AND not blocked AND not water - the walkability rule the client pathfinder uses (our
	// deviation: the 1999 model let water pass). Out-of-bounds reports not walkable.
	[[nodiscard]] bool tile_walkable(int tile_x, int tile_y) const;
	// Whether another streamed entity (remote player or creature) stands on (tile_x, tile_y) - the client's
	// view of the server's tile occupancy, so the pathfinder routes around entities and never plans a step
	// onto an occupied tile. The local player is excluded (it is not in m_remote_entities).
	[[nodiscard]] bool tile_entity_occupied(int tile_x, int tile_y) const;
	// Tile under a screen point, via the camera transform (for click-to-move and hover).
	[[nodiscard]] hb::shared::game::tile_coord tile_at_screen(int screen_x, int screen_y) const;
	// Turn the player to face the tile under a screen point (shared by the right-click and right-hold
	// facing paths); a no-op when the cursor is over the player's own tile.
	void face_cursor(int screen_x, int screen_y);
	// Pathfind from the player's current tile to (tile_x, tile_y) and adopt the result; the player then
	// walks it one tile per step. Clears the path when no step is possible.
	void issue_move_to(int tile_x, int tile_y);
	// When the current step's slide completes, start the next step of the planned path (re-pathing if
	// the next tile became unwalkable). Idles when the path is exhausted.
	void advance_along_path();

	// Apply a linear camera zoom factor (quarter steps in [min,max]): re-seat the camera viewport to a
	// 640*zoom x 480*zoom world view (4:3, the original anchor scaled by zoom so the player tile stays
	// centered) and scale the render radii. The transform stays 1:1 so tiles render at native 32px (no
	// seams); only the world-view size - and thus the composite's magnify-to-window - changes. Partial
	// edge tiles are fine. Called from both ctors and the 'z' zoom-step key.
	void apply_camera_zoom(float zoom);

	// On a fresh enter, reset the session-only dev view-state + run latch in game_settings to defaults (the
	// old per-screen members reset this way each instance). The Settings Debug tab / hotkeys drive them
	// during play; the persisted performance-overlay preference is intentionally left untouched.
	void reset_session_view_state();

#ifdef DEF_CLAUDE_TESTING
	// Debug verification aid: a tile-boundary lattice plus an outline of the tile the player
	// stands on, so seamless ground can be checked for alignment. Toggled with the 'g' key.
	void draw_tile_grid(renderer& target);
	// Debug perf view: draws the WHOLE map scaled to fit the window (every tile - the worst case),
	// with a marker at the player, so the cost of drawing the whole map shows in the overlay.
	// Toggled with the 'v' key. Returns the number of tiles drawn.
	std::size_t draw_map_overview(renderer& target);
	// Top-left readout: frame rate (vsync-capped), the time spent drawing the frame (the real,
	// uncapped cost), and how many tiles were drawn.
	void draw_perf_overlay(renderer& target);
	// Debug path overlay: the planned path tiles (light green) and the tile the player is sliding into
	// (darker green). Toggled with the 'p' key. (Requested/confirmed colors arrive with networking.)
	void draw_path_debug(renderer& target);
	// Debug tile tints: teleport tiles light blue, gameobject tiles light green, non-walkable tiles
	// light red (low alpha, drawn on the ground beneath objects). Toggled with the 'h' key.
	void draw_tile_tints(renderer& target);
	// Debug world-light overlay, in-world half: the ray from the player toward the lamp's ground
	// position, its marker when in view, and the player's own shadow direction. Settings Debug tab toggle.
	void draw_light_overlay_world(renderer& target);
	// Debug world-light overlay, readout half: the fixed text block (lamp map position, height + live
	// wobble, bearing from the player, the player's shadow stretch/strength), below the perf overlay spot.
	void draw_light_overlay_readout(renderer& target);
	// Debug object-id labels: each streamed map object's display id on a dark plate at the
	// bottom-right corner of its art bounds. Settings Debug tab toggle; drawn in the crisp UI layer.
	// A middle-click while the overlay is on TARGETS the object under the cursor (outlined); with a
	// target, the cursor's ART-LOCAL pixel position (the light_emitters.json authoring convention:
	// pixels from the drawn frame's top-left) follows the mouse while it stays inside the bounds.
	void draw_object_id_labels(renderer& target);
	// The topmost streamed object whose art bounds contain the UI-logical point (draw order: greater
	// tile y, then x, wins). 0 when the point hits no object.
	[[nodiscard]] std::uint32_t object_at_cursor(int ui_x, int ui_y) const;

	// the debug overlays (grid/path/tints/overview), the free-cam, run latch, and the camera/minimap zoom now
	// live in game_settings (m_context.game), the single source of truth shared by the Settings Debug tab and
	// the keyboard shortcuts; the screen reads them each frame. m_free_cam below mirrors the APPLIED detach
	// state so the camera attach/detach side effect runs exactly once when the setting flips.
	bool m_local_test = false; // server-less perf-test entry: no real character, skip the entity draw
	bool m_local_player_visible = false; // server-less modes that DO have a real character to draw
	// scripted autowalk: steps the player in a fixed direction to verify movement state + the slide
	bool m_autowalk = false;
	hb::shared::game::direction m_autowalk_dir = hb::shared::game::direction::east;
	int m_autowalk_remaining = 0;
	// debug free-cam APPLIED state: mirrors m_context.game.debug_free_cam so the camera detach/attach side
	// effect (and the arrow-key pan gate) runs once when the setting flips ('c' key or the Debug tab)
	bool m_free_cam = false;
	// test hook (HB_AUTOMOVE env var): after a networked spawn, auto-path a short walk so the move
	// protocol can be exercised end-to-end against the real server without a human at the mouse
	bool m_auto_move_on_enter = false;
	// capture hook (HB_DAMAGE_DEMO env var): periodically spawn a damage number on every visible creature
	// so the floating-number feedback can be screenshotted without a human clicking
	bool m_damage_demo = false;
	double m_damage_demo_timer = 0.0;
	// capture hook (HB_OPEN_INVENTORY env var): auto-open the inventory window on enter, so the bag (and the
	// items the server streams into it) can be screenshotted on the networked path without a human clicking
	bool m_open_inventory_on_enter = false;
	// capture hooks: HB_OPEN_CHARSHEET auto-opens the Character window; HB_AUTO_EQUIP equips the first bag
	// item once the snapshot arrives (exercises the equip request -> server -> resnapshot round-trip).
	bool m_open_charsheet_on_enter = false;
	bool m_open_allocate_on_enter = false; // HB_OPEN_ALLOCATE: auto-open the Level-Up window for capture
	bool m_auto_equip_on_enter = false;
	bool m_auto_equip_done = false;
	// capture/round-trip hook (HB_NPC_TALK env var): after entering, approach the nearest interactable
	// NPC (known from the dialogue cache) and open the interaction without a mouse. Modes: "menu" stops
	// at the greeting + offering menu, "node" enters the talk tree and stays, "tour" drives the full
	// wire round trip (interact -> open -> offering -> node -> branch -> leave) for log verification.
	std::string m_npc_talk_demo;          // empty = hook off
	std::uint32_t m_npc_demo_target = 0;  // the streamed npc guid being approached (0 = still looking)
	int m_npc_demo_talk_states = 0;       // npc_talk_state messages seen (sequences the tour steps)
	// optional "<mode>,<seconds>" delay before the interact fires, so a capture can land at a chosen
	// beat (e.g. mid-typewriter) well after the load hitch's sim catch-up burst has settled
	double m_npc_demo_delay_seconds = 0.0;
	// shop round-trip hook (HB_SHOP=<npc_internal>[,<action>]): approach the named keeper, open the
	// interaction, press its Shop offering, then run one action against the opened shop - "open" (default,
	// just leaves the window up for capture), "buy" (first ware x1), "sell" (first sellable bag item),
	// "buyback" (first pool row), "repairall". Exercises the full wire path without a mouse.
	std::string m_shop_demo_npc;           // target creature internal name (empty = hook off)
	std::string m_shop_demo_action;        // the one action to run once the shop opens
	std::uint32_t m_shop_demo_target = 0;  // the streamed npc guid being approached (0 = still looking)
	bool m_shop_demo_acted = false;        // the action fired (runs exactly once)
	// combat hook (HB_ATTACK env var): in combat stance, keep engaging the nearest attackable creature
	// (walk in, swing on the cadence, re-acquire after a kill) - exercises the durability-wear path
	// (weapon wear per landed hit, armor wear per hit taken, the break + auto-unequip at 0) headlessly.
	bool m_auto_attack = false;
	// the object-ids overlay's middle-click target: the streamed object instance whose bounds are
	// outlined and whose art-local pixels the cursor probe reads. 0 = none; cleared when it streams out.
	std::uint32_t m_debug_target_object = 0;
	// capture hook (HB_OBJECT_IDS=probe): auto-target the object nearest the player and read its art
	// center, so the middle-click targeting flow can be screenshotted without a mouse
	bool m_object_probe_demo = false;
	double m_smoothed_render_seconds = 0.0; // exponential average of per-frame draw cost ("draw X ms")
	std::size_t m_last_tiles_drawn = 0;

	// creature spawn regions on this map, streamed from the server (creature_spawn_region) for the tile-
	// tint overlay: the home anchor tile is tinted and the spawn rectangle outlined. Server-owned, like
	// the other debug overlays; cleared on warp and refilled on the new map.
	struct spawn_region
	{
		int anchor_x = 0;
		int anchor_y = 0;
		int rect_x = 0;
		int rect_y = 0;
		int rect_w = 0;
		int rect_h = 0;
	};
	std::vector<spawn_region> m_creature_spawns;
#endif

	world_connection m_connection;
	std::string m_character;
	phase m_phase = phase::connecting;

	// camera zoom (HARD-CODED to default_camera_zoom, not a user setting): the linear zoom factor scales
	// the world view + render radii. apply_camera_zoom (both ctors + the dev 'z' key) sets all three.
	float m_camera_zoom = default_camera_zoom;
	int m_render_radius_tiles = 0;        // ground render radius in tiles (ceil(base * zoom))
	int m_object_render_radius_tiles = 0; // object render radius in tiles (ceil(base * zoom))

	// teleport fade transition. 'none' = not transitioning; 'out' = fading to black (the map switch runs
	// at the fade-out midpoint); 'in' = fading back in on the new map. Movement is locked while != none.
	enum class warp_fade : std::uint8_t { none, out, in };
	warp_fade m_warp_fade = warp_fade::none;
	double m_warp_fade_seconds = 0.0;
	hb::shared::net::world_warp m_pending_warp{}; // the warp applied at the fade-out midpoint
	// the new map's AOI streams arrive DURING the fade-out (right after the warp); buffered here so the OLD
	// map's objects stay visible until full black, then replayed through poll_network's handlers right after
	// the midpoint swap (apply_warp sets m_warp_replay_ready, which prepends this buffer to the next pump).
	std::vector<hb::shared::net::message> m_warp_aoi_buffer;
	bool m_warp_replay_ready = false; // apply_warp finished the swap: drain m_warp_aoi_buffer on the next pump

	hb::shared::game::player m_player;
	std::string m_map_name;

	hb::shared::game::map_data m_map;
	tile_atlas m_tiles;
	bool m_map_ready = false;
	// Seasonal tile re-skin: the active holiday (server-driven later; none by default, so the normal
	// ground shows) selects which overlay re-skins the building-interior tiles. The overlay is loaded
	// lazily into m_holiday_tiles when a holiday is active and reused across maps; m_loaded_holiday is
	// the one currently in memory, so it only reloads when the active holiday changes. A debug entry can
	// set the active holiday to verify a skin (see the local_test ctor).
	hb::shared::game::holiday m_active_holiday = hb::shared::game::holiday::none;
	hb::shared::game::holiday m_loaded_holiday = hb::shared::game::holiday::none;
	tile_variant m_holiday_tiles;
	// whether combat damage is permitted on the current map (false = a safe zone / building). Streamed from
	// the server (world_enter_response / world_warp); the cursor suppresses the attack sword where it (or a
	// per-tile no-damage pad, m_map.is_nodamage) forbids combat. The server is the authority that no-ops it.
	bool m_map_damage_allowed = true;

	// static map objects: the runtime art (objects.pak) + its projected shadows now live SESSION-SCOPED in
	// screen_context (m_context.object_sprites / object_shadows), preloaded once at the loading screen - so
	// entering a map / teleporting never re-decodes the (global, map-independent) objects.pak. Placements arrive
	// only from the server stream; drawn through the camera with each object's pivot + alpha, depth-split by
	// the player. The shadow style is read from the live graphics settings each draw; flat ground decals cast
	// none. load_map_objects() is a fallback that ensures the shared art is resident for boot paths that skip
	// the loading screen (debug start screens).
	// how long the on-screen "Shadows: <mode>" label stays up after the 'o' toggle (counts down to 0).
	double m_shadow_label_seconds = 0.0;
	// the player's vital pools + hunger, from the world-enter response (current updates as combat/regen
	// messages arrive). Drawn as the bottom-left bars; max_hp == 0 means "not entered yet" (skip the draw).
	struct vitals
	{
		int hp = 0;
		int max_hp = 0;
		int mp = 0;
		int max_mp = 0;
		int sp = 0;
		int max_sp = 0;
		int hunger = 0;
		int max_hunger = 0;
		// progression: experience earned INTO the current level + what the next level needs (0 at the cap,
		// which the exp bar reads as full). The server owns the curve; the bar is a pure ratio of these two.
		std::uint64_t experience = 0;
		std::uint64_t experience_next = 0;
		int level = 1;
	};
	vitals m_vitals;
	// the player's seven primary attributes + the level-up point pool + the allocation limits, all from the
	// world-enter response and kept live by stats_updated. Feeds the Character sheet's Attributes column and
	// bounds the Level-Up allocate dialog. The limits are server config (base floor, per-stat cap, points per
	// level, level cap), streamed so the client never hardcodes them.
	struct stat_state
	{
		std::array<int, 7> attributes{}; // str, vit, dex, int, mag, spi, agi
		int unspent_points = 0;
		int base = 10;
		int cap = 200;
		int points_per_level = 3;
		int max_level = 160;
		// combat-scaling inputs (server config) the Character sheet needs to show the player's potential damage
		// range: the bare-hand range used when no weapon is worn, and the STR melee bonus at max STR in basis
		// points (1000 = +100%). The sheet mirrors the server's roll * (1 + str_frac) with these.
		int hand_damage_min = 1;
		int hand_damage_max = 5;
		int str_damage_bonus_bp = 1000;
		// attack pacing + percentage-defense config (also server-streamed) the sheet's Combat view mirrors for
		// Attack Speed / DPS and the Damage Reduction %.
		int attack_swing_ms = 600;
		int defense_k = 60;
		int defense_cap_pct = 80;
	};
	stat_state m_stats;
	// the Character sheet's two stat-column category selections, persisted here (the dialog is recreated each
	// open, so it seeds from these and reports switches back). Defaults: Attributes (0) + Combat (1).
	int m_sheet_cat_left = 0;
	int m_sheet_cat_right = 1;
	// smoothed bar fill fractions (0=hp,1=mp,2=sp,3=hunger), eased toward the true value each update so a
	// hit/heal slides the bar instead of snapping. < 0 = not yet seeded (snaps to the real value on frame 1).
	double m_vital_fill[4] = {-1.0, -1.0, -1.0, -1.0};
	// this map's objects, keyed by the server's object instance id (filled by object_appeared, dropped by
	// object_vanished). Empty until the server streams objects into the player's interest area.
	std::unordered_map<std::uint32_t, map_object> m_map_objects;
	// this map's teleport tiles as packed (x<<16|y) keys, streamed server-authoritatively
	// (teleport_tile_appeared/vanished). Server-owned: the client only renders them (the debug tint).
	// Cleared on warp; the teleport DECISION is entirely server-side.
	std::unordered_set<std::uint32_t> m_teleport_tiles;

	// ground items in the interest area, keyed by the server's ground instance id (ground_item_appeared /
	// ground_item_vanished). A tile holds a stack; the client renders + picks only the top (highest z).
	// Cleared on warp like the other streamed sets.
	std::unordered_map<std::uint32_t, ground_item> m_ground_items;
	// anti-spam: a pickup may only be attempted every pickup_cooldown_seconds (the original's 200ms tail).
	double m_pickup_cooldown_seconds = 0.0;
	// hold-to-pickup: set while a press over the player's own tile is held, so update() re-triggers begin_pickup
	// at the cooldown cadence and drains a tile's stack top-down. Cleared on any mouse-button release.
	bool m_pickup_held = false;
	// set while the LEFT button is held (any world press), so update_held_left_action re-selects the action from
	// the cursor each frame. Cleared on left release.
	bool m_left_held = false;
	// Sends a pickup attempt for a ground item (the server re-resolves the authoritative top on the tile).
	void send_pickup_request(std::uint32_t ground_instance_id);
	// Whether the cursor (logical 640x480 coords) is over the player's OWN character - its sprite box or its
	// foot tile. A self-click initiates a pickup (it must NEVER fall through to a move/attack).
	[[nodiscard]] bool pointer_on_self(int logical_x, int logical_y);
	// While the left button is held, re-select the action from what is under the cursor each frame (self ->
	// pickup, enemy -> attack, ground -> move), so switching targets mid-hold switches the action. Only flips
	// the mode flags; the per-mode update blocks do the throttled work.
	void update_held_left_action();
	// Right-button held: like update_held_left_action but ACTION-ONLY - never moves. On an enemy it is a
	// stationary attack, on self a pickup, on open ground it just faces the cursor. Non-sticky (drops the attack
	// when the cursor leaves the target).
	void update_held_right_action();
	// Shared prologue for both held-action handlers: classifies the held cursor (self / attackable enemy /
	// neither) into the three out-params and enforces non-sticky targeting (drops the engaged attack once the
	// cursor leaves it). Returns false when the player is dead, in which case the caller takes no held action.
	bool resolve_held_cursor(bool& on_self, bool& on_enemy, const hb::shared::game::entity*& enemy);
	// Plays the pickup animation + a short tail (gated by the cooldown / not mid-action) and, if a ground
	// item sits on the player's tile, requests the TOP one. Called by a left/right/held click on the player.
	void begin_pickup();
	// The opacity for a ground item: full for the owner / an unowned item / once the protection window has
	// elapsed; faded for a non-owner during the window (the live-clock fade lifts itself at expiry).
	[[nodiscard]] std::uint8_t ground_item_alpha(const ground_item& item) const;
	// The client's best estimate of the server clock in epoch ms (the last sync extrapolated by local steady
	// time), or 0 if the clock has not synced yet. Used for the owner-window fade.
	[[nodiscard]] std::uint64_t server_now_ms() const;
	// Show a brief on-screen reason an action was rejected (drop onto a full tile, full bag, ...). Maps the
	// wire code to a lang.json line and holds it for a few seconds.
	void show_notice(hb::shared::net::notice_code code);
	std::string m_notice_text;       // the current action-rejection notice (empty = none shown)
	double m_notice_seconds = 0.0;   // remaining display time for m_notice_text
	double m_grab_anim_timer = 0.0;  // grab-hand cursor animation clock (wraps every two frame intervals)
	bool m_ground_names_toggled = false;  // toggle-mode latch for Alt-revealed ground-item labels
	bool m_prev_alt_down = false;         // previous-frame Alt state, for toggle-mode edge detection
	bool m_alt_click_since_press = false; // a mouse click happened during this Alt hold (so it was Alt+click,
	                                      // e.g. a crit-attack, not a clean tap - suppresses the label toggle)

	// click-to-move: the remaining planned steps (excludes the tile the player is on), the index of the
	// next one to step into, and the standing destination (kept so a held mouse can re-path toward the
	// cursor). m_mouse_held drives that ~1s re-path; the facing timer throttles right-click turning.
	std::vector<hb::shared::game::tile_coord> m_path;
	std::size_t m_path_index = 0;
	hb::shared::game::tile_coord m_move_goal{};
	bool m_has_move_goal = false;
	bool m_mouse_held = false;
	bool m_right_held = false;
	int m_hud_pressed_action = -1; // action-grid cell held down by the mouse (placeholder feedback), or -1
	// a slow brightness breathe for the action-bar Character button while stat points are unspent (mirrors the
	// sheet's Level-Up pulse). m_hud_pulse rides 0..1 off the accumulating phase, driven in update().
	double m_hud_pulse_phase = 0.0;
	double m_hud_pulse = 0.0;
	// client-side cooldown so the Escape recall cannot be spammed (counts down in update()); a press is ignored
	// while > 0.
	double m_recall_cooldown_seconds = 0.0;
	dialog_manager m_dialogs;       // in-game dialog windows (Settings, Character, and the inventory)
	portrait_compositor m_portrait; // the character head portrait drawn inside the HUD portrait ring
	// the player's bag contents, fed to the open inventory window each frame. Replaced wholesale from each
	// inventory_update snapshot split by location: bag items free-float on the inventory window; equipped
	// items drive the character-sheet doll + slots. Both rebuilt wholesale on each snapshot.
	std::vector<panel_item> m_owned_items;
	std::vector<panel_item> m_equipped_items;
	// running: effective run = holding shift (m_context.shift_down) OR the latched toggle (Ctrl+R, stored in
	// m_context.game.run_toggle). Read only when a step STARTS (at a tile boundary), so it never flips mid-slide.
	double m_repath_timer_seconds = 0.0;
	double m_facing_timer_seconds = 0.0;

	// server-authoritative movement (only when connected to a world server; the local test moves with
	// pure prediction). Each predicted step is reported with a sequence number; the server confirms or
	// rejects. m_unconfirmed_moves caps how far prediction may run ahead of the server (the in-flight
	// window) so a stalled server cannot let the client desync arbitrarily far.
	bool m_networked = false;
	std::uint16_t m_move_sequence = 0;
	int m_unconfirmed_moves = 0;

	// other entities the server streams into our interest area, keyed by server object id. Players and
	// creatures/npcs alike, advanced by the same move-state machine as the local player so they slide
	// between tiles exactly as smoothly. The server decides membership (interest-locked). Built via
	// make_entity (creatures) or directly (players); see remote_entity for why the kind is stored.
	std::unordered_map<std::uint32_t, remote_entity> m_remote_entities;
	// Reports a predicted one-tile step to the server and counts it as in-flight.
	void send_move_request(int from_x, int from_y, int to_x, int to_y,
	                       hb::shared::game::direction step_dir, bool running);
	// Sends a melee attack at target_id (the server validates reach/cooldown and resolves damage). The
	// player's swing is predicted locally; the damage number + kill come back via attack_event. attack_type
	// is 0 basic / 1 dash / 2 critical; stance is 0 peace / 1 combat (a peace basic deals zero damage).
	void send_attack_request(std::uint32_t target_id, std::uint8_t attack_type, std::uint8_t stance);
	// Persists a dragged inventory item's new panel position to the server (no-op when not networked - a
	// local test keeps the move only in memory). The client already moved it; this just makes it durable.
	void send_inventory_move(std::uint64_t guid, int pos_x, int pos_y, int pos_z);
	// Equip an owned bag item (server resolves the slot + conflicts) / take an equipped item off. No-ops when
	// not networked. The server re-sends the full inventory snapshot, which rebuilds the bag + equipped views.
	void send_equip(std::uint64_t guid);
	void send_unequip(std::uint64_t guid);
	// Use an owned consumable (double-clicked): the server runs its effect, consumes a unit, and re-sends the
	// inventory (and streams any HP change). No-op when not networked.
	void send_use_item(std::uint64_t guid);
	// Ask the server to revive the dead player at their home-town spawn (no-op when not networked).
	void send_revive_request();
	// Ask the server to recall (warp) the live player to a random town spawn - the Escape debug convenience.
	// Rate-limited by m_recall_cooldown_seconds so it cannot be spammed. No-op when not networked.
	void send_recall_request();
	// Submit a staged stat-point batch (per-stat deltas, canonical order) to the server (no-op when not
	// networked). The server validates + recomputes vitals + persists and re-sends the authoritative stats.
	void send_allocate_stats(const std::array<int, 7>& deltas);
	// Starts a swing at a target NOW: faces it, predicts the stance/type-appropriate animation (peace basic
	// -> attack_peace; otherwise the combat swing), and sends the request when networked. The caller has
	// already checked reach + that the player is settled and not mid-swing.
	void begin_attack(std::uint32_t target_id, std::uint8_t attack_type);
	// Targets a creature: picks the attack type from held modifiers (Alt = critical, Shift = dash when
	// allow_move and the target is exactly the dash distance, else basic), strikes now if in that type's
	// reach, predicts a dash lunge, or (when allow_move) walks/runs in and queues the swing. allow_move is
	// true for a left click (may path / dash) and false for a right click (a stationary attack attempt).
	void engage_target(const hb::shared::game::entity& target, bool allow_move);

	// --- NPC dialogue (design/plans/npc-dialogue.md) ---
	// Whether this streamed remote is a talkable NPC for us: a live creature with dialogue offerings in
	// the content cache and a non-hostile relationship. Drives the cursor, the click routing, and the
	// approach - the server re-validates everything on the request.
	[[nodiscard]] bool npc_interactable(const remote_entity& remote) const;
	// Click-to-talk: within conversation range -> send npc_interact_request now; farther -> path toward
	// the NPC and remember it (m_pending_interact_id), so update() fires the request on arrival - the
	// same click-to-approach shape as the queued attack.
	void begin_npc_interact(const hb::shared::game::entity& target);
	// id-only request senders (no-ops when not networked, like every other send_*)
	void send_npc_interact_request(std::uint32_t npc_guid);
	void send_npc_offering_request(std::uint32_t npc_guid, std::uint32_t offering_id);
	void send_npc_choice_request(std::uint32_t npc_guid, std::uint32_t choice_id);
	void send_npc_leave_request(std::uint32_t npc_guid);
	// queued click-to-talk: the interactable NPC we are walking toward (0 = none); update() sends the
	// interact request once the player is settled within npc_interaction_range_tiles.
	std::uint32_t m_pending_interact_id = 0;
	// the conversation bar itself (non-modal, rides above the HUD action bar); driven by the
	// npc_interact_open / npc_talk_state / npc_interact_end handlers in poll_network
	npc_dialogue_bar m_npc_bar{m_context};

	// --- shop (design/plans/shop-dialog.md, phase 3) ---
	// The kind of one of an NPC's offerings, resolved from the dialogue cache (the bar reports only the
	// offering id; the click router needs the kind to pick talk vs shop). talk when unresolvable - the
	// server validates the real kind regardless.
	[[nodiscard]] hb::shared::game::offering_kind offering_kind_of(std::uint32_t npc_guid,
	                                                               std::uint32_t offering_id) const;
	// Builds + wires the Shop window: every handler routes to a wire sender (the SERVER performs the
	// money/item moves and answers with inventory_update / shop_state); the sell/repair resolvers read the
	// live owned/equipped items, which carry per-instance durability and the cache sell price.
	[[nodiscard]] std::unique_ptr<dialog> make_shop_dialog();
	// One shop ware / buy-back row as a display item, resolved from the items cache (raw internal name -
	// the shop surfaces localize at render exactly like the inventory tooltip).
	[[nodiscard]] panel_item make_shop_panel_item(std::uint32_t item_id, int quantity) const;
	// Re-feeds the open Shop window the stock + buy-back lists rebuilt from the last wire state (after
	// shop_open / shop_state). A no-op while no shop window is open.
	void refresh_shop_lists();
	// Recomputes the gold-on-hand and the repair-all total from the current inventory view; called on each
	// inventory snapshot (gold and wear only ever change through one).
	void refresh_shop_wallet();
	// The owned bag/equipped item with this guid, or nullptr - the sell/repair resolvers + the broken gate.
	[[nodiscard]] const panel_item* find_owned_item_by_guid(std::uint64_t guid) const;
	// wire senders (no-ops when not networked / no shop open, like every other send_*)
	void send_shop_open_request(std::uint32_t npc_guid, std::uint32_t offering_id);
	void send_shop_buy_request(std::uint32_t item_id, int quantity);
	void send_shop_sell_request(std::uint64_t guid, int quantity); // quantity 0 = the whole stack

	void send_shop_buyback_request(std::uint64_t buyback_id);
	void send_shop_repair_request(std::uint64_t guid, bool repair_all);
	std::uint32_t m_shop_npc_guid = 0; // the NPC whose shop is open (0 = none); every request carries it
	std::vector<hb::shared::net::shop_stock_row> m_shop_stock; // the open shop's wares (card index -> item_id)
	std::vector<hb::shared::net::shop_sold_row> m_shop_sold;   // the buy-back pool (card index -> buyback_id)
	int m_player_gold = 0;     // summed bag gold stacks (the shop wallet read-out + affordability tints)
	int m_repair_all_cost = 0; // summed shared repair cost over every damaged owned + equipped item

	// Snaps to the server's authoritative tile/facing after a rejected step and stops the predicted move.
	void reconcile_reject(int x, int y, std::uint8_t direction);

	// The single viewer: owns the world<->screen transform and the eased follow. It tracks the player
	// by default; the debug free-cam detaches it (see m_free_cam).
	camera m_camera;

	// The world light (the map-anchored lamp every shadow projects from). Sized to the map on load;
	// steered by the Debug-tab sliders today, a server day/night cycle later; wobble advanced in update().
	light_source m_light;
	// the current map's lighting environment (map_environments.json): indoor maps pin the light to
	// plain noon, always-night maps to the moonlit dark; cycle maps follow the clock. Set on map load.
	map_environment::map_light m_map_light = map_environment::map_light::cycle;
	// The sky: clouds + rain + lightning (weather.h), SERVER-DRIVEN - world_clock and map_weather
	// messages land in these targets and update() applies them each frame; cloud positions and drop
	// timing stay client randomness. Sheltered maps (indoor/underground per map_environments.json)
	// ignore the weather entirely. Until the first push the defaults hold (noon, clear).
	weather_system m_weather;
	double m_sky_time01 = light_default_time; // the server's world clock (t in the light model)
	double m_sky_clouds01 = 0.0;              // the server's levels for THIS map
	double m_sky_weather01 = 0.0;
	// the in-world time-of-day ambiance bed: crossfades dawn/day/night nature beds against m_sky_time01
	// each frame (separate from the front-end menu bed the sound_manager owns).
	ambient_director m_ambient;
#ifdef DEF_CLAUDE_TESTING
	// capture hooks: HB_LIGHT / HB_WEATHER pin the sky locally, overriding the server (headless
	// screenshots need a posed sky; the Debug-tab steering controls are gone - the server owns it)
	bool m_light_hook = false;
	bool m_weather_hook = false;
#endif
	// the weather's ground probe: maps a view pixel to "is there walkable ground here?" - rain
	// streaks, splashes, and lightning patches show over walkable tiles only
	[[nodiscard]] ground_probe rain_ground_probe() const;
	// the baked radial falloff for the player's night-vision pool (lazily built on the first night frame)
	std::unique_ptr<texture> m_night_glow;
	// the PREMULTIPLIED radial falloff (gradient in RGB, opaque alpha) the lamp floor pools draw with
	// the lighten/max blend, so overlapping pools merge like bubbles instead of stacking hotter
	std::unique_ptr<texture> m_pool_glow;
	// the flame clock for object-mounted lights (lamp posts): drives the organic flicker
	double m_flame_seconds = 0.0;

	// One placed object light resolved to world space for the frame's shadow pass: a multi-headed post
	// melts into ONE source (its emitters' centroid) so a caster never stacks near-identical shadows
	// from heads a few pixels apart.
	struct world_lamp
	{
		double world_x = 0.0;  // the light's ground point (beneath the emitters), world px
		double ground_y = 0.0;
		double altitude = 0.0; // emitter height above that ground point, px
		double radius_x = 0.0; // the ambient pool's reach (the widest emitter's), px
		double radius_y = 0.0;
		double strength = 0.0; // shadow opacity at the post (brightness- and night-scaled)
	};
	std::vector<world_lamp> m_world_lamps; // rebuilt each frame before the world draws

	// Static tile-mounted lights on this map (wall/torch art baked into blocking ground tiles),
	// scanned once from the tile grid on map load - tiles never move or stream.
	struct tile_lamp
	{
		const light_emitters::object_lights* lights = nullptr;
		int tile_x = 0;
		int tile_y = 0;
	};
	std::vector<tile_lamp> m_tile_lamps;

	// Firefly glow positions the world pass gathers for the light layer (screen space, per frame).
	struct firefly_glow
	{
		float x = 0.0f;
		float y = 0.0f;
		float brightness = 0.0f;
	};
	std::vector<firefly_glow> m_firefly_glows;

	// Refreshes m_world_lamps from the streamed objects + the map's tile lamps (world-space).
	void rebuild_world_lamps();

	// Draws a tree with its canopy sway: horizontal bands sheared by a height-scaled wave, the
	// trunk pinned at the base.
	void draw_swaying_tree(renderer& target, sprite& sheet, std::size_t frame_index,
	                       const hb::shared::sprite_sheet::sprite_frame& frame, float art_left, float art_top,
	                       double time, double phase);
	// Draws one firefly (its 1px trail then the head) and records its glow for the light pass.
	void draw_firefly(renderer& target, float art_left, float art_top, double tree_phase, int bug,
	                  double time, const hb::shared::sprite_sheet::sprite_frame& frame,
	                  const fireflies::spot& head);

	// The winning shadow projection at a world point: the celestial light (sun or moon) versus every
	// lamp pool the point stands in - the strongest single light casts the one shadow.
	[[nodiscard]] shadow_projection combined_projection_at(double world_x, double world_y) const;

	// Real time of the previous render(), so the camera's eased follow is framerate-independent.
	bool m_has_render_time = false;
	std::chrono::steady_clock::time_point m_last_render_time{};

	// User-facing FPS counter (driven by game_settings; separate from the DEF_CLAUDE_TESTING perf overlay).
	// Fed every frame from the frame-to-frame wall time; the 1-second value, running average, and 1% low
	// refresh once a second so the read-out stays stable.
	std::deque<double> m_fps_window;  // recent frame times, for the average + 1% low
	double m_fps_accum_seconds = 0.0; // time since the displayed values last refreshed
	int m_fps_accum_frames = 0;
	double m_fps_current = 0.0; // frames over the last refresh second
	double m_fps_average = 0.0;
	double m_fps_low = 0.0;
	void update_fps_counter(double frame_seconds);
	void draw_fps_counter(renderer& target);

	// world-server clock + latency probe: periodically pings the server for its time, matched by token to
	// measure the round-trip. Sent + read from poll_network (per frame) so the timing reflects the wire,
	// not the sim tick; m_server_time_sent_at doubles as the last-probe time that gates the re-probe.
	// The results land in client_session for the Settings System tab to read.
	std::uint32_t m_server_time_token = 0;
	std::chrono::steady_clock::time_point m_server_time_sent_at{};

	// the action-bar scale (graphics.action_bar_scale) is applied at render time about the HUD's
	// bottom-centre (the sanctioned draw-scale exception). hud_scale_rect maps a HUD rect to its scaled
	// on-screen rect; hud_local_point maps a screen point back into unscaled HUD space for hit-testing.
	// The whole HUD is one 640x82 background frame the GPU scales as a bitmap, with every bar / portrait
	// / grid drawn ON it: children must scale by the background's REAL (rounded) on-screen size, not the
	// ideal scale, or a child and the groove it sits in drift a pixel apart at reduced scale.
	struct hud_transform
	{
		int origin_x = 0; // on-screen top-left of the background's dest rect
		int origin_y = 0;
		float scale_x = 1.0f; // the background's actual per-axis scale (dest size / 640 x 82)
		float scale_y = 1.0f;
	};
	[[nodiscard]] hud_transform hud_bg_transform() const;
	// Map a HUD-local rect to its on-screen rect. The transform is frame-constant, so the render path
	// computes it ONCE and passes it to the overload; the plain wrapper recomputes it for one-off callers.
	[[nodiscard]] rect hud_scale_rect(const hud_transform& t, const rect& r) const;
	[[nodiscard]] rect hud_scale_rect(const rect& r) const;
	void hud_local_point(int screen_x, int screen_y, int& local_x, int& local_y) const;

	// how a HUD number sits within its anchor rect (chosen to reproduce each call site's exact rounding):
	// right = hug the anchor's right edge, vertically span-centred (the HP/MP value); centred = span-centred
	// on both axes ((width - text) / 2, the exp value + the map-name band); badge_centred = centred on the
	// anchor's mid-point (width / 2 - text / 2, the level medallion), whose rounding differs by up to 1px.
	enum class hud_number_align
	{
		right,
		centred,
		badge_centred
	};
	// Draw one HUD number/label (font_regular) sized so its pixel height is `px` HUD-local pixels, placed in
	// `anchor` per `align`, mapped through the frame-constant transform `t`. additive = a soft glow over the
	// bar / medallion; non-additive = a flat label with a 1px drop shadow (only the map-name band).
	void draw_hud_number(renderer& target, const hud_transform& t, const rect& anchor, hud_number_align align,
	                     std::string_view text, float px, const color& tint, bool additive) const;

	minimap m_minimap;

	// pixel-perfect creature hit-testing (cursor -> actual silhouette, with a margin) for hover +
	// targeting; lazily caches each creature kind's alpha masks. Also yields the silhouette top so name
	// labels and damage numbers anchor just above the sprite.
	creature_hitmask m_hitmask;
	// the remote creature currently under the cursor (object id; 0 = none) - a hover affordance and the
	// future click-to-attack target.
	std::uint32_t m_hovered_creature_id = 0;
	// floating combat damage numbers: each rises from a foot world position and fades over its lifetime.
	// The font (original sprite font vs default TrueType) is the live graphics setting, read each draw.
	struct damage_number
	{
		int amount = 0;
		double world_x = 0.0; // foot anchor in world pixels, fixed at spawn (the number rises from here)
		double world_y = 0.0;
		double age_seconds = 0.0;
		bool is_heal = false; // a heal (HP gain) draws green "+N" instead of the damage "-Npts"
	};
	std::vector<damage_number> m_damage_numbers;

	// (combat stance lives on the player entity: m_player.is_combat_stance() / set_combat_stance(), so the
	// stance-aware walk/rest/swing pose comes straight from the shared player model. Toggled with Tab.)

	// click-to-attack queue: a click that cannot swing immediately (out of reach, mid-slide, or mid-swing)
	// records the intended target + type here; update() fires it once the player is settled, in reach, and
	// not mid-swing - so rapid clicks chain into clean swings instead of restarting the animation. 0 = none.
	std::uint32_t m_pending_attack_id = 0;
	std::uint8_t m_pending_attack_type = 0;

	// hold-to-attack: while the left button stays down on an engaged creature, swings repeat at the swing
	// cadence (a single click = one swing; holding = a sequence). Non-zero only while the button is held on
	// a target; cleared on release, on a ground click, or when the target dies. The repeat re-launches a
	// swing each time the player is settled, in reach, and not mid-swing.
	std::uint32_t m_attack_target_id = 0;
	std::uint8_t m_attack_target_type = 0;

	// the player is "busy" for this long after launching a swing - the swing animation duration PLUS a short
	// end-of-swing recovery hold (the final frame lingers before settling to stand or the next swing), so
	// attacks read with a slight follow-through instead of snapping back instantly. Counts down in update();
	// a new swing cannot start while > 0. 0 = free to act.
	double m_swing_busy_seconds = 0.0;
	// hit-flinch: while > 0 the player is staggered by a hit - the hit animation plays and movement is
	// blocked (the server also rejects moves). Attacks are blocked via m_swing_busy_seconds (set alongside).
	double m_player_flinch_seconds = 0.0;
	// dead: killed and awaiting a player-triggered revive. The dying animation plays out (one-shot, holds its
	// final frame) and the player is immovable + cannot act until the Settings "Revive" button warps them home
	// (cleared in apply_warp). Detected from the killing attack_event, backed by an hp<=0 update.
	bool m_player_dead = false;

	// dash afterimage trail: while the player is lunging, captured poses (world position + action + frame)
	// are recorded here (oldest first) and drawn as additive copies behind the character, faint at the tail
	// and bright at the player (a rank gradient). Once the lunge ends, the trail COLLAPSES - the oldest
	// sample is dropped on a short timer, so the streak retracts into the player rather than dimming as one.
	struct ghost_sample
	{
		double world_x = 0.0;
		double world_y = 0.0;
		std::uint8_t action = 0;
		std::size_t frame = 0;
	};
	std::vector<ghost_sample> m_ghost_trail;
	double m_ghost_capture_timer = 0.0;
	double m_ghost_collapse_timer = 0.0;

	// the CRITICAL strike's reach in tiles (Chebyshev), from the world-enter response (server-authoritative).
	// Bare-hand basic attacks are always 1 tile (a constant); the critical is the only attack that reaches
	// farther, up to this. The dash is a fixed two-tile lunge (its own constant).
	int m_crit_attack_range = 2;

	// impact-synced damage numbers: an attack_event's number is not shown at the swing's START but scheduled
	// to appear when the swing's strike lands (a fraction of the attacker's attack-animation duration), so
	// the number reads as connected to the blow rather than popping at the wind-up.
	struct pending_impact
	{
		std::uint32_t target_id = 0; // whose head the number floats over (looked up at spawn time)
		int amount = 0;
		double remaining_seconds = 0.0;
	};
	std::vector<pending_impact> m_pending_impacts;
};

} // namespace hb::client
