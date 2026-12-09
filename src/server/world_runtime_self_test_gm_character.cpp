#include "world_runtime.h"

#include "persistence_player.h"

#include "chat_commands/cmd_create_item.h"
#include "chat_commands/cmd_forget_spell.h"
#include "chat_commands/cmd_go_to.h"
#include "chat_commands/cmd_god.h"
#include "chat_commands/cmd_learn_spell.h"
#include "chat_commands/cmd_reset.h"
#include "chat_commands/cmd_set_level.h"
#include "chat_commands/cmd_set_skill.h"
#include "chat_commands/cmd_set_stats.h"

#include "shared/game/chat_command_parse.h"
#include "shared/util/hash.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// HB-0732: the GM character commands, the spell_forgotten wire and the Debug-only bot grant. Debug builds only.
// Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		using chat_commands::chat_command_id;
		using chat_commands::chat_command_result;

		// One parameter of a test row: its kind, whether it may be left out, and the name a flag sets it by (every one
		// at the GM role).
		struct test_parameter
		{
			game::chat_value_kind kind = game::chat_value_kind::text_word;
			bool optional = false;
			std::string_view name;
		};

		// A command row as hb_world defines it, at the GM role, name keys shaped as the real ones
		// ("chatcmd.<command>.param.<name>").
		game::chat_command_def gm_command_def(chat_command_id id, std::string invoker,
		                                      std::span<const test_parameter> parameters)
		{
			game::chat_command_def def;
			def.id = static_cast<std::uint16_t>(id);
			def.invoker = std::move(invoker);
			def.role_level = game::gm_role_level;
			for (std::size_t at = 0; at < parameters.size(); ++at)
			{
				const std::string name =
					parameters[at].name.empty() ? std::to_string(at) : std::string(parameters[at].name);
				def.parameters.push_back({static_cast<std::uint8_t>(at), parameters[at].kind, parameters[at].optional,
				                          game::gm_role_level, "chatcmd." + def.invoker + ".param." + name, ""});
			}
			return def;
		}

		// The six rows the test links: the five bot grants and /god, which is not one.
		std::vector<game::chat_command_def> test_catalog()
		{
			using kind = game::chat_value_kind;
			const std::vector<test_parameter> create = {{kind::item_ref, false, "item"},
			                                            {kind::unsigned_integer, true, "amount"},
			                                            {kind::player_name, true, "player"},
			                                            {kind::boolean, true, "force"}};
			const std::vector<test_parameter> level = {{kind::unsigned_integer, false}, {kind::player_name, true}};
			std::vector<test_parameter> stats(game::primary_stat_count, {kind::unsigned_integer, false});
			stats.push_back({kind::player_name, true});
			const std::vector<test_parameter> learn = {{kind::text_word, false, "spell"},
			                                           {kind::player_name, true, "player"},
			                                           {kind::boolean, true, "Force"}};
			const std::vector<test_parameter> forget = {{kind::text_word, false}, {kind::player_name, true}};
			const std::vector<test_parameter> god = {{kind::boolean, true, "state"}};
			const std::vector<test_parameter> reset = {{kind::text_word, false, "what"}, {kind::player_name, true, "player"}};
			const std::vector<test_parameter> set_skill = {{kind::text_word, false, "profession"},
			                                               {kind::unsigned_integer, false, "level"},
			                                               {kind::player_name, true, "player"}};
			const std::vector<test_parameter> go_to = {{kind::map_ref, false, "map"},
			                                           {kind::unsigned_integer, true, "x"},
			                                           {kind::unsigned_integer, true, "y"},
			                                           {kind::player_name, true, "player"}};
			return {gm_command_def(chat_command_id::create_item, "createitem", create),
			        gm_command_def(chat_command_id::god, "god", god),
			        gm_command_def(chat_command_id::set_level, "setlevel", level),
			        gm_command_def(chat_command_id::set_stats, "setstats", stats),
			        gm_command_def(chat_command_id::learn_spell, "learnspell", learn),
			        gm_command_def(chat_command_id::forget_spell, "forgetspell", forget),
			        gm_command_def(chat_command_id::reset, "reset", reset),
			        gm_command_def(chat_command_id::set_skill, "setskill", set_skill),
			        gm_command_def(chat_command_id::go_to, "goto", go_to)};
		}

		const game::chat_command_def& def_of(const std::vector<game::chat_command_def>& catalog, chat_command_id id)
		{
			return *std::ranges::find(catalog, static_cast<std::uint16_t>(id), &game::chat_command_def::id);
		}

		void check_forgotten_wire(hb::shared::util::self_test_checks& check)
		{
			constexpr std::uint16_t first_id = 0x0123;
			constexpr std::uint16_t second_id = 0x0456;
			constexpr std::size_t wire_size = 8; // u16 message id + u16 count + 2 x u16 spell_id
			net::spell_forgotten out;
			out.spell_ids = {first_id, second_id};
			const net::message wire = out.serialize();
			const std::optional<net::spell_forgotten> back = net::spell_forgotten::deserialize(wire);
			check(static_cast<int>(net::message_id::spell_forgotten) == 0x0235 && wire.payload.size() == wire_size &&
			          back.has_value() && back->spell_ids == out.spell_ids,
			      "spell_forgotten wire: id 0x0235, 8 bytes for two, round-trips the spell ids");
			const net::message empty = net::spell_forgotten{}.serialize();
			check(!net::spell_forgotten::deserialize(empty).has_value(),
			      "spell_forgotten wire: a count of 0 is refused");
			net::message trailing = wire;
			trailing.payload.push_back(0);
			net::message short_body = wire;
			short_body.payload.pop_back();
			check(!net::spell_forgotten::deserialize(trailing).has_value() &&
			          !net::spell_forgotten::deserialize(short_body).has_value(),
			      "spell_forgotten wire: a trailing byte or a short body is refused");
		}

		// HB-0734: the flag grammar, through the shared parser both sides run
		void check_dash_flags(hb::shared::util::self_test_checks& check)
		{
			using kind = game::chat_value_kind;
			using net::chat_command_notice;
			using words = std::vector<std::string>;
			const std::vector<game::chat_command_def> catalog = test_catalog();
			const game::chat_command_def& learn = def_of(catalog, chat_command_id::learn_spell);
			const game::chat_command_def& create = def_of(catalog, chat_command_id::create_item);
			const game::chat_command_def& level = def_of(catalog, chat_command_id::set_level);
			const game::chat_command_def& god = def_of(catalog, chat_command_id::god);
			const auto validate = [](const game::chat_command_def& def, std::vector<std::string> typed,
			                         std::vector<game::parsed_argument>& out)
			{
				return game::validate_chat_command(typed, def, game::gm_role_level, out);
			};
			const auto refusal = [&validate](const game::chat_command_def& def, std::vector<std::string> typed)
			{
				std::vector<game::parsed_argument> unused;
				return validate(def, std::move(typed), unused);
			};
			const auto is_set = [](const std::vector<game::parsed_argument>& args, std::size_t at, std::int64_t state)
			{
				return game::has_argument(args, at) && args[at].number == state;
			};
			const auto names = [](const game::chat_command_parse_result& result, words expected)
			{
				return result.code == chat_command_notice::bad_value && result.notice_arguments == expected;
			};
			constexpr std::size_t spell_at = 0;
			constexpr std::size_t player_at = 1;
			constexpr std::size_t force_at = 2;
			constexpr std::size_t item_at = 0;
			constexpr std::size_t amount_at = 1;
			constexpr std::size_t item_player_at = 2;
			constexpr std::size_t item_force_at = 3;
			constexpr std::size_t state_at = 0;

			// 1. --<name> sets a boolean, any case, anywhere; a skipped optional is left absent
			std::vector<game::parsed_argument> lone;
			std::vector<game::parsed_argument> before;
			const bool lone_ok = validate(learn, {"tremor", "--force"}, lone).code == chat_command_notice::ok;
			const bool before_ok = validate(learn, {"all", "--FORCE", "Pool04"}, before).code == chat_command_notice::ok;
			check(lone_ok && lone.size() == learn.parameters.size() && lone[spell_at].text == "tremor" &&
			          !game::has_argument(lone, player_at) && is_set(lone, force_at, 1) && before_ok &&
			          before[player_at].text == "Pool04" && is_set(before, force_at, 1),
			      "flags: --force sets it anywhere, any case, the skipped player left absent");

			// 2. --on / --true set and --off / --false clear the only visible boolean
			std::vector<game::parsed_argument> on;
			std::vector<game::parsed_argument> off;
			std::vector<game::parsed_argument> truthy;
			std::vector<game::parsed_argument> falsy;
			std::vector<game::parsed_argument> learn_on;
			const bool switches_ok = validate(god, {"--on"}, on).code == chat_command_notice::ok &&
			                         validate(god, {"--OFF"}, off).code == chat_command_notice::ok &&
			                         validate(god, {"--True"}, truthy).code == chat_command_notice::ok &&
			                         validate(god, {"--false"}, falsy).code == chat_command_notice::ok &&
			                         validate(learn, {"tremor", "--on"}, learn_on).code == chat_command_notice::ok;
			check(switches_ok && is_set(on, state_at, 1) && on[state_at].text == "on" && is_set(off, state_at, 0) &&
			          off[state_at].text == "off" && is_set(truthy, state_at, 1) && is_set(falsy, state_at, 0) &&
			          is_set(learn_on, force_at, 1),
			      "flags: --on/--true set and --off/--false clear the command's only boolean, any case");
			game::chat_command_def two_booleans = learn;
			two_booleans.parameters.push_back({static_cast<std::uint8_t>(learn.parameters.size()), kind::boolean, true,
			                                   game::gm_role_level, "chatcmd.learnspell.param.quiet", ""});
			check(names(refusal(level, {"2", "--on"}), {"--on", "--on"}) &&
			          names(refusal(two_booleans, {"tremor", "--off"}), {"--off", "--off"}),
			      "flags: --on/--off with no boolean, or with two, is bad_value naming the flag");
			// a parameter named on wins over the switch, even beside a second boolean
			game::chat_command_def named_on = two_booleans;
			named_on.parameters.back().name_key = "chatcmd.learnspell.param.on";
			std::vector<game::parsed_argument> by_name;
			check(validate(named_on, {"tremor", "--on"}, by_name).code == chat_command_notice::ok &&
			          !game::has_argument(by_name, force_at) && is_set(by_name, named_on.parameters.size() - 1, 1),
			      "flags: a parameter named on is set by --on, not the switch");
			// a gated second boolean leaves one visible: --on reaches it
			game::chat_command_def gated_second = two_booleans;
			gated_second.parameters.back().role_level = game::gm_role_level + 1;
			std::vector<game::parsed_argument> sole;
			check(validate(gated_second, {"tremor", "--on"}, sole).code == chat_command_notice::ok &&
			          is_set(sole, force_at, 1) && sole.size() == learn.parameters.size(),
			      "flags: --on counts only the booleans the caller can see");

			// HB-0910: a switch word reaches only an on/off boolean; /snow's --clear and /season's --off keep their meaning
			const std::vector<test_parameter> snow_parameters = {{kind::text_word, true, "depth"},
			                                                     {kind::boolean, true, "clear"}};
			const std::vector<test_parameter> season_parameters = {{kind::text_word, true, "date"},
			                                                       {kind::boolean, true, "off"}};
			const game::chat_command_def snow = gm_command_def(chat_command_id::snow, "snow", snow_parameters);
			const game::chat_command_def season = gm_command_def(chat_command_id::season, "season", season_parameters);
			constexpr std::size_t clear_at = 1;
			constexpr std::size_t season_off_at = 1;
			std::vector<game::parsed_argument> clear_by_name;
			std::vector<game::parsed_argument> season_off;
			check(names(refusal(snow, {"--on"}), {"--on", "--on"}) && names(refusal(snow, {"--off"}), {"--off", "--off"}) &&
			          names(refusal(snow, {"--true"}), {"--true", "--true"}) &&
			          names(refusal(season, {"--on"}), {"--on", "--on"}) &&
			          validate(snow, {"--clear"}, clear_by_name).code == chat_command_notice::ok &&
			          is_set(clear_by_name, clear_at, 1) &&
			          validate(season, {"--off"}, season_off).code == chat_command_notice::ok &&
			          is_set(season_off, season_off_at, 1),
			      "flags: --on/--off/--true do not reach /snow's --clear or /season's --off; the named flag still sets it");

			// 3. --<name> <value> gives any other parameter by name
			std::vector<game::parsed_argument> named_player;
			std::vector<game::parsed_argument> named_first;
			std::vector<game::parsed_argument> named_item;
			const bool named_ok = validate(create, {"5", "--player", "Bob"}, named_player).code == chat_command_notice::ok;
			const bool first_ok =
				validate(create, {"--player", "Bob", "5", "3", "--force"}, named_first).code == chat_command_notice::ok;
			const bool item_ok = validate(create, {"--item", "5"}, named_item).code == chat_command_notice::ok;
			check(named_ok && named_player[item_at].text == "5" && !game::has_argument(named_player, amount_at) &&
			          named_player[item_player_at].text == "Bob" && !game::has_argument(named_player, item_force_at) &&
			          first_ok && named_first[item_at].text == "5" && named_first[amount_at].number == 3 &&
			          named_first[item_player_at].text == "Bob" && is_set(named_first, item_force_at, 1) && item_ok &&
			          named_item[item_at].text == "5" && named_item.size() == 1,
			      "flags: --player Bob names the optional, the plain words fill the rest in order, a required one may be named");
			const std::string& player_key = create.parameters[item_player_at].name_key;
			const std::string& amount_key = create.parameters[amount_at].name_key;
			check(refusal(create, {"5", "1", "Bob", "--player", "Bob"}).code == chat_command_notice::too_many_arguments &&
			          refusal(create, {"5", "--player", "Bob", "--player", "Ann"}).code ==
			              chat_command_notice::too_many_arguments &&
			          refusal(learn, {"tremor", "--force", "--on"}).code == chat_command_notice::too_many_arguments,
			      "flags: a named parameter also given in order, or named twice (by --force then --on too), is too many");
			check(names(refusal(create, {"5", "--player"}), {player_key, "--player"}) &&
			          names(refusal(create, {"5", "--player", "--force"}), {player_key, "--player"}) &&
			          names(refusal(create, {"5", "--amount", "x"}), {amount_key, "x"}),
			      "flags: --player with no value word is bad_value on it; a value that does not fit names the value");
			check(refusal(create, {"--player", "Bob"}).code == chat_command_notice::missing_argument &&
			          refusal(create, {"--player", "Bob"}).notice_arguments ==
			              words{create.parameters[item_at].name_key},
			      "flags: naming an optional does not fill a required parameter");

			// 5. retired: a boolean as a plain word, and the single-dash form
			check(refusal(learn, {"tremor", "Bob", "on"}).code == chat_command_notice::too_many_arguments &&
			          refusal(god, {"on"}).code == chat_command_notice::too_many_arguments &&
			          refusal(god, {"1"}).code == chat_command_notice::too_many_arguments,
			      "flags: a boolean is no longer a plain word (on, 1)");
			check(names(refusal(learn, {"tremor", "-force"}), {"-force", "-force"}) &&
			          names(refusal(god, {"-on"}), {"-on", "-on"}),
			      "flags: a single-dash word is bad_value naming it");
			const game::chat_command_parse_result negative = refusal(level, {"-5"});
			check(names(negative, {level.parameters[0].name_key, "-5"}),
			      "flags: -5 stays a value, judged by its kind");

			// 6. unchanged: gating, the request bound, text_rest
			game::chat_command_def gated = learn;
			gated.parameters[force_at].role_level = game::gm_role_level + 1;
			gated.parameters[player_at].role_level = game::gm_role_level + 1;
			const game::chat_command_parse_result gated_flag = refusal(gated, {"tremor", "--force"});
			const game::chat_command_parse_result gated_name = refusal(gated, {"tremor", "--player", "Bob"});
			const game::chat_command_parse_result gated_switch = refusal(gated, {"tremor", "--on"});
			check(names(gated_flag, {"--force", "--force"}) && names(gated_name, {"--player", "--player"}) &&
			          names(gated_switch, {"--on", "--on"}) &&
			          names(refusal(gated, {"tremor", "--bogus"}), {"--bogus", "--bogus"}),
			      "flags: a flag, name or switch gated above the caller answers exactly as an unknown one");
			std::vector<std::string> overlong(net::chat_command_request::max_arguments, "x");
			overlong.front() = "--force";
			overlong.push_back("sword");
			check(refusal(create, overlong).code == chat_command_notice::too_many_arguments,
			      "flags: more words than a request carries are refused before anything binds");
			const std::vector<test_parameter> message = {{kind::text_rest, false, "message"}};
			const game::chat_command_def reply = gm_command_def(chat_command_id::reply, "r", message);
			std::vector<game::parsed_argument> said;
			const bool said_ok = validate(reply, {"--force the issue"}, said).code == chat_command_notice::ok;
			check(said_ok && said.size() == 1 && said[0].text == "--force the issue",
			      "flags: a text_rest command reads a dash word as its message");

			// the public helpers the client shares
			check(game::is_chat_flag("-force") && game::is_chat_flag("--Force") && !game::is_chat_flag("-5") &&
			          !game::is_chat_flag("---force") && !game::is_chat_flag("force") &&
			          game::chat_flag_name("--Force") == std::optional<std::string>{"force"} &&
			          !game::chat_flag_name("-force").has_value() &&
			          game::chat_parameter_flag_name(learn.parameters[force_at]) == "force" &&
			          game::chat_command_takes_flags(learn) && !game::chat_command_takes_flags(reply),
			      "flags: is_chat_flag knows both dash forms, chat_flag_name only the double one");
			const words typed = {"5", "--player", "Bob", "3", "--on", "-x"};
			const std::vector<game::chat_word_reading> readings = game::read_chat_words(typed, create, game::gm_role_level);
			const auto reads = [&readings](std::size_t at, game::chat_word_role wanted,
			                               const game::chat_command_parameter_def* parameter)
			{
				return readings[at].role == wanted && readings[at].parameter == parameter;
			};
			using role = game::chat_word_role;
			check(readings.size() == typed.size() && reads(0, role::positional, &create.parameters[item_at]) &&
			          reads(1, role::flag, &create.parameters[item_player_at]) &&
			          reads(2, role::flag_value, &create.parameters[item_player_at]) &&
			          reads(3, role::positional, &create.parameters[amount_at]) &&
			          reads(4, role::flag, &create.parameters[item_force_at]) && readings[4].state == 1 &&
			          reads(5, role::flag, nullptr),
			      "flags: read_chat_words names each word's role and parameter, as the parser binds them");
			check(game::chat_command_arguments("/learnspell tremor --force", learn, game::gm_role_level) ==
			          words{"tremor", "--force"},
			      "flags: the wire arguments keep the flag as typed");
		}

		std::size_t count_of(const std::vector<net::message>& sent, net::message_id id)
		{
			return static_cast<std::size_t>(std::ranges::count_if(sent, [id](const net::message& message)
			                                                       { return net::peek_message_id(message) == id; }));
		}

		std::vector<std::uint16_t> learned_ids(const std::vector<net::message>& sent)
		{
			std::vector<std::uint16_t> ids;
			for (const net::message& message : sent)
			{
				if (const auto learned = net::spell_learned::deserialize(message); learned.has_value())
				{
					ids.push_back(learned->spell_id);
				}
			}
			return ids;
		}
	} // namespace

	bool world_runtime::self_test_gm_character_commands(hb::shared::db::database& world, map_service& maps)
	{
		hb::shared::util::self_test_checks check;
		check_forgotten_wire(check);
		check_dash_flags(check);

		constexpr int field_half = 4;
		constexpr std::uint32_t gm_object = 0x7F000141;
		constexpr std::uint32_t bot_object = 0x7F000142;
		constexpr std::uint32_t other_bot_object = 0x7F000143;
		constexpr std::uint32_t player_object = 0x7F000144;
		constexpr std::int64_t gm_character = 9141;
		constexpr std::int64_t bot_character = 9142;
		constexpr std::int64_t other_bot_character = 9143;
		constexpr std::int64_t player_character = 9144;
		constexpr std::size_t sessions = 4;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "gm character commands: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(sessions);
		client_session& gm =
			sim.self_test_enter_player(gm_object, gm_character, field->identity, field->centre.x, field->centre.y);
		client_session& bot = sim.self_test_enter_player(bot_object, bot_character, field->identity,
		                                                 field->centre.x + 1, field->centre.y);
		client_session& other_bot = sim.self_test_enter_player(other_bot_object, other_bot_character,
		                                                       field->identity, field->centre.x - 1, field->centre.y);
		client_session& player = sim.self_test_enter_player(player_object, player_character, field->identity,
		                                                    field->centre.x, field->centre.y + 1);
		gm.name = "Gamemaster";
		bot.name = "Botone";
		other_bot.name = "Bottwo";
		player.name = "Human";
		gm.role_level = game::gm_role_level;
		gm.gm_available = true;
		other_bot.bot = true;
		for (client_session* session : {&gm, &bot, &other_bot, &player})
		{
			for (int* stat : primary_stat_fields(session->stats))
			{
				*stat = net::character_stat_base;
			}
			session->stats.level = gm_min_level;
			session->unspent_stat_points = net::character_creation_points;
			session->entity.set_faction(game::faction::aresden);
			sim.recompute_max_pools(*session);
			session->current_hp = session->max_hp;
			session->current_mp = session->max_mp;
			session->current_sp = session->max_sp;
		}
		const auto units_of = [&rig](std::string_view label)
		{
			std::vector<write_unit> found;
			for (write_unit& unit : rig.writer.self_test_outgoing_units())
			{
				if (unit.label == label)
				{
					found.push_back(std::move(unit));
				}
			}
			return found;
		};

		// --- the bot grant: the role, resolve, the blob and its re-send ---
		const std::vector<game::chat_command_def> catalog = test_catalog();
		sim.m_chat_commands.add<chat_commands::cmd_create_item>(chat_command_id::create_item);
		sim.m_chat_commands.add<chat_commands::cmd_god>(chat_command_id::god);
		sim.m_chat_commands.add<chat_commands::cmd_set_level>(chat_command_id::set_level);
		sim.m_chat_commands.add<chat_commands::cmd_set_stats>(chat_command_id::set_stats);
		sim.m_chat_commands.add<chat_commands::cmd_learn_spell>(chat_command_id::learn_spell);
		sim.m_chat_commands.add<chat_commands::cmd_forget_spell>(chat_command_id::forget_spell);
		sim.m_chat_commands.add<chat_commands::cmd_reset>(chat_command_id::reset);
		sim.m_chat_commands.add<chat_commands::cmd_set_skill>(chat_command_id::set_skill);
		sim.m_chat_commands.add<chat_commands::cmd_go_to>(chat_command_id::go_to);
		static_cast<void>(sim.m_chat_commands.link(catalog));
		const auto id_of = [](chat_command_id id) { return static_cast<std::uint16_t>(id); };
		const std::size_t flag_mark = bot.conn.queued_bytes().size();
		net::agent_flags flags;
		flags.flags = net::agent_flag_bot;
		sim.handle_agent_flags(bot, flags);
		const std::vector<net::message> flag_sent = self_test_queued_messages(bot, flag_mark);
		check(bot.bot && count_of(flag_sent, net::message_id::cache_update) == 1,
		      "bot grant: turning the bot flag on re-sends the command list");
		const bool roles_granted = std::ranges::all_of(bot_granted_commands, [&](chat_command_id id)
		{
			return sim.command_role(bot, id_of(id)) == game::gm_role_level &&
			       sim.command_role(player, id_of(id)) == game::player_role_level;
		});
		check(roles_granted && sim.command_role(bot, id_of(chat_command_id::god)) == game::player_role_level,
		      "bot grant: a bot runs the five at their row level, /god stays at its role; a player gains nothing");
		const auto resolve_as = [&sim](const client_session& session, chat_command_id id, std::vector<std::string> words)
		{
			net::chat_command_request request;
			request.command_id = static_cast<std::uint16_t>(id);
			request.arguments = std::move(words);
			return sim.m_chat_commands.resolve(request, sim.command_role(session, request.command_id)).reason;
		};
		using chat_commands::chat_command_reason;
		check(resolve_as(bot, chat_command_id::learn_spell, {"all", "Botone", "--force"}) == chat_command_reason::ok &&
		          resolve_as(bot, chat_command_id::god, {"--on"}) == chat_command_reason::role_too_low &&
		          resolve_as(player, chat_command_id::set_level, {"5"}) == chat_command_reason::role_too_low,
		      "bot grant: a granted command resolves with its force parameter; /god and a player's run do not");
		const std::optional<std::vector<game::chat_command_def>> bot_list =
			game::parse_chat_commands_blob(sim.chat_commands_blob(bot));
		const std::optional<std::vector<game::chat_command_def>> player_list =
			game::parse_chat_commands_blob(sim.chat_commands_blob(player));
		const bool lists_grants = bot_list.has_value() && bot_list->size() == bot_granted_commands.size() &&
		                          std::ranges::all_of(*bot_list, [&](const game::chat_command_def& listed)
		{
			return bot_granted(bot, listed.id) &&
			       listed.parameters.size() == def_of(catalog, static_cast<chat_command_id>(listed.id)).parameters.size();
		});
		check(lists_grants && player_list.has_value() && player_list->empty(),
		      "bot grant: the bot's list is exactly the five with every parameter; a player's is empty");
		// a parameter gated above its command's own row level stays gated for a bot
		constexpr std::uint16_t above_row_role = game::gm_role_level + 1;
		std::vector<game::chat_command_def> gated_catalog = catalog;
		game::chat_command_def& gated_level = *std::ranges::find(gated_catalog, id_of(chat_command_id::set_level),
		                                                         &game::chat_command_def::id);
		const std::size_t row_parameters = gated_level.parameters.size();
		gated_level.parameters.push_back({static_cast<std::uint8_t>(row_parameters), game::chat_value_kind::text_word,
		                                  true, above_row_role, "chatcmd.setlevel.param.note", ""});
		gated_level.parameters.push_back({static_cast<std::uint8_t>(row_parameters + 1), game::chat_value_kind::boolean,
		                                  true, above_row_role, "chatcmd.setlevel.param.quiet", ""});
		static_cast<void>(sim.m_chat_commands.link(gated_catalog));
		const std::optional<std::vector<game::chat_command_def>> gated_list =
			game::parse_chat_commands_blob(sim.chat_commands_blob(bot));
		const auto listed_level = gated_list.has_value()
			? std::ranges::find(*gated_list, id_of(chat_command_id::set_level), &game::chat_command_def::id)
			: std::vector<game::chat_command_def>::const_iterator{};
		check(resolve_as(bot, chat_command_id::set_level, {"2", "Botone", "x"}) ==
		              chat_command_reason::parameter_gated &&
		          resolve_as(bot, chat_command_id::set_level, {"2", "--note", "x"}) == chat_command_reason::bad_value &&
		          resolve_as(bot, chat_command_id::set_level, {"2", "--quiet"}) == chat_command_reason::bad_value &&
		          resolve_as(bot, chat_command_id::set_level, {"2", "--on"}) == chat_command_reason::bad_value &&
		          resolve_as(bot, chat_command_id::set_level, {"2", "Botone"}) == chat_command_reason::ok &&
		          gated_list.has_value() && listed_level != gated_list->end() &&
		          listed_level->parameters.size() == row_parameters,
		      "bot grant: a parameter gated above the command's row level stays gated and unlisted for a bot");
		static_cast<void>(sim.m_chat_commands.link(catalog));
		flags.flags = 0;
		const std::size_t off_mark = bot.conn.queued_bytes().size();
		sim.handle_agent_flags(bot, flags);
		check(!bot.bot && count_of(self_test_queued_messages(bot, off_mark), net::message_id::cache_update) == 1 &&
		          sim.command_role(bot, id_of(chat_command_id::create_item)) == game::player_role_level,
		      "bot grant: the flag off re-sends the list and the grant ends");
		bot.bot = true;

		// --- the cache ledger (HB-0796): chat_commands carries THIS session's hash, the one a sync answers with ---
		{
			const std::size_t ledger_mark = bot.conn.queued_bytes().size();
			sim.handle_cache_ledger(bot, net::cache_ledger_request{.locale = "xxXX"});
			std::optional<net::cache_ledger> sent_ledger;
			for (const net::message& queued : self_test_queued_messages(bot, ledger_mark))
			{
				if (peek_message_id(queued) == net::message_id::cache_ledger)
				{
					sent_ledger = net::cache_ledger::deserialize(queued);
				}
			}
			const std::vector<std::uint8_t> bot_commands = sim.chat_commands_blob(bot);
			net::cache_sync_request commands_sync;
			commands_sync.resources.push_back(
				{.resource = static_cast<std::uint16_t>(net::cache_resource::chat_commands), .client_hash = 0});
			const std::size_t sync_mark = bot.conn.queued_bytes().size();
			sim.handle_cache_sync(bot, commands_sync);
			std::uint64_t sync_hash = 0;
			for (const net::message& queued : self_test_queued_messages(bot, sync_mark))
			{
				const std::optional<net::cache_sync_response> reply = net::cache_sync_response::deserialize(queued);
				if (reply.has_value() && !reply->resources.empty())
				{
					sync_hash = reply->resources.front().server_hash;
				}
			}
			const std::uint64_t commands_hash = hb::shared::util::fnv1a_64(std::span<const std::uint8_t>(bot_commands));
			check(sent_ledger.has_value() && !sent_ledger->resources.empty() &&
			          sent_ledger->locale == net::cache_default_locale && bot.cache_locale == net::cache_default_locale &&
			          sent_ledger->resources.back().resource ==
			              static_cast<std::uint16_t>(net::cache_resource::chat_commands) &&
			          sent_ledger->resources.back().hash == commands_hash && sync_hash == commands_hash,
			      "cache ledger: chat_commands carries the session's own hash, equal to its cache_sync answer");
		}

		// --- cache pushes follow each session's locale (HB-0796) ---
		{
			constexpr std::uint16_t english_resource = static_cast<std::uint16_t>(net::cache_resource::loc_item);
			constexpr std::uint16_t french_resource = static_cast<std::uint16_t>(net::cache_resource::loc_map);
			const std::string french_locale = "frFR";
			net::cache_service::locale_updates lists;
			lists[std::string(net::cache_default_locale)].push_back({.resource = english_resource, .server_hash = 1, .bytes = {1}});
			lists[french_locale].push_back({.resource = french_resource, .server_hash = 2, .bytes = {2}});
			bot.cache_locale = std::string(net::cache_default_locale); // never sent a ledger request
			player.cache_locale = french_locale;
			const std::size_t bot_mark = bot.conn.queued_bytes().size();
			const std::size_t player_mark = player.conn.queued_bytes().size();
			sim.push_cache_updates(lists);
			const auto resources_of = [](const std::vector<net::message>& queued)
			{
				std::vector<std::uint16_t> found;
				for (const net::message& message : queued)
				{
					const std::optional<net::cache_update> update = net::cache_update::deserialize(message);
					if (update.has_value())
					{
						found.push_back(update->resource);
					}
				}
				return found;
			};
			const std::vector<std::uint16_t> bot_got = resources_of(self_test_queued_messages(bot, bot_mark));
			const std::vector<std::uint16_t> player_got = resources_of(self_test_queued_messages(player, player_mark));
			check(bot_got == std::vector<std::uint16_t>{english_resource} &&
			          player_got == std::vector<std::uint16_t>{french_resource},
			      "cache push: each session gets only its own locale's list, and a session that never asked gets the default's");
		}

		// --- the commands, run as the parser hands them over ---
		chat_commands::chat_command_context gm_context{sim, gm_character, 0, game::gm_role_level, gm.name};
		chat_commands::chat_command_context bot_context{sim, bot_character, 0, game::gm_role_level, bot.name};
		bot_context.bot_grant = true;
		const auto run = [&catalog](chat_commands::chat_command_context& context, chat_commands::chat_command& command,
		                            chat_command_id id, std::vector<std::string> words)
		{
			std::vector<game::parsed_argument> args;
			const game::chat_command_parse_result parsed =
				game::validate_chat_command(words, def_of(catalog, id), game::gm_role_level, args);
			if (parsed.code != net::chat_command_notice::ok)
			{
				chat_command_result refused;
				refused.code = parsed.code;
				refused.args = parsed.notice_arguments;
				return refused;
			}
			return command.execute(context, args);
		};
		const auto first_is = [](const chat_command_result& result, std::string_view key)
		{
			return !result.args.empty() && result.args[0] == key;
		};
		chat_commands::cmd_set_level set_level;
		chat_commands::cmd_set_stats set_stats;
		chat_commands::cmd_learn_spell learn;
		chat_commands::cmd_forget_spell forget;
		// the last queued unit of a label holds an op of `kind` on `table` with each named value
		const auto last_unit_holds = [&units_of](std::string_view label, write_kind kind, std::string_view table,
		                                         const hb::shared::db::fields& values)
		{
			const std::vector<write_unit> units = units_of(label);
			return !units.empty() && std::ranges::any_of(units.back().ops, [&](const write_op& op)
			{
				const hb::shared::db::fields& carried = op.kind == write_kind::remove ? op.condition : op.values;
				return op.kind == kind && op.table == table &&
				       std::ranges::all_of(values, [&carried](const auto& value)
				                           { return carried.contains(value.first) && carried.at(value.first) == value.second; });
			});
		};

		// the target guard: a bot names itself or another bot, never a human
		chat_commands::cmd_create_item create;
		const auto lowest_item = std::ranges::min_element(rig.items.definitions(), {},
		                                                  [](const auto& entry) { return entry.first; });
		check(lowest_item != rig.items.definitions().end(), "target guard: the item catalog holds an item");
		if (lowest_item == rig.items.definitions().end())
		{
			return check.ok();
		}
		const std::size_t human_rows = player.inventory.size();
		const chat_command_result item_on_human = run(bot_context, create, chat_command_id::create_item,
		                                              {std::to_string(lowest_item->first), "1", "Human"});
		const chat_command_result all_on_human =
			run(bot_context, learn, chat_command_id::learn_spell, {"all", "Human", "--force"});
		check(first_is(item_on_human, "chatcmd.item_create.fail.player") && player.inventory.size() == human_rows &&
		          first_is(all_on_human, "chatcmd.learn_spell.fail.player") && player.known_spells.empty(),
		      "target guard: a bot's /createitem and /learnspell all on a human read as absent and change nothing");
		const chat_command_result on_human = run(bot_context, set_level, chat_command_id::set_level, {"2", "Human"});
		const chat_command_result on_bot = run(bot_context, set_level, chat_command_id::set_level, {"2", "Bottwo"});
		const chat_command_result on_self = run(bot_context, set_level, chat_command_id::set_level, {"2"});
		check(first_is(on_human, "chatcmd.set_level.fail.player") && player.stats.level == gm_min_level &&
		          on_bot.code == net::chat_command_notice::ok && other_bot.stats.level == 2 &&
		          on_self.code == net::chat_command_notice::ok && bot.stats.level == 2,
		      "target guard: a bot-granted run on a human reads as absent; itself and another bot are reached");

		// /setlevel: the caps, the build kept or reset, no experience held
		const int max_level = sim.m_levels.max_level();
		const int points_per_level = sim.m_leveling.points_per_level;
		gm.experience = 1;
		const int gm_hp_before = gm.current_hp;
		const chat_command_result capped = run(gm_context, set_level, chat_command_id::set_level, {"99999"});
		check(gm.current_hp == gm_hp_before && gm.max_hp > gm_hp_before &&
		          last_unit_holds(unit_gm_level, write_kind::update, characters_table,
		                          {{"level", std::int64_t{max_level}}, {"experience", std::int64_t{0}}}),
		      "setlevel: a raise is never a heal; the save unit carries the level and no experience");
		player.entity.set_faction(game::faction::traveler);
		const chat_command_result traveler =
			run(gm_context, set_level, chat_command_id::set_level, {"99999", "Human"});
		const chat_command_result zero = run(gm_context, set_level, chat_command_id::set_level, {"0"});
		check(first_is(capped, "chatcmd.set_level.capped") && gm.stats.level == max_level && gm.experience == 0 &&
		          gm.unspent_stat_points == earned_stat_points(max_level, points_per_level) &&
		          first_is(traveler, "chatcmd.set_level.capped") && player.stats.level == game::traveler_level_cap &&
		          zero.code == net::chat_command_notice::bad_value && gm.stats.level == max_level,
		      "setlevel: above the cap sets max_level (a traveler its cap) with every point unspent; 0 is refused");
		player.entity.set_faction(game::faction::aresden);

		// /setstats: bounds, the budget, a sound build
		const std::string base = std::to_string(net::character_stat_base);
		const std::string under = std::to_string(net::character_stat_base - 1);
		const std::string over = std::to_string(sim.m_combat.stat_cap_per + 1);
		const chat_command_result low =
			run(gm_context, set_stats, chat_command_id::set_stats, {under, base, base, base, base, base, base});
		const chat_command_result high =
			run(gm_context, set_stats, chat_command_id::set_stats, {base, base, base, base, base, base, over});
		check(low.code == net::chat_command_notice::bad_value && first_is(low, "chatcmd.set_stats.param.str") &&
		          high.code == net::chat_command_notice::bad_value && first_is(high, "chatcmd.set_stats.param.agi"),
		      "setstats: a stat under the base or over the cap is bad_value naming that stat");
		constexpr int lowered_level = 3;
		static_cast<void>(sim.gm_set_level(player_character, lowered_level));
		const int earned_low = earned_stat_points(lowered_level, points_per_level);
		const std::string too_much = std::to_string(net::character_stat_base + earned_low + 1);
		const chat_command_result budget = run(gm_context, set_stats, chat_command_id::set_stats,
		                                       {too_much, base, base, base, base, base, base, "Human"});
		const bool budget_named = first_is(budget, "chatcmd.set_stats.fail.budget") && budget.args.size() == 4 &&
		                          earned_stat_points(std::stoi(budget.args[3]), points_per_level) >= earned_low + 1 &&
		                          earned_stat_points(std::stoi(budget.args[3]) - 1, points_per_level) < earned_low + 1;
		check(budget_named && player.stats.strength == net::character_stat_base,
		      "setstats: a build past the level's points is refused, naming the lowest level that affords it");
		const std::string fitting = std::to_string(net::character_stat_base + earned_low);
		const chat_command_result sound = run(gm_context, set_stats, chat_command_id::set_stats,
		                                      {fitting, base, base, base, base, base, base, "Human"});
		stat_block checked = player.stats;
		check(sound.code == net::chat_command_notice::ok && player.stats.strength == net::character_stat_base + earned_low &&
		          player.unspent_stat_points == 0 &&
		          last_unit_holds(unit_gm_stats, write_kind::update, characters_table,
		                          {{"strength", std::int64_t{net::character_stat_base + earned_low}},
		                           {"unspent_stat_points", std::int64_t{0}}}) &&
		          check_entry_stats(checked, sim.m_combat.stat_cap_per, points_per_level).reasons.empty(),
		      "setstats: a build the level affords lands with the rest unspent, and the login check finds it sound");
		player.current_hp = player.max_hp;
		const int hp_high = player.current_hp;
		const chat_command_result dropped = run(gm_context, set_level, chat_command_id::set_level, {"1", "Human"});
		checked = player.stats;
		check(first_is(dropped, "chatcmd.set_level.reset") && player.stats.strength == net::character_stat_base &&
		          player.unspent_stat_points == net::character_creation_points && player.max_hp < hp_high &&
		          player.current_hp == player.max_hp &&
		          check_entry_stats(checked, sim.m_combat.stat_cap_per, points_per_level).reasons.empty(),
		      "setlevel: a level that cannot afford the build puts all seven back to the base, every point unspent");
		for (int* stat : primary_stat_fields(other_bot.stats))
		{
			*stat = sim.m_combat.stat_cap_per; // more than even max_level earns
		}
		const chat_command_result capped_reset =
			run(gm_context, set_level, chat_command_id::set_level, {"99999", "Bottwo"});
		check(first_is(capped_reset, "chatcmd.set_level.capped_reset") && capped_reset.args.size() == 4 &&
		          other_bot.stats.level == max_level && other_bot.stats.strength == net::character_stat_base,
		      "setlevel: capped and reset at once tells the GM both");

		// /reset (HB-0866): stat, mastery, profession, level, and the two refusals
		{
			chat_commands::cmd_reset reset;
			constexpr int reset_level = 5;
			constexpr std::uint8_t first_mastery = 1;
			constexpr std::uint8_t second_mastery = 2;
			constexpr std::uint8_t mastery_value = 40;
			constexpr std::uint32_t mastery_progress = 7;
			constexpr std::uint16_t reset_profession = 3;
			constexpr std::uint16_t reset_skill = 25;
			constexpr std::int64_t experience_held = 123;
			static_cast<void>(sim.gm_set_level(player_character, reset_level));
			const int level_points = earned_stat_points(reset_level, points_per_level);
			const auto dirty_player = [&]()
			{
				player.stats.strength = net::character_stat_base + 1;
				player.stats.vitality = net::character_stat_base + 2;
				player.unspent_stat_points = level_points - 3;
				player.experience = experience_held;
			};
			dirty_player();
			player.masteries = {{first_mastery, mastery_value, mastery_progress}, {second_mastery, mastery_value, 0}};
			player.professions = {{reset_profession, reset_skill}};
			stat_block fresh_build = player.stats;
			for (int* stat : primary_stat_fields(fresh_build))
			{
				*stat = net::character_stat_base;
			}
			const int expected_max_hp = sim.m_combat.max_hp.evaluate(fresh_build); // all-10 stats at the test's level

			// stat: stats to 10, the level's points unspent, masteries and level untouched
			std::size_t mark = player.conn.queued_bytes().size();
			const chat_command_result stat_result = run(gm_context, reset, chat_command_id::reset, {"stat", "Human"});
			const std::vector<net::message> stat_sent = self_test_queued_messages(player, mark);
			check(stat_result.code == net::chat_command_notice::ok && first_is(stat_result, "chatcmd.reset.done.stat") &&
			          stat_result.args.size() == 3 && stat_result.args[2] == std::to_string(level_points) &&
			          player.stats.strength == net::character_stat_base && player.stats.vitality == net::character_stat_base &&
			          player.unspent_stat_points == level_points && player.stats.level == reset_level &&
			          player.experience == experience_held && player.masteries.size() == 2 &&
			          player.masteries[0].mastery == mastery_value && player.max_hp == expected_max_hp &&
			          player.current_hp <= player.max_hp &&
			          count_of(stat_sent, net::message_id::stats_updated) == 1 &&
			          last_unit_holds(unit_gm_stats, write_kind::update, characters_table,
			                          {{"strength", std::int64_t{net::character_stat_base}},
			                           {"unspent_stat_points", std::int64_t{level_points}}}),
			      "reset stat: every stat at the base, the level's points unspent, saved and sent; the rest untouched");

			// mastery: every value and progress 0, nothing else moves
			dirty_player();
			mark = player.conn.queued_bytes().size();
			const chat_command_result mastery_result =
				run(gm_context, reset, chat_command_id::reset, {"mastery", "--player", "Human"});
			const std::vector<net::message> mastery_sent = self_test_queued_messages(player, mark);
			// a shaped overwrite carries its table on the shape, not on the op
			const std::vector<write_unit> mastery_units = units_of(unit_gm_reset_mastery);
			const bool mastery_rows_written =
				mastery_units.size() == 1 && mastery_units[0].ops.size() == 2 &&
				std::ranges::all_of(mastery_units[0].ops, [](const write_op& op)
				                    { return op.kind == write_kind::overwrite && op.shape != nullptr &&
				                             op.shape->table == character_masteries_table; });
			check(first_is(mastery_result, "chatcmd.reset.done.mastery") && mastery_result.args.size() == 2 &&
			          std::ranges::all_of(player.masteries, [](const net::character_mastery_entry& held)
			                              { return held.mastery == 0 && held.progress == 0; }) &&
			          player.stats.strength == net::character_stat_base + 1 && player.professions.size() == 1 &&
			          count_of(mastery_sent, net::message_id::character_masteries) == 1 &&
			          mastery_rows_written,
			      "reset mastery: every mastery and its progress at 0, saved and sent; stats and professions untouched");

			// profession: every learned profession gone, the rows removed
			mark = player.conn.queued_bytes().size();
			const chat_command_result profession_result =
				run(gm_context, reset, chat_command_id::reset, {"profession", "Human"});
			const std::vector<net::message> profession_sent = self_test_queued_messages(player, mark);
			check(first_is(profession_result, "chatcmd.reset.done.profession") && player.professions.empty() &&
			          player.stats.strength == net::character_stat_base + 1 &&
			          count_of(profession_sent, net::message_id::profession_skills) == 1 &&
			          last_unit_holds(unit_gm_reset_profession, write_kind::remove, character_professions_table,
			                          {{"profession_id", std::int64_t{reset_profession}}}),
			      "reset profession: every profession unlearned, rows removed and the list sent");

			// level: level 1, no experience, the level-1 points; masteries untouched
			player.masteries = {{first_mastery, mastery_value, 0}};
			player.professions = {{reset_profession, reset_skill}};
			mark = player.conn.queued_bytes().size();
			const chat_command_result level_result = run(gm_context, reset, chat_command_id::reset, {"level", "Human"});
			const std::vector<net::message> level_sent = self_test_queued_messages(player, mark);
			check(first_is(level_result, "chatcmd.reset.done.level") && level_result.args.size() == 3 &&
			          level_result.args[2] == std::to_string(net::character_creation_points) &&
			          player.stats.level == gm_min_level && player.experience == 0 &&
			          player.stats.strength == net::character_stat_base &&
			          player.unspent_stat_points == net::character_creation_points &&
			          player.masteries[0].mastery == mastery_value && player.professions.size() == 1 &&
			          count_of(level_sent, net::message_id::entity_experience) >= 1 &&
			          count_of(level_sent, net::message_id::stats_updated) == 1 &&
			          last_unit_holds(unit_gm_level, write_kind::update, characters_table,
			                          {{"level", std::int64_t{gm_min_level}}, {"experience", std::int64_t{0}}}),
			      "reset level: level 1, no experience, the level-1 points unspent, saved and sent; masteries and professions kept");

			// the refusals
			const chat_command_result bad_word = run(gm_context, reset, chat_command_id::reset, {"everything"});
			const chat_command_result absent = run(gm_context, reset, chat_command_id::reset, {"stat", "Nobodyhere"});
			const chat_command_result reset_self = run(gm_context, reset, chat_command_id::reset, {"mastery"});
			check(bad_word.code == net::chat_command_notice::command_failed && first_is(bad_word, "chatcmd.reset.fail.what") &&
			          absent.code == net::chat_command_notice::command_failed && first_is(absent, "chatcmd.reset.fail.player") &&
			          reset_self.code == net::chat_command_notice::ok && reset_self.target_character_id == gm_character,
			      "reset: an unknown word and an absent player are refused; no player names the caller");
		}

		// /setskill (HB-0903): set on a learned profession, learn plus set, both clamps, the refusals
		{
			chat_commands::cmd_set_skill set_skill;
			const world_runtime::profession_definition* mining = sim.profession_of(game::profession_mining_id);
			const world_runtime::profession_definition* cooking = sim.profession_of(game::profession_cooking_id);
			check(mining != nullptr && cooking != nullptr, "setskill: the roster holds Mining and Cooking");
			if (mining != nullptr && cooking != nullptr)
			{
				constexpr std::uint16_t held_skill = 7;
				constexpr int set_value = 55;
				constexpr std::int64_t far_above = 1'000'000; // far past any skill_max
				player.professions = {{static_cast<std::uint16_t>(mining->id), held_skill, 300, 0}};
				player.professions_unsaved.clear();
				// set on a learned profession: skill and progress overwritten, saved, sent, no learn
				std::size_t mark = player.conn.queued_bytes().size();
				const chat_command_result set_result = run(gm_context, set_skill, chat_command_id::set_skill,
				                                           {"mining", std::to_string(set_value), "Human"});
				const std::vector<net::message> set_sent = self_test_queued_messages(player, mark);
				check(set_result.code == net::chat_command_notice::ok && first_is(set_result, "chatcmd.set_skill.ok") &&
				          set_result.args.size() == 4 && set_result.args[3] == std::to_string(set_value) &&
				          player.professions.size() == 1 && player.professions[0].skill == set_value &&
				          player.professions[0].progress == 0 &&
				          count_of(set_sent, net::message_id::profession_skills) == 1 &&
				          last_unit_holds(unit_gm_set_profession, write_kind::update, character_professions_table,
				                          {{"skill", std::int64_t{set_value}}, {"progress", std::int64_t{0}}}),
				      "setskill: a learned profession takes the level, progress cleared, saved and sent");
				// learn plus set: a missing profession is learned (id by digits) with no cost or trainer
				mark = player.conn.queued_bytes().size();
				const chat_command_result learn_result =
					run(gm_context, set_skill, chat_command_id::set_skill,
					    {std::to_string(cooking->id), std::to_string(set_value), "--player", "Human"});
				const std::vector<net::message> learn_sent = self_test_queued_messages(player, mark);
				const bool learned_held = player.professions.size() == 2 &&
				                          sim.learned_profession(player, cooking->id) != nullptr &&
				                          sim.learned_profession(player, cooking->id)->skill == set_value;
				check(learn_result.code == net::chat_command_notice::ok &&
				          first_is(learn_result, "chatcmd.set_skill.learned") && learned_held &&
				          count_of(learn_sent, net::message_id::profession_skills) == 1 &&
				          last_unit_holds(unit_gm_set_profession, write_kind::insert, character_professions_table,
				                          {{"profession_id", std::int64_t{cooking->id}},
				                           {"skill", std::int64_t{set_value}}}),
				      "setskill: a missing profession is learned and set, saved and sent");
				// clamps: above the maximum and 0 below the first level
				const chat_command_result high = run(gm_context, set_skill, chat_command_id::set_skill,
				                                     {"Cooking", std::to_string(far_above), "Human"});
				check(first_is(high, "chatcmd.set_skill.capped") && high.args.size() == 5 &&
				          sim.learned_profession(player, cooking->id)->skill == cooking->skill_max,
				      "setskill: a level above the profession's maximum is held to it and says what was asked");
				const chat_command_result low = run(gm_context, set_skill, chat_command_id::set_skill,
				                                    {"cooking", "0", "Human"});
				check(first_is(low, "chatcmd.set_skill.capped") &&
				          sim.learned_profession(player, cooking->id)->skill == game::profession_skill_start,
				      "setskill: level 0 is held to the first level");
				// a refused unit (HB-0845): an update gives the old skill back, a learn is forgotten again
				constexpr int refused_value = 10;
				const int kept_skill = sim.learned_profession(player, mining->id)->skill;
				static_cast<void>(run(gm_context, set_skill, chat_command_id::set_skill,
				                      {"mining", std::to_string(refused_value), "Human"}));
				std::vector<write_unit> refused_update = units_of(unit_gm_set_profession);
				const bool update_moved = sim.learned_profession(player, mining->id)->skill == refused_value;
				mark = player.conn.queued_bytes().size();
				const bool update_watched = !refused_update.empty() && static_cast<bool>(refused_update.back().on_refused);
				if (update_watched)
				{
					refused_update.back().on_refused();
				}
				const std::vector<net::message> update_resent = self_test_queued_messages(player, mark);
				check(update_moved && update_watched && sim.learned_profession(player, mining->id)->skill == kept_skill &&
				          count_of(update_resent, net::message_id::profession_skills) == 1,
				      "setskill (HB-0845): a refused update gives the old skill back and resends the skills");
				// a gain after the set is kept when the unit is then refused
				static_cast<void>(run(gm_context, set_skill, chat_command_id::set_skill,
				                      {"mining", std::to_string(refused_value), "Human"}));
				std::vector<write_unit> gained_after = units_of(unit_gm_set_profession);
				constexpr std::uint16_t gained_skill = 99;
				sim.learned_profession(player, mining->id)->skill = gained_skill;
				if (!gained_after.empty() && gained_after.back().on_refused)
				{
					gained_after.back().on_refused();
				}
				check(!gained_after.empty() && sim.learned_profession(player, mining->id)->skill == gained_skill,
				      "setskill (HB-0845): a refused update leaves a skill that moved after the set");
				std::erase_if(player.professions, [&cooking](const net::profession_skill_entry& held)
				              { return held.profession_id == cooking->id; });
				static_cast<void>(run(gm_context, set_skill, chat_command_id::set_skill,
				                      {"cooking", std::to_string(refused_value), "Human"}));
				std::vector<write_unit> refused_learn = units_of(unit_gm_set_profession);
				const bool learn_moved = sim.learned_profession(player, cooking->id) != nullptr;
				mark = player.conn.queued_bytes().size();
				const bool learn_watched = !refused_learn.empty() && static_cast<bool>(refused_learn.back().on_refused);
				if (learn_watched)
				{
					refused_learn.back().on_refused();
				}
				const std::vector<net::message> learn_resent = self_test_queued_messages(player, mark);
				check(learn_moved && learn_watched && sim.learned_profession(player, cooking->id) == nullptr &&
				          count_of(learn_resent, net::message_id::profession_skills) == 1,
				      "setskill (HB-0845): a refused learn forgets the profession and resends the skills");
				// the refusals and the self default
				const chat_command_result unknown_profession =
					run(gm_context, set_skill, chat_command_id::set_skill, {"no_such_profession", "5", "Human"});
				const chat_command_result absent_player =
					run(gm_context, set_skill, chat_command_id::set_skill, {"mining", "5", "Nobodyhere"});
				const chat_command_result on_self = run(gm_context, set_skill, chat_command_id::set_skill, {"mining", "5"});
				check(unknown_profession.code == net::chat_command_notice::command_failed &&
				          first_is(unknown_profession, "chatcmd.set_skill.fail.profession") &&
				          absent_player.code == net::chat_command_notice::command_failed &&
				          first_is(absent_player, "chatcmd.set_skill.fail.player") &&
				          on_self.code == net::chat_command_notice::ok && on_self.target_character_id == gm_character &&
				          sim.learned_profession(gm, mining->id) != nullptr,
				      "setskill: an unknown profession and an absent player are refused; no player names the caller");
			}
		}

		// /goto (HB-0718): a tile on the same map, another map, a blocked tile falling back, the refusals
		{
			chat_commands::cmd_go_to go_to;
			const game::map_data* home = maps.map_of(field->identity.id);
			std::optional<map_identity> away_identity; // a copy: loaded_maps() returns a temporary
			for (const map_identity& candidate : maps.loaded_maps())
			{
				if (!away_identity.has_value() && candidate.id != field->identity.id &&
				    maps.map_of(candidate.id) != nullptr)
				{
					away_identity = candidate;
				}
			}
			const map_identity* away = away_identity.has_value() ? &*away_identity : nullptr;
			std::optional<std::pair<int, int>> blocked;
			std::optional<std::pair<int, int>> open_away;
			const game::map_data* away_map = away != nullptr ? maps.map_of(away->id) : nullptr;
			for (int y = 0; home != nullptr && y < home->height && !blocked.has_value(); ++y)
			{
				for (int x = 0; x < home->width && !blocked.has_value(); ++x)
				{
					if (home->in_bounds(x, y) && !home->is_passable(x, y))
					{
						blocked = std::pair<int, int>{x, y};
					}
				}
			}
			for (int y = 0; away_map != nullptr && y < away_map->height && !open_away.has_value(); ++y)
			{
				for (int x = 0; x < away_map->width && !open_away.has_value(); ++x)
				{
					if (away_map->is_passable(x, y))
					{
						open_away = std::pair<int, int>{x, y};
					}
				}
			}
			check(home != nullptr && away != nullptr && blocked.has_value() && open_away.has_value(),
			      "goto: a home map with a blocked tile and a second loaded map with an open tile exist");
			if (home != nullptr && away != nullptr && blocked.has_value() && open_away.has_value())
			{
				constexpr int step_east = 2; // inside the clear field, off every seeded body
				const int to_x = field->centre.x + step_east;
				const int to_y = field->centre.y;
				const chat_command_result same_map =
					run(gm_context, go_to, chat_command_id::go_to,
					    {field->identity.name, std::to_string(to_x), std::to_string(to_y)});
				check(same_map.code == net::chat_command_notice::ok && first_is(same_map, "chatcmd.goto.ok") &&
				          same_map.args.size() == 5 && gm.map_id == field->identity.id &&
				          gm.entity.tile_x() == to_x && gm.entity.tile_y() == to_y &&
				          same_map.target_character_id == gm_character,
				      "goto: a free tile on the same map is landed on exactly, naming the caller");
				const chat_command_result other_map =
					run(gm_context, go_to, chat_command_id::go_to,
					    {std::to_string(away->id), std::to_string(open_away->first), std::to_string(open_away->second)});
				check(other_map.code == net::chat_command_notice::ok && first_is(other_map, "chatcmd.goto.ok") &&
				          gm.map_id == away->id && gm.entity.tile_x() == open_away->first &&
				          gm.entity.tile_y() == open_away->second,
				      "goto: another map, by id, lands on the asked open tile");
				const chat_command_result fell_back =
					run(gm_context, go_to, chat_command_id::go_to,
					    {field->identity.name, std::to_string(blocked->first), std::to_string(blocked->second)});
				check(fell_back.code == net::chat_command_notice::ok && first_is(fell_back, "chatcmd.goto.fallback") &&
				          gm.map_id == field->identity.id && home->is_passable(gm.entity.tile_x(), gm.entity.tile_y()) &&
				          (gm.entity.tile_x() != blocked->first || gm.entity.tile_y() != blocked->second),
				      "goto: a blocked tile falls back to the start point on a walkable tile");
				const chat_command_result no_tile = run(gm_context, go_to, chat_command_id::go_to, {away->name});
				check(no_tile.code == net::chat_command_notice::ok && first_is(no_tile, "chatcmd.goto.ok") &&
				          gm.map_id == away->id && away_map->is_passable(gm.entity.tile_x(), gm.entity.tile_y()),
				      "goto: no tile goes to the map's start point");
				const chat_command_result other_player =
					run(gm_context, go_to, chat_command_id::go_to, {away->name, "--player", "Human"});
				check(other_player.code == net::chat_command_notice::ok && other_player.target_character_id == player_character &&
				          player.map_id == away->id,
				      "goto: --player moves that player, not the caller");
				const std::int64_t before_map = gm.map_id;
				const chat_command_result unknown_map =
					run(gm_context, go_to, chat_command_id::go_to, {"no_such_map_anywhere"});
				const chat_command_result absent_player =
					run(gm_context, go_to, chat_command_id::go_to, {away->name, "--player", "Nobodyhere"});
				const chat_command_result half_tile =
					run(gm_context, go_to, chat_command_id::go_to, {away->name, "5"});
				check(unknown_map.code == net::chat_command_notice::command_failed &&
				          first_is(unknown_map, "chatcmd.goto.fail.map") &&
				          absent_player.code == net::chat_command_notice::command_failed &&
				          first_is(absent_player, "chatcmd.goto.fail.player") &&
				          half_tile.code == net::chat_command_notice::command_failed &&
				          first_is(half_tile, "chatcmd.goto.fail.tile") && gm.map_id == before_map,
				      "goto: an unknown map, an offline player and an x without y are refused and move nobody");
				// 2^32 + a valid column would wrap onto that column through a bare int cast
				constexpr std::int64_t wrap_span = std::int64_t{1} << 32;
				const chat_command_result wrapped =
					run(gm_context, go_to, chat_command_id::go_to,
					    {away->name, std::to_string(open_away->first + wrap_span), std::to_string(open_away->second)});
				check(wrapped.code == net::chat_command_notice::ok && first_is(wrapped, "chatcmd.goto.fallback"),
				      "goto: a column past the int range falls back to the start point instead of wrapping onto a tile");
			}
		}

		// /learnspell: the gates, force, all; /forgetspell
		const spell_definition* gated = nullptr;
		std::size_t learnable = 0;
		std::size_t met_at_base = 0;
		for (const auto& [id, spell] : sim.m_spells.definitions())
		{
			if (!spell.learnable)
			{
				continue;
			}
			++learnable;
			const bool meets = net::character_stat_base >= spell.required_int &&
			                   net::character_stat_base >= spell.required_spirit;
			met_at_base += meets ? 1 : 0;
			if (spell.required_int > net::character_stat_base && (gated == nullptr || spell.id < gated->id))
			{
				gated = &spell;
			}
		}
		check(gated != nullptr, "learnspell: the catalog holds a learnable spell above the base INT");
		if (gated == nullptr)
		{
			return check.ok();
		}
		const std::string gated_id = std::to_string(gated->id);
		const chat_command_result short_int = run(gm_context, learn, chat_command_id::learn_spell, {gated_id, "Human"});
		const chat_command_result unknown = run(gm_context, learn, chat_command_id::learn_spell, {"no_such_spell"});
		const std::size_t learn_mark = player.conn.queued_bytes().size();
		const chat_command_result forced =
			run(gm_context, learn, chat_command_id::learn_spell, {gated_id, "--player", "Human", "--force"});
		const chat_command_result again = run(gm_context, learn, chat_command_id::learn_spell, {gated_id, "Human", "--on"});
		check(first_is(short_int, "chatcmd.learn_spell.fail.int") && first_is(unknown, "chatcmd.learn_spell.fail.spell") &&
		          forced.code == net::chat_command_notice::ok && sim.knows_spell(player, gated->id) &&
		          learned_ids(self_test_queued_messages(player, learn_mark)) ==
		              std::vector<std::uint16_t>{static_cast<std::uint16_t>(gated->id)} &&
		          first_is(again, "chatcmd.learn_spell.fail.known"),
		      "learnspell: INT short refused, force teaches it with one spell_learned, a known or unknown spell refused");
		const chat_command_result flagged_learn =
			run(gm_context, learn, chat_command_id::learn_spell, {gated_id, "--force"});
		const chat_command_result flagged_item = run(gm_context, create, chat_command_id::create_item,
		                                             {std::to_string(lowest_item->first), "1", "--on"});
		check(flagged_learn.code == net::chat_command_notice::ok && sim.knows_spell(gm, gated->id) &&
		          flagged_item.code == net::chat_command_notice::ok && flagged_item.target_character_id == gm_character,
		      "flags: /learnspell <spell> --force and /createitem <item> 1 --on reach the caller");
		const std::size_t all_mark = bot.conn.queued_bytes().size();
		const chat_command_result all_met = run(bot_context, learn, chat_command_id::learn_spell, {"ALL"});
		const std::vector<std::uint16_t> met_ids = learned_ids(self_test_queued_messages(bot, all_mark));
		const std::size_t forced_mark = other_bot.conn.queued_bytes().size();
		const chat_command_result all_forced =
			run(bot_context, learn, chat_command_id::learn_spell, {"all", "--force", "Bottwo"});
		const std::vector<std::uint16_t> forced_ids = learned_ids(self_test_queued_messages(other_bot, forced_mark));
		check(bot.known_spells.size() == met_at_base && met_ids.size() == met_at_base &&
		          std::ranges::is_sorted(met_ids) && !sim.knows_spell(bot, gated->id) &&
		          (met_at_base == 0 ? first_is(all_met, "chatcmd.learn_spell.fail.none")
		                            : first_is(all_met, "chatcmd.learn_spell.ok_all")),
		      "learnspell all: every learnable spell the base stats meet, ascending, one spell_learned each");
		const std::vector<write_unit> learn_units = units_of(unit_gm_spell_learn);
		const bool all_rows = !learn_units.empty() && learn_units.back().ops.size() == learnable &&
		                      std::ranges::all_of(learn_units.back().ops, [other_bot_character](const write_op& op)
		{
			return op.kind == write_kind::insert && op.table == character_spells_table &&
			       op.values.at("character_id") == hb::shared::db::value{other_bot_character};
		});
		check(first_is(all_forced, "chatcmd.learn_spell.ok_all") && other_bot.known_spells.size() == learnable &&
		          forced_ids.size() == learnable && std::ranges::is_sorted(forced_ids) &&
		          sim.knows_spell(other_bot, gated->id) && all_rows,
		      "learnspell all force: every learnable spell whatever the stats, one insert each in one unit");

		// /forgetspell mid-cast: the cast ends before spell_forgotten, and the row goes
		player.cast_armed = true;
		player.cast_released = true;
		player.cast_spell_id = gated->id;
		const std::size_t forget_mark = player.conn.queued_bytes().size();
		const chat_command_result forgot = run(gm_context, forget, chat_command_id::forget_spell, {gated_id, "Human"});
		const std::vector<net::message> forget_sent = self_test_queued_messages(player, forget_mark);
		const auto position_of = [&forget_sent](net::message_id id)
		{
			return std::ranges::find_if(forget_sent, [id](const net::message& message)
			                            { return net::peek_message_id(message) == id; }) - forget_sent.begin();
		};
		const auto forgotten_at = position_of(net::message_id::spell_forgotten);
		const auto cancelled_at = position_of(net::message_id::spell_cast_cancelled);
		const bool told = forgotten_at < static_cast<std::ptrdiff_t>(forget_sent.size()) &&
		                  net::spell_forgotten::deserialize(forget_sent[forgotten_at]).has_value() &&
		                  net::spell_forgotten::deserialize(forget_sent[forgotten_at])->spell_ids ==
		                      std::vector<std::uint16_t>{static_cast<std::uint16_t>(gated->id)};
		const chat_command_result not_known =
			run(gm_context, forget, chat_command_id::forget_spell, {gated_id, "Human"});
		check(forgot.code == net::chat_command_notice::ok && !sim.knows_spell(player, gated->id) && told &&
		          !player.cast_armed && cancelled_at < forgotten_at &&
		          last_unit_holds(unit_gm_spell_forget, write_kind::remove, character_spells_table,
		                          {{"character_id", player_character}, {"spell_id", std::int64_t{gated->id}}}) &&
		          first_is(not_known, "chatcmd.forget_spell.fail.unknown"),
		      "forgetspell: a mid-cast spell's cast ends, then spell_forgotten; the row is removed; not held is refused");

		// a refused learn and a refused forget (HB-0845): the book and the client are put back
		{
			const auto spell_unit = [&units_of](std::string_view label) { return units_of(label).back(); };
			const auto sent_since = [&player](std::size_t from, net::message_id id)
			{
				return count_of(self_test_queued_messages(player, from), id);
			};
			static_cast<void>(run(gm_context, learn, chat_command_id::learn_spell, {gated_id, "--player", "Human", "--force"}));
			const write_unit refused_teach = spell_unit(unit_gm_spell_learn);
			const bool taught_now = sim.knows_spell(player, gated->id);
			std::size_t refusal_mark = player.conn.queued_bytes().size();
			if (refused_teach.on_refused)
			{
				refused_teach.on_refused();
			}
			check(taught_now && static_cast<bool>(refused_teach.on_refused) && !sim.knows_spell(player, gated->id) &&
			          sent_since(refusal_mark, net::message_id::spell_forgotten) == 1,
			      "learnspell (HB-0845): a refused unit takes the spell out of the book and tells the client");
			static_cast<void>(run(gm_context, learn, chat_command_id::learn_spell, {gated_id, "--player", "Human", "--force"}));
			static_cast<void>(run(gm_context, forget, chat_command_id::forget_spell, {gated_id, "Human"}));
			const write_unit refused_forget = spell_unit(unit_gm_spell_forget);
			const bool forgotten_now = !sim.knows_spell(player, gated->id);
			refusal_mark = player.conn.queued_bytes().size();
			if (refused_forget.on_refused)
			{
				refused_forget.on_refused();
			}
			check(forgotten_now && static_cast<bool>(refused_forget.on_refused) && sim.knows_spell(player, gated->id) &&
			          sent_since(refusal_mark, net::message_id::spell_learned) == 1,
			      "forgetspell (HB-0845): a refused unit gives the spell back to the book and tells the client");
			static_cast<void>(run(gm_context, forget, chat_command_id::forget_spell, {gated_id, "Human"}));
		}

		// /forgetspell of a spell a worn item also grants: the book loses it, the grant keeps it castable
		other_bot.granted_spells.push_back(gated->id);
		other_bot.cast_armed = true;
		other_bot.cast_spell_id = gated->id;
		const std::size_t granted_mark = other_bot.conn.queued_bytes().size();
		const chat_command_result granted_forgot =
			run(gm_context, forget, chat_command_id::forget_spell, {gated_id, "Bottwo"});
		const std::vector<net::message> granted_sent = self_test_queued_messages(other_bot, granted_mark);
		check(granted_forgot.code == net::chat_command_notice::ok && !sim.knows_spell(other_bot, gated->id) &&
		          has_spell(other_bot, gated->id) && other_bot.cast_armed &&
		          count_of(granted_sent, net::message_id::spell_forgotten) == 1 &&
		          count_of(granted_sent, net::message_id::spell_cast_cancelled) == 0,
		      "forgetspell: a worn-granted spell leaves the book only; it stays castable and its cast goes on");

		// /forgetspell all: the whole book in one unit, one bundle; a worn grant stays castable; an empty book is refused
		other_bot.granted_spells.push_back(static_cast<int>(other_bot.known_spells.front()));
		const int still_granted = other_bot.granted_spells.back();
		other_bot.cast_armed = true;
		other_bot.cast_spell_id = still_granted;
		const std::size_t book_size = other_bot.known_spells.size();
		const std::size_t all_forget_mark = other_bot.conn.queued_bytes().size();
		const chat_command_result forgot_all = run(gm_context, forget, chat_command_id::forget_spell, {"ALL", "Bottwo"});
		const std::vector<net::message> all_forget_sent = self_test_queued_messages(other_bot, all_forget_mark);
		const auto bundle_at = std::ranges::find_if(all_forget_sent, [](const net::message& message)
		                                            { return net::peek_message_id(message) == net::message_id::spell_forgotten; });
		const std::optional<net::spell_forgotten> bundle =
			bundle_at == all_forget_sent.end() ? std::nullopt : net::spell_forgotten::deserialize(*bundle_at);
		const std::vector<write_unit> forget_units = units_of(unit_gm_spell_forget);
		check(first_is(forgot_all, "chatcmd.forget_spell.ok_all") && book_size > 1 && other_bot.known_spells.empty() &&
		          bundle.has_value() && bundle->spell_ids.size() == book_size &&
		          count_of(all_forget_sent, net::message_id::spell_forgotten) == 1 &&
		          has_spell(other_bot, still_granted) && other_bot.cast_armed &&
		          !forget_units.empty() && forget_units.back().ops.size() == book_size,
		      "forgetspell all: the whole book in one unit and one bundle; a worn-granted spell stays castable");
		const chat_command_result forgot_none = run(gm_context, forget, chat_command_id::forget_spell, {"all", "Bottwo"});
		check(first_is(forgot_none, "chatcmd.forget_spell.fail.none"),
		      "forgetspell all: an empty book answers fail.none");
		return check.ok();
	}

} // namespace hb::server

#endif
