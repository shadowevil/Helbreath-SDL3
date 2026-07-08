#include "application.h"

#include "screen.h" // simulation tick constants (shared with screens)

#include "shared/game/version.h"
#include "shared/net/tcp_socket.h"
#include "shared/util/log.h"

#include <charconv>
#include <chrono>
#include <string_view>
#include <thread>
#include <utility>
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
// (bin/client and shipped installs carry fonts/, sprites/, ... directly) -> walk upward to
// the repo root and use its bin/client deploy. The client/server split keeps the client's
// assets (and its own copy of the shared maps) in bin/client, never in the source stage/
// tree - so a dev run from anywhere resolves to the deployed client root, not stage/.
std::filesystem::path resolve_asset_root(const std::filesystem::path& override_path)
{
	namespace fs = std::filesystem;
	if (!override_path.empty())
	{
		return override_path;
	}
	// data/ (the .hba archive set) is the bootstrap-critical marker of an asset root - the client
	// reads everything from data/*.hba now, so a deployed bin/client no longer has a loose fonts/ tree
	if (fs::exists(fs::current_path() / "data"))
	{
		return fs::current_path();
	}
	fs::path probe = fs::current_path();
	while (true)
	{
		// the repo root holds the source stage/ tree; the client runs from its deploy, bin/client
		if (fs::exists(probe / "stage"))
		{
			return probe / "bin" / "client";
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
		else if (argument == "--resolution")
		{
			// "WxH" - override the output resolution for a test run (e.g. 1920x1080 to hit a
			// fractional magnify). Anything malformed warns and leaves the configured value.
			if (const char* raw = next_value())
			{
				const std::string_view value{raw};
				const std::size_t separator = value.find('x');
				int width = 0;
				int height = 0;
				if (separator != std::string_view::npos)
				{
					const std::string_view w = value.substr(0, separator);
					const std::string_view h = value.substr(separator + 1);
					const auto width_ok = std::from_chars(w.data(), w.data() + w.size(), width);
					const auto height_ok = std::from_chars(h.data(), h.data() + h.size(), height);
					// require the WHOLE token to be consumed (reject "1920abcx1080" etc.), like --frames
					if (width_ok.ec == std::errc{} && width_ok.ptr == w.data() + w.size()
					    && height_ok.ec == std::errc{} && height_ok.ptr == h.data() + h.size()
					    && width > 0 && height > 0)
					{
						config.forced_output_width = width;
						config.forced_output_height = height;
					}
					else
					{
						log::warning("invalid --resolution value: {}", value);
					}
				}
				else
				{
					log::warning("invalid --resolution value (expected WxH): {}", value);
				}
			}
		}
		else if (argument == "--no-audio")
		{
			config.no_audio = true; // value-less flag: run the audio engine silent (no device init)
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
	  m_window(std::format("Helbreath {}", hb::shared::build_description()), m_config.graphics),
	  m_renderer(m_window, m_config.graphics, native_width, native_height),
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
	// the persist callback saves the live settings to client.json; the application owns the path, so
	// screens can toggle a graphics setting (e.g. camera zoom) and persist it without touching file IO
	auto persist_settings = [this]() { save_graphics_settings(m_config.graphics, m_config.config_path); };
	auto persist_game = [this]() { save_game_settings(m_config.game, m_config.config_path); };
	auto persist_sound = [this]() { save_sound_settings(m_config.sound, m_config.config_path); };
	// applies a live resolution / window-mode change to the real window (the app owns it); the loop below
	// then notices the output-size change and re-applies presentation + re-bakes fonts.
	auto apply_display = [this]() { m_window.apply_display(m_config.graphics); };
#ifdef DEF_CLAUDE_TESTING
	const bool disable_audio = m_config.no_audio;
#else
	constexpr bool disable_audio = false;
#endif
	if (!m_game.initialize(m_renderer, asset_root, boot_screen, m_config.graphics, std::move(persist_settings),
	                       m_config.game, std::move(persist_game), std::move(apply_display), m_config.sound,
	                       std::move(persist_sound), disable_audio))
	{
		log::error("game initialization failed");
		return 1;
	}
#ifdef DEF_CLAUDE_TESTING
	// an automated --screenshot run captures frames for inspection: hide the cursor so it never
	// clutters a capture or gets mistaken for an entity
	m_game.set_capture_mode(!m_config.screenshot_path.empty());
#endif

	std::vector<event> events;
	auto previous_time = std::chrono::steady_clock::now();
	double accumulator_seconds = 0.0;
	std::int64_t frames_rendered = 0;

	// track the output size so a fullscreen toggle / resolution change re-applies presentation and
	// re-bakes fonts at the new scale (the window is never freely resized, so this only fires on toggles)
	int last_output_w = 0, last_output_h = 0;
	m_renderer.get_output_size(last_output_w, last_output_h);

	// absolute pacing grid for the FPS cap: advancing a fixed deadline (instead of sleeping a relative
	// remainder each frame) keeps the average frame interval exactly 1/cap. A relative sleep re-adds the OS
	// timer's oversleep every frame, which dragged the real rate a few FPS under the requested cap.
	auto next_frame_deadline = std::chrono::steady_clock::now();

	bool running = true;
	while (running)
	{
		const auto frame_start = std::chrono::steady_clock::now();
		events.clear();
		m_window.poll_events(events);
		// publish the current modifier state each frame (polled, not event-driven) for held inputs
		m_game.set_input_modifiers(m_window.current_modifiers());
		for (event& incoming : events)
		{
			// translate mouse positions from window pixels into the 640x480 logical space the game
			// works in, so hit-testing stays correct under the display scaling
			if (is_mouse_event(incoming))
			{
				m_renderer.window_to_logical(incoming.x, incoming.y, incoming.x, incoming.y);
			}
			if (incoming.type == event_type::quit)
			{
				running = false;
			}
			else
			{
				m_game.handle_event(incoming);
			}
		}

		// a fullscreen toggle (Alt+Enter) or resolution change alters the output size: re-apply the
		// presentation and tell the game to re-bake fonts crisp at the new scale
		int output_w = 0, output_h = 0;
		m_renderer.get_output_size(output_w, output_h);
		if (output_w != last_output_w || output_h != last_output_h)
		{
			m_renderer.apply_settings(m_config.graphics);
			m_game.on_display_changed(m_renderer.logical_scale());
			last_output_w = output_w;
			last_output_h = output_h;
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

		// pump the network once per rendered frame, AFTER the fixed sim step(s) - so socket reads/sends
		// run at the full (uncapped) frame rate instead of the 60Hz update cadence. This is what keeps the
		// measured round-trip near the true wire latency rather than pegged at one ~16ms sim tick.
		m_game.poll_network();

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

		// when vsync is on it paces the loop; when off, honor the fps cap (uncapped if 0).
		// capture runs (frame-limited) always run flat out.
		if (!m_config.graphics.vsync && m_config.graphics.fps_cap > 0)
		{
#ifdef DEF_CLAUDE_TESTING
			const bool capturing = m_config.frame_limit != run_until_closed;
#else
			constexpr bool capturing = false;
#endif
			if (!capturing)
			{
				// advance the absolute grid by one frame and sleep to it; if we fell behind (a slow frame
				// or a just-changed cap) resync to now so we never burst to catch up.
				const auto target = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
					std::chrono::duration<double>(1.0 / m_config.graphics.fps_cap));
				next_frame_deadline += target;
				const auto now = std::chrono::steady_clock::now();
				if (next_frame_deadline < now)
				{
					next_frame_deadline = now;
				}
				else
				{
					std::this_thread::sleep_until(next_frame_deadline);
				}
			}
		}
	}

	hb::shared::net::tcp_socket::shutdown();
	log::info("clean exit after {} frames", frames_rendered);
	return 0;
}

} // namespace hb::client
