#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "persistence_player.h"

#include "chat_commands/cmd_create_item.h"
#include "chat_commands/cmd_remove_item.h"

#include "shared/game/chat_command_parse.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

// HB-0593: /createitem and /removeitem, the chat_value_query / chat_value_options pair and the audit direction.
// Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		using chat_commands::chat_command_id;
		using chat_commands::chat_command_item_direction;
		using chat_commands::chat_command_result;

		using chat_commands::content_ref;
		using chat_commands::loc_argument_kind;

		// HB-0902: the typed token a reply carries for an item or an affix name
		[[nodiscard]] std::string typed_item(const std::string& internal_name)
		{
			return content_ref(loc_argument_kind::item, internal_name);
		}

		[[nodiscard]] std::string typed_affix(const std::string& internal_name)
		{
			return content_ref(loc_argument_kind::affix, internal_name);
		}

		// /createitem <item:item_ref> [amount:uint] [player:player_name] [force:boolean], as hb_world defines it
		game::chat_command_def create_item_def()
		{
			game::chat_command_def def;
			def.id = static_cast<std::uint16_t>(chat_command_id::create_item);
			def.invoker = "createitem";
			def.role_level = game::gm_role_level;
			def.parameters = {
				{0, game::chat_value_kind::item_ref, false, game::gm_role_level, "chatcmd.item_create.param.item", ""},
				{1, game::chat_value_kind::unsigned_integer, true, game::gm_role_level,
				 "chatcmd.item_create.param.amount", ""},
				{2, game::chat_value_kind::player_name, true, game::gm_role_level, "chatcmd.item_create.param.player",
				 ""},
				{3, game::chat_value_kind::boolean, true, game::gm_role_level, "chatcmd.item_create.param.force", ""}};
			return def;
		}

		// /removeitem <player:player_name> <item:held_item_ref> [amount:uint]
		game::chat_command_def remove_item_def()
		{
			game::chat_command_def def;
			def.id = static_cast<std::uint16_t>(chat_command_id::remove_item);
			def.invoker = "removeitem";
			def.role_level = game::gm_role_level;
			def.parameters = {
				{0, game::chat_value_kind::player_name, false, game::gm_role_level, "chatcmd.item_remove.param.player",
				 ""},
				{1, game::chat_value_kind::held_item_ref, false, game::gm_role_level, "chatcmd.item_remove.param.item",
				 ""},
				{2, game::chat_value_kind::unsigned_integer, true, game::gm_role_level,
				 "chatcmd.item_remove.param.amount", ""}};
			return def;
		}

		// HB-0840 F.5: /createitem with its two affix flags, as 0191 defines them
		game::chat_command_def create_item_affix_def()
		{
			game::chat_command_def def = create_item_def();
			game::chat_command_parameter_def store{4, game::chat_value_kind::unsigned_integer, true, game::gm_role_level,
			                                       "chatcmd.item_create.param.store", ""};
			store.value_optional = true;
			store.flag_only = true;
			game::chat_command_parameter_def affix{5, game::chat_value_kind::affix_ref, true, game::gm_role_level,
			                                       "chatcmd.item_create.param.affix", ""};
			affix.flag_only = true;
			def.parameters.push_back(store);
			def.parameters.push_back(affix);
			return def;
		}

		// E.14 parser changes: a value_optional flag alone or with a fitting value, flag_only never bound by a plain
		// word, --affix as an affix_ref (F.5; parsed as item_ref) and the W.11 flags byte.
		void check_affix_parser(hb::shared::util::self_test_checks& check)
		{
			constexpr std::size_t store_at = 4;
			constexpr std::size_t affix_at = 5;
			constexpr std::size_t player_at = 2;
			constexpr std::size_t force_at = 3;
			constexpr std::size_t amount_at = 1;
			const game::chat_command_def def = create_item_affix_def();
			std::vector<game::parsed_argument> args;
			const auto parse = [&def, &args](std::vector<std::string> words)
			{
				args.clear();
				return game::validate_chat_command(words, def, game::gm_role_level, args).code;
			};
			const auto stands_alone = [&args]()
			{ return game::has_argument(args, store_at) && !args[store_at].has_value; };
			check(parse({"dagger", "--store"}) == net::chat_command_notice::ok && stands_alone(),
			      "affix parser: --store alone is present with no value");
			check(parse({"dagger", "--store", "3"}) == net::chat_command_notice::ok && game::has_argument(args, store_at) &&
			          args[store_at].has_value && args[store_at].number == 3 && !game::has_argument(args, amount_at),
			      "affix parser: --store 3 reads 3 as the store, never the amount");
			check(parse({"dagger", "--store", "--player", "Bob"}) == net::chat_command_notice::ok && stands_alone() &&
			          game::has_argument(args, player_at) && args[player_at].text == "Bob",
			      "affix parser: --store --player Bob gives a bare store and the player Bob");
			// plain words fill item, amount, player in order: a non-integer never binds to --store
			const std::vector<std::string> store_word = {"dagger", "--store", "Bob"};
			std::vector<game::parsed_argument> unused_args;
			const game::chat_command_parse_result word_after =
				game::validate_chat_command(store_word, def, game::gm_role_level, unused_args);
			check(word_after.code == net::chat_command_notice::bad_value &&
			          word_after.notice_arguments ==
			              std::vector<std::string>{"chatcmd.item_create.param.amount", "Bob"},
			      "affix parser: --store Bob leaves Bob a plain word, so it is a bad amount");
			check(parse({"dagger", "--store", "--force"}) == net::chat_command_notice::ok && stands_alone() &&
			          game::has_argument(args, force_at) && args[force_at].number == 1,
			      "affix parser: --store before another flag stands alone");
			check(parse({"dagger", "2", "--store"}) == net::chat_command_notice::ok && stands_alone() &&
			          args[amount_at].number == 2,
			      "affix parser: --store as the last word stands alone");
			check(parse({"dagger", "--affix", "sharp"}) == net::chat_command_notice::ok &&
			          game::has_argument(args, affix_at) && args[affix_at].text == "sharp" &&
			          parse({"dagger", "--affix", "7"}) == net::chat_command_notice::ok,
			      "affix parser: --affix takes an affix name or id");
			check(parse({"dagger", "--affix", "poisonous:30"}) == net::chat_command_notice::bad_value &&
			          parse({"dagger", "--affix", "Sharp"}) == net::chat_command_notice::bad_value,
			      "affix parser: an affix with values or an uppercase name is refused (F.5: affixes are fixed)");
			check(parse({"dagger", "--affix"}) == net::chat_command_notice::bad_value,
			      "affix parser: --affix without its value is refused (only --store may stand alone)");
			check(parse({"dagger", "1", "Bob", "4"}) == net::chat_command_notice::too_many_arguments,
			      "affix parser: a fourth plain word never binds to a flag_only parameter");
			constexpr std::uint8_t affix_ref_wire = 11; // the value the hb_world rows and the client carry
			check(game::last_chat_value_kind == static_cast<std::uint8_t>(game::chat_value_kind::affix_ref) &&
			          static_cast<std::uint8_t>(game::chat_value_kind::affix_ref) == affix_ref_wire,
			      "affix parser: affix_ref is value kind 11, the last kind");
			const std::vector<std::uint8_t> blob = game::serialize_chat_commands_blob(std::span(&def, 1), game::gm_role_level);
			const std::optional<std::vector<game::chat_command_def>> back = game::parse_chat_commands_blob(blob);
			const bool flags_back =
				back.has_value() && back->size() == 1 && back->front().parameters.size() == def.parameters.size() &&
				back->front().parameters[store_at].value_optional && back->front().parameters[store_at].flag_only &&
				back->front().parameters[store_at].is_optional && back->front().parameters[affix_at].flag_only &&
				!back->front().parameters[affix_at].value_optional &&
				back->front().parameters[affix_at].value_kind == game::chat_value_kind::affix_ref &&
				!back->front().parameters[force_at].flag_only && !back->front().parameters[0].is_optional;
			check(flags_back, "affix parser: the blob's flags byte carries optional, value_optional and flag_only");
		}

		bool all_direction(const chat_command_result& result, chat_command_item_direction direction)
		{
			return std::ranges::all_of(result.created_items, [direction](const auto& item)
			                           { return item.direction == direction; });
		}

		std::int64_t quantity_sum(const chat_command_result& result)
		{
			std::int64_t sum = 0;
			for (const auto& item : result.created_items)
			{
				sum += item.quantity;
			}
			return sum;
		}

		void check_value_wire(hb::shared::util::self_test_checks& check)
		{
			constexpr std::uint16_t command_id = 5;
			constexpr std::uint8_t position = 1;
			constexpr std::uint16_t query_id = 0x0102;
			constexpr std::uint32_t item_id = 77;
			constexpr std::uint32_t quantity = 123456;
			// u16 id + u16 command_id + u8 position + u16 query_id + u8 length + the name
			constexpr std::size_t query_size_without_name = 8;
			// the header, then one entry
			constexpr std::size_t options_size_one_entry = net::chat_value_options_header_size + net::chat_value_entry_wire_size;

			net::chat_value_query query;
			query.command_id = command_id;
			query.position = position;
			query.query_id = query_id;
			query.player_name = "Bob";
			const net::message query_wire = query.serialize();
			const std::optional<net::chat_value_query> query_back = net::chat_value_query::deserialize(query_wire);
			check(static_cast<int>(net::message_id::chat_value_query) == 0x0207 &&
			          query_wire.payload.size() == query_size_without_name + query.player_name.size() &&
			          query_back.has_value() && query_back->command_id == command_id &&
			          query_back->position == position && query_back->query_id == query_id &&
			          query_back->player_name == "Bob",
			      "chat value wire: chat_value_query 0x0207 round-trips command, position, query id and name");
			net::message trailing = query_wire;
			trailing.payload.push_back(0);
			net::chat_value_query nameless = query;
			nameless.player_name.clear();
			check(!net::chat_value_query::deserialize(trailing).has_value() &&
			          !net::chat_value_query::deserialize(nameless.serialize()).has_value(),
			      "chat value wire: a trailing byte or an empty name is refused");

			net::chat_value_options options;
			options.query_id = query_id;
			options.status = net::chat_value_status::ok;
			options.entries.push_back({item_id, quantity, net::chat_value_flag_worn});
			const net::message options_wire = options.serialize();
			const std::optional<net::chat_value_options> options_back =
				net::chat_value_options::deserialize(options_wire);
			check(static_cast<int>(net::message_id::chat_value_options) == 0x0208 &&
			          options_wire.payload.size() == options_size_one_entry && options_back.has_value() &&
			          options_back->query_id == query_id && options_back->status == net::chat_value_status::ok &&
			          options_back->entries == options.entries,
			      "chat value wire: chat_value_options 0x0208 round-trips status and entries");
			net::message options_trailing = options_wire;
			options_trailing.payload.push_back(0);
			net::message over_count = options_wire;
			// the count's u16 sits after the id, query id and status
			constexpr std::size_t count_at = 5;
			constexpr std::uint16_t too_many = static_cast<std::uint16_t>(net::max_chat_value_entries + 1);
			constexpr int bits_per_byte = 8; // the u16 is little-endian: low byte first
			over_count.payload[count_at] = static_cast<std::uint8_t>(too_many);
			over_count.payload[count_at + 1] = static_cast<std::uint8_t>(too_many >> bits_per_byte);
			check(!net::chat_value_options::deserialize(options_trailing).has_value() &&
			          !net::chat_value_options::deserialize(over_count).has_value(),
			      "chat value wire: a trailing byte or a count past the bound is refused");
		}
	} // namespace

	bool world_runtime::self_test_item_commands(hb::shared::db::database& world, map_service& maps)
	{
		hb::shared::util::self_test_checks check;
		check_value_wire(check);
		check_affix_parser(check);

		constexpr int field_half = 4;
		constexpr std::uint32_t gm_object = 0x7F000121;
		constexpr std::uint32_t player_object = 0x7F000122;
		constexpr std::int64_t gm_character = 9121;
		constexpr std::int64_t player_character = 9122;
		constexpr std::uint32_t stacker_object = 0x7F000123;
		constexpr std::int64_t stacker_character = 9123;
		constexpr int bag_limit = 4;
		constexpr int over_limit_ask = 6;
		constexpr int forced_extra = 2;      // 4 + 2 = 6 = floor(4 * 1.5), the force ceiling
		constexpr int forced_past_ceiling = 1; // asked beyond the force ceiling, never granted
		constexpr int over_ask = 1000;
		constexpr std::int64_t audit_log_id = 600;
		constexpr double query_at = 100.0;
		constexpr std::uint16_t query_id = 0x0505;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "item commands: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		// a non-stacking, non-currency item: each unit is one row and one slot
		const item_definition* single = nullptr;
		for (const auto& [id, def] : rig.items.definitions())
		{
			const bool currency = static_cast<game::item_type>(def.item_type) == game::item_type::currency;
			if (!currency && stack_cap(def) <= 1 && (single == nullptr || def.id < single->id))
			{
				single = &def;
			}
		}
		check(single != nullptr, "item commands: the catalog holds a non-stacking item");
		if (single == nullptr)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		constexpr std::size_t sessions = 5; // the HB-0840 affix target and Critical wearer are the fourth and fifth
		sim.m_clients.reserve(sessions);
		client_session& gm =
			sim.self_test_enter_player(gm_object, gm_character, field->identity, field->centre.x, field->centre.y);
		client_session& player = sim.self_test_enter_player(player_object, player_character, field->identity,
		                                                    field->centre.x + 1, field->centre.y);
		client_session& stacker = sim.self_test_enter_player(stacker_object, stacker_character, field->identity,
		                                                     field->centre.x - 1, field->centre.y);
		gm.name = "Gamemaster";
		player.name = "Target";
		gm.role_level = game::gm_role_level;
		gm.gm_available = true;
		sim.m_ground.inventory_max = bag_limit;

		chat_commands::chat_command_context context{sim, gm_character, 0, game::gm_role_level, gm.name};
		const auto run = [&context](chat_commands::chat_command& command, const game::chat_command_def& def,
		                            std::vector<std::string> words)
		{
			std::vector<game::parsed_argument> args;
			const game::chat_command_parse_result parsed =
				game::validate_chat_command(words, def, game::gm_role_level, args);
			if (parsed.code != net::chat_command_notice::ok)
			{
				chat_command_result refused;
				refused.code = parsed.code;
				refused.args = parsed.notice_arguments;
				return refused;
			}
			return command.execute(context, args);
		};
		chat_commands::cmd_create_item create;
		chat_commands::cmd_remove_item remove;
		const game::chat_command_def create_def = create_item_def();
		const game::chat_command_def remove_def = remove_item_def();
		const std::string single_id = std::to_string(single->id);
		const auto held = [single](const client_session& session)
		{
			return std::ranges::count_if(session.inventory, [single](const net::inventory_item& owned)
			                             { return static_cast<int>(owned.item_id) == single->id; });
		};

		// the bag limit: 6 asked into an empty 4-slot bag grants 4 and says so
		const chat_command_result partial =
			run(create, create_def, {single_id, std::to_string(over_limit_ask), "target"});
		check(partial.code == net::chat_command_notice::ok && partial.args.size() == 5 &&
		          partial.args[0] == "chatcmd.item_create.partial" && partial.args[1] == std::to_string(bag_limit) &&
		          partial.args[2] == std::to_string(over_limit_ask) && held(player) == bag_limit &&
		          partial.target_character_id == player_character &&
		          partial.created_items.size() == static_cast<std::size_t>(bag_limit) &&
		          all_direction(partial, chat_command_item_direction::created),
		      "createitem: at the bag limit a grant stops short, reports partial and audits each minted row");
		const chat_command_result full = run(create, create_def, {single_id, "1", "TARGET"});
		check(full.code == net::chat_command_notice::command_failed && !full.args.empty() &&
		          full.args[0] == "chatcmd.item_create.fail.full" && full.args.size() == 2 &&
		          held(player) == bag_limit,
		      "createitem: a full bag refuses without force (the name matched in any case)");
		const chat_command_result forced =
			run(create, create_def,
			    {single_id, std::to_string(forced_extra + forced_past_ceiling), "target", "--true"});
		check(forced.code == net::chat_command_notice::ok && forced.args.size() == 5 &&
		          forced.args[0] == "chatcmd.item_create.partial" &&
		          forced.args[1] == std::to_string(forced_extra) && held(player) == bag_limit + forced_extra &&
		          held(player) == bag_limit * world_runtime::gm_force_bag_ceiling_numerator /
		                              world_runtime::gm_force_bag_ceiling_denominator &&
		          held(player) < sim.bag_slot_ceiling() &&
		          forced.created_items.size() == static_cast<std::size_t>(forced_extra),
		      "createitem: force overfills to exactly 1.5x the limit, below bag_slot_ceiling's floor");
		const chat_command_result self_grant = run(create, create_def, {single_id});
		check(self_grant.code == net::chat_command_notice::ok && self_grant.target_character_id == gm_character &&
		          held(gm) == 1,
		      "createitem: no player names the caller, amount 1");
		const chat_command_result absent = run(create, create_def, {single_id, "1", "Nobody"});
		const chat_command_result unknown = run(create, create_def, {"no_such_item_name"});
		check(absent.code == net::chat_command_notice::command_failed && absent.args.size() == 2 &&
		          absent.args[0] == "chatcmd.item_create.fail.player" &&
		          unknown.code == net::chat_command_notice::command_failed && !unknown.args.empty() &&
		          unknown.args[0] == "chatcmd.item_create.fail.item",
		      "createitem: an offline player and an unknown item are refused by name");
		bool ambiguous = true;
		const item_definition* by_name = sim.item_by_ref(single->item_name, ambiguous);
		check((by_name != nullptr && by_name->item_name == single->item_name && !ambiguous) ||
		          (by_name == nullptr && ambiguous),
		      "createitem: an internal name resolves to its one id, or is ambiguous when two share it");

		// the dropdown: the live command's held_item_ref, at the caller's role
		sim.m_chat_commands.add<chat_commands::cmd_remove_item>(chat_command_id::remove_item);
		static_cast<void>(sim.m_chat_commands.link({remove_def}));
		// one worn row, so the entry carries the flag
		for (net::inventory_item& owned : player.inventory)
		{
			if (static_cast<int>(owned.item_id) == single->id)
			{
				owned.location = location_equipped;
				break;
			}
		}
		const auto ask = [&sim](client_session& session, std::uint8_t position, std::string name, double now)
		{
			net::chat_value_query query;
			query.command_id = static_cast<std::uint16_t>(chat_command_id::remove_item);
			query.position = position;
			query.query_id = query_id;
			query.player_name = std::move(name);
			const std::size_t mark = session.conn.queued_bytes().size();
			sim.handle_chat_value_query(session, query, now);
			std::optional<net::chat_value_options> answer;
			for (const net::message& sent : self_test_queued_messages(session, mark))
			{
				if (net::peek_message_id(sent) == net::message_id::chat_value_options)
				{
					answer = net::chat_value_options::deserialize(sent);
				}
			}
			return answer;
		};
		const std::optional<net::chat_value_options> listed = ask(gm, 1, "target", query_at);
		const bool single_listed =
			listed.has_value() && std::ranges::any_of(listed->entries, [single](const net::chat_value_entry& entry)
			{
				return static_cast<int>(entry.item_id) == single->id &&
				       entry.quantity == static_cast<std::uint32_t>(bag_limit + forced_extra) &&
				       (entry.flags & net::chat_value_flag_worn) != 0;
			});
		check(listed.has_value() && listed->query_id == query_id && listed->status == net::chat_value_status::ok &&
		          single_listed,
		      "value query: a GM gets the player's items, one entry per id, summed, worn flagged");
		const std::optional<net::chat_value_options> missing = ask(gm, 1, "nobody", query_at);
		const std::optional<net::chat_value_options> wrong_kind = ask(gm, 0, "target", query_at);
		const std::optional<net::chat_value_options> as_player = ask(player, 1, "target", query_at);
		check(missing.has_value() && missing->status == net::chat_value_status::player_not_found &&
		          wrong_kind.has_value() && wrong_kind->status == net::chat_value_status::denied &&
		          wrong_kind->entries.empty() && as_player.has_value() &&
		          as_player->status == net::chat_value_status::denied && as_player->entries.empty(),
		      "value query: an offline name is player_not_found; a non-held_item_ref position or a player is denied");
		// the bucket: the GM has spent 3 of 4 at query_at; one more is answered, the next dropped
		const std::optional<net::chat_value_options> last_token = ask(gm, 1, "target", query_at);
		const std::optional<net::chat_value_options> dropped = ask(gm, 1, "target", query_at);
		check(last_token.has_value() && !dropped.has_value(),
		      "value query: past the burst a query is dropped without an answer");

		// removal: over-asking takes everything held, worn included, lowest row id first
		const chat_command_result removed = run(remove, remove_def, {"target", single_id, std::to_string(over_ask)});
		check(removed.code == net::chat_command_notice::ok && removed.args.size() == 4 &&
		          removed.args[0] == "chatcmd.item_remove.partial" &&
		          removed.args[1] == std::to_string(bag_limit + forced_extra) && held(player) == 0 &&
		          quantity_sum(removed) == bag_limit + forced_extra &&
		          all_direction(removed, chat_command_item_direction::removed) &&
		          std::ranges::is_sorted(removed.created_items, {},
						                       &chat_commands::chat_command_created_item::player_item_id),
		      "removeitem: over-asking removes all held, reports partial and audits each row as removed");
		const chat_command_result none = run(remove, remove_def, {"target", single_id});
		const chat_command_result offline = run(remove, remove_def, {"nobody", single_id});
		check(none.code == net::chat_command_notice::command_failed && !none.args.empty() &&
		          none.args[0] == "chatcmd.item_remove.fail.none" &&
		          offline.code == net::chat_command_notice::command_failed && !offline.args.empty() &&
		          offline.args[0] == "chatcmd.item_remove.fail.player",
		      "removeitem: nothing held and an offline player are refused by name");

		// the audit: chat_command_log_items rows carry their direction
		const write_unit audit = chat_command_audit_unit(
			gm, net::chat_command_request{}, chat_commands::chat_command_reason::ok, removed, audit_log_id);
		const bool rows_removed =
			audit.ops.size() == 1 + removed.created_items.size() &&
			std::all_of(audit.ops.begin() + 1, audit.ops.end(), [](const write_op& op)
			{
				const auto found = op.values.find("direction");
				return found != op.values.end() && std::holds_alternative<std::int64_t>(found->second) &&
				       std::get<std::int64_t>(found->second) ==
				           static_cast<std::int64_t>(chat_command_item_direction::removed);
			});
		const write_unit created_audit = chat_command_audit_unit(
			gm, net::chat_command_request{}, chat_commands::chat_command_reason::ok, forced, audit_log_id + 1);
		const bool rows_created =
			created_audit.ops.size() == 1 + forced.created_items.size() &&
			std::all_of(created_audit.ops.begin() + 1, created_audit.ops.end(), [](const write_op& op)
			{
				const auto found = op.values.find("direction");
				return found != op.values.end() && std::holds_alternative<std::int64_t>(found->second) &&
				       std::get<std::int64_t>(found->second) ==
				           static_cast<std::int64_t>(chat_command_item_direction::created);
			});
		check(rows_removed && rows_created && audit.ops[0].values.contains("target_character_id"),
		      "item commands audit: created rows write direction 0, removed rows direction 1, the target recorded");

		// world-control grants of a stacking item: the held stack tops up, then new stacks up to the free slots
		const item_definition* stacking = nullptr;
		for (const auto& [id, def] : rig.items.definitions())
		{
			const bool currency = static_cast<game::item_type>(def.item_type) == game::item_type::currency;
			if (!currency && stack_cap(def) > 1 && (stacking == nullptr || def.id < stacking->id))
			{
				stacking = &def;
			}
		}
		check(stacking != nullptr, "item grants: the catalog holds a stacking item");
		if (stacking == nullptr)
		{
			return check.ok();
		}
		const int cap = stack_cap(*stacking);
		std::vector<item_row_change> grant_rows;
		const auto give = [&sim, &grant_rows, stacking](int quantity, bool force)
		{
			grant_rows.clear();
			return sim.give_item(stacker_character, stacking->id, quantity, force, grant_rows);
		};
		const auto part_stack = [&stacker, stacking]()
		{
			for (net::inventory_item& owned : stacker.inventory)
			{
				if (static_cast<int>(owned.item_id) == stacking->id)
				{
					owned.quantity = 1; // the first stack (bag_stack_of's) left one unit
					return;
				}
			}
		};
		const int one = give(1, false);
		const int multi_ask = (cap - 1) + 2 * cap;
		const int multi = give(multi_ask, false);
		check(one == 1 && multi == multi_ask && grant_rows.size() == 3 && sim.bag_slots_used(stacker) == 3,
		      "item grants: without force a part stack tops up, then new stacks are minted under the limit");
		const int capped = give(2 * cap, false);
		check(capped == cap && sim.bag_slots_used(stacker) == bag_limit,
		      "item grants: without force new stacks stop at the bag limit");
		part_stack();
		const int topped_at_limit = give(cap, false);
		check(topped_at_limit == cap - 1 && sim.bag_slots_used(stacker) == bag_limit,
		      "item grants: at the limit without force only the held part stack takes units");
		part_stack();
		const int forced_ask = (cap - 1) + 2 * cap;
		const int forced_stacks = give(forced_ask, true);
		check(forced_stacks == forced_ask && grant_rows.size() == 3 && sim.bag_slots_used(stacker) == bag_limit + 2,
		      "item grants: force at the limit tops up the held part stack, then adds new stacks under the ceiling");

		// HB-0840 F.5: /createitem --store / --affix over hand-built rows, ids past anything seeded
		item_service& items = rig.items;
		const int stacking_item_id = stacking->id;
		constexpr int blade_id = self_test_ids::item_commands_blade_id;
		constexpr int storeless_id = self_test_ids::item_commands_storeless_id;
		constexpr int sharp_id = 60840;
		constexpr int plate_id = 60841;
		constexpr int certain_store_id = 60840;
		constexpr int armor_store_id = 60841;
		constexpr int certain = game::affix_roll_chance_scale; // 1.0: always rolls
		constexpr int blade_durability = 100;
		constexpr std::uint32_t affixer_object = 0x7F000124;
		constexpr std::int64_t affixer_character = 9124;
		constexpr int sharp_bonus = 2;
		constexpr int sharp_effect_id = self_test_ids::item_commands_sharp_effect_id;
		constexpr int plate_effect_id = self_test_ids::item_commands_plate_effect_id;
		constexpr int poisonous_effect_id = self_test_ids::item_commands_poisonous_effect_id;
		constexpr int agile_effect_id = self_test_ids::item_commands_agile_effect_id;
		constexpr int ancient_effect_id = self_test_ids::item_commands_ancient_effect_id;
		constexpr int poison_tick = 1;

		// F.9: each test affix acts through its own effect row (ids past anything seeded)
		const auto own_effect = [&items](int effect_id, game::item_effect kind, int value)
		{
			effect_definition effect;
			effect.id = effect_id;
			effect.kind = static_cast<int>(kind);
			effect.trigger = static_cast<int>(game::affix_trigger_of(kind));
			effect.value_min = value;
			effect.value_max = value;
			items.self_test_define_effect(effect);
			return effect_id;
		};
		affix_definition sharp;
		sharp.id = sharp_id;
		sharp.internal_name = "hb0840_sharp";
		sharp.affix_kind = static_cast<int>(game::affix_kind::prefix);
		sharp.item_classes = static_cast<int>(game::affix_item_class::weapon);
		sharp.effect_ids[0] = own_effect(sharp_effect_id, game::item_effect::weapon_damage_bonus, sharp_bonus);
		affix_definition plate = sharp;
		plate.id = plate_id;
		plate.internal_name = "hb0840_plate";
		plate.item_classes = static_cast<int>(game::affix_item_class::armor);
		plate.effect_ids[0] = own_effect(plate_effect_id, game::item_effect::defense_bonus, sharp_bonus);
		items.self_test_define_affix(sharp);
		items.self_test_define_affix(plate);
		items.self_test_define_affix_store({.id = certain_store_id, .internal_name = "hb0840_certain",
		                                    .entries = {{.affix_id = sharp_id, .chance = certain}}});
		items.self_test_define_affix_store({.id = armor_store_id, .internal_name = "hb0840_armor",
		                                    .entries = {{.affix_id = plate_id, .chance = certain}}});
		item_definition blade;
		blade.id = blade_id;
		blade.item_name = "hb0840_blade";
		blade.item_type = static_cast<int>(game::item_type::weapon);
		blade.max_stack = 1;
		blade.max_durability = blade_durability;
		blade.affix_store_id = certain_store_id;
		item_definition storeless = blade;
		storeless.id = storeless_id;
		storeless.item_name = "hb0840_storeless";
		storeless.affix_store_id = 0;
		items.self_test_define(blade);
		items.self_test_define(storeless);

		client_session& affixer = sim.self_test_enter_player(affixer_object, affixer_character, field->identity,
		                                                     field->centre.x, field->centre.y + 1);
		affixer.name = "Affixer";
		sim.m_ground.inventory_max = bag_limit;
		const game::chat_command_def affix_def = create_item_affix_def();
		const std::string blade_ref = std::to_string(blade_id);
		const auto refused = [&run, &create, &affix_def](std::vector<std::string> words, std::string_view key)
		{
			const chat_command_result result = run(create, affix_def, std::move(words));
			return result.code == net::chat_command_notice::command_failed && !result.args.empty() &&
			       result.args[0] == key;
		};
		const auto refused_with = [&run, &create, &affix_def](std::vector<std::string> words,
		                                                std::vector<std::string> expected)
		{
			const chat_command_result result = run(create, affix_def, std::move(words));
			return result.code == net::chat_command_notice::command_failed && result.args == expected;
		};
		check(refused({blade_ref, "--store", "--affix", "hb0840_sharp"}, "chatcmd.item_create.fail.store_and_affix"),
		      "createitem affix: --store with --affix is refused");
		check(refused_with({std::to_string(stacking_item_id), "--store"},
		                   {"chatcmd.item_create.fail.item_class", typed_item(items.definition_of(stacking_item_id)->item_name)}) &&
		          refused_with({std::to_string(storeless_id), "--store"},
		                       {"chatcmd.item_create.fail.no_store", typed_item("hb0840_storeless")}),
		      "createitem affix: a stacking item, and a bare --store on an item with no store, are refused by name");
		check(refused_with({blade_ref, "--store", "60999"}, {"chatcmd.item_create.fail.store", "60999"}) &&
		          refused_with({blade_ref, "--store", std::to_string(armor_store_id)},
		                       {"chatcmd.item_create.fail.store_item", "hb0840_armor", typed_item("hb0840_blade")}),
		      "createitem affix: an unknown store, and a store with nothing the item admits, are refused");
		check(refused_with({blade_ref, "--affix", "no_such_affix"},
		                   {"chatcmd.item_create.fail.affix", "no_such_affix"}) &&
		          refused_with({blade_ref, "--affix", "hb0840_plate"},
		                       {"chatcmd.item_create.fail.affix_item", typed_affix("hb0840_plate"), typed_item("hb0840_blade")}),
		      "createitem affix: an unknown affix, and one the item's class excludes, are refused");
		// HB-0902: typed text a player echoes stays plain, so it never resolves as content
		const std::string forged = "@ref|item,hb0840_blade";
		const std::string echoed = chat_commands::plain_arg(forged);
		check(echoed == " " + forged && !game::loc_reference::parse_typed_argument(echoed).has_value() &&
		          chat_commands::plain_arg("Bob") == "Bob" &&
		          game::loc_reference::parse_typed_argument(typed_item("hb0840_blade")).has_value(),
		      "createitem: a typed @ref| echo comes back untyped, only content_ref makes a token");
		check(affixer.inventory.empty(), "createitem affix: no refusal granted anything");

		const auto sharp_rows = [&affixer]()
		{
			return std::ranges::count_if(affixer.inventory, [](const net::inventory_item& owned)
			                             { return owned.affix.affix_id == sharp_id; });
		};
		const chat_command_result stored = run(create, affix_def, {blade_ref, "2", "affixer", "--store"});
		const bool audited =
			stored.created_items.size() == 2 &&
			std::ranges::all_of(stored.created_items, [](const auto& item) { return item.affix_id == sharp_id; });
		// the notice names the player as typed (resolve_command_target)
		const std::vector<std::string> store_notice = {"chatcmd.item_create.ok_store", "2", typed_item("hb0840_blade"), "2",
		                                               "affixer"};
		check(stored.code == net::chat_command_notice::ok && stored.args == store_notice && sharp_rows() == 2 &&
		          affixer.item_affixes.size() == 2 && audited,
		      "createitem affix: --store rolls each copy into its own row and reports how many rolled");
		const chat_command_result placed =
			run(create, affix_def, {blade_ref, "1", "affixer", "--affix", std::to_string(sharp_id)});
		const std::vector<std::string> affix_notice = {"chatcmd.item_create.ok_affix", "1", typed_item("hb0840_blade"),
		                                               typed_affix("hb0840_sharp"), "affixer"};
		check(placed.code == net::chat_command_notice::ok && placed.args == affix_notice && sharp_rows() == 3,
		      "createitem affix: --affix <id> places that affix, named in the notice");
		const chat_command_result plain = run(create, affix_def, {blade_ref, "1", "affixer"});
		check(plain.code == net::chat_command_notice::ok && plain.args.size() == 4 &&
		          plain.args[0] == "chatcmd.item_create.ok" && sharp_rows() == 3 && affixer.item_affixes.size() == 3 &&
		          affixer.inventory.size() == static_cast<std::size_t>(bag_limit),
		      "createitem affix: no flag grants a plain copy (D4: no roll)");
		// E.2 (user, 2026-11-03): a bow is ranged; Poisonous is melee only, the damage and speed affixes take a bow too
		constexpr int bow_id = self_test_ids::item_commands_bow_id;
		constexpr int bow_ammo = 1; // any ammo sub-type: the weapon fires something
		constexpr int bow_poison_id = 60845;
		constexpr int bow_agile_id = 60846;
		constexpr int bow_ancient_id = 60847;
		constexpr int agile_haste = 10;
		const int both_weapons = static_cast<int>(game::affix_item_class::weapon) |
		                         static_cast<int>(game::affix_item_class::ranged);
		item_definition bow = blade;
		bow.id = bow_id;
		bow.item_name = "hb0840_bow";
		bow.ammo_sub_type = bow_ammo;
		bow.affix_store_id = 0;
		items.self_test_define(bow);
		affix_definition poisonous = sharp;
		poisonous.id = bow_poison_id;
		poisonous.internal_name = "hb0840_poisonous";
		poisonous.item_classes = game::affix_kind_classes(game::item_effect::poison_on_hit);
		poisonous.effect_ids[0] = own_effect(poisonous_effect_id, game::item_effect::poison_on_hit, poison_tick);
		affix_definition agile = sharp;
		agile.id = bow_agile_id;
		agile.internal_name = "hb0840_agile";
		agile.item_classes = both_weapons;
		agile.effect_ids[0] = own_effect(agile_effect_id, game::item_effect::attack_speed_percent, agile_haste);
		affix_definition ancient = sharp;
		ancient.id = bow_ancient_id;
		ancient.internal_name = "hb0840_ancient";
		ancient.item_classes = both_weapons;
		ancient.effect_ids[0] = own_effect(ancient_effect_id, game::item_effect::weapon_damage_bonus, sharp_bonus);
		items.self_test_define_affix(poisonous);
		items.self_test_define_affix(agile);
		items.self_test_define_affix(ancient);
		const auto bow_request = [&affix_def, &items, &bow](std::string affix_name)
		{
			std::vector<game::parsed_argument> parsed;
			const std::vector<std::string> words = {"hb0840_bow", "--affix", std::move(affix_name)};
			if (game::validate_chat_command(words, affix_def, game::gm_role_level, parsed).code !=
			    net::chat_command_notice::ok)
			{
				return std::vector<std::string>{"parse"};
			}
			affix_grant plan;
			return chat_commands::cmd_create_item::check_affix_request(items, bow, parsed, plan);
		};
		check(item_service::affix_class_of(bow) == game::affix_item_class::ranged &&
		          item_service::affix_class_of(blade) == game::affix_item_class::weapon,
		      "createitem affix: a bow is the ranged class, a blade the melee one");
		check(bow_request("hb0840_poisonous") ==
		              std::vector<std::string>{"chatcmd.item_create.fail.affix_item", typed_affix("hb0840_poisonous"), typed_item("hb0840_bow")} &&
		          bow_request("hb0840_agile").empty() && bow_request("hb0840_ancient").empty(),
		      "createitem affix: --affix poisonous on a bow is refused; Agile and Ancient on a bow are accepted");
		const affix_store_definition poison_store{.id = 0, .internal_name = "hb0840_poison_only",
		                                          .entries = {{.affix_id = bow_poison_id, .chance = certain}}};
		const std::optional<game::item_affix_roll> bow_roll = sim.roll_affix_from(poison_store, bow);
		const std::optional<game::item_affix_roll> blade_roll = sim.roll_affix_from(poison_store, blade);
		check(!bow_roll.has_value() && blade_roll.has_value() &&
		          *blade_roll == game::item_affix_roll{.affix_id = bow_poison_id},
		      "createitem affix: a store roll never gives Poisonous to a bow, and always to a blade at 1.0; the copy "
		      "holds the affix and nothing else (F.2)");

		const write_unit affix_audit = chat_command_audit_unit(
			affixer, net::chat_command_request{}, chat_commands::chat_command_reason::ok, stored, audit_log_id + 2);
		const bool audit_affix =
			affix_audit.ops.size() == 3 &&
			std::all_of(affix_audit.ops.begin() + 1, affix_audit.ops.end(), [](const write_op& op)
		{
			const auto found = op.values.find("affix_id");
			return found != op.values.end() && std::holds_alternative<std::int64_t>(found->second) &&
			       std::get<std::int64_t>(found->second) == sharp_id;
		});
		check(audit_affix, "createitem affix: the audit rows carry each copy's affix_id");

		// HB-0840 E.6 Critical max+N: equipping grants no strike and leaves the clock, the regen fills to cap+N, a
		// swap between two Critical weapons keeps the count, and taking one off clamps to the level cap.
		const item_definition* weapon = nullptr;
		for (const auto& [id, def] : items.definitions())
		{
			const bool wieldable = def.item_type == static_cast<int>(game::item_type::weapon) && def.max_stack == 1 &&
			                       def.equip_position != static_cast<int>(game::equip_position::none);
			if (wieldable && (weapon == nullptr || def.id < weapon->id))
			{
				weapon = &def;
			}
		}
		check(weapon != nullptr, "critical affix: the catalog holds a wieldable weapon");
		if (weapon == nullptr)
		{
			return check.ok();
		}
		constexpr int keen_id = 60842;
		constexpr int keen_bonus = 2;
		constexpr int keen_blade_id = self_test_ids::item_commands_keen_blade_id;
		constexpr std::uint32_t wearer_object = 0x7F000125;
		constexpr std::int64_t wearer_character = 9125;
		constexpr int wearer_level = 35; // a level cap of 3 (one strike per 10 levels)
		constexpr int level_cap = 3;
		constexpr double clock_at = 5000.0;
		affix_definition keen = sharp;
		keen.id = keen_id;
		keen.internal_name = "hb0840_keen";
		constexpr int keen_effect_id = self_test_ids::item_commands_keen_effect_id;
		keen.effect_ids[0] = own_effect(keen_effect_id, game::item_effect::critical_strike_capacity, keen_bonus);
		items.self_test_define_affix(keen);
		item_definition keen_blade = *weapon;
		keen_blade.id = keen_blade_id;
		keen_blade.item_name = "hb0840_keen_blade";
		keen_blade.required_level = 0;
		keen_blade.required_str = 0;
		keen_blade.required_dex = 0;
		keen_blade.required_spi = 0;
		keen_blade.required_agi = 0;
		keen_blade.required_vit = 0;
		keen_blade.required_int = 0;
		keen_blade.required_mag = 0;
		keen_blade.faction_restriction = 0;
		keen_blade.sex_restriction = 0;
		keen_blade.unique_group_id = 0;
		keen_blade.affix_store_id = 0;
		keen_blade.max_durability = blade_durability;
		items.self_test_define(keen_blade);

		client_session& wearer = sim.self_test_enter_player(wearer_object, wearer_character, field->identity,
		                                                    field->centre.x - 1, field->centre.y + 1);
		wearer.stats.level = wearer_level;
		std::vector<item_row_change> keen_rows;
		const int keen_granted =
			sim.give_affixed_item(wearer_character, keen_blade_id, 2, false, affix_grant{.affix = &keen}, keen_rows);
		check(keen_granted == 2 && keen_rows.size() == 2 && keen_rows[0].affix_id == keen_id &&
		          keen_rows[1].affix_id == keen_id,
		      "critical affix: two Critical copies are granted");
		if (keen_rows.size() != 2)
		{
			return check.ok();
		}
		const auto first_row_id = static_cast<std::uint64_t>(keen_rows[0].row_id);
		const auto second_row_id = static_cast<std::uint64_t>(keen_rows[1].row_id);
		wearer.critical_strikes = level_cap;
		wearer.next_critical_strike_seconds = clock_at;
		sim.handle_equip(wearer, net::equip_request{.row_id = first_row_id});
		const bool equipped_quiet = sim.critical_strike_cap(wearer) == level_cap + keen_bonus &&
		                            wearer.critical_strikes == level_cap &&
		                            wearer.next_critical_strike_seconds == clock_at;
		for (int tick = 0; tick < keen_bonus + 1; ++tick)
		{
			wearer.next_critical_strike_seconds = clock_at;
			sim.regen_critical_strikes(wearer, clock_at);
		}
		const bool filled = wearer.critical_strikes == level_cap + keen_bonus;
		check(equipped_quiet && filled,
		      "critical affix: equipping grants nothing and leaves the clock; the regen fills to the cap + N");
		sim.handle_equip(wearer, net::equip_request{.row_id = second_row_id}); // displaces the first
		sim.settle_critical_strikes();
		const auto worn = [&wearer](std::uint64_t row_id)
		{
			const auto found = find_inventory_item(wearer, row_id);
			return found != wearer.inventory.end() && found->location == location_equipped;
		};
		check(worn(second_row_id) && !worn(first_row_id) && wearer.critical_strikes == level_cap + keen_bonus,
		      "critical affix: a swap between two Critical weapons keeps the count");
		// F.3 / F.7: an items reload that edits the affix's effect row reaches the worn copy, the profile and the pool
		constexpr int rebalanced_bonus = 1;
		static_cast<void>(own_effect(keen_effect_id, game::item_effect::critical_strike_capacity, rebalanced_bonus));
		sim.refresh_inventories();
		const auto worn_row = find_inventory_item(wearer, second_row_id);
		check(worn_row != wearer.inventory.end() && worn_row->affix.affix_id == keen_id &&
		          sim.critical_strike_cap(wearer) == level_cap + rebalanced_bonus &&
		          wearer.critical_strikes == level_cap + rebalanced_bonus,
		      "critical affix: a reload lowering the effect's value reaches the worn copy and clamps the pool to the new "
		      "cap");
		sim.handle_unequip(wearer, net::unequip_request{.row_id = second_row_id});
		const bool clamped_on_poll = wearer.critical_strikes_stale;
		sim.settle_critical_strikes();
		check(clamped_on_poll && !worn(second_row_id) && wearer.critical_strikes == level_cap &&
		          sim.critical_strike_cap(wearer) == level_cap && !wearer.critical_strikes_stale,
		      "critical affix: taking it off clamps to the level cap on the same poll");

		// F.8: the affix's row is deleted and a reload drops it: the worn copy becomes the base item, the pool clamps,
		// and a later drop inserts its ground row with a NULL affix_id
		sim.handle_equip(wearer, net::equip_request{.row_id = first_row_id});
		for (int tick = 0; tick < rebalanced_bonus + 1; ++tick)
		{
			wearer.next_critical_strike_seconds = clock_at;
			sim.regen_critical_strikes(wearer, clock_at);
		}
		const bool refilled = worn(first_row_id) && wearer.critical_strikes == level_cap + rebalanced_bonus;
		items.forget_affix(keen_id);
		sim.drop_removed_affixes();
		sim.refresh_inventories();
		const auto base_row = find_inventory_item(wearer, first_row_id);
		check(refilled && base_row != wearer.inventory.end() && base_row->affix.affix_id == 0 &&
		          base_row->unit_value == 0 && !wearer.item_affixes.contains(first_row_id) &&
		          !wearer.item_affixes.contains(second_row_id) && sim.critical_strike_cap(wearer) == level_cap &&
		          wearer.critical_strikes == level_cap,
		      "affix removal: a reload dropping a worn affix reverts the copy to the base item and clamps Critical");
		sim.handle_unequip(wearer, net::unequip_request{.row_id = first_row_id});
		sim.handle_drop(wearer, net::drop_item_request{.row_id = first_row_id, .quantity = 1});
		const hb::shared::db::value keen_item{static_cast<std::int64_t>(keen_blade_id)};
		bool null_affix_insert = false;
		for (const write_unit& unit : rig.writer.self_test_outgoing_units())
		{
			for (const write_op& op : unit.ops)
			{
				const auto affix = op.values.find("affix_id");
				const auto item = op.values.find("item_id");
				null_affix_insert |= unit.label == unit_drop && op.kind == write_kind::insert &&
				                     item != op.values.end() && item->second == keen_item &&
				                     affix != op.values.end() &&
				                     std::holds_alternative<std::nullptr_t>(affix->second);
			}
		}
		check(null_affix_insert, "affix removal: a reverted copy dropped afterwards inserts a NULL affix_id");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
