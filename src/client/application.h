#pragma once

#include "game.h"
#include "game_settings.h"
#include "graphics_settings.h"
#include "sdl_renderer.h"
#include "sound_settings.h"
#include "window.h"

#include "shared/util/claude_testing.h"

#include <cstdint>
#include <filesystem>
#include <string>

namespace hb::client
{

// Native game resolution. The original renders a 640x480 view (centered inside an
// 800x600 display mode); the remake renders it 1:1. See design/decisions.md.
constexpr int native_width = 640;
constexpr int native_height = 480;

#ifdef DEF_CLAUDE_TESTING
// "--frames N": render N frames then exit cleanly. Lets tooling (and the agent test
// harness) run the client unattended. Absent flag = run until closed.
constexpr std::int64_t run_until_closed = -1;
#endif

struct application_config
{
	// "--asset-root <path>": explicit asset directory. Empty = resolve at startup:
	// working-directory stage/ first (bin/client workflow), then walking upward
	// (dev builds run from anywhere inside the repo).
	std::filesystem::path asset_root;
	// graphically-tunable settings (resolution, vsync, window mode, scaling). Loaded from
	// client.json in the working directory; the single source of truth for window + renderer.
	graphics_settings graphics;
	// gameplay/UI settings (stat-bar display, FPS read-outs). Loaded from client.json's "game" section.
	game_settings game;
	// audio mixer settings (master + per-channel volumes/mutes). Loaded from client.json's "audio" section.
	sound_settings sound;
	// path to client.json, retained so in-game setting changes (e.g. the camera-zoom toggle) persist.
	std::filesystem::path config_path;
#ifdef DEF_CLAUDE_TESTING
	std::int64_t frame_limit = run_until_closed;
	// "--no-audio": skip audio device init and run silent (agent/test tooling; headless machines
	// without a device fall back to silent automatically even without it).
	bool no_audio = false;
	// "--screenshot <path>": save the final rendered frame as PNG (agent/test tooling).
	std::filesystem::path screenshot_path;
	// "--start-screen <name>": boot directly into a screen (agent/test tooling;
	// empty = normal splash boot).
	std::string start_screen;
	// "--resolution WxH": override the configured output resolution (agent/test tooling, e.g. to
	// exercise a fractional magnify like 1920x1080); 0 = use the client.json value.
	int forced_output_width = 0;
	int forced_output_height = 0;
#endif
};

[[nodiscard]] application_config parse_arguments(int argc, char** argv);

// Composition root and owner of the main loop: window, renderer, event routing, and the
// fixed-timestep accumulator (simulation steps at a fixed rate; rendering interpolates).
// The network pump and the agent-harness command pump will live here too, pumped once
// per frame - rendering must never starve simulation or networking.
class application
{
public:
	application(const application_config& config, game& active_game);

	int run();

private:
	application_config m_config;
	window m_window;
	sdl_renderer m_renderer;
	game& m_game;
};

} // namespace hb::client
