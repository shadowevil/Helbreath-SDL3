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
#include <string_view>
#include <vector>

namespace hb::client
{

#ifdef DEF_CLAUDE_TESTING
	// fixed so the out-of-process MCP server finds it; --agent-bridge-port overrides it
	constexpr int default_agent_bridge_port = 8791;
	constexpr int max_tcp_port = 65535; // the highest port a TCP address can carry
#endif

	struct application_config
	{
		// "--asset-root <path>"; empty = resolve at startup (resolve_asset_root)
		std::filesystem::path asset_root;
		// the client.json sections: "graphics" (window + renderer), "game" and "audio"
		graphics_settings graphics;
		game_settings game;
		sound_settings sound;
		// kept so in-game setting changes persist
		std::filesystem::path config_path;
#ifdef DEF_CLAUDE_TESTING
		// "--start-screen <name>": boot straight into a screen for the MCP bridge; empty = splash
		std::string start_screen;
		// on by default in debug builds (user rule); "--no-agent-bridge" turns it off
		bool agent_bridge_enabled = true;
		int agent_bridge_port = default_agent_bridge_port;
#endif
	};

	[[nodiscard]] application_config parse_arguments(int argc, char** argv);

	// Composition root and main loop: fixed-step simulation, interpolated rendering, and the network and
	// agent-bridge pumps once per frame (see decisions/client-architecture.md).
	class application
	{
	public:
		application(const application_config& config, game& active_game);

		int run();

	private:
		// asset/config resolution
		[[nodiscard]] static std::filesystem::path resolve_asset_root(const std::filesystem::path& override_path);

		// One input pass: polls the window and hands every event to the game in logical coordinates. False when a
		// quit arrived; the rest of the pass is still handled.
		[[nodiscard]] bool pump_input(std::vector<event>& events);

		// main-loop tuning
		static constexpr int max_updates_per_frame = 5; // cap catch-up steps after a stall; drop the rest of the lag
		static constexpr std::chrono::milliseconds minimized_idle_sleep{15}; // idle pace while minimized (no vsync to pace the loop)

		// The product name and the client release: a proper noun plus version notation, and the window exists before
		// lang.json loads, so it stays a constant (HB-0369).
		static constexpr std::string_view window_title_format = "Helbreath {}";

		application_config m_config;
		window m_window;
		sdl_renderer m_renderer;
		game& m_game;
#ifdef DEF_CLAUDE_TESTING
		agent_bridge m_bridge; // pumped once per frame after render; dormant until start() listens
#endif
	};

} // namespace hb::client
