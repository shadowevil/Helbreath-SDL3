#pragma once

#include "client_session.h"
#include "events.h"
#include "font.h"
#include "renderer.h"
#include "sprite_collection.h"

#include "shared/util/claude_testing.h" // DEF_CLAUDE_TESTING must be defined consistently for the struct

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING (agent_widgets below)

#include <cstdint>
#include <filesystem>
#include <functional>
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
	struct game_settings;
	struct sound_settings;

	// Standard screen-fade timing (user rule, .claude/design/decisions.md): every screen fades
	// quickly in and out unless the screen overrides its own durations. 0.10 out + 0.10 in
	// = 0.20s per transition, tuned down from 0.25 to make map/menu transitions feel snappier.
	inline constexpr double standard_screen_fade_seconds = 0.10;

	// Fixed simulation tick the main loop runs at; rendering interpolates between ticks. Placeholder
	// cadence until the timing analysis pins the original's update rate (working/reference/analysis). One source of
	// truth shared by the loop (application.cpp) and the screens that sample sub-tick motion - a screen
	// turns the frame interpolation factor into seconds with interpolation_alpha * simulation_step_seconds.
	inline constexpr double simulation_hz = 60.0;
	inline constexpr double simulation_step_seconds = 1.0 / simulation_hz;

	// One phase of the loading-screen bulk asset load: a lang.json label id shown above the progress
	// bar while `run` (a blocking asset load) executes. The game builds the ordered list in
	// helbreath_game::initialize(); the loading screen runs it one phase per readable beat, stepping the
	// bar as each completes. This is why almost nothing loads before the splash - it all lives here.
	struct loading_stage
	{
		std::string_view label_id; // lang.json key, e.g. "loading.step_sprites"
		std::function<void()> run; // performs this phase's blocking load
	};

	// Everything a screen needs to live: shared assets plus the manager that owns it
	// (screens request their successor through the manager).
	struct screen_context
	{
		sprite_collection& ui_screens;
		sprite_collection& ui_widgets;
		sprite_collection& item_atlases; // item_atlases.pak (ground / pack / equip icon sheets) for item rendering
		// the shared static-map object art (objects.pak sprite sheets + their projected shadows), owned by the game
		// and PRELOADED once at the loading screen: objects.pak is one global, map-independent file, so entering a
		// map or teleporting never has to decode it. The in-world screen draws map objects through these.
		sprite_collection& object_sprites;
		shadow_caster& object_shadows;
		// the effect catalogue (data/effects.json) and the per-pixel LIGHTMAPS baked from every lit effect's
		// own pixels - owned by the game and loaded on the loading screen, for the same reason the object art
		// is: the bake scans every frame of every lit sheet and blurs it, which must run under the progress
		// bar and not on map entry (.claude/design/effects.md 10c).
		effect_player& effects;
		font& font_regular;
		font& font_bold;
		// The decorative title face (avqest), for panel and dialog titles and for NPC names. A TrueType face
		// baked per size like every other, so a title is crisp at any display scale - the sprite-font bank it
		// replaced was fixed pixel art. Use dialog_font_title inside a dialog, which bakes at dialog density.
		font& font_title;
		// The floating combat numbers' decorative face (black_chancery), pinned at screen density so the
		// numbers rasterize on the display's own pixel grid rather than magnifying with the world.
		font& font_damage;
		font& font_label; // the small (11px) face for kit button labels - loaded once, not per screen
		// The UI icon face (Material Icons Outlined), drawn by CODEPOINT via font::draw_icon - see
		// ui_icons.h. Only the codepoints ui_icons lists are baked.
		font& font_icon;
		// The COLOUR emoji face (Noto Color Emoji COLRv1, drawn by CODEPOINT via font::draw_emoji - see
		// emoji_store.h), pinned at SCREEN density and emoji_store::emoji_face_height. It went from lazy to
		// pinned when chat emoji shipped, exactly as the note here said it would: the chat surfaces draw it
		// every frame, and a full-colour atlas minted lazily is one an LRU eviction can take away underneath
		// a caller. The say bubbles draw through THIS binding directly (they sit outside every scale scope,
		// so screen density is their density); the scaled chat block asks the cache for its own size instead
		// and lands back here whenever the scale is 1.
		font& font_emoji;
		// The size cache the faces above (and the dialog_font_* set below) are bound to. Every accessor in
		// this struct is a PINNED entry in it, so nothing here changed - but a surface that needs a size no
		// pinned binding covers asks for it here instead of resampling one that is close, which is the
		// whole fault the dialog_font_* set was a hardcoded one-off answer to. Include font_cache.h and
		// call fonts.at(face, logical_height, draw_scale); do NOT store the reference it returns.
		font_cache& fonts;
		screen_manager& manager;
		// screens that own additional art (world art) load it themselves
		renderer& target;
		std::filesystem::path asset_root;
		// the mounted .hba asset set (data/*.hba): screens load their world art (tiles, minimap, map
		// objects) from here instead of the loose .pak tree. Owned by the game; see asset_archives.
		asset_archives& archives;
		// the signed-in account and its character list, shared across screens
		client_session& session;
		// the hash-validated cache of server-authored static content (localization + archetype presets), owned by
		// the game so it persists across screen transitions. Screens read localized text through
		// content.localization().resolve(key, raw) and drive the per-phase cache_sync handshakes through it.
		content_cache& content;
		// asks the application to shut down cleanly (main menu exit, fatal screens)
		std::function<void()> request_quit;
		// the shared character compositor: owned by the game so body/hair/underwear
		// paks load once per process, not once per screen transition
		entity_renderer& entities;
		// the shared CREATURE/NPC compositor (creature_renderer): resolves an entity's display_id to its
		// sprites/entities/<name>.pak and lazily caches the art. Like `entities`, owned by the game so the
		// paks load once. A screen draws remote creatures through this and players through `entities`.
		entity_renderer& creatures;
		// the entity registry (display_id -> art handle): a screen builds a remote creature with
		// make_entity(registry, display_id) so it gets the right shared subclass. Owned by the game.
		const hb::shared::game::entity_registry& entity_registry;
		// the live, mutable graphics settings (a screen may flip e.g. the camera zoom) and a callback that
		// persists them to client.json - the application owns the file path, so screens never touch file IO.
		graphics_settings& graphics;
		std::function<void()> persist_graphics_settings;
		// the live, mutable gameplay/UI settings (stat-bar display, FPS read-outs) + a callback that persists
		// them to client.json's "game" section, mirroring graphics above.
		game_settings& game;
		std::function<void()> persist_game_settings;
		// re-applies the live display settings (window size / mode) from `graphics` to the actual window - the
		// application owns the window, so a screen requests a resolution change through here. May be empty.
		std::function<void()> apply_display_settings;
		// crisp-at-UI-scale dialog fonts: the same faces as font_regular/bold/label, baked at the dialog UI
		// scale's density so dialog text renders sharp when the dialog windows scale down (rather than a
		// downscaled copy of the full-size atlas). Used by the dialog system only - the rest of the UI uses the
		// fonts above. Logical metrics match the originals, so dialog layout is unchanged; only sharpness differs.
		// These are pinned font_cache entries at dialog density, so `fonts` re-bakes them IN PLACE when the
		// UI scale moves and these references stay valid.
		font& dialog_font_regular;
		font& dialog_font_bold;
		font& dialog_font_label;
		font& dialog_font_icon;
		font& dialog_font_title;
		// re-targets the dialog-density bindings above to a new UI scale; the settings dialog calls this when
		// ui_scale changes. May be empty (tests / non-game contexts).
		std::function<void()> apply_ui_scale;
		// the sound engine (channel mixer + OGG playback), owned by the game: screens trigger one-shots,
		// loops, and music through it (ctx.audio.play("id") / play_loop / play_music). Safe everywhere -
		// unknown ids and a device-less machine are silent no-ops.
		sound_manager& audio;
		// the live, mutable audio mixer settings (master + per-channel volumes/mutes) + the persist/apply
		// pair mirroring the graphics/game callbacks: persist saves to client.json's "audio" section (the
		// application owns the path); apply pushes the values into the sound engine live.
		sound_settings& sound;
		std::function<void()> persist_sound_settings;
		std::function<void()> apply_audio_settings;
		// the ordered bulk-load phases the loading screen runs under its progress bar - built by the game in
		// initialize() once the asset holders exist. Splash/loading essentials load up front; everything else
		// (item catalog + atlases, static-map object art, data JSON, content cache, sound) loads here so it
		// happens under the bar, not against a blank window before the splash. Empty in contexts with no load.
		const std::vector<loading_stage>& loading_stages;
		// the cursor position the game already tracks for its cursor draw; screens
		// read it here instead of each mirroring mouse_move events
		int mouse_x = 320;
		int mouse_y = 240;
		// the local player's sex (0 male, 1 female), set by the in-world screen once the character is known; -1 =
		// unknown (menus / char select). The item tooltip uses it to flag a garment the player CANNOT wear (a sex
		// mismatch, e.g. a skirt on a male) by drawing its restriction line in red.
		int wearer_sex = -1;
		// current keyboard modifier state, refreshed each frame by helbreath_game from the window poll.
		// Screens read these for "held" inputs (e.g. hold-shift-to-run) that have no discrete key event.
		bool shift_down = false;
		bool ctrl_down = false;
		bool alt_down = false; // held Alt: the critical-attack modifier (Alt + click a target)
		// render-frame interpolation factor in [0,1): the fraction of a fixed sim step elapsed since the
		// last update, set each frame by helbreath_game::render. Screens use it to interpolate sub-tile
		// motion smoothly between sim steps (entity movement / camera). 0 until the world screen uses it.
		double interpolation_alpha = 0.0;
	};

	// Base class for one game screen (splash, loading, main menu, login, ...). One screen
	// per .h/.cpp pair. Construction is screen entry, destruction is screen exit - own
	// your resources via RAII members.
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

		// Serviced once per rendered frame (decoupled from the fixed update step) so a networked screen can
		// pump its socket at the full frame rate. Default no-op - only the in-world screen needs it.
		virtual void poll_network() {}

		// Standard quick fades by default; a screen that choreographs its own entrance or
		// exit (like the splash) overrides these to 0.
		[[nodiscard]] virtual double fade_in_duration() const
		{
			return standard_screen_fade_seconds;
		}

		[[nodiscard]] virtual double fade_out_duration() const
		{
			return standard_screen_fade_seconds;
		}

		// Interactive screens show the game cursor; passive ones (splash, loading)
		// override to false.
		[[nodiscard]] virtual bool shows_cursor() const
		{
			return true;
		}

		// Whether this screen's UI fills the window (true) or keeps the classic 640x480 (4:3) centred view
		// (false). The in-game screen fills it (HUD/minimap anchored to the window edges); menus and the
		// front-end keep the centred view. Drives the renderer's UI presentation (see set_ui_fill).
		[[nodiscard]] virtual bool fills_ui() const
		{
			return false;
		}

		// Which cursor sprite frame to draw (ui_widgets::cursor). The default pointer is frame 0; the in-world
		// screen overrides this to switch to the sword/friendly/actionable/hourglass frames per the hovered
		// target's relationship and the input-lock state (see .claude/design/combat_design.md section 7).
		[[nodiscard]] virtual int cursor_frame() const
		{
			return 0;
		}

		// Whether the current cursor frame should be anchored by its CENTRE on the mouse instead of its top-left.
		// The pointer's hotspot is its top-left tip; a multi-frame animation whose frames differ in size (the
		// grab hand) must centre-anchor so it does not jump between frames. Default: top-left (false).
		[[nodiscard]] virtual bool cursor_centered() const
		{
			return false;
		}

#ifdef DEF_CLAUDE_TESTING
		// Agent-bridge coordinate probe: given a LOGICAL point (already through window_to_logical), return a
		// JSON object describing what is under it. Screen-specific - the in-world screen reports the world tile,
		// any attackable creature, and HUD hit-tests - so the external harness can verify coordinate translation
		// and aim clicks without guessing. Default: nothing to report. Debug/testing builds only.
		[[nodiscard]] virtual std::string agent_probe(int logical_x, int logical_y)
		{
			static_cast<void>(logical_x);
			static_cast<void>(logical_y);
			return "{}";
		}

		// Agent-bridge identity: WHICH character this client is playing. get_state could name the active
		// SCREEN but never the player, so a multi-client run could not attribute a journal trail, a
		// screenshot or a failure to a character - and eight identically-bodied characters standing on one
		// tile are indistinguishable without it. Empty name / 0 id = this screen is not playing a character
		// (menus, character select). Debug/testing builds only.
		struct agent_identity
		{
			std::string character;       // the character name, as the world server knows it
			std::uint32_t object_id = 0; // the local player's world object id (0 before spawn)
		};

		[[nodiscard]] virtual agent_identity agent_local_identity() const
		{
			return {};
		}

		// Agent-bridge STATUS BODY-VISUAL PREVIEW (agent_bridge.h `preview_status` command): paint the body
		// treatment data/statuses.json authors for `internal_name` on to the local player, holding it until
		// an empty name releases it. A RENDER PREVIEW ONLY - it applies no status, sends nothing, and is
		// invisible to every other client (see game::agent_preview_status). Returns false when this screen
		// has no local body to paint, or when nothing is authored under that name. Debug/testing builds only.
		[[nodiscard]] virtual bool agent_preview_status(std::string_view internal_name)
		{
			static_cast<void>(internal_name);
			return false;
		}

		// Agent-bridge testing kill (agent_bridge.h kill_player command): ASK THE SERVER to kill this
		// character, so that anything gated on player death is reachable from a test at all. The screen
		// sends net::debug_kill_request and sets NOTHING locally - death comes back over the wire by the
		// same route a creature's lethal blow takes. Returns true when the request was sent; false when
		// this screen cannot send one (no world, no server connection). Debug/testing builds only.
		[[nodiscard]] virtual bool agent_debug_kill()
		{
			return false;
		}

		// Agent-bridge WIDGET DISCOVERY (agent_widget.h; agent_bridge.h `widgets` / `widget_click`): the
		// interactive controls this screen is showing right now, in LOGICAL coordinates - the same space a
		// click takes - so a test can name a button instead of remembering where it was drawn. A screen
		// reports the rects it ALREADY computes for its own hit-testing (login_screen::button_rect /
		// checkbox_rect is the shape); there is no registry to keep in step, which is the point.
		//
		// A screen that also owns dialogs (the in-world screen) puts THEIR widgets first, front to back, so
		// the list reads as "what a click would reach first". Default: nothing to report (splash, loading,
		// and the exit screen, which has no widget at all - any key or click quits it).
		[[nodiscard]] virtual std::vector<agent_widget> agent_widgets()
		{
			return {};
		}
#endif

	protected:
		screen_context& m_context;
	};

} // namespace hb::client
