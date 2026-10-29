// load_probe - N headless clients against running login + world servers, timing what a player feels as the
// population grows. The measuring loop never sleeps: a Windows sleep (~15.6 ms) would bury what it measures.

#include "load_probe.h"

#include "occupancy_grid.h"

#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include "shared/game/direction.h"
#include "shared/game/map_file.h"
#include "shared/net/connection.h"
#include "shared/net/protocol.h"
#include "shared/net/tcp_socket.h"
#include "tools/common/map_lookup.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef DEF_CLAUDE_TESTING

namespace hb::tools
{
	int load_probe::run(const std::vector<std::string>& arguments)
	{
		const auto parsed = parse_arguments(arguments);
		if (!parsed.has_value())
		{
			return 1;
		}
		if (!hb::shared::net::tcp_socket::startup())
		{
			hb::log::error("load: socket startup failed");
			return 1;
		}
		const int code = run_load(*parsed);
		hb::shared::net::tcp_socket::shutdown();
		return code;
	}

	load_probe::clock_type::duration load_probe::seconds_to_duration(double seconds)
	{
		return std::chrono::duration_cast<clock_type::duration>(std::chrono::duration<double>(seconds));
	}

	double load_probe::milliseconds_between(clock_type::time_point from, clock_type::time_point to)
	{
		return std::chrono::duration<double, std::milli>(to - from).count();
	}

	double load_probe::seconds_between(clock_type::time_point from, clock_type::time_point to)
	{
		return milliseconds_between(from, to) / std::milli::den;
	}

	double load_probe::percentile(std::vector<double> samples, double fraction)
	{
		if (samples.empty())
		{
			return 0.0;
		}
		std::sort(samples.begin(), samples.end());
		const auto index =
			static_cast<std::size_t>(fraction * static_cast<double>(samples.size() - 1) + rounding_half);
		return samples[std::min(index, samples.size() - 1)];
	}

	std::optional<load_probe::connection> load_probe::connect_to(const std::string& host, std::uint16_t port)
	{
		hb::shared::net::tcp_socket socket;
		if (!socket.connect(host, port))
		{
			return std::nullopt;
		}
		return connection(std::move(socket));
	}

	// Keeps a worker's already-entered bots drained while it logs in more, so a long ramp cannot fill a receive
	// window and back the server's sends up behind it. Nothing is measured here - no step is in flight yet.
	void load_probe::drain(std::vector<bot>& bots, std::vector<message>& scratch)
	{
		for (bot& entered : bots)
		{
			if (!entered.alive)
			{
				continue;
			}
			scratch.clear();
			if (!entered.conn.pump_receive(scratch) || !entered.conn.flush())
			{
				entered.alive = false;
			}
		}
	}

	// Sends a request and waits for its typed response, draining the entered bots while it waits.
	template <typename response_type, typename request_type>
	std::optional<response_type> load_probe::request(connection& conn, const request_type& outgoing,
	                                                 std::vector<bot>& entered, std::vector<message>& scratch,
	                                                 std::string_view label, bool report)
	{
		conn.queue_message(outgoing.serialize());
		const auto deadline = clock_type::now() + seconds_to_duration(request_timeout_seconds);
		std::vector<message> received;
		while (clock_type::now() < deadline)
		{
			if (!conn.flush())
			{
				return std::nullopt;
			}
			received.clear();
			// Frames that arrived together with the close still count: a refused build is answered, then closed, so
			// the reply and the end of the stream land in one read (HB-0573).
			const bool alive = conn.pump_receive(received);
			for (const auto& incoming : received)
			{
				auto response = response_type::deserialize(incoming);
				if (response.has_value())
				{
					if (report)
					{
						hb::log::info("RESULT {} {}", label, static_cast<int>(response->result));
					}
					return response;
				}
			}
			if (!alive)
			{
				return std::nullopt;
			}
			drain(entered, scratch);
			std::this_thread::yield();
		}
		return std::nullopt;
	}

	std::optional<load_probe::bot> load_probe::log_in_bot(const settings& run, int index, std::vector<bot>& entered,
	                                                      std::vector<message>& scratch)
	{
		using namespace hb::shared::net;

		const std::string number = std::format("{:04}", index + 1);
		const bool report = index == 0; // RESULT lines for the first bot only
		const std::string account = run.prefix + "a" + number;
		const std::string character = run.prefix + "c" + number;

		auto login = connect_to(std::string{loopback_host}, run.login_port);
		if (!login.has_value())
		{
			hb::log::error("load: cannot connect to login server at {}:{}", loopback_host, run.login_port);
			return std::nullopt;
		}

		// account (idempotent: name_taken means an earlier run created it)
		account_create_request account_request;
		account_request.name = account;
		account_request.password = bot_password;
		account_request.email = bot_email;
		account_request.build = make_build_token(account_create_request::id);
		const auto account_reply = request<account_create_response>(*login, account_request, entered, scratch,
		                                                             "account_create_response", report);
		if (!account_reply.has_value() || (account_reply->result != account_create_result::ok &&
		                                   account_reply->result != account_create_result::name_taken))
		{
			hb::log::error("load: account '{}' could not be created", account);
			return std::nullopt;
		}

		const auto login_reply = request<login_response>(
			*login, login_request{account, std::string{bot_password}, make_build_token(login_request::id)}, entered, scratch,
			"login_response", report);
		if (!login_reply.has_value() || login_reply->result != login_result::ok)
		{
			hb::log::error("load: login failed for '{}'", account);
			return std::nullopt;
		}

		const bool has_character = std::any_of(login_reply->characters.begin(), login_reply->characters.end(),
		                                       [&](const auto& summary) { return summary.name == character; });
		if (!has_character)
		{
			character_create_request create;
			create.account = account;
			create.password = bot_password;
			create.name = character;
			// appearance_colors ids start at 1 (0 is never valid), so id 1 is a row every world holds
			constexpr std::uint8_t first_palette_id = 1;
			create.look.skin = first_palette_id;
			create.look.hair_color = first_palette_id;
			create.look.underwear_color = first_palette_id;
			create.build = make_build_token(character_create_request::id);
			create.stats = new_character_stats;
			const auto create_reply = request<character_create_response>(*login, create, entered, scratch,
			                                                             "character_create_response", report);
			if (!create_reply.has_value() || create_reply->result != character_create_result::ok)
			{
				hb::log::error("load: character '{}' could not be created (result {})", character,
				               create_reply.has_value() ? static_cast<int>(create_reply->result) : -1);
				return std::nullopt;
			}
		}

		const auto enter_request =
			enter_game_request{account, std::string{bot_password}, character, make_build_token(enter_game_request::id)};
		const auto enter = request<enter_game_response>(*login, enter_request, entered, scratch, "enter_game_response", report);
		if (!enter.has_value() || enter->result != enter_game_result::ok)
		{
			hb::log::error("load: enter-game denied for '{}' (result {})", character,
			               enter.has_value() ? static_cast<int>(enter->result) : -1);
			return std::nullopt;
		}
		login->close();

		auto world = connect_to(enter->world_host, enter->world_port);
		if (!world.has_value())
		{
			hb::log::error("load: cannot connect to world server at {}:{}", enter->world_host, enter->world_port);
			return std::nullopt;
		}
		world_enter_request world_request;
		world_request.character = character;
		world_request.ticket = enter->ticket;
		world_request.build = make_build_token(world_enter_request::id);
		const auto spawn = request<world_enter_response>(*world, world_request, entered, scratch, "world_enter_response", report);
		if (!spawn.has_value() || spawn->result != world_enter_result::ok)
		{
			hb::log::error("load: world entry denied for '{}'", character);
			return std::nullopt;
		}

		bot joined{.conn = std::move(*world)};
		joined.map_name = spawn->map_name;
		joined.x = spawn->x;
		joined.y = spawn->y;
		return joined;
	}

	void load_probe::queue_step(bot& player, int dx, int dy)
	{
		hb::shared::net::move_request move;
		move.sequence = ++player.next_sequence;
		move.from_x = static_cast<std::int16_t>(player.x);
		move.from_y = static_cast<std::int16_t>(player.y);
		move.to_x = static_cast<std::int16_t>(player.x + dx);
		move.to_y = static_cast<std::int16_t>(player.y + dy);
		move.direction = static_cast<std::uint8_t>(hb::shared::game::direction_from_delta(dx, dy));
		move.running = 0;
		player.conn.queue_message(move.serialize());
		player.step_x = player.x + dx;
		player.step_y = player.y + dy;
		player.step.token = move.sequence;
	}

	// Claims a free neighbouring tile for the next step: random inside the crowd's disk, nearest the centre first
	// outside it. False when every neighbour is blocked or taken - the bot waits for the next pass.
	bool load_probe::claim_free_step(bot& player, run_control& control, int& out_dx, int& out_dy)
	{
		std::array<int, direction_count> order{};
		for (int facing = 0; facing < direction_count; ++facing)
		{
			order[static_cast<std::size_t>(facing)] = facing;
		}
		const auto distance_squared = [&control](int x, int y)
		{
			const double dx = static_cast<double>(x - control.center_x);
			const double dy = static_cast<double>(y - control.center_y);
			return dx * dx + dy * dy;
		};
		if (distance_squared(player.x, player.y) > control.crowd_radius * control.crowd_radius)
		{
			std::sort(order.begin(), order.end(),
			          [&](int a, int b)
			          {
				          const auto da = hb::shared::game::direction_delta(static_cast<hb::shared::game::direction>(a));
				          const auto db = hb::shared::game::direction_delta(static_cast<hb::shared::game::direction>(b));
				          return distance_squared(player.x + da.dx, player.y + da.dy) <
				                 distance_squared(player.x + db.dx, player.y + db.dy);
			          });
		}
		else
		{
			std::shuffle(order.begin(), order.end(), player.jitter);
		}
		for (int facing : order)
		{
			const auto delta = hb::shared::game::direction_delta(static_cast<hb::shared::game::direction>(facing));
			if (control.grid->try_claim(player.x + delta.dx, player.y + delta.dy))
			{
				out_dx = delta.dx;
				out_dy = delta.dy;
				return true;
			}
		}
		return false;
	}

	// One pass over one bot: read and time its replies, expire what went unanswered, then send whatever its mode
	// has due. The send is timestamped immediately before the flush that puts it on the wire.
	void load_probe::service_bot(bot& player, bot_mode mode, phase_stats& stats, std::vector<message>& received,
	                             run_control& control)
	{
		using namespace hb::shared::net;

		received.clear();
		if (!player.conn.pump_receive(received))
		{
			player.alive = false;
			return;
		}
		occupancy_grid* grid = control.grid;
		const auto arrived = clock_type::now();
		stats.messages_in += received.size();
		for (const auto& incoming : received)
		{
			const auto id = peek_message_id(incoming);
			if (!id.has_value())
			{
				continue;
			}
			if (*id == message_id::server_time_response)
			{
				const auto reply = server_time_response::deserialize(incoming);
				if (reply.has_value() && player.probe.active && reply->client_token == player.probe.token)
				{
					stats.probe_ms.push_back(milliseconds_between(player.probe.sent, arrived));
					player.probe.active = false;
				}
			}
			else if (*id == message_id::move_confirm)
			{
				const auto reply = move_confirm::deserialize(incoming);
				if (reply.has_value() && player.step.active && reply->sequence == player.step.token)
				{
					stats.step_ms.push_back(milliseconds_between(player.step.sent, arrived));
					if (grid != nullptr)
					{
						grid->release(player.x, player.y); // the destination was claimed when the step was sent
					}
					player.x = player.step_x;
					player.y = player.step_y;
					player.step.active = false;
				}
			}
			else if (*id == message_id::move_reject)
			{
				const auto reply = move_reject::deserialize(incoming);
				if (reply.has_value() && player.step.active && reply->sequence == player.step.token)
				{
					stats.step_ms.push_back(milliseconds_between(player.step.sent, arrived));
					if (grid != nullptr)
					{
						grid->release(player.step_x, player.step_y);
						if (reply->x != player.x || reply->y != player.y)
						{
							grid->release(player.x, player.y);
							grid->add(reply->x, reply->y);
						}
					}
					player.x = reply->x;
					player.y = reply->y;
					const auto reason = std::min(static_cast<std::size_t>(reply->reason), reject_reason_count - 1);
					++stats.rejects[reason];
					player.step.active = false;
				}
			}
		}

		if (player.probe.active && milliseconds_between(player.probe.sent, arrived) >
		                               reply_timeout_seconds * std::milli::den)
		{
			++stats.probes_lost;
			player.probe.active = false;
		}
		if (player.step.active && milliseconds_between(player.step.sent, arrived) >
		                              reply_timeout_seconds * std::milli::den)
		{
			++stats.steps_lost;
			if (grid != nullptr)
			{
				grid->release(player.step_x, player.step_y); // assume it never happened
			}
			player.step.active = false;
		}

		std::uniform_real_distribution<double> spread(jitter_low, jitter_high);
		bool queued_probe = false;
		bool queued_step = false;
		const bool probing = mode == bot_mode::idle || mode == bot_mode::walk;
		if (probing && !player.probe.active && arrived >= player.next_probe_at)
		{
			server_time_request probe_request;
			probe_request.client_token = ++player.next_token;
			player.conn.queue_message(probe_request.serialize());
			player.probe.token = probe_request.client_token;
			player.next_probe_at = arrived + seconds_to_duration(probe_interval_seconds * spread(player.jitter));
			queued_probe = true;
		}
		const bool stepping = (mode == bot_mode::walk || mode == bot_mode::spread) && grid != nullptr;
		if (stepping && !player.step.active && arrived >= player.next_step_at)
		{
			int dx = 0;
			int dy = 0;
			if (claim_free_step(player, control, dx, dy))
			{
				queue_step(player, dx, dy);
				queued_step = true;
			}
			const double interval = mode == bot_mode::walk ? step_interval_seconds : spread_step_interval_seconds;
			player.next_step_at = arrived + seconds_to_duration(interval * spread(player.jitter));
		}

		const auto sent = clock_type::now();
		if (!player.conn.flush())
		{
			player.alive = false;
			return;
		}
		if (queued_probe)
		{
			player.probe.active = true;
			player.probe.sent = sent;
		}
		if (queued_step)
		{
			player.step.active = true;
			player.step.sent = sent;
		}
	}

	// Readies a worker's bots for a phase. Offsets use each bot's GLOBAL index so the whole population spreads
	// evenly across one interval; a step still in flight is left alone, since its reply still squares the grid.
	void load_probe::prepare_phase(std::vector<bot>& bots, int first_index, int total_bots, clock_type::time_point start,
	                               double step_interval)
	{
		const double population = static_cast<double>(std::max(1, total_bots));
		for (std::size_t index = 0; index < bots.size(); ++index)
		{
			const auto global_index = static_cast<std::uint32_t>(first_index) + static_cast<std::uint32_t>(index);
			const double offset = static_cast<double>(global_index) / population;
			bots[index].next_probe_at = start + seconds_to_duration(probe_interval_seconds * offset);
			bots[index].next_step_at = start + seconds_to_duration(step_interval * offset);
			bots[index].probe.active = false;
			bots[index].jitter.seed(jitter_seed + global_index);
		}
	}

	// Serves a worker's bots in one mode until `keep_going` says stop, timing its own passes. It yields and never
	// sleeps: a Windows sleep is only as fine as the timer (about 15.6 ms), which would bury what is measured.
	template <typename keep_going_type>
	load_probe::phase_stats load_probe::serve(std::vector<bot>& bots, bot_mode mode, run_control& control,
	                                          keep_going_type keep_going)
	{
		phase_stats stats;
		std::vector<message> received;
		std::size_t iterations = 0;
		const auto started = clock_type::now();
		auto last_iteration = started;
		while (true)
		{
			const auto now = clock_type::now();
			if (!keep_going(now))
			{
				stats.loop_mean_ms =
					iterations == 0 ? 0.0 : milliseconds_between(started, now) / static_cast<double>(iterations);
				break;
			}
			stats.loop_max_ms = std::max(stats.loop_max_ms, milliseconds_between(last_iteration, now));
			last_iteration = now;
			++iterations;
			for (bot& player : bots)
			{
				if (player.alive)
				{
					service_bot(player, mode, stats, received, control);
				}
			}
			std::this_thread::yield();
		}
		return stats;
	}

	void load_probe::run_worker(const settings& run, worker_slice& slice, run_control& control)
	{
		std::vector<message> scratch;
		slice.bots.reserve(static_cast<std::size_t>(slice.count));
		for (int offset = 0; offset < slice.count; ++offset)
		{
			auto joined = log_in_bot(run, slice.first_index + offset, slice.bots, scratch);
			if (!joined.has_value())
			{
				break;
			}
			slice.sum_x += joined->x;
			slice.sum_y += joined->y;
			slice.min_x = std::min(slice.min_x, joined->x);
			slice.max_x = std::max(slice.max_x, joined->x);
			slice.min_y = std::min(slice.min_y, joined->y);
			slice.max_y = std::max(slice.max_y, joined->y);
			if (!slice.bots.empty() && joined->map_name != slice.bots.front().map_name)
			{
				slice.single_map = false;
			}
			slice.bots.push_back(std::move(*joined));
		}
		control.logged_in.count_down();

		const auto while_stage = [&control](run_stage expected)
		{ return [&control, expected](clock_type::time_point) { return control.stage.load() == expected; }; };
		const auto until = [](clock_type::time_point deadline)
		{ return [deadline](clock_type::time_point now) { return now < deadline; }; };

		static_cast<void>(serve(slice.bots, bot_mode::park, control, while_stage(run_stage::logging_in)));
		if (control.stage.load() != run_stage::spread)
		{
			return; // aborted before the spread
		}

		for (const bot& player : slice.bots)
		{
			control.grid->add(player.x, player.y);
		}
		prepare_phase(slice.bots, slice.first_index, run.bot_count, control.spread_start, spread_step_interval_seconds);
		slice.spread = serve(slice.bots, bot_mode::spread, control, while_stage(run_stage::spread));

		static_cast<void>(serve(slice.bots, bot_mode::park, control, while_stage(run_stage::settle)));
		if (control.stage.load() != run_stage::measure)
		{
			return;
		}

		const phase_schedule& schedule = control.schedule;
		prepare_phase(slice.bots, slice.first_index, run.bot_count, schedule.idle_start, step_interval_seconds);
		slice.idle = serve(slice.bots, bot_mode::idle, control, until(schedule.walk_start));
		prepare_phase(slice.bots, slice.first_index, run.bot_count, schedule.walk_start, step_interval_seconds);
		slice.walk = serve(slice.bots, bot_mode::walk, control, until(schedule.end));
	}

	// How many tiles the grid believes hold two or more bots.
	int load_probe::count_stacked_tiles(const occupancy_grid& grid)
	{
		int stacked = 0;
		for (int y = 0; y < grid.map().height; ++y)
		{
			for (int x = 0; x < grid.map().width; ++x)
			{
				if (grid.count(x, y) > 1)
				{
					++stacked;
				}
			}
		}
		return stacked;
	}

	// Logs how packed the crowd really is, from the grid: its extent, and how many of the other bots each bot has
	// inside the world server's interest radius (a summed-area table makes each window count constant-time).
	void load_probe::log_crowd(const occupancy_grid& grid, const run_control& control, std::size_t entered)
	{
		const int width = grid.map().width;
		const int height = grid.map().height;
		std::vector<std::int64_t> summed(static_cast<std::size_t>(width + 1) * static_cast<std::size_t>(height + 1), 0);
		const auto at = [width](int x, int y)
		{ return static_cast<std::size_t>(y) * static_cast<std::size_t>(width + 1) + static_cast<std::size_t>(x); };
		int min_x = std::numeric_limits<int>::max();
		int max_x = std::numeric_limits<int>::min();
		int min_y = std::numeric_limits<int>::max();
		int max_y = std::numeric_limits<int>::min();
		for (int y = 0; y < height; ++y)
		{
			for (int x = 0; x < width; ++x)
			{
				const int here = grid.count(x, y);
				summed[at(x + 1, y + 1)] = here + summed[at(x, y + 1)] + summed[at(x + 1, y)] - summed[at(x, y)];
				if (here > 0)
				{
					min_x = std::min(min_x, x);
					max_x = std::max(max_x, x);
					min_y = std::min(min_y, y);
					max_y = std::max(max_y, y);
				}
			}
		}
		std::int64_t bots_counted = 0;
		std::int64_t seen_total = 0;
		std::int64_t seen_least = std::numeric_limits<std::int64_t>::max();
		for (int y = 0; y < height; ++y)
		{
			for (int x = 0; x < width; ++x)
			{
				const int here = grid.count(x, y);
				if (here == 0)
				{
					continue;
				}
				const int left = std::max(0, x - aoi_radius_tiles);
				const int top = std::max(0, y - aoi_radius_tiles);
				const int right = std::min(width, x + aoi_radius_tiles + 1);
				const int bottom = std::min(height, y + aoi_radius_tiles + 1);
				const std::int64_t in_window = summed[at(right, bottom)] - summed[at(left, bottom)] - summed[at(right, top)] + summed[at(left, top)];
				const std::int64_t others = in_window - 1;
				bots_counted += here;
				seen_total += others * here;
				seen_least = std::min(seen_least, others);
			}
		}
		if (bots_counted == 0)
		{
			hb::log::info("load: crowd: empty");
			return;
		}
		hb::log::info("load: crowd: {} bot(s) in x {}..{} y {}..{} (disk radius {:.0f} around ({},{})); each sees mean {:.0f} / "
		              "min {} of the other {} inside the {}-tile interest radius",
		              bots_counted, min_x, max_x, min_y, max_y, control.crowd_radius, control.center_x, control.center_y,
		              static_cast<double>(seen_total) / static_cast<double>(bots_counted), seen_least,
		              entered == 0 ? 0 : entered - 1, aoi_radius_tiles);
	}

	void load_probe::merge_into(phase_stats& total, const phase_stats& part)
	{
		total.probe_ms.insert(total.probe_ms.end(), part.probe_ms.begin(), part.probe_ms.end());
		total.step_ms.insert(total.step_ms.end(), part.step_ms.begin(), part.step_ms.end());
		total.probes_lost += part.probes_lost;
		total.steps_lost += part.steps_lost;
		for (std::size_t reason = 0; reason < reject_reason_count; ++reason)
		{
			total.rejects[reason] += part.rejects[reason];
		}
		total.messages_in += part.messages_in;
		total.loop_mean_ms = std::max(total.loop_mean_ms, part.loop_mean_ms);
		total.loop_max_ms = std::max(total.loop_max_ms, part.loop_max_ms);
	}

	std::string load_probe::format_rejects(const phase_stats& stats)
	{
		std::string rejects;
		for (std::size_t reason = 0; reason < reject_reason_count; ++reason)
		{
			if (stats.rejects[reason] != 0)
			{
				rejects += std::format("{}r{}:{}", rejects.empty() ? "" : ",", reason, stats.rejects[reason]);
			}
		}
		return rejects.empty() ? "none" : rejects;
	}

	void load_probe::report(std::string_view phase, int bots, std::size_t alive, int threads, double seconds,
	                        const phase_stats& stats)
	{
		const double messages_per_second = seconds > 0.0 ? static_cast<double>(stats.messages_in) / seconds : 0.0;
		hb::log::info("RESULT phase={} bots={} alive={} threads={} probe_n={} probe_p50={:.2f} probe_p90={:.2f} "
		              "probe_p99={:.2f} probe_max={:.2f} probe_lost={} step_n={} step_p50={:.2f} step_p90={:.2f} "
		              "step_p99={:.2f} step_max={:.2f} step_lost={} rejects={} msgs_in_per_s={:.0f} "
		              "loop_mean_ms={:.3f} loop_max_ms={:.2f}",
		              phase, bots, alive, threads, stats.probe_ms.size(), percentile(stats.probe_ms, fraction_p50),
		              percentile(stats.probe_ms, fraction_p90), percentile(stats.probe_ms, fraction_p99),
		              percentile(stats.probe_ms, fraction_max), stats.probes_lost, stats.step_ms.size(),
		              percentile(stats.step_ms, fraction_p50), percentile(stats.step_ms, fraction_p90),
		              percentile(stats.step_ms, fraction_p99), percentile(stats.step_ms, fraction_max), stats.steps_lost,
		              format_rejects(stats), messages_per_second, stats.loop_mean_ms, stats.loop_max_ms);
	}

	// The whole text must be a number, and not a negative one.
	bool load_probe::parse_number(std::string_view text, double& out)
	{
		double value = 0.0;
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
		if (error != std::errc{} || end != text.data() + text.size() || value < 0.0)
		{
			return false;
		}
		out = value;
		return true;
	}

	// The whole text must be a decimal integer within [minimum, maximum].
	bool load_probe::parse_integer(std::string_view text, std::int64_t minimum, std::int64_t maximum, std::int64_t& out)
	{
		std::int64_t value = 0;
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
		if (error != std::errc{} || end != text.data() + text.size() || value < minimum || value > maximum)
		{
			return false;
		}
		out = value;
		return true;
	}

	std::optional<load_probe::settings> load_probe::parse_arguments(const std::vector<std::string>& arguments)
	{
		settings run;
		for (std::size_t index = 0; index + 1 < arguments.size(); index += flag_and_value)
		{
			const std::string& flag = arguments[index];
			const std::string& value = arguments[index + 1];
			std::int64_t integer = 0;
			if (flag == "--login-port" && parse_integer(value, 1, max_port, integer))
			{
				run.login_port = static_cast<std::uint16_t>(integer);
			}
			else if (flag == "--bots" && parse_integer(value, 1, max_bot_count, integer))
			{
				run.bot_count = static_cast<int>(integer);
			}
			else if (flag == "--idle-seconds" && parse_number(value, run.idle_seconds))
			{
			}
			else if (flag == "--walk-seconds" && parse_number(value, run.walk_seconds))
			{
			}
			else if (flag == "--spread-seconds" && parse_number(value, run.spread_seconds))
			{
			}
			else if (flag == "--map-dir")
			{
				run.map_dir = value;
			}
			else if (flag == "--prefix")
			{
				run.prefix = value;
			}
			else
			{
				hb::log::error("load: bad argument '{} {}'", flag, value);
				return std::nullopt;
			}
		}
		if (run.login_port == 0)
		{
			hb::log::error("load: --login-port is required (there is deliberately no default - see the header)");
			return std::nullopt;
		}
		const bool prefix_ok = !run.prefix.empty() && run.prefix.size() <= max_prefix_length &&
		                       std::all_of(run.prefix.begin(), run.prefix.end(), [](char character)
		                                   { return (character >= 'a' && character <= 'z') ||
		                                            (character >= '0' && character <= '9'); });
		if (!prefix_ok)
		{
			hb::log::error("load: --prefix must be 1-{} lowercase letters or digits", max_prefix_length);
			return std::nullopt;
		}
		return run;
	}

	int load_probe::run_load(const settings& run)
	{
		const auto tool_started = clock_type::now();
		const int threads =
			std::clamp((run.bot_count + bots_per_thread - 1) / bots_per_thread, 1, max_worker_threads);
		std::vector<worker_slice> slices(static_cast<std::size_t>(threads));
		int next_index = 0;
		for (int thread = 0; thread < threads; ++thread)
		{
			auto& slice = slices[static_cast<std::size_t>(thread)];
			slice.first_index = next_index;
			slice.count = run.bot_count / threads + (thread < run.bot_count % threads ? 1 : 0);
			next_index += slice.count;
		}

		run_control control(threads);
		std::optional<hb::shared::game::map_data> map;
		std::unique_ptr<occupancy_grid> grid;
		bool ok = true;
		hb::log::info("PHASE login begin ({} worker thread(s))", threads);
		{
			std::vector<std::jthread> workers;
			workers.reserve(slices.size());
			for (auto& slice : slices)
			{
				workers.emplace_back([&run, &slice, &control]() { run_worker(run, slice, control); });
			}
			control.logged_in.wait();

			// --- LOGIN done: where did everyone land? ---
			std::size_t entered = 0;
			std::int64_t sum_x = 0;
			std::int64_t sum_y = 0;
			int min_x = std::numeric_limits<int>::max();
			int max_x = std::numeric_limits<int>::min();
			int min_y = std::numeric_limits<int>::max();
			int max_y = std::numeric_limits<int>::min();
			bool single_map = true;
			std::string first_map;
			for (const auto& slice : slices)
			{
				entered += slice.bots.size();
				if (slice.bots.empty())
				{
					continue;
				}
				sum_x += slice.sum_x;
				sum_y += slice.sum_y;
				min_x = std::min(min_x, slice.min_x);
				max_x = std::max(max_x, slice.max_x);
				min_y = std::min(min_y, slice.min_y);
				max_y = std::max(max_y, slice.max_y);
				single_map = single_map && slice.single_map;
				if (first_map.empty())
				{
					first_map = slice.bots.front().map_name;
				}
				else if (slice.bots.front().map_name != first_map)
				{
					single_map = false;
				}
			}
			hb::log::info("load: {} of {} bot(s) entered the world in {:.1f} s", entered, run.bot_count,
			              seconds_between(tool_started, clock_type::now()));
			if (entered != 0)
			{
				hb::log::info("load: spawn spread x {}..{} y {}..{} ({}x{} tiles) on {}", min_x, max_x, min_y, max_y,
				              max_x - min_x + 1, max_y - min_y + 1, single_map ? first_map : "SEVERAL maps");
			}

			if (entered == 0 || !single_map)
			{
				hb::log::error("load: cannot spread - {}", entered == 0 ? "no bot entered" : "the bots are on several maps");
				ok = false;
			}
			else if (const std::optional<std::filesystem::path> map_path = find_map_file(run.map_dir, first_map); !map_path.has_value())
			{
				ok = false;
			}
			else
			{
				try
				{
					map = hb::shared::game::load_map(*map_path);
				}
				catch (const std::exception& failure)
				{
					hb::log::error("load: cannot load '{}' to plan the spread: {}", map_path->string(), failure.what());
					ok = false;
				}
			}
			if (!ok)
			{
				control.stage.store(run_stage::abort);
			}
			else
			{
				// --- SPREAD ---
				grid = std::make_unique<occupancy_grid>(*map);
				control.grid = grid.get();
				const auto population = static_cast<double>(entered);
				control.center_x = static_cast<int>(std::lround(static_cast<double>(sum_x) / population));
				control.center_y = static_cast<int>(std::lround(static_cast<double>(sum_y) / population));
				control.crowd_radius = std::sqrt(population / (crowd_occupancy * std::numbers::pi));
				control.spread_start = clock_type::now();
				control.stage.store(run_stage::spread);
				const auto spread_deadline = control.spread_start + seconds_to_duration(run.spread_seconds);
				int stacked = 0;
				while (true)
				{
					std::this_thread::sleep_for(spread_poll_interval);
					const auto now = clock_type::now();
					stacked = count_stacked_tiles(*grid);
					if (now >= spread_deadline ||
					    (stacked == 0 && seconds_between(control.spread_start, now) >= min_spread_seconds))
					{
						break;
					}
				}
				hb::log::info("load: spread ended after {:.1f} s ({} tile(s) still holding more than one bot)",
				              seconds_between(control.spread_start, clock_type::now()), stacked);

				// --- SETTLE, then the timed phases ---
				control.stage.store(run_stage::settle);
				std::this_thread::sleep_for(seconds_to_duration(settle_seconds));
				log_crowd(*grid, control, entered);
				control.schedule.idle_start = clock_type::now();
				control.schedule.walk_start = control.schedule.idle_start + seconds_to_duration(run.idle_seconds);
				control.schedule.end = control.schedule.walk_start + seconds_to_duration(run.walk_seconds);
				// the script cuts its CPU windows from this line, so it is measured from this tool's own start
				hb::log::info("PHASE idle begin at {:.3f} s", seconds_between(tool_started, control.schedule.idle_start));
				control.stage.store(run_stage::measure);
			}
		} // the workers join here

		phase_stats spread;
		phase_stats idle;
		phase_stats walk;
		std::size_t alive = 0;
		std::size_t entered = 0;
		for (auto& slice : slices)
		{
			merge_into(spread, slice.spread);
			merge_into(idle, slice.idle);
			merge_into(walk, slice.walk);
			entered += slice.bots.size();
			for (auto& player : slice.bots)
			{
				alive += player.alive ? 1 : 0;
				player.conn.close();
			}
		}
		hb::log::info("PHASE end");
		if (!ok)
		{
			return 1;
		}
		hb::log::info("load: spread steps {} (rejects {})", spread.step_ms.size(), format_rejects(spread));
		report("idle", run.bot_count, alive, threads, run.idle_seconds, idle);
		report("walk", run.bot_count, alive, threads, run.walk_seconds, walk);
		return (entered == static_cast<std::size_t>(run.bot_count) && alive == entered) ? 0 : 1;
	}
} // namespace hb::tools

#endif // DEF_CLAUDE_TESTING

int main(int argc, char** argv)
{
#ifndef DEF_CLAUDE_TESTING
	static_cast<void>(argc);
	static_cast<void>(argv);
	return 0;
#else
	hb::log::initialize("load_probe", hb::shared::component::server);
	try
	{
		std::vector<std::string> arguments;
		for (int index = 1; index < argc; ++index)
		{
			arguments.emplace_back(argv[index]);
		}
		return hb::tools::load_probe::run(arguments);
	}
	catch (const std::exception& failure)
	{
		hb::log::report_crash(failure.what());
		return 1;
	}
#endif
}
