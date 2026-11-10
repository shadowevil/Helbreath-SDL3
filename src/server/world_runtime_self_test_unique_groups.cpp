#include "world_runtime.h"

#include "shared/game/item.h"
#include "shared/game/loc_reference.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// HB-0843: uniqueness groups through the handlers - an equipped group of two, an owned group of one at pickup, mail
// take and GM grant (GM mode obeys both), the entry shed of worn extras and the letter home for the bag's, with its
// refusal returning the row. Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING
namespace hb::server
{

	bool world_runtime::self_test_unique_groups_paths(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		namespace loc = hb::shared::game::loc_reference;
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 4;
		constexpr std::uint32_t player_object = 0x7F000843;
		constexpr std::int64_t player_character = 98431;
		constexpr std::int64_t player_account = 98430;
		constexpr std::int64_t letter_id_floor = 84300;
		constexpr std::uint64_t row_id_floor = 8'430'000;
		constexpr int owned_group = 64'301;   // owned, one
		constexpr int ring_group = 64'302;    // equipped, two
		constexpr int talisman_id = 64'311;   // reaches owned_group through its type
		constexpr int ring_id = 64'312;       // reaches ring_group through its effect slot
		constexpr int ring_effect_id = 64'321;
		constexpr int ring_limit = 2;
		constexpr std::uint64_t talisman_row = 8'431'001;
		constexpr std::uint64_t second_talisman_row = 8'431'002;
		constexpr std::uint64_t first_ring_row = 8'431'011;
		constexpr std::uint64_t second_ring_row = 8'431'012;
		constexpr std::uint64_t third_ring_row = 8'431'013;
		constexpr int amulet_id = 64'313;     // reaches ring_group too, worn at the neck
		constexpr int charm_id = 64'314;      // a second type in owned_group
		constexpr int affix_group = 64'303;   // owned, one, reached only through an affix
		constexpr int blade_id = 64'315;      // a plain weapon in no group
		constexpr int marked_affix_id = 64'331;
		constexpr int marked_store_id = 64'341;
		constexpr std::uint64_t amulet_row = 8'431'021;
		constexpr std::uint32_t whole_stack = 0;
		constexpr auto right_ring_slot = static_cast<std::uint8_t>(game::equip_position::right_finger);
		constexpr auto left_ring_slot = static_cast<std::uint8_t>(game::equip_position::left_finger);

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const bool ready = rig.loaded && field.has_value();
		check(ready, "unique groups paths: the catalogs load and a map has clear ground");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		check(sim.m_mail_letter_ids.seed(letter_id_floor) && sim.m_item_ids.self_test_seed(row_id_floor),
		      "unique groups paths: id sequences seeded");

		rig.items.self_test_define_unique_group({.id = owned_group, .internal_name = "self_test_talisman",
		                                         .scope = game::unique_scope::owned, .max_count = 1});
		rig.items.self_test_define_unique_group({.id = ring_group, .internal_name = "self_test_rings",
		                                         .scope = game::unique_scope::equipped, .max_count = ring_limit});
		effect_definition ring_effect;
		ring_effect.id = ring_effect_id;
		ring_effect.effect_name = "self_test_ring_group";
		ring_effect.unique_group_id = ring_group;
		rig.items.self_test_define_effect(ring_effect);
		item_definition talisman;
		talisman.id = talisman_id;
		talisman.item_name = "self_test_talisman";
		talisman.equip_position = static_cast<int>(game::equip_position::neck);
		talisman.is_equippable = true;
		talisman.unique_group_id = owned_group;
		rig.items.self_test_define(talisman);
		item_definition ring;
		ring.id = ring_id;
		ring.item_name = "self_test_ring";
		ring.equip_position = static_cast<int>(game::equip_position::finger);
		ring.is_equippable = true;
		ring.effect_ids[0] = ring_effect_id;
		rig.items.self_test_define(ring);
		item_definition amulet = ring;
		amulet.id = amulet_id;
		amulet.item_name = "self_test_amulet";
		amulet.equip_position = static_cast<int>(game::equip_position::neck);
		rig.items.self_test_define(amulet);
		// as loaded: the catalog's copies carry the groups each reaches
		talisman = *rig.items.definition_of(talisman_id);
		ring = *rig.items.definition_of(ring_id);
		check(talisman.unique_groups == std::vector<int>{owned_group} && ring.unique_groups == std::vector<int>{ring_group},
		      "unique groups paths: the talisman reaches its type's group, the ring its slot's");

		client_session& player = sim.self_test_enter_player(player_object, player_character, field->identity,
		                                                    field->centre.x, field->centre.y);
		player.account_id = player_account;
		player.name = "Uniq";
		player.mail_loaded = true;
		const auto hold = [&sim, &player](std::uint64_t row_id, int item_id, std::uint8_t location, std::uint8_t slot)
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(item_id);
			row.location = location;
			row.worn_slot = slot;
			player.inventory.push_back(row);
			sim.self_test_link_whole(player);
		};
		const auto mark_of = [&player] { return player.conn.queued_bytes().size(); };
		const auto notices_since = [&player](std::size_t mark)
		{
			std::vector<net::action_notice> found;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent))
				{
					found.push_back(*notice);
				}
			}
			return found;
		};
		const auto has_notice = [](const std::vector<net::action_notice>& notices, net::notice_code code, int item_id,
		                           int group_id)
		{
			return std::ranges::any_of(notices, [&](const net::action_notice& notice)
			{
				return notice.code == static_cast<std::uint16_t>(code) &&
				       notice.subject_item_id == static_cast<std::uint32_t>(item_id) &&
				       notice.required_value == static_cast<std::uint16_t>(group_id);
			});
		};
		const auto holds = [&player](std::uint64_t row_id)
		{
			return std::ranges::any_of(player.inventory, [row_id](const net::inventory_item& row) { return row.id == row_id; });
		};
		const auto location_of = [&sim, &player](std::uint64_t row_id)
		{
			const auto found = sim.find_inventory_item(player, row_id);
			return found != player.inventory.end() ? found->location : std::uint8_t{0xFF};
		};

		// --- equipped scope: two rings worn fill a group of two; an amulet of the group is refused, GM mode too; a
		//     third ring into a worn ring's slot is a swap and passes ---
		hold(first_ring_row, ring_id, location_inventory, 0);
		hold(second_ring_row, ring_id, location_inventory, 0);
		hold(third_ring_row, ring_id, location_inventory, 0);
		hold(amulet_row, amulet_id, location_inventory, 0);
		sim.handle_equip(player, net::equip_request{.row_id = first_ring_row, .target_slot = right_ring_slot});
		sim.handle_equip(player, net::equip_request{.row_id = second_ring_row, .target_slot = left_ring_slot});
		const bool two_worn = location_of(first_ring_row) == location_equipped &&
		                      location_of(second_ring_row) == location_equipped;
		std::size_t mark = mark_of();
		sim.handle_equip(player, net::equip_request{.row_id = amulet_row});
		const bool amulet_refused = location_of(amulet_row) == location_inventory &&
		                            has_notice(notices_since(mark), net::notice_code::item_equip_limit, amulet_id, ring_group);
		player.gm_mode = true;
		mark = mark_of();
		sim.handle_equip(player, net::equip_request{.row_id = amulet_row});
		player.gm_mode = false;
		const bool gm_refused = location_of(amulet_row) == location_inventory &&
		                        has_notice(notices_since(mark), net::notice_code::item_equip_limit, amulet_id, ring_group);
		check(two_worn && amulet_refused && gm_refused,
		      "unique groups: an equipped group of two wears two rings, refuses a third copy of the group in another "
		      "slot with notice 29 naming the item and the group, and GM mode obeys it (user, 2026-11-09)");
		const auto third = sim.find_inventory_item(player, third_ring_row);
		check(third != player.inventory.end() &&
		          !sim.equip_limit_breach(player, ring, *third, static_cast<game::equip_position>(left_ring_slot))
		               .has_value(),
		      "unique groups: the ring an equip takes off does not count, so a same-slot swap passes");
		std::erase_if(player.inventory, [&](const net::inventory_item& row)
		              {
			              return row.id == first_ring_row || row.id == second_ring_row || row.id == third_ring_row ||
			                     row.id == amulet_row;
		              });

		// --- owned scope: pickup ---
		hold(talisman_row, talisman_id, location_inventory, 0);
		hold(second_talisman_row, talisman_id, location_inventory, 0); // written outside the game
		sim.handle_drop(player, net::drop_item_request{.row_id = second_talisman_row, .quantity = whole_stack});
		const bool dropped = !holds(second_talisman_row);
		const std::size_t rows_before_pickup = player.inventory.size();
		mark = mark_of();
		sim.handle_pickup(player, net::pickup_request{});
		const std::vector<net::action_notice> pickup_refused = notices_since(mark);
		check(dropped && player.inventory.size() == rows_before_pickup &&
		          has_notice(pickup_refused, net::notice_code::item_unique_held, talisman_id, owned_group),
		      "unique groups: a pickup past an owned group of one is refused with notice 30 naming the item and group");
		player.gm_mode = true;
		mark = mark_of();
		sim.handle_pickup(player, net::pickup_request{});
		player.gm_mode = false;
		check(player.inventory.size() == rows_before_pickup &&
		          has_notice(notices_since(mark), net::notice_code::item_unique_held, talisman_id, owned_group),
		      "unique groups: GM mode obeys an owned group at pickup");

		// --- owned scope: GM grant, --force included ---
		std::vector<item_row_change> granted_rows;
		const int forced = sim.give_item(player_character, talisman_id, 1, true, granted_rows);
		check(forced == 0 && player.inventory.size() == rows_before_pickup,
		      "unique groups: a GM grant past an owned group gives nothing, --force included (it lifts the bag only)");
		check(sim.owned_unique_room(player, talisman, game::no_affix) == 0 &&
		          sim.owned_unique_room(player, ring, game::no_affix) == unique_room_unlimited,
		      "unique groups: the owned room is 0 when full and unlimited for an item only an equipped group names");

		// --- entry: a worn extra past an owned group goes to the bag (no 91: it is the owned scope), then home ---
		const auto first = sim.find_inventory_item(player, talisman_row);
		first->location = location_equipped;
		first->worn_slot = static_cast<std::uint8_t>(game::equip_position::neck);
		hold(second_talisman_row, talisman_id, location_equipped,
		     static_cast<std::uint8_t>(game::equip_position::back)); // two worn, as rows written outside the game
		write_unit fixups = atomic_unit(unit_equip);
		const int shed = sim.shed_unique_worn(player, fixups);
		check(shed == 1 && location_of(talisman_row) == location_equipped &&
		          location_of(second_talisman_row) == location_inventory && fixups.ops.size() == 1 &&
		          player.unique_moved.empty(),
		      "unique groups: at entry the worn copy past an owned group goes to the bag (the first by slot stays), told "
		      "by the letter rather than notice 91");
		const std::size_t letters_before = player.mail.size();
		const std::size_t units_before = rig.writer.self_test_outgoing_units().size();
		const std::size_t letters = sim.mail_unique_extras(player);
		const bool row_left = !holds(second_talisman_row) && holds(talisman_row);
		const auto letter = std::ranges::find_if(player.mail, [&](const auto& held)
		{
			return std::ranges::any_of(held.attachments, [&](const mail_attachment& attached)
			                           { return attached.item.id == second_talisman_row; });
		});
		const std::optional<loc::reference> body =
			letter != player.mail.end() ? loc::parse(letter->body) : std::nullopt;
		const bool body_names = body.has_value() && body->key == unique_letter_body_key &&
		                        body->arguments.size() == 3 && body->arguments[0].value == "self_test_talisman" &&
		                        body->arguments[1].kind == loc::argument_kind::unique_group &&
		                        body->arguments[1].value == "self_test_talisman" && body->arguments[2].value == "1";
		mark = mark_of();
		player.special_items_stale = true;
		sim.settle_special_items(player, sim.m_now_seconds);
		check(letters == 1 && player.mail.size() == letters_before + 1 && row_left && body_names &&
		          letter != player.mail.end() && letter->sender_kind == net::mail_sender_kind::system &&
		          has_notice(notices_since(mark), net::notice_code::unique_mailed, talisman_id, owned_group),
		      "unique groups: the bag's copy past an owned group goes home in a system letter whose body is a loc "
		      "reference naming the item, the group and the limit; notice 92");

		// --- the take back is refused while one is held; the letter keeps it ---
		const std::int64_t letter_id = letter != player.mail.end() ? letter->id : 0;
		if (letter != player.mail.end())
		{
			letter->pending = false; // as its unit landing leaves it, so the take meets the group, not try_again
		}
		mark = mark_of();
		net::mail_take_request take;
		take.letter_id = static_cast<std::uint64_t>(letter_id);
		take.item_row_id = second_talisman_row;
		sim.take_mail_attachment(player, take);
		bool unique_reason = false;
		for (const net::message& sent : self_test_queued_messages(player, mark))
		{
			if (const std::optional<net::mail_result> result = net::mail_result::deserialize(sent))
			{
				unique_reason = unique_reason || result->reason == net::mail_reason::unique_held;
			}
		}
		check(unique_reason && !holds(second_talisman_row) &&
		          has_notice(notices_since(mark), net::notice_code::item_unique_held, talisman_id, owned_group),
		      "unique groups: a mail take past an owned group is refused (mail_reason unique_held, notice 30)");

		// --- the letter's unit refused: the row comes back to the bag and the letter leaves ---
		std::vector<write_unit> outgoing = rig.writer.self_test_outgoing_units();
		write_unit* letter_unit = nullptr;
		for (std::size_t at = units_before; at < outgoing.size(); ++at)
		{
			if (outgoing[at].label == unit_bag_overflow && outgoing[at].on_refused)
			{
				letter_unit = &outgoing[at];
			}
		}
		const bool atomic = letter_unit != nullptr && letter_unit->atomic;
		if (letter_unit != nullptr)
		{
			letter_unit->on_refused();
		}
		const bool letter_gone = std::ranges::none_of(player.mail, [letter_id](const auto& held) { return held.id == letter_id; });
		check(atomic && holds(second_talisman_row) && letter_gone,
		      "unique groups: a refused letter unit returns the row to the bag and takes the letter away (memory as "
		      "the database)");

		// --- review fixes: a held character is never mailed home; one grant's items count together ---
		const std::size_t letters_while_held_before = player.mail.size();
		++player.starter_grants_pending; // a unit that added to the bag is still being written (HB-0845)
		const std::size_t held_letters = sim.mail_unique_extras(player);
		--player.starter_grants_pending;
		check(held_letters == 0 && player.mail.size() == letters_while_held_before && holds(talisman_row) &&
		          holds(second_talisman_row),
		      "unique groups: a character whose bag-adding unit is in flight keeps its extras until a later pass");
		std::erase_if(player.inventory, [&](const net::inventory_item& row)
		              { return row.id == talisman_row || row.id == second_talisman_row; });
		item_definition charm = talisman;
		charm.id = charm_id;
		charm.item_name = "self_test_charm";
		rig.items.self_test_define(charm); // a second type in the talisman's owned group
		const item_definition& charm_def = *rig.items.definition_of(charm_id);
		check(!sim.owned_limit_breach_of(player, {{.def = &talisman, .copies = 1}}).has_value() &&
		          sim.owned_limit_breach_of(player, {{.def = &talisman, .copies = 1}, {.def = &charm_def, .copies = 1}}) ==
		              owned_group,
		      "unique groups: two different items of one owned group in one grant are counted together");

		// --- an affixed GM grant stops at the copy whose ROLLED affix would pass an owned group ---
		rig.items.self_test_define_unique_group({.id = affix_group, .internal_name = "self_test_marked",
		                                         .scope = game::unique_scope::owned, .max_count = 1});
		affix_definition marked;
		marked.id = marked_affix_id;
		marked.internal_name = "self_test_marked_v1";
		marked.affix_kind = static_cast<int>(game::affix_kind::prefix);
		marked.item_classes = static_cast<int>(game::affix_item_class::weapon);
		marked.unique_group_id = affix_group;
		rig.items.self_test_define_affix(marked);
		rig.items.self_test_define_affix_store(
			{.id = marked_store_id, .internal_name = "self_test_marked_store",
		     .entries = {{.affix_id = marked_affix_id, .chance = game::affix_roll_chance_scale}}});
		item_definition blade;
		blade.id = blade_id;
		blade.item_name = "self_test_marked_blade";
		blade.item_type = static_cast<int>(game::item_type::weapon); // the class the affix admits
		rig.items.self_test_define(blade);
		std::vector<item_row_change> rolled_rows;
		const affix_grant rolled{.store = rig.items.affix_store_of(marked_store_id)};
		constexpr int asked_copies = 3;
		const int rolled_granted =
			sim.give_affixed_item(player_character, blade_id, asked_copies, false, rolled, rolled_rows);
		const auto blades_held = std::ranges::count_if(player.inventory, [](const net::inventory_item& row)
		                                               { return row.item_id == static_cast<std::uint32_t>(blade_id); });
		check(rolled.store != nullptr && rolled_granted == 1 && blades_held == 1,
		      "unique groups: an affixed GM grant of three copies rolling an affix in an owned group of one stops at "
		      "the first (the plain type reaches no group, so the intake did not cap it)");
		std::erase_if(player.inventory, [](const net::inventory_item& row)
		              { return row.item_id == static_cast<std::uint32_t>(blade_id); });
		return check.ok();
	}

} // namespace hb::server
#endif
