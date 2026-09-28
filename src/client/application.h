#pragma once

#include "agent_bridge.h" // gated internally by DEF_CLAUDE_TESTING
#include "game.h"
#include "game_settings.h"
#include "graphics_settings.h"
#include "sdl_renderer.h"
#include "sound_settings.h"
#include "window.h"

#include "shared/util/claude_testing.h"

#include <chrono>
#include <filesystem>
#include <string>

namespace hb::client
{

	// Native game resolution. The original renders a 640x480 view (centered inside an
	// 800x600 display mode); the remake renders it 1:1. See .claude/design/decisions.md.
	constexpr int native_width = 640;
	constexpr int native_height = 480;

#ifdef DEF_CLAUDE_TESTING
	// Default port for the external-agent command bridge (agent_bridge). Debug-only; overridable
	// with --agent-bridge-port. Picked high and fixed so the out-of-process MCP server finds it.
	constexpr int default_agent_bridge_port = 8791;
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
		// "--start-screen <name>": boot directly into a screen so the MCP bridge can drive from there
		// (empty = normal splash boot).
		std::string start_screen;
		// the external-agent command bridge is ON by default in debug builds (user rule); "--no-agent-bridge"
		// disables it, "--agent-bridge-port N" moves it off the default port.
		bool agent_bridge_enabled = true;
		int agent_bridge_port = default_agent_bridge_port;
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
		// asset/config resolution
		[[nodiscard]] static std::filesystem::path resolve_asset_root(const std::filesystem::path& override_path);

		// main-loop tuning
		static constexpr int max_updates_per_frame = 5; // cap catch-up steps after a stall; drop the rest of the lag
		static constexpr std::chrono::milliseconds minimized_idle_sleep{15}; // idle pace while minimized (no vsync to pace the loop)

		application_config m_config;
		window m_window;
		sdl_renderer m_renderer;
		game& m_game;
#ifdef DEF_CLAUDE_TESTING
		// the external-agent command bridge, pumped once per frame after render (see run()); dormant
		// unless start() opened its listener. Debug/testing builds only.
		agent_bridge m_bridge;
#endif
	};

} // namespace hb::client
