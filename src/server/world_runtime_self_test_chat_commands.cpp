#include "world_runtime.h"

#include "persistence_player.h"

#include "chat_commands/cmd_ban.h"
#include "chat_commands/cmd_gm.h"
#include "chat_commands/cmd_spawn.h"

#include "shared/game/chat_command_parse.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// HB-0478: the chat command infrastructure without a real command - the wire, the shared parser, the per-role
// cache blob, resolve, the link step and the audit statement. Debug builds only. Members declared in
// world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		using chat_commands::chat_command_id;
		using chat_commands::chat_command_manager;
		using chat_commands::chat_command_reason;

		constexpr std::uint16_t probe_id = static_cast<std::uint16_t>(chat_command_id::self_test_probe);
		constexpr std::uint16_t admin_role = 100;
		constexpr std::uint16_t orphan_row_id = 1234; // a row no class registers
		// the probe's audit detail (HB-0479): a target and one created item, so the audit unit shows both
		constexpr std::int64_t probe_target_character = 77;
		constexpr chat_commands::chat_command_created_item probe_item{.player_item_id = 9001, .item_id = 11,
		                                                              .quantity = 3, .color_id = 2};
		constexpr std::int64_t probe_log_id = 500;
		constexpr std::uint16_t probe_request_id = 0x0304; // HB-0529: distinct bytes, so the order shows on the wire

		// The probe: answers ok with its first argument echoed, so a run is visible in the reply.
		class probe_command final : public chat_commands::chat_command
		{
		public:
			chat_commands::chat_command_result execute(chat_commands::chat_command_context&,
			                                           std::span<const game::parsed_argument> args) override
			{
				chat_commands::chat_command_result result;
				if (!args.empty())
				{
					result.args.push_back(args.front().text);
				}
				result.target_character_id = probe_target_character;
				result.created_items.push_back(probe_item);
				return result;
			}
		};

		// /probe <amount:uint> [tint:word, admin only]
		game::chat_command_def probe_def(std::uint16_t command_role)
		{
			game::chat_command_def command;
			command.id = probe_id;
			command.invoker = "probe";
			command.role_level = command_role;
			command.description_key = "chatcmd.probe.desc";
			command.parameters.push_back(game::chat_command_parameter_def{
				0, game::chat_value_kind::unsigned_integer, false, game::player_role_level, "amount", "chatcmd.probe.param.amount"});
			command.parameters.push_back(game::chat_command_parameter_def{
				1, game::chat_value_kind::text_word, true, admin_role, "tint", "chatcmd.probe.param.tint"});
			return command;
		}

		net::chat_command_request request_of(std::vector<std::string> arguments)
		{
			net::chat_command_request request;
			request.command_id = probe_id;
			request.request_id = probe_request_id;
			request.arguments = std::move(arguments);
			return request;
		}

		void check_wire(hb::shared::util::self_test_checks& check)
		{
			check(static_cast<int>(net::message_id::chat_command_request) == 0x0202 &&
			          static_cast<int>(net::message_id::chat_command_result) == 0x0203,
			      "chat command wire: ids 0x0202 / 0x0203");
			const net::chat_command_request request = request_of({"12", "red"});
			const net::message wire = request.serialize();
			const std::vector<std::uint8_t> expected = {0x02, 0x02, 0xFF, 0xFF, 0x04, 0x03, 2, 2, '1', '2', 3, 'r', 'e', 'd'};
			check(wire.payload == expected, "chat command wire: u16 id, u16 request_id, u8 count, then u8 length + bytes");
			const auto back = net::chat_command_request::deserialize(wire);
			check(back.has_value() && back->command_id == probe_id && back->request_id == probe_request_id &&
			          back->arguments == request.arguments,
			      "chat command wire: the request round-trips");
			net::message trailing = wire;
			trailing.payload.push_back(0);
			check(!net::chat_command_request::deserialize(trailing).has_value(),
			      "chat command wire: a trailing byte is refused");
			net::message over = wire;
			over.payload[6] = static_cast<std::uint8_t>(net::chat_command_request::max_arguments + 1);
			check(!net::chat_command_request::deserialize(over).has_value(),
			      "chat command wire: more than 8 arguments is refused");
			net::message short_argument = wire;
			short_argument.payload.pop_back();
			check(!net::chat_command_request::deserialize(short_argument).has_value(),
			      "chat command wire: an argument longer than the payload is refused");

			net::chat_command_result result;
			result.command_id = probe_id;
			result.request_id = probe_request_id;
			result.code = net::chat_command_notice::bad_value;
			result.arguments = {"amount", "x"};
			const auto result_back = net::chat_command_result::deserialize(result.serialize());
			check(result_back.has_value() && result_back->code == net::chat_command_notice::bad_value &&
			          result_back->request_id == probe_request_id &&
			          result_back->arguments == result.arguments,
			      "chat command wire: the result round-trips");
			check(static_cast<int>(net::chat_command_notice::command_failed) == 6 &&
			          static_cast<int>(net::chat_reject::command_as_chat) == 7,
			      "chat command wire: the notice codes stop at command_failed = 6; command_as_chat = 7");
		}

		void check_parser(hb::shared::util::self_test_checks& check)
		{
			const game::chat_command_def command = probe_def(game::player_role_level);
			std::vector<game::parsed_argument> args;
			const auto code_of = [&command, &args](std::string_view line, std::uint16_t role)
			{ return game::parse_chat_command(line, command, role, args).code; };
			check(code_of("/probe", 0) == net::chat_command_notice::missing_argument,
			      "chat command parse: a required argument missing");
			check(code_of("/probe x", 0) == net::chat_command_notice::bad_value, "chat command parse: a bad value");
			check(code_of("/probe -3", 0) == net::chat_command_notice::bad_value,
			      "chat command parse: a negative unsigned is a bad value");
			check(code_of("/probe 5", 0) == net::chat_command_notice::ok && args.size() == 1 && args[0].number == 5,
			      "chat command parse: ok, the number parsed");
			check(code_of("/probe 5 red", 0) == net::chat_command_notice::too_many_arguments,
			      "chat command parse: a gated parameter counts as absent (too_many_arguments)");
			check(code_of("/probe 5 red", admin_role) == net::chat_command_notice::ok && args.size() == 2,
			      "chat command parse: at its role the gated parameter is accepted");
			check(code_of("/probe x red extra", 0) == net::chat_command_notice::too_many_arguments,
			      "chat command parse: the count is checked before any value");
			const game::chat_command_parse_result above =
				game::parse_chat_command("/probe 5", probe_def(admin_role), 0, args);
			check(above.code == net::chat_command_notice::unknown_command,
			      "chat command parse: a command above the role is unknown_command");

			game::chat_command_def say;
			say.invoker = "say";
			say.parameters.push_back(game::chat_command_parameter_def{0, game::chat_value_kind::player_name, false, 0, "who", ""});
			say.parameters.push_back(game::chat_command_parameter_def{1, game::chat_value_kind::text_rest, false, 0, "text", ""});
			check(game::parse_chat_command("/say Bob  hello there  ", say, 0, args).code == net::chat_command_notice::ok &&
			          args.size() == 2 && args[1].text == "hello there",
			      "chat command parse: text_rest takes the remainder, trimmed");
			check(!game::chat_command_takes_flags(say) &&
			          game::parse_chat_command("/say Bob --loud hi", say, 0, args).code == net::chat_command_notice::ok &&
			          args[1].text == "--loud hi",
			      "chat command parse: a text_rest command with no boolean or flag_only parameter keeps its dash words as text");

			// HB-0886: flags before a trailing text_rest (/ban's shape)
			game::chat_command_def ban;
			ban.invoker = "ban";
			const auto ban_parameter = [&ban](std::uint8_t position, game::chat_value_kind kind, bool optional,
			                                  bool flag_only, std::string name)
			{
				game::chat_command_parameter_def parameter{position, kind, optional, 0, "chatcmd.ban.param." + name, ""};
				parameter.flag_only = flag_only;
				ban.parameters.push_back(std::move(parameter));
			};
			ban_parameter(0, game::chat_value_kind::player_name, false, false, "player");
			ban_parameter(1, game::chat_value_kind::unsigned_integer, true, true, "hours");
			ban_parameter(2, game::chat_value_kind::unsigned_integer, true, true, "days");
			ban_parameter(3, game::chat_value_kind::boolean, true, false, "machine");
			ban_parameter(4, game::chat_value_kind::boolean, true, false, "account");
			ban_parameter(5, game::chat_value_kind::text_rest, false, false, "reason");
			check(game::parse_chat_command("/ban Bob --days 3 --machine cheating with --bots  ", ban, 0, args).code ==
			              net::chat_command_notice::ok &&
			          args.size() == 6 && args[0].text == "Bob" && !args[1].present && args[2].number == 3 &&
			          args[3].number == 1 && !args[4].present && args[5].text == "cheating with --bots",
			      "chat command parse: flags, then the reason as the rest of the line (dash words inside it are text)");
			const std::vector<std::string> ban_words =
				game::chat_command_arguments("/ban --account bob --hours 2 spam", ban, 0);
			check(ban_words == std::vector<std::string>{"--account", "bob", "--hours", "2", "spam"} &&
			          game::validate_chat_command(ban_words, ban, 0, args).code == net::chat_command_notice::ok &&
			          args[4].number == 1 && args[5].text == "spam",
			      "chat command parse: the split the client sends validates the same on the server");
			check(game::parse_chat_command("/ban Bob --days 3", ban, 0, args).code ==
			          net::chat_command_notice::missing_argument,
			      "chat command parse: the reason is required");
			const std::vector<std::string> split_rest = {"Bob", "cheating", "again"};
			check(game::validate_chat_command(split_rest, ban, 0, args).code ==
			          net::chat_command_notice::too_many_arguments,
			      "chat command parse: a rest that arrives split is too many arguments");
			check(game::parse_chat_command("/ban Bob --player Al spam", ban, 0, args).code ==
			          net::chat_command_notice::too_many_arguments,
			      "chat command parse: a slot given plainly and by flag is too many arguments");
			check(game::chat_command_invoker("/probe 5").value_or("") == "probe" &&
			          !game::chat_command_invoker("probe").has_value(),
			      "chat command parse: the invoker is the word after '/'");
		}

		void check_blob(hb::shared::util::self_test_checks& check)
		{
			std::vector<game::chat_command_def> commands = {probe_def(game::player_role_level)};
			game::chat_command_def admin = probe_def(admin_role);
			admin.id = orphan_row_id;
			admin.invoker = "admin";
			admin.category = game::chat_command_category::admin;
			commands.push_back(admin);
			const auto player = game::parse_chat_commands_blob(game::serialize_chat_commands_blob(commands, 0));
			check(player.has_value() && player->size() == 1 && player->front().id == probe_id &&
			          player->front().parameters.size() == 1,
			      "chat commands blob: a player gets only player rows and player parameters");
			const auto full = game::parse_chat_commands_blob(game::serialize_chat_commands_blob(commands, admin_role));
			check(full.has_value() && full->size() == 2 && full->front().parameters.size() == 2 &&
			          full->front().parameters[1].name_key == "tint" &&
			          full->front().parameters[1].value_kind == game::chat_value_kind::text_word,
			      "chat commands blob: an admin gets every row and parameter, round-tripped");
			// rows travel sorted by id: the admin row (1234) before the probe (0xFFFF)
			check(full.has_value() && full->size() == 2 && full->front().category == game::chat_command_category::admin &&
			          full->back().category == game::chat_command_category::general,
			      "chat commands blob: each row's category round-trips (HB-0529)");
			commands.front().parameters.front().choices = {"clear", "rain"};
			const auto with_choices = game::parse_chat_commands_blob(game::serialize_chat_commands_blob(commands, 0));
			check(with_choices.has_value() && with_choices->front().parameters.front().choices.size() == 2 &&
			          with_choices->front().parameters.front().choices[1] == "rain",
			      "chat commands blob: a parameter's choices round-trip (HB-0570)");
			commands.front().parameters.front().choices.clear();
			std::vector<std::uint8_t> odd = game::serialize_chat_commands_blob(commands, 0);
			constexpr std::size_t first_category_at = 4; // u16 count, then the row's u16 id
			odd[first_category_at] = game::last_chat_command_category + 1;
			const auto odd_back = game::parse_chat_commands_blob(odd);
			check(odd_back.has_value() && odd_back->size() == 1 &&
			          odd_back->front().category == game::chat_command_category::general,
			      "chat commands blob: an unknown category lists as general");
			std::vector<std::uint8_t> bytes = game::serialize_chat_commands_blob(commands, 0);
			bytes.push_back(0);
			check(!game::parse_chat_commands_blob(bytes).has_value(), "chat commands blob: a trailing byte is refused");
		}

		void check_resolve(hb::shared::util::self_test_checks& check)
		{
			chat_command_manager gated;
			gated.add<probe_command>(chat_command_id::self_test_probe);
			check(gated.link({probe_def(admin_role)}) == 1, "chat command link: a row with its class is live");
			chat_command_manager missing;
			check(missing.link({}) == 0, "chat command link: no rows, nothing live");

			const net::chat_command_request request = request_of({"5"});
			const chat_command_manager::resolution hidden = gated.resolve(request, game::player_role_level);
			const chat_command_manager::resolution absent = missing.resolve(request, game::player_role_level);
			check(hidden.reason == chat_command_reason::role_too_low && absent.reason == chat_command_reason::unknown_command,
			      "chat command resolve: the server knows role_too_low from unknown_command");
			check(hidden.reply.serialize().payload == absent.reply.serialize().payload,
			      "chat command resolve: a role-gated command's reply is byte-identical to a nonexistent one's");

			chat_command_manager open;
			open.add<probe_command>(chat_command_id::self_test_probe);
			static_cast<void>(open.link({probe_def(game::player_role_level)}));
			const chat_command_manager::resolution gated_parameter =
				open.resolve(request_of({"5", "red"}), game::player_role_level);
			check(gated_parameter.reason == chat_command_reason::parameter_gated &&
			          gated_parameter.reply.code == net::chat_command_notice::too_many_arguments,
			      "chat command resolve: a gated parameter is parameter_gated, answered too_many_arguments");
			const chat_command_manager::resolution too_many =
				open.resolve(request_of({"5", "red", "x"}), game::player_role_level);
			check(too_many.reason == chat_command_reason::too_many_arguments,
			      "chat command resolve: past every parameter is too_many_arguments");
			const chat_command_manager::resolution runs = open.resolve(request_of({"5"}), game::player_role_level);
			check(runs.reason == chat_command_reason::ok && runs.args.size() == 1 && open.find(probe_id) != nullptr,
			      "chat command resolve: a valid request resolves ok");
			check(runs.reply.request_id == probe_request_id && hidden.reply.request_id == probe_request_id,
			      "chat command resolve: the reply echoes the request_id (HB-0529)");

			chat_command_manager orphans;
			orphans.add<probe_command>(chat_command_id::self_test_probe);
			game::chat_command_def orphan = probe_def(0);
			orphan.id = orphan_row_id;
			game::chat_command_def malformed = probe_def(0);
			malformed.parameters[1].is_optional = false;
			malformed.parameters[0].is_optional = true; // optional before required
			check(orphans.link({orphan, malformed}) == 0 && orphans.find(orphan_row_id) == nullptr,
			      "chat command link: a row with no class and a malformed row are disabled");
			orphans.set_role_levels({0, admin_role});
			check(orphans.is_known_role(admin_role) && orphans.is_known_role(0) && !orphans.is_known_role(7),
			      "chat command roles: only hb_world roles levels are accepted");
		}
	} // namespace

	bool world_runtime::self_test_chat_commands()
	{
		hb::shared::util::self_test_checks check;
		check_wire(check);
		check_parser(check);
		check_blob(check);
		check_resolve(check);

		client_session caller{net::connection(net::tcp_socket{})};
		caller.character_id = 42;
		caller.account_id = 7;
		caller.role_level = admin_role;
		check(effective_role(caller) == game::player_role_level,
		      "chat command role: without is_gm_available the stored role is ignored");
		caller.gm_available = true;
		check(effective_role(caller) == admin_role, "chat command role: with is_gm_available the stored role applies");

		// the probe fills both halves of the audit detail; run on the world the rig test builds
		chat_commands::chat_command_result detail;
		detail.target_character_id = probe_target_character;
		detail.created_items.push_back(probe_item);
		const write_unit unit =
			chat_command_audit_unit(caller, request_of({"5", "red"}), chat_command_reason::ok, detail, probe_log_id);
		check(unit.atomic && unit.ops.size() == 2, "chat command audit: the log row and its item row in one atomic unit");
		if (unit.ops.size() != 2)
		{
			return check.ok();
		}
		const write_op& audit = unit.ops[0];
		const auto value_in = [](const write_op& op, const std::string& column) -> std::int64_t
		{
			const auto found = op.values.find(column);
			return found != op.values.end() && std::holds_alternative<std::int64_t>(found->second)
			           ? std::get<std::int64_t>(found->second)
			           : -1;
		};
		const auto value_of = [&](const std::string& column) { return value_in(audit, column); };
		const auto arguments = audit.values.find("arguments");
		check(audit.kind == write_kind::insert && audit.schema == hb::shared::db::schema_kind::player &&
		          audit.table == chat_command_log_table && value_of("id") == probe_log_id &&
		          value_of("account_id") == 7 && value_of("character_id") == 42 &&
		          value_of("target_character_id") == probe_target_character && value_of("role_level") == admin_role &&
		          value_of("command_id") == probe_id && value_of("result_code") == 0 && arguments != audit.values.end() &&
		          std::get<std::string>(arguments->second) == "5 red" && !audit.values.contains("logged_at"),
		      "chat command audit: the chat_command_log insert carries its server id and the target, logged_at defaults");
		const write_op& item = unit.ops[1];
		check(item.kind == write_kind::insert && item.table == chat_command_log_items_table &&
		          value_in(item, "log_id") == probe_log_id && value_in(item, "player_item_id") == probe_item.player_item_id &&
		          value_in(item, "item_id") == probe_item.item_id && value_in(item, "quantity") == probe_item.quantity &&
		          value_in(item, "color_id") == probe_item.color_id && !item.values.contains("id"),
		      "chat command audit: a created item is a chat_command_log_items row under the log id, its id left to the database");
		const write_unit bare = chat_command_audit_unit(caller, request_of({}), chat_command_reason::unknown_command,
		                                                chat_commands::chat_command_result{}, probe_log_id + 1);
		check(bare.ops.size() == 1 && !bare.ops[0].values.contains("target_character_id"),
		      "chat command audit: no target and no items - one row, target left NULL");
		return check.ok();
	}

	bool world_runtime::self_test_gm_mode(hb::shared::db::database& world, map_service& maps)
	{
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 4;
		constexpr std::size_t sessions = 4;
		constexpr std::uint32_t gm_object = 0x7F000101;
		constexpr std::uint32_t aresden_object = 0x7F000102;
		constexpr std::uint32_t elvine_object = 0x7F000103;
		constexpr std::uint32_t traveler_object = 0x7F000104;
		constexpr std::int64_t gm_character = 9101;
		constexpr std::int64_t aresden_character = 9102;
		constexpr std::int64_t elvine_character = 9103;
		constexpr std::int64_t traveler_character = 9104;
		constexpr std::int64_t absent_character = 9199;
		constexpr double chat_at = 100.0;
		constexpr double chat_later = 101.0;
		// the u16 message id, then u32 object_id + u8 gm_mode
		constexpr std::size_t gm_changed_size = sizeof(std::uint16_t) + sizeof(std::uint32_t) + sizeof(std::uint8_t);

		// the wire: the trailing bytes and the new message
		net::entity_appeared appeared;
		appeared.gm_mode = 1;
		const net::message appeared_wire = appeared.serialize();
		const std::optional<net::entity_appeared> appeared_back = net::entity_appeared::deserialize(appeared_wire);
		// HB-0858 W.5 appended worn_glow after it (empty: one u8 count of 0), HB-0869 the u8 ability_aura (0) after that
		constexpr std::size_t gm_mode_from_end = sizeof(std::uint8_t) + sizeof(std::uint8_t) + sizeof(std::uint8_t);
		check(appeared_back.has_value() && appeared_back->gm_mode == 1 && appeared_wire.payload.size() >= gm_mode_from_end &&
		          appeared_wire.payload[appeared_wire.payload.size() - gm_mode_from_end] == 1 &&
		          appeared_wire.payload.back() == 0,
		      "gm mode wire: entity_appeared carries gm_mode just before the worn_glow count (empty: 0), its last byte");
		net::chat_message said;
		said.text = "hi";
		said.speaker_gm = 1;
		const net::message said_wire = said.serialize();
		const std::optional<net::chat_message> said_back = net::chat_message::deserialize(said_wire);
		check(said_back.has_value() && said_back->speaker_gm == 1 && said_back->text == "hi" &&
		          said_wire.payload.back() == 1,
		      "gm mode wire: chat_message carries speaker_gm as its last byte");
		net::entity_gm_mode_changed changed;
		changed.object_id = gm_object;
		changed.gm_mode = 1;
		const net::message changed_wire = changed.serialize();
		const std::optional<net::entity_gm_mode_changed> changed_back =
			net::entity_gm_mode_changed::deserialize(changed_wire);
		check(static_cast<int>(net::message_id::entity_gm_mode_changed) == 0x0204 &&
		          changed_wire.payload.size() == gm_changed_size && changed_back.has_value() &&
		          changed_back->object_id == gm_object && changed_back->gm_mode == 1,
		      "gm mode wire: entity_gm_mode_changed 0x0204 is u32 object_id + u8 gm_mode");

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "gm mode: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(sessions);
		const int x = field->centre.x;
		const int y = field->centre.y;
		client_session& gm = sim.self_test_enter_player(gm_object, gm_character, field->identity, x, y);
		client_session& aresden =
			sim.self_test_enter_player(aresden_object, aresden_character, field->identity, x + 1, y);
		client_session& elvine = sim.self_test_enter_player(elvine_object, elvine_character, field->identity, x - 1, y);
		client_session& traveler =
			sim.self_test_enter_player(traveler_object, traveler_character, field->identity, x, y + 1);
		aresden.entity.set_faction(game::faction::aresden);
		elvine.entity.set_faction(game::faction::elvine);
		gm.role_level = game::gm_role_level;
		gm.gm_available = true;
		gm.gm_mode = effective_role(gm) >= game::gm_role_level;
		traveler.gm_available = true;
		check(gm.gm_mode && effective_role(traveler) < game::gm_role_level,
		      "gm mode: an effective role of gm_role_level starts in GM mode, a player does not");
		aresden.known_ids.push_back(gm_object); // aresden sees the GM; elvine does not
		const auto received = [](const client_session& session, std::size_t mark, net::message_id id)
		{
			std::vector<net::message> found;
			for (const net::message& sent : self_test_queued_messages(session, mark))
			{
				if (net::peek_message_id(sent) == id)
				{
					found.push_back(sent);
				}
			}
			return found;
		};
		const auto mark_of = [](const client_session& session) { return session.conn.queued_bytes().size(); };

		// world enter: the GM is told its own mode once; a player is told nothing
		std::size_t gm_mark = mark_of(gm);
		std::size_t traveler_mark = mark_of(traveler);
		sim.send_own_gm_mode(gm);
		sim.send_own_gm_mode(traveler);
		const std::vector<net::message> own = received(gm, gm_mark, net::message_id::entity_gm_mode_changed);
		const std::optional<net::entity_gm_mode_changed> own_mode =
			own.size() == 1 ? net::entity_gm_mode_changed::deserialize(own[0]) : std::nullopt;
		check(own_mode.has_value() && own_mode->object_id == gm_object && own_mode->gm_mode == 1 &&
		          received(traveler, traveler_mark, net::message_id::entity_gm_mode_changed).empty(),
		      "gm mode: world enter tells a GM its own mode once, and a player nothing");

#ifdef DEF_CLAUDE_TESTING
		// HB-0723, agent_flags: the wire, the bot announcement, GM precedence, clearing, and ignored extra bits
		constexpr std::uint8_t ignored_flag_bits = 0x80;
		const net::agent_flags flags_wire{static_cast<std::uint8_t>(net::agent_flag_bot | ignored_flag_bits)};
		const net::message flags_message = flags_wire.serialize();
		const std::optional<net::agent_flags> flags_back = net::agent_flags::deserialize(flags_message);
		constexpr std::size_t agent_flags_payload_bytes = net::message_id_size + sizeof(std::uint8_t);
		check(static_cast<int>(net::message_id::agent_flags) == 0x022F &&
		          flags_message.payload.size() == agent_flags_payload_bytes &&
		          flags_back.has_value() && flags_back->flags == flags_wire.flags,
		      "agent flags wire: 0x022F is one u8 of flags");
		aresden.known_ids.push_back(traveler_object);
		const std::size_t bot_traveler_mark = mark_of(traveler);
		const std::size_t bot_aresden_mark = mark_of(aresden);
		sim.handle_agent_flags(traveler, flags_wire);
		const std::vector<net::message> bot_seen =
			received(aresden, bot_aresden_mark, net::message_id::entity_gm_mode_changed);
		const std::vector<net::message> bot_own =
			received(traveler, bot_traveler_mark, net::message_id::entity_gm_mode_changed);
		const std::optional<net::entity_gm_mode_changed> bot_seen_mode =
			bot_seen.size() == 1 ? net::entity_gm_mode_changed::deserialize(bot_seen[0]) : std::nullopt;
		const std::optional<net::entity_gm_mode_changed> bot_own_mode =
			bot_own.size() == 1 ? net::entity_gm_mode_changed::deserialize(bot_own[0]) : std::nullopt;
		check(traveler.bot && bot_seen_mode.has_value() && bot_seen_mode->object_id == traveler_object &&
		          bot_seen_mode->gm_mode == net::gm_mode_bot && bot_own_mode.has_value() &&
		          bot_own_mode->gm_mode == net::gm_mode_bot && announced_gm_mode(traveler) == net::gm_mode_bot,
		      "agent flags: a bot is announced as gm_mode_bot to the observers and to itself");
		gm.bot = true;
		check(announced_gm_mode(gm) == net::gm_mode_gm, "agent flags: a session in GM mode and bot is announced as GM");
		gm.bot = false;
		sim.handle_agent_flags(traveler, net::agent_flags{ignored_flag_bits});
		check(!traveler.bot && announced_gm_mode(traveler) == net::gm_mode_none,
		      "agent flags: clearing bit 0 clears the bot; the other bits mean nothing");
		std::erase(aresden.known_ids, traveler_object);
#endif

		// the command: off, on (any case), toggle, bad_value
		chat_commands::cmd_gm command;
		chat_commands::chat_command_context context{sim, gm_character, 0, game::gm_role_level, "gm"};
		// /gm [state:boolean] as hb_world defines it (0074): the shared parser judges the word, as dispatch does
		game::chat_command_def gm_def;
		gm_def.id = static_cast<std::uint16_t>(chat_commands::chat_command_id::gm);
		gm_def.invoker = "gm";
		gm_def.role_level = game::gm_role_level;
		gm_def.parameters.push_back(game::chat_command_parameter_def{
			0, game::chat_value_kind::boolean, true, game::gm_role_level, "chatcmd.gm.param.state", ""});
		const auto run = [&command, &context, &gm_def](std::vector<std::string> words)
		{
			std::vector<game::parsed_argument> args;
			const game::chat_command_parse_result parsed =
				game::validate_chat_command(words, gm_def, game::gm_role_level, args);
			if (parsed.code != net::chat_command_notice::ok)
			{
				chat_commands::chat_command_result refused;
				refused.code = parsed.code;
				refused.args = parsed.notice_arguments;
				return refused;
			}
			return command.execute(context, args);
		};
		gm_mark = mark_of(gm);
		const std::size_t aresden_mark = mark_of(aresden);
		const std::size_t elvine_mark = mark_of(elvine);
		const chat_commands::chat_command_result off = run({"--OFF"});
		const std::vector<net::message> seen = received(aresden, aresden_mark, net::message_id::entity_gm_mode_changed);
		const std::optional<net::entity_gm_mode_changed> seen_mode =
			seen.size() == 1 ? net::entity_gm_mode_changed::deserialize(seen[0]) : std::nullopt;
		check(off.code == net::chat_command_notice::ok && off.args == std::vector<std::string>{"chatcmd.gm.ok.off"} &&
		          !gm.gm_mode && seen_mode.has_value() && seen_mode->object_id == gm_object &&
		          seen_mode->gm_mode == 0 && received(gm, gm_mark, net::message_id::entity_gm_mode_changed).size() == 1 &&
		          received(elvine, elvine_mark, net::message_id::entity_gm_mode_changed).empty(),
		      "gm mode: /gm --OFF turns it off and tells the GM and those who see it, nobody else");
		const chat_commands::chat_command_result on = run({"--On"});
		check(on.code == net::chat_command_notice::ok && on.args == std::vector<std::string>{"chatcmd.gm.ok.on"} &&
		          gm.gm_mode,
		      "gm mode: /gm --On turns it on");
		const chat_commands::chat_command_result toggled = run({});
		const bool toggled_off = !gm.gm_mode;
		const chat_commands::chat_command_result toggled_back = run({});
		check(toggled.code == net::chat_command_notice::ok && toggled_off &&
		          toggled_back.code == net::chat_command_notice::ok && gm.gm_mode &&
		          toggled_back.args == std::vector<std::string>{"chatcmd.gm.ok.on"},
		      "gm mode: a bare /gm toggles");
		const chat_commands::chat_command_result bad = run({"--maybe"});
		const chat_commands::chat_command_result retired_on = run({"on"});
		const chat_commands::chat_command_result retired_dash = run({"-off"});
		check(bad.code == net::chat_command_notice::bad_value && gm.gm_mode && bad.args.size() == 2 &&
		          bad.args[1] == "--maybe" && retired_on.code == net::chat_command_notice::too_many_arguments &&
		          retired_dash.code == net::chat_command_notice::bad_value,
		      "gm mode: an unknown flag, a plain on and a single-dash -off are refused and change nothing");
		const chat_commands::chat_command_result by_false = run({"--false"});
		const bool false_held = !gm.gm_mode;
		const chat_commands::chat_command_result by_true = run({"--TRUE"});
		const bool true_held = gm.gm_mode;
		const chat_commands::chat_command_result by_name = run({"--state"});
		check(by_false.code == net::chat_command_notice::ok && false_held && by_true.code == net::chat_command_notice::ok &&
		          true_held && by_name.code == net::chat_command_notice::ok && gm.gm_mode,
		      "gm mode: --false clears, --true sets, and --state (its own name) sets");
		chat_commands::chat_command_context absent{sim, absent_character, 0, game::gm_role_level, "nobody"};
		check(command.execute(absent, {}).code == net::chat_command_notice::command_failed,
		      "gm mode: a caller no longer in the world fails without a change");

		// world chat: a traveler GM in GM mode reaches both factions and travelers
		gm_mark = mark_of(gm);
		const std::size_t aresden_chat_mark = mark_of(aresden);
		const std::size_t elvine_chat_mark = mark_of(elvine);
		traveler_mark = mark_of(traveler);
		net::chat_send_request world_line;
		world_line.channel = net::chat_channel::faction;
		world_line.text = "hello world";
		sim.handle_chat(gm, world_line, chat_at);
		const auto heard_gm_line = [&received](const client_session& session, std::size_t mark)
		{
			const std::vector<net::message> lines = received(session, mark, net::message_id::chat_message);
			const std::optional<net::chat_message> line =
				lines.size() == 1 ? net::chat_message::deserialize(lines[0]) : std::nullopt;
			return line.has_value() && line->speaker_gm == 1 && line->text == "hello world";
		};
		check(heard_gm_line(gm, gm_mark) && heard_gm_line(aresden, aresden_chat_mark) &&
		          heard_gm_line(elvine, elvine_chat_mark) && heard_gm_line(traveler, traveler_mark),
		      "gm mode: a traveler GM's world line reaches both factions and travelers, tagged speaker_gm");

		// outside GM mode the normal rules: a traveler is refused the faction channel
		traveler_mark = mark_of(traveler);
		sim.handle_chat(traveler, world_line, chat_at);
		check(received(traveler, traveler_mark, net::message_id::chat_rejected).size() == 1 &&
		          received(traveler, traveler_mark, net::message_id::chat_message).empty(),
		      "gm mode: a non-GM traveler is still refused the faction channel");
		static_cast<void>(run({"--off"}));
		gm_mark = mark_of(gm);
		sim.handle_chat(gm, world_line, chat_later);
		check(received(gm, gm_mark, net::message_id::chat_rejected).size() == 1,
		      "gm mode: a GM with GM mode off is a traveler again on the faction channel");

		// HB-0481: the cap counts visible characters; markers ride on top, up to the wire cap
		constexpr double length_check_at = 1000.0;
		constexpr std::size_t marker_chars = 4;
		net::chat_send_request long_line;
		long_line.channel = net::chat_channel::say;
		const auto too_long_count = [&](const std::string& text, double at)
		{
			long_line.text = text;
			const std::size_t line_mark = mark_of(gm);
			sim.handle_chat(gm, long_line, at);
			return received(gm, line_mark, net::message_id::chat_rejected).size();
		};
		check(too_long_count("**" + std::string(net::chat_text_size, 'a') + "**", length_check_at) == 0 &&
		          net::chat_text_size + marker_chars <= net::chat_wire_text_size,
		      "chat length: 192 visible characters plus markers is accepted");
		check(too_long_count(std::string(net::chat_text_size + 1, 'a'), length_check_at + 100.0) == 1,
		      "chat length: 193 visible characters is refused");
		check(too_long_count(std::string(net::chat_wire_text_size + 1, 'a'), length_check_at + 200.0) == 1,
		      "chat length: more than the wire cap in raw bytes is refused");

		// the probe command fills the audit detail, and the audit unit carries both
		probe_command probe;
		const std::vector<game::parsed_argument> probe_args{
			game::parsed_argument{game::chat_value_kind::unsigned_integer, "5", 5}};
		const chat_commands::chat_command_result detail = probe.execute(context, probe_args);
		const write_unit unit =
			chat_command_audit_unit(gm, request_of({"5"}), chat_command_reason::ok, detail, probe_log_id);
		check(detail.target_character_id == probe_target_character && detail.created_items.size() == 1 &&
		          unit.atomic && unit.ops.size() == 2 && unit.ops[1].table == chat_command_log_items_table,
		      "gm mode: a probe's target and created item reach the audit unit");

		// HB-0477: /reload answers later, once its sweep applies, to the caller still connected
		constexpr std::uint16_t reload_request = 0x0A0B;
		constexpr std::size_t migrations_applied = 2;
		// the GM's own accept sequence (the session list is ordered by it); one past every session's is nobody's
		const std::uint64_t gm_sequence = gm.accept_sequence;
		const std::uint64_t gone_sequence = sim.m_clients.back().accept_sequence + 1;
		check(sim.find_session_by_sequence(gm_sequence) == &gm, "reload: the caller is found by its accept sequence");
		const std::uint16_t reload_id = static_cast<std::uint16_t>(chat_commands::chat_command_id::reload);
		sweep_result swept;
		swept.reloaded = 3;
		swept.pushed = 1;
		const migration_outcome migrated{.applied = migrations_applied, .refusal = {}};
		gm_mark = mark_of(gm);
		sim.answer_reload_waiters({reload_waiter{gm_sequence, reload_id, reload_request},
		                           reload_waiter{gone_sequence, reload_id, reload_request}},
		                          migrated, swept);
		const std::vector<net::message> answers = received(gm, gm_mark, net::message_id::chat_command_result);
		const std::optional<net::chat_command_result> answer =
			answers.size() == 1 ? net::chat_command_result::deserialize(answers[0]) : std::nullopt;
		check(answer.has_value() && answer->request_id == reload_request && answer->command_id == reload_id &&
		          answer->code == net::chat_command_notice::ok &&
		          answer->arguments == std::vector<std::string>{"chatcmd.reload.ok", "3", "2", "1"},
		      "reload: the deferred result reaches the caller once, echoing its request_id; a gone caller gets nothing");
		sweep_result partly = swept;
		partly.verdicts[content_group_index(content_group::shops)] = reload_verdict::refused;
		const net::chat_command_result partial =
			reload_reply(reload_waiter{gm_sequence, reload_id, reload_request}, migrated, partly);
		check(partial.code == net::chat_command_notice::ok && partial.arguments.size() == 5 &&
		          partial.arguments[0] == "chatcmd.reload.ok_partial" &&
		          partial.arguments[4] == content_group_name(content_group::shops),
		      "reload: a refused group still answers ok, naming the group");
		const net::chat_command_result refused = reload_reply(
			reload_waiter{gm_sequence, reload_id, reload_request},
			migration_outcome{.applied = 0, .refusal = "hb_world: restart required: a schema pass is due"}, swept);
		check(refused.code == net::chat_command_notice::command_failed && refused.arguments.size() == 1 &&
		          refused.arguments[0].find("restart required") != std::string::npos,
		      "reload: a migration needing a restart answers command_failed with the reason");
		chat_commands::chat_command_result deferred;
		deferred.deferred = true;
		check(deferred.deferred && !chat_commands::chat_command_result{}.deferred,
		      "reload: a command answers at dispatch unless it marks itself deferred");

		// HB-0886: /ban's shape refusals answer at once; a finished ban closes the account's sessions, answers the caller
		const auto ban_args = [](std::optional<std::int64_t> hours, std::optional<std::int64_t> days, bool machine)
		{
			const auto number = [](std::optional<std::int64_t> value)
			{
				game::parsed_argument argument{game::chat_value_kind::unsigned_integer, "", value.value_or(0)};
				argument.present = value.has_value();
				return argument;
			};
			return std::vector<game::parsed_argument>{
				game::parsed_argument{game::chat_value_kind::player_name, "Target", 0}, number(hours), number(days),
				game::parsed_argument{game::chat_value_kind::boolean, "", machine ? 1 : 0},
				game::parsed_argument{game::chat_value_kind::boolean, "", 0},
				game::parsed_argument{game::chat_value_kind::text_rest, "reason", 0}};
		};
		const auto ban_refusal = [&](std::optional<std::int64_t> hours, std::optional<std::int64_t> days, bool machine)
		{
			chat_commands::cmd_ban ban;
			const chat_commands::chat_command_result result = ban.execute(context, ban_args(hours, days, machine));
			return !result.deferred && result.code == net::chat_command_notice::command_failed && !result.args.empty()
			           ? result.args[0]
			           : std::string();
		};
		constexpr std::int64_t ban_hours = 2;
		check(ban_refusal(ban_hours, 1, false) == "chatcmd.ban.fail.duration_both" &&
		          ban_refusal(ban_hours, std::nullopt, true) == "chatcmd.ban.fail.machine_duration" &&
		          ban_refusal(std::nullopt, 1, true) == "chatcmd.ban.fail.machine_duration" &&
		          ban_refusal(0, std::nullopt, false) == "chatcmd.ban.fail.duration" &&
		          ban_refusal(std::nullopt, game::max_ban_hours / game::hours_per_day + 1, false) ==
		              "chatcmd.ban.fail.duration" &&
		          ban_refusal(std::nullopt, std::numeric_limits<std::int64_t>::max(), false) ==
		              "chatcmd.ban.fail.duration",
		      "ban: hours with days, a machine ban with a duration, and a zero or over-long duration (no overflow) are "
		      "refused at once");
		{
			chat_commands::cmd_ban ban;
			const chat_commands::chat_command_result queued =
				ban.execute(context, ban_args(std::nullopt, game::max_ban_hours / game::hours_per_day, false));
			check(queued.deferred && queued.ban_job.has_value() &&
			          queued.ban_job->level == game::ban_level::temporary &&
			          queued.ban_job->hours == game::max_ban_hours && queued.ban_job->text == std::optional<std::string>("reason"),
			      "ban: a valid ban is handed to the dispatch as a job (run with its audit row), answered later");
		}
		constexpr std::int64_t gm_account = 0x0886;
		constexpr std::int64_t banned_account = 0x0887;
		constexpr std::uint16_t ban_request = 0x0B0C;
		const std::uint16_t ban_id = static_cast<std::uint16_t>(chat_commands::chat_command_id::ban);
		gm.account_id = gm_account;
		traveler.account_id = banned_account;
		// an entry the login server authorized just before the ban: reserved here, not yet claimed
		pending_entry authorized;
		authorized.ticket = "0886";
		authorized.account_id = banned_account;
		authorized.character_id = traveler_character + 1;
		authorized.deadline_seconds = std::numeric_limits<double>::max();
		sim.m_pending.reserve(std::move(authorized));
		gm_mark = mark_of(gm);
		game::ban_reply banned;
		banned.code = net::chat_command_notice::ok;
		banned.args = {"chatcmd.ban.done.permanent", "Target", "target", "1"};
		banned.kick_account_id = banned_account;
		sim.finish_ban_command(gm_sequence, ban_id, ban_request, banned);
		const std::vector<net::message> ban_answers = received(gm, gm_mark, net::message_id::chat_command_result);
		const std::optional<net::chat_command_result> ban_answer =
			ban_answers.size() == 1 ? net::chat_command_result::deserialize(ban_answers[0]) : std::nullopt;
		check(traveler.ban_kick && !gm.ban_kick && !aresden.ban_kick && ban_answer.has_value() &&
		          ban_answer->request_id == ban_request && ban_answer->command_id == ban_id &&
		          ban_answer->arguments == banned.args,
		      "ban: the banned account's sessions are marked to close, others not, and the caller gets the answer");
		const auto preload_of = [&](std::int64_t account)
		{
			net::preload_request request;
			request.ticket = "0887";
			request.account_id = static_cast<std::uint64_t>(account);
			request.character_id = static_cast<std::uint64_t>(traveler_character + 1);
			stored_character missing;
			missing.status = stored_character_status::not_found;
			return sim.handle_preload(request, 0.0, std::move(missing)).result;
		};
		check(!sim.m_pending.has_account(banned_account) && sim.banned_this_run(banned_account) &&
		          !sim.banned_this_run(gm_account) && preload_of(banned_account) == net::preload_result::server_error &&
		          preload_of(gm_account) == net::preload_result::character_not_found,
		      "ban: the account's pending entry is dropped, and a preload still reading for it is refused");
		game::ban_reply lifted;
		lifted.code = net::chat_command_notice::ok;
		lifted.args = {"chatcmd.unban.done", "Target", "target", "1"};
		lifted.lifted_account_id = banned_account;
		sim.finish_ban_command(gm_sequence, static_cast<std::uint16_t>(chat_commands::chat_command_id::unban),
		                       ban_request, lifted);
		game::ban_reply suspended = banned;
		suspended.kick_until = 1; // a temporary ban that ended long ago
		suspended.kick_account_id = gm_account + banned_account;
		sim.finish_ban_command(gm_sequence, ban_id, ban_request, suspended);
		check(!sim.banned_this_run(banned_account) && !sim.banned_this_run(gm_account + banned_account),
		      "ban: an unban frees the account again, and an ended temporary ban holds nothing");
		traveler.ban_kick = false;
		return check.ok();
	}

	bool world_runtime::self_test_spawn_command(hb::shared::db::database& world, map_service& maps)
	{
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 6;
		constexpr std::uint32_t gm_object = 0x7F000111;
		constexpr std::int64_t gm_character = 9111;
		constexpr int orc_id = 6;
		constexpr std::string_view orc_name = "orc";
		constexpr int plain_amount = 3;
		constexpr int modified_amount = 2;
		constexpr int always_percent = 100;
		using chat_commands::cmd_spawn;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "spawn command: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		client_session& gm =
			sim.self_test_enter_player(gm_object, gm_character, field->identity, field->centre.x, field->centre.y);
		gm.role_level = game::gm_role_level;
		gm.gm_available = true;
		gm.gm_mode = true;
		// every roll a modifier, so "plain" can only come from the flag
		sim.m_scripts.set_modifier_chance_percent(always_percent);

		// /spawn <creature:creature_ref> <amount:uint> [modifiers:boolean], as hb_world defines it
		game::chat_command_def def;
		def.id = static_cast<std::uint16_t>(chat_commands::chat_command_id::spawn);
		def.invoker = "spawn";
		def.role_level = game::gm_role_level;
		def.parameters.push_back(game::chat_command_parameter_def{
			0, game::chat_value_kind::creature_ref, false, game::gm_role_level, "chatcmd.creature_spawn.param.creature",
			""});
		def.parameters.push_back(game::chat_command_parameter_def{
			1, game::chat_value_kind::unsigned_integer, false, game::gm_role_level, "chatcmd.creature_spawn.param.amount",
			""});
		def.parameters.push_back(game::chat_command_parameter_def{
			2, game::chat_value_kind::boolean, true, game::gm_role_level, "chatcmd.creature_spawn.param.modifiers", ""});
		cmd_spawn command;
		chat_commands::chat_command_context context{sim, gm_character, 0, game::gm_role_level, "gm"};
		const auto run = [&command, &context, &def](std::vector<std::string> words)
		{
			std::vector<game::parsed_argument> args;
			const game::chat_command_parse_result parsed =
				game::validate_chat_command(words, def, game::gm_role_level, args);
			if (parsed.code != net::chat_command_notice::ok)
			{
				chat_commands::chat_command_result refused;
				refused.code = parsed.code;
				refused.args = parsed.notice_arguments;
				return refused;
			}
			return command.execute(context, args);
		};
		const auto orcs = [&sim]()
		{
			std::vector<const npc*> found;
			for (const npc& subject : sim.m_npcs)
			{
				if (subject.creature_id == orc_id)
				{
					found.push_back(&subject);
				}
			}
			return found;
		};

		const chat_commands::chat_command_result plain = run({std::to_string(orc_id), std::to_string(plain_amount)});
		const std::vector<const npc*> after_plain = orcs();
		const bool all_plain = std::ranges::all_of(after_plain, [](const npc* subject)
		                                           { return subject->modifier == scripts::entity_modifier_id{}; });
		const bool none_saved = std::ranges::none_of(after_plain, [](const npc* subject)
		                                             { return subject->is_persisted() || subject->spawn_id != 0; });
		check(plain.code == net::chat_command_notice::ok && plain.args.size() == 3 &&
		          plain.args[0] == "chatcmd.creature_spawn.ok" && plain.args[1] == std::to_string(plain_amount) &&
		          after_plain.size() == static_cast<std::size_t>(plain_amount) && all_plain && none_saved,
		      "spawn command: /spawn 6 3 places three plain orcs that no spawn point owns and nothing saves");

		// the one save gate both the sleep save and the map save pass: forced, it still writes nothing for these
		const bool no_save_row = std::ranges::none_of(after_plain, [&sim](const npc* subject)
		{
			npc& body = *sim.find_npc(subject->entity.id());
			return sim.take_creature_save(body, sim.m_now_seconds, true).has_value();
		});
		check(no_save_row, "spawn command: a forced save of each spawned creature writes no spawned_creatures row");

		const chat_commands::chat_command_result modified =
			run({std::string(orc_name), std::to_string(modified_amount), "--modifiers"});
		const std::vector<const npc*> after_modified = orcs();
		const auto modified_count = std::ranges::count_if(after_modified, [](const npc* subject)
		                                                  { return subject->modifier != scripts::entity_modifier_id{}; });
		check(modified.code == net::chat_command_notice::ok &&
		          after_modified.size() == static_cast<std::size_t>(plain_amount + modified_amount) &&
		          modified_count == modified_amount,
		      "spawn command: /spawn orc 2 --modifiers resolves the internal name and each rolls a modifier");

		const std::size_t before_refusals = orcs().size();
		const chat_commands::chat_command_result unknown = run({"no_such_creature", "1"});
		const chat_commands::chat_command_result zero = run({std::to_string(orc_id), "0"});
		const chat_commands::chat_command_result over =
			run({std::to_string(orc_id), std::to_string(cmd_spawn::max_amount + 1)});
		const chat_commands::chat_command_result flag = run({std::to_string(orc_id), "1", "--maybe"});
		check(unknown.code == net::chat_command_notice::command_failed && !unknown.args.empty() &&
		          unknown.args[0] == "chatcmd.creature_spawn.fail.creature",
		      "spawn command: an unknown creature is refused by name");
		check(zero.code == net::chat_command_notice::bad_value && over.code == net::chat_command_notice::bad_value &&
		          zero.args.size() == 2 && zero.args[0] == "chatcmd.creature_spawn.param.amount",
		      "spawn command: an amount of 0 or past max_amount is bad_value on the amount");
		check(flag.code == net::chat_command_notice::bad_value && flag.args.size() == 2 && flag.args[1] == "--maybe",
		      "spawn command: a flag the command does not have is bad_value naming it");
		check(orcs().size() == before_refusals, "spawn command: a refusal places nothing");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
