#include "application.h"

#include "screen.h" // simulation tick constants (shared with screens)

#include "shared/game/version.h"
#include "shared/net/tcp_socket.h"
#include "shared/util/log.h"

#include <charconv>
#include <chrono>
#include <string_view>
#include <vector>

namespace hb::client
{
namespace
{

// After a stall (debugger break, window drag), cap how many catch-up steps run in one
// frame and drop the rest of the lag instead of spiraling.
constexpr int max_updates_per_frame = 5;

// Asset root resolution (decisions.md: runtime variable, never compile-time):
// explicit override -> the working directory itself when it holds asset content
// (run/client and shipped installs carry fonts/, sprites/, ... directly) -> walk upward to
// the repo root and use its run/client deploy. The client/server split keeps the client's
// assets (and its own copy of the shared maps) in run/client, never in the source assets/
// tree - so a dev run from anywhere resolves to the deployed client root, not assets/.
std::filesystem::path resolve_asset_root(const std::filesystem::path& override_path)
{
	namespace fs = std::filesystem;
	if (!override_path.empty())
	{
		return override_path;
	}
	// fonts/ is the bootstrap-critical marker of an asset root
	if (fs::exists(fs::current_path() / "fonts"))
	{
		return fs::current_path();
	}
	fs::path probe = fs::current_path();
	while (true)
	{
		// the repo root holds the source assets/ tree; the client runs from its deploy, run/client
		if (fs::exists(probe / "assets"))
		{
			return probe / "run" / "client";
		}
		const fs::path parent = probe.parent_path();
		if (parent == probe)
		{
			break;
		}
		probe = parent;
	}
	// pre-asset-load fatal: one of the few sanctioned baked-in strings
	throw std::runtime_error("assets directory not found (searched upward from the working directory; "
	                         "pass --asset-root)");
}

} // namespace

application_config parse_arguments(int argc, char** argv)
{
	application_config config;
	for (int i = 1; i < argc; ++i)
	{
		const std::string_view argument{argv[i]};
		// the flag's value is the next argument; a missing one warns and skips the flag
		const auto next_value = [&]() -> const char*
		{
			if (i + 1 >= argc)
			{
				log::warning("{} requires a value", argument);
				return nullptr;
			}
			return argv[++i];
		};
		if (argument == "--asset-root")
		{
			if (const char* value = next_value())
			{
				config.asset_root = value;
			}
		}
#ifdef DEF_CLAUDE_TESTING
		else if (argument == "--screenshot")
		{
			if (const char* value = next_value())
			{
				config.screenshot_path = value;
			}
		}
		else if (argument == "--start-screen")
		{
			if (const char* value = next_value())
			{
				config.start_screen = value;
			}
		}
		else if (argument == "--frames")
		{
			const char* raw = next_value();
			if (raw == nullptr)
			{
				continue;
			}
			const std::string_view value{raw};
			std::int64_t parsed = 0;
			const auto [parse_end, parse_error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
			if (parse_error == std::errc{} && parse_end == value.data() + value.size() && parsed >= 0)
			{
				config.frame_limit = parsed;
			}
			else
			{
				log::warning("invalid --frames value: {}", value);
			}
		}
#endif
		else
		{
			log::warning("unknown argument: {}", argument);
		}
	}
	return config;
}

application::application(const application_config& config, game& active_game)
	: m_config(config),
	  m_window(std::format("Helbreath {}", hb::shared::build_description()), native_width, native_height),
	  m_renderer(m_window),
	  m_game(active_game)
{
}

int application::run()
{
	log::info("Helbreath Client {} - {}x{}, renderer: {}",
	          hb::shared::build_description(), native_width, native_height,
	          m_renderer.get_backend_name());

	// network screens (account creation, login) open sockets on demand
	if (!hb::shared::net::tcp_socket::startup())
	{
		log::error("socket startup failed");
		return 1;
	}

	const std::filesystem::path asset_root = resolve_asset_root(m_config.asset_root);
	log::info("asset root: {}", asset_root.string());
#ifdef DEF_CLAUDE_TESTING
	const std::string_view boot_screen = m_config.start_screen;
#else
	const std::string_view boot_screen;
#endif
	if (!m_game.initialize(m_renderer, asset_root, boot_screen))
	{
		log::error("game initialization failed");
		return 1;
	}

	std::vector<event> events;
	auto previous_time = std::chrono::steady_clock::now();
	double accumulator_seconds = 0.0;
	std::int64_t frames_rendered = 0;

	bool running = true;
	while (running)
	{
		events.clear();
		m_window.poll_events(events);
		// publish the current modifier state each frame (polled, not event-driven) for held inputs
		m_game.set_input_modifiers(m_window.current_modifiers());
		for (const event& incoming : events)
		{
			if (incoming.type == event_type::quit)
			{
				running = false;
			}
			else
			{
				m_game.handle_event(incoming);
			}
		}

		const auto current_time = std::chrono::steady_clock::now();
#ifdef DEF_CLAUDE_TESTING
		if (m_config.frame_limit != run_until_closed)
		{
			// frame-limited runs are captures: advance exactly one 60Hz tick per
			// rendered frame so results are deterministic regardless of vsync
			// availability, machine load, or startup stalls
			constexpr double capture_step_seconds = 1.0 / 60.0;
			accumulator_seconds += capture_step_seconds;
		}
		else
#endif
		{
			accumulator_seconds += std::chrono::duration<double>(current_time - previous_time).count();
		}
		previous_time = current_time;

		int updates_this_frame = 0;
		while (accumulator_seconds >= simulation_step_seconds && updates_this_frame < max_updates_per_frame)
		{
			m_game.update(simulation_step_seconds);
			accumulator_seconds -= simulation_step_seconds;
			++updates_this_frame;
		}
		if (m_game.wants_quit())
		{
			running = false;
		}
		if (updates_this_frame == max_updates_per_frame)
		{
			accumulator_seconds = 0.0;
		}

		const double interpolation_alpha = accumulator_seconds / simulation_step_seconds;
		m_game.render(m_renderer, interpolation_alpha);

		++frames_rendered;
#ifdef DEF_CLAUDE_TESTING
		if (m_config.frame_limit != run_until_closed && frames_rendered >= m_config.frame_limit)
		{
			running = false;
			// capture before present, while the frame is still the render target
			if (!m_config.screenshot_path.empty())
			{
				m_renderer.save_screenshot(m_config.screenshot_path);
			}
		}
#endif
		m_renderer.present();
	}

	hb::shared::net::tcp_socket::shutdown();
	log::info("clean exit after {} frames", frames_rendered);
	return 0;
}

} // namespace hb::client
