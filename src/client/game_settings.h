#pragma once

#include "graphics_settings.h" // default_camera_zoom (the debug camera-zoom default)
#include "keybindings.h"       // the hotkeys, saved beside this section as client.json "hotkeys"

#include "shared/util/claude_testing.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>

namespace hb::client
{

	// How the HUD vital-bar value text reads when shown (the format dropdown beside the show-values toggle).
	enum class stat_value_format : std::uint8_t
	{
		numeric,     // "84"       - the current value alone
		current_max, // "84 / 120" - current over maximum
		percentage,  // "70%"      - current as a percent of maximum
	};

	// How the HUD experience-bar value text reads when shown (drawn centered over the exp bar).
	enum class exp_value_format : std::uint8_t
	{
		percentage,   // "42%"           - progress into the current level as a percent
		next_level,   // "31623"         - the experience the next level requires
		current_next, // "12345 / 31623" - current experience into the level over that requirement
	};

	// Which FPS read-out lines the on-screen counter shows: the eight combinations of the three independent
	// lines (current framerate / running average / 1% low), in the settings dropdown's order (None first).
	enum class fps_display : std::uint8_t
	{
		none,            // nothing shown
		fps,             // current
		fps_average,     // current + average
		fps_average_low, // current + average + 1% low
		fps_low,         // current + 1% low
		average_low,     // average + 1% low
		average,         // average
		low,             // 1% low
	};

	// Which of the three lines a given fps_display includes (so the counter does only the work it needs).
	[[nodiscard]] constexpr bool fps_shows_current(fps_display mode)
	{
		return mode == fps_display::fps || mode == fps_display::fps_average ||
		       mode == fps_display::fps_average_low || mode == fps_display::fps_low;
	}

	[[nodiscard]] constexpr bool fps_shows_average(fps_display mode)
	{
		return mode == fps_display::fps_average || mode == fps_display::fps_average_low ||
		       mode == fps_display::average_low || mode == fps_display::average;
	}

	[[nodiscard]] constexpr bool fps_shows_one_percent(fps_display mode)
	{
		return mode == fps_display::fps_average_low || mode == fps_display::fps_low ||
		       mode == fps_display::average_low || mode == fps_display::low;
	}

	// HB-0610: the player's chat font size, whole px either side of the chat face (chat_message_face.h), stored as
	// client.json game.chat_font_offset
	inline constexpr int chat_font_offset_min = -4;
	inline constexpr int chat_font_offset_max = 4;
	inline constexpr int chat_font_offset_default = 0;

	[[nodiscard]] constexpr int clamp_chat_font_offset(int offset)
	{
		return std::clamp(offset, chat_font_offset_min, chat_font_offset_max);
	}

	// minimap_zoom::mid as an int, so this struct does not pull in the minimap's renderer headers
	constexpr int default_minimap_zoom = 1;

#ifdef DEF_CLAUDE_TESTING
	// item_upscaler_choices' index of sharp_unsharp, the filter release builds ship, so this struct does not pull
	// in the resampler (helbreath_game asserts the two agree)
	constexpr int default_debug_item_upscaler = 2;
	// path_candidates' index of astar_hashed, the search release builds ship (the movement code asserts the two agree)
	constexpr int default_debug_pathfinder = 0;
	// noon: what the time-of-day slider shows before the world first mirrors the sky into it
	constexpr float default_debug_sky_time = 0.5f;
	// HB-0905: the Debug snow depth slider, the server's depth range in 5% steps
	constexpr float min_debug_snow_depth = 0.0f;
	constexpr float max_debug_snow_depth = 1.0f;
	constexpr float debug_snow_depth_step = 0.05f;
	// HB-0905: the Debug precipitation slider, the server's weather level range in 5% steps
	constexpr float min_debug_precipitation = 0.0f;
	constexpr float max_debug_precipitation = 1.0f;
	constexpr float debug_precipitation_step = 0.05f;
#endif

	// How the Alt key reveals ground-item name labels (the Settings Game-tab dropdown).
	enum class ground_names_mode : std::uint8_t
	{
		hold,   // labels show only while Alt is held
		toggle, // each Alt press flips the labels on/off
	};

	// Gameplay/UI preferences: the "game" section of client.json; a missing section means these defaults.
	struct game_settings
	{
		// HUD vital-bar value text: whether the HP/MP bars show their numeric value, and in which format.
		bool show_stat_values = false;
		stat_value_format stat_format = stat_value_format::numeric;
		// HUD experience-bar value text: whether the exp bar shows its value (centered), and in which format.
		bool show_exp_value = false;
		exp_value_format exp_format = exp_value_format::percentage;
		// FPS read-out: which of the three lines (current / average / 1% low) the on-screen counter shows.
		fps_display fps_readout = fps_display::none;
		// the corner minimap, shown when on AND the map has minimap data (Game tab, the Mini map hotkey)
		bool show_minimap = true;
		// how the Alt key reveals ground-item name labels (hold while pressed, or toggle on each press).
		ground_names_mode ground_names = ground_names_mode::hold;
		// confirm before dropping an item (saved as confirm_drop); the Gameplay "No drop warning" row shows its inverse
		bool warn_before_dropping = true;
		// "Skip this dialog" ticked on a shop sell confirm; saved as confirm_sell, its inverse, so both confirm keys
		// read the same way
		bool shop_skip_sell_confirm = false;
		// the chat log's resize grip; off locks the current size (plans/completed/chat_system.md)
		bool chat_resizable = true;
		// HB-0610: whole px added to the shared chat face, clamped to the range above on load and on use
		int chat_font_offset = chat_font_offset_default;
		// HB-0563: a status feed line when a friend comes online (saved as friend_online_notice)
		bool friend_online_notice = true;
		// the Home-key latch sparing allies and the caster from your area spells (spells.md 4.58; see
		// decisions/creatures-and-npcs/combat-ui-and-controls.md)
		bool safe_attack = false;
		// the run latch (the Toggle run hotkey and the Gameplay row): walk vs run when Run is not held; saved between sessions
		bool run_toggle = false;

		// study auto-advances to the next learnable circle when one runs out (plans/completed/magic-shop.md 5c.1)
		bool spell_study_auto_advance = true;

		// HB-0480: how long a status feed line stays before it fades out
		double status_feed_seconds = 4.0;

		// HB-0633: the hotkey table, saved as its own client.json section "hotkeys" (action name -> "ctrl+r")
		keybindings hotkeys;

		// --- dev-only view-state, never persisted: the Debug tab and the keys both drive these ---
		bool debug_perf = false;     // the on-screen performance overlay (draw cost + tile count)
		bool debug_grid = false;     // the tile-boundary lattice (key g)
		bool debug_path = false;     // the planned-path overlay (key p)
		bool debug_tints = false;    // teleport/object/non-walkable tile tints (key h)
		bool debug_object_ids = false; // a display-id label at each map object's art corner
		bool debug_object_editor = false; // pick an object to edit its shadow and its type's footprint (HB-0755)
		bool debug_teleport_editor = false; // left-click a tile to pick it and author client-side teleport overrides (HB-0753)
		bool debug_overview = false; // whole-map overview - every tile (key v)
		bool debug_free_cam = false; // detach the camera and pan it with the arrow keys (key c)
		float debug_camera_zoom = default_camera_zoom; // the camera zoom-out factor (key z)
		int debug_minimap_zoom = default_minimap_zoom; // minimap LOD mode (keys +/- and the wheel)
		// the in-world light diagnostics: the ray toward the sun, its ground marker, and the text read-out
		bool debug_light_overlay = false;
		// the depth stamp over the world (red = tile row, green = column)
		bool debug_depth_overlay = false;
		// A/B for depth-aware light, ANDed with renderer::depth_lit_available() (decisions/shadows/world-light.md)
		bool debug_depth_lit = true;
		// A/B for the over-expose layer and everything drawn into it (decisions/shadows/world-light.md)
		bool debug_overexpose = true;
		// A/B for cloud occlusion: multiply vs the old alpha shade (decisions/shadows/sky-and-weather.md)
		bool debug_cloud_occlusion = true;
		// A/B for the ambient model (decisions/shadows/ambient-layer.md); Debug builds read it in the light pass
		bool debug_legacy_ambient = false;
		// the sun and moon shafts through the cloud deck
		bool debug_light_shafts = true;
		// the cloud deck's shadows on the light layer; off also drops the shafts, which need cloud gaps to exist
		bool debug_clouds = true;

#ifdef DEF_CLAUDE_TESTING
		// the time-of-day slider: the clock t it shows (day_cycle.h) and whether the sky is held off the server's
		// clock. The world mirrors both back each frame, so the slider tracks the live sky while it follows.
		float debug_sky_time = default_debug_sky_time;
		bool debug_sky_held = false;
		// which item upscaler the dialogs' inventory icons use, an index into item_upscaler_choices (HB-0396)
		int debug_item_upscaler = default_debug_item_upscaler;
		// which search plans click-to-move, an index into path_candidates (HB-0398)
		int debug_pathfinder = default_debug_pathfinder;
		// A/B for the grass variation (HB-0812): on is the shipped look, off rebakes the grass without it
		bool debug_grass_variation = true;
		// the grass look menu's window is open (HB-0823): the row opens it, closing the window clears it
		bool debug_grass_look = false;
		// the press map tinted over the world (HB-0884)
		bool debug_press_overlay = false;
		// HB-0905: the snow depth the world shows in place of the server's while above 0 (0 = the server's)
		float debug_snow_depth = 0.0f;
		// HB-0905: the precipitation (weather level) the sky shows in place of the server's while above 0
		float debug_precipitation = 0.0f;
#endif
	};

	// Never throws: a parse failure logs and returns defaults. Graphics owns first-run file creation.
	[[nodiscard]] game_settings load_game_settings(const std::filesystem::path& config_path);

	// Read-modify-write of the "game" section only; false on failure (logged). Dev view-state is never saved.
	bool save_game_settings(const game_settings& settings, const std::filesystem::path& config_path);

} // namespace hb::client
