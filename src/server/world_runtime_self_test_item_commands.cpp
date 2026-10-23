#include "world_runtime.h"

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
		constexpr std::size_t sessions = 3;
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
		sim.m_ground.inventory_item_max = bag_limit;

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

		// removal: over-asking takes everything held, worn included, lowest guid first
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
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
