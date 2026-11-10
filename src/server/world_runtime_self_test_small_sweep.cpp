#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "persistence_player.h"

#include "chat_commands/cmd_kill.h"

#include "shared/game/chat_command_parse.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

// HB-0882 /kill and HB-0536 bag rows past the ceiling mailed back. Debug builds only. Members declared in
// world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		using chat_commands::chat_command_id;

		// /kill --radius N (required), as hb_world defines it
		game::chat_command_def kill_def()
		{
			game::chat_command_def def;
			def.id = static_cast<std::uint16_t>(chat_command_id::kill);
			def.invoker = "kill";
			def.role_level = game::gm_role_level;
			game::chat_command_parameter_def radius{0, game::chat_value_kind::unsigned_integer, false, game::gm_role_level,
			                                        "chatcmd.kill.param.radius", ""};
			radius.flag_only = true;
			def.parameters = {radius};
			return def;
		}
	} // namespace

	bool world_runtime::self_test_kill_command(hb::shared::db::database& world, map_service& maps)
	{
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 6;
		constexpr std::uint32_t gm_object = 0x7F000131;
		constexpr std::int64_t gm_character = 9131;
		constexpr std::uint32_t bystander_object = 0x7F000132;
		constexpr std::int64_t bystander_character = 9132;
		constexpr int slime_id = 1;
		constexpr int near_offset = 2;
		constexpr int middle_offset = 4;
		constexpr int far_offset = 6;
		constexpr std::string_view radius_flag = "--radius";
		constexpr double now = 100.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const creature_template* tmpl = rig.loaded ? rig.creatures.template_of(slime_id) : nullptr;
		check(rig.loaded && field.has_value() && tmpl != nullptr, "kill command: the catalogs load and a map is clear");
		if (!rig.loaded || !field.has_value() || tmpl == nullptr)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		// The rig's default 50% modifier chance made kills random: an absorbing modifier can leave the creature alive
		sim.m_scripts.set_modifier_chance_percent(0);
		constexpr std::size_t sessions = 2;
		sim.m_clients.reserve(sessions);
		const game::tile_coord centre{field->centre.x, field->centre.y};
		client_session& gm =
			sim.self_test_enter_player(gm_object, gm_character, field->identity, centre.x, centre.y);
		client_session& bystander = sim.self_test_enter_player(bystander_object, bystander_character, field->identity,
		                                                       centre.x, centre.y - 1);
		gm.name = "Gamemaster";
		gm.role_level = game::gm_role_level;
		random_spawn_rule rule;
		rule.map_id = field->identity.id;
		const auto place = [&](int offset)
		{ return sim.add_random_creature(rule, *tmpl, game::tile_coord{centre.x + offset, centre.y}, now); };
		const std::uint32_t near_id = place(near_offset);
		const std::uint32_t middle_id = place(middle_offset);
		const std::uint32_t far_id = place(far_offset);
		const auto alive = [&sim](std::uint32_t id)
		{
			const npc* found = sim.find_npc(id);
			return found != nullptr && !found->dead;
		};

		chat_commands::chat_command_context context{sim, gm_character, 0, game::gm_role_level, gm.name};
		chat_commands::cmd_kill kill;
		const game::chat_command_def def = kill_def();
		const auto run = [&](std::vector<std::string> words)
		{
			std::vector<game::parsed_argument> args;
			const game::chat_command_parse_result parsed =
				game::validate_chat_command(words, def, game::gm_role_level, args);
			chat_commands::chat_command_result refused;
			if (parsed.code != net::chat_command_notice::ok)
			{
				refused.code = parsed.code;
				refused.args = parsed.notice_arguments;
				return refused;
			}
			return kill.execute(context, args);
		};

		// 1. A bare /kill has no target-less form: refused as a missing radius, nothing dies.
		const chat_commands::chat_command_result bare = run({});
		check(bare.code == net::chat_command_notice::missing_argument && bare.args.size() == 1 &&
		          bare.args[0] == "chatcmd.kill.param.radius" && alive(near_id) && alive(middle_id) && alive(far_id),
		      "kill command: a bare /kill is refused with the radius named and kills nothing");

		// 1b. --radius reaching only the closest one, credited to the GM (experience as a blow of theirs pays).
		const std::uint64_t experience_before = gm.experience;
		const chat_commands::chat_command_result closest =
			run({std::string(radius_flag), std::to_string(near_offset)});
		check(closest.code == net::chat_command_notice::ok && closest.args.size() == 2 && closest.args[1] == "1" &&
		          !alive(near_id) && alive(middle_id) && alive(far_id) && gm.experience > experience_before,
		      "kill command: --radius kills what it reaches and credits the GM with its experience");

		// 2. --radius N: every creature within N tiles, none past it; players are never touched.
		const chat_commands::chat_command_result radius = run({std::string(radius_flag), std::to_string(middle_offset)});
		check(radius.code == net::chat_command_notice::ok && radius.args.size() == 2 && radius.args[1] == "1" &&
		          !alive(middle_id) && alive(far_id) && !bystander.dead && gm.current_hp > 0,
		      "kill command: --radius kills what stands within it, spares what is past it and never a player");

		// 3. Out of range: nothing to kill is a plain failure; a radius outside 1..max is refused.
		const chat_commands::chat_command_result nothing = run({std::string(radius_flag), "1"});
		check(nothing.code == net::chat_command_notice::command_failed && alive(far_id),
		      "kill command: nothing within reach fails and kills nothing");
		const chat_commands::chat_command_result zero = run({std::string(radius_flag), "0"});
		const chat_commands::chat_command_result huge =
			run({std::string(radius_flag), std::to_string(chat_commands::cmd_kill::max_radius + 1)});
		check(zero.code == net::chat_command_notice::bad_value && huge.code == net::chat_command_notice::bad_value &&
		          alive(far_id),
		      "kill command: a radius of 0 or past the maximum is refused");

		// 4. A summon and an invulnerable creature are never taken.
		const std::uint32_t keeper_id = creature_ucid_base + 9131;
		npc keeper = self_test_creature(keeper_id, field->identity.id, centre.x - near_offset, centre.y);
		keeper.entity.set_invulnerable(true);
		static_cast<void>(sim.add_npc(std::move(keeper), now));
		const chat_commands::chat_command_result wide =
			run({std::string(radius_flag), std::to_string(far_offset)});
		check(wide.code == net::chat_command_notice::ok && !alive(far_id) && alive(keeper_id),
		      "kill command: an invulnerable creature survives a wide radius");
		return check.ok();
	}

	bool world_runtime::self_test_bag_overflow(hb::shared::db::database& world, map_service& maps)
	{
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 4;
		constexpr std::int64_t character = 9141;
		constexpr std::int64_t account = 9142;
		constexpr std::int64_t row_id_floor = self_test_ids::small_sweep_row_id_floor;
		constexpr std::int64_t letter_floor = self_test_ids::small_sweep_letter_floor;
		constexpr int sword_id = self_test_ids::small_sweep_sword_id;
		constexpr int arrows_id = self_test_ids::small_sweep_arrows_id;
		constexpr int arrows_stack = 100;
		constexpr int arrows_held = 5;
		constexpr int over_rows = 7; // past the ceiling: one full letter and a short one
		constexpr int bag_limit = 20;
		constexpr std::size_t second_letter_rows = 2;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "bag overflow: the catalogs load and a map is clear");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		item_definition sword;
		sword.id = sword_id;
		sword.item_name = "bag_overflow_sword";
		sword.item_type = static_cast<int>(game::item_type::weapon);
		rig.items.self_test_define(sword);
		item_definition arrows;
		arrows.id = arrows_id;
		arrows.item_name = "bag_overflow_arrows";
		arrows.item_type = static_cast<int>(game::item_type::resource);
		arrows.max_stack = arrows_stack;
		rig.items.self_test_define(arrows);
		world_runtime& sim = *rig.sim;
		check(sim.m_item_ids.self_test_seed(row_id_floor) && sim.m_mail_letter_ids.seed(letter_floor),
		      "bag overflow: the id sequences seeded");
		sim.m_ground.inventory_max = bag_limit;
		sim.m_clients.reserve(1);
		client_session& owner = sim.self_test_enter_player(static_cast<std::uint32_t>(character), character,
		                                                   field->identity, field->centre.x, field->centre.y);
		owner.account_id = account;
		owner.name = "Packrat";
		owner.mail_loaded = true;
		sim.m_ledger.mark_loaded(bag_of(character));

		const int ceiling = sim.bag_slot_ceiling();
		const int rows = ceiling + over_rows;
		std::vector<std::uint64_t> row_ids;
		for (int index = 0; index < rows; ++index)
		{
			net::inventory_item row;
			row.id = static_cast<std::uint64_t>(row_id_floor) + 1 + static_cast<std::uint64_t>(index);
			row.item_id = index % 2 == 0 ? sword_id : arrows_id;
			row.quantity = row.item_id == arrows_id ? arrows_held : 1;
			row.location = location_inventory;
			sim.enlist_inventory_item(owner, row, item_origin::loaded);
			row_ids.push_back(row.id);
		}
		sim.self_test_link_whole(owner);
		std::map<std::uint64_t, std::uint32_t> uiid_before;
		for (const net::inventory_item& row : owner.inventory)
		{
			uiid_before[row.id] = row.uiid;
		}
		const std::set<std::uint64_t> newest(row_ids.end() - over_rows, row_ids.end());

		const auto bag_rows = [&owner]()
		{
			return std::ranges::count_if(owner.inventory, [](const net::inventory_item& row)
			                             { return row.location == location_inventory; });
		};
		const auto overflow_units = [&rig]()
		{
			std::vector<write_unit> found;
			for (write_unit& unit : rig.writer.self_test_outgoing_units())
			{
				if (unit.label == unit_bag_overflow)
				{
					found.push_back(std::move(unit));
				}
			}
			return found;
		};

		const std::size_t letters = sim.mail_bag_overflow(owner);
		std::set<std::uint64_t> mailed;
		bool uiids_kept = true;
		std::vector<std::size_t> letter_sizes;
		for (const mail_letter_record& letter : owner.mail)
		{
			letter_sizes.push_back(letter.attachments.size());
			for (const mail_attachment& attached : letter.attachments)
			{
				mailed.insert(attached.item.id);
				uiids_kept = uiids_kept && attached.item.uiid == uiid_before[attached.item.id] &&
				             attached.item.location == static_cast<std::uint8_t>(game::item_location::mail);
			}
		}
		std::ranges::sort(letter_sizes, std::greater<>{});
		check(letters == 2 && owner.mail.size() == 2 && bag_rows() == ceiling && mailed == newest && uiids_kept &&
		          letter_sizes == std::vector<std::size_t>{net::max_mail_attachments, second_letter_rows},
		      "bag overflow: the newest rows past the ceiling leave in letters of at most the attachment limit, "
		      "whole items keeping their uiid");
		const std::vector<write_unit> units = overflow_units();
		check(units.size() == 2 &&
		          std::ranges::all_of(units, [](const write_unit& unit) { return unit.atomic && unit.on_refused; }),
		      "bag overflow: one atomic unit a letter, each with its refusal");

		// a second pass at the ceiling writes nothing more: no duplicate letter
		check(sim.mail_bag_overflow(owner) == 0 && owner.mail.size() == 2 && overflow_units().size() == 2,
		      "bag overflow: a bag at the ceiling mails nothing");

		// the database refuses one letter: its rows come back, its letter leaves the inbox, the other stands
		// (units come in letter order: the first holds the full five)
		units.front().on_refused();
		check(owner.mail.size() == 1 &&
		          bag_rows() == ceiling + static_cast<std::ptrdiff_t>(net::max_mail_attachments),
		      "bag overflow: a refused letter returns its rows to the bag and leaves the other letter alone");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
