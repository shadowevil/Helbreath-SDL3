#pragma once

#include "graphics_settings.h" // default_camera_zoom (the debug camera-zoom default)

#include <cstdint>
#include <filesystem>

namespace hb::client
{

// How the HUD vital-bar value text reads when shown (the format dropdown beside the show-values toggle).
enum class stat_value_format : std::uint8_t
{
	numeric,     // "84"       - the current value alone
	current_max, // "84 / 120" - current over maximum
	percentage,  // "70%"      - current as a percent of maximum
};

// How the HUD experience-bar value text reads when shown (the format dropdown beside the show-exp toggle).
// Drawn centered over the exp bar (unlike the right-aligned HP/MP value). "next" is the experience the next
// level requires; "current" is the experience earned into the current level.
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

// minimap LOD modes as an int (mirrors minimap_zoom in minimap.h): 0 full-out, 1 mid, 2 zoomed-in. Stored
// as an int here so this lightweight settings struct does not pull in the minimap (renderer) headers.
constexpr int default_minimap_zoom = 1; // minimap_zoom::mid

// How the Alt key reveals ground-item name labels: hold to show them only while held, or toggle on/off with
// each press (the Settings Game-tab dropdown picks between them).
enum class ground_names_mode : std::uint8_t
{
	hold,   // labels show only while Alt is held
	toggle, // each Alt press flips the labels on/off
};

// Player-facing gameplay/UI preferences, the non-graphics counterpart to graphics_settings. Persisted to
// the "game" section of client.json (graphics owns the "graphics" section); a missing section falls back
// to these defaults. Read by the in-game HUD and the FPS counter; written by the settings dialog.
struct game_settings
{
	// HUD vital-bar value text: whether the HP/MP bars show their numeric value, and in which format.
	bool show_stat_values = false;
	stat_value_format stat_format = stat_value_format::numeric;
	// HUD experience-bar value text: whether the exp bar shows its value (centered), and in which format.
	bool show_exp_value = false;
	exp_value_format exp_format = exp_value_format::percentage;
	// FPS read-out: which of the three lines (current / average / 1% low) the on-screen counter shows.
	fps_display fps = fps_display::none;
	// the corner minimap widget: shown when on AND the current map actually has minimap data. Toggled from the
	// Game tab and by Ctrl+M.
	bool show_minimap = true;
	// how the Alt key reveals ground-item name labels (hold while pressed, or toggle on each press).
	ground_names_mode ground_names = ground_names_mode::hold;
	// whether to show a confirmation before dropping an item on the ground (the "Don't warn me before
	// dropping items" Game-tab toggle stores its INVERSE: checked = warn_before_dropping false).
	bool warn_before_dropping = true;
	// whether the shop's sell confirmation is skipped ("Skip this dialog" ticked on a sell confirm);
	// persisted like the drop warning so the choice survives the session.
	bool shop_skip_sell_confirm = false;

	// --- dev-only (DEF_CLAUDE_TESTING) view-state, session-only (never persisted to client.json) ---
	// The Settings Debug tab and the keyboard shortcuts both drive these; the in-game screen reads them
	// each frame and applies the effects, so the tab and the keys stay a single source of truth.
	bool debug_perf = false;     // the on-screen performance overlay (draw cost + tile count)
	bool debug_grid = false;     // the tile-boundary lattice (key g)
	bool debug_path = false;     // the planned-path overlay (key p)
	bool debug_tints = false;    // teleport/object/non-walkable tile tints (key h)
	bool debug_object_ids = false; // a display-id label at each map object's art corner
	bool debug_overview = false; // whole-map overview - every tile (key v)
	bool debug_free_cam = false; // detach the camera and pan it with the arrow keys (key c)
	float debug_camera_zoom = default_camera_zoom; // the camera zoom-out factor (key z)
	int debug_minimap_zoom = default_minimap_zoom; // minimap LOD mode (keys +/- and the wheel)
	// the in-world light diagnostics: the ray toward the sun, its ground marker, and the text read-out.
	// The sky itself is SERVER-owned - the client steering fields that once sat here (time, wobble,
	// cloud density, weather) went with the Debug-tab sliders and dropdowns that drove them.
	bool debug_light_overlay = false;
	// A/B gate for the lighting rework: when the light layer stops being CLEARED to one blended ambient
	// and starts BLACK with the sun and the moon adding into it, this flips a frame back to the old
	// model so the two can be judged side by side without a rebuild. The world clock is server-driven
	// and never stops, so the same dawn moment cannot be captured twice across two builds - a flip
	// inside one session is the only comparison the clock cannot confound.
	// NOTHING READS THIS YET. The branch it gates arrives with the inversion itself; it lands ahead of
	// that change so the instrument is never behind the thing it measures.
	// It is compiled into release builds like the rest of this block (the dev-only heading above is a
	// convention, not an #ifdef) - only the Debug-tab row and the render branch are gated.
	bool debug_legacy_ambient = false;

	// the run latch (Ctrl+R): walk vs run when no shift is held. Gameplay state, session-only.
	bool run_toggle = false;
};

// Loads the "game" section from config_path (client.json). Never throws: a parse failure logs and falls
// back to defaults. Does not provision the file (graphics owns first-run creation).
[[nodiscard]] game_settings load_game_settings(const std::filesystem::path& config_path);

// Writes the settings into the "game" section of config_path, preserving every other section (the
// "graphics" block) via read-modify-write. Returns false on failure (logged). Only the persisted
// preferences are written; the session-only dev view-state above is never saved.
bool save_game_settings(const game_settings& settings, const std::filesystem::path& config_path);

} // namespace hb::client
