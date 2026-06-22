#pragma once

#include <cstdint>
#include <filesystem>

namespace hb::client
{

// How the HUD vital bars annotate their fill: the raw value, a percentage, or both.
enum class stat_display : std::uint8_t
{
	numeric,    // "84 / 120"
	percentage, // "70%"
	both,       // "84 / 120 (70%)"
};

// Player-facing gameplay/UI preferences, the non-graphics counterpart to graphics_settings. Persisted to
// the "game" section of client.json (graphics owns the "graphics" section); a missing section falls back
// to these defaults. Read by the in-game HUD and the FPS counter; written by the settings dialog.
struct game_settings
{
	stat_display stat_bars = stat_display::numeric;
	// FPS display: a master switch plus independent read-outs. The counter only does the work the
	// enabled lines need, and nothing shows at all while show_fps is off.
	bool show_fps = false;
	bool fps_show_current = true;   // the 1-second smoothed framerate
	bool fps_show_average = false;  // the running session average
	bool fps_show_one_percent = false; // the 1% lows (worst frames)
	// dev-only (DEF_CLAUDE_TESTING): the on-screen performance overlay (draw cost + tile count), toggled
	// from the Settings Debug tab. Session-only - not persisted to client.json.
	bool debug_perf = false;
};

// Loads the "game" section from config_path (client.json). Never throws: a parse failure logs and falls
// back to defaults. Does not provision the file (graphics owns first-run creation).
[[nodiscard]] game_settings load_game_settings(const std::filesystem::path& config_path);

// Writes the settings into the "game" section of config_path, preserving every other section (the
// "graphics" block) via read-modify-write. Returns false on failure (logged).
bool save_game_settings(const game_settings& settings, const std::filesystem::path& config_path);

} // namespace hb::client
