#include "world_runtime.h"

#include "chat_commands/cmd_holiday.h"
#include "shared/game/chat_command_parse.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// HB-0751: the holiday broadcast and the /holiday command on a live world. Debug builds only. Member declared in
// world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_holidays(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 2;
		constexpr std::uint32_t entered_id = 0x7F000181;
		constexpr std::int64_t entered_character = 9181;
		constexpr std::uint32_t waiting_id = 0x7F000182;
		constexpr std::int64_t waiting_character = 9182;
		constexpr int waiting_east = 1;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> found_field = self_test_clear_field(maps, field_half);
		check(rig.loaded && found_field.has_value(), "holidays: the catalogs load and a map has clear ground");
		if (!rig.loaded || !found_field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = found_field->centre;
		sim.m_clients.reserve(2); // both sessions are held by reference below
		client_session& entered = sim.self_test_enter_player(entered_id, entered_character, found_field->identity,
		                                                     centre.x, centre.y);
		client_session& waiting = sim.self_test_enter_player(waiting_id, waiting_character, found_field->identity,
		                                                     centre.x + waiting_east, centre.y);
		waiting.entered = false; // connected, not yet in the world: it learns the holiday from its world_enter_response
		const auto announced = [](const std::vector<net::message>& sent)
		{
			std::vector<std::uint8_t> holidays;
			for (const net::message& message : sent)
			{
				if (const std::optional<net::holiday_changed> changed = net::holiday_changed::deserialize(message))
				{
					holidays.push_back(changed->holiday);
				}
			}
			return holidays;
		};
		const auto code_of = [](game::holiday holiday) { return static_cast<std::uint8_t>(holiday); };

		// 1. THE BROADCAST: a change reaches the entered session alone, once; no change sends nothing.
		const std::size_t entered_mark = entered.conn.queued_bytes().size();
		const std::size_t waiting_mark = waiting.conn.queued_bytes().size();
		sim.set_forced_holiday(game::holiday::halloween);
		const std::vector<std::uint8_t> first = announced(self_test_queued_messages(entered, entered_mark));
		check(first == std::vector<std::uint8_t>{code_of(game::holiday::halloween)} &&
		          announced(self_test_queued_messages(waiting, waiting_mark)).empty() &&
		          sim.active_holiday() == game::holiday::halloween && sim.holiday_forced(),
		      "holidays: a change sends holiday_changed to the entered session alone");
		const std::size_t quiet_mark = entered.conn.queued_bytes().size();
		sim.set_forced_holiday(game::holiday::halloween);
		sim.refresh_holiday();
		check(announced(self_test_queued_messages(entered, quiet_mark)).empty(),
		      "holidays: forcing the holiday already in force, and a re-check, send nothing");

		// 2. THE COMMAND, as hb_world defines it (0143): /holiday [holiday:text_word] [auto:boolean].
		chat_commands::cmd_holiday command;
		chat_commands::chat_command_context context{sim, entered_character, 0, game::gm_role_level, "holiday"};
		game::chat_command_def holiday_def;
		holiday_def.id = static_cast<std::uint16_t>(chat_commands::chat_command_id::holiday);
		holiday_def.invoker = "holiday";
		holiday_def.role_level = game::gm_role_level;
		holiday_def.parameters.push_back(game::chat_command_parameter_def{
			0, game::chat_value_kind::text_word, true, game::gm_role_level, "chatcmd.holiday.param.holiday", ""});
		holiday_def.parameters.push_back(game::chat_command_parameter_def{
			1, game::chat_value_kind::boolean, true, game::gm_role_level, "chatcmd.holiday.param.auto", ""});
		const auto run = [&](std::vector<std::string> words)
		{
			std::vector<game::parsed_argument> args;
			const game::chat_command_parse_result parsed =
				game::validate_chat_command(words, holiday_def, game::gm_role_level, args);
			if (parsed.code != net::chat_command_notice::ok)
			{
				chat_commands::chat_command_result refused;
				refused.code = parsed.code;
				refused.args = parsed.notice_arguments;
				return refused;
			}
			return command.execute(context, args);
		};
		const auto replied = [](const chat_commands::chat_command_result& result, std::string_view key,
		                        std::string_view tag)
		{
			return result.code == net::chat_command_notice::ok &&
			       result.args == std::vector<std::string>{std::string(key), std::string(tag)};
		};
		const auto failed = [](const chat_commands::chat_command_result& result, std::string_view key)
		{
			return result.code == net::chat_command_notice::command_failed && !result.args.empty() &&
			       result.args.front() == key;
		};

		const std::size_t tag_mark = entered.conn.queued_bytes().size();
		const chat_commands::chat_command_result forced = run({"Day_Of_Dead"});
		check(replied(forced, "chatcmd.holiday.ok", "day_of_dead") && sim.active_holiday() == game::holiday::day_of_dead &&
		          sim.holiday_forced() &&
		          announced(self_test_queued_messages(entered, tag_mark)) ==
		              std::vector<std::uint8_t>{code_of(game::holiday::day_of_dead)},
		      "holidays: /holiday <tag> forces it (any case), tells the clients and replies ok");
		const chat_commands::chat_command_result status_forced = run({});
		check(replied(status_forced, "chatcmd.holiday.status.forced", "day_of_dead"),
		      "holidays: a bare /holiday reports the forced holiday");
		const chat_commands::chat_command_result cleared = run({"none"});
		check(replied(cleared, "chatcmd.holiday.ok", "none") && sim.active_holiday() == game::holiday::none &&
		          sim.holiday_forced(),
		      "holidays: /holiday none forces no holiday");
		const chat_commands::chat_command_result both = run({"easter", "--auto"});
		check(failed(both, "chatcmd.holiday.fail.both") && sim.active_holiday() == game::holiday::none,
		      "holidays: a tag with --auto is refused and changes nothing");
		const chat_commands::chat_command_result unknown = run({"nonsense"});
		check(failed(unknown, "chatcmd.holiday.fail.unknown") && unknown.args.size() == 2 &&
		          unknown.args[1] == "nonsense" && sim.active_holiday() == game::holiday::none && sim.holiday_forced(),
		      "holidays: an unknown tag is refused and changes nothing");
		sim.set_forced_holiday(game::holiday::carnival);
		const chat_commands::chat_command_result automatic = run({"--auto"});
		const game::holiday scheduled = sim.m_holidays.scheduled_on(holiday_schedule::local_today());
		check(replied(automatic, "chatcmd.holiday.ok_auto", game::holiday_tag(scheduled)) && !sim.holiday_forced() &&
		          sim.active_holiday() == scheduled,
		      "holidays: /holiday --auto returns to the date schedule");
		const chat_commands::chat_command_result status_scheduled = run({});
		check(replied(status_scheduled, "chatcmd.holiday.status.scheduled", game::holiday_tag(scheduled)),
		      "holidays: a bare /holiday reports the scheduled holiday");
		return check.ok();
	}

} // namespace hb::server

#endif
