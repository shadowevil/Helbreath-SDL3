#pragma once

#include "game.h"
#include "sdl_renderer.h"
#include "window.h"

#include <cstdint>

namespace hb::client
{

// Native game resolution. The original renders a 640x480 view (centered inside an
// 800x600 display mode); the remake renders it 1:1. See docs/decisions.md.
constexpr int native_width = 640;
constexpr int native_height = 480;

// "--frames N": render N frames then exit cleanly. Lets tooling (and the agent test
// harness) run the client unattended. Absent flag = run until closed.
constexpr std::int64_t run_until_closed = -1;

struct application_config
{
	std::int64_t frame_limit = run_until_closed;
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
