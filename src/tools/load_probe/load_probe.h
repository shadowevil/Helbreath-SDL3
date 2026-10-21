#pragma once

#include "shared/util/claude_testing.h"

#include "occupancy_grid.h"

#include "shared/net/connection.h"
#include "shared/net/protocol.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <latch>
#include <limits>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#ifdef DEF_CLAUDE_TESTING

namespace hb::tools
{
	// N headless clients against running login + world servers, timing the server clock probe (the ping the
	// Settings System tab shows) and a movement step as the population grows. Each timed phase logs one RESULT line.
	class load_probe
	{
	public:
		// load_probe --login-port <p> [--bots <n>] [--idle-seconds <s>] [--walk-seconds <s>]
		//            [--spread-seconds <s>] [--map-dir <dir>] [--prefix <ab>]
		static int run(const std::vector<std::string>& arguments);

	private:
		using clock_type = std::chrono::steady_clock;
		using connection = hb::shared::net::connection;
		using message = hb::shared::net::message;

		// arguments: the login port has NO default, so the probe can never fall back into the live world
		// (design/bugs/0011, the same lesson handoff_probe learned)
		static constexpr std::string_view default_prefix = "lp";
		static constexpr std::string_view default_map_dir = "maps";
		static constexpr int default_bot_count = 1;
		static constexpr int max_bot_count = 9999;          // a bot's name carries four digits
		static constexpr std::size_t max_prefix_length = 5; // prefix + 'a' + four digits must fit account_name_size (10)
		static constexpr std::int64_t max_port = std::numeric_limits<std::uint16_t>::max();
		static constexpr double default_idle_seconds = 20.0;
		static constexpr double default_walk_seconds = 20.0;
		static constexpr double default_spread_seconds = 120.0;
		static constexpr std::size_t flag_and_value = 2; // arguments come in flag/value pairs

		// the bots' accounts and characters
		static constexpr std::string_view loopback_host = "127.0.0.1";
		static constexpr std::string_view bot_password = "loadpass";
		static constexpr std::string_view bot_email = "load@example.test";
		// a valid new character: three stats take two creation points each and four take one
		static constexpr std::uint8_t stat_major = hb::shared::net::character_stat_base + 2;
		static constexpr std::uint8_t stat_minor = hb::shared::net::character_stat_base + 1;
		static constexpr std::array<std::uint8_t, hb::shared::net::character_stat_count> new_character_stats{
			stat_major, stat_major, stat_major, stat_minor, stat_minor, stat_minor, stat_minor};
		static constexpr std::string_view map_extension = ".map";

		// Worker threads: one thread polling a thousand sockets takes milliseconds per pass - the size of the
		// thing being measured - so each worker owns a slice of the bots from login to the end.
		static constexpr int bots_per_thread = 125;
		static constexpr int max_worker_threads = 8;

		// cadence and timeouts
		static constexpr double request_timeout_seconds = 30.0; // a login is a PBKDF2 verify; generous under load
		static constexpr double probe_interval_seconds = 0.5;   // each bot probes the server clock this often
		static constexpr double step_interval_seconds = 0.6;    // each bot steps this often while measured - clear of the cooldown
		static constexpr double spread_step_interval_seconds = 0.4; // forming the crowd is not measured, so it goes a little faster
		static constexpr double reply_timeout_seconds = 5.0;    // a probe or step unanswered by then is counted lost
		static constexpr double settle_seconds = 1.0;           // quiet time between the spread and the first measured phase
		static constexpr double min_spread_seconds = 15.0;      // the crowd keeps relaxing this long even once nothing is stacked
		static constexpr auto spread_poll_interval = std::chrono::milliseconds(500); // the main thread's check on the spread

		// THE CROWD: a disk sized so this fraction of its tiles holds a bot - dense enough that most bots see most
		// others, loose enough that nearly every bot has a free tile to step to
		static constexpr double crowd_occupancy = 0.5;
		// the world server's entity interest radius (world_runtime.cpp aoi_radius_tiles, Chebyshev) - mirrored here
		// only to REPORT how many bots each bot can see; nothing is decided from it
		static constexpr int aoi_radius_tiles = 20;
		static constexpr int direction_count = 8;

		// Every wait is drawn from [0.5, 1.5) of its interval: a fixed cadence lands every probe at one phase of
		// the server's OS-timer sleep and reports that phase as the whole distribution.
		static constexpr double jitter_low = 0.5;
		static constexpr double jitter_high = 1.5;
		static constexpr std::uint32_t jitter_seed = 1999;

		// reporting: one reject slot per move_reject_reason
		static constexpr std::size_t reject_reason_count =
			static_cast<std::size_t>(hb::shared::net::move_reject_reason::action_recovery) + 1;
		static constexpr double fraction_p50 = 0.50;
		static constexpr double fraction_p90 = 0.90;
		static constexpr double fraction_p99 = 0.99;
		static constexpr double fraction_max = 1.0;
		static constexpr double rounding_half = 0.5;

		struct settings
		{
			std::uint16_t login_port = 0;
			int bot_count = default_bot_count;
			double idle_seconds = default_idle_seconds;
			double walk_seconds = default_walk_seconds;
			double spread_seconds = default_spread_seconds;
			std::string map_dir{default_map_dir};
			std::string prefix{default_prefix};
		};

		// What a bot does on each pass.
		enum class bot_mode : std::uint8_t
		{
			park,   // read and track replies, send nothing
			spread, // free-tile wander, no probes
			idle,   // clock probes
			walk,   // clock probes + free-tile wander
		};

		// Where the whole run is. Workers poll it; the main thread advances it.
		enum class run_stage : std::uint8_t
		{
			logging_in, // every bot logs in and claims its world ticket
			spread,     // the bots wander into a crowd around their mean spawn
			settle,     // nothing sent, so the last in-flight steps are answered
			measure,    // the timed idle phase, then the timed walk phase
			abort,
		};

		// One request awaiting its answer: a clock probe (token) or a step (sequence).
		struct pending_reply
		{
			bool active = false;
			std::uint32_t token = 0;
			clock_type::time_point sent{};
		};

		struct bot
		{
			connection conn;
			bool alive = true;
			std::string map_name;
			int x = 0;
			int y = 0;
			int step_x = 0; // destination of the in-flight step (claimed in the grid), adopted on its confirm
			int step_y = 0;
			std::uint16_t next_sequence = 0;
			std::uint32_t next_token = 0;
			pending_reply probe;
			pending_reply step;
			clock_type::time_point next_probe_at{};
			clock_type::time_point next_step_at{};
			std::mt19937 jitter{jitter_seed}; // reseeded per bot at each phase, so no two bots share a sequence
		};

		struct phase_stats
		{
			std::vector<double> probe_ms;
			std::vector<double> step_ms;
			std::size_t probes_lost = 0;
			std::size_t steps_lost = 0;
			std::array<std::size_t, reject_reason_count> rejects{};
			std::size_t messages_in = 0;
			double loop_mean_ms = 0.0; // merged: the WORST worker's mean pass
			double loop_max_ms = 0.0;
		};

		// Where the timed phases start and end, shared by every worker.
		struct phase_schedule
		{
			clock_type::time_point idle_start{};
			clock_type::time_point walk_start{};
			clock_type::time_point end{};
		};

		// Everything the main thread shares with the workers. Every field is written BEFORE `stage` is stored and
		// read only after the new stage is loaded, so no worker sees one half-written.
		struct run_control
		{
			explicit run_control(int threads)
				: logged_in(threads)
			{
			}

			std::latch logged_in;
			std::atomic<run_stage> stage{run_stage::logging_in};
			occupancy_grid* grid = nullptr;
			int center_x = 0;
			int center_y = 0;
			double crowd_radius = 0.0;
			clock_type::time_point spread_start{};
			phase_schedule schedule;
		};

		struct worker_slice
		{
			int first_index = 0;
			int count = 0;
			std::vector<bot> bots;
			phase_stats spread;
			phase_stats idle;
			phase_stats walk;
			std::int64_t sum_x = 0;
			std::int64_t sum_y = 0;
			int min_x = std::numeric_limits<int>::max();
			int max_x = std::numeric_limits<int>::min();
			int min_y = std::numeric_limits<int>::max();
			int max_y = std::numeric_limits<int>::min();
			bool single_map = true;
		};

		// arguments
		static std::optional<settings> parse_arguments(const std::vector<std::string>& arguments);
		static bool parse_number(std::string_view text, double& out);
		static bool parse_integer(std::string_view text, std::int64_t minimum, std::int64_t maximum, std::int64_t& out);

		// the run and its workers
		static int run_load(const settings& run);
		static void run_worker(const settings& run, worker_slice& slice, run_control& control);
		static void prepare_phase(std::vector<bot>& bots, int first_index, int total_bots, clock_type::time_point start,
		                          double step_interval);
		template <typename keep_going_type>
		static phase_stats serve(std::vector<bot>& bots, bot_mode mode, run_control& control, keep_going_type keep_going);

		// logging a bot in
		static std::optional<bot> log_in_bot(const settings& run, int index, std::vector<bot>& entered,
		                                     std::vector<message>& scratch);
		static std::optional<connection> connect_to(const std::string& host, std::uint16_t port);
		// Sends `outgoing` and waits for its response; with `report`, logs "RESULT <label> <code>" for a verify script
		// (the first bot only, so a large ramp does not flood the log).
		template <typename response_type, typename request_type>
		static std::optional<response_type> request(connection& conn, const request_type& outgoing, std::vector<bot>& entered,
		                                            std::vector<message>& scratch, std::string_view label, bool report);
		static void drain(std::vector<bot>& bots, std::vector<message>& scratch);

		// one bot's pass
		static void service_bot(bot& player, bot_mode mode, phase_stats& stats, std::vector<message>& received,
		                        run_control& control);
		static bool claim_free_step(bot& player, run_control& control, int& out_dx, int& out_dy);
		static void queue_step(bot& player, int dx, int dy);

		// the crowd
		static int count_stacked_tiles(const occupancy_grid& grid);
		static void log_crowd(const occupancy_grid& grid, const run_control& control, std::size_t entered);

		// reporting
		static void merge_into(phase_stats& total, const phase_stats& part);
		static std::string format_rejects(const phase_stats& stats);
		static void report(std::string_view phase, int bots, std::size_t alive, int threads, double seconds,
		                   const phase_stats& stats);
		static double percentile(std::vector<double> samples, double fraction);

		// time
		static clock_type::duration seconds_to_duration(double seconds);
		static double milliseconds_between(clock_type::time_point from, clock_type::time_point to);
		static double seconds_between(clock_type::time_point from, clock_type::time_point to);
	};
} // namespace hb::tools

#endif // DEF_CLAUDE_TESTING
