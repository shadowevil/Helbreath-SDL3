#pragma once

#include "client_session.h"
#include "content_box.h" // kit_button_faces
#include "events.h"
#include "font.h"
#include "backdrop_flames.h"
#include "renderer.h"
#include "sprite_collection.h"

#include "shared/game/item_requirements.h" // requirement_stats: the wearer's full stats
#include "shared/util/claude_testing.h" // DEF_CLAUDE_TESTING must be defined consistently for the struct

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING (agent_widgets below)

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::game
{
	class entity_registry;
}

namespace hb::client
{

	class asset_archives;
	class entity_renderer;
	class font_cache;
	class screen_manager;
	class content_cache;
	class effect_player;
	class shadow_caster;
	class sound_manager;
	class sharp_resampler;
	struct game_settings;
	struct sound_settings;
	struct world_assets;

	// Standard screen fade (user rule, .claude/design/decisions.md): 0.10 out + 0.10 in, tuned down from 0.25.
	inline constexpr double standard_screen_fade_seconds = 0.10;

	// A waiting popup (busy, "waiting for", entering the world) shows no button until this has passed, then a Cancel
	// back to the screen the wait started from (user rule 2026-10-03, ui-kit.md sect. 14: "5 seconds is fine").
	inline constexpr double waiting_popup_cancel_delay_seconds = 5.0;

	// The fixed simulation tick; rendering interpolates between ticks (interpolation_alpha * step seconds).
	// A placeholder cadence until the timing analysis pins the original's rate.
	inline constexpr double simulation_hz = 60.0;
	inline constexpr double simulation_step_seconds = 1.0 / simulation_hz;

	// The cursor before the first motion event: the centre of the classic 640x480 view.
	inline constexpr int initial_mouse_x = 320;
	inline constexpr int initial_mouse_y = 240;
	inline constexpr int unknown_wearer_sex = -1; // menus and character select: no local character yet
	inline constexpr int unknown_wearer_faction = -1; // the same: no faction to judge an item against
	inline constexpr int unknown_wearer_stat = -1; // the same: no stats to judge a cast-on-attack spell's gate against
	// a mastery id the local player holds no entry for (screen_context::wearer_mastery_pct)
	inline constexpr int no_mastery_pct = -1;
	// one slot per possible mastery id: the id is a u8 on the wire
	inline constexpr std::size_t mastery_id_slots = 256;
	inline constexpr int pointer_cursor_frame = 0; // ui_widgets::cursor's default pointer

	// One phase of the loading screen's bulk asset load: a lang.json label shown over the progress bar
	// while `run` blocks. Built in helbreath_game::initialize(), which is why almost nothing loads before it.
	struct loading_stage
	{
		std::string_view label_id; // lang.json key, e.g. "loading.step_sprites"
		std::function<void()> run; // performs this phase's blocking load
	};

	// HB-0613/HB-0750: the wind trees' sprite group (screen_context::tree_sprites / tree_shadows): one folder per
	// tree, "<group>/<display_id>", holding its wind sheet (00) and its stump sheet (01)
	inline constexpr std::string_view tree_frames_group = "sprites/trees";
	// the static map object art's sprite group (screen_context::object_sprites / object_shadows): numbered sheets
	inline constexpr std::string_view object_frames_group = "sprites/objects";

	// Everything a screen needs to live: shared assets plus the manager that owns it
	// (screens request their successor through the manager).
	struct screen_context
	{
		sprite_collection& ui_screens;
		sprite_collection& ui_widgets;
		sprite_collection& item_atlases; // ground / inventory / equip (+ their tint masks) icon sheets
		// the static-map object art and its shadows, preloaded once: objects.pak is map-independent
		sprite_collection& object_sprites;
		shadow_caster& object_shadows;
		// HB-0613: the authored tree wind frames and their shadow masks, preloaded with the object art
		sprite_collection& tree_sprites;
		shadow_caster& tree_shadows;
		// the effect catalogue and its lightmap bake, loaded under the progress bar (effects.md 10c)
		effect_player& effects;

		// Pinned fonts at screen density; dialog_font_* below are the dialog-density twins.
		font& font_regular;
		font& font_bold;
		font& font_title;  // avqest: panel and dialog titles, NPC names
		font& font_combat;        // niramit_bold: floating combat text and the cast shout, at the big tier
		font& font_overlay_small; // gulim: the small combat tier
		// The general UI role (wine tahoma), screen density: the front-end screens draw these (font_overhaul 3a).
		font& font_general;
		font& font_general_bold;
		font& font_general_label; // the small face for kit button labels
		font& font_general_label_bold; // its bold twin: a popup's primary action label
		font& font_label;  // the small (11px) face for kit button labels
		font& font_icon;   // Material Icons, drawn by codepoint (ui_icons.h)
		// the colour emoji face, pinned because the chat surfaces draw it every frame (emoji_store.h)
		font& font_emoji;
		// For a size no pinned binding covers: fonts.at(face, height, scale), never storing the reference.
		font_cache& fonts;

		screen_manager& manager;
		renderer& target;
		std::filesystem::path asset_root;
		asset_archives& archives; // the mounted data/*.hba set screens load their world art from
		client_session& session;  // the signed-in account and its character list
		// server-authored static content (localization + archetype presets) and its cache_sync handshakes
		content_cache& content;
		std::function<void()> request_quit; // a clean shutdown (main menu exit, fatal screens)

		// Shared compositors, owned by the game so their paks load once: players, then creatures and NPCs.
		entity_renderer& entities;
		entity_renderer& creatures;
		// display_id -> art handle; a screen builds a remote creature with make_entity(registry, display_id)
		const hb::shared::game::entity_registry& entity_registry;

		// Live settings plus persist/apply callbacks: the application owns client.json and the window.
		graphics_settings& graphics;
		std::function<void()> persist_graphics_settings;
		game_settings& game;
		std::function<void()> persist_game_settings;
		std::function<void()> apply_display_settings; // may be empty

		// Dialog-density twins of the fonts above: sharp when the dialog windows scale, same logical metrics.
		font& dialog_font_regular;
		font& dialog_font_bold;
		font& dialog_font_label;
		font& dialog_font_label_bold; // the kit button label's bold twin: a popup's primary action label
		font& dialog_font_icon;
		font& dialog_font_title;
		std::function<void()> apply_ui_scale; // re-targets the dialog fonts; may be empty

		// The sound engine (unknown ids and a device-less machine are silent no-ops) and its mixer settings.
		sound_manager& audio;
		sound_settings& sound;
		std::function<void()> persist_sound_settings;
		std::function<void()> apply_audio_settings;

		// the ordered bulk-load phases the loading screen runs; empty in contexts with no load
		const std::vector<loading_stage>& loading_stages;

		// session-lived world state the in-world screen reuses across entries (world_assets.h)
		world_assets& world;

		// draws UI art pre-resampled to its exact pixel size (sharp_resampler.h); a UI sheet a screen loads itself
		// passes it to sprite_collection::load_sharp_group
		sharp_resampler& resampler;

		// the menu backdrops' torch / lantern layout, loaded once at startup (backdrop_flames.h)
		const backdrop_flames& backdrops;
#ifdef DEF_CLAUDE_TESTING
		// re-applies the Debug tab's item-upscaler pick (HB-0396); may be empty
		std::function<void()> apply_item_upscaler;
#endif

		// Per-frame input state the game keeps current.
		int mouse_x = initial_mouse_x;
		int mouse_y = initial_mouse_y;
		// the local player's sex (0 male, 1 female); the item tooltip reds a garment it cannot wear
		int wearer_sex = unknown_wearer_sex;
		// the local player's game::faction; the item tooltip reds a faction-locked item of the other side
		int wearer_faction = unknown_wearer_faction;
		// the local player is in GM mode, which wears any side's item, so no faction line reds (HB-0492)
		bool wearer_gm_mode = false;
		// the local player's INT, SPI and level; the item tooltip reds a cast-on-attack spell's unmet gate (HB-0642)
		int wearer_intelligence = unknown_wearer_stat;
		int wearer_spirit = unknown_wearer_stat;
		int wearer_level = unknown_wearer_stat;
		// HB-0775: the local player's FULL stats (base + gear + status) an item's Requires rows judge (empty = no
		// local character), and how much slower a swing is at a melee weapon's equip minimum (world_rules), which
		// dims the full-swing figure
		std::optional<hb::shared::game::requirement_stats> wearer_requirement_stats;
		int wearer_full_swing_slowest_pct = 0;
		// HB-0840: the world's poison tick (world_rules), which a poison tooltip line names; 0 = not sent
		int weapon_poison_tick_ms = 0;
		// world_rules waives the INT gate, so no INT line reds
		bool wearer_int_gate_waived = false;
		// the drawn cursor art's size in logical px (frame size times cursor_scale), measured each frame by the
		// cursor draw; a tooltip anchored at the cursor clears exactly this much (HB-0493)
		int cursor_art_width = 0;
		int cursor_art_height = 0;
		// the local player's percent in each mastery, indexed by masteries.id (no_mastery_pct where none is held)
		std::vector<int> wearer_mastery_pct;
		// the item ids the local player wears, so a set piece's tooltip counts the worn pieces (HB-0465)
		std::vector<int> worn_item_ids;
		// HB-0834: the recipe ids in the local player's private book, ascending; a recipe note's tooltip reads "Known"
		std::vector<std::uint32_t> known_recipe_ids;
		// HB-0844: Shift+click on a bag or worn copy offers its uiid to the open chat input; true = a link went in
		std::function<bool(std::uint32_t uiid)> insert_chat_item_link;
		bool shift_down = false;
		bool ctrl_down = false;
		bool alt_down = false; // held Alt: the critical-attack modifier (Alt + click a target)
		// the fraction of a fixed sim step elapsed since the last update, in [0,1), for sub-tile motion
		double interpolation_alpha = 0.0;

		// A popup's button label pair (draw_kit_button's role picks the face): the front-end screens' density...
		[[nodiscard]] kit_button_faces general_button_faces() const
		{
			return kit_button_faces{font_general_label, font_general_label_bold};
		}

		// ...and the dialog density the in-game windows draw at.
		[[nodiscard]] kit_button_faces dialog_button_faces() const
		{
			return kit_button_faces{dialog_font_label, dialog_font_label_bold};
		}
	};

	// Base class for one game screen (splash, loading, login, ...). Construction is screen entry and
	// destruction is exit, so resources live in RAII members.
	class screen
	{
	public:
		explicit screen(screen_context& context)
			: m_context(context)
		{
		}

		virtual ~screen() = default;

		screen(const screen&) = delete;
		screen& operator=(const screen&) = delete;

		virtual void handle_event(const event& incoming)
		{
			static_cast<void>(incoming);
		}

		virtual void update(double step_seconds) = 0;
		virtual void render(renderer& target) = 0;

		// Once per rendered frame, so a networked screen pumps its socket at the full frame rate.
		virtual void poll_network() {}

		// At application exit, before the socket layer shuts down: stop any network thread and close sockets.
		virtual void close_network() {}

		// A screen that choreographs its own entrance or exit (the splash) overrides these to 0.
		[[nodiscard]] virtual double fade_in_duration() const
		{
			return standard_screen_fade_seconds;
		}

		[[nodiscard]] virtual double fade_out_duration() const
		{
			return standard_screen_fade_seconds;
		}

		// Passive screens (splash, loading) override to false.
		[[nodiscard]] virtual bool shows_cursor() const
		{
			return true;
		}

		// Fill the window (the in-game HUD) or keep the classic centred 640x480 view (menus). See set_ui_fill.
		[[nodiscard]] virtual bool fills_ui() const
		{
			return false;
		}

		// The ui_widgets::cursor frame; the in-world screen picks by hovered target (combat_design.md 7).
		[[nodiscard]] virtual int cursor_frame() const
		{
			return pointer_cursor_frame;
		}

		// Anchor the cursor by its CENTRE, for an animation whose frames differ in size (the grab hand).
		[[nodiscard]] virtual bool cursor_centered() const
		{
			return false;
		}

#ifdef DEF_CLAUDE_TESTING
		// Agent-bridge probe: a JSON object describing what is under a LOGICAL point. Debug/testing only.
		[[nodiscard]] virtual std::string agent_probe(int logical_x, int logical_y)
		{
			static_cast<void>(logical_x);
			static_cast<void>(logical_y);
			constexpr std::string_view empty_json_object = "{}";
			return std::string(empty_json_object);
		}

		// Agent-bridge identity: which character this client plays, so a multi-client run can attribute
		// its evidence. Empty name / 0 id = no character (menus). Debug/testing only.
		struct agent_identity
		{
			std::string character;       // the character name, as the world server knows it
			std::uint32_t object_id = 0; // the local player's world object id (0 before spawn)
		};

		[[nodiscard]] virtual agent_identity agent_local_identity() const
		{
			return {};
		}

		// Agent-bridge status request: ASKS THE SERVER to apply a status (a cache internal name, or a numeric id) to
		// the player or a creature in view, and sets nothing locally. `detail` names what went out, or why not.
		[[nodiscard]] virtual bool agent_debug_status(std::string_view status, std::uint32_t duration_ms,
		                                              std::uint32_t target_object_id, std::string& detail)
		{
			static_cast<void>(status);
			static_cast<void>(duration_ms);
			static_cast<void>(target_object_id);
			detail = "this screen has no world to ask";
			return false;
		}

		// Agent-bridge status preview: paints `internal_name`'s body treatment on the local player until an
		// empty name - a render preview only, sending nothing. Debug/testing only.
		[[nodiscard]] virtual bool agent_preview_status(std::string_view internal_name)
		{
			static_cast<void>(internal_name);
			return false;
		}

		// Agent bridge (HB-0723): an MCP agent is (not) connected. Only the in-game screen cares.
		// `god` is the game's HB-0724 god wish; it travels with the attachment, so a new screen is handed it at once.
		virtual void agent_attached(bool attached, bool god)
		{
			static_cast<void>(attached);
			static_cast<void>(god);
		}

		// Whether exactly these agent_flags are queued on this screen's link (false on any other screen).
		[[nodiscard]] virtual bool agent_flags_in_sync(std::uint8_t wanted) const
		{
			static_cast<void>(wanted);
			return false;
		}

		// Agent-bridge kill: ASKS THE SERVER to kill this character and sets nothing locally. False when no
		// request could be sent. Debug/testing only.
		[[nodiscard]] virtual bool agent_debug_kill()
		{
			return false;
		}

		// Agent-bridge pivot reload: the object art's pivots moved, so anything measured from them is stale.
		virtual void agent_pivots_reloaded()
		{
		}

		// Agent-bridge state: extra get_state keys this screen owns, as a JSON object (the world adds map, sky
		// clock, spawned and open windows).
		[[nodiscard]] virtual std::string agent_state()
		{
			return "{}";
		}

		// Agent-bridge click routing: what a click at a LOGICAL point reaches first. A menu answers `screen`.
		[[nodiscard]] virtual agent_front agent_front_at(int logical_x, int logical_y)
		{
			static_cast<void>(logical_x);
			static_cast<void>(logical_y);
			agent_front front;
			front.kind = std::string(front_kind::screen);
			front.owner = "screen";
			return front;
		}

		// Agent-bridge widget discovery: the controls on screen now, in LOGICAL coordinates, from the rects
		// the screen already hit-tests; owned dialogs' widgets first, front to back.
		[[nodiscard]] virtual std::vector<agent_widget> agent_widgets()
		{
			return {};
		}

		// Agent-bridge world commands (agent_world_command): the reply as a JSON object, or false with `error`.
		[[nodiscard]] virtual bool agent_world(const agent_world_request& request, std::string& reply_json,
		                                       std::string& error)
		{
			static_cast<void>(request);
			static_cast<void>(reply_json);
			error = "this command needs the entered world";
			return false;
		}
#endif

	protected:
		screen_context& m_context;
	};

} // namespace hb::client
