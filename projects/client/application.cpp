#include "application.h"

#include "shared/game/version.h"
#include "shared/util/log.h"

#include <charconv>
#include <chrono>
#include <string_view>
#include <vector>

namespace hb::client
{
namespace
{

// Simulation tick rate. Placeholder until the timing analysis pins down the original's
// authentic update cadence (docs/analysis); rendering interpolates between ticks either way.
constexpr double simulation_hz = 60.0;
constexpr double simulation_step_seconds = 1.0 / simulation_hz;

// After a stall (debugger break, window drag), cap how many catch-up steps run in one
// frame and drop the rest of the lag instead of spiraling.
constexpr int max_updates_per_frame = 5;

} // namespace

application_config parse_arguments(int argc, char** argv)
{
	application_config config;
	for (int i = 1; i < argc; ++i)
	{
		const std::string_view argument{argv[i]};
		if (argument == "--frames")
		{
			if (i + 1 >= argc)
			{
				log::warning("--frames requires a value");
				continue;
			}
			const std::string_view value{argv[++i]};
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

	std::vector<event> events;
	auto previous_time = std::chrono::steady_clock::now();
	double accumulator_seconds = 0.0;
	std::int64_t frames_rendered = 0;

	bool running = true;
	while (running)
	{
		events.clear();
		m_window.poll_events(events);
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
		accumulator_seconds += std::chrono::duration<double>(current_time - previous_time).count();
		previous_time = current_time;

		int updates_this_frame = 0;
		while (accumulator_seconds >= simulation_step_seconds && updates_this_frame < max_updates_per_frame)
		{
			m_game.update(simulation_step_seconds);
			accumulator_seconds -= simulation_step_seconds;
			++updates_this_frame;
		}
		if (updates_this_frame == max_updates_per_frame)
		{
			accumulator_seconds = 0.0;
		}

		const double interpolation_alpha = accumulator_seconds / simulation_step_seconds;
		m_game.render(m_renderer, interpolation_alpha);
		m_renderer.present();

		++frames_rendered;
		if (m_config.frame_limit != run_until_closed && frames_rendered >= m_config.frame_limit)
		{
			running = false;
		}
	}

	log::info("clean exit after {} frames", frames_rendered);
	return 0;
}

} // namespace hb::client
