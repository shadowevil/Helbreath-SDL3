#include "application.h"

#include "screen.h" // simulation tick constants (shared with screens)

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING

#include "shared/net/tcp_socket.h"
#include "shared/util/log.h"
#include "shared/util/version.h"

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

		// How long to idle each iteration while the window is minimized (or otherwise has no drawable area) and
		// rendering is skipped. Without this the loop has nothing left to pace it - present() is the only
		// blocking point when vsync is on (sdl_renderer::apply_settings), and skipping it would spin a core at
		// 100% for the whole time the window sits minimized.
		constexpr std::chrono::milliseconds minimized_idle_sleep{15};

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
			else if (argument == "--start-screen")
			{
				if (const char* value = next_value())
				{
					config.start_screen = value;
				}
			}
			else if (argument == "--no-agent-bridge")
			{
				config.agent_bridge_enabled = false; // value-less flag: skip the external-agent command bridge
			}
			else if (argument == "--agent-bridge-port")
			{
				if (const char* raw = next_value())
				{
					const std::string_view value{raw};
					int parsed = 0;
					const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
					if (error == std::errc{} && end == value.data() + value.size() && parsed > 0 && parsed <= 65535)
					{
						config.agent_bridge_port = parsed;
					}
					else
					{
						log::warning("invalid --agent-bridge-port value: {}", value);
					}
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
		  // the canonical version carries the channel, so a DEV or TEST window can never be mistaken
		  // for a production one (.claude/docs/versioning/version_display.md)
		  m_window(std::format("Helbreath {}", hb::shared::version_string(hb::shared::component::client)), m_config.graphics),
		  m_renderer(m_window, m_config.graphics, native_width, native_height),
		  m_game(active_game)
	{
	}

	int application::run()
	{
		log::info("Helbreath Client {} - {}x{}, renderer: {}",
		          hb::shared::version_string(hb::shared::component::client), native_width, native_height,
		          m_renderer.get_backend_name());
		log::info("source state: {} ({})", hb::shared::commit_sha(),
		          hb::shared::source_clean() ? "clean" : "dirty working tree, build id is a fingerprint");

#ifdef DEF_CLAUDE_TESTING
		// Bring the event journal up HERE rather than at its first append: its t_ms clock starts on
		// construction, and constructing it now also installs the log observer before the asset load, so
		// warnings raised during loading are recorded from the first line.
		agent_journal& journal = agent_journal::get();
#endif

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
		if (!m_game.initialize(m_renderer, asset_root, boot_screen, m_config.graphics, std::move(persist_settings),
		                       m_config.game, std::move(persist_game), std::move(apply_display), m_config.sound,
		                       std::move(persist_sound)))
		{
			log::error("game initialization failed");
			return 1;
		}
#ifdef DEF_CLAUDE_TESTING
		// bring up the external-agent command bridge (the MCP server connects here): enabled by default in
		// debug builds, disabled with --no-agent-bridge.
		if (m_config.agent_bridge_enabled)
		{
			m_bridge.start(static_cast<std::uint16_t>(m_config.agent_bridge_port));
		}
#endif

		std::vector<event> events;
		auto previous_time = std::chrono::steady_clock::now();
		double accumulator_seconds = 0.0;
		std::int64_t frames_rendered = 0;

		// track the output size so a fullscreen toggle / resolution change re-applies presentation and
		// re-bakes fonts at the new scale (the window is never freely resized, so this only fires on toggles)
		int last_output_w = 0, last_output_h = 0;
		m_renderer.get_output_size(last_output_w, last_output_h);
		bool last_fullscreen = m_window.is_fullscreen();

		// absolute pacing grid for the FPS cap: advancing a fixed deadline (instead of sleeping a relative
		// remainder each frame) keeps the average frame interval exactly 1/cap. A relative sleep re-adds the OS
		// timer's oversleep every frame, which dragged the real rate a few FPS under the requested cap.
		auto next_frame_deadline = std::chrono::steady_clock::now();

		bool running = true;
		while (running)
		{
			const auto frame_start = std::chrono::steady_clock::now();
#ifdef DEF_CLAUDE_TESTING
			// stamp the journal's frame counter before the frame's work, so every event appended during
			// this frame carries this frame's number and correlates with a screenshot taken from it
			journal.begin_frame();
#endif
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

			// a fullscreen toggle (Alt+Enter) or resolution change alters the presentation: re-apply it and
			// tell the game to re-bake fonts crisp at the new scale.
			//
			// The FULLSCREEN FLAG is watched alongside the output size because the size alone misses a real
			// change: leaving borderless fullscreen onto a windowed size that happens to match leaves the
			// output identical while the presentation still has to be rebuilt - which showed up as a window
			// keeping its letterbox bars after returning from fullscreen. It also covers a batching backend
			// reporting a stale output size for a frame after the swapchain changes.
			//
			// A minimized window's drawable collapses to 0x0 (`m_window.is_minimized()` catches this from the
			// SDL window event; the output-size check backs it up for the platforms/backends where that lags
			// a frame). Recreating the swapchain's presentation against a 0x0 output crashed inside the NVIDIA
			// Vulkan/OpenGL driver (nvoglv64.dll, integer divide-by-zero - measured 2026-09-10 launching with
			// `-WindowStyle Minimized`), so neither the reapply below nor render/present run without real area.
			// `last_output_w/h` are deliberately left at their last valid values while minimized: restoring to
			// that same size then reports no change, which is correct - nothing was invalidated, since nothing
			// touched the presentation while there was no area to present to.
			int output_w = 0, output_h = 0;
			m_renderer.get_output_size(output_w, output_h);
			const bool fullscreen_now = m_window.is_fullscreen();
			const bool has_drawable_area = output_w > 0 && output_h > 0 && !m_window.is_minimized();
			if (has_drawable_area
			    && (output_w != last_output_w || output_h != last_output_h || fullscreen_now != last_fullscreen))
			{
				m_renderer.apply_settings(m_config.graphics);
				m_game.on_display_changed(m_renderer.logical_scale());
				last_output_w = output_w;
				last_output_h = output_h;
				last_fullscreen = fullscreen_now;
			}

			const auto current_time = std::chrono::steady_clock::now();
			accumulator_seconds += std::chrono::duration<double>(current_time - previous_time).count();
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

			// Skip rendering (and therefore presenting) entirely without a real drawable area - see the note
			// above has_drawable_area. m_game.render() would otherwise size world/light/depth targets and the
			// UI presentation off a 0x0 output, and present() would submit that same 0x0 surface to the GPU.
			if (has_drawable_area)
			{
				const double interpolation_alpha = accumulator_seconds / simulation_step_seconds;
				m_game.render(m_renderer, interpolation_alpha);
				++frames_rendered;
			}
#ifdef DEF_CLAUDE_TESTING
			// Pump the external-agent bridge here regardless of has_drawable_area - after render, before
			// present - so a screenshot command captures the frame just drawn, and any synthetic input it
			// injects applies now (visible next frame). Keeping this unconditional is what makes "minimize the
			// window and drive it via the bridge" (agent_bridge_playbook.md) work: ping/get_state/widgets/input
			// keep answering even while there is nothing to draw; only a screenshot taken during that window
			// would read back a stale (or absent) frame, which the existing readback-failure path already
			// reports as an error rather than crashing.
			if (m_bridge.is_listening())
			{
				m_bridge.poll(m_game, m_renderer);
			}
#endif
			if (has_drawable_area)
			{
				m_renderer.present();
			}

			// When vsync is on it paces the loop; when off, honour the refresh rate (uncapped if 0).
			// "Refresh rate" here is how often the GAME renders - the monitor's own rate belongs to the OS
			// and we never set it. It is the single frame-rate control; the old fps_cap was the same knob
			// under a second name and is migrated into this one on load.
			if (!has_drawable_area)
			{
				// present() is normally the loop's only blocking point when vsync is on (sdl_renderer::
				// apply_settings); with it skipped there is nothing left to pace a minimized window, so it
				// would otherwise spin a core at 100% for as long as the window stays minimized.
				std::this_thread::sleep_for(minimized_idle_sleep);
			}
			else if (!m_config.graphics.vsync && m_config.graphics.refresh_rate > 0)
			{
				// advance the absolute grid by one frame and sleep to it; if we fell behind (a slow frame
				// or a just-changed cap) resync to now so we never burst to catch up.
				const auto target = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
					std::chrono::duration<double>(1.0 / m_config.graphics.refresh_rate));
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

		hb::shared::net::tcp_socket::shutdown();
		log::info("clean exit after {} frames", frames_rendered);
		return 0;
	}

} // namespace hb::client
