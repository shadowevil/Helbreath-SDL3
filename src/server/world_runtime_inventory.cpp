#include "world_runtime.h"

#include "shared/game/item.h"
#include "shared/game/spell.h"
#include "shared/util/log.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

// The world runtime's inventory: bag moves, equip, item use and effects, bag capacity, grants, wear.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace unix_time = hb::shared::util;

	std::vector<hb::shared::net::inventory_item>::iterator
	world_runtime::find_inventory_item(client_session& session, std::uint64_t guid)
	{
		return std::find_if(session.inventory.begin(), session.inventory.end(),
		                    [guid](const hb::shared::net::inventory_item& item) { return item.guid == guid; });
	}

	void world_runtime::erase_inventory_item(client_session& session, std::uint64_t guid)
	{
		std::erase_if(session.inventory,
		              [guid](const hb::shared::net::inventory_item& item) { return item.guid == guid; });
	}

	void world_runtime::handle_inventory_move(client_session& session,
	                                          const hb::shared::net::inventory_move_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot rearrange the bag - only revive
		}
		// only an item this character actually owns (loaded into the session at entry) may be moved
		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end())
		{
			log::warning("inventory move from character {} for unowned item guid {} (ignored)",
			             session.character_id, request.guid);
			return;
		}
		found->pos_x = request.pos_x;
		found->pos_y = request.pos_y;
		found->pos_z = request.pos_z;
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		write_unit unit = atomic_unit(unit_inventory_move);
		unit.ops.push_back(item_row_update(request.guid, {{"pos_x", static_cast<std::int64_t>(request.pos_x)},
		                                                  {"pos_y", static_cast<std::int64_t>(request.pos_y)},
		                                                  {"pos_z", static_cast<std::int64_t>(request.pos_z)},
		                                                  {"last_updated", now}}));
		enqueue_player_unit(session.character_id, std::move(unit));
	}

	void world_runtime::send_inventory_snapshot(client_session& session)
	{
		// Until the packet carries more (HB-0282), rows past the wire's bound are not sent: say so, once per count.
		const std::size_t rows = session.inventory.size();
		const std::size_t dropped =
			rows > hb::shared::net::max_inventory_items ? rows - hb::shared::net::max_inventory_items : 0;
		if (dropped != 0 && dropped != session.snapshot_rows_dropped)
		{
			log::error("inventory: character {} holds {} item row(s) and the snapshot carries {} - {} row(s) the "
			           "client cannot see",
			           session.character_id, rows, hb::shared::net::max_inventory_items, dropped);
		}
		session.snapshot_rows_dropped = dropped;
		hb::shared::net::inventory_update snapshot;
		snapshot.items = session.inventory;
		session.conn.queue_message(snapshot.serialize());
	}

	std::vector<hb::shared::net::worn_item> world_runtime::build_worn(const client_session& session) const
	{
		std::vector<hb::shared::net::worn_item> worn;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_equipped)
			{
				continue;
			}
			// display_id and slot are definitional, resolved from the item definition for the observers' overlay.
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def == nullptr)
			{
				continue;
			}
			hb::shared::net::worn_item piece;
			piece.display_id = static_cast<std::uint16_t>(def->display_id);
			piece.equip_position = static_cast<std::uint8_t>(def->equip_position);
			worn.push_back(piece);
		}
		return worn;
	}

	void world_runtime::handle_equip(client_session& session, const hb::shared::net::equip_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot change equipment - only revive
		}
		namespace game = hb::shared::game;
		// the worn SLOT is definitional (no longer on the slimmed inventory_item); resolve it from the item def
		const auto equip_slot_of = [&](const hb::shared::net::inventory_item& item) -> std::uint8_t
		{
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			return def != nullptr ? static_cast<std::uint8_t>(def->equip_position)
			                      : static_cast<std::uint8_t>(game::equip_position::none);
		};

		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end())
		{
			log::warning("equip from character {} for unowned item guid {} (ignored)", session.character_id,
			             request.guid);
			return;
		}
		const std::uint8_t slot = equip_slot_of(*found);
		if (slot == static_cast<std::uint8_t>(game::equip_position::none))
		{
			log::warning("equip: character {} item guid {} has no equip slot (ignored)", session.character_id,
			             request.guid);
			return;
		}
		if (found->location == location_equipped)
		{
			return; // already worn
		}
		// Sex gate (e.g. the female-only Skirt): the client blocks it too; this is the authority backstop.
		if (const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		    def != nullptr && !game::sex_can_wear(def->sex_restriction, session.entity.look().sex))
		{
			log::warning("equip: character {} cannot wear sex-restricted item guid {} (restriction {}, sex {})",
			             session.character_id, request.guid, def->sex_restriction,
			             static_cast<int>(session.entity.look().sex));
			return;
		}
		// Broken gate (plans/completed/shop-dialog.md): unusable until repaired; the authority backstop.
		if (found->max_durability > 0 && found->current_durability == 0)
		{
			send_action_notice(session, hb::shared::net::notice_code::item_broken);
			log::info("equip: character {} tried to equip broken item guid {} (rejected)", session.character_id,
			          request.guid);
			return;
		}

		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		// The equip and whatever it displaced land together.
		write_unit unit = atomic_unit(unit_equip);
		// A displaced piece flips location only, keeping its preserved bag coords (rewriting them dumped it top-left).
		const auto return_to_bag = [&](hb::shared::net::inventory_item& item)
		{
			item.location = location_inventory;
			unit.ops.push_back(item_row_update(
				item.guid, {{"location", static_cast<std::int64_t>(location_inventory)}, {"last_updated", now}}));
		};

		// Free the destination slot; a two-hand weapon and either hand are mutually exclusive.
		for (hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.guid == found->guid || item.location != location_equipped)
			{
				continue;
			}
			const std::uint8_t occupied = equip_slot_of(item);
			const bool same_slot = occupied == slot;
			const bool two_hand_clash = (slot == equip_two_hand &&
			                             (occupied == equip_left_hand || occupied == equip_right_hand)) ||
			                            ((slot == equip_left_hand || slot == equip_right_hand) &&
			                             occupied == equip_two_hand);
			if (same_slot || two_hand_clash)
			{
				return_to_bag(item);
			}
		}

		found->location = location_equipped;
		unit.ops.push_back(item_row_update(
			request.guid, {{"location", static_cast<std::int64_t>(location_equipped)}, {"last_updated", now}}));
		enqueue_player_unit(session.character_id, std::move(unit));
		log::info("inventory: character {} equipped item guid {} to slot {}", session.character_id, request.guid,
		          static_cast<int>(slot));
		send_inventory_snapshot(session);
		broadcast_equipment_change(session); // observers re-skin the now-armed player
	}

	void world_runtime::handle_unequip(client_session& session, const hb::shared::net::unequip_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot change equipment - only revive
		}
		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end() || found->location != location_equipped)
		{
			log::warning("unequip from character {} for item guid {} that is not equipped (ignored)",
			             session.character_id, request.guid);
			return;
		}
		// Flip location only: the bag coords survived the equip, so the item returns to the slot it left.
		found->location = location_inventory;
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		write_unit unit = atomic_unit(unit_equip);
		unit.ops.push_back(item_row_update(
			request.guid, {{"location", static_cast<std::int64_t>(location_inventory)}, {"last_updated", now}}));
		enqueue_player_unit(session.character_id, std::move(unit));
		log::info("inventory: character {} unequipped item guid {}", session.character_id, request.guid);
		send_inventory_snapshot(session);
		broadcast_equipment_change(session); // observers drop the piece from the player's overlay
	}

	void world_runtime::handle_use_item(client_session& session, const hb::shared::net::use_item_request& request,
	                                    double now)
	{
		if (session.dead)
		{
			return; // a dead player cannot drink/use items - only revive
		}
		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end())
		{
			log::warning("use from character {} for unowned item guid {} (ignored)", session.character_id,
			             request.guid);
			return;
		}
		const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		if (def == nullptr || def->effect_type != trigger_on_use || def->effect_id == item_effect_none)
		{
			// not a usable item (no on_use effect): the client should not have offered "use". Ignore silently.
			return;
		}
		// Broken gate, for a future destructible usable item (consumables are indestructible today).
		if (found->max_durability > 0 && found->current_durability == 0)
		{
			send_action_notice(session, hb::shared::net::notice_code::item_broken);
			return;
		}

		// Per-effect cooldown, shared by every item running it, on the in-memory millisecond wall clock (not `now`).
		const unix_time::unix_millis now_ms = unix_time::now_unix_millis();
		const effect_definition* eff = m_items.effect_of(def->effect_id);
		const int cooldown_ms = eff != nullptr ? eff->cooldown_ms : 0;
		unix_time::unix_millis& ready_at = session.effect_cooldown_until_ms[def->effect_id];
		if (now_ms < ready_at)
		{
			send_action_notice(session, hb::shared::net::notice_code::on_cooldown);
			return;
		}

		// run the effect, arm the cooldown, then consume one usage of the unit and re-send the inventory
		apply_item_effect(session, *def, now);
		ready_at = now_ms + std::chrono::milliseconds(cooldown_ms);
		consume_item_usage(session, *found, *def, std::chrono::floor<std::chrono::seconds>(now_ms));
		send_inventory_snapshot(session);
		log::info("inventory: character {} used item guid {} (effect {})", session.character_id, request.guid,
		          def->effect_id);
	}

	void world_runtime::apply_item_effect(client_session& session, const item_definition& def, double now)
	{
		namespace game = hb::shared::game;
		switch (static_cast<game::item_effect>(def.effect_id))
		{
		case game::item_effect::heal:
			apply_heal_item_effect(session, def, now);
			break;
		case game::item_effect::satiate_hunger:
			apply_satiate_item_effect(session, def);
			break;
		case game::item_effect::none:
		default:
			break;
		}
	}

	void world_runtime::apply_heal_item_effect(client_session& session, const item_definition& def, double now)
	{
		// Heals through the one health path; a roll at full HP still spends the potion (authentic). The log names
		// what landed, not the roll, so a potion at full HP reads as healing 0 (HB-0136).
		const int amount = m_roll.range(def.effect_value1, def.effect_value2);
		const int hp_before = session.current_hp;
		apply_health_delta(session, amount, health_source{}, nullptr, now);
		log::info("effect: character {} healed {} of {} rolled -> hp {}/{}", session.character_id,
		          session.current_hp - hp_before, amount, session.current_hp, session.max_hp);
	}

	void world_runtime::apply_satiate_item_effect(client_session& session, const item_definition& def)
	{
		// A roll as a percent of max hunger; eating at full still spends the food.
		const int percent = m_roll.range(def.effect_value1, def.effect_value2);
		const int gain = std::max(0, static_cast<int>(session.max_hunger * percent / hunger_percent_divisor));
		session.hunger = std::min(session.max_hunger, session.hunger + gain);
		send_player_vitals(session);
		log::info("effect: character {} ate for +{}% ({}) -> hunger {}/{}", session.character_id, percent, gain,
		          session.hunger, session.max_hunger);
	}

	void world_runtime::send_player_vitals(client_session& session)
	{
		hb::shared::net::vitals_update vitals;
		vitals.mp = session.current_mp;
		vitals.max_mp = session.max_mp;
		vitals.sp = session.current_sp;
		vitals.max_sp = session.max_sp;
		vitals.hunger = session.hunger;
		vitals.max_hunger = session.max_hunger;
		session.conn.queue_message(vitals.serialize());
	}

	void world_runtime::consume_item_usage(client_session& session, hb::shared::net::inventory_item& item,
	                                       const item_definition& def, unix_time::unix_seconds now)
	{
		// Count this use against max_usage (<= 0 spends the unit each use) from the session, no read on the tick
		// (db_off_tick 3c); the count does not survive drop/pickup yet, harmless while consumables are max_usage 1.
		const std::uint64_t guid = item.guid; // copied first: the erase below invalidates `item`
		const int usage_count = session.item_usage_counts[guid] + 1;
		const bool unit_spent = def.max_usage <= 0 || usage_count >= def.max_usage;
		write_unit unit = atomic_unit(unit_item_use);
		if (!unit_spent)
		{
			session.item_usage_counts[guid] = usage_count;
			unit.ops.push_back(item_row_update(guid, {{"usage_count", static_cast<std::int64_t>(usage_count)},
			                                          {"last_updated", unix_time::to_db(now)}}));
		}
		else if (item.quantity > 1)
		{
			item.quantity = static_cast<std::uint32_t>(item.quantity - 1);
			session.item_usage_counts.erase(guid);
			unit.ops.push_back(item_row_update(guid, {{"quantity", static_cast<std::int64_t>(item.quantity)},
			                                          {"usage_count", std::int64_t{0}},
			                                          {"last_updated", unix_time::to_db(now)}}));
		}
		else
		{
			session.item_usage_counts.erase(guid);
			unit.ops.push_back(item_row_remove(guid));
			erase_inventory_item(session, guid);
		}
		enqueue_player_unit(session.character_id, std::move(unit));
	}

	int world_runtime::bag_item_count(const client_session& session)
	{
		int count = 0;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location == location_inventory)
			{
				++count;
			}
		}
		return count;
	}

	int world_runtime::stack_cap(const item_definition& def)
	{
		if (def.max_stack < 0)
		{
			return unlimited_stack_cap;
		}
		return std::max(1, def.max_stack);
	}

	int world_runtime::row_slots(const item_definition* def, int quantity)
	{
		using hb::shared::game::item_type;
		if (def == nullptr)
		{
			return 1; // unknown: counted as a normal item (conservative)
		}
		if (static_cast<item_type>(def->item_type) == item_type::currency)
		{
			return 0;
		}
		const std::int64_t cap = stack_cap(*def);
		return std::max(1, static_cast<int>((static_cast<std::int64_t>(quantity) + cap - 1) / cap));
	}

	int world_runtime::bag_slots_used(const client_session& session) const
	{
		int slots = 0;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_inventory && item.location != location_equipped)
			{
				continue;
			}
			slots += row_slots(m_items.definition_of(static_cast<int>(item.item_id)), static_cast<int>(item.quantity));
		}
		return slots;
	}

	bool world_runtime::bag_tops_up_at(int slots_used, int slot_limit)
	{
		static_cast<void>(slots_used);
		static_cast<void>(slot_limit);
		return true;
	}

	world_runtime::bag_intake world_runtime::bag_intake_of(const client_session& session,
	                                                       const item_definition& def, int quantity) const
	{
		using hb::shared::game::item_type;
		bag_intake intake;
		if (quantity <= 0)
		{
			return intake;
		}
		const int slots_used = bag_slots_used(session);
		const bool is_currency = static_cast<item_type>(def.item_type) == item_type::currency;
		const std::int64_t cap = stack_cap(def);
		const int free_slots = std::max(0, m_ground.inventory_item_max - slots_used);
		if (cap <= 1)
		{
			// Not stacking: one slot per unit, as many as there are free slots.
			intake.slots_wanted = quantity;
			intake.slots = std::min(quantity, free_slots);
			intake.accepted = intake.slots;
			return intake;
		}
		// A stacking item is ONE bag stack per item id (user, 2026-10-06, HB-0376): the stack held takes what it has
		// room for and nothing spills into a second; with none held, one new stack of at most max_stack.
		if (const hb::shared::net::inventory_item* held = bag_stack_of(session, def.id))
		{
			// A row at or over its max (legacy data) has no room; gold's room runs to the unlimited cap, never a slot.
			const std::int64_t room = (is_currency || bag_tops_up_at(slots_used, m_ground.inventory_item_max))
			                              ? std::max<std::int64_t>(0, cap - static_cast<std::int64_t>(held->quantity))
			                              : 0;
			intake.topped_up = static_cast<int>(std::min<std::int64_t>(quantity, room));
			intake.accepted = intake.topped_up; // gold past the cap does not fit: a sale refuses it, nothing is lost
			return intake;
		}
		if (is_currency)
		{
			intake.accepted = static_cast<int>(std::min<std::int64_t>(quantity, cap)); // gold takes no slot
			return intake;
		}
		intake.slots_wanted = 1;
		intake.slots = std::min(1, free_slots);
		intake.accepted = intake.slots > 0 ? static_cast<int>(std::min<std::int64_t>(quantity, cap)) : 0;
		return intake;
	}

	const hb::shared::net::inventory_item* world_runtime::bag_stack_of(const client_session& session, int item_id)
	{
		for (const hb::shared::net::inventory_item& owned : session.inventory)
		{
			if (owned.location == location_inventory && static_cast<int>(owned.item_id) == item_id)
			{
				return &owned;
			}
		}
		return nullptr;
	}

	world_runtime::self_grant_need world_runtime::self_grant_need_of(const client_session& session,
	                                                                 const spell_definition& spell) const
	{
		namespace game = hb::shared::game;
		std::map<int, int> quantity_by_item;
		std::vector<std::vector<const spell_outcome_def*>> groups;
		std::map<int, std::size_t> group_index; // roll_group -> its slot in `groups`
		for (const spell_outcome_def& outcome : spell.outcomes)
		{
			if (outcome.kind != static_cast<int>(game::outcome_kind::create_item) ||
			    outcome.target != static_cast<int>(game::outcome_target::caster) ||
			    m_items.definition_of(outcome.item_id) == nullptr)
			{
				continue; // not a grant to the caster, or an unknown definition, which grants nothing
			}
			if (outcome.roll_group == 0)
			{
				quantity_by_item[outcome.item_id] += outcome.quantity;
				continue;
			}
			const auto [slot, added] = group_index.try_emplace(outcome.roll_group, groups.size());
			if (added)
			{
				groups.emplace_back();
			}
			groups[slot->second].push_back(&outcome);
		}
		// What `quantity` more of an item does beside what the cast already grants of it.
		const auto intake_with = [this, &session, &quantity_by_item](const spell_outcome_def& member)
		{
			const auto base = quantity_by_item.find(member.item_id);
			const int total = member.quantity + (base != quantity_by_item.end() ? base->second : 0);
			return std::pair{bag_intake_of(session, *m_items.definition_of(member.item_id), total), total};
		};
		// A roll group counts as its worst member: one that does not fit whole, else the one wanting most slots.
		for (const std::vector<const spell_outcome_def*>& members : groups)
		{
			const spell_outcome_def* worst = nullptr;
			bool worst_fits = true;
			int worst_slots = 0;
			for (const spell_outcome_def* member : members)
			{
				const auto [intake, total] = intake_with(*member);
				const bool fits = intake.accepted >= total;
				const bool worse = worst == nullptr || (worst_fits && !fits) ||
				                   (worst_fits == fits && intake.slots_wanted > worst_slots);
				if (worse)
				{
					worst = member;
					worst_fits = fits;
					worst_slots = intake.slots_wanted;
				}
			}
			quantity_by_item[worst->item_id] += worst->quantity;
		}
		self_grant_need need;
		for (const auto& [item_id, quantity] : quantity_by_item)
		{
			const bag_intake intake = bag_intake_of(session, *m_items.definition_of(item_id), quantity);
			need.slots_wanted += intake.slots_wanted;
			need.fits_whole = need.fits_whole && intake.accepted >= quantity;
		}
		return need;
	}

	void world_runtime::log_bags_over_limit() const
	{
		int over = 0;
		for (const client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue;
			}
			const int slots_used = bag_slots_used(session);
			if (slots_used > m_ground.inventory_item_max)
			{
				++over;
				log::warning("config: '{}' (character {}) holds {} slot(s), over the bag limit {} - it keeps "
				             "everything and takes no new slot until back under",
				             session.name, session.character_id, slots_used, m_ground.inventory_item_max);
			}
		}
		log::info("config: bag limit lowered to {} slot(s): {} entered character(s) over it",
		          m_ground.inventory_item_max, over);
	}

	world_runtime::bag_slot world_runtime::next_bag_slot(const client_session& session)
	{
		// The fan: successive pickups walk a grid centred on the panel, one step per row (visible icon), and
		// start over when the grid is full so a new row always lands on the chest.
		const int slot_index = bag_item_count(session) % (pickup_fan_columns * pickup_fan_rows);
		bag_slot slot;
		slot.x = inventory_center_x +
		         ((slot_index % pickup_fan_columns) - pickup_fan_columns / 2) * pickup_fan_step;
		slot.y = inventory_center_y + ((slot_index / pickup_fan_columns) - pickup_fan_rows / 2) * pickup_fan_step;
		// On top of everything already in the bag.
		for (const hb::shared::net::inventory_item& owned : session.inventory)
		{
			if (owned.location == location_inventory)
			{
				slot.z = std::max(slot.z, static_cast<int>(owned.pos_z) + 1);
			}
		}
		slot.z = std::min(slot.z, inventory_pos_z_max);
		return slot;
	}

	int world_runtime::grant_item(client_session& session, const item_definition& def, int quantity,
	                              int durability, row_id_sequence& guids, unix_time::unix_seconds stamp,
	                              write_unit& unit)
	{
		namespace game = hb::shared::game;
		if (quantity <= 0)
		{
			return 0;
		}
		const std::int64_t now = unix_time::to_db(stamp); // row stamp, whole Unix seconds
		const int cap = stack_cap(def);

		// A stacking item is one bag stack per item id (HB-0376): the stack held takes what it has room for and
		// nothing more is minted; a pickup comes through here too.
		if (cap > 1)
		{
			const auto held = std::find_if(session.inventory.begin(), session.inventory.end(),
			                               [&def](const hb::shared::net::inventory_item& owned)
			                               {
				                               return owned.location == location_inventory &&
				                                      static_cast<int>(owned.item_id) == def.id;
			                               });
			if (held != session.inventory.end())
			{
				const int room = std::max(0, cap - static_cast<int>(held->quantity));
				const int add = std::min(room, quantity);
				if (add > 0)
				{
					held->quantity = static_cast<std::uint32_t>(static_cast<int>(held->quantity) + add);
					unit.ops.push_back(item_row_update(
						held->guid, {{"quantity", static_cast<std::int64_t>(held->quantity)}, {"last_updated", now}}));
				}
				return add;
			}
		}

		// Mint: one stack of at most max_stack for a stacking item, one row per unit otherwise; fanned.
		const int rows = cap > 1 ? 1 : quantity;
		int remaining = quantity;
		for (int row = 0; row < rows && remaining > 0; ++row)
		{
			const int mint_quantity = std::min(remaining, cap);
			// Asked per iteration, not hoisted: each mint advances the bag count, or a batch would share one pixel.
			const bag_slot slot = next_bag_slot(session);
			// Numbered here, never by MySQL (user Q5): the guid is on the wire before the row lands.
			const std::int64_t new_guid = guids.take();
			unit.ops.push_back(item_row_insert(
				new_guid,
				{{"account_id", session.account_id},
				 {"character_id", session.character_id},
				 {"item_id", static_cast<std::int64_t>(def.id)},
				 {"quantity", static_cast<std::int64_t>(mint_quantity)},
				 {"location", static_cast<std::int64_t>(game::item_location::inventory)},
				 {"pos_x", static_cast<std::int64_t>(slot.x)},
				 {"pos_y", static_cast<std::int64_t>(slot.y)},
				 {"pos_z", static_cast<std::int64_t>(slot.z)},
				 {"current_durability", static_cast<std::int64_t>(std::clamp(durability, 0, def.max_durability))},
				 {"obtained_when", now},
				 {"last_updated", now}}));
			hb::shared::net::inventory_item bag_item;
			bag_item.guid = static_cast<std::uint64_t>(new_guid);
			bag_item.item_id = static_cast<std::uint32_t>(def.id);
			bag_item.quantity = static_cast<std::uint32_t>(mint_quantity);
			bag_item.location = location_inventory;
			bag_item.pos_x = static_cast<std::int16_t>(slot.x);
			bag_item.pos_y = static_cast<std::int16_t>(slot.y);
			bag_item.pos_z = static_cast<std::uint8_t>(slot.z);
			bag_item.current_durability =
				static_cast<std::uint16_t>(std::clamp(durability, 0, def.max_durability));
			bag_item.max_durability = static_cast<std::uint16_t>(def.max_durability);
			session.inventory.push_back(bag_item);
			remaining -= mint_quantity;
		}
		return quantity - remaining;
	}

	// --- durability wear (.claude/design/plans/completed/shop-dialog.md, phase 2a) ---

	void world_runtime::apply_weapon_wear(client_session& session)
	{
		namespace game = hb::shared::game;
		for (hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_equipped)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def != nullptr && def->item_type == static_cast<int>(game::item_type::weapon))
			{
				wear_item(session, item, m_combat.weapon_wear_per_hit);
				return; // one equipped weapon at most
			}
		}
	}

	void world_runtime::apply_armor_wear(client_session& session)
	{
		namespace game = hb::shared::game;
		// Wear one random destructible armour/clothing piece, so a full set spreads the damage.
		std::vector<hb::shared::net::inventory_item*> candidates;
		for (hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_equipped || item.max_durability == 0 || item.current_durability == 0)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def != nullptr && (def->item_type == static_cast<int>(game::item_type::armor) ||
			                       def->item_type == static_cast<int>(game::item_type::clothing)))
			{
				candidates.push_back(&item);
			}
		}
		if (candidates.empty())
		{
			return;
		}
		const std::size_t pick =
			static_cast<std::size_t>(m_roll.range(0, static_cast<int>(candidates.size()) - 1));
		wear_item(session, *candidates[pick], m_combat.armor_wear_per_hit);
	}

	void world_runtime::wear_item(client_session& session, hb::shared::net::inventory_item& item, int amount)
	{
		if (item.max_durability == 0 || item.current_durability == 0 || amount <= 0)
		{
			return; // indestructible, or already broken (a broken item is never worn, but stay safe)
		}
		const int worn_to = std::max(0, static_cast<int>(item.current_durability) - amount);
		item.current_durability = static_cast<std::uint16_t>(worn_to);
		if (worn_to > 0)
		{
			// A dirty-item snapshot, not a write per hit (db_off_tick 3a): flushed on its timer, a save or logout.
			session.worn_item_guids.insert(item.guid);
			// stream the new durability so the client's tooltip / repair displays stay live
			send_inventory_snapshot(session);
			return;
		}
		// Broken: auto-unequipped, unusable until repaired (the gates refuse 0 durability); the bag spot stays.
		// Queued at once, both columns in one statement, so a crash never restores a broken piece as worn.
		item.location = location_inventory;
		session.worn_item_guids.erase(item.guid);
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		write_unit unit = atomic_unit(unit_durability);
		unit.ops.push_back(item_row_update(item.guid, {{"current_durability", std::int64_t{0}},
		                                               {"location", static_cast<std::int64_t>(location_inventory)},
		                                               {"last_updated", now}}));
		enqueue_player_unit(session.character_id, std::move(unit));
		send_action_notice(session, hb::shared::net::notice_code::item_broken);
		send_inventory_snapshot(session);
		broadcast_equipment_change(session); // observers drop the broken piece from the player's overlay
		log::info("durability: character {} item guid {} BROKE (auto-unequipped)", session.character_id,
		          item.guid);
	}
} // namespace hb::server
