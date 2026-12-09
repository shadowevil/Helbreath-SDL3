#pragma once

#include "ambient_director.h"
#include "ui_slots.h" // ui_widgets::interaction_indicator_frame_count - the indicator cycle length
#include "camera.h"
#include "chat_overlay.h"
#include "lang.h" // lang::fraction_text - the HUD bars' read-outs
#include "social_book.h" // the friends and ignore lists the chat dialog's Social tab reads (HB-0563)
#include "mail_book.h"   // the inbox, the letter being read and the one being written (HB-0605)
#include "mail_icons.h"  // the mail sender icons (HB-0605)
#include "critical_static.h" // the static along a critical strike's path (HB-0365)
#include "set_shadow_trail.h" // the Dark Knights set's smoke trail and shimmer
#include "destination_aim.h" // the aim patch of a destination spell (HB-0411)
#include "dialog.h"
#include "dialogs.h" // spell_book_entry (the rows the screen builds from the cache + spell_learned)
#include "item_use_state.h"
#include "object_animations.h" // the map-object animation table (trees, campfire)
#include "object_draw_layers.h" // which map objects draw in the ground pass (HB-0803)
#include "object_shadows.h"    // which map objects cast and the knobs shaping each shadow (HB-0540)
#include "effect_player.h" // spell/combat effect playback + effect_handle (the stoppable wind-up)
#include "entity_hitmask.h"
#include "entity_renderer.h" // equipped_visual (the worn-piece unit build_worn yields)
#include "fireflies.h"
#include "gm_tag_art.h" // the GM-mode tag on the character and in the chat log (HB-0479)
#include "font_cache.h" // font_face - the floating readouts name the face they resolve their atlas from
#include "game_settings.h" // stat_value_format / exp_value_format (the HUD bar text formatters)
#include "graphics_settings.h"
#include "perf_panel.h" // the Debug performance panel (gated internally by DEF_CLAUDE_TESTING)
#include "character_profile.h" // the saved spell slots (HB-0633, HB-0787)
#include "keybindings.h" // input_action, key_combo (HB-0633 hotkeys)
#include "alchemy_dialog.h" // alchemy_view (the open cauldron's state, HB-0834)
#include "cooking_dialog.h" // cooking_station_view (the open station's window state)
#include "inventory_panel.h" // panel_item (the shared item-surface unit) + the static item tooltip
#include "light_controller.h" // the frame's emitter list - what every light declares itself to
#include "light_emitters.h"   // the authored fixture lights (objects, tiles, map spots)
#include "light_field.h"      // the per-sprite sampling of the same emitters the light layer draws
#include "light_source.h"
#include "map_environment.h"
#include "minimap.h"
#include "npc_dialogue_bar.h"
#include "pet.h" // a pendant's pet and its art (HB-0437)
#include "portrait.h"
#include "puff_trail.h" // the staggered fading puffs a status display leaves behind (HB-0409)
#include "say_bubbles.h" // the overhead say lines (chat phase 5) - fed off chat_overlay::m_on_say
#include "screen.h"
#include "settings_controls.h" // hover_dwell - the shared hint dwell the action-bar tooltips rest on
#include "shadow.h"
#include "sound_bindings.h" // what plays each sound (creature/action, weapon class, named events)
#include "sound_manager.h" // voice_handle (the wind-up voice, stopped with the wind-up)
#include "spell_player.h"  // the data-driven magic layer (spells composed from effect blocks)
#include "special_ability_indicator.h" // the worn special-ability item's timer slot (HB-0857)
#include "status_icon_bar.h" // the status icon row above the action bar (+ its hover tooltip)
#include "status_feed.h"     // the top-centre status feed (HB-0480)
#include "status_overlays.h" // the colour a status casts over the entity carrying it (spells.md 4.47)
#include "fishing_bobber.h"  // the bobbers on the water, ours and other players' (HB-0715)
#include "tap_marker.h"      // the ring on the ground at a walk click (HB-0400)
#include "teleport_smoke.h"  // the smoke over teleport tiles (HB-0348)
#include "tile_overrides.h" // the debug teleport editor overrides (HB-0753); gated internally
#include "grass_look_presets.h" // the debug grass look menu's presets (HB-0823); gated internally
#include "object_footprint_overrides.h" // the Object Editor's footprint overrides (HB-0755); gated internally
#include "object_pivot_overrides.h" // the Object Editor's pivot overrides (HB-0802); gated internally
#include "object_placements.h" // the Object Editor's dev placements (HB-0802); gated internally
#include "tile_atlas.h"
#include "tile_sheet_cache.h"
#include "tile_variant.h"
#include "water_fish.h"      // the ambient fish under it (HB-0721)
#include "water_surface.h"   // the animated water (HB-0714)
#include "water_tiles.h"     // which tiles show water, for it
#include "grass_field.h"     // the grass blades (HB-0742)
#include "snow_caps.h"       // the snow caps on objects (HB-0905)
#include "snow_field.h"      // the ground snow (HB-0905)
#include "snow_look.h"       // its look; the Debug look file is gated internally
#include "snow_walkers.h"    // the walkers' marks in the snow and their sinking (HB-0905)
#include "grass_presses.h"   // what bends them, over time
#include "grass_press_overlay.h" // HB-0884: the Debug press map overlay; gated internally
#include "grass_tiles.h"     // which tiles grow grass, for them
#include "item_hitmask.h"    // the ground icons' solid pixels, which press the grass
#include "weather.h"
#include "world_connection.h"
#include "world_label.h"     // the world labels' plate (ground items, the bobber hint)
#include "ui_colors.h"
#include "world_colors.h"
#include "attribute_labels.h" // attribute_spirit and the other stat indices

#include "shared/game/caster_gear.h" // casting_hands - the hand rule the book greys requires_wand spells by
#include "shared/game/chat_command_id.h" // chat_command_id::teleport marks a GM
#include "shared/game/swing_mastery.h" // swing_item - which mastery a swing uses (client and server agree)
#include "shared/game/item_requirements.h" // HB-0775: requirements, the full swing and its wind-up timing
#include "shared/game/dialogue.h" // offering_kind (the talk-vs-shop offering click routing)
#include "shared/game/gameobject.h" // gameobject_action / gameobject_dialog_kind (the object hover cursor + window)
#include "shared/game/holiday.h"
#include "shared/game/item.h" // item_effect (the quick-potion hotkeys)
#include "shared/game/map_file.h"
#include "shared/game/object_footprint.h" // footprint_offset - the tiles a streamed object blocks (HB-0321)
#include "shared/game/path_candidates.h" // the Debug tab's pathfinder candidates (HB-0398); gated internally
#include "shared/game/path_planner.h"
#include "shared/game/pathfinding.h"
#include "shared/game/player.h"
#include "shared/game/ranged_attack.h" // attack_reach_tiles - the shot reach before world_rules arrives
#include "shared/game/relationship.h" // combatant_identity - what the nameplate/cursor resolve against
#include "shared/game/shop.h"         // shop_rates - the pushed prices the shop window and buy clamp use
#include "shared/util/claude_testing.h"
#include "shared/util/rng.h" // the pets' sparks (HB-0437)

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hb::client
{
#ifdef DEF_CLAUDE_TESTING
	class warehouse_dialog; // HB-0896: Howard's storage window
	class object_editor_dialog; // HB-0802: the Object Editor the Place / Pivot glue wires
#endif

	// A static map object placement: a display_id at a tile; server-owned, streamed via object_appeared.
	struct map_object
	{
		std::uint16_t display_id = 0;
		int tile_x = 0; // the anchor tile: object use range is measured to it (Chebyshev)
		int tile_y = 0;
		std::uint32_t gameobject_id = 0; // the catalog type; keys the gameobject_interactions cache (0 = unknown)
		// The footprint tiles this placement set on the map (HB-0321): a copy, so a vanish clears exactly what was
		// applied even if the cache changed since.
		std::vector<hb::shared::game::footprint_offset> footprint;
		// HB-0645: a resource node's last blow (killed = 1) depletes it: it takes no clicks and fades out over
		// depletion_seconds, then leaves; a struck node flashes for hit_flash_seconds
		bool depleted = false;
		double depletion_seconds = 0.0;
		double hit_flash_seconds = 0.0;
		double shake_seconds = 0.0; // HB-0750: time left of a wood node's shake
		// HB-0750: the server keeps a felled tree (object_appeared felled = 1): it fades out over its stump, then the
		// stump stands, blocks its tiles, and takes no strike or click
		bool felled = false;
		[[nodiscard]] bool is_stump() const { return felled && !depleted; }
		// HB-0660: a placed object (a campfire) counts its life down; the server sends the remaining time once and
		// again when it is cut to the tail, so the clock runs here
		bool placed = false;
		bool placed_yours = false;
		double placed_remaining_seconds = 0.0;
#ifdef DEF_CLAUDE_TESTING
		bool dev_placed = false; // HB-0802: a dev placement; a display-id footprint of its art comes first
#endif
	};

	// One row of the object hover-cursor table: an interaction (action + its kind) and the cursor frame it shows.
	struct object_cursor_rule
	{
		hb::shared::game::gameobject_action action{};
		std::uint8_t action_kind = 0;
		int frame = 0;
	};

	// A ground item streamed into our interest area; only the top (highest z) item per tile is drawn and picked.
	// Before owner_protect_until a non-owner sees it faded; item_name is the internal name.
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
		std::uint16_t color_id = 0;            // the copy's tint override (dye, else affix); 0 = the type's own colour
		std::uint16_t affix_id = 0;            // HB-0840: the copy's affix, for its composed label; 0 = none
		std::string item_name;                // internal name (title-cased for the Alt label)
	};

	// One entity's status body overlay mid-fade (spells.md 4.47; user, 2026-09-06: tints fade in and out).
	// `level` eases toward `target`, anticipating a timed expiry and following an early removal alike.
	struct status_overlay_fade
	{
		// The colour being painted, HELD AFTER THE STATUS IS GONE so the ebb has something to draw. Alpha 0
		// with level 0 is "this entity has never had one", which is every entity most of the time.
		color overlay = world_colors::no_tint;
		// How the colour is laid on, copied so the ebb keeps its model after the status is gone.
		status_tint_model model = status_tint_model::alpha;
		// The `replace` model's signed per-channel offset at full strength, copied for the ebb.
		int offset_r = 0;
		int offset_g = 0;
		int offset_b = 0;
		// Whether the body casts its shadow; flips with the winner rather than fading.
		bool casts_shadow = true;
		// HOW SOLID THE BODY IS at level 1 (opaque_body_alpha = untouched). The drawn alpha is interpolated
		// between opaque and this by `level`, so the translucency arrives and leaves on the colour's ramp.
		std::uint8_t body_alpha = opaque_body_alpha;
		// The ripple, copied for the ebb; only a veil carries one, waving on the ambient clock.
		status_ripple ripple;
		// The light the winning treatment throws, copied so it ebbs with the glow.
		status_light light;
		int priority = 0;                // the winning status's priority, to decide a mid-fade swap
		std::uint16_t status_id = 0;     // which status this colour came from (0 = none)
		float level = 0.0f;              // 0 = invisible, 1 = the authored alpha. Multiplies overlay.a.
		double fade_in_seconds = 0.0;    // the winning entry's authored ramps, copied so the ebb survives
		double fade_out_seconds = 0.0;   // the status leaving the list (the authored value is gone with it)
		// When the winning status runs out: an absolute deadline, since a stepped countdown loses time in a hang.
		std::chrono::steady_clock::time_point expires_at{};
		bool timed = false;                // false = no countdown known: hold at full until the status leaves
		std::uint32_t seeded_revision = 0; // which entity_status_effects the deadline was read from
	};

	// One script subtitle line as the nameplate draws it (HB-0395): the cached text, its colour and its width.
	struct subtitle_plate_line
	{
		std::uint8_t slot = 0;          // hb::shared::net::subtitle_slot - which script set it
		std::uint16_t subtitle_id = 0;  // the script_strings id it resolved from
		std::string text;
		color tint{};
		int width = 0; // logical px, measured at subtitle_plate::measured_scale
	};

	// A creature's drawn subtitle lines in slot order, re-resolved only when a line or the content cache changes and
	// re-measured only when the text or the plate scale does - never per frame.
	struct subtitle_plate
	{
		std::vector<subtitle_plate_line> lines; // only the lines that draw: an id the cache lacks draws nothing
		bool stale = true;                      // a line changed since the last resolve
		std::uint64_t content_generation = 0;   // the script strings' cache stamp the text was resolved from
		float measured_scale = 0.0f;            // the plate scale the widths were measured at (0 = not yet)
	};

	// A streamed remote player or creature; is_creature picks the renderer (display_id 0 is also a creature).
	struct remote_entity
	{
		std::unique_ptr<hb::shared::game::entity> sim; // the shared simulation entity (player or creature)
		std::string display_name;     // players: the streamed character name (its nameplate). Empty for creatures -
		                              // they resolve their localized name from creature_id via the creatures cache.
		std::uint16_t creature_id = 0; // creatures: the hb_world template id (0 for players); keys the creatures
		                               // cache to the correct localized name, disambiguating shared art (guards).
		bool is_creature = false;
		// creatures (HB-0401, from entity_appeared): a summon, and its owner's current object id (0 = owner offline).
		// The readout gate shows a summon's blows to its owner; a re-sighting replaces both.
		bool summoned = false;
		std::uint32_t summoner_id = 0;
		// HB-0430: the owner's name for "<owner>'s <creature>" (empty = not a summon), and - in the summoner's own
		// copy only - when the summon expires, counted down locally from the entity_appeared that carried it.
		std::string summoner_name;
		bool summon_timed = false;
		std::chrono::steady_clock::time_point summon_expires_at{};
		// the player's worn equipment overlay (display_id + slot per piece) - the per-entity cache the user
		// described: seeded by entity_appeared, overridden by entity_equipment_updated, dropped when it vanishes.
		std::vector<panel_item> worn;
		// the persistent set visual the server computed from the worn gear (game::item_set_bonus; 0 = none)
		std::uint8_t worn_set_visual = 0;
		// HB-0869: the wearer's live special-ability window (net::special_ability_aura), and when it was first seen
		// (the aura's intro frames play once from there)
		std::uint8_t ability_aura = 0;
		std::chrono::steady_clock::time_point ability_aura_since{};
		// HB-0479: in GM mode (entity_appeared, then entity_gm_mode_changed): the gm_tag overlay draws on it
		// HB-0723: the byte is gm_mode_none / gm_mode_gm / gm_mode_bot (a bot draws the bot_tag)
		std::uint8_t gm_mode = hb::shared::net::gm_mode_none;
		bool dead = false;          // an entity that took its killing blow (playing the dying animation)
		double fade_elapsed = -1.0;   // corpse fade clock: < 0 = not fading; counts up once retired (entity_vanished)
		// The last streamed entity_hp (-1 = never sent); recorded for the journal, not drawn (1999 drew no bar).
		int hp = -1;
		int max_hp = -1;
		// A server-driven wind-up (spell_cast_begin), for the server's cast_ms; the circle is held by handle
		// so it ends with the caster.
		double charge_seconds_left = 0.0;
		effect_handle charge_effect = invalid_effect_handle;
		// The complete status set as of the last entity_status_effects, replaced whole; the aura's only owner.
		std::vector<hb::shared::net::active_status_entry> statuses;
		// HB-0775: a player's current swing's slow percent, from its attack_event (0 = a full swing)
		int swing_slow_pct = 0;
		// HB-0840: its current swing's full length after Agile's haste (attack_event.swing_haste_pct), seconds; 0 =
		// the world's plain swing
		double swing_seconds = 0.0;
		// HB-0815: a player holding the pick-up frame for a herb pick (herb_gather_motions hold, until its finish)
		bool herb_holding = false;
		voice_handle herb_voice = invalid_voice_handle; // its pick's rustle, cut when the pick ends
		// The two status fades, one per layer (treatment and veil, spells.md 4.76), living and dying with this record.
		status_overlay_fade status_fade;
		status_overlay_fade status_veil_fade;
		// Bumped per entity_status_effects, so the fade re-seeds its deadline from a fresh remaining_ms.
		std::uint32_t statuses_revision = 0;
		// When that message was received: the fade's absolute deadline is measured from it.
		std::chrono::steady_clock::time_point statuses_received_at{};
		// The last animation step the footstep watcher saw; on the entity, since object ids are recycled.
		int last_animation_step = -1; // -1 = never observed, so the first frame seen is always a change
		// The creature's script subtitle lines (HB-0395), indexed by subtitle_slot: seeded by entity_appeared,
		// one slot replaced per entity_subtitle_changed, dropped with the entity. All zero for a player.
		std::array<hb::shared::net::subtitle_line, hb::shared::net::subtitle_slot_count> subtitles{};
		// Their drawn form - a cache over `subtitles`, refreshed by the const readers (the plate and the bridge).
		mutable subtitle_plate subtitle_view;
	};

	// One cursor pick per simulation step (and per click), read by every site. IDENTIFY admits any streamed
	// entity, as 1999 (Game.cpp:1921); TARGET and INTERACT are separate verdicts. Holds an id, never a pointer.
	struct cursor_pick
	{
		std::uint32_t id = 0;      // 0 = nothing under the cursor (every flag below is then false)
		bool is_player = false;    // carried from remote_entity::is_creature, never re-derived
		bool dead = false;         // a corpse: still identifiable, never attackable
		bool identifiable = false; // may show a nameplate (== id != 0)
		bool attackable = false;   // may receive a swing right now (the permission verdict)
		bool interactable = false; // may open a conversation
	};

	// How our own sprite compares with a cursor_pick at the same point, so overlapping entities stay clickable.
	struct self_pick
	{
		bool on_sprite = false;  // the point lands on our OWN pixel-perfect silhouette
		bool hides_pick = false; // ...and we are drawn OVER the picked entity, so the eye sees us there
	};

	// The in-world screen: connects to the world server, claims the enter ticket and runs the world.
	class in_game_screen final : public screen
	{
	public:
		in_game_screen(screen_context& context, std::string world_host, std::uint16_t world_port,
		               std::string ticket, std::string character);

		// leaving the world clears the positional-audio listener (menus play world sounds flat)
		~in_game_screen() override;

		void handle_event(const event& incoming) override;
		void update(double step_seconds) override;
		void poll_network() override; // per-frame: queue the latency probe + dispatch what the world socket read
		void close_network() override; // stops the world connection's network thread before the socket layer goes
		void render(renderer& target) override;
		[[nodiscard]] bool fills_ui() const override { return true; } // the in-game UI fills the window (edge-anchored)
		// Relationship-aware cursor frame: hourglass while warping, sword over an attackable creature, friendly/
		// actionable over an ally or keeper, the animated grab hand over a ground item, else the default pointer.
		[[nodiscard]] int cursor_frame() const override;
		// The grab-hand frames are centre-anchored (their two sizes differ, so top-left anchoring would jump); the
		// other frames keep the pointer's top-left tip anchor.
		[[nodiscard]] bool cursor_centered() const override;

#ifdef DEF_CLAUDE_TESTING
		// Agent-bridge probe: what is under a logical point (tile, entity, HUD) plus the player's tile and stance.
		[[nodiscard]] std::string agent_probe(int logical_x, int logical_y) override;
		// Agent-bridge identity: the character this client entered the world as, plus its world object id -
		// what get_state needs to attribute a client to a character (see screen::agent_local_identity).
		[[nodiscard]] agent_identity agent_local_identity() const override;
		// HB-0723: records whether an agent is connected (and HB-0724 whether it wants god); agent_flags follow.
		void agent_attached(bool attached, bool god) override;
		[[nodiscard]] bool agent_flags_in_sync(std::uint8_t wanted) const override;
		// Agent-bridge kill: queues debug_kill_request only; the server's ordinary death messages do the rest.
		[[nodiscard]] bool agent_debug_kill() override;
		// Agent-bridge status request: queues debug_status_request only; the server's ordinary status messages do the rest.
		[[nodiscard]] bool agent_debug_status(std::string_view status, std::uint32_t duration_ms,
		                                      std::uint32_t target_object_id, std::string& detail) override;
		// Agent-bridge status preview: latch one statuses.json record on the local body through the shipping path.
		[[nodiscard]] bool agent_preview_status(std::string_view internal_name) override;
		// Agent-bridge widgets: in handle_event's click order, HUD rects mapped through hud_scale_rect.
		[[nodiscard]] std::vector<agent_widget> agent_widgets() override;
		// Agent-bridge state: the map, sky clock, weather, spawned flag and open windows.
		[[nodiscard]] std::string agent_state() override;
		// Agent-bridge click routing: what a click reaches first, in handle_event's order.
		[[nodiscard]] agent_front agent_front_at(int logical_x, int logical_y) override;
		// Agent-bridge pivot reload: the object art rects and walk-behind columns are re-measured on next sight.
		void agent_pivots_reloaded() override;
		// Agent-bridge world commands: entities, tile_to_screen, walk_to and set_time_of_day.
		[[nodiscard]] bool agent_world(const agent_world_request& request, std::string& reply_json,
		                               std::string& error) override;
		// Once at load: every animated object's frames fit its sheet, and a wind tree's have its static object frame's
		// size and pivot; warns per mismatch, silent when they agree.
		static void check_object_animations(sprite_collection& object_sprites, sprite_collection& dynamic_sprites);
#endif

	private:
		// 640x480 view. The world is black where no ground is drawn (map edge); the connecting/failed
		// status screens use a plain dusk fill instead.
		static constexpr color world_void_color = world_colors::world_void;
		// HB-0591: an unanswered stance ask counts as in flight this long - past any sane round trip, then the
		// server's (silent) refusal is assumed and Tab toggles from the shown pose again.
		static constexpr std::chrono::milliseconds stance_request_window{1000};
		// An 8-bit colour channel and alpha at full, in each type the arithmetic runs in.
		static constexpr int channel_max = 255;
		static constexpr float channel_max_float = 255.0f;
		static constexpr double channel_max_double = 255.0;
		static constexpr std::uint8_t opaque_alpha = 255;
		static constexpr color unlit_color = world_colors::unlit;
		// Whole-number percentages, for the readouts that show one.
		static constexpr int percent_full = 100;
		static constexpr double percent_scale = 100.0;
		static constexpr int ui_view_height = 480; // the UI view is always 480 tall (renderer: ui_width() x 480)

		// creature name labels + floating damage numbers (combat feedback overlay)
		// gap from the feet down to the nameplate (drawn below the entity)
		static constexpr int creature_name_gap_pixels = 12;
		// Faction-line colour by relationship, as the original's DrawObjectName: foe red, neutral blue, friend green.
		// The original neutral blue (50,50,255), brightened toward azure so it reads on dark or blue ground.
		// The "(Unknown)" line under Confusion or Illusion: the original's own grey (Game.cpp:29127), read as no side.
		// the NAME line (line 1): white, or red when the entity is a flagged criminal player (the original keeps the
		// name white and shows the "Criminal" status on the faction line; we additionally redden the name itself).
		// vertical gap between the name and faction lines
		static constexpr int nameplate_line_gap_pixels = 1;

		// cursor sprite frames (ui_widgets::cursor) by intent, per .claude/design/combat_design.md section 7. Frames 0-11
		// are the original interface cursor sheet (these are the meaningful ones for combat); 12 is the mailbox,
		// 13 the interaction bubble.
		static constexpr int cursor_frame_default = 0;     // plain pointer
		static constexpr int cursor_frame_grab_1 = 1;      // grab hand, animation frame A (over a ground item)
		static constexpr int cursor_frame_grab_2 = 2;      // grab hand, animation frame B
		static constexpr int cursor_frame_sword = 3;       // attack an attackable target
		static constexpr int cursor_frame_friendly = 4;    // a friendly ally (no attack)
		static constexpr int cursor_frame_cast = 5;        // an armed spell-book effect (a click casts, not moves)
		static constexpr int cursor_frame_select_item = 10; // an item waits for a target item (a dye); centre-anchored

		// --- the world clock, run locally and corrected by the server ---
		// World time t is a point on a circle that wraps at midnight: half a cycle is the farthest two times can be.
		static constexpr double clock_full_cycle = 1.0;
		static constexpr double clock_half_cycle = clock_full_cycle / 2.0;
		// Phase segments one frame's advance may walk; a stall stops short and the next server push corrects it.
		static constexpr int clock_phase_walk_limit = 2;
		// Server clock offset that counts as a resync, in real seconds (not t): one push interval.
		// Below it is jitter and eases in; at or above it the clock genuinely moved (warp, restart, reload).
		static constexpr double clock_resync_seconds = 2.0;
		// An eased correction lands within this, shorter than the push cadence so two corrections never overlap.
		static constexpr double clock_correction_seconds = 0.5;
		// map_weather's cloud and weather levels arrive as 0..255.
		static constexpr double weather_level_max = 255.0;

		// Signed shortest distance between two world times around the circle (positive = target is later).
		[[nodiscard]] static constexpr double clock_shortest_delta(double from, double to);

		// Folds a world time back into [0, 1). Both directions on purpose: the local advance only ever runs
		// forward, but a correction is signed and can carry t back through midnight.
		[[nodiscard]] static constexpr double clock_wrapped(double time01);

		// Running-step dust / rain splash, offset to alternating sides; the wet threshold sits below drizzle (0.3).
		static constexpr std::string_view run_dust_effect = "footprint_dry";
		static constexpr std::string_view run_splash_effect = "footprint_rain";
		static constexpr double run_dust_foot_offset = 4.0;
		static constexpr double run_wet_ground_threshold = 0.15;

		// An item landing: 1999 CMapData::bSetItem puffs dust three times (run_dust_effect) - one near the tile centre
		// and two more scattered +/-10 px (a third of a tile), so the puffs cluster without reading as a ring.
		static constexpr int drop_landing_dust_count = 3;
		static constexpr int drop_landing_dust_scatter_pixels = 10;
		// The first puff jitters too, so no drop leaves a dead-centre puff every time.
		static constexpr int drop_landing_dust_centre_jitter_pixels = 4;

		// Cast spawn point on the caster: a nominal body height and the fraction up it a spell launches from.
		static constexpr int caster_body_height = 80;
		static constexpr double cast_launch_fraction = 0.75;

		// --- the spell wind-up: its length is the server's (spell_cast_begin cast_ms), never a client constant ---
		// INT's index in the seven primary stats (str, vit, dex, INT, mag, spi, agi); the book's cast gate reads it.
		static constexpr std::size_t stat_intelligence_index = 3;
		// SPI's index is attribute_spirit (attribute_labels.h): the book's second cast gate and the item
		// requirements read it, since the server refuses a spirit-gated spell it never told the book about.
		// How long a resolved cast is kept to anchor its hits onto its beats (beats carry a u16 offset_ms).
		static constexpr double spell_cast_memory_seconds = 70.0;
		// Effect roles, bound to effects in effects.json `bindings` (HB-0545).
		// The rune circle played at the caster's feet for the whole charge; its height is authored on the sheet.
		static constexpr std::string_view spell_charge_role = "spell_charge";
		// The Hero set's flourish (HB-0465), played on the wearer at each attack and successful cast.
		static constexpr std::string_view hero_item_flameburst_role = "hero_item_flameburst";
#ifdef DEF_CLAUDE_TESTING
		// The closed set of reasons a cast in flight drops a world click (client.warnings / cast_click_ignored).
		// left click: an aim is already on the wire
		static constexpr std::string_view cast_ignored_aim_sent = "aim_sent";
		// left click: rooted with nothing armed
		static constexpr std::string_view cast_ignored_charging = "charging";
#endif
		static constexpr int cursor_frame_actionable = 6;  // an interactable keeper (shop/quest)
		static constexpr int cursor_frame_teleport = 6;    // the blue-outline hand over a teleport pad or map transition (HB-0679)
		static constexpr int cursor_frame_hourglass = 8;   // input blocked (warps/transitions)
		static constexpr int cursor_frame_mailbox = 12;    // a mailbox object: a click opens the Mailbox (HB-0326)
		static constexpr int cursor_frame_interact = 13;   // an NPC with a chat script or a shop (HB-0636)
		static constexpr int cursor_frame_hatchet = 14;    // a choppable tree, hatchet equipped (HB-0750); tip-anchored
		// The object hover cursor is DERIVED from the cache row's (action, action_kind), never stored (user,
		// 2026-10-03); an interactive pair not listed here shows cursor_frame_actionable.
		static constexpr std::array<object_cursor_rule, 1> object_cursor_rules{{
			{hb::shared::game::gameobject_action::dialog,
			 static_cast<std::uint8_t>(hb::shared::game::gameobject_dialog_kind::mailbox), cursor_frame_mailbox},
		}};
		// the grab hand flips between its two frames every this many seconds while hovering a ground item
		static constexpr double grab_anim_frame_interval = 0.2;
		// The interaction indicator (HB-0636): 250 ms a frame (PM default, ticket), so the four-frame fill is 1 s.
		static constexpr double interaction_indicator_frame_seconds = 0.25;
		static constexpr double interaction_indicator_cycle_seconds =
			interaction_indicator_frame_seconds
			* static_cast<double>(ui_widgets::interaction_indicator_frame_count);
		// A gentle bob: this many world pixels of sine travel, one full swing per fill cycle.
		static constexpr double interaction_indicator_bob_pixels = 2.0;
		// The bubble's tail sits this many world pixels above the silhouette top.
		static constexpr double interaction_indicator_head_gap_pixels = 4.0;

		// anti-spam: a ground-item pickup may only be attempted this often (the original's ~200ms pickup tail)
		static constexpr double pickup_cooldown_seconds = 0.2;
		// a non-owner sees a ground item faded to this alpha during the owner-protection window (255 = full)
		static constexpr std::uint8_t ground_item_unowned_alpha = 110;
		// HB-0480 hunger warnings, in percent of max_hunger: each fires once on crossing below, re-arms above
		static constexpr int hunger_warn_low = 25;
		static constexpr int hunger_warn_starving = 10;
		static constexpr int vital_percent_full = 100;
		// HB-0480: the health warning, in percent of max_hp; once per crossing below, re-armed above
		static constexpr int health_danger_percent = 20;
		// a pickup's feed line waits this long for the snapshot that proves it; a refusal never sends one
		static constexpr double pickup_report_window_seconds = 3.0;
		// HB-0558: buys awaiting proof; past this the oldest is dropped (more than a burst of clicks can queue)
		static constexpr std::size_t max_pending_purchases = 8;
		// an on_cooldown refusal this soon after an item use names that item
		static constexpr double item_use_report_window_seconds = 2.0;
		static constexpr double use_gulp_wait_seconds = 2.0; // how long a sent use waits for its snapshot before it is dropped
		// Alt-revealed ground-item name labels: how far above the tile centre the label sits (inks: ui_colors::ground_label_*).
		static constexpr int ground_label_gap_pixels = 24;
		// HB-0497, Diablo 2 style: each world label (world_label.h) sits on a dark translucent plate (no border, the
		// tight corner), in a face this much smaller than the regular one; ground labels that would collide are
		// nudged apart vertically
		static constexpr float world_label_font_reduction = 3.0f; // logical px under font_regular's height
		static constexpr int world_label_pad_x = 3;   // plate past the text, each side (world-scaled)
		static constexpr int world_label_pad_y = 1;
		static constexpr int ground_label_spacing = 1; // clear space between two nudged plates
		// The FPS counter and the dev perf lines beneath it share one green ink.
#ifdef DEF_CLAUDE_TESTING
		// Debug object-id overlay: label/probe plate style, middle-click target outline, cursor probe offset.
		static constexpr color object_id_plate_color = world_colors::debug_object_id_plate;
		static constexpr color object_id_text_color = world_colors::debug_object_id_ink;
		static constexpr color object_target_outline_color = world_colors::debug_target_outline;
		static constexpr int object_id_label_padding = 2;
		// the probe readout sits BELOW the cursor sprite (which draws over everything in a final overlay
		// pass): a nudge right of the cursor's left edge, and a gap beneath the sprite's scaled bottom
		static constexpr int object_probe_gap_x = 2;
		static constexpr int object_probe_gap_y = 6;

		// Dev read-outs: the light-state block runs down the left column under the FPS counter (the perf panel
		// anchors top-right, so the two never share space).
		static constexpr int readout_x = 8;            // the column's left edge
		static constexpr int readout_line_height = 16; // one text line's step down the column
		static constexpr int light_readout_y = 24;     // the first line, one step under the FPS counter
#endif
		// a tile with more than one item appends this hint to the top item's name (Diablo-style "...more here")
		static constexpr std::string_view ground_label_stack_ellipsis = "...";
		// the player's self-click box (view-space px, around the foot): clicking here is "click your own character"
		// (a pickup), not a move. Generous (you are clicking yourself); a precise player hitmask is a later refinement.
		static constexpr int self_pick_half_width = 18;  // half the box width (~one tile)
		static constexpr int self_pick_height_up = 52;   // up from the foot, covering the body + head
		static constexpr int self_pick_height_down = 10; // a little below the foot

		// how fast a vital bar's fill eases toward its true value (exponential approach per second): higher = snappier
		static constexpr double vital_fill_ease_rate = 9.0;
		// Snap an eased vital fill to its target: an exponential approach sticks one ulp short, at both ends.
		static constexpr double vital_fill_snap_epsilon = 1e-6;
		static constexpr std::size_t vital_bar_count = 4; // hp, mp, sp, hunger
		// how close to full the exp bar must ease before a level-up wrap restarts it from empty
		static constexpr double exp_wrap_full_epsilon = 0.002;

		// Flatten a sim entity into its relationship identity (shared builders, so client and server agree).
		[[nodiscard]] static hb::shared::game::combatant_identity identity_of(const hb::shared::game::entity& subject,
		                                                                      bool is_player);

		// The localized faction line under a nameplate, mirroring the original DrawObjectName labels.
		[[nodiscard]] static std::string faction_label(hb::shared::game::faction team, bool is_player,
		                                               hb::shared::game::engagement eng, bool is_criminal);

		// the streamed worn list -> the panel_item cache draw_player_equipment consumes (only display_id + slot are
		// needed to pick + place each on-character model). Used for both first sighting and a live equipment update.
		[[nodiscard]] static std::vector<panel_item> worn_to_panel_items(
			const std::vector<hb::shared::net::worn_item>& worn, const std::vector<std::uint8_t>& worn_glow);

		// Items-cache row -> the panel_item fields every window reads; durability is set by each caller.
		static void apply_item_definition(panel_item& entry, const hb::shared::net::item_cache_row& def);

		// Applies pushed cache entries (one cache_update, or a cache_update_batch's entries), then re-derives what
		// the changed resources fed: item copies, tinted sprite variants, the spell book (HB-0477).
		void apply_cache_updates(std::span<const hb::shared::net::cache_update> updates);

		// The original's damage yellow: RGB(85,85,8) at x2 brightness in RGB565 space -> (165,170,16).
		// green "+N" for an HP gain (regen / potion), same style
		// Resisted and Immune draw in the neutral melee ochre whatever the element (spells.md 4.75).
		static constexpr color spell_word_color = ui_colors::damage_number;
		// The one word for an evaded blow, melee or spell (lang.json, beside its resisted / immune siblings).
		static constexpr std::string_view evade_word_line = "spell.hit.evaded";
		// HB-0770: a physical blow that failed its hit roll (attacker and target see it), and one a shield stopped
		// (everyone sees it, over the blocker)
		static constexpr std::string_view miss_word_line = "world.combat.miss";
		static constexpr std::string_view blocked_word_line = "world.combat.blocked";
		// peak alpha (slightly translucent, like the original)
		static constexpr int damage_number_base_alpha = 224;
		// gap between the silhouette top (head) and the number
		static constexpr int damage_number_head_gap_pixels = 6;
		// shrink the name label by this many px (2-4 range)
		static constexpr int name_font_reduction_pixels = 3;
		static constexpr double damage_number_lifetime_seconds = 1.1;
		static constexpr double damage_number_pop_seconds = 0.16;     // pop-in (scale overshoot) duration
		static constexpr double damage_number_pop_start_scale = 0.35; // initial size at the start of the pop
		// graceful slide distance over its life (logical px)
		static constexpr int damage_number_rise_pixels = 26;
		static constexpr double damage_number_fade_start = 0.55;      // fraction of life before it begins fading out
		// The 1999 tiers (DrawChatMsgBox): under 12 the small overlay face, 12 to 39 medium, 40 and up big.
		static constexpr int damage_number_medium_threshold = 12;
		static constexpr int damage_number_big_threshold = 40;
		// The combat face's two tiers shared one 15px sprite cell and differed in weight; one bold weight is
		// shipped, so a size step stands in for the weight step.
		static constexpr float damage_number_big_height = 18.0f;
		static constexpr float damage_number_medium_height = 16.0f;
		// Simultaneous outcomes on one target stack: a new number takes the lowest row not occupied right now.
		// Rows are tested where numbers are now (they rise), so consecutive blows restart at the head.
		static constexpr int damage_number_stack_gap_pixels = 3;
		// The column's depth cap, in big-tier rows; deeper numbers share the top row rather than drop.
		static constexpr int damage_number_stack_max_rows = 4;
		// Splash figures draw in side columns at 0.7 of the direct figure, floored at the small tier.
		static constexpr double damage_number_splash_scale = 0.7;
		// Minimum horizontal clearance between the centre column and a side column.
		static constexpr int damage_number_splash_side_gap_pixels = 6;
		// Side columns clear an assumed three-digit centre figure, so their offset never depends on the centre.
		static constexpr int damage_number_centre_reference_amount = 100;
		// Ticks of one pool (HP / MP / SP) or one experience gain merge into the live figure while it is younger
		// than this; pools regenerate in steady ticks, an experience gain arrives per kill.
		static constexpr double pool_readout_merge_seconds = 1.0;
		static constexpr double experience_readout_merge_seconds = 0.5;
		static constexpr int creature_hit_margin_pixels = 5;          // pixel-perfect hit margin (>= 5px, user spec)
		// tile_y*stride + tile_x: a monotone draw-depth key
		static constexpr int depth_tile_stride = 4096;

		// --- melee combat (client) ---
		// attack_request.attack_type wire values
		static constexpr std::uint8_t attack_type_basic = 0;
		static constexpr std::uint8_t attack_type_dash = 1;
		static constexpr std::uint8_t attack_type_critical = 2;
		// attack_request.stance wire values
		static constexpr std::uint8_t stance_peace = 0;
		static constexpr std::uint8_t stance_combat = 1;
		static constexpr int hand_reach_tiles = 1;     // a bare-hand basic swing reaches one tile (Chebyshev); always 1
		// a dash lunges from exactly two tiles (critical reach is the server's)
		static constexpr int dash_distance_tiles = 2;
		// Dash impact hold: extra frame-periods the dash dwells on its down-strike frame (index 4).
		static constexpr std::uint8_t dash_strike_frame = 4;
		static constexpr std::uint8_t dash_strike_hold_extra = 1;
		// Dash afterimage trail: capture rate, length, peak alpha and collapse rate; brightest at the launch end.
		static constexpr double ghost_capture_interval_seconds = 0.022;
		// skip a capture if the player has not moved (the hold)
		static constexpr double ghost_capture_min_move_pixels = 2.0;
		static constexpr std::size_t ghost_max_samples = 10;
		static constexpr int ghost_base_alpha = 150;
		// the player-end ghost's share of the (launch-end) peak
		static constexpr double ghost_min_alpha_fraction = 0.15;
		static constexpr double ghost_collapse_interval_seconds = 0.01;
		// --- ranged combat (HB-0375, .claude/design/plans/completed/bows_and_arrows.md) ---
		// The arrow in flight (HB-0375): one dense sprite (72x10, head east), resampled sharp to its drawn size.
		static constexpr std::string_view arrow_sprite_path = "sprites/effects/arrow_projectile";
		// The drawn length in world pixels at 1x (user, 2026-10-06: "26px in length at most") - THE knob.
		static constexpr int arrow_drawn_length_pixels = 26;
		// Each end's height as a share of that body's silhouette: the bow held at the chest, the hit mid-body.
		static constexpr double arrow_release_height_fraction = 0.6;
		static constexpr double arrow_hit_height_fraction = 0.5;
		// The arrow's flight sound, a character_sounds.json "misc" name.
		static constexpr std::string_view arrow_flight_sound_name = "arrow_flight";
		// What is left of the flight sound when its arrow lands fades out this fast, so it never rings on at the
		// target (user, 2026-10-07).
		static constexpr double arrow_flight_land_fade_seconds = 0.05;
		// A predicted shot still unanswered this long past its release was refused; dropped so it never pairs with
		// a later shot's attack_event (an answer that late looses at once either way).
		static constexpr double predicted_shot_expiry_seconds = 1.0;
		// Spell-hit recoil sounds land on 1999's damage-motion frames: the thud on 4, the victim's voice on 5.
		static constexpr double recoil_thud_frame = 4.0;
		static constexpr double recoil_voice_frame = 5.0;
		// corpse fade-out: once the server retires a slain creature (entity_vanished), its body fades over this
		// long instead of popping. The server holds the corpse for combat.corpse_linger_seconds before that.
		static constexpr double corpse_fade_seconds = 0.5;

		// A corpse's remaining alpha; one definition so the body, its rings and its light fade together.
		[[nodiscard]] static std::uint8_t corpse_alpha_of(double fade_elapsed);

		// --- movement reconciliation (a rejected step) ---
		// A correction under this many tiles glides; at or past it the player snaps (a warp or real desync).
		static constexpr double move_correction_glide_max_tiles = 1.0;
		// How long that glide takes. About a step-time: snapped, a half-tile rubber-band reads as a bug; glided
		// over this it reads as a stumble.
		static constexpr double move_correction_glide_seconds = 0.2;

		// easing for the damage-number pop (slight overshoot); the graceful slide is ui_effects.h's ease_out_cubic
		[[nodiscard]] static double ease_out_back(double t);
		// A damage readout's rise at `age`; shared by the draw and the slot search so the two cannot disagree.
		[[nodiscard]] static double damage_number_rise_at(double age);

		// What a floating figure says; shared by the draw and the side-column measure. Damage reads lang.json's
		// world.damage_readout ("-12 pts", user ruling 2026-10-06); a heal is the bare "+12".
		[[nodiscard]] static std::string damage_readout_text(int amount, bool is_heal);

		// teleport fade transition: fade to black, switch maps at full black, fade back in (0.20s total,
		// tuned down from 0.50 so teleports feel snappier - the map swap happens at full black either way)
		static constexpr double warp_fade_out_seconds = 0.10;
		static constexpr double warp_fade_in_seconds = 0.10;
		// foot anchor at the view center (the player owns the middle of the screen, as in game);
		// the sprite's pivots place the body upward from this point
		static constexpr int character_anchor_x = 320;
		static constexpr int character_anchor_y = 248;
		static constexpr int title_y = 24;
		static constexpr int location_y = 46;

		// The in-game HUD bar, flush along the bottom; frames are baked at 2x, so logical size is atlas/2.
		// Groove-seated pieces are measured from the art; stance, grid and status positions are unverified.
		static constexpr int hud_width = 638;
		static constexpr int hud_height = 80;
		static constexpr int hud_x = 1; // the frame's own atlas x/2 - the bar art is inset 1px in its sheet
		// 400: flush; the art's bottom rows ARE its edge, nothing clips
		static constexpr int hud_y = native_height - hud_height;
		// A fill sits centred in its groove on both axes, from the fill frame's own logical size (user rule).
		static constexpr int hud_portrait_x = 29;
		// the plank's centre line (hud-local y 42.25) less half the frame height
		static constexpr int hud_portrait_y = 12;
		static constexpr int hud_hp_x = 93; // centred: groove x91.638 span 145.821, fill 143
		static constexpr int hud_hp_y = 25;  // centred exactly: groove y23.5 span 18, fill 15
		static constexpr int hud_mp_y = 48;  // centred at 48.5; 48 is the ONLY value that never crosses the groove wall
		static constexpr int hud_bar_h_w = 143; // = the HP/MP fill frame's logical width
		static constexpr int hud_bar_h_h = 15;  // = the HP/MP fill frame's logical height
		// Exceptions to the centring rule: their slots are too narrow to centre robustly, so placed by eye.
		static constexpr int hud_stamina_x = 242;
		static constexpr int hud_hunger_x = 250;
		static constexpr int hud_bar_v_y = 22;  // centred exactly: groove y21.5 span 44, fill 43
		static constexpr int hud_bar_v_w = 4;   // = the stamina/hunger fill frame's logical width
		static constexpr int hud_bar_v_h = 43;  // = the stamina/hunger fill frame's logical height (the FULL 100% rect)
		static constexpr int hud_stance_x = 472;
		static constexpr int hud_stance_y = 19;
		static constexpr int hud_stance_size = 45;
		// the HD face's square: centred on the 1999 disc's centre (494.5, 42.5) and as tall as that disc (45x47)
		static constexpr int hud_stance_face_x = 471;
		static constexpr int hud_stance_face_size = 47;
		// the critical-strike count fills this share of the stance face's height, so it reads at a glance
		// HB-0424: the crit count sits in the stance frame's bottom-right corner, growing leftward; the inset is in
		// bar pixels at the frame's unscaled size, so it holds the same place at any bar scale
		static constexpr float hud_critical_count_height_share = 0.4f;
		static constexpr float hud_critical_count_inset = 5.0f;
		// digits have no descender, so their baseline sits this close to the frame's bottom edge
		static constexpr float hud_critical_count_bottom_inset = 2.0f;
		static constexpr int hud_grid_x = 520;
		static constexpr int hud_grid_y = 22;
		// the action grid: square slots at the 1999 pitch; each cell's art is fitted inside its slot
		static constexpr int hud_grid_cols = 3;
		static constexpr int hud_cell_pitch = 20; // the 1999 cell (40 atlas px at bake density 2), logical px
		// each cell's art is drawn at 95% of its slot-fitted size so neighbouring cells do not overlap (the hit rect stays
		// the full slot)
		static constexpr double hud_action_cell_art_scale = 0.95;
		// the bottom-right action cell opens the Settings window (user rule)
		static constexpr int hud_settings_cell = 5;
		static constexpr int hud_inventory_cell = 1; // the (row 0, col 1) action cell toggles the inventory window
		static constexpr int hud_character_cell = 0;  // the (row 0, col 0) action cell opens the Character window
		// the (row 0, col 2) action cell opens the spell-book (effect preview)
		static constexpr int hud_spellbook_cell = 2;
		// the (row 1, col 0) action cell opens the Skills and Mastery window - where the 1999 Skill button sat
		static constexpr int hud_skills_cell = 3;
		// the (row 1, col 1) action cell toggles the Chat dialog - the "Chat History" button (HB-0423, HB-0561)
		static constexpr int hud_chat_cell = 4;
		static constexpr int hud_grid_rows = 2;
		// The exp strip is the only groove in the background art; its fill is exactly as wide, so zero clearance.
		static constexpr int hud_exp_x = 19;
		static constexpr int hud_exp_y = 71;
		static constexpr int hud_exp_w = 600;      // = the exp fill frame's logical width
		static constexpr int hud_exp_layer_dy = 1; // centres the 7px fill/gloss in the 8px strip interior
		static constexpr int hud_status_x = 257;   // the info panel (the 8-slice gold trim) over the wooden middle
		static constexpr int hud_status_y = 18;    // the plank's centre line (42.25) less half the 49px panel
		// the info panel inset from that footprint so it does not hug its neighbours (user, 2026-10-03)
		static constexpr int hud_info_gap_after_bars = 3;     // left: 257 -> 260, 6px clear of the hunger bar (ends 254)
		static constexpr int hud_info_gap_before_stance = 6;  // right: 470 -> 464, 7px clear of the stance face (471)
		static constexpr int hud_info_margin_top = 1;         // 19: 2px under the plank's top rail (17)
		static constexpr int hud_info_margin_bottom = 1;      // 66: 1px over its bottom rail (67); the corners need 46
		// the round level-badge medallion, tracking the portrait ring's measured centre. Seating it dead on the
		// ring's 45-degree rim would be (69,53), which pushes it into the exp strip - deliberately not done.
		static constexpr int hud_level_x = 68;
		static constexpr int hud_level_y = 50;
		// the character head portrait fills the portrait ring. Centre and radius are fitted to the ring art's own
		// opening (measured 97x101 atlas), not guessed: a larger radius tucks the head under the ring's bevel.
		static constexpr int hud_portrait_disc_cx = 60;
		static constexpr int hud_portrait_disc_cy = 43;
		static constexpr int hud_portrait_disc_r = 25;
		static constexpr float hud_level_number_px = 11.0f; // the level digits centered on the medallion's dark face
		// the map name: the small overlay face at its own size, not the digits' 12 (its em is larger)
		static constexpr float hud_map_line_px = 10.0f;

		// HUD value-text shared across the HP/MP + exp read-outs (drawn additively as a soft highlight over the bar)
		// HP/MP + exp value text height, in HUD-local pixels
		static constexpr float bar_number_px = 12.0f;
		static constexpr int bar_number_right_margin = 4;            // gap from the HP/MP value to the bar's right end
		// the HP bar's status label (HB-0408) sits at the bar's left end, opposite the value
		static constexpr int bar_label_left_margin = 4;
		// the hud_bar frame a status tint (hp_bar_tint) is laid additively over the red fill; the status rows
		// carry only the colour, so this one art frame is the overlay's shape (HB-0542)
		static constexpr std::string_view hp_bar_tint_frame_name = "health_poisoned";
		static constexpr std::string_view hp_bar_default_fill_name = "health_fill";
		static constexpr std::string_view hp_bar_manifest_entry = "data/frames/ui_hud_bar_00.json";
		static constexpr std::uint32_t hp_bar_tint_shift_r = 24;
		static constexpr std::uint32_t hp_bar_tint_shift_g = 16;
		static constexpr std::uint32_t hp_bar_tint_shift_b = 8;
		static constexpr std::uint32_t hp_bar_channel_mask = 0xFFu; // one RGBA channel; the alpha channel is the low one
		// hb_world status_effects.internal_name whose carrier gets the 'Berserked' plate line (HB-0433)
		static constexpr std::string_view berserk_status_name = "berserk";
		static constexpr std::string_view berserk_aura_status_name = "berserk_aura"; // the Berserk modifier's visual-only status
		// the status row that restyles the HP bar: a tinted row outranks a fill-only one (a burn can kill, poison
		// stops at 1 HP), so authoring decides the pair; nullptr = the plain bar
		[[nodiscard]] static bool has_hp_bar_tint(const hb::shared::net::status_effect_cache_row& row)
		{
			return (row.hp_bar_tint & hp_bar_channel_mask) != 0; // alpha 0 = no overlay
		}
		// HUD number atlases snap to this quantum of the action-bar scale so a slider drag cannot thrash the cache.
		static constexpr float hud_number_atlas_scale_quantum = 0.25f;

		[[nodiscard]] static rect hud_bar_rect();
		// the stamina or hunger read-out for the bar under the cursor, empty when it is over neither
		[[nodiscard]] std::string hud_vital_hint();
		// no HUD hover hint under a modal, a window or item drag, or a held action-bar press (HB-0423, HB-0560)
		[[nodiscard]] bool hud_hints_blocked(); // non-const: dialog_manager::broker() has no const overload

		[[nodiscard]] static rect hud_stance_rect();

		// Action-grid cell `index` rect (HUD-local): the 1999 grid's square slot, which is also its hit rect.
		[[nodiscard]] static rect hud_action_cell_rect(int index);

		// the action-grid cell under (x, y) in screen coords, or -1 when none
		[[nodiscard]] static int hud_action_cell_at(int x, int y);

		// A cell's art fitted into its on-screen slot, keeping the art's own aspect, centred (HB-0295).
		[[nodiscard]] static rect fit_action_cell_art(const rect& slot, const hb::shared::sprite_sheet::sprite_frame& art);

		// The HP/MP bar value text: the current value formatted per the player's chosen stat_value_format. Drawn
		// additively, right-aligned at the bar's far right (stationary - it shows the true value, not the eased fill).
		static std::string format_stat_value(int current, int maximum, stat_value_format mode, lang::fraction_text& fraction);

		// The exp-bar text per exp_value_format; at the level cap (next == 0) every format reads "Max".
		static std::string format_exp_value(std::uint64_t current, std::uint64_t next, exp_value_format mode,
		                                    lang::fraction_text& fraction);

		static constexpr int tile_pixels = hb::shared::game::tile_pixels; // shorthand
		// Base ground render radius in tiles at zoom 1; reaches past every view corner (user: radial, 14 tiles).
		static constexpr int base_render_radius_tiles = 14;

		// HB-0340: a map object draws when its ART RECT (anchor + frame pivot, frame size) reaches the world view,
		// grown by this margin for what reaches past the frame: the fireflies, the hover brighten.
		static constexpr int object_cull_margin_pixels = tile_pixels;
		// Ground items and their labels cull by their tile, grown by this much so a name wider than its tile draws.
		static constexpr int ground_item_cull_margin_pixels = 4 * tile_pixels;

		// HB-0341: the box around a character's foot point its art can reach, for "is it near a large object?".
		// Generous on purpose: a false positive costs one state bind, a false negative draws it over a wall.
		static constexpr int walk_behind_subject_half_width = 3 * tile_pixels;
		static constexpr int walk_behind_subject_height = 6 * tile_pixels;
		static constexpr int walk_behind_subject_depth = tile_pixels; // below the foot point
		// HB-0355: the tile columns either side of a character its art can reach - the subject box's half width
		static constexpr int walk_behind_subject_reach_tiles = walk_behind_subject_half_width / tile_pixels;

		// HB-0342 see-through bubble, an oval (user, 2026-10-04): whole fade out to 32 px past the model, then a gentle
		// ease out over the feather beyond it. Art px, so it scales with the zoom like the art does.
		// The core ellipse passes through the drawn box's corners: its semi-axes are the half-extents times sqrt 2.
		static constexpr float bubble_core_scale = std::numbers::sqrt2_v<float>;
		static constexpr float bubble_margin_pixels = 32.0f;  // the whole fade reaches this far past the core
		static constexpr float bubble_feather_pixels = 48.0f; // then eases out (smoothstep) over this
		static constexpr float bubble_edge_pixels = bubble_margin_pixels + bubble_feather_pixels; // nothing past it
		// How much of the art fades at the bubble's centre: one value for everyone (user, 2026-10-04: no setting).
		static constexpr float bubble_strength = 0.6f;
		static constexpr double bubble_ease_seconds = 0.15;          // fades in or out once hidden or clear
		static constexpr double bubble_box_smoothing_seconds = 0.1;  // a swing or a pose change eases, never snaps
		// Occlusion samples over the body: a grid this coarse is about 100 lookups for a standing character.
		static constexpr int bubble_sample_step = 6;
		// Hidden means at least this many body samples under art: one alone is an anti-aliased fringe.
		static constexpr int bubble_min_covered_samples = 2;
		// HB-0648: a strike node fades only once it hides MORE than this share of the body: a rock the player brushes
		// stays solid, so the node being mined still reads as the thing being struck.
		static constexpr double resource_bubble_hidden_share = 0.5;
		// HB-0653: a faded node turns solid again only once it hides LESS than this share: the swing moves the body
		// a little each frame, and the gap keeps it from crossing the enter share back and forth (no flicker).
		static constexpr double resource_bubble_leave_share = 0.35;

		// HB-0681 footprint mask: the bubble never fades art over an object's unwalkable tiles. Draw px unless noted.
		// A quarter-resolution coverage map, built on the CPU each frame the bubble is up; the shaders blend it smooth.
		static constexpr int bubble_mask_texel_pixels = 4;  // coarse is enough: the edge is feathered wider than this
		static constexpr int bubble_mask_side_texels = bubble_mask_max_texels; // a side; bigger is clipped
		static constexpr float bubble_footprint_grow_pixels = 8.0f;   // the kept area reaches this far past the tiles
		static constexpr float bubble_footprint_corner_radius_pixels = 16.0f; // convex corners round to this radius
		static constexpr float bubble_footprint_feather_pixels = 7.0f; // then eases out over this (smoothstep)
		// The tile union is eroded by (corner radius - grow), then grown by the corner radius: a net grow of `grow`
		// whose convex corners are circular arcs, so no tile square or diamond point reads. One box blur softens the rest.
		static constexpr float bubble_footprint_erode_pixels =
			bubble_footprint_corner_radius_pixels - bubble_footprint_grow_pixels;
		static constexpr float bubble_footprint_reach_pixels =
			bubble_footprint_corner_radius_pixels + bubble_footprint_feather_pixels;
		// Chamfer distance weights (5-7-11 over a 5-per-texel axis step): within about 2% of Euclidean.
		static constexpr int chamfer_axial = 5;
		static constexpr int chamfer_diagonal = 7;
		static constexpr int chamfer_knight = 11;
		static constexpr std::uint16_t chamfer_far = 20000; // "no source yet"; + a step never wraps a u16
		// Builds the footprint mask of the objects the bubble fades and hands it to the renderer (empty = none).
		void build_bubble_mask(renderer& target);
		std::vector<std::uint16_t> m_bubble_mask_to_tiles;   // chamfer distance (units of 1/5 texel) to a tile texel
		std::vector<std::uint16_t> m_bubble_mask_to_clear;   // ... to a clear texel, for the erosion
		std::vector<std::uint8_t> m_bubble_mask_texels;      // the finished coverage, row-major, 255 = keep whole
		std::vector<std::uint8_t> m_bubble_mask_blurred;     // the blur's output, swapped in
		int m_bubble_mask_tiles = 0;                          // footprint tiles inside the mask this frame
		int m_bubble_mask_w = 0;
		int m_bubble_mask_h = 0;
#ifdef DEF_CLAUDE_TESTING
		long long m_bubble_mask_build_micros = 0;  // this frame's mask build time, for the probe
		long long m_bubble_mask_upload_micros = 0; // ... and the renderer's set_bubble_mask (repack + upload)
#endif

		// Objects anchor at the tile's top-left, as the original drew them at (tile centre - 16).
		static constexpr int object_anchor_offset = 0;

		// The baked radial falloff's resolution.
		static constexpr int night_glow_texture_size = 256;

		// THE AIRBORNE SHADOW POOL (HB-0397): an unlit spell layer in the air darkens a soft round patch straight
		// below it. Higher is wider and fainter - the same shade spread over more ground (area-conserving).
		// Reach gained per world px of lift: the light pool's own slope, so both pools agree.
		static constexpr double airborne_shadow_reach_per_lift = lifted_pool_reach_per_lift;
		// Opacity at ground level, as a share of full shadow darkness: a contact shade, lighter than a body's.
		static constexpr double airborne_shadow_peak = 0.6;
		// Below this opacity a pool is invisible on any ground, so it is not drawn at all.
		static constexpr double airborne_shadow_min_opacity = 0.04;

		// PETS (HB-0437): the follow and a gentle float. Each pet's look (offsets, ring, orb, effects, timings, tiers)
		// is its pets_registry.json row (HB-0471).
		static constexpr double pet_follow_rate = 6.0; // per second: ~95% of the way in half a second, a floaty follow
		static constexpr double pet_snap_tiles = 4.0; // a jump this far is a teleport or a map change: snap, never glide
		static constexpr double pet_snap_distance = pet_snap_tiles * tile_pixels;
		static constexpr double pet_bob_pixels = 1.5;
		static constexpr double pet_bob_speed = 2.2; // radians per second
		static constexpr double pet_orb_trail_alpha = 0.35; // the k-th trail frame draws at this / k
		// The glow's breathing on top of its tier strength.
		static constexpr double pet_glow_pulse = 0.08;
		static constexpr double pet_glow_pulse_speed = 3.0; // radians per second
		// Sparks: the look is data (effects.hba data/particle_emitters.json, HB-0449); see particle_emitter_id.
		static constexpr std::uint64_t pet_spark_seed = 0x706574ull; // "pet": sparks need no fresh seed per run
		// The ground light under a lit tier, before the lifted-pool share and reach.
		static constexpr double pet_pool_radius = 11.0; // subtle: a faint tint under the angel (user, 2026-10-10)
		static constexpr double pet_pool_intensity = 0.16;
		static constexpr double pet_pool_intensity_per_size = 0.04;
		// HB-0438: the summon flash is effect data (effects.json `flash`, named per pet); its growth per tier here.
		static constexpr double pet_flash_radius_per_tier = 5.0;
		// Both parts sort on the owner's tile at the entity tie; the layer order puts them either side of the owner.
		static constexpr int entity_draw_tie = 1;
		static constexpr int pet_back_layer_order = -1;
		static constexpr int pet_front_layer_order = 1;
		// Turns of the ring added before stepping a trail back, so its frame index never goes negative.
		static constexpr std::int64_t pet_trail_wrap_turns = 4;

		// The ground light is two tiers (user, 2026-07-29): a bounded bright BEAM inside a wide soft FIELD.
		// The shares are independent multipliers on the ground intensity, free to sum past 1.
		static constexpr double pool_beam_fraction = 0.43; // the beam's radius as a fraction of the authored field's
		static constexpr double pool_beam_share = 0.72;    // the beam is the light you SEE - the bright bounded pool
		static constexpr double pool_field_share = 0.473;  // the spill, across the whole authored radius
		static constexpr double pool_field_power = ground_pool_falloff_power; // a long faint taper (light_source.h)
		static constexpr double pool_beam_power = 1.6;      // outside its plateau the beam falls firmly, and then stops

		// The beam's plateau (its visible edge) is derived from intensity: a hard-burning lamp lays a lit disc.
		static constexpr double beam_plateau_max = 0.62;
		// quantised, so a flickering flame never re-bakes its texture per frame
		static constexpr int beam_ladder_steps = 6;

		[[nodiscard]] static double beam_plateau_for_rung(int rung);

		[[nodiscard]] static int beam_rung_for(const light_emitter& emitter);

		// A cone mask's radial curve as one integer, for both the bake and the cache key: beam rungs, then the field.
		static constexpr int cone_field_bucket = beam_ladder_steps;
		static constexpr int cone_tier_buckets = beam_ladder_steps + 1;

		// Share of intensity a pool carries when the emitter also has a visible source (the core spends the rest).
		static constexpr double lit_source_pool_share = 0.375;

		// The visible source: an overdriven additive bloom on the composited world, white-hot centre, tinted skirt.
		// Deliberately small, so the fixture stays visible with a hot point inside it.
		static constexpr float source_core_radius = 17.0f;   // world px; a point INSIDE the art, not a pool over it
		static constexpr float source_core_whiten = 0.55f;   // how far the tint slides toward white before overdriving
		static constexpr float source_core_alpha = 235.0f;   // additive alpha per unit of intensity
		static constexpr float source_core_overdrive = 1.95f; // how far past ONE pass a full-strength source pushes
		static constexpr double source_core_min_pass = 0.5;  // below half a level a pass rounds away to nothing

		// The halo: a wide soft tinted bloom under the core; light concentrated at the head reads as elevation.
		// world px; big enough to sit around the head, not over the post
		static constexpr float source_halo_radius = 46.0f;
		// additive alpha per unit of intensity - a suggestion, not a pass
		static constexpr float source_halo_alpha = 66.0f;

		// How much of an emitter's intensity reaches its pool: one with a visible source splits it with the core.
		[[nodiscard]] static float pool_intensity(const light_emitter& emitter);

		// A flicker moves the pool's reach smoothly (sqrt of brightness); the beam rung stays on steady intensity.
		[[nodiscard]] static float pool_reach_scale(const light_emitter& emitter);

		[[nodiscard]] static color scaled_tint(const color& tint, float intensity);

		// An emitter's ground light, resolved once so the field and the light layer cannot disagree.
		struct ground_light
		{
			color field_lit = unlit_color; // the wide soft spill, over the whole authored radius
			color beam_lit = unlit_color;  // the bright bounded footprint inside it
			// Additive passes per tier: N passes of scale / N keep the hue where one 8-bit pass would clamp to white.
			int field_passes = 1;
			int beam_passes = 1;
			int beam_rung = 0;
			bool has_beam = false;
		};

		// The colour for ONE pass, plus how many passes to draw, for a tier that wants `scale` of the tint.
		[[nodiscard]] static std::pair<color, int> overdriven(const color& tint, double scale);

		[[nodiscard]] static ground_light ground_light_for(const light_emitter& emitter);

		// How strongly a local emitter claims a caster's shadow, on the celestial 0..1 scale.
		// Normalised to the emitter's pool centre, so only shape, distance and intensity decide it.
		static constexpr double lamp_shadow_authority = 1.0;

		// "Throws everywhere" is a cone of full_circle_degrees (angles.h): a fitting with no projection cone.
		// The narrowest cone edge a claim ramps over, which keeps that ramp's divisor off zero.
		static constexpr double min_cone_edge_radians = 1e-6;

		// How many times a local light's band stacks into the shadow mask; a look dial, not a physical constant.
		static constexpr int local_shadow_occlusion_passes = 5;

		// The strike's height is measured from the channel (back - front: cloud to ground), not declared.
		// A height <= 0 would make shadow_claim_at skip the strike, so the order matters.
		[[nodiscard]] static double strike_height_of(std::span<const world_point> channel);
		// A strike is a broad WASH plus a CHANNEL (soft glow around an overexposed core).
		static constexpr double lightning_wash_gain = 0.95;               // how hard a full-envelope flash burns
		static constexpr double lightning_channel_glow_gain = 3.0;
		static constexpr double lightning_channel_core_gain = 9.0;
		static constexpr float lightning_channel_glow_half_width = 96.0f; // px either side of the channel
		static constexpr float lightning_channel_core_half_width = 11.0f;
		static constexpr color lightning_strike_tint = world_colors::lightning_strike_tint;

		// The depth stamp encodes (tile_y, tile_x) relative to the view in two 8-bit channels, biased for the margin.
		static constexpr int depth_tile_bias = 8;      // tiles of headroom before the view origin
		static constexpr int depth_channel_max = 255;  // one 8-bit channel
		// HB-0342: an art pixel this opaque hides what is behind it - the walk-behind test's own coverage cut, rounded.
		static constexpr int bubble_cover_alpha =
			static_cast<int>(walk_behind_coverage_cut * static_cast<float>(depth_channel_max) + 0.5f);

		// A tile's row sits half a row in: the one origin the stamp and every light share.
		static constexpr double depth_tile_center_row = 0.5;

		// How many tile rows a light's occlusion ramps over. Not a physical constant - it is what keeps an
		// occluder's edge from reading as a cliff, and one and a half rows is roughly the depth a sprite occupies.
		static constexpr float pool_depth_softness = 1.5f;

		// FIXTURE CULLING. A pool's reach grows with sqrt(flicker_scale), at most sqrt(1 + flame_flicker_max); this is
		// the bound 1 + f / 2, which is never below that root (sqrt has no constexpr form).
		static constexpr double flicker_reach_bound = 1.0 + static_cast<double>(light_emitters::flame_flicker_max) / 2.0;
		// A rotated cone quad's box is at most sqrt(2) times its radius on each axis (the disc's is 1x), rounded up.
		static constexpr float cone_quad_box_bound = 1.4143f;
		// Screen px of slack on the draw cull, so a box exactly on the edge is still drawn.
		static constexpr float light_cull_slack_pixels = 2.0f;
		// Past a tile light's reach, how far off view it still gathers: a caster in its pool can be drawn in view while
		// its foot point is not (the tallest body art), and must keep that light's shadow claim.
		static constexpr double light_cull_caster_margin_pixels = 256.0;
		// How far below the flame's cell the wall search looks for the floor, tiles.
		static constexpr int wall_depth_search_rows = 8;
		// The tile-light scan reports its cost only past this (a derived bake reports when costly).
		static constexpr double tile_light_scan_report_ms = 2.0;

		// A flame's pulse in -1..1: three close, incommensurate waves so it drifts rather than jitters.
		[[nodiscard]] static double flame_noise(double t);
		// Its three waves: weights summing to 1, incommensurate rates and arbitrary phases.
		static constexpr double flame_wave_a_weight = 0.64;
		static constexpr double flame_wave_b_weight = 0.25;
		static constexpr double flame_wave_b_rate = 1.87;
		static constexpr double flame_wave_b_phase = 1.7;
		static constexpr double flame_wave_c_weight = 0.11;
		static constexpr double flame_wave_c_rate = 3.19;
		static constexpr double flame_wave_c_phase = 4.1;
		// An arbitrary offset so a flame's AIM is not driven by the same point on the curve as its brightness.
		// Dimming exactly as it leans reads as mechanical; a real flame does both on its own schedule.
		static constexpr double flame_sway_phase = 2.9;

		// Minimum spacing of a channel's spine points, as a fraction of the ribbon's half-width.
		static constexpr double channel_min_step_per_half_width = 0.6;

		// A map row in the stamp's units (view-relative, biased, clamped); every producer and consumer uses it.
		[[nodiscard]] static double depth_row_biased(double row, int view_tile_y);

		// A light's fractional row in stamp units; the override is optional because negative rows are valid.
		[[nodiscard]] static float depth_row_of(const light_emitter& emitter, int view_tile_y);
		// The row a visible source's halo and core compare at (light_emitter::source_depth_row, else the pool's).
		[[nodiscard]] static float source_depth_row_of(const light_emitter& emitter, int view_tile_y);

		// A sort row as a stamp tint: red the whole row, green the fraction (16 bits), alpha full = a sprite is here.
		[[nodiscard]] static color depth_tint_for(double row, int view_tile_y);
		// The depth stamp's grass bands (HB-0742, HB-0745, HB-0747, HB-0808; grass_blades.hlsl reads them):
		// - sorted art (alpha-over, premultiplied, a = coverage): red + green = the sort row; blue / a = what it is -
		//   0..24 an open object such as a tree (roots grow under it; its edge intrusion scale over 0..24), 64 a body,
		//   160..255 an object keeping roots off (its intrusion scale over 160..255, clear of the shader's half);
		// - marks (tint_blend::mark: red and green 0, a -> 0, so blue - a > half): blue 192 a ground-layer object with
		//   no intrusion (the beds), 200..250 one with intrusion (its scale over 200..250), 255 a dropped item (hard
		//   edged). A soft mark edge reads lower blue, so it errs toward the item-like cover, never toward intrusion.
		static constexpr std::uint8_t grass_blocked_blue_base = 160;
		static constexpr std::uint8_t grass_blocked_blue_span = 95;
		static constexpr std::uint8_t grass_open_blue_span = 24;
		static constexpr std::uint8_t grass_roots_open = 0; // art that is no object: roots grow, no intrusion
		static constexpr std::uint8_t grass_cover_mark = 192;
		static constexpr std::uint8_t grass_intrusion_mark_base = 200;
		static constexpr std::uint8_t grass_intrusion_mark_span = 50;
		// HB-0745: a dropped item marks the stamp with this blue as tint_blend::mark - more blue than coverage, which no
		// alpha-over art blend can leave - so the grass shader draws no blade over it and the item sits on top of the
		// grass; the rows under it keep their value and lose coverage, so no light is cut by it
		static constexpr std::uint8_t grass_ground_item_mark = 255;
		// HB-0747: a body's (any entity's, a corpse's too) stamp blue, so a blade it presses can yield to it
		// (grass_blades.hlsl body_mark):
		// a quarter, under the shader's standing-art half so a body never keeps roots off, and far enough over open art's
		// 0 that a half-covered edge still reads as a body
		static constexpr std::uint8_t grass_body_mark = 64;

		[[nodiscard]] static double local_shadow_claim(const light_emitter& emitter, double caster_x, double caster_y);

		// The band wave: two non-harmonic rates (rad/s) so it never visibly repeats, weighted to peak at 1.
		static constexpr double band_wave_speed_a = 0.9;
		static constexpr double band_wave_speed_b = 1.47;
		static constexpr double band_wave_weight_a = 0.62;
		static constexpr double band_wave_weight_b = 0.38;
		// the second wave's phase runs this much faster than the first's, so the pair never share a crest for long
		static constexpr double band_wave_phase_ratio_b = 1.7;
		// One tree's ambient-life phase, seeded from its tile position: two multipliers spread neighbouring
		// trees so their wind cycle - and the fireflies orbiting them - never move in lockstep.
		static constexpr double tree_phase_per_tile_x = 13.7;
		static constexpr double tree_phase_per_tile_y = 7.3;

		// Map-object animation (data/object_animations.json -> object_animations): the wind trees and the campfire
		// cycle their frames through one path. A tree-sway animation settles smoothly on the Tree sway toggle.
		// Tree sway toggles remembered, so a toggle made while trees are still settling from the last stays smooth;
		// more than the toggle can be mashed within one settle window.
		static constexpr std::size_t tree_sway_toggle_memory = 16;
		// Tree sway toggles alternate on and off, so a toggle's state follows from its parity counted from the newest.
		static constexpr std::size_t tree_sway_toggle_states = 2;
		// Which of an animation's frames shows now (offset from its first), honouring the Tree sway toggles for the
		// animations that follow them (smooth stop and start).
		[[nodiscard]] int animation_frame_offset(const object_animations::animation& anim, double time,
		                                         double phase) const;
		// Records a Tree sway change against the ambient clock; called each update.
		void note_tree_sway_setting();

		// The art a map object draws from: a wind tree resolves to its first wind frame (and the wind sheet's shadow
		// masks), anything else to its object frame. Frame size and pivot match either way.
		struct object_art_ref
		{
			sprite* art = nullptr;
			shadow_caster* shadows = nullptr;
			std::size_t sheet = 0;
			std::size_t frame = 0;
			const object_animations::animation* animation = nullptr; // cycles its frames from `frame`
		};
		// `stump`: the felled tree's stump art (its own sheet), else the standing one. A type without stump art gets an
		// empty sprite (zero-size frames), so it draws nothing while its tiles stay blocked.
		[[nodiscard]] object_art_ref object_art_of(std::uint16_t display_id, bool stump = false) const;
		// HB-0662: the recoloured art of an object whose type carries a tint (gameobjects.color_id), else nullptr
		[[nodiscard]] sprite* object_tinted_art(const map_object& object) const;
		// The frame an object shows at `time`: a wind tree's current wind frame, anything else ref.frame. The ground
		// shadow stays on ref.frame; the draw, the silhouette stamp and the bubble cover test follow the canopy.
		[[nodiscard]] std::size_t object_frame_now(const map_object& object, const object_art_ref& ref,
		                                           double time) const;
		// One tree's ambient-life phase, from its tile.
		[[nodiscard]] static double tree_phase_of(int tile_x, int tile_y);

		// The sway's shape; an invisible body (spells.md 4.80) and a pet's ripple ride this band mechanism.
		struct band_sway
		{
			double max_pixels = 0.0;   // the peak shift, where the profile is 1 and both waves crest together
			double pin_exponent = 0.0; // reach ~ height_fraction^exponent: 2 pins the base, 0 moves every band alike
			double speed = 1.0;        // a multiple of the two band wave rates
			double waves = 0.0;        // wavelengths the phase travels across the art's height (0 = one phase, a bend)
		};

		// An invisible body's ripple (spells.md 4.80): no pin, so every band of the body reaches alike.
		static constexpr double body_ripple_pin_exponent = 0.0;
		// Thinner bands than a crown's, since the body ripple's phase travels over the rows.
		static constexpr int body_ripple_band_pixels = 6;
		// Spreads bodies that went invisible together, as tile position spreads trees, so neighbouring ids never sit
		// at the same point of the cycle.
		static constexpr double body_ripple_phase_per_id = 2.39;
		// How far the end bands' clips run past their band, so no row of art falls outside every band.
		static constexpr int body_ripple_clip_reach = 4096;

		// The sideways shift at a given art row (art-local y, 0 = the art's top).
		[[nodiscard]] static double band_sway_offset(const band_sway& shape, double art_y, double frame_height,
		                                             double time, double phase);

		// A body's band draw (spells.md 4.80): the whole composite clipped per band, counted up from the foot.
		template <typename draw_at_x>
		static void draw_body_in_bands(renderer& target, const band_sway& shape, int foot_x, int foot_y,
		                               double body_height, double time, double phase, const draw_at_x& draw);

		// Fireflies: the drawn form of one bug - a bright head with a 1px trail of its own recent positions
		// (the stateless path lets the trail simply re-evaluate a few slices back in time).
		static constexpr int firefly_head_pixels = 2;
		static constexpr int firefly_trail_pixels = 1;
		static constexpr int firefly_trail_samples = 2;
		static constexpr double firefly_trail_step_seconds = 0.09;
		static constexpr float firefly_trail_falloff = 0.45f;         // alpha multiplier per trail step
		static constexpr color firefly_night_color = world_colors::firefly_night;
		static constexpr color firefly_day_color = world_colors::firefly_day;
		// The light a bug throws. Small and weak on purpose - a firefly lights the leaf it is next to, and a
		// swarm should read as specks that touch what they pass rather than as a row of little lamps.
		static constexpr float firefly_light_radius = 30.0f;
		static constexpr double firefly_light_intensity = 0.55;
		static constexpr float firefly_light_blink_floor = 0.42f; // dimmer than this and the bug does not emit at all
		static constexpr double firefly_light_night_floor = 0.15; // the bugs are out before their glow tells
		static constexpr int firefly_cull_margin = 96;            // px past the view a tree can still light into it

		// Pack a non-negative tile (x, y) into one key (tiles fit in 16 bits) - the streamed-teleport-tile set
		// and the debug tint lookups key off it.
		static constexpr int tile_key_y_bits = 16;
		static constexpr std::uint32_t tile_key_y_mask = 0xffffu;
		[[nodiscard]] static std::uint32_t pack_tile(int x, int y);

		// The on-screen label shown briefly after the 'o' shadow-mode toggle, so the change is visible.
		static constexpr double shadow_label_seconds = 2.0;      // total time the label stays up
		static constexpr double shadow_label_fade_seconds = 0.5; // it fades out over the last part of that time

		[[nodiscard]] static std::string_view shadow_mode_label(shadow_mode mode);

		// Cycles off -> crisp -> crisp_soft -> soft -> off, so the 'o' key visits every mode in turn.
		[[nodiscard]] static shadow_mode next_shadow_mode(shadow_mode mode);

		// click-to-move pacing
		// while the mouse is held, re-path toward the cursor this often
		static constexpr double repath_interval_seconds = 0.25;
		// right-click facing turns at most ~10/s (the original cadence)
		static constexpr double facing_throttle_seconds = 0.1;
		// re-probe the server clock + round-trip this often
		static constexpr double server_time_probe_interval_seconds = 3.0;
		// Most predicted steps that may be unconfirmed at once (the original's in-flight window). Prediction
		// pauses at this cap so a stalled/slow server cannot let the client run arbitrarily far ahead.
		static constexpr int max_in_flight_moves = 6;

#ifdef DEF_CLAUDE_TESTING
		// how far one arrow-key press nudges the debug free-cam (two tiles per press)
		static constexpr double free_cam_pan_pixels = tile_pixels * 2.0;
		// debug path overlay: planned path light green, the tile being stepped into darker green
		static constexpr color path_planned_color = world_colors::debug_path_planned;
		static constexpr color path_entering_color = world_colors::debug_path_entering;
		// debug tile tints (key 'h'), low alpha so the ground reads through. Per-tile precedence (one fill):
		// teleport > gameobject > non-walkable.
		static constexpr color tint_teleport_color = world_colors::debug_tint_teleport;
		static constexpr color tint_object_color = world_colors::debug_tint_object;
		static constexpr color tint_blocked_color = world_colors::debug_tint_blocked;
		// creature spawn overlay (key 'h'): the home anchor tile tinted, the spawn rectangle outlined (opaque
		// edges, not a fill, so the area inside reads through).
		static constexpr color tint_spawn_anchor_color = world_colors::debug_spawn_anchor;
		static constexpr color spawn_outline_color = world_colors::debug_spawn_outline;
#endif

		// Pathfinder walkability: in bounds, not blocked, not water (our deviation) and not occupied.
		class map_passability final : public hb::shared::game::passability
		{
		public:
			map_passability(const hb::shared::game::map_data& map, const std::unordered_set<std::uint32_t>& occupied)
				: m_map(map), m_occupied(occupied)
			{
			}

			[[nodiscard]] bool is_walkable(int x, int y) const override
			{
				return m_map.is_passable(x, y) && !m_occupied.contains(pack_tile(x, y));
			}

		private:
			const hb::shared::game::map_data& m_map;
			const std::unordered_set<std::uint32_t>& m_occupied;
		};

		// Click-to-move walkability (HB-0348): a teleport tile is a wall unless it is in the goal's own cluster, since
		// stepping on one always warps. Wraps the map's own passability; the shared pathfinder is untouched.
		class teleport_avoiding_passability final : public hb::shared::game::passability
		{
		public:
			teleport_avoiding_passability(const hb::shared::game::passability& inner,
			                              const std::unordered_set<std::uint32_t>& teleports,
			                              const std::unordered_set<std::uint32_t>& goal_cluster)
				: m_inner(inner), m_teleports(teleports), m_goal_cluster(goal_cluster)
			{
			}

			[[nodiscard]] bool is_walkable(int x, int y) const override
			{
				if (!m_inner.is_walkable(x, y))
				{
					return false;
				}
				const std::uint32_t key = pack_tile(x, y);
				return !m_teleports.contains(key) || m_goal_cluster.contains(key);
			}

		private:
			const hb::shared::game::passability& m_inner;
			const std::unordered_set<std::uint32_t>& m_teleports;
			const std::unordered_set<std::uint32_t>& m_goal_cluster;
		};

		// The AOI-streamed messages, buffered during a warp fade-out and replayed at the midpoint swap.
		[[nodiscard]] static bool is_streamed_aoi(hb::shared::net::message_id id);

		// HB-0399: an entity_motion_bundle, applied entry by entry in order, each as the old message it replaces.
		void apply_motion_bundle(const hb::shared::net::message& incoming);
		// The same bundle mid warp fade-out: steps and stops wait for the swap, turns apply live.
		void buffer_motion_bundle(const hb::shared::net::message& incoming);
		// Strict read; a malformed bundle is dropped, and the first one this screen sees is logged.
		[[nodiscard]] std::optional<hb::shared::net::entity_motion_bundle> read_motion_bundle(
			const hb::shared::net::message& incoming);
		void apply_motion_entry(const hb::shared::net::motion_entry& entry);
		void apply_motion_step(const hb::shared::net::motion_entry& entry);
		void apply_motion_stop(const hb::shared::net::motion_entry& entry);
		void apply_motion_turn(const hb::shared::net::motion_entry& entry);

		// The aura ground line: half a tile below the render anchor, the near edge of the entity's tile.
		static constexpr int aura_ground_line = tile_pixels / 2;

		// An aura is a ring centred on its owner.
		static constexpr int aura_center_divisor = 2;

		// Depth ties within a tile: 0 ground/decal, 1 entity, 2 air (rain, projectile, overhead aura).
		static constexpr int ground_draw_tie = 0;
		static constexpr int air_draw_tie = 2;

		// The shortest status fade, which keeps the ramp's divisor off zero.
		static constexpr double min_status_fade_seconds = 0.016;

		// True when the cursor's tile holds a ground item - drives the animated grab-hand cursor.
		[[nodiscard]] bool is_hovering_ground_item() const;
		// True when the pointer is over the world (not a window or the HUD) on a teleport pad or map-transition tile
		// from m_teleport_tiles, the set the teleport smoke draws (HB-0679).
		// HB-0810: also true on ground a click would snap onto a pad (teleport_snap_aim); reads the per-frame cache below.
		[[nodiscard]] bool is_hovering_teleport_tile() const;
		// HB-0810: settles the hovered pad once per frame (recomputed only when the hovered tile, the player's tile or
		// the pad set changed) and tells the smoke, which doubles the emission of that pad's cluster.
		void update_teleport_hover();
		struct teleport_hover_cache
		{
			bool valid = false;    // the fields below answer for the tiles below
			bool illusion = false; // Illusion mirrors the click, so no snap
			bool hovering = false; // a pad (or ground that snaps to one) is under the pointer
			hb::shared::game::tile_coord pointer_tile{};
			hb::shared::game::tile_coord player_tile{};
			hb::shared::game::tile_coord pad_tile{}; // the pad hovered, when hovering
		};
		teleport_hover_cache m_teleport_hover;
		enum class phase : std::uint8_t
		{
			connecting,
			entered,
			failed,
			// The world link died after a successful entry (warps included); distinct from pre-spawn `failed`.
			disconnected,
		};

		void apply_spawn(const hb::shared::net::world_enter_response& spawn);
		// Mirrors the server's world_rules snapshot (HB-0311): stat limits, combat config, swing, crit reach, shop
		// rates. Arrives after entry and again on every config reload that changes one.
		void apply_world_rules(const hb::shared::net::world_rules& rules);
		// The map's localized name from the content cache, or the raw internal name until it arrives.
		[[nodiscard]] std::string localized_map_name() const;
		// Entry could not complete: mark failed and swap the entering popup to the failure notice, whose body is the
		// lang.json `reason_id` and whose bold button (or Escape) returns to character select.
		void mark_enter_failed(std::string_view reason_id);
		// Connects to the world and queues the cache prime + the signed world_enter claim (also the clock_skew resend).
		[[nodiscard]] bool begin_world_entry();
		// the world's cache ledger arrived: queue the sync for what is missing, then the world-entry claim
		// (nullopt = the ledger could not be read: the claim goes out without a sync)
		void on_cache_ledger(const std::optional<hb::shared::net::cache_ledger>& ledger);
		// The failure notice's reason for a refused entry (world_enter_result); an unknown code gets the generic one.
		[[nodiscard]] static std::string_view enter_refusal_reason_id(hb::shared::net::world_enter_result result);
		// Input before entry: the entering popup is the whole screen (its button, and Escape when that shows).
		void handle_entry_event(const event& incoming);
		// The link dropped after entry: freeze the world, show the drop notice; Escape goes to the login screen.
		void mark_connection_lost();
		// The server teleported the player: snap to the destination, drop old-map state and load the new map.
		// `reload_map` false = a warp within the map already loaded: the snap and the restream, no map load.
		void apply_warp(const hb::shared::net::world_warp& warp, bool reload_map = true);
		// Start the teleport fade; the map switches at the fade-out midpoint, behind black.
		void begin_warp(const hb::shared::net::world_warp& warp);
		// A warp is our own Teleport when it stays on this map and lands on the tile we just aimed a destination spell at.
		[[nodiscard]] bool is_own_teleport(const hb::shared::net::world_warp& warp) const;
		void load_world_map();
		// A map that did not load: unready, and none of the previous map's lamps, water, fish or grass left over.
		void abandon_world_map();
		// The ground atlas for the loaded map, with the active holiday's overlay when one is on.
		void build_ground_atlas(tile_sheet_cache& sheets);
		// Stores the server's holiday (unknown value = none) and re-skins the loaded map's ground now.
		void set_active_holiday(std::uint8_t wire_value);
		// Draws ground tiles radially out from the player to the render margin; returns the tile count.
		std::size_t draw_map(renderer& target);
		// HB-0721: steps the ambient fish out to the render distance and, when water is under the view, draws them
		// into the fish layer. Returns the gain the water pass adds that layer at (0 = none drawn).
		[[nodiscard]] float step_and_draw_fish(renderer& target, bool water_shown, double frame_seconds);
		static constexpr float no_fish_gain = 0.0f;
		static constexpr float full_fish_gain = 1.0f; // each fish carries its own 40% (water_fish.cpp)
		// Loads objects.pak (the object ART) once. Object PLACEMENTS are server-owned: m_map_objects is
		// filled purely from the object_appeared stream, never from any client-side file.
		void load_map_objects();

		// The draw band outranks tile_y: a corpse draws behind every other renderable (user rule).
		// HB-0340: an object type's art rect relative to its anchor tile's top-left, measured once per display id.
		struct object_art_extent
		{
			int left = 0;
			int top = 0;
			int width = 0;
			int height = 0;
			int shadow_reach = 0; // px the type's shadow can fall past its art; 0 for a type that casts none
			bool measured = false;
		};

		// HB-0341: a type's walk-behind rows, one per tile column its art spans, derived once per type. LARGE (the
		// rule): the art spans more than one tile column, the type has a footprint, and some column's front row
		// differs from the anchor row - otherwise the single anchor row is exactly the same picture.
		struct object_depth_columns
		{
			int first_dx = 0;          // the art's leftmost tile column, from the anchor tile
			std::vector<int> front_dy; // per column: the front-most footprint row, from the anchor row
			int max_front_dy = 0;      // the nearest of them, for the cheap "could it hide this character" test
			bool large = false;
		};

		// One large object in view this frame, in draw order: what the occluder stamp holds, for the CPU tests.
		struct walk_behind_occluder
		{
			std::size_t item_index = 0; // its entry in m_draw_items
			const map_object* object = nullptr;
			const object_depth_columns* columns = nullptr;
			rect art; // view pixels
		};

		// A band, not an entity rule, because the sort needs a strict weak ordering.
		static constexpr int corpse_draw_band = 0; // dead entities: behind everything else in the pass
		static constexpr int live_draw_band = 1;   // everything else, ordered by tile row as before
		// One renderable, keyed by its anchor tile: greater tile_y then tile_x draws on top; ties order
		// ground (0), entity (1), air (2). Shared by the shadow and sprite passes.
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
			int arrow_index = -1;  // >= 0 = an arrow in flight (m_arrow_shots), in the air (HB-0375)
			// >= 0: one status aura, as an index into m_status_auras (a separate renderable so it can take tie 0).
			int aura_index = -1;
			// >= 0: one status puff (HB-0409), as an index into m_puffs; it outlives the host, so it sorts by its own tile.
			int puff_index = -1;
			// >= 0: one pet part (HB-0437), as an index into m_pet_draws; pet_front picks the angel + front ring.
			int pet_index = -1;
			bool pet_front = false;
			// Co-located spell layers keep their authored order; sort stability alone cannot guarantee it.
			int layer_order = 0;
			// The player's resolved worn gear, as an index into m_worn_pool (-1 = none), for three passes.
			int worn_index = -1;
			// Illusion's appearance swap (legacy world 0106 `masks_identity`): `entity` is a stand-in with the real id.
			bool disguised = false;
			// The light that casts this item's shadow, resolved once in build_draw_items.
			int shadow_source = celestial_shadow_source; // index into the controller's emitters, or celestial
			// strength 0 by default, which is also how "this renderable casts nothing" is carried - a ground
			// item and a rain streak never resolve a caster point, so they never get a projection
			shadow_projection shadow_cast{0.0f, 0.0f, 0.0f};
			// The status overlay colour, resolved once (spells.md 4.47); alpha 0 is none.
			color status_tint = world_colors::no_tint;
			// The draw model; per item, since entities can be under different statuses.
			status_tint_model status_tint_mode = status_tint_model::alpha;
			// The `replace` model's signed offset, already scaled through strength and fade.
			int status_offset_r = 0;
			int status_offset_g = 0;
			int status_offset_b = 0;
			// Whether this entity casts its shadow this frame (statuses.json `casts_shadow`; 1999 Game.cpp:8615).
			bool status_casts_shadow = true;
			// How solid the entity is drawn (spells.md 4.50 item 20): both layers' alphas, times the corpse fade.
			std::uint8_t status_body_alpha = opaque_body_alpha;
			// The veil's share alone: the one translucency that also scales the treatment.
			std::uint8_t status_veil_alpha = opaque_body_alpha;
			// The veil's ripple (spells.md 4.80), its reach scaled by the veil's level.
			status_ripple status_veil_ripple;
			// HB-0340: an object whose art is off-view but whose shadow can reach it - the shadow passes only.
			bool shadow_only = false;
			// HB-0341: a large object's column rows (null = the single anchor row), and its slot in
			// m_walk_behind_occluders once collect_walk_behind_occluders has run (-1 = none).
			const object_depth_columns* depth_columns = nullptr;
			int occluder_index = -1;
			// HB-0342: an object that can hide the local player and reaches its bubble; its art fades inside it.
			bool bubble_fade = false;
		};

		// HB-0342: the local player's drawn box, relative to its foot anchor (view px).
		struct bubble_extent
		{
			double left = 0.0;
			double top = 0.0;
			double right = 0.0;
			double bottom = 0.0;
		};

		// HB-0342: one object whose art overlaps the local player's body this frame, for the occlusion samples.
		struct bubble_candidate
		{
			const draw_item* item = nullptr;
			rect art;           // view pixels
			bool after = false; // draws after the player, so any opaque pixel of it hides the player
			// the art's alpha masks and the frame it shows this frame (a wind tree's current wind frame)
			const shadow_caster* shadows = nullptr;
			std::size_t sheet = 0;
			std::size_t frame = 0;
		};

		// The status aura (spells.md 4.39, spell_rendering.md D.4): stateless, drawn at the entity's current
		// position from a global clock, so it follows, needs no lifetime and dies with the entity.
		static constexpr double default_aura_frame_ms = 70.0;
		struct status_aura_art
		{
			int frame_start = 0;
			int frame_count = 1;
			double frame_ms = default_aura_frame_ms;
			effect_player::blend_mode blend = effect_player::blend_mode::additive;
			// How far down the sheet is pushed so its lowest ink reaches the ground (a floor, see aura_art_of).
			int ground_offset_y = 0;
			// How far across, so the sheet's ink column centres on the entity.
			int center_offset_x = 0;
			// The sheet's lowest ink in anchor space; an overhead aura pins it to the entity's silhouette.
			int ink_bottom = 0;
			// Set when the display is a puff trail (effects.json `puff_trail`): the status then emits puffs and
			// draws no ring. Points into effect_player's defs, which load once and are never rewritten.
			const puff_trail_spec* puff = nullptr;
		};
		// One aura to draw this frame: whose feet it sits at, which sheet, and where that sheet's name lives.
		struct status_aura_draw
		{
			const hb::shared::game::entity* subject = nullptr;
			const status_aura_art* art = nullptr; // into m_status_aura_art (stable; never erased)
			std::string_view effect_id;           // a view of that map's KEY, so nothing is copied per frame
			// How far down for THIS entity: overhead auras measure off the entity's own silhouette.
			int offset_y = 0;
			// The authored colour-mod (statuses.json) for a ring that shares its sheet with another.
			std::optional<color> tint;
			// How much of the body is there (spells.md 4.79): veil alpha times a retired corpse's fade.
			std::uint8_t alpha = opaque_body_alpha;
			// HB-0869: a special-ability aura steps as 1999's dynamic object did (see ability_aura_frame); -1 = a
			// status aura on the global clock
			int ability_aura_kind = -1;
			std::chrono::steady_clock::time_point ability_aura_since{};
		};
		// HB-0869: one ability aura's sheet, resolved once (art null = the effect is not authored; never retried)
		struct ability_aura_sheet
		{
			bool resolved = false;
			const status_aura_art* art = nullptr;
			std::string_view key;
			bool lit = false; // effects.json gives it a light block: it then draws through m_ability_auras
		};
		// HB-0869: the frame's ability auras as a light-layer "layer" (the interface draw_layer_lights reads from
		// effect_player and spell_player), so an aura's authored effects.json light reaches the light layer by the
		// same route an effect's does. Rebuilt every frame by gather_worn_glow_lights.
		class ability_aura_layer
		{
		public:
			struct instance
			{
				std::string_view effect; // the effect id (a view of a stable map key)
				int frame = 0;           // absolute sheet frame
				double world_x = 0.0;    // the wearer's live foot point
				double world_y = 0.0;
				std::uint8_t alpha = 255; // the wearer's veil fade: scales the sprite and the emitter's strength
			};
			explicit ability_aura_layer(const effect_player& effects) : m_effects(effects) {}
			void begin_frame() { m_instances.clear(); }
			void add(const instance& entry) { m_instances.push_back(entry); }
			[[nodiscard]] std::size_t world_sprite_count() const { return m_instances.size(); }
			void world_sprite_anchor(std::size_t index, double& world_x, double& world_y) const;
			[[nodiscard]] bool world_sprite_emits_light(std::size_t index) const;
			[[nodiscard]] bool world_sprite_light(std::size_t index, light_emitter& out) const;
			void draw_world_light(std::size_t index, renderer& target, const camera& view,
			                      effect_player::light_tier tier) const;
			void draw_world_sprite(std::size_t index, renderer& target, const camera& view) const;

		private:
			const effect_player& m_effects;
			std::vector<instance> m_instances;
		};

		// HB-0870: this frame's lit worn pieces as a light-layer "layer" for draw_layer_lights, so a worn glow's
		// silhouette gets the aura's depth test (a wearer behind a tree does not light the tree). Spill tier only.
		class worn_glow_layer
		{
		public:
			worn_glow_layer(entity_renderer& pieces, const camera& view) : m_pieces(pieces), m_view(view) {}
			[[nodiscard]] std::size_t world_sprite_count() const { return m_pieces.worn_glow_light_count(); }
			void world_sprite_anchor(std::size_t index, double& world_x, double& world_y) const
			{
				int screen_x = 0;
				int screen_y = 0;
				m_pieces.worn_glow_light_foot(index, screen_x, screen_y);
				world_x = m_view.to_world_x(screen_x);
				world_y = m_view.to_world_y(screen_y);
			}
			[[nodiscard]] bool world_sprite_emits_light(std::size_t) const { return false; } // the art draws itself
			void draw_world_light(std::size_t index, renderer&, const camera&, effect_player::light_tier tier) const
			{
				if (tier == effect_player::light_tier::spill)
				{
					m_pieces.draw_worn_glow_light(index);
				}
			}
			void draw_world_sprite(std::size_t, renderer&, const camera&) const {}

		private:
			entity_renderer& m_pieces;
			const camera& m_view;
		};

		// the sheet for a net::special_ability_aura value (attack, protect), or null for none
		[[nodiscard]] const ability_aura_sheet* ability_aura_sheet_of(std::uint8_t aura);
		// One body's static electricity this frame; drawn after the light layer, so no draw_item.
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
		// The world point a renderable casts its shadow from, and false when it casts none, so a
		// renderable that draws no shadow never makes its lamp pay for an empty mask.
		bool caster_world_point(const draw_item& item, double extra_seconds, double& world_x, double& world_y);

		// Gathers every renderable within the render radius and depth-sorts it into m_draw_items. Call once
		// per frame BEFORE either consumer below - both read the list, neither builds it.
		void build_draw_items(double extra_seconds);
		// One entity's status auras, as renderables of their own in the entity's band; ground under the body,
		// overhead over it. `fade_alpha` scales every ring and spark (spells.md 4.79), not the light.
		void push_status_auras(const hb::shared::game::entity& subject, bool is_player,
		                       std::span<const hb::shared::net::active_status_entry> statuses, int band,
		                       std::uint8_t fade_alpha, double extra_seconds, std::vector<draw_item>& items);
		// The aura's art, resolved once and memoized. nullptr when effects.json does not know the id - which
		// is the same "show nothing rather than guess" answer an unresolved content id gets everywhere else.
		[[nodiscard]] const status_aura_art* aura_art_of(const std::string& display_id,
		                                                 std::string_view& out_key);
		// ONE aura at its depth slot: the sheet's current global frame, at the entity's live foot point.
		void draw_status_aura(renderer& target, const draw_item& item, double extra_seconds);
		// HB-0869: draws one queued ability aura (draw_status_aura hands it over)
		void draw_ability_aura(renderer& target, const status_aura_draw& aura, double extra_seconds);
		// HB-0869: the wearer's attack / protect aura (net::special_ability_aura), queued like a status ring.
		void push_ability_aura(const hb::shared::game::entity& subject, std::uint8_t aura,
		                       std::chrono::steady_clock::time_point since, int band, std::uint8_t fade_alpha,
		                       std::vector<draw_item>& items);
		// HB-0869: the aura's frame at `elapsed_ms` since it appeared - 1999's step, an intro then a loop.
		[[nodiscard]] static int ability_aura_frame(std::uint8_t aura, std::int64_t elapsed_ms, int frame_count);
		// A puff-trail display (HB-0409) on one host: spawns a puff on the host's current tile when one is due.
		// `extra_seconds` is the frame's slide interpolation, so a puff leaves where the body is DRAWN.
		void emit_status_puffs(const hb::shared::game::entity& subject, bool is_player, std::string_view effect_id,
		                       const puff_trail_spec& spec, double extra_seconds);
		// One live puff at its depth slot: the art scaled to its size, faded by its own age.
		void draw_status_puff(renderer& target, const draw_item& item, double extra_seconds);

		// --- pets (HB-0437, HB-0438): in_game_screen_pets.cpp ---
		// One pet resolved for this frame, in world px; draw_item::pet_index points in here.
		struct pet_draw
		{
			pet* subject = nullptr;
			sprite* sheet = nullptr;          // the current action's sheet
			std::size_t frame = 0;            // its frame for the pet's facing and step
			const pet_entry* entry = nullptr;
			world_point anchor{};             // where the angel's frame pivots are added
			world_point ground{};             // the owner's foot row under the angel
			world_point ring_centre{};
			double lift = 0.0;                // ground row to the angel's middle
			double half_width = 0.0;          // the angel's half frame width
			double art_bottom = 0.0;          // world y of the angel frame's lowest row (the ripple's foot)
			double art_height = 0.0;
			// The OWNER's veil (invisibility), so the pet fades, ripples and loses its shadow exactly as its owner does.
			std::uint8_t veil_alpha = opaque_body_alpha;
			status_ripple ripple;
			bool casts_shadow = true;
			std::uint32_t ripple_id = 0;      // the owner's id: the pet ripples in step with its owner
		};
		// entity_appeared with kind pet: create the pet, or restate a known one (a new tier re-flashes).
		void on_pet_appeared(const hb::shared::net::entity_appeared& appeared);
		// The pet's owner if it is on screen: the local player or a streamed remote.
		[[nodiscard]] const hb::shared::game::entity* pet_owner(const pet& subject) const;
		// What the pet plays for its owner's current action.
		[[nodiscard]] static pet_action pet_action_for(const hb::shared::game::entity& owner);
		// Follow, animate, and shed this step's sparks.
		void update_pets(double step_seconds);
		void shed_pet_sparks(pet& subject, const pet_draw& placed, double step_seconds);
		// Resolve every pet for the frame and push its two parts: the back ring before its owner, the rest after.
		void push_pet_draws(double extra_seconds, std::vector<draw_item>& items);
		[[nodiscard]] bool place_pet(pet& subject, double extra_seconds, pet_draw& out);
		// a vanished pet: the owner hears its unsummon when the server removed it (HB-0446)
		void on_pet_vanished(std::uint32_t object_id, std::uint8_t reason);
		[[nodiscard]] world_point pet_target_anchor(const pet& subject, const hb::shared::game::entity& owner,
		                                            double extra_seconds) const;
		void draw_pet_part(renderer& target, const draw_item& item);
		// One part (back ring, or angel + glow + front ring) shifted `shift_x` view px, at `alpha` (0..1).
		void draw_pet_layers(renderer& target, const pet_draw& placed, bool front, int shift_x, double alpha);
		void draw_pet_rings(renderer& target, const pet_draw& placed, bool front_half, int shift_x, double alpha);
		void draw_pet_sparks(renderer& target, const pet& subject, double alpha);
		void draw_pet_flash(renderer& target, const pet_draw& placed, double alpha);
		// The pet's veil from its owner's (status_body_alpha_of / the veil's ripple), resolved into `out`.
		void resolve_pet_veil(const pet& subject, pet_draw& out) const;
		// The pet's summon flash record (effects.json, named by its registry row), or the built-in defaults when missing.
		[[nodiscard]] const flash_spec& pet_flash(const pet& subject) const;
		// The flash's area bloom over the composited world (the over-expose pass), capped by daylight.
		void draw_pet_flash_blooms(renderer& target);
		// HB-0424: the critical-strike count centred on the stance face, in the cast name's bold face and backdrop
		void draw_critical_count(renderer& target, const rect& frame, int count, bool dimmed);
		// HB-0424: false only once the server has said none are held; a critical is then never armed or sent
		bool critical_strike_held() const;
		// HB-0774: criticals need 100% mastery in the wielded weapon's skill (bare hands: Hand to hand)
		[[nodiscard]] bool weapon_mastery_full() const;
		// The item in the right hand or both hands as the shared swing rule reads it (held = false: bare hands).
		[[nodiscard]] hb::shared::game::swing_item wielded_swing_item() const;
		// ...and that worn piece itself, with its cache row (nullptr: bare hands, or a row the cache lacks).
		[[nodiscard]] const panel_item* wielded_weapon_piece() const;
		// a worn piece as the shared swing rule reads it, from its cache row (held = false: a row the cache lacks)
		[[nodiscard]] hb::shared::game::swing_item piece_swing_item(const panel_item& piece) const;
		// HB-0775: the local player's FULL stats (base + gear + status) every item requirement is judged on.
		[[nodiscard]] hb::shared::game::requirement_stats own_full_stats() const;
		// HB-0775: how much slower than a full swing the local player's melee swing winds up, whole percent (the
		// server's swing_slow_pct_of, from the same shared rule); 0 for bare hands, a bow or a resource strike.
		[[nodiscard]] int own_swing_slow_pct() const;
		// HB-0840 E.7: the local player's Agile haste, whole percent: the worn copies' attack_speed_percent affix
		// values summed (melee swings and bow shots alike), within game::affix_haste_max; 0 with none.
		[[nodiscard]] int own_swing_haste_pct() const;
		// HB-0840: one full swing or shot at `haste_pct`, in seconds: world_rules' swing shortened by it, never below
		// attack_swing_floor_ms (game::hasted_swing_ms); the plain swing at 0.
		[[nodiscard]] double hasted_swing_seconds(int haste_pct) const;
		// HB-0840: before the own swing or shot starts: its haste predicted from the worn copies, the player re-timed
		void predict_own_swing_haste();
		// HB-0840: an observed player's swing re-timed by its attack_event's haste, before its pose starts
		void retime_remote_swing(remote_entity& remote, int haste_pct);
		// that remote's current full swing (the world's plain swing before any event)
		[[nodiscard]] double swing_seconds_of(const remote_entity& remote) const;
		// HB-0775: the real seconds a swing at `slow_pct` adds to its full swing of `swing_seconds` (the hasted one,
		// HB-0840), all of it wind-up.
		[[nodiscard]] static double swing_wind_up_extra_seconds(int slow_pct, double swing_seconds);
		// HB-0775: the own swing's attack_event echo: a higher server percent (a stat change in flight) lengthens
		// the busy gate and the stretch of the swing still playing; a lower one never shortens them.
		void adopt_own_swing_slow_pct(int server_slow_pct);
		// HB-0840: the same for the haste: a LOWER server haste than predicted (the swing is longer) lengthens the
		// busy gate by the difference; a higher one never shortens it.
		void adopt_own_swing_haste_pct(int server_haste_pct);
		// HB-0775: advances a player entity, playing a melee swing's frames before its impact slower by `slow_pct`
		// and the rest at the normal pace, so the impact lands on the same art frame (wind_up_timing). `swing_seconds`
		// is this instance's full swing (hasted, HB-0840).
		static void advance_player(hb::shared::game::entity& subject, int slow_pct, double swing_seconds,
		                           double step_seconds);
		// The angel's alpha under its summon flash: hidden at the peak, revealed as the flash fades.
		[[nodiscard]] double pet_flash_level(const pet& subject) const;
		// A lit tier's ground light (the lifted pool, HB-0397) and the base tier's shadow pool.
		void gather_pet_lights(double extra_seconds);
		void draw_pet_shadow_pools(renderer& target);
		// One effect layer's per-pixel lights (effect_player or spell_player): each lit sprite's lightmap at `tier`,
		// depth-compared on the sprite's own row. The spill tier then draws the sprite additively over its lightmap
		// so night cannot dim it; the core tier is the lightmap alone.
		template <typename layer_player>
		void draw_layer_lights(renderer& target, const layer_player& layer, effect_player::light_tier tier,
		                       bool depth_lit_wanted, int depth_view_tile_y, bool pools);
		// Every gathered body's static electricity, after the light layer, through the frame's depth compare.
		void draw_status_statics(renderer& target, double extra_seconds, bool depth_lit_wanted,
		                         int depth_view_tile_y);
		// HB-0365: a critical swing's attack_event starts its static at the blow's impact, hit or miss.
		void start_critical_static(const hb::shared::net::attack_event& event, double impact_seconds);
		// A streamed body's live foot and measured height, as the lightning-hit static reads them; false when gone.
		[[nodiscard]] bool locate_critical_body(std::uint32_t id, double extra_seconds, critical_static::body& out);
		// The strikes' feet follow their bodies while both are streamed, at the frame's interpolated instant.
		void track_critical_statics(double extra_seconds);
		// Every live strike's static, after the light layer, each arc cut at its own root's row.
		void draw_critical_statics(renderer& target, bool depth_lit_wanted, int depth_view_tile_y);
		// One entity's overlay fade on one layer (spells.md 4.47, 4.76): the highest-priority record on `layer`
		// wins, and `level` eases toward it; on a dead body a departed status drops at once (4.79).
		void advance_status_overlay(std::span<const hb::shared::net::active_status_entry> statuses,
		                            std::uint32_t revision,
		                            std::chrono::steady_clock::time_point received_at, status_body_layer layer,
		                            bool dead, status_overlay_fade& fade, double step_seconds) const;
		// The colour that fade paints RIGHT NOW - the held overlay with its alpha scaled by `level`. Alpha 0
		// means "draw nothing", which is both "no status" and "the ebb has finished".
		[[nodiscard]] static color status_tint_of(const status_overlay_fade& fade);
		// The `replace` offset right now: signed, so three ints rather than a colour.
		static void status_offsets_of(const status_overlay_fade& fade, int& out_r, int& out_g, int& out_b);
		// How solid the body is drawn right now, eased on the colour's `level` (spells.md 4.50 item 20).
		[[nodiscard]] static std::uint8_t status_body_alpha_of(const status_overlay_fade& fade);
		// One body's two layers resolved onto its draw item (spells.md 4.76); the veil's share carried apart.
		static void resolve_status_body(draw_item& item, const status_overlay_fade& treatment,
		                                const status_overlay_fade& veil);
		// The key audit: statuses.json and icon-table keys checked against the cached status names, one warning
		// per miss, since a misspelled key is otherwise silent. Runs once per cache rebuild.
		void audit_status_key_bindings();
#ifdef DEF_CLAUDE_TESTING
		// The held preview's ramp on the previewed record's own layer; only the record's source differs.
		void advance_status_preview(status_overlay_fade& fade, double step_seconds) const;
#endif
		// The shadow field for `source` (celestial or one emitter), drawn into the light buffer:
		// once for the sky before any pool, then per lamp right after its own pool.
		void draw_world_shadows(renderer& target, double extra_seconds, int source);
		// Every unlit airborne spell layer's soft pool, into the sky's shadow mask before any caster is stamped.
		void draw_airborne_shadow_pools(renderer& target);
		void draw_airborne_shadow_pool(renderer& target, const spell_player::airborne_body& body);
		// One caster's band into the shadow mask with its footprint stamped over it, interleaved in depth order.
		void draw_caster_shadow(renderer& target, const draw_item& item, double extra_seconds,
		                        shadow_mode shadow);
		// `worn` decides whether a player's gear is stamped as well as its body - the shadow mask passes
		// nothing, the depth stamp passes the resolved list. See the definition for why they differ.
		void stamp_caster_silhouette(renderer& target, const draw_item& item, double extra_seconds,
		                             std::span<const equipped_visual> worn, const color& tint);
		// The world in depth order: objects, the player and streamed entities, by anchor tile (y, then x).
		void draw_world_sprites(renderer& target, double extra_seconds);
		// HB-0747: effect art (effects, spell layers, status auras and puffs, arrows in flight) draws over the grass;
		// while grass is live the sprite pass leaves it out and this draws it after the blades, in the same order
		[[nodiscard]] static bool is_effect_art(const draw_item& item);
		// An entity's drawn alpha: the corpse fade times its status translucency (the sprite pass and the player mask)
		[[nodiscard]] static std::uint8_t entity_body_alpha(const draw_item& item);
		void draw_effect_art(renderer& target, const draw_item& item, double extra_seconds);
		// `tap_rings`: the walk clicks' rings join the ground layer (no depth-lit pass this frame to draw them)
		void draw_effects_after_grass(renderer& target, double extra_seconds, bool tap_rings);
		void draw_over_puffs(renderer& target, double extra_seconds); // the over-layer puffs, past the depth sort
		// The trails a body leaves under itself (the dash afterimage, the Dark Knights set's smoke); effect art too.
		[[nodiscard]] bool wears_set_shadow(const draw_item& item) const;
		[[nodiscard]] bool has_body_trail(const draw_item& item) const;
		void draw_body_trails(const draw_item& item, double now);
		void draw_set_shimmer(const draw_item& item, double extra_seconds); // the set's smoke over the body
		// a tree's fireflies: the far half of each orbit (under its art) or the near half (over it)
		void draw_tree_fireflies(renderer& target, const draw_item& item, double extra_seconds, bool front_pass);
		// The depth stamp: each item's footprint tinted with its sort row; the ground is derived, not stamped.
		void draw_world_depth(renderer& target, double extra_seconds);
		// HB-0743: the renderer's player mask, while the bubble is live: the art the fade really ran on, then the local
		// player's silhouette. After the sprites (the fade's own pass), before the grass
		void draw_player_mask(renderer& target, double extra_seconds);
		// An entity's body pass: through its veil's ripple when it carries one and the Graphics toggle allows it, else
		// once at screen_x (spells.md 4.80). Shared by the sprite pass and the player mask, so both shift the same bands.
		template <typename draw_at_x>
		void draw_entity_rippled(renderer& target, const draw_item& item, int screen_x, int screen_y,
		                         double extra_seconds, const draw_at_x& draw);
		// HB-0743: one body into the player mask in `tint`, as the sprite pass draws it, when it reaches the bubble
		void mask_body(renderer& target, const draw_item& item, double extra_seconds, const color& tint,
		               tint_blend blend);
		// The tile row the depth stamp's encoding is relative to: the one at the view's own origin.
		[[nodiscard]] int depth_view_tile_y() const;

		// --- HB-0340 art-extent culling ---
		// By value: the table grows on first sight of an id, which would move a returned reference. A stump has its
		// own extent (its own art).
		[[nodiscard]] object_art_extent object_art_extent_of(std::uint16_t display_id, bool stump = false);
		// Whether a view-pixel rect, grown by `margin` on every side, touches the world view (with its bottom overscan).
		[[nodiscard]] bool reaches_view(const rect& area, int margin) const;
		[[nodiscard]] static bool rects_overlap(const rect& a, const rect& b);

		// --- HB-0341 walk-behind depth ---
		// The type's columns, derived on first sight after each content change (refresh_object_footprints clears).
		[[nodiscard]] const object_depth_columns& depth_columns_of(const map_object& object);
		// The large objects in the sorted list, in draw order, with their art rects this frame.
		void collect_walk_behind_occluders();
		// The occluder stamp: every large object in view, its whole silhouette, each column at its own row.
		void draw_world_occluders(renderer& target);
		// One large object's rows per tile column, in stamp units, for the column stamp and the smoke repaint. The
		// span is m_column_rows: valid until the next call.
		[[nodiscard]] column_depth_rows object_column_rows(const walk_behind_occluder& occluder, int view_tile_y);
		// HB-0355: a large object's front row per world tile column - the one comparison the sort and the smoke share.
		[[nodiscard]] static object_front_rows front_rows_of(const map_object& object, const object_depth_columns& columns);
		// HB-0355: everything on a tile in front of a large object's column (the object sorts on its anchor row) moves
		// to just after that object, so the walk-behind test decides it; run on the list before the sort.
		static void raise_over_large_objects(std::vector<draw_item>& items);
		// Opens the walk-behind test for a character whose art can meet a nearer column; false = draw as before.
		// `item_index` is its slot in m_draw_items; `bubble` false keeps the old discard (the depth stamp).
		[[nodiscard]] bool begin_subject_walk_behind(renderer& target, const world_point& foot, int view_tile_y,
		                                             std::size_t item_index, bool bubble);
		// The row of the occluder's tile column under a view x, clamped to the columns it has.
		[[nodiscard]] double occluder_column_row(const walk_behind_occluder& occluder, int view_x, int& column) const;

		// --- HB-0342 see-through bubble ---
		// Whether the object's art stands up and so can hide a character: decals and flat walk-ons cannot.
		[[nodiscard]] static bool object_can_hide(const map_object& object);
		// Marks the objects to fade, tests whether the local player is hidden, and hands the renderer this frame's
		// bubble. Runs after the draw list and the occluder stamp, before anything draws.
		void prepare_bubble(renderer& target, double extra_seconds);
		// Whether one object's art hides the view pixel from the local player at `player_row`.
		[[nodiscard]] bool bubble_point_hidden(const bubble_candidate& candidate, int view_x, int view_y,
		                                       double player_row) const;
		// HB-0648: whether more than `share` of the body's solid samples sit under this one candidate's opaque
		// pixels; `anchor_x/y` is the player's foot on screen.
		[[nodiscard]] bool resource_hides_body(const bubble_candidate& candidate, int anchor_x, int anchor_y,
		                                       double player_row, double share);
		// Eases the bubble's weight and box toward this frame's measurement.
		void advance_bubble(double step_seconds);
#ifdef DEF_CLAUDE_TESTING
		// The CPU's account for the probe and journal: the last-drawn large object whose art rect holds the view
		// pixel and whose column there is nearer than `row` (by rect, not coverage).
		[[nodiscard]] const walk_behind_occluder* occluder_in_front(int view_x, int view_y, double row,
		                                                            int& column) const;
#endif
		// One path emitter's light; `amount` is this tier's share (spill in the light layer, excess in over-expose).
		void draw_channel_light(renderer& target, const light_emitter& emitter, double amount);

		// The fixture lights (light_emitters.json) onto the controller, behind the one night switch both kinds share.
		void gather_fixture_lights(double extra_seconds);
		// Object-mounted lights, in world pixels, at the frame the object draws (`frames`, the frame's own pivot).
		void gather_object_lights(double extra_seconds);
		// Tile and map-spot lights from the map-load scan, row-culled to the view (rescanned after a reload).
		void gather_tile_lights();
		// The map-load scan (plans/completed/tile_lighting.md 5.5): every lit cell of this map, row-sorted; map spots win over
		// tile lights and an empty one removes its cell. Skipped on indoor maps and when nothing can light this map.
		void scan_tile_lights();
		// A lit cell's wall row: the first walkable row at or below the flame's cell (the floor in front of it).
		[[nodiscard]] double wall_depth_row(int anchor_x, int anchor_y,
		                                    const light_emitters::light_source_def& light) const;
		// How far past its cell a tile light can reach, px: its farthest offset plus its pool and halo.
		[[nodiscard]] static double tile_light_reach(const light_emitters::light_source_def& light);

		// Where a fixture light compares in depth, as its gatherer knows it.
		struct fixture_depth
		{
			int tile_x = 0;
			int tile_y = 0;
			std::optional<double> row_override; // a wall light's row; empty = the pool centre's
			// the flame never compares nearer than this row (its own art's stamp); empty = the pool's row
			std::optional<double> source_floor_row;
		};
		// ONE emitter from an authored light whose art top-left is (art_left, art_top) in world px; both gatherers.
		[[nodiscard]] light_emitter make_emitter(const light_emitters::light_source_def& light, double art_left,
		                                         double art_top, const fixture_depth& depth) const;
		// The light_clock pin (testing builds), else nullopt: the one place both clocks below read it.
		[[nodiscard]] std::optional<double> light_clock_pin() const;
		// The clock a fixture's flicker and sway run on (pinned by light_clock in testing builds).
		[[nodiscard]] double light_flicker_seconds() const;
		// The time a fixture light picks its object's frame at: the draw's own instant (or the pin).
		[[nodiscard]] double light_frame_seconds(double extra_seconds) const;
		// Whether a screen-space box around (centre_x, centre_y) touches the view. An off-view pool or flame is skipped
		// at the draw, where it adds nothing; it stays in the list, so no caster's shadow claim changes.
		[[nodiscard]] bool light_box_in_view(float centre_x, float centre_y, float half_width, float half_height) const;
		// The fireflies' glow, view-culled, at the same interpolated instant the bugs are drawn.
		void gather_firefly_lights(double extra_seconds);
		// Every treated body's authored LIGHT (statuses.json "light", status_light) - berserk's warm pool - so the
		// light layer lifts the dark where that body stands instead of burying its glow. Rides the body's fade.
		void gather_status_lights(double extra_seconds);
		// HB-0869: a worn glow's and an active ability aura's light, on every wearer in view
		void gather_worn_glow_lights(double extra_seconds);
		// Overlays a player's worn gear, faded with the body; `self_composite` runs the per-piece sheen variant.
		void draw_player_equipment(const hb::shared::game::entity& subject,
		                           std::span<const equipped_visual> worn, int x, int y,
		                           std::uint8_t alpha = entity_opaque_alpha,
		                           const color* self_composite = nullptr);
		// The behind-the-body gear (a cape facing the camera), drawn before the body so it occludes it.
		void draw_player_equipment_under(const hb::shared::game::entity& subject,
		                                 std::span<const equipped_visual> worn, int x, int y,
		                                 std::uint8_t alpha = entity_opaque_alpha,
		                                 const color* self_composite = nullptr);
		// Resolves a worn-item snapshot to the world models to overlay (skips pieces with no model pak).
		std::vector<equipped_visual> build_worn(std::span<const panel_item> equipped) const;
		// The worn list an item's worn_index points at, or an empty span for anything that has none.
		[[nodiscard]] std::span<const equipped_visual> worn_of(const draw_item& item) const;
		// Registers every dialog factory; each factory builds and wires its instance.
		void register_dialogs();
		// Dialog factories: build + wire a fresh instance. The manager calls these when an id is opened.
		[[nodiscard]] std::unique_ptr<dialog> make_inventory_dialog();       // bag: drag persist + equip + unequip-drop
		[[nodiscard]] std::unique_ptr<dialog> make_character_sheet_dialog(); // equipment doll + stats; unequip wired
		[[nodiscard]] std::unique_ptr<dialog> make_minimap_dialog();         // draggable corner minimap, pointed at m_minimap
		[[nodiscard]] std::unique_ptr<dialog> make_big_map_dialog();         // near-full-screen map (M), same LOD pyramid
		// Feeds both map windows the player's glide position at the interpolated instant the camera follows.
		void feed_map_windows_player(double extra_seconds);
		// World-drop seam: drop on the player's tile, only when released over the world; confirms first if set.
		bool drop_item_on_player_tile(const drag_payload& payload);
		// The quantity a bag/equipped item holds (0 if not found) - drives the "is this a stack?" branch that opens
		// the amount picker instead of the plain confirm.
		[[nodiscard]] int item_bag_quantity(std::uint64_t row_id) const;
		// the same minus the units windows hold (HB-0834): drop, sell and the pickers act on these
		[[nodiscard]] int item_free_quantity(std::uint64_t row_id);
		// Queue the drop and update the bag optimistically; the server's inventory_update corrects a rejection.
		void perform_drop(std::uint64_t row_id, int quantity);
		// The drop-confirm modal's result: apply "don't ask again" (turns the warn setting off + persists) and, if
		// confirmed, drop the pending item.
		void on_drop_confirm(bool confirmed, bool dont_ask_again);
		// Open + configure the amount-picker for the pending item's stack (1..count).
		void open_drop_quantity(std::uint64_t row_id);
		// The amount-picker modal's result: if confirmed, drop `quantity` of the pending item.
		void on_drop_quantity(bool confirmed, int quantity);
		// The confirmation prompt for an owned item ("Drop <name>?"), or a generic prompt when the name is unknown.
		[[nodiscard]] rich_text::template_text drop_confirm_message(std::uint64_t row_id) const;
		std::uint64_t m_pending_drop_row_id = 0; // the item awaiting the drop-confirm modal's decision (0 = none)
		// Selling a stack reuses the same picker (its own callback): open it for the pending item, then on confirm
		// send the sell request for `quantity`. A single item sells at once with no picker.
		void open_sell_quantity(std::uint64_t row_id);
		void on_sell_quantity(bool confirmed, int quantity);
		std::uint64_t m_pending_sell_row_id = 0; // the stacked item awaiting the sell amount-picker's decision (0 = none)
		// Draws the combat-feedback overlay (above the world): each creature's name label and the floating
		// damage numbers. Drawn crisp in the UI layer, positioned from each creature's silhouette top.
		void draw_entity_overlays(renderer& target, double extra_seconds);
		// The horizontal scale from the 640-logical world view to the (possibly wider) UI width, so world-anchored
		// overlays (nameplates, damage numbers) sit over their entity in widescreen. Identity at 4:3 / letterbox.
		[[nodiscard]] float overlay_scale() const;
		// The scale every world-anchored text takes (graphics_settings.h, world_text_scale); UI text never sees it.
		[[nodiscard]] float world_text_scale() const;
		// Whether ground-item name labels are currently shown (hold mode: while Alt is held; toggle mode: latched).
		[[nodiscard]] bool ground_names_visible() const;
		// Draws the Alt-revealed name label above each in-view ground tile (top item, ellipsis if stacked).
		void draw_ground_item_labels(renderer& target);
		// One in-view tile's label: only the top item is named; a stack appends an ellipsis (Diablo-style).
		struct tile_label
		{
			const ground_item* top = nullptr;
			int count = 0;
		};
		// One label laid out for this frame: its text, and its plate in UI px (moved apart from its neighbours).
		struct placed_label
		{
			std::string text;
			int tile_x = 0; // the item's tile: a click on the plate walks there
			int tile_y = 0;
			float left = 0.0f;
			float top = 0.0f;
			float width = 0.0f;
			float height = 0.0f;
			color ink{}; // HB-0840: the name's ink (the pale tint, else the label style's)
		};
		// Pushes colliding plates apart vertically, each staying over its own item (HB-0497).
		static void separate_ground_labels(std::vector<placed_label>& labels, float spacing);
		// the label plate under a UI point, from the last drawn layout (after the nudge), or null
		[[nodiscard]] const placed_label* ground_label_at(int ui_x, int ui_y) const;
		// Every world label's face, style and anchor (world_label.h): ground items and the bobber hint (HB-0715).
		struct label_point
		{
			float x = 0.0f;
			float y = 0.0f;
		};
		[[nodiscard]] font& world_label_font(float world_scale);
		[[nodiscard]] static world_label_style world_label_style_at(float world_scale, const color& plate);
		// A world pixel in the labels' overlay space.
		[[nodiscard]] label_point world_label_anchor(int world_x, int world_y) const;
		// Which of a target's three columns a readout belongs to: direct centre, splash left or right
		// (user, 2026-09-07). The columns stack independently.
		enum class readout_column : std::uint8_t
		{
			centre, // a direct hit, and every melee blow and pool change there has ever been
			left,
			right
		};
		// What a progress readout (a gain of the local player) is: the pools float in the left column, experience
		// in the right (user, 2026-10-29, layout 2 "Pools left, experience right"). `none` is damage / a spell word.
		enum class readout_pool : std::uint8_t
		{
			none,
			health,
			mana,
			stamina,
			experience
		};
		// Which face and size one readout draws at, shared by the draw and both measurements.
		struct readout_style
		{
			font* base = nullptr;              // the pinned face; its line height is the pre-scale measurement
			font_face face = font_face::general;  // what the draw pass resolves its atlas from
			double scale = 1.0;                // pre-world-scale multiplier applied to that face
		};
		// Which of the three 1999 size tiers a readout draws in.
		enum class readout_tier : std::uint8_t
		{
			small,  // the small overlay face
			medium, // the combat face
			big     // the combat face, one size step up
		};
		// A word is always medium (1999 drew " * Failed! *" in type 1); a figure tiers by its amount.
		[[nodiscard]] static readout_tier damage_number_tier(int amount, bool has_label);
		// The face/size for one readout; `splash` shrinks it down to a floor (damage_number_splash_scale).
		[[nodiscard]] readout_style damage_number_style(int amount, bool has_label, bool splash) const;
		// Bakes every damage-number atlas (each tier, direct and splash) at the current world scale, so the first
		// number of a fight does not bake mid-frame (HB-0398). Called at world entry.
		void prewarm_damage_number_fonts();
		// Ages the floating damage numbers (rise + fade) and drops expired ones.
		void update_damage_numbers(double step_seconds);
		// Spawns a direct (centre-column) number keyed on `anchor_id`; the caller picks the head or pool anchor.
		void spawn_damage_number(std::uint32_t anchor_id, int amount, double foot_world_x, double foot_world_y,
		                         bool is_heal = false);
		// Floats a gain of the local player ("+N" / "+N XP") in its column; a gain of the same pool inside the merge
		// window joins the live figure instead of stacking. Spending never reaches here.
		void spawn_progress_readout(readout_pool pool, int amount);
		// The text a readout draws: a label, a progress figure or a damage figure.
		[[nodiscard]] static std::string readout_text_of(int amount, bool is_heal, readout_pool pool);
		// The ink of a progress readout: health green, mana blue, stamina yellow, experience pink.
		[[nodiscard]] static color progress_readout_color(readout_pool pool);
		// Where a new readout of `height` starts: the lowest row free right now in the same column.
		[[nodiscard]] float next_damage_stack_offset(std::uint32_t anchor_id, readout_column column,
		                                             float height) const;
		// One readout's own line height in the same units: the face and size the draw pass will pick for this
		// amount, MEASURED off that font rather than derived from the scale factors by hand.
		[[nodiscard]] float damage_number_height(int amount, bool has_label, bool splash) const;
		// Half the width of one readout in pre-world-scale logical px, measured off the base face.
		[[nodiscard]] float damage_number_half_width(std::string_view text, const readout_style& style) const;
		// Which side a new splash readout takes (lowest free, ties left) and its centre-to-centre distance.
		void place_splash_readout(std::uint32_t anchor_id, std::string_view text, const readout_style& style,
		                          float height, readout_column& column, float& side_offset) const;
		// The spell twin: an element-tinted figure or a neutral word (spells.md 4.75). `from_spell` gates the tint,
		// `is_heal` the wording, and `splash` (off the wire) alone puts a readout in a side column.
		void spawn_spell_number(std::uint32_t anchor_id, int amount, double foot_world_x, double foot_world_y,
		                        bool from_spell, hb::shared::game::damage_element element, std::string label,
		                        bool is_heal = false, bool splash = false);
		// IDENTIFY: the topmost streamed entity under the point, both verdicts resolved; the screen's only hit test.
		[[nodiscard]] cursor_pick pick_at(int logical_x, int logical_y);
		// Resolves the frame's pick from the current mouse position into m_cursor_pick (+ m_hovered_creature_id).
		// Called once per simulation step, before anything reads it.
		void update_cursor_pick();
		// The streamed remote with this object id, or nullptr - how a pick's id becomes an entity again.
		[[nodiscard]] const remote_entity* remote_of(std::uint32_t object_id) const;
		// The local player or a streamed remote by object id; nullptr when neither is known.
		[[nodiscard]] const hb::shared::game::entity* world_entity_of(std::uint32_t object_id) const;
		// Whether that id is a player (ourselves or a remote player) rather than a creature: picks the art's masks.
		[[nodiscard]] bool world_entity_is_player(std::uint32_t object_id) const;
		// TARGET: may the player attack this entity now - a no-damage zone, then the shared may_strike table on its
		// permission, safe mode and a held Ctrl (HB-0378). Swings and bow shots; never read while a spell is armed.
		[[nodiscard]] bool attackable_target(const remote_entity& remote) const;
		// The attack_modes bits a request carries now (HB-0378): the Home-key latch (persisted, starts off) and a
		// held Ctrl. Cast TARGETING still reads the latch alone (user rule, 2026-09-07).
		[[nodiscard]] std::uint8_t attack_modes_now() const;
		[[nodiscard]] bool spell_safe_attack_armed() const;
		// Flips the persisted safe-attack latch with its notice (Home key, right-click on the combat button; HB-0426).
		void toggle_safe_attack();

		// --- HB-0633 hotkeys (in_game_screen_hotkeys.cpp) ---
		// Tracks every key's down state and fires a RELEASE action on the release of the key that armed it.
		// true = the event was a hotkey's and is consumed.
		bool handle_hotkey_event(const event& incoming);
		// Keeps the held-key table current for every key event, whoever consumes it.
		void track_key_state(const event& incoming);
		// forgets every held key and armed release (focus lost, a modal opened)
		void release_all_keys();
		// a chat input has the keyboard: every key is the player's text
		[[nodiscard]] bool typing() const;
		// A HOLD action is down now; never while the player types (all input goes to chat then).
		[[nodiscard]] bool action_held(input_action action) const;
		// Runs one RELEASE action.
		void run_action(input_action action);
		void toggle_run_latch();
		void toggle_minimap_shown();
		void cycle_shadow_mode();
		void zoom_minimap(int steps);
		void toggle_friends();
		// Uses the first bag item whose use effect is `kind` (Q / W / E); a notice when the bag holds none.
		void use_quick_potion(hb::shared::game::item_effect kind, std::string_view none_notice);
		void cast_spell_slot(int slot);
		// opens the entered character's profile and adopts its saved slots
		void load_spell_slots(std::uint32_t character_id, std::string_view character_name);
		// HB-0787 phase 2: restores the profile's window layout (places, open windows, chat log size) and starts
		// keeping it
		void apply_profile_layout();
		void report_window_placement(dialog_id id, const dialog_manager::placement_report& placed);
		void save_spell_slot(int slot);
		void recast_last_spell();
#ifdef DEF_CLAUDE_TESTING
		void run_debug_action(input_action action);
#endif
		// Whether a swing would be no-op'd by the zone: the whole map's damage flag, or a no-damage pad under
		// either party. The server is the real authority; this keeps the cursor and the click honest.
		[[nodiscard]] bool zone_blocks_damage(const hb::shared::game::entity& target) const;
		void leave_to_menu();
		// Closes the world link on purpose (leaving the world), so the fade-out's polls do not report a drop.
		void close_connection_on_purpose();
		// Settings System-tab actions: revive at home, or return to character select (still signed in).
		void revive_character();
		void switch_character();
		// Copies what the world has told this session - map, level, worn gear - into the login list's summary of the
		// character, so character select and its Start prefetch read the current state, not login's (HB-0178).
		void refresh_character_summary();
		// Local death: start the dying animation, freeze input, and drop any in-flight move/attack/pickup so the
		// player holds still until revive. Idempotent (guards on m_player_dead).
		void mark_local_player_dead();
		// The server says we are alive again (Resurrection revives in place): stand up and close the death window.
		void mark_local_player_revived();

		// --- combat / world audio (data-bound via sound_bindings) ---
		// Plays a sound at an entity's tile centre, with the entity as emitter for the per-entity voice cap.
		void play_sound_at(const hb::shared::game::entity& subject, std::string_view sound_id);
		// A ground item that just landed: the thud at its tile and three clustered dust puffs (1999 bSetItem).
		void play_drop_landing(std::uint32_t ground_instance_id, int tile_x, int tile_y);
		// The creature's voice for an action, resolved from its hb_world internal_name through the
		// creatures cache. Silent for players and for the 27 creatures the original never gave sounds.
		void play_creature_sound(const remote_entity& remote, sound_bindings::creature_sound action);
		// The weapon class an entity swings (local: equipped items, remote: `worn`); none is the hand attack.
		[[nodiscard]] sound_bindings::weapon_class weapon_class_of(std::uint32_t object_id) const;
		// The swing alone, on the attacker: a creature's attack voice, else the weapon swing (+ a critical's voice).
		void play_swing_sound(const hb::shared::net::attack_event& event, const hb::shared::game::entity* attacker,
		                      const remote_entity* attacker_remote);
		// HB-0715: a menu-type profession action's result (a cook, a catch; not a mining or woodcutting swing),
		// success = E23 (the mastery-up sting; the cheer is level-up only), failure = E24
		void play_profession_result(bool succeeded);
		// HB-0715: the object_sounds.json loops: started at each bound object in hearing range, stopped past it,
		// on depletion and when the object leaves
		void update_object_loops();
		void stop_object_loops();
		std::unordered_map<std::uint32_t, voice_handle> m_object_loops; // by object instance id
		// HB-0715: sets m_cooking.cooking and holds the cooking loop for exactly as long
		void hold_cooking_loop(bool cooking);
		voice_handle m_cooking_loop = invalid_voice_handle;
		// Fires the swing (on the attacker) and, when the blow lands, the impact (on the target) plus the
		// target's pain voice. Both weapon lookups read the ATTACKER's gear - the original's rule.
		void play_attack_sounds(const hb::shared::net::attack_event& event,
		                        const hb::shared::game::entity* attacker,
		                        const hb::shared::game::entity* target, const remote_entity* attacker_remote,
		                        const remote_entity* target_remote);
		// A landed melee blow's impact sounds on `target` (null: none), read from the attacker's weapon class.
		void play_melee_impact_sounds(std::uint32_t attacker_id, const hb::shared::game::entity* target,
		                              const remote_entity* target_remote);
		// A landed blow's impact (from the attacker's weapon class) on the target, then the target's pain voice.
		void play_impact_sounds(sound_bindings::weapon_class weapon, const hb::shared::game::entity& target,
		                        const remote_entity* target_remote);
		// A spell hit's recoil sounds on 1999's frames (thud on 4, voice on 5); a new recoil drops the last one's.
		void restart_recoil_sounds(const hb::shared::game::entity& target, bool target_is_creature, bool with_sounds);
		// One frame of the target's own hit action, as this instance plays it: the recoil sounds' unit.
		[[nodiscard]] static double recoil_frame_seconds(const hb::shared::game::entity& target,
		                                                 bool target_is_creature);
		// Counts the scheduled recoil sounds down and plays each on its frame. A target that has died or left the
		// stream first is dropped unplayed: a kill sounds its dying voice, never the recoil's.
		void update_recoil_sounds(double step_seconds);
		// Per-step footfalls: watches each visible entity's animation frame and fires on the frames the
		// original used, since nothing else in the client observes a frame CHANGE.
		void update_footstep_sounds();

		// --- click-to-move ---
		// In bounds, not blocked and not water (our deviation: 1999 let water pass).
		[[nodiscard]] bool tile_walkable(int tile_x, int tile_y) const;
		// Whether another streamed entity stands on the tile, so the pathfinder routes around it.
		[[nodiscard]] bool tile_entity_occupied(int tile_x, int tile_y) const;
		// The world pixel under a screen point, at that pixel's centre, via the camera transform.
		[[nodiscard]] world_point world_at_screen(int screen_x, int screen_y) const;
		// Tile under a screen point, via the camera transform (for click-to-move and hover).
		[[nodiscard]] hb::shared::game::tile_coord tile_at_screen(int screen_x, int screen_y) const;
		// HB-0400: a walk click's tap ring at the ground point under the screen point (journalled for the bridge).
		void spawn_tap_ring(int screen_x, int screen_y);
		// Turn the player to face the tile under a screen point (shared by the right-click and right-hold
		// facing paths); a no-op when the cursor is over the player's own tile.
		void face_cursor(int screen_x, int screen_y);
		// Pathfind to the tile and adopt the result. Illusion's mirror is applied at the intent call sites only.
		// Teleports are routed around unless the goal is one (HB-0348); a goal past one walks to the nearest tile
		// short of it, as an unreachable or blocked goal walks to the nearest reachable tile (HB-0765), unless that
		// blocked goal is just past a teleport hemmed in by walls, which it walks onto (HB-0807).
		void issue_move_to(int tile_x, int tile_y);
		// HB-0400: whether the last issue_move_to toward `goal` ordered a walk (a path adopted, nothing locking the
		// player) - read straight after it, never for an older order.
		[[nodiscard]] bool walk_ordered_to(hb::shared::game::tile_coord goal) const;
		// The teleport tiles 8-connected to `tile` (itself included), or empty when it is not a teleport: one
		// cluster has one destination, so any of its tiles is the same warp.
		[[nodiscard]] std::unordered_set<std::uint32_t> teleport_cluster_at(hb::shared::game::tile_coord tile) const;
		// HB-0429: the pathfinder pre-check's regions follow the map's walkable shape - built whole when a map loads,
		// then a tile an object footprint or a teleport changed is taken in locally.
		void build_path_regions();
		void note_path_tile_changed(int x, int y);
		void note_path_footprint_changed(const map_object& object);
		// Plans the order (regions first, then one search), then adopts the path or refuses the click.
		void plan_move(const hb::shared::game::passability& map, hb::shared::game::tile_coord start);
		// HB-0807: the teleport tile a click on unwalkable ground (m_move_goal) walks onto instead of stopping short of
		// it (path_planner.h, teleport_snap_goal); empty plans the click as given. Reads the refreshed safe regions.
		[[nodiscard]] std::optional<hb::shared::game::tile_coord> teleport_snap_aim(
			hb::shared::game::tile_coord start, hb::shared::game::tile_coord click) const;
		// Takes the tiles changed since the last request into the pre-check's regions (chunk-local; no whole flood).
		void refresh_path_regions();
#ifdef DEF_CLAUDE_TESTING
		// Keeps the request for the readout, hb_get_state's path and the journal's path_planned; `aim` is the tile
		// planned to, the click unless the teleport snap moved it.
		void record_path_plan(hb::shared::game::tile_coord start, hb::shared::game::tile_coord aim,
		                      const hb::shared::game::path_plan& plan);
#endif

		// --- ILLUSION (spells.md 4.50 items 25-28): both halves read the local player's own statuses ---
		// Is a status carrying `flag` live on the local player? An unresolved status contributes nothing.
		[[nodiscard]] bool local_status_flag_active(
			std::uint8_t hb::shared::net::status_effect_cache_row::* flag) const;
		// Illusion #80 / Mass Illusion #90: while this holds, every OTHER entity's NAMEPLATE reads as the
		// local player's own faction. See viewed_identity_of for exactly how far the lie reaches.
		[[nodiscard]] bool illusion_disguises_factions() const
		{
			return local_status_flag_active(&hb::shared::net::status_effect_cache_row::disguises_factions);
		}
		// Illusion Movement #77 / Mass #95: a player-chosen walk goal is mirrored through the player.
		[[nodiscard]] bool illusion_inverts_movement() const
		{
			return local_status_flag_active(&hb::shared::net::status_effect_cache_row::inverts_movement);
		}
		// Illusion #80 / Mass #90 (`masks_identity`): other players wear the local look and a masked name.
		[[nodiscard]] bool illusion_masks_identity() const
		{
			return local_status_flag_active(&hb::shared::net::status_effect_cache_row::masks_identity);
		}
		// A disguised remote player's stand-in: their pose, the local player's live appearance (not a 1999-style
		// snapshot, since the source is always the viewer). `slot` indexes m_disguise_pool.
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
		// The hover nameplate's two lines as text, shared by the draw and the probe.
		// Line 1: the name, or the masked placeholder under `masks_identity`.
		// HB-0638: plus a creature's title (creature.<internal>.role), empty for players and untitled kinds.
		struct plate_heading
		{
			std::string name;
			std::string role;
		};
		[[nodiscard]] plate_heading plate_heading_of(const remote_entity& remote) const;
		// the hovered plate's title width, re-measured only when its text or scale changes
		std::string m_plate_role_text;
		float m_plate_role_scale = 0.0f;
		int m_plate_role_width = 0;
		// A creature's template internal name, falling back to its registry art name; empty for a player.
		[[nodiscard]] std::string creature_internal_of(const remote_entity& remote) const;
		// HB-0638: a creature's name with its title on one line ("Kestra, The Guide"), or the name alone.
		[[nodiscard]] std::string titled_creature_name(const std::string& internal) const;
		// HB-0430: a summon's remaining lifetime as m:ss - only on the summoner's own copy, empty otherwise.
		[[nodiscard]] static std::string plate_summon_countdown_of(const remote_entity& remote);
		// Whether the entity carries the Berserk status (HB-0433): the plate's 'Berserked' subtitle.
		[[nodiscard]] bool is_berserked(const remote_entity& remote) const;
		// Line 2: the allegiance, or 1999's "(Unknown)" under `disguises_factions`; the caller picks the colour.
		[[nodiscard]] std::string plate_allegiance_of(const hb::shared::game::entity& subject,
		                                              bool is_player) const;
		// The script subtitle lines drawn between them (HB-0395), resolved from the script_strings cache; re-resolved
		// only after a line or the cache changed. Widths are filled by measure_subtitle_plate.
		subtitle_plate& subtitle_plate_of(const remote_entity& remote) const;
		// A line's colour: its own when the script set one, else the 1999 gold (ui_colors::subtitle_default_gold).
		[[nodiscard]] static color subtitle_tint_of(const hb::shared::net::subtitle_line& line);
		// Measures the plate's lines with the plate font, once per text or scale change.
		static void measure_subtitle_plate(subtitle_plate& plate, const font& plate_font, float plate_scale);
		// When the current step's slide completes, start the next step of the planned path (re-pathing if
		// the next tile became unwalkable). Idles when the path is exhausted.
		void advance_along_path();

		// Apply a camera zoom: a 640x480 x zoom view with the anchor scaled, and the render radii scaled.
		void apply_camera_zoom(float zoom);

		// Reset the session-only dev view-state and run latch on a fresh enter; the perf overlay persists.
		void reset_session_view_state();

		// The teleport smoke (HB-0348): rebuilds its field when the teleport set changed, then advances its clocks.
		void update_teleport_smoke(renderer& target, double frame_seconds);
		// The smoke's mask from the occluder stamp this frame (HB-0355), or HB-0747's depth stamp after the grass;
		// false = no stamp, so it draws unmasked.
		[[nodiscard]] bool teleport_ground_depth(const renderer& target, ground_cover cover, ground_depth& depth,
		                                         ground_stamp stamp = ground_stamp::occluder) const;
		// The smoke of the tiles on or in front of one large object's anchor row, over that object's own art (HB-0355):
		// the drawn smoke straight after the object, or its light in the light layer.
		void draw_teleport_smoke_over(renderer& target, const walk_behind_occluder& occluder, bool light_layer,
		                              ground_stamp stamp = ground_stamp::occluder);
		// HB-0411: the destination spell's aim patch - this frame's tracking, snap and fade, then its clocks.
		void update_destination_aim(renderer& target, double frame_seconds);

#ifdef DEF_CLAUDE_TESTING
		// Debug verification aid: a tile-boundary lattice plus an outline of the tile the player
		// stands on, so seamless ground can be checked for alignment. Toggled with the 'g' key.
		void draw_tile_grid(renderer& target);
		// Debug perf view: the whole map scaled to the window with a player marker ('v'); returns tiles drawn.
		std::size_t draw_map_overview(renderer& target);
		// HB-0691 performance panel (perf_panel): gathers the world's counts and, every perf_panel::refresh_period,
		// refreshes it; draws the cached panel every frame.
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
		// Debug object-id labels; middle-click targets an object and the cursor probe reads art-local pixels.
		void draw_object_id_labels(renderer& target);

		// Agent journal: one record per streamed entity message whose content a two-client test asserts on.
		void journal_entity_moved(std::uint32_t object_id, int x, int y, bool running);
		void journal_entity_stopped(std::uint32_t object_id, int x, int y);
		// One record per entity_facing_changed applied, self included (`self` says which) - the receiving half
		// of a turn, so a two-client test can assert that B actually saw A turn.
		void journal_entity_facing(std::uint32_t object_id, std::uint8_t direction, bool is_self);
		void journal_entity_hp(std::uint32_t object_id, int hp, int max_hp);
		// A streamed entity left: `retired` (a corpse fading out) or `out_of_view`.
		void journal_entity_left(std::uint32_t object_id, std::string_view reason);
		// The map swap just applied, from `from` to m_map_name at (x, y): `reason` is `entry` or `warp`.
		void journal_map_changed(std::string_view from, int x, int y, std::string_view reason);
		// A wind-up began, ours or a remote caster's, for the server's cast_ms.
		void journal_spell_cast_begin(const hb::shared::net::spell_cast_begin& begin);
		void journal_entity_equipment(std::uint32_t object_id, std::size_t worn_count);
		void journal_entity_status(const hb::shared::net::entity_status_changed& status, bool is_self);
		void journal_attack_event(const hb::shared::net::attack_event& event);
		void journal_swing_resolution(const hb::shared::net::swing_resolution& resolution);
		// Agent journal: the attack_modes bits a swing put on the wire (HB-0378).
		void journal_attack_request(std::uint32_t target_id, std::uint8_t attack_type, std::uint8_t attack_modes);
		// Agent journal: the stance just switched to (un-networked fallback only).
		void journal_stance_changed();
		// Agent journal: the stance asked for, so a refusal is distinguishable from an input that never fired.
		void journal_stance_requested(bool combat);
		// Agent journal: the facing sent to the server; pairs with the observer's journal_entity_facing.
		void journal_facing_requested(std::uint8_t direction);
		// Agent journal: one player_stat_changed per mirrored field that moved, once per pump.
		void journal_stat_deltas();
		// Agent journal: a left click dropped by a cast in flight, with its reason (aim_sent / charging).
		void journal_cast_click_ignored(int screen_x, int screen_y, std::string_view reason);
		// Agent journal: one aim-patch event (snap / hidden / lock / unlock / faded / click_refused) with its state.
		void journal_aim_patch(std::string_view what, std::string_view detail);
		// Agent journal: the aim a release sent next to the cursor's own tile, proving entity clicks aim at bodies.
		void journal_cast_aim(std::uint32_t target_id, hb::shared::game::tile_coord aim,
		                      hb::shared::game::tile_coord cursor_tile, bool on_self);

		// The dev view state lives in game_settings; m_free_cam mirrors the APPLIED detach so its side effect
		// runs once when the setting flips.
		bool m_free_cam = false;
		// the object-ids overlay's middle-click target: the streamed object instance whose bounds are
		// outlined and whose art-local pixels the cursor probe reads. 0 = none; cleared when it streams out.
		std::uint32_t m_debug_target_object = 0;

		// HB-0755, the Object Editor (debug_object_editor, was the HB-0680 shadow editor): Shift+left-click on a map
		// object picks it (so does a plain click while the editor is shut or on its Shadow tab); a plain click on the
		// Footprint tab toggles a tile of the picked type. The watch discards unsaved shadow edits when the mode goes
		// off and gives the sky back on close. It never turns on the H tints.
		[[nodiscard]] std::unique_ptr<dialog> make_object_editor_dialog();
		void open_object_editor(std::uint32_t object_id);
		// opens the window when shut (HB-0802: on the Place tab when asked) and hands it the views; the window or nullptr
		[[nodiscard]] object_editor_dialog* open_object_editor_window(bool on_place_page);
		void object_editor_watch();
		// a world left press while the mode is on; true when the editor took it
		bool object_editor_click(const event& incoming);
		void toggle_footprint_tile(int x, int y);
		// re-blocks every streamed object of the art (its display-id footprint changed)
		void reapply_display_footprint(std::uint16_t display_id);
		void push_footprint_view();
		void revert_footprint_type();
		void ask_footprint_clear();
		void on_footprint_clear_confirm(bool confirmed);
		void say_footprint_saved(bool saved, const std::string& error);
		// the editor is open with an object picked: the H tints (when on) draw in front of objects
		[[nodiscard]] bool object_editor_selected();
		// the picked type's tiles outlined, its anchor marked; Footprint tab only, in front of everything
		void draw_object_footprint_marks(renderer& target);
		// one tile's 1 px outline inset by `inset` px (the tile editor's pad marks share it)
		void draw_tile_outline(renderer& target, int tile_x, int tile_y, const color& ink, int inset);
		// HB-0806: every object's footprint, by display id; before the type's cache rows
		object_footprint_overrides m_display_footprints{footprint_key::display};

		// HB-0802, the Object Editor's Place and Pivot tabs (in_game_screen_object_placement.cpp). Dev placements are
		// map objects only this client has: ids from dev_object_id_base up, never sent to the server (object_interaction
		// and resource_interaction refuse them), injected for the current map and dropped when the server streams an
		// object of the same art on the same tile ("authored").
		static constexpr std::uint32_t dev_object_id_base = 0xFF000000u;
		[[nodiscard]] static bool is_dev_object(std::uint32_t object_id) { return object_id >= dev_object_id_base; }
		// every display id the object sheets can draw, in id order (an animation's later cells are not listed)
		[[nodiscard]] std::vector<std::uint16_t> object_display_catalog();
		void wire_object_editor_place(object_editor_dialog& editor);
		void arm_dev_placement(std::uint16_t display_id);
		// drops the armed card and its highlight; leaving the Place tab keeps it as the Pivot tab's target, Escape and
		// right-click do not
		void disarm_dev_placement(bool keep_pivot_target);
		// sets the armed art on the clicked tile and saves the file
		void place_dev_object(const event& incoming);
		// Escape and right-click disarm, a world click places; true = consumed
		bool handle_dev_place_event(const event& incoming);
		void remove_last_dev_placement();
		// the catalog type the client saw with this display id (streamed objects, the interactions cache), if any
		[[nodiscard]] std::optional<std::uint32_t> known_type_of(std::uint16_t display_id) const;
		// takes every dev object out of m_map_objects (and off the map's blocking), then puts back this map's
		void reinject_dev_placements();
		// once a frame: inject on a new map, and flag placements the server now streams as authored
		void dev_placements_watch();
		bool save_dev_placements(); // false = not saved (the status line says why)
		void push_place_view();
		void draw_dev_placement_ghost(renderer& target, double extra_seconds);
		void draw_not_authored_labels(renderer& target);
		// the Pivot tab's target: the last card armed (until Stop, Escape, right-click or a new pick), else the picked object
		[[nodiscard]] std::uint16_t pivot_target();
		// object_appeared: remembers a type with this art, preferring one with a footprint (dev placements block it)
		void note_seen_object_type(std::uint16_t display_id, std::uint32_t gameobject_id);
		// the mode went off: unsaved pivot moves go back to what the file holds
		void discard_unsaved_pivots();
		void nudge_pivot(int dx, int dy);
		void save_pivots();
		void revert_pivot();
		// HB-0803: the Pivot tab's ground toggle for the pivot target's display id, live and saved to the dev overlay
		void set_ground_layer(bool ground);
		void push_pivot_view();
		// writes one display id's frame pivots into the live art (and its shadow bakes): its edit, or `to_base` its base
		void apply_pivot_entry(const pivot_override& entry, bool to_base);
		void apply_pivot_overrides();
		void object_pivots_moved(); // everything measured from the old pivots re-measures on sight
		[[nodiscard]] pivot_override pivot_entry_for(std::uint16_t display_id);
		object_placements m_dev_placements;
		object_pivot_overrides m_pivot_overrides; // the live set; the file holds the saved one
		std::unordered_set<std::uint16_t> m_unsaved_pivots;     // display ids whose live pivots differ from the file
		std::unordered_set<std::uint16_t> m_saved_pivot_ids;    // the display ids the file holds
		// the "not authored" labels: a placement's, a moved server object's, a removed one's
		enum class not_authored_kind : std::uint8_t
		{
			placed,
			moved,
			removed,
			count,
		};
		struct measured_label
		{
			float scale = 0.0f; // the world scale the width was measured at
			float width = 0.0f;
			std::string source; // the lang text it was measured from (a reloaded lang.json re-measures)
		};
		std::array<measured_label, static_cast<std::size_t>(not_authored_kind::count)> m_not_authored_labels{};
		void draw_not_authored_label(renderer& target, not_authored_kind kind, int tile_x, int tile_y);
		std::unordered_map<std::uint16_t, std::uint32_t> m_seen_object_types; // display id -> a streamed type
		std::vector<std::uint32_t> m_dev_object_ids;  // the dev objects in m_map_objects now
		std::optional<std::uint32_t> m_dev_injected_map; // the map they were injected for; nullopt = not yet
		std::uint16_t m_dev_armed_display_id = 0;
		std::uint16_t m_pivot_card_display_id = 0; // the card the Pivot tab edits (0 = the picked object)

		// HB-0802 Move / Remove / Revert on the picked object. A dev placement's own entry moves or goes; a server
		// object gets a spawn override (object_spawn_overrides), applied as it streams in: a removed one is withheld
		// from m_map_objects (drawn as a ghost while the editor is on, so it can be picked and reverted), a moved one
		// stands and blocks at its new tile. The server never hears of either.
		void apply_spawn_override(std::uint32_t object_id); // object_appeared, once the object is stored and blocking
		void forget_spawn_override_state(std::uint32_t object_id); // object_vanished
		// an object other than `self` already carries the override of this art on this tile (one object per override)
		[[nodiscard]] bool spawn_override_claimed(std::uint16_t display_id, int x, int y, std::uint32_t self) const;
		// Move / Remove on a server object whose override another object carries: says so, true = refused
		bool override_refused(std::uint32_t object_id, const map_object& object);
		// the tile the server streams this object on (a moved one's origin)
		[[nodiscard]] hb::shared::game::tile_coord streamed_tile_of(std::uint32_t object_id, const map_object& object) const;
		void set_object_tile(std::uint32_t object_id, map_object& object, int x, int y); // re-blocks it there
		void withhold_object(std::uint32_t object_id);
		void restore_withheld_object(std::uint32_t object_id);
		void begin_dev_move();
		void finish_dev_move(hb::shared::game::tile_coord tile);
		void cancel_dev_move();
		void remove_picked_object();
		void revert_picked_object();
		bool save_spawn_overrides(); // false = not saved (the status line says why)
		void push_pick_view();
		void say_place_status(std::string text);
		void draw_withheld_ghosts(renderer& target, double extra_seconds);
		object_spawn_overrides m_spawn_overrides;
		std::unordered_map<std::uint32_t, map_object> m_dev_withheld_objects; // removed server objects, at their tile
		std::unordered_map<std::uint32_t, hb::shared::game::tile_coord> m_dev_moved_origins; // moved: id -> streamed tile
		std::uint32_t m_dev_moving_object = 0; // Move pressed: its ghost follows the cursor until a click or Escape
		bool m_object_editor_was_on = false;          // the mode as last seen, to catch it switching off
		bool m_object_editor_dialog_was_open = false; // the dialog as last seen, to catch it closing
		bool m_object_editor_sky_touched = false;     // the time slider froze the sky
		std::optional<double> m_object_editor_prior_sky; // the sky override to restore on close

		// The Debug tab's time-of-day slider, local only: a move the window wrote holds the sky through
		// agent_set_time_of_day, the Server time button releases it, and the live sky is mirrored back each frame.
		void debug_sky_watch();
		struct debug_sky_mirror
		{
			float time01 = 0.0f;
			bool held = false;
		};
		std::optional<debug_sky_mirror> m_debug_sky_mirror; // what the watch last wrote; nullopt = not primed
		perf_panel m_perf_panel; // the Debug performance panel (HB-0691)
		std::size_t m_last_tiles_drawn = 0;
		// Lit effects this frame, tallied where the work happens; only the perf overlay reads it.
		std::size_t m_last_lit_effects = 0;

		// Creature spawn regions streamed for the tile-tint overlay; cleared on warp.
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
		bool m_connection_closed_on_purpose = false; // set by leaving the world; poll_network then stands down
		std::string m_character;
		std::string m_world_host;        // kept for the one clock_skew resend (HB-0573 v2)
		std::uint16_t m_world_port = 0;
		std::string m_ticket;
		bool m_entry_skew_retried = false;
		bool m_entry_claim_sent = false; // world_enter_request went out (it follows the cache ledger)
		bool m_late_ledger_logged = false; // a ledger after the cache phase is ignored, logged once
		std::chrono::steady_clock::time_point m_ledger_requested_at{}; // the ledger wait's start, for the deadline
		phase m_phase = phase::connecting;
		// HB-0900: why the world ended this session (session_ended), read when the drop notice opens; never a retry trigger
		hb::shared::net::session_end_reason m_session_end_reason = hb::shared::net::session_end_reason::unspecified;

		// camera zoom (HARD-CODED to default_camera_zoom, not a user setting): the linear zoom factor scales
		// the world view + the ground render radius. apply_camera_zoom (both ctors + the dev 'z' key) sets both;
		// objects and ground items cull against the view itself (HB-0340), so they need no radius.
		float m_camera_zoom = default_camera_zoom;
		int m_render_radius_tiles = 0; // ground render radius in tiles (ceil(base * zoom))

		// teleport fade transition. 'none' = not transitioning; 'out' = fading to black (the map switch runs
		// at the fade-out midpoint); 'in' = fading back in on the new map. Movement is locked while != none.
		enum class warp_fade : std::uint8_t { none, out, in };
		warp_fade m_warp_fade = warp_fade::none;
		double m_warp_fade_seconds = 0.0;
		hb::shared::net::world_warp m_pending_warp{}; // the warp applied at the fade-out midpoint
		// The new map's AOI streamed during the fade-out, replayed after the midpoint swap.
		std::vector<hb::shared::net::message> m_warp_aoi_buffer;
		// Notices that arrive before the world-enter response (level gold owed at entry), shown once it lands.
		static constexpr std::size_t max_entry_notices = 8; // a handful at most; bounds a misbehaving link
		std::vector<hb::shared::net::message> m_entry_notices;
		bool m_warp_replay_ready = false; // apply_warp finished the swap: drain m_warp_aoi_buffer on the next pump
		bool m_bad_motion_bundle_logged = false; // a malformed entity_motion_bundle logs once, not at tick rate

		hb::shared::game::player m_player;
		std::string m_map_name;
		std::uint32_t m_map_id = 0; // HB-0757: the map's OWN hb_world id (never the layout's); 0 = an older server
		std::string m_map_layout_name; // HB-0752: the .map file this map's tiles come from; empty = m_map_name

		hb::shared::game::map_data m_map;
		tile_atlas m_tiles;
		water_surface m_water; // the map's water mask, baked per chunk, and the pass that ripples it
		water_fish m_fish;     // the ambient fish it draws under its surface (HB-0721)
		// the water and grass tables live in world_assets (read once per session, at the loading screen)
		grass_field m_grass; // the grass blades (HB-0742), baked per chunk, swayed and drawn after the sprites
		bool m_grass_live = false; // this frame draws grass (set at the ground pass, read after the sprites)
		bool m_effects_after_grass = false; // HB-0747: this frame's effect art waits for the blades (draw_world_sprites)
		bool m_smoke_after_grass = false;   // HB-0747: and the teleport smoke with it, cut by the depth stamp
		// the renderer holds grass GPU resources (a frame prepared grass since they were last let go), and the quality
		// they were made for: turned off they all go, High to Standard its late layer goes
		bool m_grass_gpu_held = false;
		grass_quality m_grass_gpu_quality = grass_quality::standard;
		// HB-0742: the grass under the view, its ground copy and tint (straight after the ground)
		void prepare_grass(renderer& target, double frame_seconds);
		// the bodies standing in the grass, from this frame's draw list, for the next frame's fill (a frame behind, so
		// the fill keeps its place before the sprites); eased in and out over `frame_seconds` (grass_presses)
		void collect_grass_pressers(double extra_seconds, double frame_seconds);
		// an item lying on the grass presses with its ground icon's solid pixels, keyed by its tile (only the top item
		// of a tile is drawn); picked up, it lets go like a body that left
		void press_with_ground_item(const ground_item& item);
		// HB-0745: where a ground item's icon draws (world px, the draw's anchor) and its ground frame; false = no icon
		[[nodiscard]] bool ground_item_anchor(const ground_item& item, int& frame, int& anchor_x, int& anchor_y);
		// HB-0745: marks a ground item's icon into the depth stamp (grass_ground_item_mark); HB-0743: or, given
		// `mask_tint`, adds its silhouette in that tint (the player mask's other-thing channel)
		void stamp_ground_item(renderer& target, const ground_item& item, std::optional<color> mask_tint = {});
		grass_presses m_grass_presses;
#ifdef DEF_CLAUDE_TESTING
		grass_press_overlay m_press_overlay; // HB-0884: Settings > Debug's press map overlay
#endif
		item_hitmask m_ground_item_masks; // the ground icons' solid pixels, read on the first frame that presses

		// HB-0905: the ground snow, baked per chunk from the grass table, drawn straight after the ground (and the grass
		// ground tint) so the light layer lights it; it also buries and frosts the blades
		snow_field m_snow;
		// the map's snow depth, 0..1: the one source the snow reads - the server's map weather, glided and stepped
		// (set_snow_target); in the Debug build Settings > Debug's slider overrides it while above 0
		[[nodiscard]] double snow_depth() const;
		// the snow under the view, and the blades' burial and frost; after prepare_grass, before the ground-layer objects
		void draw_snow(renderer& target);
		// the light direction the snow shades against (snow_layer.js theta, degrees toward the light) and whether it is
		// the sun (false: the moon); held from the last frame the sky gave one
		void snow_light(double& theta, bool& sun);
		// HB-0905 phase 5: the caps painted per object art, composited at the map's depth and drawn over each object
		snow_caps m_snow_caps;
		// the caps' params for this frame (level 0: none) and their finished composites uploaded; from draw_snow
		void prepare_snow_caps(renderer& target, double level, const snow_look& look);
		// the snow on an object drawn at (anchor_x, anchor_y) with frame of art, at the object's alpha, straight after it in
		// its depth slot: its cap (not over a tinted copy, which the painter never saw) and the drift mound at its base
		void draw_object_snow(renderer& target, const map_object& object, sprite& art, std::size_t frame, int anchor_x,
		                      int anchor_y, std::uint8_t alpha, bool tinted);
		// the placement the snow on an object reads: its art as drawn (frame of art) and the footprint it stands on
		[[nodiscard]] static snow_caps::placement snow_placement(const map_object& object,
		                                                         const hb::shared::sprite_sheet::sprite_frame& shown);
		// every object's base columns handed to the ground bank, when the objects changed (or art was still loading)
		void update_snow_banks();
		bool m_snow_banks_dirty = true;     // an object appeared, left or changed its footprint since the last hand-over
		int m_snow_banks_retry_frames = 0;  // frames until a hand-over that met unloaded art is tried again
		static constexpr int snow_banks_retry_interval = 60;
		double m_snow_theta = snow_default_theta;
		static constexpr double snow_default_theta = 225.0; // the painter's default: light from the upper left
		// the snow painter's peak hold level (server peak_depth): the thin blanket reaches its full depth there. A server
		// value: it comes with the depth once the server sends one
		static constexpr double snow_peak_depth = 0.65;
		static constexpr double snow_depth_epsilon = 1e-4; // snow_layer.js SNOW_EPSILON
#ifdef DEF_CLAUDE_TESTING
		// HB-0905: the snow painter's look file (dev/snow_look.local.json), read only, checked once a second
		void snow_look_watch(double step_seconds);
		snow_look_file m_snow_look;
		double m_snow_look_poll_seconds = 0.0;
		static constexpr double snow_look_poll_interval_seconds = 1.0;
#endif
		// HB-0905: the look the snow draws with this frame (the Debug look file's, or the compiled one)
		[[nodiscard]] const snow_look& current_snow_look();
		// HB-0905: every body's marks in the snow and how far it sinks (snow.md sect. 5); after build_draw_items, so the
		// marks a body leaves this frame show from the next
		void collect_snow_walkers(double extra_seconds, double frame_seconds);
		snow_walkers m_snow_walkers;
		std::vector<leg_layer> m_snow_leg_layers; // collect_snow_walkers' per-body layer list, kept across frames
		double m_snow_clock = 0.0;                // seconds: the marks' refill runs on it
		// the snow over a sunk body's feet: its clip's reach round the anchor (wider and taller than any body art)
		static constexpr int snow_sink_clip_reach_px = 512;
		// the ground icons as silhouettes for the depth stamp, read on the first frame that stamps one
		shadow_caster m_ground_item_silhouettes{shadow_anchor::foot_center};
		bool m_ground_item_silhouettes_tried = false;
		// a ground item's press key: this bit set over its tile, so it never meets an object id
		static constexpr std::uint32_t ground_item_press_key = 1U << 31;
		static constexpr int ground_item_press_key_row_shift = 15;
		// whether a placed object's art keeps grass roots off the ground under it (the depth stamp's blue)
		[[nodiscard]] bool object_blocks_grass_roots(const map_object& object) const;
		// HB-0808: an object's stamp blue: whether it keeps roots off, and its grass edge intrusion scale
		// (grass_tiles::intrusion_scale; the band map at grass_blocked_blue_base)
		[[nodiscard]] std::uint8_t grass_object_blue(const map_object& object) const;
		// and a ground-layer object's mark blue: the cover mark, or its intrusion scale over the intrusion band
		[[nodiscard]] std::uint8_t grass_ground_mark_blue(std::uint16_t display_id) const;
		// HB-0808: a standing object's front row of footprint tiles keeps the roots in its bottom intrusion band (the
		// compute pass culls the rest), so grass can reach in over its lower edge; the stamp's art test cuts them again.
		// The candidates are gathered while blocking and judged once every block is in
		void open_footprint_front_rows();
		struct grass_tile
		{
			int x = 0;
			int y = 0;
		};
		std::vector<grass_tile> m_grass_front_tiles; // open_footprint_front_rows' scratch, reused
		// HB-0803: the ground-layer objects (object_draw_layers), drawn straight after the ground and the grass tint,
		// under everything that stands, in a fixed tile order; they stay out of the sorted list (no shadow, no walk-behind)
		void draw_ground_layer_objects(renderer& target, double extra_seconds);
		// marks their art into the depth stamp first, as a dropped item's is, so no blade draws over them; HB-0743: or,
		// given `mask_tint`, adds their silhouettes in that tint (the player mask's other-thing channel)
		void stamp_ground_layer_objects(renderer& target, double extra_seconds, std::optional<color> mask_tint = {});
		// the tiles (offsets from the anchor) a ground-layer type's art covers whole, which grow no grass roots: the
		// stamp hides blades over the art, but a root under a body standing on it would still sprout over the feet.
		// HB-0808 leaves these whole: near-edge grass roots in the partly covered tiles, and the mark test reveals it
		[[nodiscard]] std::span<const hb::shared::game::footprint_offset> ground_cover_tiles(std::uint16_t display_id);
		struct ground_layer_cover
		{
			bool measured = false;
			std::vector<hb::shared::game::footprint_offset> tiles;
		};
		std::vector<ground_layer_cover> m_ground_covers;          // by display id, measured on first sight
		std::vector<const map_object*> m_ground_layer_objects; // this frame's, in draw order (rebuilt every frame)
		bool m_map_ready = false;
		// Seasonal tile re-skin: the active holiday's overlay, loaded lazily and reloaded only on a change.
		hb::shared::game::holiday m_active_holiday = hb::shared::game::holiday::none;
		hb::shared::game::holiday m_loaded_holiday = hb::shared::game::holiday::none;
		tile_variant m_holiday_tiles;
		// Whether combat damage is allowed on this map (streamed); the cursor hides the sword where it is not.
		bool m_map_damage_allowed = true;

		// Object art and shadows are session-scoped in screen_context; placements come only from the stream.
		// How long the "Shadows: <mode>" label stays up after the 'o' toggle.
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
		// the HUD bars' "a / b" read-outs, rebuilt only when a number moves
		lang::fraction_text m_hp_fraction;
		lang::fraction_text m_mp_fraction;
		lang::fraction_text m_exp_fraction;
		// The seven attributes and point pool (world entry, stats_updated) plus the limits world_rules streams.
		// Placeholders for the server's stat and combat config until world_rules streams the real values.
		static constexpr int placeholder_stat_cap = 200;
		// no total bound beyond the per-stat cap until the server's derived total arrives
		static constexpr int placeholder_stat_total_max =
			placeholder_stat_cap * static_cast<int>(hb::shared::net::character_stat_count);
		static constexpr int placeholder_hand_str_per_damage_side = 12;
		static constexpr int placeholder_str_damage_ppm_per_point = 2000;
		static constexpr int placeholder_attack_swing_ms = 600;
		static constexpr int placeholder_crit_attack_range = 3;
		struct stat_state
		{
			std::array<int, hb::shared::net::character_stat_count> attributes{}; // str, vit, dex, int, mag, spi, agi
			int unspent_points = 0;
			int cap = placeholder_stat_cap;             // the most one stat may hold
			int total_max = placeholder_stat_total_max; // the most the seven stats may sum to
			// Combat-scaling inputs for the sheet's damage range (server config; STR damage in ppm per point).
			int hand_damage_floor = 1;
			int hand_str_per_damage_side = placeholder_hand_str_per_damage_side;
			int str_damage_ppm_per_point = placeholder_str_damage_ppm_per_point;
			// attack pacing (also server-streamed) the sheet's Combat view mirrors for Attack Speed / DPS.
			int attack_swing_ms = placeholder_attack_swing_ms;
		};
		stat_state m_stats;
		// HB-0770: the server's own resolve numbers for the Character sheet's Combat view (owner-only push)
		hb::shared::net::combat_stats m_combat_stats{};
		// HB-0794: the latest statistics_snapshot (memory only), pushed while the Character window's Statistics tab
		// is showing; m_statistics_subscribed is what the server was last told, so the tab's state sends only edges
		hb::shared::net::statistics_snapshot m_statistics;
		bool m_statistics_received = false;
		bool m_statistics_subscribed = false;
		// the play time of the FIRST snapshot this login with the server clock then; later snapshots never move it
		statistics_view::time_anchor m_statistics_clock;
		std::uint64_t m_statistics_received_ms = 0; // server_now_ms() when the newest snapshot landed
		std::uint64_t m_statistics_revision = 0;
		void reconcile_statistics_subscription(bool tab_showing);
#ifdef DEF_CLAUDE_TESTING
		// What the journal last reported, so it emits deltas; entry reads as 0 -> the real value.
		vitals m_journal_vitals;
		stat_state m_journal_stats;
#endif
		// the Character sheet's two stat-column category selections, persisted here (the dialog is recreated each
		// open, so it seeds from these and reports switches back). Defaults: Attributes (0) + Combat (1).
		int m_sheet_cat_left = 0;
		int m_sheet_cat_right = 1;
		// smoothed bar fill fractions (0=hp,1=mp,2=sp,3=hunger), eased toward the true value each update so a
		// hit/heal slides the bar instead of snapping. < 0 = not yet seeded (snaps to the real value on frame 1).
		std::array<double, vital_bar_count> m_vital_fill{-1.0, -1.0, -1.0, -1.0};
		// the exp bar's drawn fill (-1 = not yet drawn) and the level-ups it still has to animate through
		double m_exp_fill = -1.0;
		int m_exp_pending_wraps = 0;
		// one exponential step of a HUD bar toward its target, snapping the first frame and the last ulp
		static void ease_bar_fill(double& fill, double target, double step_seconds);
		void update_exp_fill(double step_seconds);
		// this map's objects, keyed by the server's object instance id (filled by object_appeared, dropped by
		// object_vanished). Empty until the server streams objects into the player's interest area.
		std::unordered_map<std::uint32_t, map_object> m_map_objects;
		// --- object footprints (HB-0321): a streamed object blocks its type's tiles on m_map, so click-to-move routes
		// around it. Only objects in the interest area are known; the server's grid stays the authority. ---
		// The tiles a type blocks: the cache's rows.
		[[nodiscard]] std::span<const hb::shared::game::footprint_offset> type_footprint(
			std::uint32_t gameobject_id) const;
		// The tiles one object blocks: its type's, or (DEF_CLAUDE_TESTING, HB-0806) its art's edited footprint.
		[[nodiscard]] std::span<const hb::shared::game::footprint_offset> object_footprint(const map_object& object) const;
#ifdef DEF_CLAUDE_TESTING
		// What an object of this art blocks: the display-id footprint, else the type's (`type`, 0 = none).
		[[nodiscard]] std::span<const hb::shared::game::footprint_offset> display_footprint(std::uint16_t display_id,
		                                                                                    std::uint32_t type) const;
#endif
		// Sets the type's footprint at the object's anchor and keeps the copy on the object.
		void block_object_tiles(std::uint32_t object_id, map_object& object);
		// Clears exactly the copy the object holds (ref-counted, so a tile another object blocks stays blocked).
		void unblock_object_tiles(std::uint32_t object_id, map_object& object);
		// Drops every streamed object together with every tile it blocked (entry, warp).
		void clear_map_objects();
		// The footprint cache changed under the streamed objects: re-block every one from the fresh rows.
		void refresh_object_footprints();
		// the footprint resource's cache stamp the streamed objects were last blocked against
		std::uint64_t m_footprint_cache_generation = 0;
		// HB-0757: rebuilds m_map.tile_flag_bits from the cached rows of this map's own id (the editor's overrides
		// laid on top in a testing build); entry, warp and every cache refresh call it
		void apply_server_tile_flags();
		// the tile_flags resource's cache stamp the plane was last filled against
		std::uint64_t m_tile_flag_cache_generation = 0;
		// HB-0340: art rects by display id and stump flag (display id << extent_slot_stump_bits | stump flag), measured
		// on first sight (agent_pivots_reloaded re-measures)
		static constexpr std::size_t extent_slot_stump_bits = 1; // one low bit holds the stump flag
		static constexpr std::size_t extent_slot_stump_flag = 1;
		std::vector<object_art_extent> m_object_art_extents;
#ifdef DEF_CLAUDE_TESTING
		// HB-0540: the object_shadows revision the shadow reaches and bands were derived from; a reload (the shadow
		// editor's overlay) re-measures the reaches and drops the orphaned bands
		std::uint64_t m_object_shadows_revision = 0;
		void adopt_object_shadow_edits();
#endif
		// HB-0341: walk-behind columns by type, (gameobject_id << 16) | display_id; refresh_object_footprints clears
		static constexpr int depth_column_key_display_bits = 16; // display ids are u16
		// HB-0802: a dev placement's columns, apart from a server object of the same type and art (type ids are u32,
		// so the key's top bit is never theirs)
		static constexpr std::uint64_t depth_column_key_dev_flag = std::uint64_t{1} << 63;
		std::unordered_map<std::uint64_t, object_depth_columns> m_object_depth_columns;
		// this frame's large objects in view, in draw order (collect_walk_behind_occluders)
		std::vector<walk_behind_occluder> m_walk_behind_occluders;
		// one draw's column rows in stamp units, reused so a frame allocates nothing
		std::array<float, column_depth_max_columns> m_column_rows{};
		// the occluder stamp was drawn this frame, so characters may be tested against it
		bool m_walk_behind_live = false;
		// HB-0355: the smoke's ground pass was tested this frame, so each large object repaints it over its own art
		bool m_teleport_smoke_tested = false;

		// HB-0342: the local player's last drawn box (relative to its foot) and the box the bubble eases toward it
		bubble_extent m_bubble_measured{};
		bool m_bubble_has_measure = false;
		bubble_extent m_bubble_box{};
		bool m_bubble_has_box = false;
		double m_bubble_weight = 0.0;      // 0..1, eased toward "hidden" over bubble_ease_seconds
		bool m_bubble_hidden = false;      // the local player was hidden behind nearer art this frame
		float m_bubble_amount = 0.0f;      // this frame's fade at the centre: strength x weight, 0 = no bubble
		see_through_bubble m_bubble_shape{}; // this frame's bubble as handed to the renderer
		std::size_t m_bubble_player_item = 0; // the local player's slot in m_draw_items this frame
		int m_bubble_covered = 0;          // hidden body samples this frame
		int m_bubble_samples = 0;          // body samples tested this frame
		int m_bubble_faded = 0;            // occluders the fade wrapped this frame
		// HB-0743: their m_draw_items slots, in draw order, as the fade really ran (cleared per frame, capacity kept)
		std::vector<std::size_t> m_bubble_faded_items;
		int m_bubble_revealed = 0;         // hidden characters drawn through the bubble this frame
		// HB-0653: the strike nodes faded last frame, so each one leaves at the lower share (compared, never read)
		std::vector<const map_object*> m_bubble_faded_resources;
		std::vector<const map_object*> m_bubble_faded_before; // last frame's set, swapped in so capacity is kept
		rect m_bubble_body{};              // the body box occlusion was sampled over this frame (view px)
		rect m_bubble_grown{};             // the bubble's outer bounds this frame (view px)
		rect m_bubble_box_drawn{};         // the eased drawn box the bubble is centred on (view px)
		std::vector<bubble_candidate> m_bubble_candidates; // reused, so a frame allocates nothing
#ifdef DEF_CLAUDE_TESTING
		// One state.map record per type derived as large, so a tester can audit its rows.
		void journal_depth_columns(const map_object& object, const object_depth_columns& columns);
		// One state.player record whenever the large object in front of the local player changes.
		void journal_walk_behind(double extra_seconds);
		// The probe's walk-behind block as a JSON object: the occluder stamp read back under the point against the
		// player's row (a string, so this header need not pull in the JSON library).
		[[nodiscard]] std::string walk_behind_probe(int logical_x, int logical_y) const;
		// The probe's bubble block, a JSON object (a string, as above).
		[[nodiscard]] std::string bubble_probe() const;
		// One render.bubble record whenever the bubble turns on or off, the player is hidden or clear, or the
		// number of faded occluders changes.
		void journal_bubble();
		struct bubble_journal_key
		{
			bool active = false;
			bool hidden = false;
			int faded = 0;
			bool operator==(const bubble_journal_key&) const = default;
		};
		bubble_journal_key m_bubble_journaled{};
		// The anchor (packed tile) of the large object last journaled in front of the local player.
		static constexpr std::uint64_t no_walk_behind_object = ~std::uint64_t{0};
		std::uint64_t m_walk_behind_journaled = no_walk_behind_object;
#endif
#ifdef DEF_CLAUDE_TESTING
		// Agent journal: one state.map record per footprint set or cleared on the map.
		void journal_object_footprint(std::string_view type, std::uint32_t object_id, const map_object& object,
		                              const hb::shared::game::footprint_change& change);
#endif
		// This map's teleport tiles as packed keys, streamed; the teleport decision is server-side.
		std::unordered_set<std::uint32_t> m_teleport_tiles;
#ifdef DEF_CLAUDE_TESTING
		// HB-0753, the teleport editor: m_teleport_tiles above is the streamed set with the client-side overrides laid
		// on (a removed tile is dropped, an added one kept), so the cursor, smoke, tints and pathing all follow them.
		// The streamed set is kept raw beside it so a changed override can be re-applied.
		std::unordered_set<std::uint32_t> m_teleport_streamed;
		tile_overrides m_tile_overrides;
		teleport_table m_teleport_table;
		std::string m_teleport_table_map; // the map the table was asked for ("" = none yet)
		bool m_teleport_editor_was_on = false;
		// one streamed tile appeared or vanished: record it raw, then settle its place in m_teleport_tiles
		void note_streamed_teleport(int x, int y, bool present);
		// settles one tile's place in m_teleport_tiles from the streamed set and the overrides
		void refresh_teleport_tile(int x, int y);
		// re-applies the overrides to every tile (an override changed, or the file was cleared)
		void rebuild_teleport_tiles();
		// HB-0754: teleports and blocked edits both re-applied (an override changed, or the file was cleared)
		void apply_tile_overrides();
		// lays the blocked overrides on the client's map; a new map arrives without the last application to undo
		void apply_blocked_overrides(bool map_is_new);
		// lays the flag overrides (add sets, remove clears) on the plane apply_server_tile_flags just filled
		void apply_flag_overrides();
		[[nodiscard]] tile_flag_report tile_flag_state(int x, int y) const;
		[[nodiscard]] tile_block_report tile_block_state(int x, int y) const;
		std::unordered_set<std::uint32_t> m_blocked_forced_on;  // terrain bits an override set
		std::unordered_set<std::uint32_t> m_blocked_forced_off; // terrain bits an override cleared
		std::unordered_set<std::uint32_t> m_blocked_skip_logged; // footprint-held entries already logged on this map
		// a map change empties the sets; the new map's added tiles go in
		void reset_teleport_tiles();
		void teleport_editor_watch();
		void ask_teleport_table();
		void on_teleport_table(const hb::shared::net::debug_teleport_table& table);
		[[nodiscard]] std::unique_ptr<dialog> make_tile_editor_dialog();
		void pick_teleport_tile(int x, int y);
		void ask_teleport_clear();
		void on_teleport_clear_confirm(bool confirmed);
		// marks the override state on the H tile tints: an added pad, a removed pad, the picked tile
		void draw_teleport_override_marks(renderer& target);
		bool m_teleport_editor_forced_tints = false; // the editor switched the H overlay on, so it switches it off

		// HB-0823, the grass look menu (debug_grass_look): every painter slider over the drawn grass, live; presets in
		// dev/grass_look.local.json (the grass painter shares the file). Loaded with the grass table, before the first
		// bake, so a saved active preset draws from the start; the file is checked for outside changes once a second.
		[[nodiscard]] std::unique_ptr<dialog> make_grass_look_dialog();
		void ensure_grass_look();
		void grass_look_watch(double step_seconds);
		// the edited look into the grass (`rebake` when a baked key moved)
		void apply_grass_look(bool rebake);
		void on_grass_look_discard(bool confirmed);
		grass_look_presets m_grass_look;
		std::size_t m_grass_look_pending_pick = 0; // the preset the discard prompt is about
		double m_grass_look_poll_seconds = 0.0;
		bool m_grass_look_was_open = false;
		static constexpr double grass_look_poll_interval_seconds = 1.0; // the file's outside-change check
#endif
		// The motes rising from them (HB-0348); told whenever the set above changes.
		teleport_smoke m_teleport_smoke;
		// The Teleport aim patch (HB-0411): a one-tile smoke of its own (the only part with haze and glow), drawn beside the one above.
		destination_aim m_destination_aim;
		// The tile our own destination cast was released at, kept until its warp lands or the cast ends: the
		// aim patch's fade is shorter than the cast, so this is what tells a Teleport from a Recall.
		std::optional<hb::shared::game::tile_coord> m_released_destination;
		double m_released_destination_seconds = 0.0; // how long that memory may still claim a warp
		bool m_released_destination_is_gm = false;   // the claim is a GM click's (HB-0678), not a released Teleport spell's
		// How long a released destination may wait for its warp (the wind-up's beats plus network slack).
		static constexpr double released_destination_window_seconds = 10.0;
		// HB-0400: the ring on the ground where a walk click landed.
		tap_marker m_tap_marker;

		// Ground items keyed by ground instance id; only the top of a tile's stack is drawn and picked.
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
		// Whether the cursor is over our own sprite box or foot tile; generous, so pair it with self_pick_at.
		[[nodiscard]] bool pointer_on_self(int logical_x, int logical_y);
		// What you click is what you see: our own silhouette against `hit`, ordered by draw order.
		[[nodiscard]] self_pick self_pick_at(int logical_x, int logical_y, const cursor_pick& hit);
		// HB-0504: when our own body hides the pick, an entity standing on the tile under the cursor takes it (a
		// small creature north of us drawn behind our sprite); with none there, the click stays ours
		void reveal_under_self(int logical_x, int logical_y, cursor_pick& hit, self_pick& self);
		// the pick verdicts for one entity, as pick_at reports its winner
		[[nodiscard]] cursor_pick pick_of(std::uint32_t id, const remote_entity& remote);
		// While the left button is held, re-select the action from what is under the cursor each frame.
		void update_held_left_action();
		// The held right button: action only (attack, pickup, face), never moves; non-sticky.
		void update_held_right_action();
		// Shared prologue for the held handlers; false when the player is dead.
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
		// A refused action's reason on the status feed (HB-0480): the wire code mapped to a lang.json line.
		// `required_value` is the figure an equip_requires_* notice quotes (HB-0775).
		void show_notice(hb::shared::net::notice_code code, std::uint32_t subject_item_id = 0,
		                 std::uint16_t required_value = 0);
		// HB-0775: the equip-requirement notices (60-64) and the stat unequip (65), which name the item
		[[nodiscard]] bool show_requirement_notice(hb::shared::net::notice_code code, std::uint32_t item_id,
		                                           std::uint16_t required_value);
		// an items-cache id's display name, raw until localized ("" for an id the cache lacks)
		[[nodiscard]] std::string cached_item_name(std::uint32_t item_id) const;
		// A LOCAL event's status line (the force-attack latch, a client-side refusal), by lang.json id.
		void show_local_notice(std::string_view lang_id, status_kind kind);
		// A composed status line (the Scan readout, a script_text) on the feed.
		void show_notice_text(std::string text, status_kind kind);
		// HB-0480: the status feed, top-centre; every general status line goes here
		status_feed m_status_feed{m_context};
		// the feed's own derived lines: a pickup or buy proven by the next snapshot, a level gained, hunger crossing down
		void report_bag_gains(const std::vector<panel_item>& bag_before);
		void report_hunger();
		void report_health();
		bool m_health_danger_armed = true;
		std::uint32_t m_pending_pickup_item_id = 0;   // the item a sent pickup should add (0 = none pending)
		std::string m_pending_pickup_name;            // its internal name, for the cache's fallback
		// HB-0840: the item's name is argument 0 of feed.pickup, feed.item_not_ready and world.drop_confirm (its ink)
		static constexpr std::size_t feed_name_argument = 0;
		std::uint16_t m_pending_pickup_affix_id = 0;  // HB-0840: its affix, for the composed name
		std::uint16_t m_pending_pickup_color_id = 0;  // its tint override off the ground (dye, else affix), for the ink
		double m_pending_pickup_seconds = 0.0;        // left in its report window
		// HB-0558: sent buys and buy-backs awaiting the snapshot that proves them, oldest first
		struct pending_purchase
		{
			std::uint32_t item_id = 0;
			std::int64_t quantity = 0; // how many the request should add
			double seconds = 0.0;      // left in its report window
		};
		std::vector<pending_purchase> m_pending_purchases;
		void queue_pending_purchase(std::uint32_t item_id, std::int64_t quantity);
		void drop_refused_purchase(hb::shared::net::notice_code code);
		[[nodiscard]] static std::int64_t bag_count_of(const std::vector<panel_item>& bag, std::uint32_t item_id);
		// HB-0511: a sent drop, proven by the next snapshot holding less of it (the drop sound waits for that)
		void report_drop();
		std::uint64_t m_pending_drop_sound_row_id = 0;  // the item a sent drop should remove (0 = none pending)
		int m_pending_drop_quantity_before = 0;       // how many were held when the drop was sent
		double m_pending_drop_seconds = 0.0;          // left in its report window
		std::uint64_t m_last_use_row_id = 0;            // the bag item last sent for use (0 = none)
		double m_last_use_seconds = 0.0;              // left in its cooldown-report window
		// A sent use that drinks: its gulp waits for a snapshot holding less of that item (or none); it expires unanswered
		struct pending_use_gulp
		{
			std::uint64_t row_id = 0;
			double seconds = 0.0;
		};
		std::vector<pending_use_gulp> m_pending_use_gulps;
		bool m_hunger_low_armed = true;               // re-armed when hunger rises back above the threshold
		bool m_hunger_starving_armed = true;
		double m_grab_anim_timer = 0.0;  // grab-hand cursor animation clock (wraps every two frame intervals)
		double m_interaction_indicator_timer = 0.0; // the indicator's frame + bob clock (wraps every cycle)
		bool m_ground_names_toggled = false;  // toggle-mode latch for Alt-revealed ground-item labels
		// a label's text width at the scale it was measured for: measured once per text and scale, not per frame
		std::unordered_map<std::string, float> m_ground_label_widths;
		float m_ground_label_width_scale = 0.0f;
		std::vector<placed_label> m_ground_label_plates; // the last frame's plates, for the click and hover hit-test
		bool m_prev_alt_down = false;         // previous-frame Alt state, for toggle-mode edge detection
		// HB-0633: which keys are down (from key events), and the release action each pressed key armed
		std::array<bool, key_code_count> m_keys_down{};
		std::array<std::optional<input_action>, key_code_count> m_armed_release{};
		// the last spell armed (Ctrl+1..3 saves it, 4 recasts it; session-lived) and the three slots' spell ids (0 =
		// empty), kept per character in the profile file (data/profiles/<name>.json; id 0 = session only)
		std::optional<spell_arm> m_last_spell;
		character_profile::spell_slots m_spell_slots{};
		character_profile::profile_store m_profile; // HB-0787: opened at world entry
		bool m_alt_click_since_press = false; // a click during this Alt hold: an Alt+click, not a label toggle
		// Safe attack mode is the Home-key / combat-button latch in game_settings::safe_attack, persisted (2026-09-08).

		// Click-to-move: the planned steps, the next index and the standing destination for held re-pathing.
		std::vector<hb::shared::game::tile_coord> m_path;
		std::size_t m_path_index = 0;
		hb::shared::game::tile_coord m_move_goal{};
		bool m_has_move_goal = false;
		// HB-0429: click-to-move settles its goal from these regions before any search
		hb::shared::game::path_planner m_path_planner;
		hb::shared::game::chunk_regions m_path_open_regions; // the static map's regions: terrain and object footprints
		hb::shared::game::chunk_regions m_path_safe_regions; // the same with every teleport tile walled
#ifdef DEF_CLAUDE_TESTING
		// HB-0398: one click-to-move request as the readout and the bridge report it
		struct path_request_record
		{
			hb::shared::game::tile_coord start;
			hb::shared::game::tile_coord goal;
			hb::shared::game::path_candidate candidate = hb::shared::game::path_candidate::astar_hashed;
			hb::shared::game::path_plan_stats stats;
		};
		static constexpr std::size_t path_history_size = 16; // the requests hb_get_state reports, newest last
		hb::shared::game::candidate_searcher m_path_searcher; // the Debug tab's pathfinder row
		double m_path_regions_ms = 0.0;       // what building both cost at map load
		double m_path_region_update_ms = 0.0; // what the last refresh with changes to take in cost
		std::deque<path_request_record> m_path_history;
		hb::shared::game::tile_coord m_path_aim{}; // HB-0807: the last plan's goal tile, the click or its teleport snap
#endif
		bool m_mouse_held = false;
		bool m_modal_was_up = false; // HB-0576: the last frame's modal state, to catch the frame one opens
		// HB-0400: a ground press the move gate held back still owes its tap ring, shown when the held follow's
		// first walk is ordered; cleared by that walk or by the release.
		bool m_tap_ring_owed = false;
		bool m_right_held = false;
		int m_hud_pressed_action = -1; // action-grid cell held down by the left button (drawn pressed), or -1
		// HB-0424: the critical strikes held (world entry, then vitals_update), drawn on the stance button; empty
		// until the server sends a count
		std::optional<int> m_critical_strike_count;
		// a slow brightness breathe for the action-bar Character button while stat points are unspent (mirrors the
		// sheet's Level-Up pulse). m_hud_pulse rides 0..1 off the accumulating phase, driven in update().
		double m_hud_pulse_phase = 0.0;
		double m_hud_pulse = 0.0;
		dialog_manager m_dialogs;       // in-game dialog windows (Settings, Character, and the inventory)
		// the character head portrait drawn inside the HUD portrait ring (the session's, world_assets.h)
		portrait_compositor& m_portrait;
		// The bag and equipped items, rebuilt wholesale from each inventory_update.
		std::vector<panel_item> m_owned_items;
		std::vector<panel_item> m_equipped_items;
		bool m_inventory_received = false; // an inventory_update has landed, so m_equipped_items is the real worn set
		// Run = the held Run hotkey or the run latch, read only at step start.
		// Flips each running step so the dust alternates sides.
		bool m_run_dust_left_foot = false;
		// visual scatter only, never gameplay: wall-entropy seed so each session differs too
		hb::shared::util::rng m_drop_dust_rng{std::random_device{}()};
		double m_repath_timer_seconds = 0.0;
		double m_facing_timer_seconds = 0.0;

		// Server-authoritative movement: steps carry a sequence number; m_unconfirmed_moves caps the in-flight window.
		bool m_networked = false;
		std::uint16_t m_move_sequence = 0;
		int m_unconfirmed_moves = 0;

		// Streamed entities keyed by object id, advanced by the same move-state machine as the player.
		std::unordered_map<std::uint32_t, remote_entity> m_remote_entities;
		// The local player's half of the footstep watch (every remote entity carries its own on
		// remote_entity::last_animation_step). -1 = never observed - see update_footstep_sounds.
		int m_player_last_animation_step = -1;
		// Reports a predicted one-tile step to the server and counts it as in-flight.
		void send_move_request(int from_x, int from_y, int to_x, int to_y,
		                       hb::shared::game::direction step_dir, bool running);
		// Sends a melee attack (0 basic / 1 dash / 2 critical, stance 0 peace / 1 combat); the swing is predicted.
		void send_attack_request(std::uint32_t target_id, std::uint8_t attack_type, std::uint8_t stance);
		// Persists a dragged inventory item's new panel position to the server (no-op when not networked - a
		// local test keeps the move only in memory). The client already moved it; this just makes it durable.
		void send_inventory_move(std::uint64_t row_id, int pos_x, int pos_y, int pos_z);
		// Equip an owned bag item (server resolves the slot + conflicts) / take an equipped item off. No-ops when
		// not networked. The server re-sends the full inventory snapshot, which rebuilds the bag + equipped views.
		// target_slot: 0 = the server chooses; a ring may name right_finger (10) or left_finger (11)
		void send_equip(std::uint64_t row_id, std::uint8_t target_slot);
		void send_unequip(std::uint64_t row_id);
		// Use an owned consumable (double-clicked): the server runs its effect, consumes a unit, and re-sends the
		// inventory (and streams any HP change). No-op when not networked.
		void send_use_item(std::uint64_t row_id);
		// HB-0834: true (with the feed line) when windows hold EVERY unit of this bag item, so no use, equip or dye reaches it
		// any_unit: refuse at the first held unit (equip, dye) instead of only when none is free
		[[nodiscard]] bool refuse_held_item(std::uint64_t row_id, bool any_unit = false);
		// The snapshot after uses: one gulp per pending use whose item lost quantity or left the bag (HB-0834)
		void play_confirmed_use_gulps(const std::vector<panel_item>& bag_before);
		// HB-0597 dyes: using a dye arms a pick; a left-click on a bag or paper-doll item sends
		// use_item_on_item_request, Escape or right-click cancels. The server re-checks everything.
		[[nodiscard]] const hb::shared::net::item_effect_cache_row* effect_of_kind(const panel_item& item,
		                                                                           hb::shared::game::item_effect kind) const;
		[[nodiscard]] bool is_dye(const panel_item& item) const
		{
			return effect_of_kind(item, hb::shared::game::item_effect::dye_item) != nullptr;
		}
		void begin_dye_target(const panel_item& dye);
		void cancel_dye_target(); // drops an armed pick with a "cancelled" line (death, warp, leaving the world)
		bool handle_dye_target_event(const event& incoming);
		[[nodiscard]] std::uint64_t item_under_cursor(int screen_x, int screen_y);
		void pick_dye_target(std::uint64_t target_row_id);
		std::uint64_t m_dye_tool_row_id = 0; // the armed dye (0 = no pick armed)

		// --- HB-0660 placeable objects: using the cooking kit arms a ghost on the player's eight neighbours ---
		// What the local player is doing with an item or an object; the station lock rides it too (HB-0661).
		item_use_state m_item_use_state = item_use_state::none;
		std::uint64_t m_placing_item_row_id = 0;       // the armed placeable (0 = none)
		std::uint16_t m_placing_display_id = 0;      // its object art (0 = the cache has no art: no ghost)
		std::uint32_t m_placing_gameobject_id = 0;   // its catalog type: the footprint the ghost checks
		void begin_placing_object(const panel_item& item, const hb::shared::net::item_effect_cache_row& effect);
		// Drops the armed placement; `announce` adds the "cancelled" feed line (a player's own cancel).
		void cancel_placing_object(bool announce);
		// Escape / right-click cancel, a left click on the world places; true = the event is consumed.
		bool handle_placing_event(const event& incoming);
		// The tile the ghost sits on: the hovered tile pulled onto the player's eight neighbours.
		[[nodiscard]] hb::shared::game::tile_coord placement_snap_tile() const;
		// The ghost's verdict, computed once per look: the snapped tile, whether it is one of the eight neighbours, and
		// whether the whole footprint is free of terrain, objects, items and bodies.
		struct placement_verdict
		{
			hb::shared::game::tile_coord tile{};
			bool adjacent = false;
			bool valid = false;
		};
		[[nodiscard]] placement_verdict placement_check() const;
		[[nodiscard]] bool placement_free_tile(int tile_x, int tile_y) const;
		void send_place_gameobject_request(hb::shared::game::tile_coord tile);
		void draw_placement_ghost(renderer& target, double extra_seconds);
		// one object's art on `tile`, tinted (the faded ghost), anchored and animated as the world draw does; the
		// placeable's ghost and the Object Editor's (HB-0802) share it
		void draw_object_ghost(renderer& target, std::uint16_t display_id, hb::shared::game::tile_coord tile,
		                       const color& tint, double extra_seconds);
		// The kit's tint colours for the ghost (valid / refused) live in world_colors.

		// --- HB-0715 fishing: the rod arms a cast, a click on water casts, the bobber is struck by click or key ---
		// the cosmetic lure's reach: the sim's authored 90 px, not a tile multiple (plans/completed/fishing_profession.md sect. 1)
		static constexpr float fishing_lure_radius_px = 90.0f;
		// the cast needs open water this far from the bank (client-side cosmetics; the server checks the water flag)
		static constexpr float fishing_open_water_px = 8.0f;
		// a cast sent while a line is out (or another cast is pending) answers cancelled/interrupted then accepted: that
		// cancel is silent. The window runs from the send, so a cast the flood guard drops cannot hide a later one
		static constexpr double fishing_cancel_quiet_seconds = 1.0;
		// the bobber's hint label: this far above the art (world px, world-scaled)
		static constexpr float fishing_label_gap_px = 3.0f;
		fishing_bobber m_bobbers;
		std::uint64_t m_fishing_rod_row_id = 0;   // the armed rod (0 = not armed)
		std::uint16_t m_fishing_seq = 0;        // the newest fishing_state event_seq seen (the strike aims at it)
		bool m_fishing_struck = false;          // one strike per line: the next answer ends it
		double m_fishing_cancel_quiet = 0.0;    // seconds the next cancel stays silent (a recast, a death)
		double m_fishing_cast_pending = 0.0;    // seconds a sent cast still awaits its accepted
		// An interrupted line's notice waits this long before it shows: the server ends the line on a death before it
		// says the player died, so a death that follows inside the hold drops the notice
		static constexpr double fishing_interrupt_hold_seconds = 0.25;
		double m_fishing_interrupt_hold = 0.0;  // seconds left on a held "line reeled in" (0 = none held)
		// a cast refusal (56-58, 49, 48, 7) answers a pending cast: it ends the quiet that cast armed
		[[nodiscard]] static bool is_fishing_refusal(hb::shared::net::notice_code code);
		// the last line's end, for the bridge: state, reason and the caught item
		hb::shared::net::fishing_state m_fishing_last{};
		bool m_fishing_has_last = false;
		// the hint label, built and measured once per state (under or not) and scale
		std::string m_fishing_label_text;
		bool m_fishing_label_under = false;
		std::string m_fishing_label_source; // the lang text it was built from, so a reloaded lang.json rebuilds it
		float m_fishing_label_scale = 0.0f;
		float m_fishing_label_width = 0.0f;
		// A water point's cast check: the tile under it, and why it would be refused (none = it casts).
		struct fishing_verdict
		{
			float world_x = 0.0f;
			float world_y = 0.0f;
			hb::shared::net::notice_code refusal = hb::shared::net::notice_code::none;
		};
		// Arms the rod; refused with a feed line while a window or a conversation holds the player.
		void begin_fishing(const panel_item& rod);
		// Disarms; a line still out is reeled in. `announce` adds the "stop fishing" feed line.
		void end_fishing(bool announce);
		// a station, an object window, an NPC conversation or a shop: the server drops a cast under any of them
		[[nodiscard]] bool fishing_held_by_window(); // not const: dialog_manager::is_open has no const overload
		// the next cancelled/interrupted shows no feed line (a recast replacing the line, a death)
		void quiet_next_fishing_cancel() { m_fishing_cancel_quiet = fishing_cancel_quiet_seconds; }
		[[nodiscard]] fishing_verdict fishing_check(double world_x, double world_y) const;
		// Escape / right-click disarm, a left click strikes the bobber or casts on water, the strike key strikes
		bool handle_fishing_event(const event& incoming);
		void send_fishing_cast(const fishing_verdict& verdict);
		void strike_fishing();
		void handle_fishing_state(const hb::shared::net::message& incoming);
		void handle_fishing_bobbers(const hb::shared::net::message& incoming);
		void update_fishing(double step_seconds);
		// the world layer, after the water pass: the aimed spot's ring and every bobber
		void draw_fishing(renderer& target);
		// the overlay: the own bobber's hint ("Esc to cancel", "Click to catch")
		void draw_fishing_label(renderer& target);

		// --- HB-0815 herbalism (herbalism_contracts.md A): a click on a plant walks in and asks with
		// object_interact_request; the server times the pick and says how it ended (herb_gather_state) ---
		// A.7: the pick-up motion holds its second frame while the pick runs, then plays out
		static constexpr std::uint8_t herb_hold_frame = 1;
		// the hold in frame periods: the u8 ceiling, open-ended in effect (25 s at 100 ms against a 2 s pick); the end
		// state releases it
		static constexpr std::uint8_t herb_hold_periods = 0xff;
		// an interrupted pick's line waits this long, so a death that follows inside it drops the line (fishing's rule)
		static constexpr double herb_interrupt_hold_seconds = 0.25;
		std::uint32_t m_herb_gather_object_id = 0; // the plant the server says we are picking (0 = none)
		bool m_herb_holding = false;               // our body holds the pick-up frame for that pick
		double m_herb_interrupt_hold = 0.0;        // seconds left on a held "you stop gathering" (0 = none held)
		voice_handle m_herb_voice = invalid_voice_handle; // our pick's rustle (event herb_gather), cut when it ends
		// the pick's rustle at a world point, for the gatherer; the previous one is cut first
		void play_herb_gather_sound(voice_handle& voice, double world_x, double world_y, std::uint32_t gatherer_id);
		void stop_herb_gather_sound(voice_handle& voice);
		void handle_herb_gather_state(const hb::shared::net::message& incoming);
		void handle_herb_gather_motions(const hb::shared::net::message& incoming);
		// A.5: a world click the server does not see as an action (ground, self, the plant in hand) stops the pick
		// before the click does anything else; every other trigger the server detects itself
		void cancel_herb_gather_for_click();
		// the held pick-up pose on any body, and its release (false when the body had already left the pose)
		static void hold_herb_pose(hb::shared::game::entity& body);
		[[nodiscard]] static bool release_herb_pose(hb::shared::game::entity& body);
		// our body leaves the held pose and settles to stand once the rest of the pick-up has played
		void release_own_herb_pose();
		// a warp, a lost link or a new entry: the pick and its pose end without a server answer
		void reset_herb_gather();
		void update_herb_gathering(double step_seconds);

		// HB-0767: the jail countdown over the own head. The server tells the jailed player alone (jail_status); the
		// client counts down from the last value and hides at 0 or when the map changes.
		static constexpr float jail_timer_gap_px = 6.0f; // world px between the head and the plate
		bool m_jail_releasing = false;                   // phase 1: show "Leaving jail in {0}" instead of the lock time
		double m_jail_seconds_left = 0.0;                // 0 = not jailed
		std::uint32_t m_jail_map_id = 0;                 // the map the countdown belongs to
		std::string m_jail_label_text;
		std::int64_t m_jail_label_seconds = -1;          // the whole seconds the text was built for
		float m_jail_label_scale = 0.0f;
		float m_jail_label_width = 0.0f;
		void handle_jail_status(const hb::shared::net::message& incoming);
		void update_jail_timer(double step_seconds);
		void draw_jail_timer(renderer& target, double extra_seconds);
#ifdef DEF_CLAUDE_TESTING
		// the bridge's fishing_auto_strike: strike on the next pull (a catch) or nibble (a spook), after a delay
		enum class fishing_auto : std::uint8_t
		{
			off,
			pull,
			nibble,
		};
		fishing_auto m_fishing_auto = fishing_auto::off;
		double m_fishing_auto_delay = 0.0;   // seconds after the event
		double m_fishing_auto_left = -1.0;   // the running countdown (< 0 = none)
		[[nodiscard]] std::string agent_fishing_json(); // the get_state "fishing" object
		[[nodiscard]] bool agent_fishing_auto_strike(const agent_world_request& request, std::string& reply_json,
		                                             std::string& error);
		void journal_fishing_state(const hb::shared::net::fishing_state& state);
		void journal_herb_gather_state(const hb::shared::net::herb_gather_state& state); // HB-0815
#endif

		// --- HB-0661 cooking stations: the window, the craft in hand and the placed-object clocks ---
		cooking_station_view m_cooking;
		std::uint8_t m_object_window_kind = 0; // the open object window's dialog kind (gameobject_dialog_kind)
		std::uint16_t m_cooking_profession_id = 0; // the profession the open station trains
		void open_cooking_station(std::uint32_t object_id);
		void refresh_cooking_view(double step_seconds);
		void handle_cook_progress(const hb::shared::net::message& incoming);
		void handle_placed_object_lifetimes(const hb::shared::net::message& incoming);
		void send_cook_request(std::uint32_t recipe_id, int count);
		void send_cook_cancel_request();
		void send_despawn_placed_object_request();
		[[nodiscard]] std::unique_ptr<dialog> make_cooking_dialog();
		// Closes whichever object window is open (the mailbox or a station) and frees the movement lock.
		void close_object_window_dialogs();
		void tick_placed_objects(double step_seconds);

		// --- HB-0834 alchemy: the private recipe book, the cauldron window and the brew in hand ---
		static constexpr double alchemy_probe_debounce_seconds = 0.15; // slot changes settle before the server is asked
		alchemy_view m_alchemy;
		std::vector<hb::shared::net::known_recipe_entry> m_alchemy_book; // the latest known_recipes, as sent
		std::uint64_t m_alchemy_bowl_row_id = 0;                          // the bowl the open window brews in (0 = none)
		std::uint8_t m_alchemy_probe_seq = 0;                           // the latest probe sent; older answers drop
		std::vector<std::uint32_t> m_alchemy_probe_types;               // the probe waiting out its debounce
		double m_alchemy_probe_wait = -1.0;                             // < 0 = nothing waiting
		bool m_alchemy_brew_pending = false;                            // a brew_request sent, its started not yet seen
		std::uint64_t m_alchemy_cache_generation = 0;                   // the content the book's names and icons were built from
		void handle_alchemy_open(const hb::shared::net::message& incoming);
		void handle_known_recipes(const hb::shared::net::message& incoming);
		void handle_brew_probe_result(const hb::shared::net::message& incoming);
		void handle_brew_progress(const hb::shared::net::message& incoming);
		[[nodiscard]] static bool is_brew_refusal(hb::shared::net::notice_code code, std::uint32_t subject_item_id); // a brew_request refused
		void rebuild_alchemy_book(); // the window's rows from m_alchemy_book, through the content cache
		void sync_known_recipe_ids(); // the tooltip's "Known" set: the book while Alchemy is learned
		void refresh_alchemy_view(double step_seconds);
		void queue_brew_probe(std::span<const std::uint32_t> item_ids);
		void send_brew_request(int count, std::span<const hb::shared::net::brew_slot> slots);
		void close_alchemy_window(); // the window went: a brew in hand is cancelled
		[[nodiscard]] std::unique_ptr<dialog> make_alchemy_dialog();
		std::vector<std::uint32_t> m_placed_object_ids; // the placed objects' ids: the only ones the clock ticks
		// Ask the server for a stance; the pose moves only on its entity_status_changed; refusals are silent.
		void request_stance_change(bool combat);
		// Tab / the HUD button: ask for the opposite of the stance last asked for (or shown, once that ask lapsed).
		void toggle_stance();
		// Tell the server we turned in place; adopted locally, and the server echoes it to observers only.
		void send_facing_change(std::uint8_t direction);
		// Ask the server to revive the dead player at their home-town spawn (no-op when not networked).
		void send_revive_request();
		// Answer the resurrection offer; never sent for a lapse.
		void send_resurrect_answer(bool accept);
		// Someone cast Resurrection on our corpse: put (or REPLACE) the Yes/No question on screen. Seen only by
		// the dead player - the caster is told neither the answer nor the silence, deliberately.
		void handle_resurrect_offer(const hb::shared::net::resurrect_offer& offer);
		// Submit a staged stat-point batch (per-stat deltas, canonical order) to the server (no-op when not
		// networked). The server validates + recomputes vitals + persists and re-sends the authoritative stats.
		void send_allocate_stats(const std::array<int, hb::shared::net::character_stat_count>& deltas);
		// Starts a swing now: face the target, predict the pose, send when networked.
		void begin_attack(std::uint32_t target_id, std::uint8_t attack_type);
		// The equipped weapon fires ammunition (shared is_ranged_weapon); a broken one is no weapon at all.
		[[nodiscard]] bool wields_ranged_weapon() const;
		// A ranged weapon in COMBAT stance shoots; in peace stance every weapon swings at melee reach (user,
		// 2026-10-06).
		[[nodiscard]] bool shoots_arrows() const;
		// Whether an attack of this type reaches `target` from the player's tile: the shared ranged rule with a bow
		// (the 12x9 box and max range, the server's own check), else Chebyshev reach (1, a critical's from world_rules).
		[[nodiscard]] bool attack_in_reach(const hb::shared::game::entity& target, std::uint8_t attack_type) const;
		// HB-0861: the wielded, unbroken weapon's melee_reach_tiles (Storm Bringer's 4); 0 = none
		[[nodiscard]] int own_weapon_reach_tiles() const;

		// HB-0857: the special-ability key, the server's state (an absolute deadline) and its feed lines
		void request_special_ability();
		void handle_special_ability_state(const hb::shared::net::message& incoming);
		[[nodiscard]] bool show_special_ability_notice(hb::shared::net::notice_code code, std::uint32_t item_id,
		                                               std::uint16_t required_value);
		// HB-0843: notices 29 / 30 / 91 / 92 naming the refused or moved item and its uniqueness group
		[[nodiscard]] bool show_unique_notice(hb::shared::net::notice_code code, std::uint32_t item_id,
		                                      std::uint16_t group_id);
		special_ability_indicator m_special_ability;
		// A queued bow shot whose target is already in reach from this tile: the approach stops here (HB-0377).
		[[nodiscard]] bool pending_shot_in_reach() const;
		// Targets an entity: modifiers pick the type; strike, dash, or (allow_move) walk in and queue the swing.
		void engage_target(const hb::shared::game::entity& target, bool allow_move);

		// --- NPC dialogue (.claude/design/decisions/npc-dialogue.md) ---
		// A talkable NPC: a live creature with cached dialogue offerings and a non-hostile relationship.
		[[nodiscard]] bool npc_interactable(const remote_entity& remote) const;
		// HB-0636: the typing bubble marks a talkable NPC holding an optional point of interest for this player
		// (an offering optional_interest_waiting accepts); the interaction cursor reads cursor_pick::interactable.
		[[nodiscard]] bool npc_shows_interaction_indicator(const remote_entity& remote) const;
		// An offering kind that is optional and still open for this player (HB-0629: path_choice until chosen).
		[[nodiscard]] bool optional_interest_waiting(hb::shared::game::offering_kind kind) const;
		// Draws the bobbing indicator over every visible NPC npc_shows_interaction_indicator names.
		void draw_interaction_indicators(renderer& target, double extra_seconds);
		// Click-to-talk: request now when in range, else path toward the NPC and fire on arrival.
		void begin_npc_interact(const hb::shared::game::entity& target);
		// id-only request senders (no-ops when not networked, like every other send_*)
		void send_npc_interact_request(std::uint32_t npc_ucid);
		void send_npc_offering_request(std::uint32_t npc_ucid, std::uint32_t offering_id);
		// HB-0515 citizenship: the Yes/No first, then the offering; the granted line once the new faction is known
		void ask_citizenship(std::uint32_t npc_ucid, std::uint32_t offering_id);
		void on_citizenship_confirm(bool confirmed);
		void report_citizenship();
		// HB-0519: the civilian / combatant switch's Yes/No (the question depends on our current engagement)
		void ask_engagement(std::uint32_t npc_ucid, std::uint32_t offering_id);
		void on_engagement_confirm(bool confirmed);
		std::uint32_t m_engagement_npc_ucid = 0;       // the hall NPC the open confirm asks about (0 = none)
		std::uint32_t m_engagement_offering_id = 0;    // its engagement offering
		std::uint32_t m_citizenship_npc_ucid = 0;      // the hall NPC the open confirm asks about (0 = none)
		std::uint32_t m_citizenship_offering_id = 0;   // its citizenship offering
		bool m_citizenship_granted_pending = false;    // notice 31 arrived; the line waits for the new faction
		void send_npc_choice_request(std::uint32_t npc_ucid, std::uint32_t choice_id);
		void send_npc_leave_request(std::uint32_t npc_ucid);
		// queued click-to-talk: the interactable NPC we are walking toward (0 = none); update() sends the
		// interact request once the player is settled within npc_interaction_range_tiles.
		std::uint32_t m_pending_interact_id = 0;
		// the conversation bar itself (non-modal, rides above the HUD action bar); driven by the
		// npc_interact_open / npc_talk_state / npc_interact_end handlers in poll_network
		npc_dialogue_bar m_npc_bar{m_context};
		// HB-0627: the pointer is over the bar and the windows beneath have dropped their hover (once per entry)
		bool m_npc_bar_holds_pointer = false;

		// --- click-to-use game objects (HB-0326) ---
		// Which streamed objects object_at considers: every one (the debug probe), click-to-use ones only, or every one
		// on its opaque pixels only (the Object Editor, HB-0755: a house's box over a tree's trunk must not take it).
		enum class object_pick_filter : std::uint8_t
		{
			any,
			interactive,
			opaque,
		};
		// The topmost streamed object whose drawn art rect holds the UI-logical point (draw order: greater tile y,
		// then x, wins). 0 when the point hits none.
		[[nodiscard]] std::uint32_t object_at(int ui_x, int ui_y, object_pick_filter filter) const;
		// object_at over any set of objects (HB-0802: the Object Editor's removed ones too)
		[[nodiscard]] std::uint32_t topmost_object_at(const std::unordered_map<std::uint32_t, map_object>& objects,
		                                              int ui_x, int ui_y, object_pick_filter filter) const;
		// The click-to-use row of a streamed object instance, or nullptr (not streamed, not interactive, a depleted
		// node, or a strike node the equipped tool does not fit: HB-0645, the normal cursor then shows).
		[[nodiscard]] const hb::shared::net::gameobject_interaction_cache_row* object_interaction(
			std::uint32_t object_id) const;
		// The placement's strike row (depleted or not), or nullptr when its type is not a strike node.
		[[nodiscard]] const hb::shared::net::gameobject_interaction_cache_row* strike_row_of(const map_object& object) const;
		// Any strike node, wood included (HB-0648): picked on its opaque pixels only.
		[[nodiscard]] bool is_strike_node(const map_object& object) const;
		// The rock-only subset (wood keeps its own see-through): faded by the bubble only when it hides the player.
		[[nodiscard]] bool object_is_resource(const map_object& object) const;
		// HB-0653: the click-to-use object under the point; our own drawn body in front hides any object but a
		// strike node, which the player standing against it must still be able to mine.
		[[nodiscard]] std::uint32_t interactive_object_past_self(int ui_x, int ui_y, bool self_on_sprite) const;
		// A strike node's raw row whatever the player holds (nullptr for anything else, or a depleted node).
		[[nodiscard]] const hb::shared::net::gameobject_interaction_cache_row* resource_interaction(
			std::uint32_t object_id) const;
		// The click-to-use object the pointer is over AND shows its cursor for (0 = none): a warp, a cast, death or a
		// streamed entity in front takes the pointer first. The hover cursor and the hover brightening both read it.
		[[nodiscard]] std::uint32_t hovered_object_id() const;
		// The hover cursor an interaction shows: object_cursor_rules, else cursor_frame_actionable.
		[[nodiscard]] int object_cursor_frame(const hb::shared::net::gameobject_interaction_cache_row& row) const;
		// Click-to-use: request now when within use_range, else walk in (user ruling) and request on arrival.
		void begin_object_use(std::uint32_t object_id);
		// The walkable tile within `use_range` of the object's anchor nearest the player; false when none is.
		[[nodiscard]] bool nearest_use_tile(const map_object& object, int use_range,
		                                    hb::shared::game::tile_coord& tile) const;
		// The walk-in's arrival check, once per update: request in range, give up when the walk ended short.
		void update_pending_object_use();

		// --- resource strikes (HB-0645) ---
		// Whether an EQUIPPED item has the node's tool type and sub-type (the items cache has no profession; the
		// server re-checks the tool, the profession and the skill).
		[[nodiscard]] bool strike_tool_equipped(const hb::shared::net::gameobject_interaction_cache_row& row) const;
		// Horizontal draw offset in px of a struck wood node's shake (0 when still); a draw offset, never the footprint.
		[[nodiscard]] int object_shake_offset_px(const map_object& object) const;
		// A click on a strike node: walk next to it, then strike; a held button keeps striking.
		void begin_object_strike(std::uint32_t object_id);
		// Once per update: walk in, strike when ready, drop the node when it is gone or the walk ended short.
		void update_object_strike();
		// One swing at the node: face it, play the pose, send attack_request with the object id.
		void strike_object(std::uint32_t object_id, const map_object& object);
		// The swing event of a strike node by profession (empty = silent).
		[[nodiscard]] static std::string_view strike_swing_event(std::uint8_t action_kind);
		// One random clip of the node's swing event at the node, from the local swing and a viewer's attack_event
		// (each client picks its own clip). Also stamps a wood node as recently struck.
		void play_strike_swing(std::uint32_t object_id, const map_object& object, std::uint32_t swinger_id);
		// The node's last blow was dealt: no more clicks now, its fade begins at the blow's impact `delay_seconds`
		// from now, and object_vanished lifts its footprint while it fades.
		void begin_object_depletion(std::uint32_t object_id, double delay_seconds);
		// The tree-fall sound at a live wood node, once per felling (a node already fading is skipped).
		void play_tree_fall(std::uint32_t object_id);
		// HB-0750: a standing tree the server now keeps felled: its fall sounds (unless its killing blow already
		// did), it fades out over its stump, and its footprint stays blocked.
		void fell_object(std::uint32_t object_id, map_object& object);
		// A blow's impact on a node: its flash (and, when it depleted the node, the fade already set).
		void flash_struck_object(std::uint32_t object_id);
		void track_animating_object(std::uint32_t object_id); // once per node in m_animating_objects
		// the draw alpha of a node (opaque unless depleted and past its impact)
		[[nodiscard]] std::uint8_t object_alpha(const map_object& object) const;
		// One object frame at its anchor: faded by `alpha`, then brightened over the same frame while hovered or struck.
		// Both object passes draw through it (the sorted one, and the ground layer's).
		static void draw_object_frame(renderer& target, sprite& art, std::size_t frame, int anchor_x, int anchor_y,
		                              std::uint8_t alpha, bool brightened);
		// Ages the hit flashes and the fades; a finished fade leaves the map.
		void update_object_depletion(double step_seconds);
		// the node a click is striking (0 = none); cleared by mouse-up after its swing, another click, or its loss
		std::uint32_t m_strike_object_id = 0;
		bool m_strike_walk_issued = false; // its walk-in was ordered, so a stop out of reach gives up
		bool m_strike_swung = false;       // a swing went out, so the button's release ends the strike
		// the nodes with a flash or a fade running, so the per-frame ageing touches only them
		std::vector<std::uint32_t> m_animating_objects;
		std::uint16_t m_last_strike_profession_id = 0; // names the profession in a refusal notice
		std::uint16_t m_last_strike_required_skill = 0; // HB-0648: the minimum a "skill too low" refusal states
		// a depleted node fades out over this long; a struck one flashes this long
		static constexpr double object_depletion_fade_seconds = 0.6;
		static constexpr double object_hit_flash_seconds = 0.15;
		// HB-0750: a struck tree shakes through these px offsets, evenly over the duration, then rests at 0
		static constexpr double object_shake_seconds = 0.1;
		static constexpr std::array<int, 4> object_shake_steps_px{2, -2, 1, -1};
		// id-only senders (no-ops when not networked)
		void send_object_interact_request(std::uint32_t object_id);
		void send_object_dialog_close_request();
		// The server opened / ended an object's window; one object window at a time.
		void handle_object_dialog_open(const hb::shared::net::object_dialog_open& open);
		void handle_object_dialog_end(const hb::shared::net::object_dialog_end& end);
		// The object left our view (vanished, or the map was left): drop its window without a server answer.
		void close_object_window_locally(std::string_view reason);
		// The Mailbox window; its Close / Escape route to send_object_dialog_close_request.
		[[nodiscard]] std::unique_ptr<dialog> make_mailbox_dialog();
		// the object being walked to for a click-to-use (0 = none); cleared by any other world click
		std::uint32_t m_pending_object_use_id = 0;
		// The one writer of m_pending_object_use_id; `reason` says why it changed (journalled in testing builds).
		void set_pending_object_use(std::uint32_t object_id, std::string_view reason);
		// set_pending_object_use's reasons: why a walk-to-use started, was spent or was dropped
		static constexpr std::string_view pending_use_walk_in = "walk_in";             // out of range: walking in
		static constexpr std::string_view pending_use_consumed = "consumed";           // arrived: the request is sent
		static constexpr std::string_view pending_use_used_in_range = "used_in_range"; // a use that needed no walk
		static constexpr std::string_view pending_use_step_landing = "step_landing";   // in range mid-step: wait to stand
		static constexpr std::string_view pending_use_out_of_reach = "out_of_reach";   // the walk ended short
		static constexpr std::string_view pending_use_object_gone = "object_gone";     // streamed out or unusable
		static constexpr std::string_view pending_use_object_vanished = "object_vanished";
		static constexpr std::string_view pending_use_map_left = "map_left";
		static constexpr std::string_view pending_use_attack = "attack";
		static constexpr std::string_view pending_use_talk = "talk";
		static constexpr std::string_view pending_use_dead = "dead";
		static constexpr std::string_view pending_use_ground_click = "ground_click";
		static constexpr std::string_view pending_use_walk_to = "walk_to"; // the bridge's walk_to order
		static constexpr std::string_view pending_use_strike = "strike";   // HB-0645: a resource node took the click
		// the object whose window is open (0 = none): set by object_dialog_open, cleared by object_dialog_end
		std::uint32_t m_object_window_id = 0;
#ifdef DEF_CLAUDE_TESTING
		// The object request awaiting an answer, so the journal can attribute a refusal notice to it (0 = none).
		std::uint32_t m_object_request_in_flight = 0;
		// Agent journal: one record per object-use step (requested / opened / ended / refused / closed locally).
		void journal_object_use(std::string_view type, std::uint32_t object_id, std::string_view detail);
		// object_dialog_end's reason as its wire name, for the journal
		[[nodiscard]] static std::string_view object_end_reason_name(std::uint8_t reason);
#endif

		// --- chat (chat_system.md, phases 3 + 4) ---
		// The faction log and input line; say lines go straight to m_say via m_on_say.
		chat_overlay m_chat{m_context};
		void send_chat_request(hb::shared::net::chat_channel channel, const std::string& text);
		// HB-0478: a resolved command (id + raw argument words) to the world server
		bool send_chat_command_request(std::uint16_t command_id, std::uint16_t request_id,
		                               const std::vector<std::string>& args);
		// HB-0593: the items a named player holds, for a held_item_ref parameter's palette list. One query in flight
		// per name; an answer older than held_items_max_age_seconds is asked again.
		struct held_items_entry
		{
			std::optional<hb::shared::net::chat_value_status> status; // nullopt = asked, no answer yet
			std::vector<hb::shared::net::chat_value_entry> entries;
			std::chrono::steady_clock::time_point received_at{};
			std::uint16_t query_id = 0; // the query in flight (0 = none)
			std::chrono::steady_clock::time_point sent_at{};
		};
		static constexpr double held_items_max_age_seconds = 5.0; // a GM's list stays near-live while typing
		static constexpr double held_items_reply_timeout_seconds = 3.0; // a reply this late is lost: ask again
		std::unordered_map<std::string, held_items_entry> m_held_items_cache; // key: lowered player name
		std::uint16_t m_next_value_query_id = 1;
		[[nodiscard]] std::vector<chat_value_candidate> held_item_candidates(std::uint16_t command_id,
		                                                                     std::span<const std::string> earlier_args);
		[[nodiscard]] std::vector<chat_value_candidate> item_ref_candidates() const;
		[[nodiscard]] std::vector<chat_value_candidate> creature_ref_candidates() const;
		[[nodiscard]] std::vector<chat_value_candidate> player_name_candidates() const; // HB-0735
		// HB-0840: --affix lists every affix version, labelled by its shared name and version
		[[nodiscard]] std::vector<chat_value_candidate> affix_ref_candidates() const;
		void receive_chat_value_options(const hb::shared::net::chat_value_options& options);
		// --- friends and ignores (HB-0563, in_game_screen_social.cpp) ---
		// The lists as the server last sent them; the chat dialog's Social tab reads and asks through it.
		social_book m_social;
		void wire_social(); // the book's requests out, and the viewer's side, read live
		void handle_social_list(const hb::shared::net::social_list& list);
		void handle_friend_presence(const hb::shared::net::friend_presence& pushed);
		void handle_social_result(const hb::shared::net::social_result& result);
		// the lang.json line for an answer: what was done on an ok, else why it was refused
		[[nodiscard]] static std::string_view social_result_id(const hb::shared::net::social_result& result);
		// --- mail (HB-0605, in_game_screen_mail.cpp) ---
		// The inbox, the open letter, the unread count and the letter being written; the mailbox dialog reads it.
		mail_book m_mail;
		mail_icons m_mail_icons;
		bool m_mail_unread_received = false; // the first count (world entry) never announces an arrival
		std::uint64_t m_mail_answer_fed = 0;  // the last mail answer (serial) the status feed has seen
		double m_mail_pulse_seconds = 0.0;   // the minimap envelope's breath clock (HB-0793), wrapped each period
		void wire_mail(); // the book's requests out, and the viewer's gold, bag and GM mode, read live
		void handle_mail_inbox(const hb::shared::net::mail_inbox& inbox);
		void handle_mail_letter(const hb::shared::net::mail_letter& letter);
		void handle_mail_result(const hb::shared::net::mail_result& result);
		void feed_mail_answer(); // a newly published answer to the status feed while the mailbox is shut
		void handle_mail_unread(const hb::shared::net::mail_unread& unread);
		[[nodiscard]] panel_item mail_item_from_wire(const hb::shared::net::inventory_item& owned) const;
		// HB-0844 chat item links: the lookup out and the own-copy read, wired once; the hovered link's tooltip
		void wire_chat_links();
		[[nodiscard]] const panel_item* own_copy_by_uiid(std::uint32_t uiid) const;
		[[nodiscard]] panel_item link_item_from_answer(const hb::shared::net::chat_item_lookup_result& answer) const;
		void render_chat_link_tooltip(renderer& target, const tooltip_style::scope& tip);
		[[nodiscard]] std::int64_t bag_gold() const;
		// ages the minimap envelope's breath clock (HB-0793)
		void update_mail_pulse(double step_seconds);
		// --- say bubbles (chat_system.md, phase 5) ---
		// Overhead say lines, one queue per speaker, drawn in the world overlay pass.
		say_bubbles m_say{m_context};
		// The point a speaker's bubble hangs from this frame; false for an unknown entity.
		bool say_anchor(std::uint32_t speaker_id, double extra_seconds, float& center_x, float& foot_y);
		// Where an entity's foot anchor lands in the UI-overlay pass: the one mapping nameplate and bubble share.
		void entity_overlay_anchor(const hb::shared::game::entity& subject, double extra_seconds,
		                           float& center_x, float& foot_y) const;

		// --- shop (shop-dialog.md, phase 3) ---
		// An offering's kind from the dialogue cache; talk when unresolvable (the server validates regardless).
		[[nodiscard]] hb::shared::game::offering_kind offering_kind_of(std::uint32_t npc_ucid,
		                                                               std::uint32_t offering_id) const;
		// The offering row itself, or nullptr when unresolvable.
		[[nodiscard]] const hb::shared::net::npc_offering_row* offering_of(std::uint32_t npc_ucid,
		                                                                   std::uint32_t offering_id) const;
		// Builds and wires the Shop window; every handler routes to a wire sender.
		[[nodiscard]] std::unique_ptr<dialog> make_shop_dialog();
		[[nodiscard]] std::unique_ptr<dialog> make_spell_book_dialog(); // dev: the effect-preview list

		// --- casting ---
		// Step 2: send the aim for the armed spell once the wind-up is over; does not disarm (spells.md 4.32).
		void cast_armed_spell(int screen_x, int screen_y);
		// Whether the armed spell takes an aim now: its wind-up has begun and finished (HB-0447).
		[[nodiscard]] bool cast_aim_open() const;
		// A server cast is asked for and not yet readied: the arm awaits spell_cast_begin, or the wind-up runs.
		// arm_spell (every entry: hotkeys, book, recast) sends nothing meanwhile (HB-0851).
		[[nodiscard]] bool cast_request_in_flight() const;
		// The wind-up just finished: a press still held aims at the tile under the cursor (HB-0447).
		void aim_held_press_at_ready();
		// Send a deferred arm once the current step has landed (HB-0447).
		void send_deferred_arm();
		// Step 2 for a destination spell (HB-0411): the tile under the click, if it is a good one; target_id is 0.
		void cast_destination_spell(int screen_x, int screen_y, const hb::shared::net::spell_cache_row& row);
		// The armed spell's cache row when its aim is a destination tile, else null.
		[[nodiscard]] const hb::shared::net::spell_cache_row* armed_destination_row() const;
		// Why a tile cannot be a destination, or valid: the range rule the server uses, the terrain, a live body.
		[[nodiscard]] destination_aim::verdict destination_verdict(hb::shared::game::tile_coord tile,
		                                                           const hb::shared::net::spell_cache_row& row) const;
		// GM click-teleport (HB-0678): true when the role-filtered command list holds /teleport (the viewer is a GM).
		[[nodiscard]] bool gm_teleport_available() const;
		// A middle press on a world tile: verdict with no range, then gm_teleport_request and the own-teleport claim.
		void request_gm_teleport(int screen_x, int screen_y);
		// True when the pointer is over the HUD bar or the mail icon (a middle press there is never a world click).
		[[nodiscard]] bool pointer_on_hud(int screen_x, int screen_y) const;
		// A GM click may replace the GM's own earlier claim after this long: it stops a double click firing twice, yet a
		// request the server silently dropped (toggle off, refused tile) cannot lock the GM out for the whole window.
		static constexpr double gm_teleport_retry_seconds = 0.5;
		static constexpr std::uint16_t gm_teleport_command_id = static_cast<std::uint16_t>(hb::shared::game::chat_command_id::teleport); // chat command /teleport; its presence marks a GM
		// The destination rule without a range: not our tile, walkable, no living body (the server's destination_tile_open).
		[[nodiscard]] destination_aim::verdict destination_tile_verdict(hb::shared::game::tile_coord tile) const;
		// Step 1: ask the server to start the wind-up; nothing local happens until spell_cast_begin.
		void arm_spell(const spell_arm& armed);
		// Start our own wind-up from spell_cast_begin: root, charge pose, rune circle and natural-length voice.
		void begin_server_wind_up(double charge_seconds, hb::shared::game::direction facing);
		// End our own wind-up early and settle the caster: the resolve, a refusal, a warp. Leaves the pose
		// alone when the player is dead (the dying animation owns it).
		void end_local_wind_up();
		// End the wind-up's output (circle and voice) together; unconditional.
		void end_charge_output();
		// Whether a cast is winding up right now (the caster is rooted by the SERVER and cannot act).
		[[nodiscard]] bool is_charging_spell() const { return m_server_cast_seconds > 0.0; }
		// The caster's spell name over their head (4.11), resolved through the cache.
		void announce_cast_name(std::uint32_t caster_id, std::uint16_t spell_id);
		// Drop the armed spell and the book's highlight together; the reset point for the cancel-echo flag.
		void disarm_spell();
		// Whether any cast can still be called off (spells.md 4.35 point 4: every state short of resolved).
		[[nodiscard]] bool has_cancellable_cast() const;
		// The player gave the cast up (4.35b/c): tear down locally first, then send spell_cancel_request.
		void cancel_armed_cast();
		// Apply a refusal to the armed cast: aim refusal -> armed, interruption -> disarm, refused arm -> disarm.
		void apply_cast_notice(hb::shared::net::notice_code code);
		// An aim refusal refuses the click, never the cast: a released arm goes back to armed (4.35a2).
		void return_release_to_armed();
		// A cast over without resolving: the local hold, the wind-up's output, the overhead name and the arm.
		void abandon_local_cast();
		// A status refused the action (notice_code 21): an armed spell drops, a released one goes back to armed.
		void apply_status_refusal();
		// The Scan answer (spells.md 4.60), composed from a lang.json template; a snapshot.
		void handle_spell_scan_result(const hb::shared::net::spell_scan_result& result);

		// --- spells on the wire (protocol.h 0x00BB-0x00BF + 0x00C6 in, 0x00C3-0x00C5 out) ---
		// Step 1: arm with the current facing and no aim; a no-op for a local-only (dev Magic page) arm.
		void send_spell_arm(std::uint16_t spell_id, hb::shared::game::direction facing);
		// Step 2: the aim; sent at most once per arm (the server drops a second release).
		void send_spell_release(std::uint16_t spell_id, std::uint32_t target_id, int tile_x, int tile_y,
		                        hb::shared::game::direction facing);
		// Drop whatever I have armed (spell_cancel_request, 0x00C5); always follows a local teardown.
		void send_spell_cancel();
		// A wind-up started on a named caster, for the message's own cast_ms.
		void handle_spell_cast_begin(const hb::shared::net::spell_cast_begin& begin);
		// A cast landed: play its beat schedule; a beat's target_id is an anchor, never a hit list.
		void handle_spell_cast_resolved(const hb::shared::net::spell_cast_resolved& resolved);
		// HB-0678: a GM click-teleport's art, from the client-owned gm_teleport spells.json record (no spells-cache row).
		void handle_gm_teleport_visual(const hb::shared::net::gm_teleport_visual& visual);
		static constexpr std::string_view gm_teleport_display_id = "gm_teleport";
		static constexpr std::uint32_t gm_teleport_cast_key = 0; // no cast behind it: no hits follow to place
		// A worn set's visual bonus (game::item_set_bonus) on the attacker or caster; none plays nothing.
		void play_set_bonus(std::uint32_t object_id, std::uint8_t set_bonus);
		// A caster's wind-up ended without firing (0x00C6): take down its circle, pose, voice and name.
		void handle_spell_cast_cancelled(const hb::shared::net::spell_cast_cancelled& cancelled);
		// A spell struck: flinch and readout scheduled onto the anchoring beat; a field tick lands at once.
		void handle_spell_hit(const hb::shared::net::spell_hit& hit);
		// One burning ground-field cell appeared (ground_fields.md 8); `age_ms` 0 ignites, else joins mid-loop.
		// A field is a streamed world object, not a beat.
		void handle_ground_field_appeared(const hb::shared::net::ground_field_appeared& appeared);
		// A known field cell is gone. The REASON decides whether it dies on screen: expiry and an early
		// removal play the closing stage, leaving the interest area drops the instance silently.
		void handle_ground_field_vanished(const hb::shared::net::ground_field_vanished& vanished);
		// Replace an entity's status set from the wire. The message is the COMPLETE current list, so this
		// assigns and never merges; an empty list means nothing is on them.
		void handle_status_effects(const hb::shared::net::entity_status_effects& statuses);
		// One of a visible creature's script subtitle slots changed (HB-0395); id 0 clears that line.
		void handle_entity_subtitle_changed(const hb::shared::net::entity_subtitle_changed& changed);
		// A script's notice or announcement (HB-0395): the cached text on the server-notice line, both audiences alike.
		void handle_script_text(const hb::shared::net::script_text& line);
		// End a remote caster's wind-up: stop the rune circle and settle the pose. Called when the cast
		// resolves, when the caster dies or vanishes, and on a warp - so a circle never outlives its caster.
		void end_remote_charge(remote_entity& caster);
		// The player's book rows from the spells cache, filtered to learned and greyed where a requirement lapsed.
		[[nodiscard]] std::vector<spell_book_entry> build_spell_book_rows() const;
		// The book's order: circle, then id.
		[[nodiscard]] static bool precedes_in_book(const spell_book_entry& a, const spell_book_entry& b);
		// Push freshly built rows into an OPEN book (a no-op when it is closed), so a spell learned - or the
		// spell cache arriving - shows without the player closing and reopening the window.
		void refresh_spell_book();
		// One catalogue item as a display item (a shop ware, a buy-back row, a path's starter item), resolved from the
		// items cache at full durability (raw internal name - the surfaces localize at render like the tooltip).
		[[nodiscard]] panel_item make_catalog_item(std::uint32_t item_id, int quantity) const;
		// Re-feeds the open Shop window the stock + buy-back lists rebuilt from the last wire state (after
		// shop_open / shop_state). A no-op while no shop window is open.
		void refresh_shop_lists();
		// How many of this item_id the bag holds (its one stack, for a stackable item) - the shop's room check.
		[[nodiscard]] int bag_quantity_of(std::uint32_t item_id) const;
		// Recomputes the gold-on-hand and the repair-all total from the current inventory view; called on each
		// inventory snapshot (gold and wear only ever change through one).
		void refresh_shop_wallet();
		// The owned bag/equipped item with this row_id, or nullptr - the sell/repair resolvers + the broken gate.
		[[nodiscard]] const panel_item* find_owned_item_by_row_id(std::uint64_t row_id) const;
		// HB-0588: stores the open shop's exact sell offers (ignored when the npc is not the open shop)
		void handle_shop_sell_offers(const hb::shared::net::message& incoming);
		// HB-0588: stamps the open shop's offers onto the bag view (no shop = no offer on any item)
		void apply_shop_sell_offers();
		// HB-0588: forgets the open shop and its offers (npc_interact_end, or the player closing the window)
		void clear_shop_state();
		// wire senders (no-ops when not networked / no shop open, like every other send_*)
		void send_shop_open_request(std::uint32_t npc_ucid, std::uint32_t offering_id);
		void send_shop_buy_request(std::uint32_t item_id, int quantity);
		void send_shop_sell_request(std::uint64_t row_id, int quantity); // quantity 0 = the whole stack

		void send_shop_buyback_request(std::uint64_t buyback_id);
		void send_shop_repair_request(std::uint64_t row_id, bool repair_all);
		std::uint32_t m_shop_npc_ucid = 0; // the NPC whose shop is open (0 = none); every request carries it
		std::vector<hb::shared::net::shop_stock_row> m_shop_stock; // the open shop's wares (card index -> item_id)
		std::vector<hb::shared::net::shop_sold_row> m_shop_sold;   // the buy-back pool (card index -> buyback_id)
		// HB-0588: the open shop's exact unit offer per bag row_id (0 = refused); a missing row_id has no offer
		std::unordered_map<std::uint64_t, int> m_shop_sell_offers;
		int m_player_gold = 0;     // summed bag gold stacks (the shop wallet read-out + affordability tints)
		int m_repair_all_cost = 0; // summed shared repair cost over every damaged owned + equipped item
		hb::shared::game::shop_rates m_shop_rates; // the world_rules shop rates; shared defaults until they arrive

		// --- warehouse (HB-0896): Howard's storage; the window holds no authority, every move goes to the server ---
		[[nodiscard]] std::unique_ptr<dialog> make_warehouse_dialog();
		void send_warehouse_open_request(std::uint32_t npc_ucid, std::uint32_t offering_id);
		void handle_warehouse_open(const hb::shared::net::warehouse_open& open);
		void handle_warehouse_tab_update(const hb::shared::net::warehouse_tab_update& update);
		// the interaction ended (the server's warehouse_closed or npc_interact_end): the window and its prompts go
		void close_warehouse();
		// one tab's snapshot into the window; `stage_bought` (0 = none) plays the Burst on that stage's cell
		void apply_warehouse_tab(warehouse_dialog& dialog, const hb::shared::net::warehouse_tab_state& state,
		                         int stage_bought) const;
		// a bag item stored into the open page (a stack asks the amount unless `whole`) and a row taken out of it
		void request_warehouse_store(std::uint64_t row_id, bool whole);
		void request_warehouse_take(int page, std::uint64_t row_id, bool whole);
		void send_warehouse_store(std::uint64_t row_id, std::uint32_t quantity, int page);
		void send_warehouse_take(std::uint64_t row_id, std::uint32_t quantity, int page);
		void ask_warehouse_expand(int page);
		void on_warehouse_expand_confirm(bool confirmed);
		std::uint32_t m_warehouse_npc_ucid = 0;         // the keeper whose warehouse is open (0 = none)
		bool m_bag_was_open_for_warehouse = false;      // the bag as last seen, to catch it opening over the warehouse
		std::uint32_t m_warehouse_pending_npc_ucid = 0; // the keeper an open request was sent to
		bool m_warehouse_prompt_open = false;           // a store / take amount prompt is up
		int m_warehouse_expand_page = 0;                // the Expand confirm's tab page ...
		std::uint8_t m_warehouse_expand_stage = 0;      // ... and the stage it asks to buy

		// --- paths (HB-0629): the path NPC's choice window ---
		// The path_choice offering: builds the window's paths from the archetypes cache and opens it (the server keeps
		// the conversation open and sends nothing).
		void open_path_choice(std::uint32_t npc_ucid);
		[[nodiscard]] std::unique_ptr<dialog> make_path_choice_dialog();
		// false when nothing went on the wire (not networked, no path NPC open)
		bool send_path_choice_request(std::uint8_t archetype_id);
		// path_choice_result: the granted spells, the chosen path, or the refusal's status line
		void handle_path_choice_result(const hb::shared::net::message& incoming);
		std::uint8_t m_archetype_id = 0;   // the character's path (0 = not chosen): world entry, then each result
		std::uint32_t m_path_npc_ucid = 0; // the NPC whose path window is open (0 = none); its close leaves the NPC
		std::vector<path_choice_entry> m_path_entries; // built by open_path_choice, handed to the window's factory
		std::size_t m_path_default_index = 0;           // the path the window highlights first
		std::vector<std::uint16_t> m_path_granted_spells; // spells the last grant ADDED, dropped again if it rolls back
		// the path the window highlights first, by archetypes.internal_name (the user's default, 2026-10-18). Keys on
		// server content: a renamed archetype row falls back to the first path.
		static constexpr std::string_view default_path_name = "traveler";
		// the path NPC's heading, NPC dialogue (server content: loc_dialogue), shown raw when un-localized. Keys on
		// server content: the key is authored in world migration 0102.
		static constexpr std::string_view path_heading_key = "dialogue.path_guide_path.body";

		// --- the magic shop: the spell book studying (magic-shop.md sect. 5c.1) ---
		// A spell_shop offering puts the book into study mode; ending it restores what the player had.
		void send_spell_shop_open_request(std::uint32_t npc_ucid, std::uint32_t offering_id);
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
		// True when the player's INT is short of a spell's requirement, unless the world rule ignores INT (HB-0568).
		[[nodiscard]] bool int_requirement_unmet(int player_int, int required_int) const;
		// Whether an item of this definition is worn now: a spell's required item gates its book row (HB-0388).
		[[nodiscard]] bool wears_item(std::uint16_t item_id) const;
		// The worn definitions and whether each is broken, sorted: an inventory snapshot compares them to re-judge the
		// book (its item gate, hand rule and mana costs) only on a change.
		[[nodiscard]] std::vector<std::pair<int, bool>> worn_gear() const;
		// The worn, unbroken items' summed mana save, capped as the server caps it (caster_gear.h).
		[[nodiscard]] int worn_mana_save_pct() const;
		// What the worn items put in the hands, for a requires_wand spell's hand rule (caster_gear.h).
		[[nodiscard]] hb::shared::game::casting_hands worn_hands() const;
		// A learn answer, spoken: the event line from lang.json (one per result), and the learned sting on success.
		void announce_spell_learn_result(std::uint16_t spell_id, hb::shared::game::spell_learn_result result);
		std::uint32_t m_spell_shop_npc_ucid = 0; // the teacher whose study is open (0 = not studying)
		std::vector<hb::shared::net::spell_shop_row> m_spell_shop_rows; // the teacher's list, in its order
		bool m_study_opened_book = false; // the book was closed when the study began, so ending it closes the book
		std::uint16_t m_pending_learn_spell_id = 0; // the learn asked for and not yet answered (0 = none)

		// Applies a refused step: occupancy loss keeps and re-paths the goal, anything else is accepted as is.
		void reconcile_reject(int x, int y, std::uint8_t direction,
		                      hb::shared::net::move_reject_reason reason);

		// The single viewer: owns the world<->screen transform and the eased follow. It tracks the player
		// by default; the debug free-cam detaches it (see m_free_cam).
		camera m_camera;

		// The world light every shadow projects from; steered by the server clock or a map's pinned time.
		light_source m_light;
		// The light layer's illumination sampled onto a coarse world grid (a debug read-out's source).
		light_field m_light_field;
		// This frame's emitters: the single list the light layer and the field both read.
		light_controller m_lights;
		// the current map's lighting environment (map_environments.json): indoor maps pin the light to
		// plain noon, always-night maps to the moonlit dark; cycle maps follow the clock. Set on map load.
		map_environment::map_light m_map_light = map_environment::map_light::cycle;
		// The sky (clouds, rain, lightning), server-driven; sheltered maps ignore it.
		weather_system m_weather;
		// The world clock runs locally and pushes correct it (advance_world_clock / apply_world_clock).
		double m_sky_time01 = light_default_time; // the world clock's t, advanced locally between pushes
		// The pace the last push declared, in real seconds per phase; zero holds the local advance.
		double m_sky_day_seconds = 0.0;
		double m_sky_night_seconds = 0.0;
		// The correction in flight: t still owed to the last push and the time it is handed over in.
		double m_sky_time_correction = 0.0;
		double m_sky_correction_seconds = 0.0;
		double m_sky_clouds01 = 0.0;              // the server's levels for THIS map
		double m_sky_weather01 = 0.0;
		// The latest map_weather per map name, since a warp's weather can arrive before the name switches.
		struct map_weather_levels
		{
			std::uint8_t clouds = 0;
			std::uint8_t weather = 0;
			std::uint8_t snow_depth = 0; // HB-0905: 0..255 = depth 0..1
			bool snow_falls = false;     // HB-0905: the precipitation falls as snow
		};
		std::unordered_map<std::string, map_weather_levels> m_pending_weather_by_map;
		// Applies m_pending_weather_by_map's entry for m_map_name (if any) to the sky levels and the snow (snapped: a
		// map just entered shows its snow at once). Called after m_map_name is assigned in apply_spawn and apply_warp.
		void apply_pending_weather_for_current_map();
		// HB-0905: the server's snow depth for THIS map, glided so a new value never pops. The bakes read a stepped copy
		// (m_snow_published_depth) refreshed at most once per snow_depth_publish_seconds, so a large change re-bakes the
		// ground and the caps a bounded number of times rather than every 0.005 of the way.
		void set_snow_target(double depth01, bool snap);
		void advance_snow_depth(double step_seconds);
		double m_snow_target_depth = 0.0;    // the server's latest value
		double m_snow_glide_from = 0.0;      // where the running glide started
		double m_snow_glide_elapsed = 0.0;   // seconds into it
		double m_snow_shown_depth = 0.0;     // the continuous glided value
		double m_snow_published_depth = 0.0; // what snow_depth() hands the bakes
		double m_snow_publish_countdown = 0.0;
		bool m_snow_depth_known = false; // false until this map's first value: that one snaps
		bool m_snow_falls = false;       // this map's precipitation falls as snow
		// the depth moves in 1/255 steps (pushes arrive every few seconds, the depth changes far slower); a push mid-glide
		// with the same depth changes nothing, a new depth retargets from where the snow is
		static constexpr double snow_depth_glide_seconds = 8.0;
		static constexpr double snow_depth_publish_seconds = 1.0;
		static constexpr double snow_depth_change_epsilon = 1e-6;
		// One frame of the local clock at the current phase's rate, plus the owed correction.
		void advance_world_clock(double step_seconds);
		// One world_clock push, folded in rather than assigned. Takes the wire values so this header keeps
		// no dependency on the protocol; the decode of time_scaled is the shared clock contract.
		void apply_world_clock(std::uint16_t time_scaled, std::uint16_t day_seconds,
		                       std::uint16_t night_seconds);
		// the in-world time-of-day ambiance bed: crossfades dawn/day/night nature beds against m_sky_time01
		// each frame (separate from the front-end menu bed the sound_manager owns).
		ambient_director m_ambient;
		// The effect catalogue and lightmaps, owned by the game and loaded on the loading screen (user ruling).
		effect_player& m_effects;
		ability_aura_layer m_ability_auras{m_effects}; // HB-0869: this frame's wearer auras, lit by their effects.json light
		std::string m_cast_effect_id; // the armed raw effect (empty = not casting one)
		// the spell-book's blend override for the effect cast (nullopt = use the effect's JSON default_blend);
		// the Additive/Alpha/None buttons set it, Default clears it.
		std::optional<effect_player::blend_mode> m_cast_blend_override;
		// the data-driven magic layer (data/spells.json), built from the effect blocks above. An armed spell
		// (m_cast_spell_id) casts at the next world click - mutually exclusive with an armed effect.
		spell_player m_spells{m_effects};
		std::string m_cast_spell_id; // the armed spell display_id (empty = no spell armed)
		// data/statuses.json: per-status colour and aura anchor, keyed on internal_name.
		status_overlays& m_status_overlays; // the session's, parsed once
		// The key audit's watermark: the status catalog's cache stamp the last audit ran against (0 = never).
		std::uint64_t m_status_key_audit_generation = 0;
		// the weather's ground probe: maps a view pixel to "is there walkable ground here?" - rain
		// streaks, splashes, and lightning patches show over walkable tiles only
		[[nodiscard]] ground_probe rain_ground_probe() const;
		// The baked radial falloff: a lamp's field, the focus light, and a source's halo and core.
		std::unique_ptr<texture>& m_soft_glow; // this and the bakes below are the session's (light_bakes)
		// the strip a path emitter's ribbon is drawn with: bright on the axis, fading either side
		std::unique_ptr<texture>& m_channel_glow;
		// scratch for the channel ribbon's thinned spine, kept between frames so a bolt allocates nothing
		std::vector<world_point> m_channel_spine;
		// The mitred normals, a member so a bolt's draw allocates nothing.
		std::vector<world_point> m_channel_normals;
		// Projection cone masks, one per (angle, softness, tier shape); the facing rotates the quad.
		std::map<int, std::unique_ptr<texture>>& m_cone_glows;
		// One cone mask at one tier's curve (a beam rung or cone_field_bucket); null only for a 360-degree emitter.
		[[nodiscard]] const texture* cone_glow_for(renderer& target, const light_emitter& emitter, int tier_bucket);
		// The beam ladder: the plateau is quantised into a few textures, since it cannot ride as a uniform.
		std::vector<std::unique_ptr<texture>>& m_beam_ladder;
		// This frame's depth-sorted renderables, shared by the shadow and sprite passes; never read across frames.
		std::vector<draw_item> m_draw_items;
		// HB-0884: per light emitter, 1 = some caster's shadow is claimed by it this frame (has_shadow_casters)
		std::vector<std::uint8_t> m_light_has_casters;
		// HB-0884: the spell layers still waiting out their start_delay that cast a shadow; they claim a light but sort
		// and draw nothing
		std::vector<std::size_t> m_waiting_spell_casters;
		// The frame's resolved worn lists (draw_item::worn_index), pooled to keep capacity across frames.
		std::vector<std::vector<equipped_visual>> m_worn_pool;
		// Illusion's stand-in bodies, one per disguised player this frame; unique_ptr since items hold raw pointers.
		std::vector<std::unique_ptr<hb::shared::game::player>> m_disguise_pool;
		// Aura art resolved once per display_id; unordered_map for pointer stability.
		std::unordered_map<std::string, status_aura_art> m_status_aura_art;
		// This frame's status auras (draw_item::aura_index points in here). Rebuilt with m_draw_items and
		// never read across frames - it holds a raw pointer to an entity the streams own.
		std::vector<status_aura_draw> m_status_auras;
		// The puffs status displays have left behind and the emitters that make them (HB-0409). Unlike the auras
		// this IS read across frames: a puff stays on its tile after its host leaves or the status ends.
		puff_trail_field m_puffs;
		// This frame's static electricity (push_status_auras gathers it, draw_status_statics draws it). Rebuilt
		// with m_draw_items and never read across frames, for the same reason m_status_auras is not.
		std::vector<status_static_draw> m_status_statics;

		// The pets (HB-0437), keyed by their object id; kept apart from m_remote_entities so nothing picks one.
		std::unordered_map<std::uint32_t, pet> m_pets;
		pet_art m_pet_art;
		particle_emitter_library m_particle_emitters; // every data-driven particle emitter (HB-0449)
		// by pet id, resolved on that pet's first sight, since the lookup allocates
		std::unordered_map<std::uint8_t, const flash_spec*> m_pet_flashes;
		std::vector<pet_draw> m_pet_draws; // this frame's, rebuilt with m_draw_items
		hb::shared::util::rng m_pet_rng{pet_spark_seed};
		// The one drawer every crackling body shares - it holds only its strip texture and scratch paths.
		static_electricity m_static_electricity;
		// The static along critical strikes' paths (HB-0365): its tuning, the strikes in flight and its own drawer.
		critical_static m_critical_static;
		// The persistent worn-set visuals (dark_knight_shadow): every shadowed player's trail. Our own kind is derived
		// from our worn item ids and the cached sets (the server sends no entity packets about ourselves).
		set_shadow_trail m_set_shadow_trail;
		[[nodiscard]] std::uint8_t self_set_visual() const;
		[[nodiscard]] std::uint8_t set_visual_of(const hb::shared::game::entity& subject) const;
		// HB-0479: this entity's (the local player's or a remote one's) gm_mode_none / gm_mode_gm / gm_mode_bot
		[[nodiscard]] std::uint8_t gm_mode_of(const hb::shared::game::entity& subject) const;
		// HB-0479: the gm_tag on every GM-mode character, additive and centred on its body's drawn box; a late pass
		// over every entity and effect, under only the say bubbles
		void draw_gm_tags(renderer& target, double extra_seconds);
		void on_gm_mode_changed(const hb::shared::net::entity_gm_mode_changed& changed);
		// THE GLOBAL AURA CLOCK, and global is the point: every aura on screen takes its frame from this one
		// number, so two shielded players pulse together. Per-entity clocks would drift into a shimmer.
		double m_status_aura_seconds = 0.0;
		// the ambient-life clock: drives the trees' wind frames and the fireflies' orbits/blink
		double m_ambient_life_seconds = 0.0;
		// The object light switch (user, 2026-07-29): on or off, held as state for its hysteresis.
		bool m_object_lights_on = false;
		// One lit cell of the map-load scan; `lights` points into the emitter store, so a reload rescans first.
		struct tile_light_spot
		{
			int tile_x = 0;
			int tile_y = 0;
			const light_emitters::object_lights* lights = nullptr;
			std::vector<double> depth_rows; // per light: the map row it compares at
		};
		std::vector<tile_light_spot> m_tile_lights; // sorted by row, then column
		std::uint32_t m_tile_lights_generation = 0; // the emitter store generation the scan read
		double m_tile_light_reach_pixels = 0.0;     // the farthest any scanned light reaches past its cell
		// Tree sway as last seen, and the ambient-clock times it changed (oldest first, the newest last), so each
		// tree finishes its cycle before resting on wind frame 1, and waits on frame 1 for its cycle to rejoin.
		bool m_tree_sway_seen = false;
		bool m_tree_sway_seen_valid = false; // false until the first update adopts the setting without a toggle
		std::array<double, tree_sway_toggle_memory> m_tree_sway_toggles{};
		std::size_t m_tree_sway_toggle_count = 0;
		// Draws one firefly: its 1px trail, then the head. The bugs still fly and still draw; the tiny
		// night glow each one used to add to the light layer went with the other bespoke emitters.
		void draw_firefly(renderer& target, float art_left, float art_top, double tree_phase, int bug,
		                  double time, const hb::shared::sprite_sheet::sprite_frame& frame,
		                  const fireflies::spot& head);

		// The shadow projection at a world point: the celestial light for now.
		[[nodiscard]] shadow_projection combined_projection_at(double world_x, double world_y) const;

		// Real time of the previous render(), so the camera's eased follow is framerate-independent.
		bool m_has_render_time = false;
		std::chrono::steady_clock::time_point m_last_render_time{};

		// The user-facing FPS counter, refreshed once a second.
		std::deque<double> m_fps_window;  // recent frame times, for the average + 1% low
		double m_fps_accum_seconds = 0.0; // time since the displayed values last refreshed
		int m_fps_accum_frames = 0;
		double m_fps_current = 0.0; // frames over the last refresh second
		double m_fps_average = 0.0;
		double m_fps_low = 0.0;
		void update_fps_counter(double frame_seconds);
		void draw_fps_counter(renderer& target);

		// World-server clock and latency probe, matched by token; results land in client_session.
		std::uint32_t m_server_time_token = 0;
		std::chrono::steady_clock::time_point m_server_time_sent_at{}; // paces the probe; the ping uses the wire stamps

		// The action-bar scale applies at render time about the HUD's bottom-centre; children scale by the
		// background's real (rounded) size so they stay in their grooves.
		struct hud_transform
		{
			int origin_x = 0; // on-screen top-left of the background's dest rect
			int origin_y = 0;
			float scale_x = 1.0f; // the background's actual per-axis scale (dest size / 640 x 82)
			float scale_y = 1.0f;
		};
		// The Action-bar size setting, capped so the scaled bar never runs past the window's width (HB-0299).
		[[nodiscard]] float fitted_action_bar_scale() const;
		[[nodiscard]] hud_transform hud_bg_transform() const;
		// Map a HUD-local rect to its on-screen rect. The transform is frame-constant, so the render path
		// computes it ONCE and passes it to the overload; the plain wrapper recomputes it for one-off callers.
		[[nodiscard]] rect hud_scale_rect(const hud_transform& t, const rect& r) const;
		[[nodiscard]] rect hud_scale_rect(const rect& r) const;
		void hud_local_point(int screen_x, int screen_y, int& local_x, int& local_y) const;
		// The action bar's own press, offered before the dialog stack since it draws above normal windows.
		bool handle_hud_press(const event& incoming);
		// A button release ends that button's held state before any window can consume it (HB-0362).
		void release_held_button(const event& incoming);
		// HB-0618: a release belongs to whoever took its press. Which layer took each button's last press (the
		// world when nothing in front did), and the release routed back to that layer alone.
		enum class press_owner : std::uint8_t
		{
			world,
			hud,
			dialogs,
			chat,
			npc_bar,
		};
		static constexpr std::size_t press_owner_buttons = 3; // left, right, middle
		std::array<press_owner, press_owner_buttons> m_press_owner{};
		void take_press(const event& incoming, press_owner owner);
		// true when the release went to a layer in front of the world (and so must go no further)
		bool route_owned_release(const event& incoming);
		// a modal opened: the layers outside the dialog manager let go of their presses, so no release fires them
		void cancel_layer_presses();
		// HB-0576: a popup opening ends every held move (the window may eat the mouse-up): flags and queued path.
		void end_held_move();

		// How a HUD number sits in its anchor: right, centred, or badge-centred (differs by up to 1px).
		enum class hud_number_align
		{
			left,
			right,
			centred,
			badge_centred
		};
		// Draw one HUD number in `face` at `px` HUD-local pixels in its anchor; additive glow or a flat
		// shadowed label.
		void draw_hud_number(renderer& target, const hud_transform& t, const rect& anchor, hud_number_align align,
		                     std::string_view text, font_face face, float px, const color& tint,
		                     bool additive) const;
		// The local player's running poison / burn, read off the live status list (HB-0408).
		[[nodiscard]] const hb::shared::net::status_effect_cache_row* current_hp_bar_status() const;
		// The HP bar's look for the winning status row: frame indices and the decoded tint, resolved when the row
		// (or the status cache) changes so the per-frame draw reads integers only.
		struct hp_bar_look
		{
			const hb::shared::net::status_effect_cache_row* row = nullptr; // nullptr = the plain bar
			std::uint64_t cache_generation = 0;
			std::size_t fill_frame = 0;
			std::optional<std::size_t> tint_frame; // empty = no overlay (no tint, or an unknown frame name)
			color tint{};
		};
		[[nodiscard]] const hp_bar_look& refreshed_hp_bar_look();
		hp_bar_look m_hp_bar_look;

		minimap m_minimap;

		// Pixel-perfect entity hit-testing with cached masks; also yields the silhouette top for labels.
		entity_hitmask& m_hitmask; // the session's: a kind's masks are built once, not per entry
		// The entity under the cursor (0 = none); always m_cursor_pick.id.
		std::uint32_t m_hovered_creature_id = 0;
		// THE frame's pick (see cursor_pick above). Resolved once per simulation step by update_cursor_pick,
		// then read - never recomputed - by the nameplate, the cursor frame and the held-action resolve.
		cursor_pick m_cursor_pick;
		// The frame's self verdict for the same point, resolved beside the pick.
		self_pick m_cursor_self;
		// The click-to-use object under the cursor (0 = none), resolved beside the pick; the hover cursor reads it.
		std::uint32_t m_cursor_object_id = 0;
		// floating combat damage numbers: each rises from a foot world position and fades over its lifetime.
		// The font (decorative script face vs default bold TTF) is the live graphics setting, read each draw.
		struct damage_number
		{
			int amount = 0;
			double world_x = 0.0; // foot anchor in world pixels, fixed at spawn (the number rises from here)
			double world_y = 0.0;
			double age_seconds = 0.0;
			bool is_heal = false; // a heal (HP gain) draws green "+N" instead of the damage "-N pts"
			// Whether a spell made this readout (spell_id != 0); never the element, since 0 is Magic (4.73b).
			bool from_spell = false;
			// The spell's element, which tints the FIGURE when from_spell (ui_colors::element_color): a Blizzard
			// reads as ice rather than as the melee ochre. Unread otherwise - and unread for a label.
			hb::shared::game::damage_element element = hb::shared::game::damage_element::magic;
			// Drawn instead of the number ("Resisted" / "Immune"), always in the neutral ink (spells.md 4.75).
			std::string label;
			// The target, column start and height, fixed at spawn; the live extent the next slot search tests.
			std::uint32_t anchor_id = 0;
			float stack_offset = 0.0f;
			float height = 0.0f;
			// The column and its centre-to-centre side offset, fixed at spawn; a world distance.
			readout_column column = readout_column::centre;
			float side_offset = 0.0f;
			// A splash figure is drawn in a smaller face (damage_number_splash_scale). Carried rather than
			// re-derived from the column so the style helper is asked the same question at spawn and at draw.
			bool splash = false;
			// A progress gain of the local player (health is also is_heal); none for damage and spell words.
			readout_pool pool = readout_pool::none;
			// The amount the progress readout's face and size were chosen from, fixed at spawn (a merge grows
			// `amount` but never changes the style).
			int style_amount = 0;
			// The "Evade" word: at most one is live per target (spawn_evade_word).
			bool evade = false;
		};
		std::vector<damage_number> m_damage_numbers;

		// (combat stance lives on the player entity: m_player.is_combat_stance() / set_combat_stance(), so the
		// stance-aware walk/rest/swing pose comes straight from the shared player model. Toggled with Tab.)

		// Click-to-attack queue: fired once the player is settled, in reach and not mid-swing. 0 = none.
		std::uint32_t m_pending_attack_id = 0;
		std::uint8_t m_pending_attack_type = 0;

		// Hold-to-attack target while the left button stays down; cleared on release.
		std::uint32_t m_attack_target_id = 0;
		std::uint8_t m_attack_target_type = 0;

		// The swing busy window: the animation plus a recovery hold. 0 = free to act.
		double m_swing_busy_seconds = 0.0;
		// hit-flinch: while > 0 the player is staggered by a hit - the hit animation plays and movement is
		// blocked (the server also rejects moves). Attacks are blocked via m_swing_busy_seconds (set alongside).
		double m_player_flinch_seconds = 0.0;
		// A local-only cast's hold: the caster stands still until it counts down. 0 = free to move.
		double m_cast_lock_seconds = 0.0;

		// --- movement input rules (HB-0354, user rules 2026-10-05) ---
		// After a swing or a cast ends (resolved, or cancelled by any means) movement waits
		// game::post_action_move_hold_seconds (shared/game/entity_action.h, the server's too); a button held through it
		// then moves the player with no second click.
		// consecutive staggered / action_recovery move rejects that re-path before the walk is given up (a refusal
		// cannot loop)
		static constexpr int max_timed_reject_retries = 3;
		// what stops a move order or a step right now, in priority order; none = free to move
		enum class move_gate : std::uint8_t
		{
			none,
			cast,         // armed, winding up, or the aim is on the wire
			swing,        // a swing animation is playing
			hit_reaction, // the server's stagger or the visual hit flinch
			hold,         // game::post_action_move_hold_seconds after a swing or a cast
		};
		[[nodiscard]] move_gate movement_gate() const;
		[[nodiscard]] bool swing_playing() const;
		[[nodiscard]] bool cast_in_progress() const { return has_cancellable_cast() || m_cast_lock_seconds > 0.0; }
		// a surviving harmful hit on the local player: the server refuses steps for action_duration(hit) from it
		void note_local_stagger();
		// ages the hold and the stagger, and starts the hold on the falling edge of a swing or a cast
		void update_move_hold(double step_seconds);
		// the server's stagger window, timed from the hit packet (the visual flinch starts later, at the impact)
		double m_server_stagger_seconds = 0.0;
		double m_move_hold_seconds = 0.0;
		move_gate m_last_action_gate = move_gate::none; // swing or cast on the previous update, for the edge
		int m_timed_reject_retries = 0;
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] static std::string_view move_gate_name(move_gate gate);
		[[nodiscard]] double move_gate_remaining_seconds(move_gate gate) const;
		// an ignored move order: state.player move_gated {reason, remaining_ms, source}
		void journal_move_gated(move_gate gate, std::string_view source) const;
#endif
		// --- the wind-up (the server's, and the only one there is) ---
		// The hb_world spell id behind the armed display id (0 = a local-only arm; nothing is sent).
		std::uint16_t m_cast_spell_row_id = 0;
		// Where the armed spell is in the two-step cast (spells.md 4.32); `released` swallows clicks until
		// the server answers, since it drops a second release.
		enum class spell_arm_state : std::uint8_t
		{
			none,     // nothing armed
			armed,    // the arm request is out (or the arm is local-only): the next world click carries the aim
			released, // the aim is on the wire: waiting for spell_cast_resolved or a refusal
		};
		// An aim refusal walks released back to armed rather than clearing it.
		spell_arm_state m_cast_arm = spell_arm_state::none;
		// A cancel we asked for is coming back (spells.md 4.35), so it must not clear a re-arm; fails safe.
		bool m_cast_cancel_echo_pending = false;
		// The armed cast's spell_cast_begin has arrived (so a finished wind-up is told from one not yet begun).
		bool m_cast_begun = false;
		// When the last spell_arm_request went out; a silent server refusal never answers, so the gate lapses.
		std::chrono::steady_clock::time_point m_cast_arm_sent_at{};
		// How long an arm may await spell_cast_begin before the gate reopens (network round trip plus slack).
		static constexpr double cast_arm_answer_seconds = 1.5;
		// The arm waits for the current step to land, so a cast starts on an exact tile (HB-0447).
		bool m_cast_arm_deferred = false;
		// A world press made while the aim was closed, still held: it aims when the wind-up ends (HB-0447).
		bool m_cast_aim_held = false;
		// The wind-up's output, held by handle so it ends with the wind-up (IS-0011).
		effect_handle m_charge_effect = invalid_effect_handle;
		voice_handle m_charge_voice = invalid_voice_handle;
		// Our caster's one wind-up (spell_cast_begin -> resolved); the server roots the caster. > 0 = winding up.
		double m_server_cast_seconds = 0.0;
		// Dead: awaiting a revive; immovable until revived or warped home.
		bool m_player_dead = false;
		// HB-0591: the stance asked for and not yet answered. Tab flips from it while pending; the server's
		// matching status clears it, and a refusal (silent) lets it lapse back to the server's truth.
		struct stance_request_state
		{
			bool pending = false;
			bool combat = false;
			std::chrono::steady_clock::time_point lapses{};
		};
		stance_request_state m_stance_request{};

		// Dash afterimage trail: captured poses drawn additively; collapses once the lunge ends.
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

		// The critical's reach in tiles, from world_rules.
		int m_crit_attack_range = placeholder_crit_attack_range;
		// One melee swing in seconds, from world_rules (a world-wide rule: every player swings at it); 0 until the
		// first push, which leaves the default animation timing in place.
		double m_attack_swing_seconds = 0.0;
		// HB-0775: how much slower a melee swing is at its weapon's equip minimum, whole percent (world_rules)
		int m_full_swing_slowest_pct = hb::shared::game::full_swing_slowest_pct_default;
		// HB-0775: the local player's current swing's slow percent, set as each swing is predicted
		int m_own_swing_slow_pct = 0;
		// HB-0840: the shortest full swing or shot Agile reaches, ms (world_rules; 0 before it: no floor)
		int m_attack_swing_floor_ms = 0;
		int m_weapon_poison_tick_ms = 0; // HB-0840: world_rules' poison tick, which the tooltip names; 0 = not sent
		// HB-0840: the local player's current swing's haste percent and its full hasted swing, set as each is predicted
		int m_own_swing_haste_pct = 0;
		double m_own_swing_seconds = 0.0;
		// A bow shot's farthest straight-line reach in tiles, from world_rules; the 12x9 view box bounds it anyway.
		int m_ranged_max_range_tiles = hb::shared::game::attack_reach_tiles;
		// World rule (HB-0568): when set, no spell's INT requirement gates learning or casting.
		bool m_spell_int_requirement_ignored = false;

		// One bow shot (HB-0375): the draw plays, the arrow leaves at the shot's release point and flies straight to its
		// target, and the server's ranged_impact (applied at its estimated landing) shows no earlier than the arrow lands.
		struct arrow_shot
		{
			std::uint32_t attacker_id = 0;
			std::uint32_t target_id = 0;
			std::uint8_t attack_type = 0; // a critical shot adds its voice and static
			double release_seconds = 0.0; // until the shot animation's release point
			bool released = false;
			// in flight: the ground points under each end (the depth tile), each end's height above its ground point
			// (screen-up < 0), the one turn for the whole flight, and the flight's clock
			world_point from_ground{};
			world_point to_ground{};
			double from_lift = 0.0;
			double to_lift = 0.0;
			double angle_degrees = 0.0;  // clockwise from east, the way the art's head points
			double flight_seconds = 0.0; // 0 = nothing drawn (an end was not streamed to us)
			double elapsed = 0.0;
			voice_handle flight_voice = invalid_voice_handle; // the flight sound, moved with the arrow
			bool flight_sound_tried = false; // started once, the first frame the arrow is within its reach
			// a ranged_impact that beat the arrow, held for its landing
			bool impact_received = false;
			std::uint8_t hit = 0; // attack_hit_*
			std::int32_t damage = 0;
			bool killed = false;
		};
		std::vector<arrow_shot> m_arrow_shots;
		// Where a flying arrow is now: the ground point under it (its depth tile) and the lifted point it draws at.
		struct arrow_point
		{
			world_point ground{};
			world_point air{};
		};
		[[nodiscard]] static arrow_point arrow_position(const arrow_shot& shot);
		// A shot the local player predicted on the click, counting down to its release on the player's own clock;
		// the server's attack_event takes the oldest for its target, so a late answer never reads the next draw.
		struct predicted_shot
		{
			std::uint32_t target_id = 0;
			double release_in_seconds = 0.0;
		};
		std::deque<predicted_shot> m_predicted_shots;
		// the arrow's art, sharp-enabled; loaded on the first draw, null when the sheet is missing
		std::unique_ptr<sprite> m_arrow_sprite;
		// HB-0479: the gm_tag art (world overlay + chat tag), loaded on the first draw; our own GM mode, set by
		// entity_gm_mode_changed naming our id
		gm_tag_art m_gm_tag{gm_tag_art::gm_tag_path};
		gm_tag_art m_bot_tag{gm_tag_art::bot_tag_path}; // HB-0723: the bot's tag, same overlay and chat lead
#ifdef DEF_CLAUDE_TESTING
		bool m_staff_tags_hidden = false; // HB-0871: bridge set_staff_tags - the world gm_tag / bot_tag overlay is skipped
#endif
		bool m_self_gm_mode = false;                    // GM only: a bot is not a GM
		std::uint8_t m_self_tag = hb::shared::net::gm_mode_none; // our own tag value (GM or bot)
		// The same sheet as a plain texture, for the shadow's turned quad (a sprite keeps its sheet private)
		std::unique_ptr<texture> m_arrow_shadow_sheet;
		bool m_arrow_sprite_tried = false;
		int m_arrow_drawn_height = 1; // the art's height at arrow_drawn_length_pixels, measured at load
		// An attack_event delivered by arrow: the shooter draws (started by the caller) and the arrow is queued.
		// It carries no hit - that is ranged_impact's. No ammunition tells the local shooter so; nothing flies.
		void begin_arrow_shot(const hb::shared::net::attack_event& event, const hb::shared::game::entity* attacker);
		// Counts each shot to its release, flies it, and lands it (showing a held impact).
		void update_arrow_shots(double step_seconds);
		// The bow is loosed `overshoot_seconds` into this `step_seconds` frame: the release sounds, and a straight
		// flight to where the target stands now, its clock (and a critical's riding static) already that far in.
		void release_arrow(arrow_shot& shot, double overshoot_seconds, double step_seconds);
		// Starts a flying arrow's flight sound the first frame the arrow is within its reach of the listener, so an
		// arrow shot from afar still whistles in, louder as it closes (user, 2026-10-07); one try per arrow.
		void start_flight_sound_in_reach(arrow_shot& shot);
		// The server applied a shot's hit: shown now if its arrow has landed (or none is drawn), else held for it.
		void handle_ranged_impact(const hb::shared::net::ranged_impact& impact);
		// A shot's hit, shown: impact sound and pain, the damage number and flinch, the evade word, a death.
		void show_arrow_hit(std::uint32_t attacker_id, std::uint32_t target_id, std::uint8_t hit, std::int32_t damage,
		                    bool killed);
		// One arrow in the air at its depth slot: resampled sharp to its drawn length, turned to its path.
		void draw_arrow_shot(renderer& target, const arrow_shot& shot);
		// The arrow's shadow: its silhouette lying on the ground, displaced by its height along the claiming
		// light's projection like any raised caster, and turned to the shadow's own track (HB-0397).
		void draw_arrow_shadow(renderer& target, const arrow_shot& shot, const shadow_projection& projection);
		// Loads the arrow art on first use; false when the sheet is missing.
		bool ensure_arrow_sprite();
		void load_arrow_sprite();
		// Seconds until a shot reaches its release point: the local player's from its predicted shot (0 if none),
		// a remote shooter's from its own animation; 0 once past it or when not shooting.
		[[nodiscard]] double arrow_release_delay(const hb::shared::net::attack_event& event,
		                                         const hb::shared::game::entity& shooter);
		// The release point of a shot the shooter has just started, on its own animation clock.
		[[nodiscard]] static double own_release_seconds(const hb::shared::game::entity& shooter);
		// HB-0861: the swing's wielded display may carry an effect (Storm Bringer's tornado), spawned at the swinger
		// and glides toward the blow's target tile when there is one (the 1999 StormBlade travelled the same way).
		// Combat swings only; the effect is queued to start `impact_seconds` from now (the strike frame), hit or miss.
		void play_weapon_swing_effect(const hb::shared::game::entity* attacker, const remote_entity* attacker_remote,
		                              const hb::shared::game::entity* target, bool combat_swing,
		                              double impact_seconds);
		struct pending_swing_effect
		{
			std::string effect;            // the effects.json id
			double from_x = 0.0;           // the swinger's tile centre, world px
			double from_y = 0.0;
			bool has_target = false;       // a target tile to glide to
			double to_x = 0.0;
			double to_y = 0.0;
			double remaining_seconds = 0.0; // until the strike frame
		};
		std::vector<pending_swing_effect> m_pending_swing_effects;
		// Counts the queued swing effects down and starts each at its strike frame.
		void update_pending_swing_effects(double step_seconds);
		// A melee blow at its attack_event: the swing sound and critical static; a pending swing (HB-0637) stops there,
		// an immediate one also applies its harm at the impact.
		void resolve_melee_event(const hb::shared::net::attack_event& event, hb::shared::game::entity* attacker,
		                         hb::shared::game::entity* target, remote_entity* attacker_remote,
		                         remote_entity* target_remote);
		// A blow's harm on `target` (null: absent), `impact_seconds` from now: stagger, number or evade word, death.
		void apply_melee_harm(const hb::shared::net::swing_resolution& harm, const hb::shared::game::entity* target,
		                      double impact_seconds);
		// HB-0637: a swing_resolutions bundle, each entry's harm applied at arrival; cancelled ones show nothing.
		void apply_swing_resolutions(const hb::shared::net::message& incoming);
		// A killing blow lands on `target_id`: the dying pose and cry, or the local revive flow.
		void apply_attack_kill(std::uint32_t target_id);
#ifdef DEF_CLAUDE_TESTING
		// Agent journal: an arrow's release or landing with its timing, so a test can check the hit waits for it.
		void journal_arrow(const arrow_shot& shot, std::string_view event_name);
#endif

		// What an evaded blow was: attack_event hit attack_hit_evaded, or spell_hit result evaded.
		enum class evade_source : std::uint8_t
		{
			none,
			melee,
			spell
		};
		// Impact-synced numbers: shown when the strike lands; the queue also carries the flinch for bystanders.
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
			// From a spell (spell_id != 0) and nothing else; a status tick rides spell_id 0.
			bool from_spell = false;
			// That spell's element, read only when from_spell.
			hb::shared::game::damage_element element = hb::shared::game::damage_element::magic;
			// spell_hit.splash, carried through the impact queue.
			bool splash = false;
			// A damaging spell the target survives: the recoil also sounds (restart_recoil_sounds).
			bool hit_sounds = false;
			// Text shown INSTEAD of a number - a resist and an immunity have no number to show, and showing
			// nothing at all is exactly the silence spell_hit_result exists to end. Empty = draw the number.
			std::string label;
			// The cast this impact came from (0 = melee), so a resolve in the same pump can place it on its beat.
			std::uint32_t cast_id = 0;
			// Set when the target evaded the blow: the label is the evade word (gated like a number).
			evade_source evade = evade_source::none;
			// HB-0645: the target is a streamed map object (a resource node): the number rises off its art, no flinch
			bool on_object = false;
			// An arrow's strike already sounded: the target's voice follows its flinch by one recoil frame, so the
			// two never land together and bury the strike (1999 spaced them a frame apart).
			bool voice_after_flinch = false;
		};
		std::vector<pending_impact> m_pending_impacts;
		// HB-0645: an impact on a resource node: its number off the art's top, centred on the anchor tile, and its flash
		void land_object_impact(const pending_impact& impact);
		// A resist or an immunity reads out as a word and does not stagger (spells.md 4.75).
		static void mark_spell_word(pending_impact& impact, std::string_view line_id, bool local_is_involved);
		// Whether a blow's readout (number or word) is ours to see: the local player, or a creature the local player
		// summoned, dealt or took it (HB-0401).
		[[nodiscard]] bool readout_is_local(std::uint32_t source_id, std::uint32_t target_id) const;
		// Whether this object is the local player or one of the local player's summons.
		[[nodiscard]] bool is_local_side(std::uint32_t object_id) const;
		// An evaded blow: the evade word, shown only when readout_is_local (HB-0401); no flinch, no hit sounds.
		static void mark_evaded(pending_impact& impact, evade_source source, bool local_is_involved);
		// HB-0770: queues a word (miss / blocked) over `target_id` at the impact; no flinch, no hit sounds.
		void queue_combat_word(std::uint32_t target_id, std::string_view line_id, double impact_seconds, bool shown);
		// Draws the evade word over the target unless one is already live there (a status tick evades per tick).
		void spawn_evade_word(const pending_impact& impact, double foot_world_x, double readout_world_y);
		// A landed payload: damage or healing, and whether it staggers and sounds its recoil.
		void mark_spell_landed(pending_impact& impact, const hb::shared::net::spell_hit& hit,
		                       bool local_is_involved) const;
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
		// Spells - the wire side (.claude/design/plans/partial/spells.md, protocol.h 0x00BA-0x00BF)
		//=========================================================================
		// Every learned spell by hb_world id, additive and never revoked (4.17); castability is derived.
		std::unordered_set<std::uint16_t> m_learned_spells;
		// Spells granted by worn gear (spell_grants 0x0221, HB-0643): the complete set per message, kept apart from the
		// learned set so a revoke never touches a learned spell. The book shows the union.
		std::unordered_set<std::uint16_t> m_granted_spells;
		// Learned or granted right now: whether the character may cast it.
		[[nodiscard]] bool knows_spell(std::uint16_t spell_id) const
		{
			return m_learned_spells.contains(spell_id) || m_granted_spells.contains(spell_id);
		}
		// Replace the granted set; a spell no longer known drops its arm (the server cancels an in-flight cast).
		void apply_spell_grants(const hb::shared::net::spell_grants& grants);
		// spell_forgotten (HB-0732, a list since HB-0733): drops each book entry and any spell slot bound to it; one
		// slot save and one dirty mark per message; no text.
		void apply_spell_forgotten(const std::vector<std::uint16_t>& spell_ids);
		// The character's masteries (character_masteries, HB-0489), complete per message; an id absent is 0. The
		// revision bumps on each arrival so the Skills window rebuilds only then.
		std::vector<hb::shared::net::character_mastery_entry> m_character_masteries;
		std::uint64_t m_character_masteries_revision = 0;
		bool m_character_masteries_known = false; // the first snapshot (the entry burst) is never announced as gains
		// HB-0503: a mastery the new snapshot holds higher than the last one gets the skill-up sound and a feed line
		void announce_mastery_gains(const std::vector<hb::shared::net::character_mastery_entry>& before,
		                            const std::vector<hb::shared::net::character_mastery_entry>& after);
		// --- professions (HB-0645) ---
		// The learned professions (profession_skills), complete per message; an absent id is not learned. The
		// revision bumps on each arrival so the Professions tab rebuilds only then.
		std::vector<hb::shared::net::profession_skill_entry> m_profession_skills;
		std::uint64_t m_profession_skills_revision = 0;
		bool m_profession_skills_known = false; // the entry snapshot is never announced as gains
		[[nodiscard]] const hb::shared::net::profession_skill_entry* profession_entry(std::uint16_t profession_id) const;
		[[nodiscard]] bool profession_learned(std::uint16_t profession_id) const
		{
			return profession_entry(profession_id) != nullptr;
		}
		void apply_profession_skills(hb::shared::net::profession_skills skills);
		// a profession the new snapshot holds higher than the last one gets the skill-up sound and a feed line
		void announce_profession_gains(const std::vector<hb::shared::net::profession_skill_entry>& before,
		                               const std::vector<hb::shared::net::profession_skill_entry>& after);
		void handle_profession_learn_result(const hb::shared::net::message& incoming);
		void handle_profession_unlearn_result(const hb::shared::net::message& incoming);
		// the trainer offering's confirm (it names the cost), then profession_learn_request
		void ask_profession_learn(std::uint32_t npc_ucid, std::uint32_t offering_id);
		void on_profession_learn_confirm(bool confirmed);
		// the Professions tab's Unlearn: a confirm (the skill is lost), then profession_unlearn_request
		void ask_profession_unlearn(std::uint16_t profession_id);
		void on_profession_unlearn_confirm(bool confirmed);
		std::uint32_t m_profession_learn_npc_ucid = 0; // the trainer the open learn confirm asks about (0 = none)
		std::uint16_t m_profession_learn_id = 0;
		std::uint16_t m_profession_unlearn_id = 0;     // the profession the open unlearn confirm asks about
		// Our own spells' cooldowns, started where the server starts them (the cast's release, spell_cast_resolved).
		struct spell_cooldown
		{
			std::chrono::steady_clock::time_point ready_at{};
			double total_seconds = 0.0;
		};
		std::unordered_map<std::uint16_t, spell_cooldown> m_spell_cooldowns;
		// What is left of a spell's cooldown, 1 just cast down to 0 ready (0 for a spell with none): the book's shroud.
		[[nodiscard]] double spell_cooldown_fraction(std::uint16_t spell_id) const;
		// The book is minted by a factory when it opens, so it has to be told when its source changed: a
		// spell_learned arriving, or the spells cache being delivered. Set by either, consumed in update().
		bool m_spell_book_dirty = true;
		std::uint64_t m_spell_cache_generation = 0; // the cache stamp of the book's sources last built from
		// This refresh is because of a learn, so a studying book may auto-advance (magic-shop.md 5c.1).
		bool m_spell_study_advance_pending = false;

		// One resolved cast awaiting its hits, mapping each hit back onto the beat that anchored it.
		struct resolved_cast
		{
			std::uint32_t cast_id = 0;
			double age_seconds = 0.0; // retired once it outlives its own schedule (see spell_cast_memory_seconds)
			// (target id -> earliest beat offset naming it); an absent id lands at once.
			std::vector<std::pair<std::uint32_t, double>> anchors;
		};
		std::vector<resolved_cast> m_resolved_casts;
		// The local player's own status set, the twin of remote_entity::statuses. Same rule: the message is
		// the complete list, so this is replaced whole and never merged.
		std::vector<hb::shared::net::active_status_entry> m_player_statuses;
		// HB-0869: the own player's special-ability aura (net::special_ability_aura) and when it began
		std::uint8_t m_player_ability_aura = 0;
		std::array<ability_aura_sheet, 2> m_ability_aura_sheets{}; // attack, protect
		std::chrono::steady_clock::time_point m_player_ability_aura_since{};
		// the local body's own overlay fades (the treatment and the veil over it, spells.md 4.76) + status
		// revision - the fields remote_entity carries, for the one entity that is not in m_remote_entities
		status_overlay_fade m_player_status_fade;
		status_overlay_fade m_player_status_veil_fade;
#ifdef DEF_CLAUDE_TESTING
		// The held agent preview (never set in a release build); m_status_overlays never erases.
		const status_overlay* m_agent_preview_overlay = nullptr;
		// Which record that is, so the reply and the log can name it back. Held separately rather than
		// searched for, because the map is keyed by name and the value carries none.
		std::string m_agent_preview_status_name;
#endif
		std::uint32_t m_player_statuses_revision = 0;
#ifdef DEF_CLAUDE_TESTING
		// true once the entered world has drawn a frame: get_state's `spawned`
		bool m_agent_world_frame_drawn = false;
		// world_ready has been journalled: once per in-world screen, at the end of the first drawn world frame
		bool m_agent_world_ready_recorded = false;
		// the front answer for a window (minimap, big_map, modal or plain window)
		[[nodiscard]] static agent_front agent_front_of_window(const dialog& window);

		// One point in the bridge's two click spaces: UI-logical, and the OUTPUT pixel (a screenshot pixel, the
		// bridge's space:"window") that output_to_logical maps onto it.
		struct agent_click_point
		{
			int logical_x = 0;
			int logical_y = 0;
			int window_x = 0;
			int window_y = 0;
		};
		// An entity's click point as a click really resolves it, or why there is none.
		struct agent_entity_aim
		{
			bool found = false;
			agent_click_point point;  // the verified point, else the nearest-to-centre candidate tried
			std::string blocked_by;   // off_screen, no_art, self, entity:<id>, or the owner a front surface names
		};
		// How many aim candidates an entity is tried at, spread from the silhouette's middle outward.
		static constexpr std::size_t agent_aim_tries = 16;

		// A world-VIEW pixel (the zoomed world the entities draw in) in the click spaces: pick_at's mapping undone.
		[[nodiscard]] agent_click_point agent_point_from_view(int view_x, int view_y) const;
		[[nodiscard]] bool agent_view_on_screen(int view_x, int view_y) const;
		// Tries the entity's solid pixels through the bridge's own path (output pixel -> logical -> pick_at).
		[[nodiscard]] agent_entity_aim agent_aim_at(std::uint32_t object_id, const remote_entity& remote);
		// The entity kind a remote reports as (entity_kind): player, npc or creature.
		[[nodiscard]] std::string_view agent_entity_kind(const remote_entity& remote) const;
		// What a left click on a picked entity does: attack, talk, else what the ground click falls through to.
		[[nodiscard]] std::string_view agent_click_action(const cursor_pick& hit, int logical_x, int logical_y);
		// pointer_on_self's sprite box (one tile wide, 52 px up), corner to corner in the click spaces.
		void agent_self_box(agent_click_point& top_left, agent_click_point& bottom_right) const;
		[[nodiscard]] std::string agent_self_box_json() const;
		// get_state's armed_spell: {id, name, display_id, state} for the armed spell, or null when none is armed
		[[nodiscard]] std::string agent_armed_spell_json() const;

		// The world commands, each answering a JSON object.
		[[nodiscard]] std::string agent_entities(const agent_world_request& request);
		[[nodiscard]] std::string agent_tile_to_screen(int tile_x, int tile_y);
		[[nodiscard]] bool agent_walk_to(int tile_x, int tile_y, std::string& reply_json, std::string& error);
		[[nodiscard]] std::string agent_set_time_of_day(std::optional<double> time01);
		// light_clock (HB-0720): pins the fixture lights' clock (flicker, sway, light frame) for a pixel compare, or
		// follows the ambient clock again on nullopt. The art's own animation keeps running.
		[[nodiscard]] std::string agent_light_clock(std::optional<double> seconds);
		// inject_message: queues the bridge-built server messages for the next pump, which dispatches them exactly
		// as if the world socket had read them (HB-0395 - nothing in play sends a script's lines yet).
		[[nodiscard]] std::string agent_inject_messages(const agent_world_request& request);
		// path_bench (HB-0398): the live map as a fixture, timed under every pathfinder candidate; saved when asked.
		[[nodiscard]] bool agent_path_bench(const agent_world_request& request, std::string& reply_json,
		                                    std::string& error);
		// The map, its teleports and its occupants as the planner sees them now, with the bench's requests from here.
		[[nodiscard]] hb::shared::game::path_fixture agent_path_fixture();
		// press_bench (HB-0748): every creature's last death frame, 8 directions, pressed into the grass by the transform
		// and by the old brute force, timed and compared; or, with live_path, which of the two the world uses now.
		[[nodiscard]] bool agent_press_bench(const agent_world_request& request, std::string& reply_json,
		                                     std::string& error);
		// press_bench live_path "old": corpses press with every death frame's shape, built by the brute force
		bool m_press_legacy = false;
		// hb_get_state's path: the Debug tab's picks and the last requests.
		[[nodiscard]] std::string agent_path_json() const;
		std::vector<hb::shared::net::message> m_agent_injected; // drained by poll_network, after the socket's own

		// WALK TRACKING (HB-0103): every move order journals walk_started, then exactly one walk_arrived or
		// walk_stopped on state.player. A re-path to the same goal is the same walk.
		struct agent_walk_track
		{
			bool active = false;
			hb::shared::game::tile_coord goal{};
			std::string map;            // the map the walk was ordered on
			std::string_view stop_hint; // why the path was cleared, set where it is; empty = inferred
		};
		// What issue_move_to made of the last order, for walk_to's reply.
		enum class agent_walk_outcome : std::uint8_t
		{
			none,    // an early return: dead, teleporting or casting
			started, // a path was adopted
			here,    // the goal is the player's own tile
			no_path, // no step leads any nearer
		};
		// The source a walk_started names: an ordinary order (a click, an approach) or the bridge's walk_to.
		static constexpr std::string_view agent_walk_source_order = "order";
		static constexpr std::string_view agent_walk_source_bridge = "walk_to";
		// Called where issue_move_to adopts a path: opens the walk, or continues it for the same goal.
		void agent_walk_ordered();
		// Remembers why the path was cleared, for the walk_stopped the watch then journals.
		void agent_walk_hint(std::string_view reason);
		// Journals the walk's end (`arrived` as walk_arrived, anything else as walk_stopped) and closes it.
		void agent_walk_end(std::string_view reason);
		// Per update: settles a walk whose path is spent and whose body has stopped.
		void agent_walk_watch();
		agent_walk_track m_agent_walk;
		agent_walk_outcome m_agent_walk_outcome = agent_walk_outcome::none;
		std::string_view m_agent_walk_source = agent_walk_source_order;
		// HB-0723: an MCP agent is connected (agent_attached); per poll_network the server is told to match
		void sync_agent_flags();
		bool m_agent_attached = false;
		std::uint8_t m_agent_flags_sent = 0; // the agent_flags last queued on this link (0 on a fresh one)
		bool m_agent_minimap_closed = false; // HB-0718: close_window's bridge-only minimap override; never saved
		bool m_agent_god = false;            // HB-0724: the game's god wish, copied in by agent_attached
		// set_time_of_day (HB-0319): the frozen sky t, or nullopt to follow the server's clock. Lighting only.
		std::optional<double> m_agent_sky_time_override;
		// light_clock (HB-0720): the pinned fixture-light clock, seconds; nullopt = the ambient-life clock.
		std::optional<double> m_light_clock_pin;
#endif
		// When the local player's last entity_status_effects arrived; every countdown is measured from it.
		std::chrono::steady_clock::time_point m_player_statuses_received_at{};
		// The icon row above the action bar, drawn from m_player_statuses. It lays out in HUD-LOCAL space and
		// the render maps it through the frame's own hud_transform, so it scales and re-centres with the bar.
		status_icon_bar m_status_icons{m_context};
		frame_manifest m_hud_bar_frames; // ui_hud_bar_00.json: the HP bar's fill names, read at entry
		// Which m_player_statuses_revision the row was last laid out from. The layout is a MEASURE pass over
		// the live set, so it runs when that set changes rather than every frame.
		std::uint32_t m_status_icons_revision = 0;
		// The hovered status slot this frame, shared by the hit test and the later tooltip draw.
		int m_status_icon_hover = -1;
		// HB-0423: the action-bar cell under the cursor this frame (-1 none), and the dwell its hint waits on
		int m_hud_action_hover = -1;
		hover_dwell m_hud_action_hint;
		// HB-0560: the stamina / hunger read-out under the cursor this frame (empty for none), drawn after the modals
		std::string m_hud_vital_hint;
		// the lang.json hint naming what each action-bar cell opens, indexed like the cells
		static constexpr std::array<std::string_view, hud_grid_cols * hud_grid_rows> hud_action_hint_ids{
			"world.tooltip.character_sheet", "world.tooltip.inventory", "world.tooltip.spell_book",
			"world.tooltip.skills",          "world.tooltip.chat_history", "world.tooltip.settings"};
		static_assert(hud_action_hint_ids.size() == static_cast<std::size_t>(hud_grid_cols * hud_grid_rows),
		              "one action-bar hint per grid cell");
	};

	// Templated, so it lives where every caller can instantiate it: the bodies (world draw) and the pets.
	template <typename draw_at_x>
	void in_game_screen::draw_body_in_bands(renderer& target, const band_sway& shape, int foot_x, int foot_y,
	                                        double body_height, double time, double phase, const draw_at_x& draw)
	{
		const int band_count =
			std::max(1, static_cast<int>(std::ceil(body_height / static_cast<double>(body_ripple_band_pixels))));
		const double art_top = static_cast<double>(foot_y) - body_height;
		for (int band = 0; band < band_count; ++band)
		{
			const int band_bottom = foot_y - band * body_ripple_band_pixels;
			const int band_top = band_bottom - body_ripple_band_pixels;
			const int clip_top = band == band_count - 1 ? band_top - body_ripple_clip_reach : band_top;
			const int clip_bottom = band == 0 ? band_bottom + body_ripple_clip_reach : band_bottom;
			const double band_center = (band_top + band_bottom) / 2.0;
			const int offset = static_cast<int>(
				std::lround(band_sway_offset(shape, band_center - art_top, body_height, time, phase)));
			target.push_clip(rect{foot_x - body_ripple_clip_reach, clip_top, 2 * body_ripple_clip_reach,
			                      clip_bottom - clip_top});
			draw(foot_x + offset);
			target.pop_clip();
		}
	}

	template <typename draw_at_x>
	void in_game_screen::draw_entity_rippled(renderer& target, const draw_item& item, int screen_x, int screen_y,
	                                         double extra_seconds, const draw_at_x& draw)
	{
		if (!m_context.graphics.invisibility_ripple || !item.status_veil_ripple.enabled())
		{
			draw(screen_x);
			return;
		}
		const band_sway ripple_shape{item.status_veil_ripple.pixels, body_ripple_pin_exponent,
		                             item.status_veil_ripple.speed, item.status_veil_ripple.waves};
		// measured off the current animation frame, as the statics are, with the same one-tile floor for art the hit
		// masks cannot resolve
		const double body_height = std::max(static_cast<double>(tile_pixels),
		                                    -static_cast<double>(m_hitmask.silhouette_top(*item.entity, !item.is_creature)));
		draw_body_in_bands(target, ripple_shape, screen_x, screen_y, body_height, m_ambient_life_seconds + extra_seconds,
		                   static_cast<double>(item.entity->id()) * body_ripple_phase_per_id, draw);
	}
} // namespace hb::client
