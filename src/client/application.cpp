#include "application.h"

#include "screen.h" // simulation tick constants (shared with screens)

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "content_box.h"   // release_rounded_shapes - the UI kit's cached shape bitmaps
#include "frame_timing.h"  // the same

#include "shared/net/tcp_socket.h"
#include "shared/util/log.h"
#include "shared/util/precise_sleep.h"
#include "shared/util/version.h"

#include <charconv>
#include <chrono>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace hb::client
{

	// override -> the working directory when it holds data/ -> walk up to the repo's bin/client deploy
	// (a runtime variable, never compile-time: decisions/hard-rules.md)
	std::filesystem::path application::resolve_asset_root(const std::filesystem::path& override_path)
	{
		namespace fs = std::filesystem;
		if (!override_path.empty())
		{
			return override_path;
		}
		// data/ (the .hba archive set) marks an asset root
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

	application_config parse_arguments(int argc, char** argv)
	{
		application_config config;
		for (int i = 1; i < argc; ++i)
		{
			const std::string_view argument{argv[i]};
			// the flag's value is the next argument; a missing one warns and skips the flag
			const auto next_value = [&]() -> std::optional<std::string_view>
			{
				if (i + 1 >= argc)
				{
					log::warning("{} requires a value", argument);
					return std::nullopt;
				}
				return std::string_view{argv[++i]};
			};
			if (argument == "--asset-root")
			{
				if (const auto value = next_value())
				{
					config.asset_root = *value;
				}
			}
#ifdef DEF_CLAUDE_TESTING
			else if (argument == "--start-screen")
			{
				if (const auto value = next_value())
				{
					config.start_screen = *value;
				}
			}
			else if (argument == "--no-agent-bridge")
			{
				config.agent_bridge_enabled = false; // value-less flag: skip the external-agent command bridge
			}
			else if (argument == "--agent-bridge-port")
			{
				if (const auto next = next_value())
				{
					const std::string_view value = *next;
					int parsed = 0;
					const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
					if (error == std::errc{} && end == value.data() + value.size() && parsed > 0 && parsed <= max_tcp_port)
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
		  m_window(std::format(window_title_format, hb::shared::version_string(hb::shared::component::client)), m_config.graphics),
		  m_renderer(m_window, m_config.graphics, native_width, native_height),
		  m_game(active_game)
	{
	}

	bool application::pump_input(std::vector<event>& events)
	{
		bool keep_running = true;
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
				keep_running = false;
			}
			else
			{
				m_game.handle_event(incoming);
			}
		}
		return keep_running;
	}

	int application::run()
	{
		log::info("Helbreath Client {} - {}x{}, renderer: {}",
		          hb::shared::version_string(hb::shared::component::client), native_width, native_height,
		          m_renderer.get_backend_name());
		log::info("source state: {} ({})", hb::shared::commit_sha(),
		          hb::shared::source_clean() ? "clean" : "dirty working tree, build id is a fingerprint");

#ifdef DEF_CLAUDE_TESTING
		// constructed here so its clock starts now and its log observer records the asset load's warnings
		agent_journal& journal = agent_journal::get();
#endif

		// network screens (account creation, login) open sockets on demand
		if (!hb::shared::net::tcp_socket::startup())
		{
			log::error("socket startup failed");
			return 1;
		}

		const std::filesystem::path asset_root = application::resolve_asset_root(m_config.asset_root);
		log::info("asset root: {}", asset_root.string());
#ifdef DEF_CLAUDE_TESTING
		const std::string_view boot_screen = m_config.start_screen;
#else
		const std::string_view boot_screen;
#endif
		// the persist callbacks save the live settings to client.json, whose path the application owns
		auto persist_settings = [this]() { save_graphics_settings(m_config.graphics, m_config.config_path); };
		auto persist_game = [this]() { save_game_settings(m_config.game, m_config.config_path); };
		auto persist_sound = [this]() { save_sound_settings(m_config.sound, m_config.config_path); };
		// applies a live resolution / window-mode change; the loop below then sees the new output size
		auto apply_display = [this]() { m_window.apply_display(m_config.graphics); };
		if (!m_game.initialize(m_renderer, asset_root, boot_screen, m_config.graphics, std::move(persist_settings),
		                       m_config.game, std::move(persist_game), std::move(apply_display), m_config.sound,
		                       std::move(persist_sound)))
		{
			log::error("game initialization failed");
			return 1;
		}
#ifdef DEF_CLAUDE_TESTING
		// the MCP server connects here
		if (m_config.agent_bridge_enabled)
		{
			m_bridge.start(static_cast<std::uint16_t>(m_config.agent_bridge_port));
		}
#endif

		std::vector<event> events;
		auto previous_time = std::chrono::steady_clock::now();
		double accumulator_seconds = 0.0;
		std::int64_t frames_rendered = 0;

		// tracked so a fullscreen toggle or resolution change re-applies presentation (see below)
		int last_output_w = 0, last_output_h = 0;
		m_renderer.get_output_size(last_output_w, last_output_h);
		bool last_fullscreen = m_window.is_fullscreen();

		// absolute pacing grid for the FPS cap: advancing a fixed deadline keeps the average frame interval
		// exactly 1/cap (see decisions/rendering.md for why a relative sleep does not).
		auto next_frame_deadline = std::chrono::steady_clock::now();

		bool running = true;
		while (running)
		{
#ifdef DEF_CLAUDE_TESTING
			// stamped first, so every event appended this frame carries this frame's number
			journal.begin_frame();
			// closes the previous frame's timing record (HB-0349); the perf.frame channel opens and closes its window
			frame_timing::get().begin_frame(journal.frame(), journal.elapsed_ms(),
			                                journal.enabled(journal_channel::perf_frame));
			frame_lap lap;
#endif
			running = pump_input(events);

			// re-apply presentation and re-bake fonts on a size or fullscreen change, never while minimized
			// (see decisions/display-scaling.md)
			int output_w = 0, output_h = 0;
			m_renderer.get_output_size(output_w, output_h);
			const bool fullscreen_now = m_window.is_fullscreen();
			bool has_drawable_area = output_w > 0 && output_h > 0 && !m_window.is_minimized();
			if (has_drawable_area
			    && (output_w != last_output_w || output_h != last_output_h || fullscreen_now != last_fullscreen))
			{
				m_renderer.apply_settings(m_config.graphics);
				m_game.on_display_changed(m_renderer.logical_scale());
				last_output_w = output_w;
				last_output_h = output_h;
				last_fullscreen = fullscreen_now;
			}
#ifdef DEF_CLAUDE_TESTING
			frame_timing::get().note(frame_mark::input_events, static_cast<std::uint32_t>(events.size()));
			lap.split(frame_section::events);
#endif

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
#ifdef DEF_CLAUDE_TESTING
			frame_timing::get().note(frame_mark::sim_steps, static_cast<std::uint32_t>(updates_this_frame));
			lap.split(frame_section::update);
#endif

			// pump the network once per rendered frame, after the fixed sim step(s), so sends/reads run at the
			// full frame rate instead of the fixed update cadence
			m_game.poll_network();
#ifdef DEF_CLAUDE_TESTING
			lap.split(frame_section::network);
#endif

			// HB-0838: a second input pass right before the draw, so drags and the cursor use the newest mouse
			if (running && m_config.graphics.reduce_input_lag)
			{
				running = pump_input(events);
				// a minimize in this pass skips the draw now; a size change re-applies next frame
				has_drawable_area = has_drawable_area && !m_window.is_minimized();
#ifdef DEF_CLAUDE_TESTING
				frame_timing::get().note(frame_mark::late_input_events, static_cast<std::uint32_t>(events.size()));
#endif
			}
			// skip rendering (and presenting) without a real drawable area, or the game would size its
			// targets off a 0x0 output
			if (has_drawable_area)
			{
				const double interpolation_alpha = accumulator_seconds / simulation_step_seconds;
				m_game.render(m_renderer, interpolation_alpha);
				++frames_rendered;
			}
#ifdef DEF_CLAUDE_TESTING
			lap.split(frame_section::render);
			// Pump the bridge unconditionally (after render, before present) so it keeps answering even while
			// minimized (agent_bridge_playbook.md); a screenshot is refused then, since it would read a stale frame.
			if (m_bridge.is_listening())
			{
				m_bridge.poll(m_game, m_renderer, has_drawable_area);
				m_game.agent_attached(m_bridge.has_client()); // HB-0723: the in-game screen flags this client as a bot
			}
			lap.split(frame_section::bridge);
#endif
			if (has_drawable_area)
			{
				m_renderer.present();
#ifdef DEF_CLAUDE_TESTING
				m_game.agent_frame_presented();
#endif
			}
#ifdef DEF_CLAUDE_TESTING
			lap.split(frame_section::present);
#endif

			// vsync paces the loop when on; otherwise refresh_rate does (0 = uncapped)
			if (!has_drawable_area)
			{
				// nothing else paces a minimized window once present() is skipped
				std::this_thread::sleep_for(minimized_idle_sleep);
			}
			else if (!m_config.graphics.vsync && m_config.graphics.refresh_rate > 0)
			{
				// advance the absolute grid by one frame and sleep to it; resync to now if we fell behind,
				// so a slow frame or a just-changed cap never bursts to catch up
				const auto target = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
					std::chrono::duration<double>(1.0 / m_config.graphics.refresh_rate));
				next_frame_deadline += target;
				const auto now = std::chrono::steady_clock::now();
				if (next_frame_deadline < now)
				{
#ifdef DEF_CLAUDE_TESTING
					frame_timing::get().add(frame_section::pacing_lost, now - next_frame_deadline);
					frame_timing::get().note(frame_mark::pacing_resyncs);
#endif
					next_frame_deadline = now;
				}
				else
				{
					// a plain sleep_until wakes on the 15.6 ms timer quantum, which held menus at ~40 fps
					hb::shared::util::precise_sleep_until(next_frame_deadline);
#ifdef DEF_CLAUDE_TESTING
					frame_timing::get().add(frame_section::pacing_late,
					                        std::chrono::steady_clock::now() - next_frame_deadline);
#endif
				}
			}
#ifdef DEF_CLAUDE_TESTING
			lap.split(frame_section::pacing);
#endif
		}

		m_game.close_network();
		release_rounded_shapes(); // their textures belong to the renderer, which outlives this call
		hb::shared::net::tcp_socket::shutdown();
		log::info("clean exit after {} frames", frames_rendered);
		return 0;
	}

} // namespace hb::client
