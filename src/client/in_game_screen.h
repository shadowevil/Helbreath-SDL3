#pragma once

#include "ambient_director.h"
#include "camera.h"
#include "chat_overlay.h"
#include "entity_hitmask.h"
#include "dialog.h"
#include "entity_renderer.h" // equipped_visual (the worn-piece unit build_worn yields)
#include "font_cache.h" // font_face - the floating readouts name the face they resolve their atlas from
#include "graphics_settings.h"
#include "inventory_dialog.h"
#include "inventory_panel.h" // panel_item (the shared item-surface unit) + the static item tooltip
#include "fireflies.h"
#include "map_environment.h"
#include "npc_dialogue_bar.h"
#include "weather.h"
#include "effect_player.h" // spell/combat effect playback + effect_handle (the stoppable wind-up)
#include "sound_manager.h" // voice_handle (the wind-up voice, stopped with the wind-up)
#include "spell_book_dialog.h" // spell_book_entry (the rows the screen builds from the cache + spell_learned)
#include "spell_player.h"  // the data-driven magic layer (spells composed from effect blocks)
#include "minimap.h"
#include "portrait.h"
#include "say_bubbles.h" // the overhead say lines (chat phase 5) - fed off chat_overlay::on_say
#include "screen.h"
#include "light_controller.h" // the frame's emitter list - what every light declares itself to
#include "light_field.h"      // the per-sprite sampling of the same emitters the light layer draws
#include "light_source.h"
#include "shadow.h"
#include "status_icon_bar.h" // the status icon row above the action bar (+ its hover tooltip)
#include "status_overlays.h" // the colour a status casts over the entity carrying it (spells.md 4.47)
#include "sound_bindings.h" // what plays each sound (creature/action, weapon class, named events)
#include "tile_atlas.h"
#include "tile_variant.h"
#include "world_connection.h"

#include "shared/game/dialogue.h" // offering_kind (the talk-vs-shop offering click routing)
#include "shared/game/holiday.h"
#include "shared/game/map_file.h"
#include "shared/game/pathfinding.h"
#include "shared/game/player.h"
#include "shared/game/relationship.h" // combatant_identity - what the nameplate/cursor resolve against
#include "shared/util/claude_testing.h"

#include <span>
#include <vector>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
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

	// ONE ENTITY'S STATUS BODY OVERLAY, mid-fade (spells.md 4.47, and the user's 2026-09-06 "the status
	// tints should fade in and fade out"). The tint itself is stateless - resolved from the entity's live
	// status list every frame - but a FADE is not: it is a value that has to remember where it was, and it
	// has to outlive the status it belongs to, because the ebb happens after the status is gone.
	//
	// TWO THINGS END A STATUS AND THEY REACH THE CLIENT DIFFERENTLY, so the fade-out is driven by both:
	//
	//  - it RUNS OUT. The server told us remaining_ms when it applied, so the ramp can be ANTICIPATORY -
	//    `level` follows the countdown down and reaches 0 as the status ends, rather than only starting to
	//    ebb once the expiry message lands. The countdown copy here is aged locally for exactly that, and
	//    for nothing else: it is the "display hint for a countdown ring" handle_status_effects sanctions,
	//    never a timer that decides anything. The status is still dropped by the server's word alone.
	//  - it is REMOVED EARLY - Cancellation, Cure, death, a warp. There is no warning at all, so nothing
	//    can anticipate it. The status simply LEAVES the entity's list, `target` snaps to 0, and the same
	//    fall rate carries the colour off.
	//
	// Both cases run through one line of arithmetic (`level` easing toward `target`), which is why the
	// early removal needs no special case: it is the scheduled ramp with a target that arrived early.
	struct status_overlay_fade
	{
		// The colour being painted, HELD AFTER THE STATUS IS GONE so the ebb has something to draw. Alpha 0
		// with level 0 is "this entity has never had one", which is every entity most of the time.
		color overlay{0, 0, 0, 0};
		// HOW that colour is laid on, copied from the winning record for the same reason the colour is: the
		// ebb outlives the status, so the model has to as well or a fading self-composite sheen would finish
		// as an alpha wash.
		status_tint_model model = status_tint_model::alpha;
		// THE `replace` MODEL'S SIGNED PER-CHANNEL OFFSET, at full strength - the draw scales it by
		// `overlay.a` and by `level`. Copied for the same reason everything else here is: the ebb runs after
		// the record is gone, and an offset that reverted to zero mid-fade would snap the body back.
		int offset_r = 0;
		int offset_g = 0;
		int offset_b = 0;
		// DOES THE BODY STILL CAST ITS SHADOW. Unlike everything else on this struct it does NOT ride the
		// fade: a shadow cannot be drawn 40% of the way, and cross-fading one would be a second treatment
		// nobody authored. It flips with the winning record and flips back when the fade has fully ebbed,
		// which is the same instant the rest of this struct is reset.
		bool casts_shadow = true;
		// HOW SOLID THE BODY IS at level 1 (opaque_body_alpha = untouched). The drawn alpha is interpolated
		// between opaque and this by `level`, so the translucency arrives and leaves on the colour's ramp.
		std::uint8_t body_alpha = opaque_body_alpha;
		// THE RIPPLE (status_ripple), copied from the winning record for the same reason the colour and the model
		// are: the ebb outlives the status, and a ripple dropped the instant the record went away would snap the
		// body straight while it is still dissolving back. Only the veil's fade ever carries one - the loader
		// refuses a ripple on any other model. It keeps no clock of its own: it waves on the ambient clock the
		// trees sway on, phase-spread by entity id, so nothing here has to advance it.
		status_ripple ripple;
		// THE LIGHT the winning treatment throws (status_light), copied like everything else here so it ebbs out
		// with the glow instead of going dark the instant the status leaves the list. gather_status_lights scales
		// its intensity by `level`, which is what puts the light on the colour's own ramp.
		status_light light;
		int priority = 0;                // the winning status's priority, to decide a mid-fade swap
		std::uint16_t status_id = 0;     // which status this colour came from (0 = none)
		float level = 0.0f;              // 0 = invisible, 1 = the authored alpha. Multiplies overlay.a.
		double fade_in_seconds = 0.0;    // the winning entry's authored ramps, copied so the ebb survives
		double fade_out_seconds = 0.0;   // the status leaving the list (the authored value is gone with it)
		// WHEN the winning status runs out, seeded ONCE from the packet's receipt time - an absolute deadline
		// rather than a value stepped down per frame, for the reason status_icon_bar.h sets out: the frame
		// loop caps and then DISCARDS its accumulator, so a subtracting countdown loses whole seconds across
		// a hang and a status would fade early or outlive its fade.
		std::chrono::steady_clock::time_point expires_at{};
		bool timed = false;                // false = no countdown known: hold at full until the status leaves
		std::uint32_t seeded_revision = 0; // which entity_status_effects the deadline was read from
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
		bool dead = false;            // an entity that took its killing blow (playing the dying animation)
		double fade_elapsed = -1.0;   // corpse fade-out clock: < 0 = not fading; >= 0 counts up once the server
		                              // retires the corpse (entity_vanished), driving alpha 1 -> 0 then removal
		// The last streamed entity_hp for this entity, or -1 when the server has never sent one. Recorded
		// rather than drawn: 1999 showed no bar over another character's head (damage numbers were the whole
		// feedback), so this exists for the agent journal and for whatever reads HP next, not for the HUD.
		int hp = -1;
		int max_hp = -1;
		// A SERVER-DRIVEN WIND-UP (spell_cast_begin). While > 0 this entity is casting: it plays
		// entity_action::spell_charge and the rune circle burns at its feet, for exactly the milliseconds the
		// SERVER named on that message. The client holds no wind-up length of its own to fall back on, which
		// is deliberate: only the server can know about a hasted cast. The effect is held BY HANDLE so the
		// circle ends with the caster: a cast that is interrupted, or a caster who dies, warps or leaves view,
		// must not leave one burning on empty ground (the same reason the local wind-up holds one).
		double charge_seconds_left = 0.0;
		effect_handle charge_effect = invalid_effect_handle;
		// The entity's COMPLETE current status set as of the last entity_status_effects. REPLACED WHOLE every
		// time and never merged: the message is the whole list, so an empty one means nothing is on them.
		// It is the AURA'S ONLY OWNER (.claude/design/plans/spell_rendering.md D.4): the aura is read off this list
		// every frame rather than registered anywhere, so it lives and dies with this record and warp, death
		// and leaving view need no handling of their own. Sprite tint and overhead icons are still to come.
		std::vector<hb::shared::net::active_status_entry> statuses;
		// The BODY OVERLAY that set is currently painting, and how far along its fade is (spells.md 4.47).
		// It lives on the entity for the same reason last_animation_step does - see that note: object ids are
		// recycled, so a side map keyed by one outlives its entity and a new entity inheriting a retired id
		// would inherit a half-faded tint with it. Here the fade dies with the record, exactly like the aura.
		//
		// TWO FADES, ONE PER LAYER (status_body_layer, spells.md 4.76): the winning TREATMENT, and the VEIL
		// Invisibility lays over it. Two because the layers arrive, hold and ebb on their own clocks - an
		// invisibility that breaks must dissolve back to a body that is still berserk, not blink its glow.
		// BOTH DIE WITH THIS RECORD, and that is the whole of the conceal hand-off: when the server stops
		// streaming this entity to a viewer, entity_vanished erases the record in the same pump, and every
		// status visual - treatment, veil, aura, static and light - is gathered per frame off the live map, so
		// none of them can outlive the body.
		status_overlay_fade status_fade;
		status_overlay_fade status_veil_fade;
		// Bumped on every entity_status_effects for this entity. The fade re-seeds its countdown copy from
		// the message when this moves, which is the only thing that distinguishes "the server just told us
		// 4 s remain" from "we have been counting down locally for 4 s". See status_overlay_fade.
		std::uint32_t statuses_revision = 0;
		// When that message was TAKEN DELIVERY OF, which is what the fade's deadline is measured from. The
		// revision says a fresh number arrived; this says when, and the two together are what let the fade
		// hold an absolute deadline instead of a value it has to step down every frame.
		std::chrono::steady_clock::time_point statuses_received_at{};
		// Last animation STEP the footstep watcher saw, so it can fire on a CHANGE (update_footstep_sounds).
		// It lives on the entity rather than in a side map keyed by object id: object ids are recycled by the
		// server, and a side map outlived its entity on every removal path but one - so a new entity landing
		// on a retired id inherited a stale step and missed (or spuriously fired) its first footfall.
		int last_animation_step = -1; // -1 = never observed, so the first frame seen is always a change
	};

	// ONE cursor pick, resolved once per simulation step (and once more per click, at the event's own point),
	// then read by every site that used to run its own hit test and its own filter. Four places used to
	// filter - the hover pick, the cursor frame, the held-cursor resolve and the click routing - and they had
	// already drifted apart: the hover admitted a live creature only, and the cursor frame re-checked the
	// same thing a second time, so relaxing one of them changed nothing.
	//
	// The split it encodes is the 1999 client's (working/reference/original/Client/Game.cpp:1921 captures one focus
	// record for EVERY object during the draw, players included; the command layer gates separately at
	// :31885): IDENTIFY admits every streamed entity - player or creature, living or dead - and asks nothing
	// beyond "the cursor is on its silhouette". TARGET is a second verdict over an identified pick, and it
	// alone consults kind, relationship, the no-damage zone and the force-attack latch. INTERACT is a third.
	//
	// It deliberately holds NO pointer into m_remote_entities. The map is mutated between the pick and its
	// readers (the network pump streams entities out, and update() erases finished corpse fades), so a cached
	// pointer would be a dangling one exactly when a fight is busiest. `id` costs one hash lookup to resolve
	// and cannot go stale.
	struct cursor_pick
	{
		std::uint32_t id = 0;      // 0 = nothing under the cursor (every flag below is then false)
		bool is_player = false;    // carried from remote_entity::is_creature, never re-derived
		bool dead = false;         // a corpse: still identifiable, never attackable
		bool identifiable = false; // may show a nameplate (== id != 0)
		bool attackable = false;   // may receive a swing right now (the permission verdict)
		bool interactable = false; // may open a conversation
	};

	// How the LOCAL player's own sprite compares with whatever a cursor_pick found under the same point.
	// It is the ordering a click needs, and the reason it exists is that the self test used to run FIRST:
	// pointer_on_self's box is deliberately generous (~one tile wide, body+head tall), so any entity whose
	// art merely overlapped it - a creature standing directly NORTH, its head plainly clear of ours - was
	// swallowed into a pickup and could not be clicked at all.
	struct self_pick
	{
		bool on_sprite = false;  // the point lands on our OWN pixel-perfect silhouette
		bool hides_pick = false; // ...and we are drawn OVER the picked entity, so the eye sees us there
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

#ifdef DEF_CLAUDE_TESTING
		// Agent-bridge coordinate probe: report what is under a LOGICAL point - the world tile (via
		// tile_at_screen), any attackable creature there, and the HUD hit-test - plus the player's tile and
		// stance. Lets the external harness verify coordinate translation and aim clicks. Debug builds only.
		[[nodiscard]] std::string agent_probe(int logical_x, int logical_y) override;
		// Agent-bridge identity: the character this client entered the world as, plus its world object id -
		// what get_state needs to attribute a client to a character (see screen::agent_local_identity).
		[[nodiscard]] agent_identity agent_local_identity() const override;
		// Agent-bridge testing kill: queue net::debug_kill_request and touch NOTHING else. The death that
		// follows arrives as the server's ordinary attack_event + entity_hp, which already drive
		// mark_local_player_dead - so the hook exercises the real death path instead of faking its result.
		// False when the world link cannot carry the request (local test, or not entered yet).
		[[nodiscard]] bool agent_debug_kill() override;
		// Agent-bridge status body-visual preview: latch one statuses.json record on to the local body and
		// hold it (empty name = release). It writes ONE pointer; the fade, the blend, the translucency and
		// the draw are all the shipping path, which is the point - a preview that used a second draw would
		// prove nothing about the one players see. See screen::agent_preview_status.
		[[nodiscard]] bool agent_preview_status(std::string_view internal_name) override;
		// Agent-bridge widget discovery: the open dialog windows FIRST (front to back, via dialog_manager)
		// and then this screen's own HUD - the action-grid cells and the stance toggle - so the reported
		// list is in the order handle_event resolves a click. The HUD rects are mapped out of the bar's
		// unscaled authoring space through hud_scale_rect, exactly as the draw is, so the report follows
		// the action-bar scale slider instead of assuming 100%.
		[[nodiscard]] std::vector<agent_widget> agent_widgets() override;
#endif

	private:
		// True when the cursor's tile holds a ground item - drives the animated grab-hand cursor.
		[[nodiscard]] bool is_hovering_ground_item() const;
		enum class phase : std::uint8_t
		{
			connecting,
			entered,
			failed,
			// The world link died AFTER a successful entry (any time past apply_spawn, warp included - the
			// phase does not change for a warp, so this covers mid-warp the same as ordinary play). Distinct
			// from `failed`, which is pre-spawn only (see mark_enter_failed): the popup text and the screen
			// this bails back to both differ, so the two are never folded into one value.
			disconnected,
		};

		void apply_spawn(const hb::shared::net::world_enter_response& spawn);
		// The current map's localized display name from the content cache (key 'map.<internal>.name'), or the raw
		// internal identifier (m_map_name) until the cache delivers it. Resolved on demand so a live cache push
		// re-localizes the HUD/character-sheet/bigmap labels on the next frame (.claude/design/plans/partial/cache-system.md).
		[[nodiscard]] std::string localized_map_name() const;
		// Entry could not complete (connect failed, denied, or the link dropped before spawn): marks the screen
		// failed and swaps the still-open "entering" popup to the failure notice. handle_event's phase::failed
		// gate sends Escape to switch_character(), returning the player to character select - still logged in,
		// so they can retry at once.
		void mark_enter_failed();
		// The world link dropped AFTER a successful entry (poll_network, any time past apply_spawn - including
		// mid-warp, since a warp never changes m_phase away from entered). There is nothing left worth showing
		// (the world state behind it is now unreliable), so this reuses the exact same "entering" popup
		// mark_enter_failed swaps to a notice, this time announcing the drop instead of a failed connect, and
		// freezes the world (update()/render() both gate on phase, same as the pre-spawn failure). Escape
		// bails out to the login screen (leave_to_menu) rather than character select - unlike a failed ENTRY,
		// which returns to character select, a mid-session drop leaves the session itself suspect.
		void mark_connection_lost();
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
		// One renderable: an object, an entity, a ground item, a falling rain streak, an effect or a spell
		// layer, keyed by its anchor TILE for depth. Greater tile_y (then greater tile_x) draws LAST = on top,
		// the original's row-major object order. On a tie an entity (tie = 1) draws after a same-tile object
		// (tie = 0), so a character stands in front of a ground decal on its tile; a rain streak (tie = 2)
		// draws in front of both on its impact tile. Tall objects sort by their BASE tile, so a character one
		// row below a tree correctly overdraws it.
		//
		// It lives in the header because the sorted list is now SHARED: the shadows draw from it into the
		// light buffer while the sprites draw from it into the world, and building it twice would be both
		// wasteful and a chance for the two to disagree about what is on screen.

		// THE DRAW BAND, the one key that outranks tile_y - a corpse draws behind every other renderable,
		// everywhere on screen, not merely on its own tile (user rule).
		//
		// The y-major sort assumes a sprite stands upright and occupies roughly its own tile. A corpse
		// breaks both halves of that: a sprawled body is WIDE and LOW, so its art bleeds a tile or more to
		// either side and being one row nearer the camera was enough to draw it over a standing character's
		// feet. No row-local tie-break reaches that, because the two are not on the same row - the fix has
		// to outrank the row itself.
		//
		// It is a BAND rather than a rule between entities because a sort needs a strict weak ordering:
		// with objects still interleaved with entities by row, "a corpse is behind every entity but keeps
		// its row against objects" is intransitive (corpse < entity < object < corpse) and would be
		// undefined behaviour in the sort. So the corpse plane sits under the whole sorted pass. What that
		// costs is bounded: only art that reaches SOUTH of its own anchor tile can newly cover a corpse
		// (upright art extends north), and the ground TILES are a separate earlier pass, so the body still
		// lies on the floor rather than under it.
		static constexpr int corpse_draw_band = 0; // dead entities: behind everything else in the pass
		static constexpr int live_draw_band = 1;   // everything else, ordered by tile row as before
		struct draw_item
		{
			// which plane this renderable sits in, ahead of tile_y in the sort (see the band note above)
			int draw_band = live_draw_band;
			int tile_y = 0;
			int tile_x = 0;
			int tie = 0;
			const map_object* object = nullptr;
			const hb::shared::game::entity* entity = nullptr;
			bool is_creature = false;   // entities only: pick creature_renderer vs player_renderer
			double fade_elapsed = -1.0; // entities only: >= 0 = a fading corpse, drawn at decreasing alpha
			const ground_item* ground = nullptr; // a ground item lying on a tile (tie 0, under entities)
			int streak_index = -1; // >= 0 = a falling rain streak, drawn by the weather at this index
			int effect_index = -1; // >= 0 = a live effect-preview instance (effect_player), in the air
			int spell_index = -1;  // >= 0 = a live spell projectile/impact (spell_player), in the air
			// >= 0 = ONE STATUS AURA on an entity, as an index into m_status_auras. It is a separate renderable
			// from the entity itself so it can take tie 0 - the ground/decal layer entities draw in FRONT of -
			// which is what makes the ring sit under the player instead of over them.
			int aura_index = -1;
			// Tie-break for co-located spell layers: the authored layer index, so a multi-layer impact draws
			// in the order spells.json lists it. Sort stability alone is NOT enough - a volley pushes
			// shot-major (shot0-L0, shot0-L1, shot1-L0, ...) so layers interleave by shot, and a one_per_tile
			// refresh reuses an existing slot while its siblings append, leaving the refreshed layer at an
			// older index than layers authored before it.
			int layer_order = 0;
			// WHICH LIGHT CASTS THIS ITEM'S SHADOW, and the projection that light gives it. Resolved once in
			// build_draw_items because the shadow field is now drawn once PER LIGHT SOURCE - a light's
			// shadows have to mask that light's own pool - and re-scoring every emitter against every caster
			// on each of those passes was the same answer computed a dozen times over.
			// THIS PLAYER'S RESOLVED WORN GEAR, as an index into m_worn_pool (-1 = none, and every
			// non-player renderable). Resolved ONCE in build_draw_items because three passes now want it: the
			// under-body draw, the over-body draw, and the depth stamp - which runs BEFORE the sprites, so a
			// list built inside the sprite pass could not be reached from it. Carried as an index rather than
			// a vector because a draw_item is sorted every frame and a container member would be copied on
			// every swap.
			int worn_index = -1;
			// ILLUSION'S APPEARANCE SWAP (world.db 0106 `masks_identity`): true when `entity` no longer points
			// at the streamed body at all but at a stand-in from m_disguise_pool wearing the LOCAL player's
			// look. Carried as a flag rather than inferred, because the worn-gear resolve below has to answer
			// "whose equipment" and the stand-in keeps the real entity's id - so a lookup by id would hand
			// back the gear the disguise is meant to hide.
			bool disguised = false;
			int shadow_source = celestial_shadow_source; // index into the controller's emitters, or celestial
			// strength 0 by default, which is also how "this renderable casts nothing" is carried - a ground
			// item and a rain streak never resolve a caster point, so they never get a projection
			shadow_projection shadow_cast{0.0f, 0.0f, 0.0f};
			// THE STATUS OVERLAY this entity draws, already resolved to a single colour (spells.md 4.47).
			// ALPHA 0 IS "none", which is every renderable that is not an entity and every entity carrying no
			// overlaying status. It is carried as a colour rather than an index into a pool - the pattern the
			// worn list and the auras use - because a colour IS four bytes: the pool would cost an int of
			// exactly the same width, plus an indirection, plus a container to keep alive.
			//
			// Resolved once in build_draw_items rather than at the draw, for the same reason worn_index is:
			// resolving it means a cache lookup per status per entity, and the entity's status set is not
			// reachable from a draw_item at all - the draw sees the entity, not the record holding it.
			color status_tint{0, 0, 0, 0};
			// WHICH DRAW MODEL lays it on (status_overlays.h, status_tint_model). Carried per item because two
			// entities on screen can be under different statuses, and therefore different models, in the same
			// frame - so this cannot be read once for the frame.
			status_tint_model status_tint_mode = status_tint_model::alpha;
			// THE `replace` MODEL'S OFFSET, already scaled through the record's strength and the fade - the
			// draw applies it and does no arithmetic of its own. Three ints rather than a colour because the
			// values are SIGNED: a colour cannot carry the -50 that pulls 1999's frozen red down.
			int status_offset_r = 0;
			int status_offset_g = 0;
			int status_offset_b = 0;
			// Does this entity cast its projected shadow this frame (statuses.json `casts_shadow`; 1999 drops
			// it for an invisible body, Game.cpp:8615). Read by the SHADOW pass, which runs long before the
			// body draw, which is why it is resolved on to the item rather than looked up down there.
			bool status_casts_shadow = true;
			// HOW SOLID THE ENTITY IS DRAWN, already resolved through the fade (spells.md 4.50 item 20).
			// opaque_body_alpha is "untouched", which is every renderable that is not an entity and every
			// entity carrying no translucent status. It MULTIPLIES with the corpse fade rather than replacing
			// it, so an invisible player who dies still fades out to nothing. Since 4.76 it is BOTH layers'
			// alphas multiplied - the winning treatment's own (no record authors one today) and the veil's.
			std::uint8_t status_body_alpha = opaque_body_alpha;
			// THE VEIL'S SHARE OF THAT, alone - the translucency the Invisibility layer contributes. Carried apart
			// because it is the one translucency that also scales the TREATMENT: the veil dissolves the treated
			// body as a whole, where a treatment's own body_alpha deliberately does not (resolve_status_body, and
			// the body draw). opaque_body_alpha on every entity with no veil.
			std::uint8_t status_veil_alpha = opaque_body_alpha;
			// THE VEIL'S RIPPLE (spells.md 4.80), already resolved through its fade: `pixels` is the authored reach
			// scaled by the veil's level, so a status arriving never waves a body that is still solid. Disabled on
			// every renderable that is not an entity and on every entity with no rippling veil, which is the whole
			// of the draw's test apart from the Graphics toggle, asked at the draw.
			status_ripple status_veil_ripple;
		};

		// THE STATUS AURA: a looping ring under an entity for as long as the server says the status is on it
		// (.claude/design/plans/spells.md 4.39, spell_rendering.md D.4). It is deliberately NOT an effect_player
		// instance, and that is structural rather than a preference:
		//
		//  - an instance's position is fixed at spawn, so it cannot follow a walking entity (it only LOOKS
		//    like it follows a caster because a caster is rooted);
		//  - effect_player has exactly two lifetimes, play-once and a fixed 5 s loop. There is no
		//    "loop until stopped", and pacing a 17-frame sheet across a 60 s buff is a slideshow;
		//  - an instance with no owner outlives the entity it belongs to - the leak D.4 exists to design out.
		//
		// So the draw is STATELESS, read straight off the entity's held status set at its CURRENT position,
		// with the frame index taken from a GLOBAL clock. Nothing is registered, nothing has a lifetime, and
		// warp / death / leaving view need no handling at all: the set lives and dies with the entity record.
		// Ten shielded players pulsing in unison is not a compromise - it is what the original did, and it
		// reads as one status rather than ten.
		struct status_aura_art
		{
			int frame_start = 0;
			int frame_count = 1;
			double frame_ms = 70.0;
			effect_player::blend_mode blend = effect_player::blend_mode::additive;
			// HOW FAR DOWN this sheet is pushed so its lowest ink reaches the ground the entity stands on -
			// 0 for every sheet that already reaches it, which is three of our four. Measured once, in
			// aura_art_of, from the sheet's own frames; see the comment there for why it is a floor and not
			// an alignment.
			int ground_offset_y = 0;
			// HOW FAR ACROSS, so the sheet's ink straddles the entity rather than sitting beside it. The two
			// axes are DIFFERENT CLAIMS and neither generalises to the other: y is a floor (only a sheet that
			// hovers entirely above its tile is moved), x is a centring (every sheet is moved so its ink
			// column is the entity's). Measured once in aura_art_of; the comment there carries the evidence.
			int center_offset_x = 0;
			// THE SHEET'S LOWEST INK, in anchor space (negative = above the anchor). ground_offset_y is derived
			// from it, and an OVERHEAD aura needs the raw number as well: where a ring is floored on to a line
			// fixed by the tile, a cloud is pinned to a line that belongs to the ENTITY and so cannot be
			// resolved here at all. Measured once, in aura_art_of, alongside the floor.
			int ink_bottom = 0;
		};
		// One aura to draw this frame: whose feet it sits at, which sheet, and where that sheet's name lives.
		struct status_aura_draw
		{
			const hb::shared::game::entity* subject = nullptr;
			const status_aura_art* art = nullptr; // into m_status_aura_art (stable; never erased)
			std::string_view effect_id;           // a view of that map's KEY, so nothing is copied per frame
			// HOW FAR DOWN this sheet is pushed for THIS entity. It lives on the draw rather than on the art
			// because the overhead anchor is measured off the entity's own silhouette, so two entities of
			// different heights carrying one status get different numbers from the same sheet. A ground aura
			// simply copies the art's cached floor into it, so the draw reads one field either way.
			int offset_y = 0;
			// THE AUTHORED COLOUR-MOD FOR THIS RING, resolved from data/statuses.json when the aura was
			// pushed. Empty on every status but one that SHARES its sheet with another and is told apart by
			// hue (Absolute Magic Protection borrows Magic Protection's ring). Resolved here rather than at
			// the draw so the per-frame path does no map lookup and reads one optional either way.
			std::optional<color> tint;
			// HOW MUCH OF THE BODY IS THERE for this ring to belong to (spells.md 4.79): the veil's alpha, so an
			// invisible body's rings fade with it exactly as its treatment does, times a retired corpse's fade.
			// Opaque on every body carrying neither.
			std::uint8_t alpha = opaque_body_alpha;
		};
		// One body's static electricity this frame (statuses.json "static"). Gathered in the same walk as the
		// auras and drawn apart from them - after the light layer, not in the depth-sorted pass
		// (draw_status_statics says why) - so it takes no draw_item.
		struct status_static_draw
		{
			const hb::shared::game::entity* subject = nullptr;
			bool is_player = false;            // which hit masks measure its height (see push_status_auras)
			const static_spec* spec = nullptr; // into m_status_overlays, loaded once and never erased
			// 0..1, the SAME fade the body's rings take (status_aura_draw::alpha), so an invisible body's sparks
			// dissolve with it (spells.md 4.79). A corpse carries no static at all (push_status_auras).
			double strength = 1.0;
		};

		// The sun/moon caster, which is not in the emitter list as a shadow source: the celestial pair are
		// fills, and light_source picks between them internally.
		static constexpr int celestial_shadow_source = -1;
		// Whether any caster on screen is claimed by this light - a lamp with nobody in its pool needs
		// neither a mask nor a scratch.
		[[nodiscard]] bool has_shadow_casters(int source) const;

		// Which light wins a caster's shadow at this world point, and the projection it gives.
		struct shadow_claim
		{
			shadow_projection projection;
			int source = celestial_shadow_source;
		};
		[[nodiscard]] shadow_claim shadow_claim_at(double world_x, double world_y) const;
		// The world point a renderable casts its shadow FROM, and false when it casts none. That is a wider set
		// than the two kinds with no branch of their own (a ground item and a rain streak, which fall through):
		// a map object the shadow table calls flat or walk-on, a live effect whose effect declares no shadow,
		// and a live spell layer naming one of those, all answer false as well. The two fx cases forward to the
		// players' own casts-shadow predicates, which read the very flag their draws stop on, so this cannot
		// promise a shadow the draw then skips; the object case is the shadow table, which has no draw-side twin
		// because this is the only place it is asked.
		// False is not "no position available": it is what stops a renderable that draws nothing from claiming a
		// light, and so from making that lamp pay a merge, two full-size clears and a multiply by an all-white
		// mask every frame for a shadow that was never going to appear.
		bool caster_world_point(const draw_item& item, double extra_seconds, double& world_x, double& world_y);

		// Gathers every renderable within the render radius and depth-sorts it into m_draw_items. Call once
		// per frame BEFORE either consumer below - both read the list, neither builds it.
		void build_draw_items(double extra_seconds);
		// One entity's status auras, pushed into this frame's list as renderables of their own. Every status
		// the entity holds is resolved through the content cache; a status the cache does not carry, or one
		// whose row names no aura art (display_id ""), contributes nothing. `band` mirrors the entity's own
		// draw band so the ring never floats out of the plane the body is in.
		//
		// This is also where the GROUND/OVERHEAD split is applied, because both halves of it need the entity:
		// the vertical offset (an overhead aura is measured off this entity's silhouette) and the depth tie
		// (a ring goes UNDER the body at tie 0, a cloud OVER it at the air tie). `is_player` picks which set
		// of hit masks the silhouette is measured from - a player put through the creature masks measures
		// some other creature's art.
		//
		// `fade_alpha` is HOW MUCH OF THE BODY IS THERE - the veil's alpha times a retired corpse's fade - and it
		// scales every ring and spark pushed for it (spells.md 4.79: "Fade status rings and sparks"). The status
		// light is the one visual it does not reach, because the light is the ground's, not the body's.
		void push_status_auras(const hb::shared::game::entity& subject, bool is_player,
		                       std::span<const hb::shared::net::active_status_entry> statuses, int band,
		                       std::uint8_t fade_alpha, std::vector<draw_item>& items);
		// The aura's art, resolved once and memoized. nullptr when effects.json does not know the id - which
		// is the same "show nothing rather than guess" answer an unresolved content id gets everywhere else.
		[[nodiscard]] const status_aura_art* aura_art_of(const std::string& display_id,
		                                                 std::string_view& out_key);
		// ONE aura at its depth slot: the sheet's current global frame, at the entity's live foot point.
		void draw_status_aura(renderer& target, const draw_item& item, double extra_seconds);
		// EVERY GATHERED BODY'S STATIC ELECTRICITY, drawn AFTER the light layer's multiply so it reads at night as
		// well as by day. `depth_lit_wanted` and `depth_view_tile_y` are the frame's own, so a spark behind a wall
		// is cut by the same depth compare the lit effects' cores use.
		void draw_status_statics(renderer& target, double extra_seconds, bool depth_lit_wanted,
		                         int depth_view_tile_y);
		// ONE ENTITY'S OVERLAY FADE ON ONE LAYER, advanced by this frame (spells.md 4.47, 4.76). It resolves the
		// status set to a single record on `layer` - each status goes id -> content cache -> internal_name ->
		// statuses.json, a record on the other layer is skipped, and the HIGHEST PRIORITY left wins outright,
		// because flat colours do not blend and two laid over one another read as neither status - then eases
		// `fade.level` toward it. It is called once per layer per entity, so the veil (Invisibility) and the
		// winning treatment (Berserk, say) each hold a fade of their own. The cache lookup is what makes
		// any of it resolvable: the wire carries a bare integer and nothing else can say what it is.
		// `revision` is the entity's statuses_revision, which is how the countdown copy knows a fresh
		// remaining_ms has arrived rather than continuing to age the one it had. `dead` is the entity's corpse
		// marker: on a dead body a layer whose status has left the set is dropped AT ONCE instead of ebbing, so a
		// corpse shows only what the server's post-death set still carries (spells.md 4.79).
		void advance_status_overlay(std::span<const hb::shared::net::active_status_entry> statuses,
		                            std::uint32_t revision,
		                            std::chrono::steady_clock::time_point received_at, status_body_layer layer,
		                            bool dead, status_overlay_fade& fade, double step_seconds) const;
		// The colour that fade paints RIGHT NOW - the held overlay with its alpha scaled by `level`. Alpha 0
		// means "draw nothing", which is both "no status" and "the ebb has finished".
		[[nodiscard]] static color status_tint_of(const status_overlay_fade& fade);
		// THE `replace` MODEL'S OFFSET RIGHT NOW - the held triple scaled by the record's own strength
		// (`overlay.a`) and by `level`. All zero means "shift nothing", which is every model but `replace`
		// and every entity carrying no status. Three out-parameters rather than a returned colour because
		// the values are SIGNED and a colour cannot hold a negative channel.
		static void status_offsets_of(const status_overlay_fade& fade, int& out_r, int& out_g, int& out_b);
		// HOW SOLID THE BODY IS DRAWN right now - opaque eased toward the winning record's authored
		// body_alpha by the same `level` the colour rides, so an Invisibility dissolves in over its fade
		// instead of the body blinking to translucent the instant the status lands (spells.md 4.50 item 20).
		// Returns opaque_body_alpha whenever no translucent status is on the entity, which is the common case.
		[[nodiscard]] static std::uint8_t status_body_alpha_of(const status_overlay_fade& fade);
		// ONE BODY'S TWO LAYERS, resolved on to its draw item (spells.md 4.76): the treatment's colour, model and
		// offsets, a shadow either layer can take away, and a body alpha that is both layers' multiplied - with
		// the veil's share carried apart, because it is the one translucency that scales the treatment too.
		static void resolve_status_body(draw_item& item, const status_overlay_fade& treatment,
		                                const status_overlay_fade& veil);
		// THE KEY AUDIT. Every table the client keys on a status's internal_name - data/statuses.json's body
		// treatments and status_icon_bar's icon bindings - checked against the status names the content cache
		// actually holds, with one warning per key that matches none.
		//
		// IT EXISTS BECAUSE THE FAILURE IS SILENT. A record under a key no status carries is never found, and
		// "this status authors no treatment" is a legitimate, common answer - so a misspelled key produces
		// exactly the same pixels as a status nobody has authored yet, and nothing anywhere reports it. That
		// is not hypothetical: data/statuses.json authored invisibility's translucency under `invisibility`
		// while world.db's status_effects row 13 is named `invisible`, the model was correct, and it shipped
		// drawing nothing because nothing was ever looking it up. One line at boot would have caught it the
		// first time the client entered the world.
		//
		// IT RUNS ONCE PER CACHE REBUILD, not once per frame and not once per run: the status catalogue is
		// server content that arrives in the world-enter handshake and can be pushed again live, so a rename
		// on the server can introduce (or clear) a drift mid-session. `m_status_key_audit_generation` is the
		// watermark, and the cache being non-empty is the readiness test - an audit against a cache that has
		// not arrived yet would report every key in the file.
		void audit_status_key_bindings();
#ifdef DEF_CLAUDE_TESTING
		// The held preview's own ramp, standing in for advance_status_overlay on the local body while a
		// preview is latched - on the ONE LAYER the previewed record resolves on, so the other layer keeps
		// reading the server's list and a previewed Invisibility can be looked at over a real Berserk. It
		// seeds the same fields the real resolution seeds and eases `level` toward 1
		// at the record's own fade_in - so what is on screen is the shipping fade with the shipping colour,
		// and only the SOURCE of the winning record differs.
		void advance_status_preview(status_overlay_fade& fade, double step_seconds) const;
#endif
		// The SHADOW FIELD, drawn from that list. It goes into the LIGHT buffer, not the world: a shadow is
		// the absence of light, not dark paint on the ground, and only a shadow that removes a specific
		// light's contribution can be filled back in by a different light standing over it.
		// Draws ONLY the shadows cast by `source` - celestial_shadow_source for the sun/moon, otherwise an
		// index into the controller's emitters. Called once for the sky before any pool goes down, then once
		// per lamp immediately after that lamp's own pool, so a lamp's shadow removes the lamp's light.
		void draw_world_shadows(renderer& target, double extra_seconds, int source);
		// One caster's band into the shadow mask, and one caster's upright footprint stamped over it. The
		// two are interleaved in depth order (see draw_world_shadows), which is what makes a nearer object's
		// shadow fall across an already-drawn character while its own never falls across itself.
		void draw_caster_shadow(renderer& target, const draw_item& item, double extra_seconds,
		                        shadow_mode shadow);
		// `worn` decides whether a player's gear is stamped as well as its body - the shadow mask passes
		// nothing, the depth stamp passes the resolved list. See the definition for why they differ.
		void stamp_caster_silhouette(renderer& target, const draw_item& item, double extra_seconds,
		                             std::span<const equipped_visual> worn, const color& tint);
		// The world itself, in depth order: every object within the render radius plus the player and the
		// other streamed entities, ordered by anchor tile (y first, then x) so the nearest-the-camera draws
		// on top. Entities are interleaved with objects by tile - a character below a tree overdraws it.
		void draw_world_sprites(renderer& target, double extra_seconds);
		// THE DEPTH STAMP: the same sorted list again, each item's footprint carrying its own SORT ROW instead
		// of its art, so a light can later tell which pixels stand in front of it. Reuses
		// stamp_caster_silhouette, which already bakes the upright footprint the shadow mask needed - the
		// geometry is identical and only the tint's meaning changes.
		//
		// The ground is deliberately absent: the tile under a pixel is a pure function of that pixel, so the
		// compare computes it rather than making this pass walk thousands of tiles.
		void draw_world_depth(renderer& target, double extra_seconds);
		// One PATH emitter's light: a quad per segment, `emitter.radius` wide either side, drawn with the
		// channel strip so it is brightest on the axis. `amount` is the tint multiplier for this tier - the
		// caller passes the spill share into the light layer and the excess into the over-expose one, which is
		// what lets a bolt actually blow out rather than being capped at the brightness of what it lights.
		void draw_channel_light(renderer& target, const light_emitter& emitter, double amount);

		// Pushes every visible object-mounted light (light_emitters.json) onto this frame's controller, in
		// WORLD pixels. Separate from the draw so the emitter list is complete before anything consumes it -
		// the field is built from it before the world pass, and the light layer reads the same list after.
		void gather_object_lights();
		// The circling bugs' own glow, view-culled (see the note there on why lamps are not). Takes the
		// frame's interpolation offset because the bugs are DRAWN at that instant, and a pure position
		// function is only a single source of truth if both callers pass it the same time.
		void gather_firefly_lights(double extra_seconds);
		// Every treated body's authored LIGHT (statuses.json "light", status_light) - berserk's warm pool - so the
		// light layer lifts the dark where that body stands instead of burying its glow. Rides the body's fade.
		void gather_status_lights(double extra_seconds);
		// Overlays a player's worn equipment on the body (over the same foot anchor). Takes the already-resolved
		// world models (build_worn output) so the caller resolves them once and shares the list with the under pass.
		// `alpha` fades the gear with the body, so a fading corpse keeps what it was wearing.
		//
		// `self_composite` non-null runs the SELF-COMPOSITE variant instead: each piece's own art added back
		// over itself in that colour, per piece and in draw order, so the status sheen reaches the gear without
		// a hidden piece ghosting through the one over it (entity_renderer, the self-composite draws).
		void draw_player_equipment(const hb::shared::game::entity& subject,
		                           std::span<const equipped_visual> worn, int x, int y,
		                           std::uint8_t alpha = entity_opaque_alpha,
		                           const color* self_composite = nullptr);
		// Draws the behind-the-body equipment (a cape when facing the camera) BEFORE the body, so the body then
		// occludes it. Same worn list as draw_player_equipment; the two bracket the body draw. `self_composite`
		// as above - and this is the call that must run BEFORE the body, so the body's own opaque blit wipes the
		// sheen off the part of the piece it covers and only the visible sliver keeps it.
		void draw_player_equipment_under(const hb::shared::game::entity& subject,
		                                 std::span<const equipped_visual> worn, int x, int y,
		                                 std::uint8_t alpha = entity_opaque_alpha,
		                                 const color* self_composite = nullptr);
		// Resolves a worn-item snapshot to the world models to overlay (skips pieces with no model pak).
		std::vector<equipped_visual> build_worn(std::span<const panel_item> equipped) const;
		// The worn list an item's worn_index points at, or an empty span for anything that has none.
		[[nodiscard]] std::span<const equipped_visual> worn_of(const draw_item& item) const;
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
		// The scale every WORLD-ANCHORED text draw takes - overhead names, say bubbles, cast announcements,
		// floating damage numbers, ground-item labels. It is the world composite's own world-px -> UI-px
		// factor for the live camera zoom (graphics_settings.h, world_text_scale), so a label is a world
		// object: it shrinks and slides with the sprite it belongs to, and every gap, pitch and rise around
		// it is a world distance rather than a fixed on-screen one. UI text never sees this.
		[[nodiscard]] float world_text_scale() const;
		// Whether ground-item name labels are currently shown (hold mode: while Alt is held; toggle mode: latched).
		[[nodiscard]] bool ground_names_visible() const;
		// Draws the Alt-revealed name label above each in-view ground tile (top item, ellipsis if stacked).
		void draw_ground_item_labels(renderer& target);
		// WHICH OF A TARGET'S THREE COLUMNS a floating readout belongs to. A spell's footprint has two parts
		// that must not read alike: the impact tile pays the full roll, the tiles around it pay
		// spell_outcomes.splash_damage_pct of it. The DIRECT figure keeps the centre column over the head -
		// unchanged in position and in size from before splash existed - and a SPLASH figure is pushed clear
		// to one side in a smaller face (user, 2026-09-07: *"when we deal splash damage, we should indicate
		// them on the left/right of the damage column above the entities head"*, *"Smaller font"*).
		//
		// The three columns stack INDEPENDENTLY: they are separated horizontally, so a splash figure has no
		// reason to climb over a direct one, and a direct hit's column behaves exactly as it always did.
		enum class readout_column : std::uint8_t
		{
			centre, // a direct hit, and every melee blow and pool change there has ever been
			left,
			right
		};
		// WHICH FACE AND WHAT SIZE one floating readout draws at. It exists because three passes must agree on
		// the answer - the draw, the column's height measurement, and the side column's width measurement -
		// and the first two were already two copies of the same branch before splash added a third.
		struct readout_style
		{
			font* base = nullptr;              // the pinned face; its line height is the pre-scale measurement
			font_face face = font_face::body;  // what the draw pass resolves its atlas from
			double scale = 1.0;                // pre-world-scale multiplier applied to that face
		};
		// The face/size choice for one readout: `amount` and `has_label` pick the tier exactly as they always
		// have, then `splash` shrinks it. See damage_number_splash_scale for the floor that keeps the smallest
		// splash figure at a size the user has already had to have raised once.
		[[nodiscard]] readout_style damage_number_style(int amount, bool has_label, bool splash) const;
		// Ages the floating damage numbers (rise + fade) and drops expired ones.
		void update_damage_numbers(double step_seconds);
		// Spawns a floating damage number rising from a world position (combat outcome / debug trigger).
		// `anchor_id` is the object the readout belongs to - it is what the column is keyed on, so two blows on
		// one target stack instead of piling on the same pixels.
		// TWO ANCHORS pass through `foot_world_y`, and the CALLER picks which: the silhouette top for damage,
		// and the entity's render centre for a POOL change (a heal). Both then rise by the same gap and curve,
		// so the difference is purely where the column starts (user, 2026-09-06).
		// ALWAYS DIRECT (the centre column): the two producers that reach it are a melee swing and the local
		// player's own pool push, and neither has a splash footprint to be part of.
		void spawn_damage_number(std::uint32_t anchor_id, int amount, double foot_world_x, double foot_world_y,
		                         bool is_heal = false);
		// Where a NEW readout of `height` on this target starts, in pre-world-scale logical px above the head
		// gap: the LOWEST row a readout that tall would not overlap where the live numbers on the same anchor
		// stand right now. Occupancy, not liveness - a number rises over its life and frees the row it spawned
		// on, so consecutive blows keep landing at the head while simultaneous ones still form a column.
		// Measuring their real heights (rather than multiplying a row count by one assumed pitch) is what keeps
		// a MIXED column honest - a prominent figure and a low one differ in height.
		// PER COLUMN: only readouts in the SAME column are tested. The three columns are separated
		// horizontally, so a splash figure never has to climb over a direct one, and the centre column's
		// behaviour is bit-for-bit what it was before the side columns existed.
		[[nodiscard]] float next_damage_stack_offset(std::uint32_t anchor_id, readout_column column,
		                                             float height) const;
		// One readout's own line height in the same units: the face and size the draw pass will pick for this
		// amount, MEASURED off that font rather than derived from the scale factors by hand.
		[[nodiscard]] float damage_number_height(int amount, bool has_label, bool splash) const;
		// Half the width of ONE readout in the same pre-world-scale logical px, measured off the base face so
		// it is a world measurement like the height and holds at every zoom. The side columns are placed from
		// it: a splash figure is pushed out by half an assumed direct figure plus half of its own.
		[[nodiscard]] float damage_number_half_width(std::string_view text, const readout_style& style) const;
		// WHICH SIDE a new splash readout takes, and how far out. It picks the side whose column is free
		// LOWEST (ties to the left), which alternates left/right under simultaneous arrival with no toggle to
		// keep and no per-target state to clean up, and returns to whichever side has already been vacated.
		// The pair it fills in is the column and the centre-to-centre distance, both fixed for life at spawn.
		void place_splash_readout(std::uint32_t anchor_id, std::string_view text, const readout_style& style,
		                          float height, readout_column& column, float& side_offset) const;
		// The spell twin: a figure tinted by its payload's ELEMENT, or a `label` ("Resisted") drawn where the
		// figure would be - in the neutral word ink, never the element's (spells.md 4.75). Separate from the
		// plain overload so a melee blow cannot accidentally acquire an element, and so the resist readout has
		// one place that decides what it says.
		// `from_spell` (spell_hit.spell_id != 0, carried on the impact) is what lets `element` tint the figure
		// at all. The readout gate also sends a LABEL or a SPLASH here on its own, and such a readout keeps the
		// melee ink unless the flag says a spell made it - never inferred from the element, since 0 is Magic.
		// `is_heal` decides the WORDING ("+N" against "-Npts") and is tested before any ink: a heal is green
		// whatever element its spell carries. A spell heal used to read "-17pts" because this producer never
		// set the flag that the melee one did.
		// `splash` is the wire's own spell_hit.splash and is the ONLY thing that puts a readout in a side
		// column: melee and pool changes never reach here, and nothing about a spell's beats or element could
		// answer the question (protocol.h states why it is on the wire rather than derived).
		void spawn_spell_number(std::uint32_t anchor_id, int amount, double foot_world_x, double foot_world_y,
		                        bool from_spell, hb::shared::game::damage_element element, std::string label,
		                        bool is_heal = false, bool splash = false);
		// IDENTIFY: the topmost streamed entity - player or creature, living or DEAD - whose pixel-perfect
		// silhouette the logical point lands on, within the hit margin, with both verdicts (attackable /
		// interactable) resolved on it. `id` is 0 when nothing is there. This is the ONLY hit test in the
		// screen; nothing downstream re-derives a kind or dead filter.
		[[nodiscard]] cursor_pick pick_at(int logical_x, int logical_y);
		// Resolves the frame's pick from the current mouse position into m_cursor_pick (+ m_hovered_creature_id).
		// Called once per simulation step, before anything reads it.
		void update_cursor_pick();
		// The streamed remote with this object id, or nullptr - how a pick's id becomes an entity again.
		[[nodiscard]] const remote_entity* remote_of(std::uint32_t object_id) const;
		// TARGET: whether the player may swing at this streamed entity right now. Consults the SHARED
		// permission rule (attack_permission_of, so the client's affordance and the server's damage gate can
		// never disagree), the entity's kind - a player and a creature flatten to different identities, and
		// getting that wrong drops the criminal/engagement rules silently - the no-damage zone, and safe
		// attack mode. A corpse is never a target. Drives the cursor, the click gate and the hold-repeat.
		// It also carries the one CLIENT-ONLY rule on top of the shared verdict: any PLAYER target needs safe
		// attack mode OFF (the 1999 input gate), which only ever narrows what the client asks for.
		//
		// MELEE ONLY, and structurally so: every one of its consumers is unreachable while a spell is armed
		// (cursor_frame returns the cast frame before it reads the pick, and both mouse buttons return out of
		// handle_event into cast_armed_spell / cancel_armed_cast before they read `attackable`). So it takes
		// melee_safe_attack_armed() and a held Ctrl still opens an ally to a swing.
		[[nodiscard]] bool attackable_target(const remote_entity& remote) const;
		// SAFE ATTACK MODE, sampled right now (spells.md 4.58). TRUE means allies and the caster are
		// PROTECTED - the cautious value - which is the reverse of the force_attack_armed() this replaced.
		//
		// TWO SAMPLERS, BECAUSE CTRL IS PHYSICAL COMBAT ONLY (user rule, 2026-09-07). They are deliberately
		// two named accessors rather than one with a bool parameter, so a call site says which rule it takes
		// without anyone having to open the accessor to find out:
		//
		//   melee_safe_attack_armed() = game.safe_attack && !ctrl_down   the latch, Ctrl as a one-swing override
		//   spell_safe_attack_armed() = game.safe_attack                 the latch ALONE; a held Ctrl does nothing
		//
		// A player therefore turns safe mode off with Ctrl+A and casts on themselves or an ally with no
		// modifier held. Holding Ctrl to self-cast was the complaint that produced this split: Ctrl is the
		// melee momentary override and nothing else.
		//
		// Both read game_settings::safe_attack, which is PERSISTED and now starts OFF (2026-09-08), so out of
		// the box both return false and neither an ally swing nor a self-cast asks for anything. Nothing about
		// the two rules moved - only where the value lives and what it starts as.
		[[nodiscard]] bool melee_safe_attack_armed() const;
		[[nodiscard]] bool spell_safe_attack_armed() const;
		// Whether a swing would be no-op'd by the zone: the whole map's damage flag, or a no-damage pad under
		// either party. The server is the real authority; this keeps the cursor and the click honest.
		[[nodiscard]] bool zone_blocks_damage(const hb::shared::game::entity& target) const;
		void leave_to_menu();
		// The Settings System-tab session actions. revive_character: ask the server to revive the dead player at
		// their home town (the warp home clears m_player_dead). switch_character: drop the world link and return to
		// character select (stay signed in). Logout reuses leave_to_menu (back to the main menu).
		void revive_character();
		void switch_character();
		// Local death: start the dying animation, freeze input, and drop any in-flight move/attack/pickup so the
		// player holds still until revive. Idempotent (guards on m_player_dead).
		void mark_local_player_dead();
		// ...and its inverse: the server says WE are alive again. The local dead state follows the
		// authoritative status, not the side effect of a teleport - a resurrection cast on our corpse stands us
		// up WHERE WE FELL (no warp at all), so a client that only cleared the flag in apply_warp sat behind the
		// "You have died" window while its own hp bar showed it alive. Stands the body up, closes that window
		// and takes a standing resurrection offer with it. Idempotent (guards on m_player_dead); the warp-home
		// Revive path still clears through apply_warp at the fade midpoint, and is deliberately untouched.
		void mark_local_player_revived();

		// --- combat / world audio (data-bound via sound_bindings) ---
		// Plays a sound at an entity's tile centre, so the mixer pans and attenuates it against the
		// camera-centre listener. An empty id is a no-op, which is how an unbound event stays silent.
		// The subject is also passed as the sound's EMITTER, so the mixer's per-sound voice cap is counted
		// per entity - one player running cannot hold every footstep voice in the world.
		void play_sound_at(const hb::shared::game::entity& subject, std::string_view sound_id);
		// The creature's voice for an action, resolved from its world.db internal_name through the
		// creatures cache. Silent for players and for the 27 creatures the original never gave sounds.
		void play_creature_sound(const remote_entity& remote, sound_bindings::creature_sound action);
		// The weapon class an entity is swinging: the local player from its own equipped items, a remote
		// from its streamed `worn` overlay. Unarmed (or unresolved) reports weapon_class::none, whose
		// swing is the hand attack.
		[[nodiscard]] sound_bindings::weapon_class weapon_class_of(std::uint32_t object_id) const;
		// Fires the swing (on the attacker) and, when the blow lands, the impact (on the target) plus the
		// target's pain voice. Both weapon lookups read the ATTACKER's gear - the original's rule.
		void play_attack_sounds(const hb::shared::net::attack_event& event,
		                        const hb::shared::game::entity* attacker,
		                        const hb::shared::game::entity* target, const remote_entity* attacker_remote,
		                        const remote_entity* target_remote);
		// A spell hit's RECOIL SOUNDS, on 1999's damage-motion frames: the hand-attack thud on frame 4 and the
		// target's own voice (a creature's grunt, or the pain voice for a player's sex) on frame 5, counted in the
		// target's hit-action frames from the moment its recoil starts. Called wherever the impact queue starts a
		// recoil: every recoil drops what the target's previous one had still to play (1999 restarted the motion),
		// and only a spell's that the target survives schedules a new pair (pending_impact::hit_sounds).
		void restart_recoil_sounds(const hb::shared::game::entity& target, bool target_is_creature, bool with_sounds);
		// Counts the scheduled recoil sounds down and plays each on its frame. A target that has died or left the
		// stream first is dropped unplayed: a kill sounds its dying voice, never the recoil's.
		void update_recoil_sounds(double step_seconds);
		// Per-step footfalls: watches each visible entity's animation frame and fires on the frames the
		// original used, since nothing else in the client observes a frame CHANGE.
		void update_footstep_sounds();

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
		//
		// DELIBERATELY HONEST ABOUT ITS ARGUMENT: Illusion Movement's mirror is applied at the CALL SITES
		// that represent player INTENT (illusion_mirror_goal), never in here. Only a ground click and the
		// held drag-repath are the player choosing a destination; a chase-to-attack, a walk-to-talk and the
		// re-path after a move_reject all name a tile the game has already decided on, and inverting one of
		// those would walk the player away from the tile the server just corrected them onto.
		void issue_move_to(int tile_x, int tile_y);

		// --- ILLUSION (spells.md 4.50 items 25-28) - both halves read the LOCAL player's own status set ---
		//
		// Is a status carrying `flag` live on the local player right now? The flag is a column of the status
		// CACHE row (protocol.h status_effect_cache_row), so a status the cache cannot resolve contributes
		// nothing rather than a guess - the same rule the character sheet's defence sum follows.
		[[nodiscard]] bool local_status_flag_active(
			std::uint8_t hb::shared::net::status_effect_cache_row::* flag) const;
		// Illusion #80 / Mass Illusion #90: while this holds, every OTHER entity's NAMEPLATE reads as the
		// local player's own faction. See viewed_identity_of for exactly how far the lie reaches.
		[[nodiscard]] bool illusion_disguises_factions() const
		{
			return local_status_flag_active(&hb::shared::net::status_effect_cache_row::disguises_factions);
		}
		// Illusion Movement #77 / Mass #95: while this holds, a walk goal the PLAYER chose is mirrored
		// through the player. This is the client input transform world_runtime.h:1211 states the server
		// cannot enforce - a move_request carries a tile, never the input that picked it.
		[[nodiscard]] bool illusion_inverts_movement() const
		{
			return local_status_flag_active(&hb::shared::net::status_effect_cache_row::inverts_movement);
		}
		// Illusion #80 / Mass Illusion #90 (world.db 0106 `masks_identity`): while this holds, every OTHER
		// PLAYER is drawn wearing the LOCAL player's own appearance and gear, and their nameplate name line
		// reads the masked placeholder instead of who they are. See disguised_body for the swap and
		// draw_entity_overlays for the name.
		[[nodiscard]] bool illusion_masks_identity() const
		{
			return local_status_flag_active(&hb::shared::net::status_effect_cache_row::masks_identity);
		}
		// The stand-in body a disguised remote PLAYER is drawn from: `subject`'s pose (tile, slide, facing,
		// action and animation clock) wearing the LOCAL player's appearance. `slot` indexes m_disguise_pool,
		// which owns the copies for the frame - build_draw_items hands out consecutive slots.
		//
		// THE APPEARANCE IS READ LIVE, WHICH DIVERGES FROM 1999 ON PURPOSE. _SetIlusionEffect
		// (working/reference/original/Client/Game.cpp:22499) SNAPSHOT the source's look once, when the status landed,
		// because its source was an arbitrary entity handle that could walk out of view and stop being
		// readable. Ours cannot: the source is always the viewer themself, who is by definition present and
		// known every frame. Reading it live is strictly simpler - no snapshot to take, hold or invalidate -
		// and it cannot go stale, so a victim who changes armour mid-illusion sees the crowd change with them
		// instead of the disguise silently drifting off their real appearance.
		[[nodiscard]] const hb::shared::game::entity* disguised_body(const hb::shared::game::player& subject,
		                                                             std::size_t slot);
		// Reflect a goal tile through the player: goal' = p + (p - goal). Returns the tile unchanged when no
		// inverting status is live, so a call site reads as "the player asked for this" either way.
		[[nodiscard]] hb::shared::game::tile_coord illusion_mirror_goal(
			hb::shared::game::tile_coord goal) const;
		// The identity another entity is DISPLAYED with: identity_of, plus Illusion's faction lie. Used by
		// the nameplate and nothing else - see the definition for why the attack cursor stays honest.
		[[nodiscard]] hb::shared::game::combatant_identity viewed_identity_of(
			const hb::shared::game::entity& subject, bool is_player) const;
		// THE TWO LINES OF THE HOVER NAMEPLATE, AS TEXT. Both the draw and the agent-bridge probe resolve
		// through these rather than each building the string themselves - a probe that reported a plate the
		// screen was not drawing would be worse than no probe, and there is no way to read a nameplate out of
		// a screenshot to catch the drift.
		//
		// Line 1: a player's own name, a creature's localized kind name - or the masked placeholder when the
		// viewer carries `masks_identity` and the subject is a player. Empty when nothing resolves.
		[[nodiscard]] std::string plate_name_of(const remote_entity& remote) const;
		// Line 2: the allegiance label - or 1999's "(Unknown)" when the viewer carries `disguises_factions`,
		// in which case no relationship is computed at all. The caller picks the colour (name_color_unknown
		// against the three relationship colours), because only the honest line has a relationship to tint by.
		[[nodiscard]] std::string plate_allegiance_of(const hb::shared::game::entity& subject,
		                                              bool is_player) const;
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
		// target, the cursor's ART-LOCAL pixel position (pixels from the drawn frame's top-left - the
		// convention any art-mounted authoring uses) follows the mouse while it stays inside the bounds.
		void draw_object_id_labels(renderer& target);
		// The topmost streamed object whose art bounds contain the UI-logical point (draw order: greater
		// tile y, then x, wins). 0 when the point hits no object.
		[[nodiscard]] std::uint32_t object_at_cursor(int ui_x, int ui_y) const;

		// Agent journal (agent_journal.h): one record per streamed entity message that carries content a
		// two-client test has to assert on. net_packet only ever carried a message NAME and a byte count, so
		// "B's client saw A land 7 damage" was unassertable - it could be timed and counted, never inspected.
		void journal_entity_moved(std::uint32_t object_id, int x, int y, bool running);
		void journal_entity_stopped(std::uint32_t object_id, int x, int y);
		// One record per entity_facing_changed applied, self included (`self` says which) - the receiving half
		// of a turn, so a two-client test can assert that B actually saw A turn.
		void journal_entity_facing(std::uint32_t object_id, std::uint8_t direction, bool is_self);
		void journal_entity_hp(std::uint32_t object_id, int hp, int max_hp);
		void journal_entity_equipment(std::uint32_t object_id, std::size_t worn_count);
		void journal_entity_status(const hb::shared::net::entity_status_changed& status, bool is_self);
		void journal_attack_event(const hb::shared::net::attack_event& event);
		// Agent journal: the safe-attack byte a SWING just put on the wire, with the latch and the held Ctrl
		// broken out beside it. attack_event is the server's echo and carries the outcome, never the mode the
		// request asked for, so this is the only place the melee half of the mode is observable. Its cast
		// counterpart is spell_release_sent (journal_cast_aim), which is what makes "Ctrl moves the swing's
		// byte and not the cast's" assertable from two journal rows.
		void journal_attack_request(std::uint32_t target_id, std::uint8_t attack_type, bool safe_attack);
		// Agent journal (agent_journal.h): records the stance the player just switched TO. Only the paths
		// that actually MOVE the pose locally call it (the un-networked fallback); the authoritative change
		// is reported by journal_entity_status when entity_status_changed arrives for us.
		void journal_stance_changed();
		// Agent journal: records the stance the player ASKED the server for. Separate from the change above
		// because the two are now different events - a request the server refuses (dead, staggered,
		// mid-swing, flood floor) produces this and no stance_changed at all, which is the only way a test
		// can tell "the input never fired" from "the server said no".
		void journal_stance_requested(bool combat);
		// Agent journal: records the facing the player just sent to the server (the sending half of a turn).
		// Paired with journal_entity_facing on the observer's client, so "A turned, B saw it" is assertable
		// end to end. Local adoption means this also IS the moment our own sprite turned.
		void journal_facing_requested(std::uint8_t direction);
		// Agent journal: compares the mirrored vitals/stats against the live ones and records one
		// player_stat_changed per field that moved. Run once per network pump - the state channel carries
		// DELTAS, and this catches every message that can move a stat from a single place.
		void journal_stat_deltas();
		// Agent journal: records a world click DROPPED because the armed spell is still winding up. A
		// client.warnings event rather than a state one - nothing happened, and the point is that a caller
		// (or a person) can see WHY nothing happened instead of concluding the cast path is broken.
		// LEFT-BUTTON ONLY now: `reason` is the closed set cast_ignored_aim_sent / cast_ignored_charging. The
		// right button no longer swallows anything - it cancels (4.35 point 4), so `cancel_too_early` is gone.
		void journal_cast_click_ignored(int screen_x, int screen_y, std::string_view reason);
		// Agent journal: the AIM a spell release just put on the wire, next to the tile the cursor's own
		// ground coordinate would have given. The two differ by one to two tiles whenever a body was clicked
		// (its art stands north of its tile), so the pair is the whole evidence that an entity click aims at
		// the entity rather than at the ground behind it - and that a bare-ground click still sends target 0
		// with the cursor's tile untouched.
		void journal_cast_aim(std::uint32_t target_id, hb::shared::game::tile_coord aim,
		                      hb::shared::game::tile_coord cursor_tile, bool on_self);

		// the debug overlays (grid/path/tints/overview), the free-cam, run latch, and the camera/minimap zoom now
		// live in game_settings (m_context.game), the single source of truth shared by the Settings Debug tab and
		// the keyboard shortcuts; the screen reads them each frame. m_free_cam below mirrors the APPLIED detach
		// state so the camera attach/detach side effect runs exactly once when the setting flips.
		// debug free-cam APPLIED state: mirrors m_context.game.debug_free_cam so the camera detach/attach side
		// effect (and the arrow-key pan gate) runs once when the setting flips ('c' key or the Debug tab)
		bool m_free_cam = false;
		// the object-ids overlay's middle-click target: the streamed object instance whose bounds are
		// outlined and whose art-local pixels the cursor probe reads. 0 = none; cleared when it streams out.
		std::uint32_t m_debug_target_object = 0;
		double m_smoothed_render_seconds = 0.0; // exponential average of per-frame draw cost ("draw X ms")
		std::size_t m_last_tiles_drawn = 0;
		// how many of this frame's effects/spell layers declared a light - the expensive kind. Recorded in
		// render() where each one is being asked for its light anyway, because the first cut of the overlay
		// re-derived it with a string-keyed lookup per effect and so cost what it was trying to weigh.
		//
		// IT LIVES IN HERE, with m_last_tiles_drawn, because its ONLY reader is draw_perf_overlay - which is
		// itself inside this guard. It used to sit out in the runtime members beside the light field, which
		// meant a release build carried a counter nothing could ever read. (Its sibling m_last_emitter_count
		// went entirely: it was a cached copy of m_lights.count(), and the controller is still holding this
		// frame's emitters when the overlay draws, so the overlay reads the source instead of a snapshot that
		// could go stale without a build error.)
		std::size_t m_last_lit_effects = 0;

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
		// the one currently in memory, so it only reloads when the active holiday changes.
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
#ifdef DEF_CLAUDE_TESTING
		// What the agent journal last reported, so state.player can carry DELTAS rather than a snapshot.
		// They start at the struct defaults, so world entry reads as 0 -> the real value: an agent that
		// drains from the beginning learns the values without a separate snapshot command.
		vitals m_journal_vitals;
		stat_state m_journal_stats;
#endif
		// the Character sheet's two stat-column category selections, persisted here (the dialog is recreated each
		// open, so it seeds from these and reports switches back). Defaults: Attributes (0) + Combat (1).
		int m_sheet_cat_left = 0;
		int m_sheet_cat_right = 1;
		// smoothed bar fill fractions (0=hp,1=mp,2=sp,3=hunger), eased toward the true value each update so a
		// hit/heal slides the bar instead of snapping. < 0 = not yet seeded (snaps to the real value on frame 1).
		std::array<double, 4> m_vital_fill{-1.0, -1.0, -1.0, -1.0};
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
		// foot tile. A self-click initiates a pickup. GENEROUS on purpose, so it is never the FIRST test a click
		// runs: pair it with self_pick_at, which decides whether the box may beat what is actually drawn there.
		[[nodiscard]] bool pointer_on_self(int logical_x, int logical_y);
		// WHAT YOU CLICKED IS WHAT YOU SEE. Resolves the local player against `hit` (pick_at's verdict for the
		// SAME point): our own pixel-perfect silhouette, tested with the same mask and margin every remote gets,
		// and then the draw order - build_draw_items sorts by row then column, so the greater key is drawn last
		// and is the one on screen where two silhouettes overlap. With nothing picked, hides_pick is true (there
		// is nothing to lose to) and the caller falls back to the generous box unchanged.
		[[nodiscard]] self_pick self_pick_at(int logical_x, int logical_y, const cursor_pick& hit);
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
		bool resolve_held_cursor(bool& on_self, bool& on_enemy, std::uint32_t& enemy_id);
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
		// The same notice line, driven by a LOCAL event rather than a server code (the force-attack latch).
		// Takes the lang.json id; the two share one text slot so a notice can never stack on a notice.
		void show_local_notice(std::string_view lang_id);
		// The same slot again, for a line the client COMPOSED rather than looked up whole - the Scan readout,
		// which is a lang.json template with the target's name and its four numbers woven in. It takes its own
		// duration because a reading is not a rejection: a refusal is over the moment you understand it, where
		// four numbers have to be read.
		void show_notice_text(std::string text, double seconds);
		std::string m_notice_text;       // the current action-rejection notice (empty = none shown)
		double m_notice_seconds = 0.0;   // remaining display time for m_notice_text
		double m_grab_anim_timer = 0.0;  // grab-hand cursor animation clock (wraps every two frame intervals)
		bool m_ground_names_toggled = false;  // toggle-mode latch for Alt-revealed ground-item labels
		bool m_prev_alt_down = false;         // previous-frame Alt state, for toggle-mode edge detection
		bool m_alt_click_since_press = false; // a mouse click happened during this Alt hold (so it was Alt+click,
		                                      // e.g. a crit-attack, not a clean tap - suppresses the label toggle)
		// SAFE ATTACK MODE, a LATCHED mode toggled by Ctrl+A - the original's safe-attack setting, not a held
		// modifier. It is a latch because a four-tile chase with Ctrl held is not a real input: both the
		// queued attack and the hold-repeat used to drop their target the instant Ctrl was released
		// mid-approach. (The second reason once given for it - that a held modifier was unreachable from the
		// test bridge, since screen_context::shift/ctrl/alt_down are overwritten every frame from
		// SDL_GetModState in window.cpp - no longer holds: hb_modifiers latches a modifier ORed over the
		// hardware state, and this split was verified through it. The chase argument is the one that stands.)
		// Held Ctrl remains the momentary override, now meaning "unsafe for this one SWING"
		// (melee_safe_attack_armed()) - and a swing is all it means: a cast reads this latch on its own
		// (spell_safe_attack_armed()).
		//
		// THE LATCH ITSELF IS NO LONGER A MEMBER HERE. It moved to game_settings::safe_attack (the "game"
		// section of client.json) because a member of this screen cannot outlive the screen: it was re-seeded
		// from a literal every time the in-game screen was constructed, so every login threw the player's
		// choice away and the user read that as the setting not being retained (2026-09-08). Nothing is
		// mirrored back into a member here on purpose - one copy, in the settings struct, is what makes the
		// loaded value the value the very first frame draws from.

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
		dialog_manager m_dialogs;       // in-game dialog windows (Settings, Character, and the inventory)
		portrait_compositor m_portrait; // the character head portrait drawn inside the HUD portrait ring
		// the player's bag contents, fed to the open inventory window each frame. Replaced wholesale from each
		// inventory_update snapshot split by location: bag items free-float on the inventory window; equipped
		// items drive the character-sheet doll + slots. Both rebuilt wholesale on each snapshot.
		std::vector<panel_item> m_owned_items;
		std::vector<panel_item> m_equipped_items;
		// running: effective run = holding shift (m_context.shift_down) OR the latched toggle (Ctrl+R, stored in
		// m_context.game.run_toggle). Read only when a step STARTS (at a tile boundary), so it never flips mid-slide.
		// flips each running step so the kicked-up dust alternates sides (left/right footfall)
		bool m_run_dust_left_foot = false;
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
		// The local player's half of the footstep watch (every remote entity carries its own on
		// remote_entity::last_animation_step). -1 = never observed - see update_footstep_sounds.
		int m_player_last_animation_step = -1;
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
		// Ask the server to draw (combat) or sheathe (peace) the local player's weapon. THE POSE IS NOT SET
		// HERE: the server validates the request and answers with entity_status_changed, which is the single
		// path that moves our pose - for us exactly as for every observer. A refusal is silent (there is no
		// reject message for this), so a refused toggle simply leaves the pose where it was.
		void request_stance_change(bool combat);
		// Tell the server the local player turned in place (the right-hold facing path). Unlike the stance
		// toggle this is NOT an ask-and-wait: face_cursor has already turned the player locally, because a turn
		// is throttled and frequent and a round trip before the sprite moves would lag the twitchiest input in
		// the game. The server stays authoritative - a facing it refuses comes back as entity_facing_changed and
		// is applied over the local value. Only ever called when the facing actually CHANGED, so a held right
		// button does not re-send the same direction every throttle tick. No-op when not networked / not entered.
		void send_facing_change(std::uint8_t direction);
		// Ask the server to revive the dead player at their home-town spawn (no-op when not networked).
		void send_revive_request();
		// Answer the standing resurrection offer: true raises us where we lie, false clears it and nothing
		// happens. NEVER sent for a lapse - a timeout is the absence of an answer, not a "no". The message
		// names no offer; the session and the server's one-offer-per-player rule identify it.
		void send_resurrect_answer(bool accept);
		// Someone cast Resurrection on our corpse: put (or REPLACE) the Yes/No question on screen. Seen only by
		// the dead player - the caster is told neither the answer nor the silence, deliberately.
		void handle_resurrect_offer(const hb::shared::net::resurrect_offer& offer);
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

		// --- NPC dialogue (.claude/design/decisions/npc-dialogue.md) ---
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

		// --- chat (.claude/design/plans/completed/chat_system.md, phases 3 + 4) ---
		// The top-left faction log and the input line under it. Fed by the chat_message handler in
		// poll_network, sends through send_chat_request, and draws UNDER the HUD and the dialog windows.
		// Say lines never reach it: they are handed straight to m_say through its on_say seam.
		chat_overlay m_chat{m_context};
		void send_chat_request(hb::shared::net::chat_channel channel, const std::string& text);
		// --- say bubbles (.claude/design/plans/completed/chat_system.md, phase 5) ---
		// The overhead say lines, one queue per speaker. Drawn in the WORLD overlay pass beside the
		// nameplates and the damage numbers, so everything from the chat log upward covers them.
		say_bubbles m_say{m_context};
		// The point a speaker's bubble hangs from THIS FRAME: the entity's horizontal centre and its foot
		// anchor, in UI-logical units (the same camera / ui_width mapping the nameplate uses). False when
		// we do not know that entity - the local player included before it has an id.
		bool say_anchor(std::uint32_t speaker_id, double extra_seconds, float& center_x, float& foot_y);
		// Where an entity's FOOT ANCHOR lands in the crisp UI-overlay pass this frame, in UI-logical units.
		// THE ONE mapping every overlay anchored to a character goes through - the hover nameplate and the
		// say bubble both call it, so neither can drift from the sprite or from each other.
		void entity_overlay_anchor(const hb::shared::game::entity& subject, double extra_seconds,
		                           float& center_x, float& foot_y) const;

		// --- shop (.claude/design/plans/completed/shop-dialog.md, phase 3) ---
		// The kind of one of an NPC's offerings, resolved from the dialogue cache (the bar reports only the
		// offering id; the click router needs the kind to pick talk vs shop). talk when unresolvable - the
		// server validates the real kind regardless.
		[[nodiscard]] hb::shared::game::offering_kind offering_kind_of(std::uint32_t npc_guid,
		                                                               std::uint32_t offering_id) const;
		// Builds + wires the Shop window: every handler routes to a wire sender (the SERVER performs the
		// money/item moves and answers with inventory_update / shop_state); the sell/repair resolvers read the
		// live owned/equipped items, which carry per-instance durability and the cache sell price.
		[[nodiscard]] std::unique_ptr<dialog> make_shop_dialog();
		[[nodiscard]] std::unique_ptr<dialog> make_spell_book_dialog(); // dev: the effect-preview list

		// --- casting (see m_cast_spell_id / m_cast_arm / m_server_cast_seconds) ---------------------------
		// STEP 2 OF THE TWO-STEP CAST: the player clicked the target, so send the aim for the spell that is
		// already winding up (spell_release_request). It does NOT wait for the wind-up to finish - the whole
		// point of the split is that the aim click lands DURING it - and it does NOT disarm: an aim can be
		// refused, and a refused aim leaves the spell armed (spells.md 4.32, amended). THERE IS NO LOCAL
		// WIND-UP; everything the cast looks like arrives as spell_cast_begin / spell_cast_resolved.
		void cast_armed_spell(int screen_x, int screen_y);
		// STEP 1: the player picked the row, so ask the server to start winding this spell up
		// (spell_arm_request). Nothing local happens here - no pose, no circle, no voice, no root - because
		// the server decides whether the arm is allowed and answers with spell_cast_begin if it is.
		void arm_spell(const spell_arm& armed);
		// Start OUR OWN wind-up from the server's spell_cast_begin: root the caster, play the charge pose,
		// run the rune circle for exactly `charge_seconds`, and play the charge voice at its natural length.
		// The one and only wind-up a cast has, and the mirror of what handle_spell_cast_begin does to a
		// remote caster.
		void begin_server_wind_up(double charge_seconds, hb::shared::game::direction facing);
		// End our own wind-up early and settle the caster: the resolve, a refusal, a warp. Leaves the pose
		// alone when the player is dead (the dying animation owns it).
		void end_local_wind_up();
		// End everything the WIND-UP is putting out - the feet effect and the voice line - and drop both
		// handles. The one place that does it, so a cancel cannot silence the voice while leaving the circle
		// burning, or the reverse. Unconditional: a handle whose instance already retired matches nothing.
		void end_charge_output();
		// Whether a cast is winding up right now (the caster is rooted by the SERVER and cannot act).
		[[nodiscard]] bool is_charging_spell() const { return m_server_cast_seconds > 0.0; }
		// Put a caster's spell name over their head - the local player and every remote one alike (4.11).
		// Resolves the name through the cache (raw fallback) and adds the `!` at draw, never to the stored
		// string. A no-op for a spell the cache has never delivered.
		void announce_cast_name(std::uint32_t caster_id, std::uint16_t spell_id);
		// Drop the armed spell AND the spell book's highlight together. Both ends of a cast disarm - casting
		// consumes the spell, cancelling throws it away - and the book has to stop showing a row as armed
		// either way, or the highlight claims a state the screen no longer holds. Also the ONE reset point for
		// m_cast_cancel_echo_pending, since every route that ends a cast comes through here.
		void disarm_spell();
		// Whether the player still has a cast they can call off: armed and unaimed, aimed and waiting for the
		// resolve, or winding up with the arm already gone. After spells.md 4.35 point 4 that is every state a
		// cast can be in short of resolved, which is why the right button no longer has three branches.
		[[nodiscard]] bool has_cancellable_cast() const;
		// THE PLAYER GAVE THE CAST UP - a right-click, or a step they asked for (4.35b/c). Tears the local
		// state down UNCONDITIONALLY - wind-up pose, rune circle, charge voice, overhead name, arm state, book
		// highlight - and THEN sends spell_cancel_request. That order is a rule, not a detail: a local abandon
		// must never be gated on a server reply, or a dropped packet strands the character with no way out but
		// a logout. The server's spell_cast_cancelled comes back as confirmation, never as permission.
		void cancel_armed_cast();
		// Apply a refusal to the ARMED CAST, before it is shown as text. Three outcomes, and the difference is
		// the two-step cast's whole point: an AIM refusal walks the arm back to armed (the click was refused,
		// not the cast), an interruption or a fizzle ends the wind-up and disarms, and a refused ARM disarms a
		// row the server never armed. Every other notice is not about a cast and passes through untouched.
		void apply_cast_notice(hb::shared::net::notice_code code);
		// The Scan answer (spells.md 4.60): compose the caster's readout from a lang.json template, the four
		// numbers, and the target's name resolved through the content cache (raw on a miss). A SNAPSHOT, drawn
		// as a reading rather than as anything that keeps itself up to date.
		void handle_spell_scan_result(const hb::shared::net::spell_scan_result& result);

		// --- spells on the wire (protocol.h 0x00BB-0x00BF + 0x00C6 in, 0x00C3-0x00C5 out) ------------------
		// Ask the server to WIND THIS SPELL UP (step 1). No aim rides it - there is none yet - only the
		// caster's facing at the moment the row was picked. Silent no-op for an arm with no server spell
		// behind it (the dev Magic page), which keeps the effect-authoring harness working offline.
		void send_spell_arm(std::uint16_t spell_id, hb::shared::game::direction facing);
		// FIRE THE WOUND-UP SPELL at this aim (step 2). The aim is the only thing the client decides; this is
		// what makes the cast real, and everything the player then sees of it comes back as
		// spell_cast_resolved / spell_hit. Sent at most once per arm: the server drops a second release
		// against one arm as an anti-cheat signal, which is what m_cast_arm's released state exists to stop.
		void send_spell_release(std::uint16_t spell_id, std::uint32_t target_id, int tile_x, int tile_y,
		                        hb::shared::game::direction facing);
		// (There is no self-cast release here any more. It existed for spell_target::self spells, which have
		// nothing to point at, and world.db 0064 left the catalogue with none - so every spell's aim now comes
		// from the player's click and send_spell_release above is the only route it takes.)
		// DROP WHATEVER I HAVE ARMED (spell_cancel_request, 0x00C5). No payload: the session names the caster
		// and the server cancels that caster's cast, so there is nothing for the two sides to disagree about
		// and a cancel that races the resolve is a harmless no-op. Never sent on its own - it always follows a
		// local teardown, so the client is already free by the time this reaches the wire.
		void send_spell_cancel();
		// A wind-up started on a named caster. Runs for the message's OWN cast_ms - the authoritative number
		// for this cast - and drives a remote caster's charge pose and rune circle, which is what stops other
		// people's casts being invisible. On our own id it reconciles the prediction already running rather
		// than restarting it.
		void handle_spell_cast_begin(const hb::shared::net::spell_cast_begin& begin);
		// A cast landed: play its whole beat schedule. Each beat is a tile, an offset from the resolve and an
		// authored variant; its target_id is an ANCHOR for the numbers that follow, never a hit list, so a
		// beat naming an id we do not know still draws at its tile.
		void handle_spell_cast_resolved(const hb::shared::net::spell_cast_resolved& resolved);
		// A named caster's wind-up ended WITHOUT firing (spell_cast_cancelled, 0x00C6) - they cancelled, moved,
		// re-armed, took damage, died or warped. Takes down everything the wind-up put out on that caster, ours
		// and a stranger's alike: the rune circle, the charge pose, the voice and the overhead spell name. With
		// the aim window deleted (4.35a) a cancelled cast has no natural end, so without this the circle burns
		// for ever - and on our own caster the arm state is never released, which strands the player.
		void handle_spell_cast_cancelled(const hb::shared::net::spell_cast_cancelled& cancelled);
		// A spell struck a target: the flinch and the floating readout, scheduled onto the beat that anchored
		// it so the number lands with the ice rather than at the resolve.
		//
		// A FIELD TICK ARRIVES HERE TOO, carrying cast_id = the field's id. Nothing about that needed handling:
		// an unknown cast_id already means "no schedule names this target", which reads the number out at once
		// - which is exactly right for a hazard that struck someone standing in it this second.
		void handle_spell_hit(const hb::shared::net::spell_hit& hit);
		// ONE BURNING CELL of a persistent ground field entered our interest area, or was just placed there
		// (.claude/design/plans/ground_fields.md 8). The same message covers both, and `age_ms` is what tells them
		// apart: 0 plays the ignition, anything else joins the loop mid-cycle so walking back into view of a
		// burning wall does not re-light it.
		//
		// A FIELD IS A STREAMED WORLD OBJECT, not a beat. A beat is a one-shot render event with no lifetime
		// and no re-send, so a player arriving ten seconds after the cast would receive nothing at all - which
		// is invisible to exactly the observer a lingering hazard exists for. This follows the ground-item
		// pattern instead, per cell.
		void handle_ground_field_appeared(const hb::shared::net::ground_field_appeared& appeared);
		// A known field cell is gone. The REASON decides whether it dies on screen: expiry and an early
		// removal play the closing stage, leaving the interest area drops the instance silently.
		void handle_ground_field_vanished(const hb::shared::net::ground_field_vanished& vanished);
		// Replace an entity's status set from the wire. The message is the COMPLETE current list, so this
		// assigns and never merges; an empty list means nothing is on them.
		void handle_status_effects(const hb::shared::net::entity_status_effects& statuses);
		// End a remote caster's wind-up: stop the rune circle and settle the pose. Called when the cast
		// resolves, when the caster dies or vanishes, and on a warp - so a circle never outlives its caster.
		void end_remote_charge(remote_entity& caster);
		// The player's book rows, built from the spells CACHE (the server's numbers) filtered to what has
		// been learned, and greyed where the INT requirement is no longer met. In a debug build an empty book
		// falls back to the hand-written fixtures, which is how the layout stays exercised before anything is
		// learned - a learned spell always displays the server's values, never a fixture's.
		[[nodiscard]] std::vector<spell_book_entry> build_spell_book_rows() const;
		// Push freshly built rows into an OPEN book (a no-op when it is closed), so a spell learned - or the
		// spell cache arriving - shows without the player closing and reopening the window.
		void refresh_spell_book();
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

		// --- the magic shop: the spell book STUDYING (.claude/design/plans/completed/magic-shop.md sect. 5c.1) -----------------
		// It opens from a spell_shop offering exactly as a shop opens from a shop offering. spell_shop_open puts
		// the player's own book into study mode - opening it when it was closed - and the study ends when the
		// player closes the book (which leaves the teacher, as closing a shop does), on npc_interact_end, or on a
		// walk out of range, which the server answers with npc_interact_end. Ending leaves the player with what
		// they had before speaking to the teacher: a book that was open returns to normal mode, one the study
		// opened closes. The player's own book button never enters study mode.
		void send_spell_shop_open_request(std::uint32_t npc_guid, std::uint32_t offering_id);
		// Yes on the learn confirm: ask the teacher for this spell. Plays the request click through its sounds.hba
		// binding and remembers the spell, so the spell_learned answer can be spoken. A no-op once the study ended.
		void send_spell_learn_request(std::uint16_t spell_id);
		// spell_shop_open: close the conversation, disarm, and mint the book studying.
		void begin_spell_study(const hb::shared::net::spell_shop_open& open);
		// The study is over from the screen's side (npc_interact_end, or the book already closed by the player):
		// drop the shop state and return the book to where it was. `book_already_closed` = the player closed it.
		void end_spell_study(bool book_already_closed);
		// The finished study title - the teacher's name resolved through the content cache (raw on a miss).
		[[nodiscard]] std::string spell_study_title() const;
		// The rows a studying book draws: every spell the shop lists plus every spell the player knows, in the
		// book's order (circle, then id), each unknown row's state computed from the player's own INT, SPI and gold.
		[[nodiscard]] std::vector<spell_book_entry> build_spell_study_rows() const;
		// ONE BOOK ROW FROM ITS CACHE ROW - the single place a row is built, known or not, so an unknown row's
		// tooltip quotes this character's scaled figures exactly as a known row's does.
		[[nodiscard]] spell_book_entry make_spell_book_entry(const hb::shared::net::spell_cache_row& row) const;
		// A learn answer, spoken: the event line from lang.json (one per result), and the learned sting on success.
		void announce_spell_learn_result(std::uint16_t spell_id, hb::shared::game::spell_learn_result result);
		std::uint32_t m_spell_shop_npc_guid = 0; // the teacher whose study is open (0 = not studying)
		std::vector<hb::shared::net::spell_shop_row> m_spell_shop_rows; // the teacher's list, in its order
		bool m_study_opened_book = false; // the book was closed when the study began, so ending it closes the book
		std::uint16_t m_pending_learn_spell_id = 0; // the learn asked for and not yet answered (0 = none)

		// Applies the server's verdict on a refused step. The REASON decides whether the journey survives:
		// an occupancy loss (blocked_entity / blocked_terrain) is "someone got there first", so the goal is
		// kept and re-pathed from the authoritative tile; every other reason is an authority correction the
		// client accepts without re-planning. A correction under one tile is GLIDED back over a step-time
		// rather than teleported mid-slide, and the pose settles stance-aware instead of being forced to peace.
		void reconcile_reject(int x, int y, std::uint8_t direction,
		                      hb::shared::net::move_reject_reason reason);

		// The single viewer: owns the world<->screen transform and the eased follow. It tracks the player
		// by default; the debug free-cam detaches it (see m_free_cam).
		camera m_camera;

		// The world light (the map-anchored lamp every shadow projects from). Sized to the map on load;
		// steered each frame by the server's day/night clock (or a map's pinned time); wobble advanced in
		// update().
		light_source m_light;
		// The same illumination the light layer draws, sampled onto a coarse world-anchored grid so it can be
		// asked "how lit is this spot" BEFORE the world draws - which the layer cannot answer, being a texture
		// composited after every sprite is already down. It is what lets light reach a sprite at that sprite's
		// own depth instead of washing the finished frame uniformly. Rebuilt each frame from the SAME emitters,
		// so the two can differ only in resolution, never in who is emitting.
		light_field m_light_field;
		// (the frame's LOAD counters moved into the DEF_CLAUDE_TESTING block above, next to m_last_tiles_drawn:
		// their only reader is the perf overlay, which is guarded, so a release build was carrying them for
		// nobody. See the note there for why the emitter count is now read straight off m_lights.)
		// This frame's emitters. Everything that lights the world declares itself here and nowhere else, so
		// the light layer and the field are provably reading the same set rather than each gathering its own.
		light_controller m_lights;
		// the current map's lighting environment (map_environments.json): indoor maps pin the light to
		// plain noon, always-night maps to the moonlit dark; cycle maps follow the clock. Set on map load.
		map_environment::map_light m_map_light = map_environment::map_light::cycle;
		// The sky: clouds + rain + lightning (weather.h), SERVER-DRIVEN - world_clock and map_weather
		// messages land in these targets and update() applies them each frame; cloud positions and drop
		// timing stay client randomness. Sheltered maps (indoor/underground per map_environments.json)
		// ignore the weather entirely. Until the first push the defaults hold (noon, clear).
		weather_system m_weather;
		// THE WORLD CLOCK IS RUN LOCALLY, CORRECTED BY THE SERVER - it is not a value the pushes assign.
		// The server re-sends world_clock on a fixed wall-clock cadence (a few seconds) that does NOT scale
		// with the configured cycle length, so assigning t on each push stepped the entire sky - sun
		// position, day curve, shaft strength, shaft/cloud colour - in discrete jumps and left it frozen in
		// between. Invisible across a 10-minute day (hundreds of steps); plainly stair-stepped once the day
		// is shortened. So update() advances t every frame at the CURRENT PHASE's rate and each arriving
		// push is folded in as a correction (advance_world_clock / apply_world_clock).
		double m_sky_time01 = light_default_time; // the world clock's t, advanced locally between pushes
		// The pace the last push declared, in REAL seconds per phase. t does not move at a constant rate:
		// day and night are given separate durations, so the rate changes at each boundary. Zero means the
		// server has not told us yet (no push since entry) or that phase has no configured length - either
		// way the local advance HOLDS through it rather than inventing a pace.
		double m_sky_day_seconds = 0.0;
		double m_sky_night_seconds = 0.0;
		// The correction in flight: how much of t is still owed to the last push, and over how much real
		// time it is being handed over. Easing a small delta instead of assigning it is what keeps the
		// push from reintroducing the very step the local advance exists to remove.
		double m_sky_time_correction = 0.0;
		double m_sky_correction_seconds = 0.0;
		double m_sky_clouds01 = 0.0;              // the server's levels for THIS map
		double m_sky_weather01 = 0.0;
		// The latest map_weather PUSHED for each map name, raw wire units (0..255). A warp's destination
		// weather rides the same flush as world_warp (world_runtime.cpp perform_warp) and can arrive while
		// m_map_name still names the map being LEFT - it only flips at the fade midpoint (apply_warp), and a
		// fresh spawn has the same ordering gap. The live handler alone drops anything addressed to a name
		// that has not taken effect yet, so every push is cached here regardless of match; apply_warp and
		// apply_spawn pull their destination's entry once the name actually changes instead of waiting for a
		// push that may not come again soon (the server only re-pushes on entry, warp, or a change).
		std::unordered_map<std::string, std::pair<std::uint8_t, std::uint8_t>> m_pending_weather_by_map;
		// Applies m_pending_weather_by_map's entry for m_map_name (if any) to m_sky_clouds01/m_sky_weather01.
		// Called after m_map_name is assigned in apply_spawn and apply_warp.
		void apply_pending_weather_for_current_map();
		// One frame of the local clock: t moves at the CURRENT phase's rate (day and night have separate
		// real durations), crossing at most one boundary per step, and whatever correction is still owed
		// from the last push is handed over across its window. Wraps at midnight in both directions.
		void advance_world_clock(double step_seconds);
		// One world_clock push, folded in rather than assigned. Takes the wire values so this header keeps
		// no dependency on the protocol; the decode of time_scaled is the shared clock contract.
		void apply_world_clock(std::uint16_t time_scaled, std::uint16_t day_seconds,
		                       std::uint16_t night_seconds);
		// the in-world time-of-day ambiance bed: crossfades dawn/day/night nature beds against m_sky_time01
		// each frame (separate from the front-end menu bed the sound_manager owns).
		ambient_director m_ambient;
		// the baked spell/combat effects (effects.hba) + the spell-book preview harness: a selected effect is
		// "armed" here, then the next world click plays it at that tile (.claude/design/effects.md).
		// The effect catalogue + its baked lightmaps, OWNED BY THE GAME and loaded once on the LOADING SCREEN
		// (like object_sprites/object_shadows). It used to be a member here, which meant the per-pixel lightmap
		// bake ran on map entry - the placement the user ruled out, because that is not where the game shows a
		// progress bar.
		effect_player& m_effects;
		std::string m_cast_effect_id; // the armed raw effect (empty = not casting one)
		// the spell-book's blend override for the effect cast (nullopt = use the effect's JSON default_blend);
		// the Additive/Alpha/None buttons set it, Default clears it.
		std::optional<effect_player::blend_mode> m_cast_blend_override;
		// the data-driven magic layer (data/spells.json), built from the effect blocks above. An armed spell
		// (m_cast_spell_id) casts at the next world click - mutually exclusive with an armed effect.
		spell_player m_spells{m_effects};
		std::string m_cast_spell_id; // the armed spell display_id (empty = no spell armed)
		// data/statuses.json (also inside effects.hba): the client's per-status presentation - which statuses
		// cast a colour over the entity holding them and how strongly, and which end of the entity a status's
		// aura hangs at. Loaded beside the spell catalogue; read by advance_status_overlay (the colour) and
		// push_status_auras (the anchor), both of which key it on the status's internal_name.
		status_overlays m_status_overlays;
		// THE KEY AUDIT'S WATERMARK - the content cache generation the last audit ran against, so it re-runs
		// exactly when the status catalogue changes and at no other time. 0 is "never audited", and the cache
		// generation starts above it on its first rebuild, so a client that never receives the statuses
		// resource never audits and never reports a drift it cannot actually see.
		std::uint64_t m_status_key_audit_generation = 0;
		// the weather's ground probe: maps a view pixel to "is there walkable ground here?" - rain
		// streaks, splashes, and lightning patches show over walkable tiles only
		[[nodiscard]] ground_probe rain_ground_probe() const;
		// THE BAKED RADIAL FALLOFFS the light pass draws with, lazily built on the first night frame.
		// The plain cubic taper: the outer FIELD of a lamp's ground light, the player's focus light, and both
		// tiers of a visible source (its halo and its core).
		std::unique_ptr<texture> m_soft_glow;
		// the strip a path emitter's ribbon is drawn with: bright on the axis, fading either side
		std::unique_ptr<texture> m_channel_glow;
		// scratch for the channel ribbon's thinned spine, kept between frames so a bolt allocates nothing
		std::vector<world_point> m_channel_spine;
		// and its MITRED NORMALS, one per spine point, for exactly the same reason. This was a local
		// std::vector built four lines under m_channel_spine - so a bolt that was deliberately given a
		// persistent buffer for one of its two per-point arrays still allocated and freed the other one on
		// every draw, of every channel, of every frame (a strike declares two path emitters, and each is drawn
		// once in the multiply layer and again in the over-expose one).
		std::vector<world_point> m_channel_normals;
		// PROJECTION CONE masks, one per (angle, softness, tier shape). Baked on demand and kept: the facing is
		// applied by rotating the quad, so one bake serves every direction and a town's handful of distinct
		// fittings needs a handful of textures rather than one per lamp. The TIER is in the key because a cone
		// is an angular mask over a tier's own radial falloff, and the field and the beam have different ones -
		// see cone_glow_for for what sharing a texture between them cost.
		std::map<int, std::unique_ptr<texture>> m_cone_glows;
		// One cone mask for an emitter's authored angle at ONE tier's radial curve, baked on first use.
		// `tier_bucket` is a beam rung (0..beam_ladder_steps-1, each carrying that rung's plateau at
		// pool_beam_power) or cone_field_bucket for the field's plateau-less taper - the definition is the only
		// place that maps a bucket back to those two numbers, so the cache key cannot name a different shape
		// than the texture holds. Null when the emitter throws everywhere (360 degrees), which is the ordinary
		// flame and wants the plain radial glow instead; that is the ONLY null, since the bake itself throws
		// rather than returning nothing.
		[[nodiscard]] const texture* cone_glow_for(renderer& target, const light_emitter& emitter, int tier_bucket);
		// The BEAM - the bright bounded footprint inside the field. A LADDER rather than one texture because
		// the beam's plateau (how much of it holds full strength before the rim, which is what gives light an
		// edge) is derived from how hard the emitter is burning, and that cannot ride as a uniform without a
		// fragment shader - so the curve is quantised into a handful of textures and the draw picks one.
		std::vector<std::unique_ptr<texture>> m_beam_ladder;
		// This frame's depth-sorted renderables. A MEMBER only so the shadow pass and the sprite pass can
		// read one list; it holds raw pointers into m_map_objects and the entity streams, so it is rebuilt by
		// build_draw_items every frame and must never be read across frames.
		std::vector<draw_item> m_draw_items;
		// The resolved worn lists this frame's players point into (draw_item::worn_index). A pool rather than
		// a member per item so the vectors keep their capacity across frames: build_draw_items clears the
		// entries it reuses instead of freeing them, which is what stops a screen of players re-allocating a
		// list per player per frame. Rebuilt every frame with m_draw_items and never read across frames.
		std::vector<std::vector<equipped_visual>> m_worn_pool;
		// ILLUSION'S STAND-IN BODIES (draw_item::disguised). One entry per disguised player on screen this
		// frame, each a copy of that player's own pose wearing the local player's look, so the sprite pass,
		// the shadow pass and the depth stamp all read one consistent disguised body rather than three
		// versions of the swap. unique_ptr rather than a plain vector of players because draw_item holds a
		// RAW POINTER into this pool and the pool grows as more disguised players come into view - a
		// vector<player> would reallocate and leave every earlier item pointing at freed storage.
		// Rebuilt with m_draw_items every frame and never read across frames.
		std::vector<std::unique_ptr<hb::shared::game::player>> m_disguise_pool;
		// Resolved ONCE per aura display_id, the first frame that aura is seen, and never again: every lookup
		// into effects.json is keyed by string and allocates, and this one would otherwise run per aura per
		// entity per frame. unordered_map is chosen for its POINTER STABILITY - m_status_auras below holds a
		// pointer to a value and a view of a key, and neither may move when a later aura is inserted.
		std::unordered_map<std::string, status_aura_art> m_status_aura_art;
		// This frame's status auras (draw_item::aura_index points in here). Rebuilt with m_draw_items and
		// never read across frames - it holds a raw pointer to an entity the streams own.
		std::vector<status_aura_draw> m_status_auras;
		// This frame's static electricity (push_status_auras gathers it, draw_status_statics draws it). Rebuilt
		// with m_draw_items and never read across frames, for the same reason m_status_auras is not.
		std::vector<status_static_draw> m_status_statics;
		// The one drawer every crackling body shares - it holds only its strip texture and scratch paths.
		static_electricity m_static_electricity;
		// THE GLOBAL AURA CLOCK, and global is the point: every aura on screen takes its frame from this one
		// number, so two shielded players pulse together. Per-entity clocks would drift into a shimmer.
		double m_status_aura_seconds = 0.0;
		// the ambient-life clock: drives the tree canopy sway and the fireflies' orbits/blink
		double m_ambient_life_seconds = 0.0;
		// THE SWITCH. An object's light is ON or OFF - it does not have a brightness that tracks the hour
		// (user, 2026-07-29: "light emissions on objects should have an on and off switch, regardless of the
		// day or night time"). A lit lamp burns at its authored brightness whatever the sky is doing; this
		// says only whether it is lit. Nightfall is what currently throws it, but nothing downstream knows
		// that, so anything else could throw it later without touching a single emitter.
		// Held as STATE rather than recomputed, because throwing it has hysteresis - see
		// gather_object_lights.
		bool m_object_lights_on = false;

		// Draws a tree with its canopy sway: horizontal bands sheared by a height-scaled wave, the
		// trunk pinned at the base.
		void draw_swaying_tree(renderer& target, sprite& sheet, std::size_t frame_index,
		                       const hb::shared::sprite_sheet::sprite_frame& frame, float art_left, float art_top,
		                       double time, double phase);
		// Draws one firefly: its 1px trail, then the head. The bugs still fly and still draw; the tiny
		// night glow each one used to add to the light layer went with the other bespoke emitters.
		void draw_firefly(renderer& target, float art_left, float art_top, double tree_phase, int bug,
		                  double time, const hb::shared::sprite_sheet::sprite_frame& frame,
		                  const fireflies::spot& head);

		// The shadow projection at a world point. Every local light that could claim a caster is gone, so
		// this is now the celestial light (sun or moon) alone; it stays a seam of its own because the field
		// will hand shadows back to local emitters once they are rebuilt into it.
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
		// The bottom action bar's own press. Offered BEFORE the dialog stack (handle_event) because the bar
		// draws above every normal-tier window: hit-test order has to follow draw order, or a window dragged
		// under the bar swallows clicks on buttons drawn on top of it. Returns true when the bar took it.
		bool handle_hud_press(const event& incoming);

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

		// pixel-perfect entity hit-testing (cursor -> actual silhouette, with a margin) for hover +
		// targeting; lazily caches each creature kind's and each player sex's alpha masks. Also yields the
		// silhouette top so name labels and damage numbers anchor just above the sprite.
		entity_hitmask m_hitmask;
		// the streamed entity currently under the cursor (object id; 0 = none) - a hover affordance and the
		// click-to-attack / click-to-talk target. Always equal to m_cursor_pick.id; kept as its own member
		// because plenty of call sites only want the id.
		std::uint32_t m_hovered_creature_id = 0;
		// THE frame's pick (see cursor_pick above). Resolved once per simulation step by update_cursor_pick,
		// then read - never recomputed - by the nameplate, the cursor frame and the held-action resolve.
		cursor_pick m_cursor_pick;
		// The frame's SELF verdict for the same point (see self_pick above), resolved beside the pick so the
		// cursor art, the held action and the click all answer "is our own body what is drawn here?" from ONE
		// hit test per step rather than three, and can never disagree about it.
		self_pick m_cursor_self;
		// floating combat damage numbers: each rises from a foot world position and fades over its lifetime.
		// The font (decorative script face vs default bold TTF) is the live graphics setting, read each draw.
		struct damage_number
		{
			int amount = 0;
			double world_x = 0.0; // foot anchor in world pixels, fixed at spawn (the number rises from here)
			double world_y = 0.0;
			double age_seconds = 0.0;
			bool is_heal = false; // a heal (HP gain) draws green "+N" instead of the damage "-Npts"
			// WHETHER A SPELL MADE THIS READOUT: the impact's from_spell, which is spell_hit.spell_id != 0.
			// It, and never the element, picks the element ink over the melee ochre - 0 is Magic now, a real
			// element (.claude/design/plans/spells.md 4.73b), so no element value is left that means "not a spell". A
			// swing, a pool push and a status tick all leave it false.
			bool from_spell = false;
			// The spell's element, which tints the FIGURE when from_spell (ui_colors::element_color): a Blizzard
			// reads as ice rather than as the melee ochre. Unread otherwise - and unread for a label.
			hb::shared::game::damage_element element = hb::shared::game::damage_element::magic;
			// Drawn INSTEAD of the number when set - "Resisted" / "Immune". A resisted spell has no number,
			// and drawing nothing would make a resist indistinguishable from the spell not firing at all.
			// A LABEL IS ALWAYS NEUTRAL INK (spell_word_color, spells.md 4.75), whatever element the spell
			// carries: the element ink says what hurt you, and these words are the report that nothing did.
			std::string label;
			// WHICH TARGET this readout belongs to, how far up that target's column it starts, and how tall it
			// is. All three are fixed at spawn (next_damage_stack_offset) and never revisited: every number
			// rises at the same rate, so one offset applied once keeps the whole stack apart for its whole
			// life. `height` is carried rather than re-derived for two jobs - the column stacks by ACTUAL
			// heights (a prominent figure and a low one can land on one target in the same instant), and the
			// pair (stack_offset + the rise at this age, + height) is the live extent the next readout's slot
			// search tests against.
			// Both are pre-world-scale logical px, like damage_number_rise_pixels.
			std::uint32_t anchor_id = 0;
			float stack_offset = 0.0f;
			float height = 0.0f;
			// WHICH OF THE TARGET'S THREE COLUMNS this figure sits in, and how far out of the head's centre
			// line it is pushed to get there (centre-to-centre, magnitude only - the side supplies the sign).
			// Both are fixed at spawn beside stack_offset, for the same reason: the whole cluster has to hold
			// its shape for the readout's life rather than shuffle under it. `side_offset` is 0 for the centre
			// column, which is what every readout that is not a splash spell hit uses.
			//
			// A pre-world-scale logical px like stack_offset and height, so it is a WORLD distance: the side
			// columns close in as the camera zooms out, exactly like the figures they separate.
			readout_column column = readout_column::centre;
			float side_offset = 0.0f;
			// A splash figure is drawn in a smaller face (damage_number_splash_scale). Carried rather than
			// re-derived from the column so the style helper is asked the same question at spawn and at draw.
			bool splash = false;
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
		// spell cast hold: while > 0 the caster must stand still. The hold is the spell's authored cast_seconds
		// when it sets one, else derived from how long its jitter chain streams for. Movement is blocked
		// (issue_move_to + advance_along_path); counts down in update(). 0 = free to move - either an unjittered
		// instant spell, or one that authors cast_seconds 0 to stay castable on the move.
		double m_cast_lock_seconds = 0.0;
		// --- the wind-up (the SERVER'S, and the only one there is) ----------------------------------------
		// The world.db spell id behind the armed display id, carried alongside it because the two answer
		// different questions: the string picks the LOCAL visual, the number is what the cast request puts on
		// the wire. 0 = no server spell behind this arm (the dev Magic page), in which case the local visual
		// still plays at the click and nothing is ever sent.
		std::uint16_t m_cast_spell_row_id = 0;
		// WHERE THE ARMED SPELL IS IN THE TWO-STEP CAST (spells.md 4.32, amended). It is not derivable from
		// the wind-up: an aim click may land while the wind-up still runs (that is the point of the split) and
		// a release may equally land long after it has ended, since an arm no longer expires (4.35a).
		//
		// The state that earns its keep is `released`. The server DROPS a second release against one arm,
		// silently, as an anti-cheat signal - so once the aim is on the wire the client must swallow further
		// world clicks until the server answers, rather than sending an aim it knows will be discarded.
		enum class spell_arm_state : std::uint8_t
		{
			none,     // nothing armed
			armed,    // the arm request is out (or the arm is local-only): the next world click carries the aim
			released, // the aim is on the wire: waiting for spell_cast_resolved or a refusal
		};
		// none whenever m_cast_spell_id is empty. An AIM REFUSAL (out_of_range / no_valid_target /
		// magic_forbidden) walks this back from released to armed rather than clearing it: the refusal refuses
		// the CLICK, never the cast, and the player re-clicks without burning another wind-up.
		spell_arm_state m_cast_arm = spell_arm_state::none;
		// A spell_cast_cancelled we ASKED FOR is on its way back (spells.md 4.35). The message names only a
		// caster, so it cannot say who caused it, and there is exactly one case where that matters: a re-arm
		// cancels the previous cast and arms the new one from ONE spell_arm_request, so the cancel arrives with
		// the player's new selection already in m_cast_arm and clearing it would throw that selection away.
		//
		// A bool rather than a count, and it fails in the SAFE direction deliberately - losing it costs one
		// re-pick, holding a stale one could cost a stranded character. So it is dropped whenever nothing local
		// is left to protect, reset by disarm_spell on every route that ends a cast, and NEVER consulted by a
		// local abandon: cancel_armed_cast frees the client first and tells the server second, so no dropped or
		// unanswered packet can leave the player unable to move, attack or re-arm.
		bool m_cast_cancel_echo_pending = false;
		// THE WIND-UP'S OWN OUTPUT, held by handle so it can be ENDED with the wind-up rather than playing
		// itself out over an abandoned cast (IS-0011). Both are dropped (not stopped) when the wind-up
		// completes on schedule or the cast fires: the circle was paced to fill exactly that window, and the
		// voice plays its natural length, which can run past it (spells.md 4.82). invalid_* = nothing in
		// flight, and stopping that is a no-op.
		effect_handle m_charge_effect = invalid_effect_handle;
		voice_handle m_charge_voice = invalid_voice_handle;
		// OUR CASTER'S WIND-UP, and there is exactly ONE per cast: it runs from spell_cast_begin (the server
		// starts its wind-up when the request lands) to spell_cast_resolved, and during it the SERVER roots
		// the caster and rejects moves. There is deliberately no local prediction beside it - selecting a
		// spell in the book only ARMS it, so the player never sees a wind-up the server has not approved, and
		// the client never roots a caster the server has not rooted. > 0 = winding up.
		//
		// This is NOT m_cast_lock_seconds above. That one holds a caster still while a purely LOCAL cast (the
		// dev Magic page) streams its visuals out; this one is the real cast's approved window.
		double m_server_cast_seconds = 0.0;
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
		//
		// The queue carries the FLINCH too, so it is scheduled for every attack_event that lands, including
		// fights the local player is not in - a bystander must still see the struck target recoil. Only the
		// NUMBER is the local player's business, so show_number gates that one step and nothing else.
		struct pending_impact
		{
			std::uint32_t target_id = 0; // whose head the number floats over (looked up at spawn time)
			int amount = 0;
			double remaining_seconds = 0.0;
			// false for a fight between two other parties: the flinch still plays, the number does not draw
			bool show_number = true;
			// a healing payload (spell_hit carries healing as a NEGATIVE amount) reads green "+N"
			bool is_heal = false;
			// A RESISTED or IMMUNE spell does not stagger its target: nothing landed on them, so the word is
			// the whole feedback. A swing and a landed payload both keep the flinch.
			bool flinch = true;
			// CAME FROM A SPELL, set from spell_hit.spell_id != 0 and from nothing else. A swing never sets it,
			// and neither does a periodic status tick, which rides spell_hit with spell_id 0 (protocol.h). The
			// element cannot answer this any more - 0 is Magic (.claude/design/plans/spells.md 4.73b) - and cast_id
			// cannot either, because a tick carries cast_id 0 as well.
			bool from_spell = false;
			// ...and that spell's element, which tints the number (ui_colors::element_color) instead of the melee
			// ink. Read only when from_spell: a tick's element byte is unread on the wire and unread here. Never
			// read for a resist or an immunity word, which draws neutral whatever the element (spells.md 4.75).
			hb::shared::game::damage_element element = hb::shared::game::damage_element::magic;
			// spell_hit.splash, carried through the impact queue untouched: the readout is scheduled at the
			// blow's wind-up and only spawns when the strike lands, so the flag has to survive that wait. A
			// swing never sets it - a melee blow has no footprint to be at the edge of.
			bool splash = false;
			// A DAMAGING SPELL THE TARGET SURVIVES, so the recoil it starts also sounds the hit: the hand-attack thud
			// and the target's own voice (restart_recoil_sounds). Only spell_hit sets it - a swing sounds at its
			// attack_event, and a kill plays the dying voice instead.
			bool hit_sounds = false;
			// Text shown INSTEAD of a number - a resist and an immunity have no number to show, and showing
			// nothing at all is exactly the silence spell_hit_result exists to end. Empty = draw the number.
			std::string label;
			// The cast this impact came from, 0 for a melee swing. MEASURED ORDERING: the server sends
			// spell_hit BEFORE spell_cast_resolved for the same cast, so the beat schedule an impact wants to
			// be timed against does not exist yet when the impact is queued. It is carried here so the resolve,
			// arriving in the SAME pump, can go back and place this impact on the beat that anchored it.
			std::uint32_t cast_id = 0;
		};
		std::vector<pending_impact> m_pending_impacts;
		// A spell hit's recoil sounds, waiting on the frames 1999 played them on (restart_recoil_sounds). At most
		// ONE entry per target, because a new recoil on that target replaces whatever its last one had not played.
		struct pending_hit_sounds
		{
			std::uint32_t target_id = 0;
			double thud_seconds = 0.0;  // until the hand-attack thud, the recoil's frame 4
			double voice_seconds = 0.0; // until the target's own voice, frame 5
			bool thud_played = false;
		};
		std::vector<pending_hit_sounds> m_pending_hit_sounds;

		//=========================================================================
		// Spells - the wire side (.claude/design/plans/spells.md, protocol.h 0x00BA-0x00BF)
		//=========================================================================
		// EVERY spell the character has learned, by world.db id. Delivered as a burst of spell_learned at
		// world entry (one per known spell, in the same flush as world_enter_response) and again on each
		// later acquisition. It is ADDITIVE and never revokes: learning is permanent (4.17), so there is no
		// "book cleared" signal to handle. Castability is DERIVED - learned AND INT >= the cached
		// required_int - and never stored, so losing the INT greys the row without unlearning anything.
		std::unordered_set<std::uint16_t> m_learned_spells;
		// The book is minted by a factory when it opens, so it has to be told when its source changed: a
		// spell_learned arriving, or the spells cache being delivered. Set by either, consumed in update().
		bool m_spell_book_dirty = true;
		std::uint64_t m_spell_cache_generation = 0; // content_cache::generation last built from
		// The refresh update() is about to run is (at least in part) because of a LEARN, not a stat or gold
		// change or the cache arriving - those also set m_spell_book_dirty above through the same handlers, and
		// nothing at the single refresh_spell_book() call site could otherwise tell them apart. Set alongside
		// m_spell_book_dirty in the spell_learned(learned) branch only; consumed (and cleared) by
		// refresh_spell_book, which threads it into set_spells as `after_learn` so a studying book's
		// auto-advance (magic-shop.md 5c.1, PM amendment 2026-09-15) fires only for the trigger the design
		// actually names, never for a page the player is simply reading when their gold or stats move.
		bool m_spell_study_advance_pending = false;

		// ONE resolved cast still waiting to be spoken for. spell_cast_resolved carries the whole beat
		// schedule; the spell_hit messages that follow carry the numbers, and nothing on a hit says WHEN in
		// the schedule its target was struck. This maps a hit back onto the beat that anchored it, so an ice
		// corridor's damage number appears with the ice that caused it rather than all at the resolve.
		//
		// Kept as a small list rather than a map: casts are few, short-lived and scanned once per hit.
		struct resolved_cast
		{
			std::uint32_t cast_id = 0;
			double age_seconds = 0.0; // retired once it outlives its own schedule (see spell_cast_memory_seconds)
			// (target id -> the earliest beat offset naming it), in beat order. A beat's target_id is an
			// ANCHOR, never a hit list: an id absent here simply means no beat named that target, and the
			// hit then lands at once.
			std::vector<std::pair<std::uint32_t, double>> anchors;
		};
		std::vector<resolved_cast> m_resolved_casts;
		// The local player's own status set, the twin of remote_entity::statuses. Same rule: the message is
		// the complete list, so this is replaced whole and never merged.
		std::vector<hb::shared::net::active_status_entry> m_player_statuses;
		// the local body's own overlay fades (the treatment and the veil over it, spells.md 4.76) + status
		// revision - the fields remote_entity carries, for the one entity that is not in m_remote_entities
		status_overlay_fade m_player_status_fade;
		status_overlay_fade m_player_status_veil_fade;
#ifdef DEF_CLAUDE_TESTING
		// THE HELD AGENT PREVIEW (agent_preview_status): a borrowed pointer into m_status_overlays' map,
		// which never erases, so it stays valid for the life of the screen. nullptr - the only state a
		// release build can be in, because nothing sets it there - means "resolve the local body from the
		// server's list", which is every real session.
		const status_overlay* m_agent_preview_overlay = nullptr;
		// Which record that is, so the reply and the log can name it back. Held separately rather than
		// searched for, because the map is keyed by name and the value carries none.
		std::string m_agent_preview_status_name;
#endif
		std::uint32_t m_player_statuses_revision = 0;
		// When the last entity_status_effects for the local player was TAKEN DELIVERY OF. Every countdown
		// derived from that message is an absolute deadline measured from here rather than a value stepped
		// down per frame - see status_icon_bar.h for why a per-frame subtraction loses time across a hang.
		std::chrono::steady_clock::time_point m_player_statuses_received_at{};
		// The icon row above the action bar, drawn from m_player_statuses. It lays out in HUD-LOCAL space and
		// the render maps it through the frame's own hud_transform, so it scales and re-centres with the bar.
		status_icon_bar m_status_icons{m_context};
		// Which m_player_statuses_revision the row was last laid out from. The layout is a MEASURE pass over
		// the live set, so it runs when that set changes rather than every frame.
		std::uint32_t m_status_icons_revision = 0;
		// The slot the cursor is resting on this frame (-1 = none), resolved once in the HUD render pass and
		// reused by the tooltip draw that happens later, after the modals - so the hit test and the tooltip
		// cannot disagree about which icon is hovered.
		int m_status_icon_hover = -1;
	};

} // namespace hb::client
