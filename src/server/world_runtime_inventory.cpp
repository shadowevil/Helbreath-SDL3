#include "world_runtime.h"

#include "shared/game/item.h"
#include "shared/game/spell.h"
#include "shared/util/log.h"

#include <algorithm>
#include <limits>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <string>
#include <utility>
#include <vector>

// The world runtime's inventory: bag moves, equip, item use and effects, bag capacity, grants, wear.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace unix_time = hb::shared::util;

	std::vector<hb::shared::net::inventory_item>::iterator
	world_runtime::find_inventory_item(client_session& session, std::uint64_t row_id)
	{
		return std::find_if(session.inventory.begin(), session.inventory.end(),
		                    [row_id](const hb::shared::net::inventory_item& item) { return item.id == row_id; });
	}

	void world_runtime::enlist_inventory_item(client_session& session, const hb::shared::net::inventory_item& item,
	                                          item_origin origin)
	{
		session.inventory.push_back(item);
		on_item_arrived(session, session.inventory.back(), origin);
	}

	void world_runtime::erase_inventory_item(client_session& session, std::uint64_t row_id, item_departure cause)
	{
		const auto found = find_inventory_item(session, row_id);
		if (found == session.inventory.end())
		{
			return;
		}
		// Worn as it goes (a dropped or used-up piece): taken off first, so every unequip passes the funnel.
		if (found->location == location_equipped)
		{
			unequip_item(session, *found, unequip_cause::removed);
		}
		on_item_departing(session, *found, cause);
		session.item_affixes.erase(row_id); // HB-0840: a carrier that keeps the copy read its roll before this
		session.inventory.erase(found);
	}

	void world_runtime::unload_inventory(client_session& session)
	{
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			on_item_departing(session, item, item_departure::unloaded);
		}
		session.inventory.clear();
		session.item_affixes.clear();
	}

	void world_runtime::unequip_item(client_session& session, hb::shared::net::inventory_item& item,
	                                 unequip_cause cause)
	{
		item.location = location_inventory;
		item.worn_slot = 0;
		session.pet_stale = true; // a pendant coming off takes its pet with it (settle_pets)
		session.grants_stale = true; // a granting item coming off takes its spell with it (settle_spell_grants)
		invalidate_combat_profile(session); // HB-0770: its defense, block and effects come off
		session.special_items_stale = true; // HB-0857 / HB-0863: its ability and Blood cut come off (settle_special_items)
		if (item.id == session.ability_item_row_id)
		{
			session.ability_item_came_off = true; // HB-0868: an active window ends at the settle, even if worn again
		}
		session.pet_summoned = true;
		on_item_unequipped(session, item, cause);
		// HB-0840 E.6: a Critical affix coming off clamps the pool on the same poll (settle_critical_strikes). A
		// displacement clamps at the end of the equip instead, so a swap between two Critical weapons keeps the count;
		// the world entry clamps once the bag is loaded.
		if (cause != unequip_cause::displaced && cause != unequip_cause::load_fixup)
		{
			session.critical_strikes_stale = true;
		}
	}

	void world_runtime::handle_inventory_move(client_session& session,
	                                          const hb::shared::net::inventory_move_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot rearrange the bag - only revive
		}
		// only an item this character actually owns (loaded into the session at entry) may be moved
		const auto found = find_inventory_item(session, request.row_id);
		if (found == session.inventory.end())
		{
			log::warning("inventory move from character {} for unowned item row {} (ignored)",
			             session.character_id, request.row_id);
			return;
		}
		found->pos_x = request.pos_x;
		found->pos_y = request.pos_y;
		found->pos_z = request.pos_z;
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		write_unit unit = atomic_unit(unit_inventory_move);
		unit.ops.push_back(item_row_update(request.row_id, {{"pos_x", static_cast<std::int64_t>(request.pos_x)},
		                                                  {"pos_y", static_cast<std::int64_t>(request.pos_y)},
		                                                  {"pos_z", static_cast<std::int64_t>(request.pos_z)},
		                                                  {"last_updated", now}}));
		enqueue_player_unit(session.character_id, std::move(unit));
	}

	void world_runtime::send_inventory_snapshot(client_session& session)
	{
		ledger_touch_bag(session); // HB-0887: whatever changed the bag, the settle checks its stacks this pass
		hb::shared::net::inventory_update snapshot;
		constexpr int u16_max = std::numeric_limits<std::uint16_t>::max();
		snapshot.slot_limit = static_cast<std::uint16_t>(std::clamp(m_ground.inventory_max, 0, u16_max));
		snapshot.slots_used = static_cast<std::uint16_t>(std::clamp(bag_slots_used(session), 0, u16_max));
		snapshot.items = session.inventory;
		// Past the wire's bound nothing is sent (HB-0282): the client keeps its last view, logged once per count.
		if (!snapshot.fits())
		{
			const std::size_t rows = session.inventory.size();
			if (rows != session.snapshot_rows_refused)
			{
				log::error("inventory: character {} holds {} item row(s), past the snapshot's bound of {} - not sent",
				           session.character_id, rows, hb::shared::net::max_inventory_items);
			}
			session.snapshot_rows_refused = rows;
			return;
		}
		session.snapshot_rows_refused = 0;
		session.conn.queue_message(snapshot.serialize());
		send_shop_sell_offers(session); // HB-0588: the open shop's offers follow every bag change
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
			// display_id is definitional; the slot is the one the piece occupies (a ring's finger), for the overlay.
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def == nullptr)
			{
				continue;
			}
			hb::shared::net::worn_item piece;
			piece.display_id = static_cast<std::uint16_t>(def->display_id);
			// HB-0597 / HB-0840: a dyed copy's colour wins, then its affix's tint, then the item type's own
			piece.color_id = static_cast<std::uint16_t>(copy_tint(*def, item.color_id, item.affix.affix_id, true));
			piece.equip_position =
				item.worn_slot != 0 ? item.worn_slot : static_cast<std::uint8_t>(def->equip_position);
			worn.push_back(piece);
		}
		return worn;
	}

	std::vector<std::uint8_t> world_runtime::build_worn_glow(const client_session& session) const
	{
		std::vector<std::uint8_t> glow;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_equipped)
			{
				continue;
			}
			// build_worn's filter exactly, so the n-th glow is the n-th worn piece's
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def == nullptr)
			{
				continue;
			}
			glow.push_back(static_cast<std::uint8_t>(def->glow));
		}
		return glow;
	}

	void world_runtime::handle_equip(client_session& session, const hb::shared::net::equip_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot change equipment - only revive
		}
		interrupt_gathering(session); // equipping anything ends a herb pick (HB-0815)
		namespace game = hb::shared::game;
		// the item's equip_position (14 for any ring); the slot it ends up in is resolve_equip_target's
		const auto equip_slot_of = [&](const hb::shared::net::inventory_item& item) -> std::uint8_t
		{
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			return def != nullptr ? static_cast<std::uint8_t>(def->equip_position)
			                      : static_cast<std::uint8_t>(game::equip_position::none);
		};
		// the slot a WORN piece occupies: its recorded slot, else (a row from before worn_slot) its definition's
		const auto worn_slot_of = [&](const hb::shared::net::inventory_item& item) -> game::equip_position
		{
			return static_cast<game::equip_position>(item.worn_slot != 0 ? item.worn_slot : equip_slot_of(item));
		};

		const auto found = find_inventory_item(session, request.row_id);
		if (found == session.inventory.end())
		{
			log::warning("equip from character {} for unowned item row {} (ignored)", session.character_id,
			             request.row_id);
			return;
		}
		const std::uint8_t slot = equip_slot_of(*found);
		if (slot == static_cast<std::uint8_t>(game::equip_position::none))
		{
			log::warning("equip: character {} item row {} has no equip slot (ignored)", session.character_id,
			             request.row_id);
			return;
		}
		const game::equip_position target =
			resolve_equip_target(session, *found, static_cast<game::equip_position>(slot), request.target_slot);
		if (target == game::equip_position::none)
		{
			log::warning("equip: character {} item row {} cannot go in slot {} (rejected)", session.character_id,
			             request.row_id, static_cast<int>(request.target_slot));
			send_inventory_snapshot(session);
			return;
		}
		if (found->location == location_equipped && worn_slot_of(*found) == target)
		{
			return; // already worn there
		}
		// Sex gate (e.g. the female-only Skirt): the client blocks it too; this is the authority backstop.
		if (const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		    def != nullptr && !game::sex_can_wear(def->sex_restriction, session.entity.look().sex))
		{
			log::warning("equip: character {} cannot wear sex-restricted item row {} (restriction {}, sex {})",
			             session.character_id, request.row_id, def->sex_restriction,
			             static_cast<int>(session.entity.look().sex));
			return;
		}
		// Faction gate (HB-0463): another faction's piece is refused and the bag re-sent so the client puts it back.
		// GM mode skips it (HB-0492); a piece worn when GM mode ends stays on until removed.
		if (const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		    def != nullptr && !session.gm_mode && !item_serves_faction(session, *def))
		{
			log::info("equip: character {} cannot wear item row {} locked to faction {} (rejected)",
			          session.character_id, request.row_id, def->faction_restriction);
			send_action_notice(session, hb::shared::net::notice_code::item_wrong_faction);
			send_inventory_snapshot(session);
			return;
		}
		// Wear limit (HB-0502): past unique_equipped_limit of this item is refused, the bag re-sent.
		if (const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		    def != nullptr && !item_may_wear_another(session, *def))
		{
			send_action_notice(session, hb::shared::net::notice_code::item_equip_limit);
			send_inventory_snapshot(session);
			return;
		}
		// HB-0857 E.2: one special-ability item worn at a time, GM mode included; a piece this equip displaces does not
		// count. The notice names the ability item already worn.
		if (const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		    def != nullptr && !item_may_wear_ability(session, *def, found->id, target, def->item_sub_type))
		{
			const std::optional<worn_ability> worn = worn_ability_of(session);
			send_action_notice(session, hb::shared::net::notice_code::special_item_equip_limit,
			                   worn.has_value() ? worn->item->item_id : 0);
			send_inventory_snapshot(session);
			return;
		}
		// Broken gate (plans/completed/shop-dialog.md): unusable until repaired; the authority backstop.
		if (found->max_durability > 0 && found->current_durability == 0)
		{
			send_action_notice(session, hb::shared::net::notice_code::item_broken);
			log::info("equip: character {} tried to equip broken item row {} (rejected)", session.character_id,
			          request.row_id);
			return;
		}
		// Requirement gate (HB-0775): the client pre-checks with the same shared rule; this is the authority.
		if (const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		    def != nullptr && refuse_unmet_requirements(session, *def))
		{
			return;
		}
		// item_before_equip (HB-0395): a cancel refuses it, and the bag is sent again so the client puts it back.
		bool cancel = false;
		static_cast<void>(fire_hook<scripts::hook_item_before_equip>(
			held_item{.holder = session, .key = script_key_of(*found)},
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_item_before_equip{.context = context,
				                                       .player_id = session.entity.id(),
				                                       .item_key = script_key_of(*found),
				                                       .item_type_id = static_cast<int>(found->item_id),
				                                       .cancel = cancel};
			}));
		if (cancel)
		{
			send_inventory_snapshot(session);
			return;
		}

		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		// The equip and whatever it displaced land together.
		write_unit unit = atomic_unit(unit_equip);
		// A displaced piece flips location only, keeping its preserved bag coords (rewriting them dumped it top-left).
		const auto return_to_bag = [&](hb::shared::net::inventory_item& item)
		{
			unequip_item(session, item, unequip_cause::displaced);
			unit.ops.push_back(item_row_update(item.id, {{"location", static_cast<std::int64_t>(location_inventory)},
			                                               {"worn_slot", std::int64_t{0}},
			                                               {"last_updated", now}}));
		};

		// Free the destination slot; a both-hands piece clears the hands, a full_body the armor and clothing, and a
		// robe the pants piece (or pants the robe).
		const auto sub_type_of = [this](const hb::shared::net::inventory_item& item)
		{
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			return def != nullptr ? def->item_sub_type : static_cast<int>(game::item_sub_type::none);
		};
		const int equipping_sub_type = sub_type_of(*found);
		for (hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.id == found->id || item.location != location_equipped)
			{
				continue;
			}
			if (game::worn_pieces_clash(target, equipping_sub_type, worn_slot_of(item), sub_type_of(item)))
			{
				return_to_bag(item);
			}
		}

		found->location = location_equipped;
		found->worn_slot = static_cast<std::uint8_t>(target);
		unit.ops.push_back(item_row_update(request.row_id, {{"location", static_cast<std::int64_t>(location_equipped)},
		                                                  {"worn_slot", static_cast<std::int64_t>(target)},
		                                                  {"last_updated", now}}));
		// Soulbound on equip (HB-0502): the first wear binds this instance, in the same unit, GM mode included. The bind
		// is permanent: nothing writes is_soulbound = 0 except the GM unbind command (HB-0505), which clears it here.
		if (const item_definition* worn_def = m_items.definition_of(static_cast<int>(found->item_id));
		    worn_def != nullptr && found->is_soulbound == 0 &&
		    worn_def->bind_type == static_cast<int>(hb::shared::game::item_bind::soulbound_on_equip))
		{
			found->is_soulbound = 1;
			unit.ops.push_back(item_row_update(request.row_id, {{"is_soulbound", std::int64_t{1}}}));
		}
		enqueue_player_unit(session.character_id, std::move(unit));
		send_inventory_snapshot(session);
		broadcast_equipment_change(session); // observers re-skin the now-armed player
		session.pet_stale = true; // a pendant going on brings out its pet (settle_pets)
		session.grants_stale = true; // a granting item going on grants its spell (settle_spell_grants)
		invalidate_combat_profile(session); // HB-0770: its defense, block and effects go on
		session.special_items_stale = true; // HB-0857 / HB-0863: an ability reads its timer; a Blood cut applies
		session.pet_summoned = true;
		// HB-0840 E.6: equipping grants no strike; a displaced Critical weapon's +N comes off here, after the new
		// piece is on, and the regen clock is never touched.
		clamp_critical_strikes(session);
	}

	void world_runtime::handle_unequip(client_session& session, const hb::shared::net::unequip_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot change equipment - only revive
		}
		interrupt_gathering(session); // and so does unequipping (HB-0815)
		const auto found = find_inventory_item(session, request.row_id);
		if (found == session.inventory.end() || found->location != location_equipped)
		{
			log::warning("unequip from character {} for item row {} that is not equipped (ignored)",
			             session.character_id, request.row_id);
			return;
		}
		// Flip location only: the bag coords survived the equip, so the item returns to the slot it left.
		unequip_item(session, *found, unequip_cause::requested);
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		write_unit unit = atomic_unit(unit_equip);
		unit.ops.push_back(item_row_update(request.row_id, {{"location", static_cast<std::int64_t>(location_inventory)},
		                                                  {"worn_slot", std::int64_t{0}},
		                                                  {"last_updated", now}}));
		enqueue_player_unit(session.character_id, std::move(unit));
		send_inventory_snapshot(session);
		broadcast_equipment_change(session); // observers drop the piece from the player's overlay
	}

	hb::shared::game::requirement_check world_runtime::requirements_unmet_by(const client_session& session,
	                                                                         const item_definition& def) const
	{
		return hb::shared::game::check_requirements(full_stats_of(session), hb::shared::game::requirements_of(def));
	}

	bool world_runtime::refuse_unmet_requirements(client_session& session, const item_definition& def)
	{
		const hb::shared::game::requirement_check check = requirements_unmet_by(session, def);
		if (check.met())
		{
			return false;
		}
		log::info("equip: character {} does not meet item {} requirement {} (needs {}) - rejected",
		          session.character_id, def.id, static_cast<int>(check.unmet), check.required);
		send_action_notice(session, hb::shared::game::equip_notice_of(check.unmet),
		                   static_cast<std::uint32_t>(def.id), static_cast<std::uint16_t>(check.required));
		send_inventory_snapshot(session); // the client puts the item back
		return true;
	}

	void world_runtime::settle_worn_requirements()
	{
		for (client_session& session : m_clients)
		{
			// A corpse keeps the mark until it revives; nothing is taken off a dead player.
			if (!session.requirements_stale || !session.entered || session.dead)
			{
				continue;
			}
			// One item per pass, the full stats asked again after each: taking one off may lower them (a gear bonus)
			// and fail another. Each pass removes a worn item, so the loop ends within the worn count.
			bool shed_any = false;
			bool shed = true;
			while (shed)
			{
				shed = false;
				for (const hb::shared::net::inventory_item& item : session.inventory)
				{
					if (item.location != location_equipped)
					{
						continue;
					}
					const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
					if (def != nullptr && !requirements_unmet_by(session, *def).met())
					{
						unequip_for_requirements(session, item.id); // may erase the row: leave the loop
						shed = true;
						shed_any = true;
						break;
					}
				}
			}
			// Cleared last: the unequips above marked it again, and they are settled.
			session.requirements_stale = false;
			if (shed_any)
			{
				// One bag snapshot and one overlay change for the whole settle, however many came off.
				send_inventory_snapshot(session);
				broadcast_equipment_change(session);
			}
		}
	}

	void world_runtime::unequip_for_requirements(client_session& session, std::uint64_t row_id)
	{
		const auto found = find_inventory_item(session, row_id);
		if (found == session.inventory.end())
		{
			return;
		}
		const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		const std::uint32_t item_id = found->item_id;
		unequip_item(session, *found, unequip_cause::requirements_unmet);
		// Worn rows already count against the bag, so it only lacks room when over its limit (a lowered limit, a
		// grant allowed past it). A bound item never leaves (HB-0502), so it stays in the bag even then.
		const bool bag_full = bag_slots_used(session) > m_ground.inventory_max;
		// HB-0885: a whole item keeps its uiid on the ground; a frozen one stays in the bag
		const bool whole = is_whole_held(session, *found);
		const item_uiid uiid = uiid_of(*found);
		const bool may_drop = bag_full && def != nullptr && item_may_leave(*def, *found) &&
		                      items_may_leave(session, "requirement drop") && !(whole && item_frozen(uiid));
		if (may_drop)
		{
			write_unit unit = atomic_unit(unit_drop);
			item_identity identity;
			if (whole)
			{
				identity.uiid = uiid;
			}
			identity.placed_by = session.character_id; // HB-0887
			const int dropped_units = static_cast<int>(found->quantity);
			const std::uint32_t placed =
				spawn_ground_item(session.map_id, session.entity.tile_x(), session.entity.tile_y(), *def,
				                  static_cast<int>(found->quantity), static_cast<int>(found->current_durability),
				                  session.character_id, unit, found->color_id, item_affix_of(session, found->id),
				                  identity);
			if (placed != 0)
			{
				// HB-0885: a refused drop never left the bag and never reached the ground; memory is put back to say so
				unit.on_refused = drop_undo(session.character_id, placed, bag_copy_of(session, *found));
				if (whole)
				{
					unit.ops.push_back(provenance_handoff(uiid, item_holder::player_items, item_holder::ground_items,
					                                      session.character_id,
					                                      unix_time::to_db(unix_time::now_unix_seconds())));
					watch_handoff(unit, uiid); // after the undo: it runs first, then the verdict reads
				}
				// the row goes in the same unit as the ground item, as a drop's does
				keep_or_remove_owned_stack(session, found, 0, unix_time::now_unix_seconds(), unit,
				                           item_departure::dropped);
				if (!whole)
				{
					ledger_move(unit, bag_of(session.character_id), ground_of(placed), def->id, dropped_units,
					            ledger_move_kind::drop);
				}
				enqueue_player_unit(session.character_id, std::move(unit));
				send_action_notice(session, hb::shared::net::notice_code::item_unequipped_requirements, item_id);
				log::info("requirements: character {} item row {} unequipped, bag full - dropped as instance {}",
				          session.character_id, row_id, placed);
				return;
			}
			// a full tile: it stays in the bag, over the limit, rather than being lost
		}
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		write_unit unit = atomic_unit(unit_equip);
		unit.ops.push_back(item_row_update(row_id, {{"location", static_cast<std::int64_t>(location_inventory)},
		                                          {"worn_slot", std::int64_t{0}},
		                                          {"last_updated", now}}));
		enqueue_player_unit(session.character_id, std::move(unit));
		send_action_notice(session, hb::shared::net::notice_code::item_unequipped_requirements, item_id);
		log::info("requirements: character {} item row {} unequipped to the bag", session.character_id, row_id);
	}

	void world_runtime::handle_use_item(client_session& session, const hb::shared::net::use_item_request& request,
	                                    double now)
	{
		if (session.dead)
		{
			return; // a dead player cannot drink/use items - only revive
		}
		const auto found = find_inventory_item(session, request.row_id);
		if (found == session.inventory.end())
		{
			log::warning("use from character {} for unowned item row {} (ignored)", session.character_id,
			             request.row_id);
			return;
		}
		if (item_frozen(uiid_of(*found)))
		{
			return; // HB-0885: held for a verdict; nothing is used or spent
		}
		if (!session.item_affixes.contains(found->id) &&
		    !ledger_covers(bag_of(session.character_id), static_cast<int>(found->item_id), 1,
		                   cause_of(ledger_sink::item_use)))
		{
			send_inventory_snapshot(session); // HB-0887: a unit the ledger does not hold is not used
			return;
		}
		const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		const effect_definition* effect =
			def != nullptr ? m_items.effect_fired_on(*def, hb::shared::game::effect_trigger::on_item_use) : nullptr;
		if (effect != nullptr && open_alchemy_bowl(session, *found, *effect))
		{
			return; // HB-0834 C.1: the bowl opens the dialog; never spent, no cooldown
		}
		const bool places_object =
			effect != nullptr &&
			static_cast<hb::shared::game::item_effect>(effect->kind) == hb::shared::game::item_effect::places_gameobject;
		if (effect == nullptr ||
		    static_cast<hb::shared::game::item_effect>(effect->kind) == hb::shared::game::item_effect::dye_item ||
		    places_object)
		{
			// not a usable item (no on_item_use effect), a dye, which needs a target (use_item_on_item_request), or a
			// placeable, which needs a tile (place_gameobject_request): the client should not have offered "use".
			// Ignore silently; nothing is spent. A placeable of an unlearned profession answers its notice first (HB-0670).
			if (places_object)
			{
				static_cast<void>(refuse_unlearned_placement(session, *def));
			}
			return;
		}
		// Broken gate, for a future destructible usable item (consumables are indestructible today).
		if (found->max_durability > 0 && found->current_durability == 0)
		{
			send_action_notice(session, hb::shared::net::notice_code::item_broken);
			return;
		}

		// Per-KIND cooldown, shared by every item of the kind whatever row configures it (HB-0388 kept the old
		// "items sharing an effect share the gate"), on the in-memory millisecond wall clock (not `now`).
		const unix_time::unix_millis now_ms = unix_time::now_unix_millis();
		unix_time::unix_millis& ready_at = session.effect_cooldown_until_ms[effect->kind];
		if (now_ms < ready_at)
		{
			send_action_notice(session, hb::shared::net::notice_code::on_cooldown);
			return;
		}

		// item_before_use (HB-0395): apply_effect false skips the effect; use_up and the cooldown stand as left.
		bool apply_effect = true;
		bool use_up = true;
		int cooldown_ms = effect->cooldown_ms;
		static_cast<void>(fire_hook<scripts::hook_item_before_use>(
			held_item{.holder = session, .key = script_key_of(*found)},
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_item_before_use{.context = context,
				                                     .player_id = session.entity.id(),
				                                     .item_key = script_key_of(*found),
				                                     .item_type_id = static_cast<int>(found->item_id),
				                                     .apply_effect = apply_effect,
				                                     .use_up = use_up,
				                                     .cooldown_ms = cooldown_ms};
			}));

		// run the effect, arm the cooldown, then consume one usage of the unit and re-send the inventory. One unit
		// carries the effect's own rows (a recipe note's, HB-0834 C.5) and the spend, so they land together.
		const bool reads_note =
			static_cast<hb::shared::game::item_effect>(effect->kind) == hb::shared::game::item_effect::learn_recipe;
		write_unit unit = atomic_unit(reads_note ? unit_recipe_note : unit_item_use);
		if (apply_effect && !apply_item_effect(session, *effect, now, unit))
		{
			return; // refused with its own notice (HB-0524): no cooldown, nothing spent
		}
		ready_at = now_ms + std::chrono::milliseconds(cooldown_ms);
		if (apply_effect || use_up)
		{
			// HB-0794: a use that did something, before the consume may erase the row.
			m_statistics.add(session.character_id, statistic_table::item_uses, static_cast<std::int64_t>(found->item_id));
		}
		if (use_up)
		{
			append_item_usage(session, *found, *def, std::chrono::floor<std::chrono::seconds>(now_ms), unit);
		}
		enqueue_player_unit(session.character_id, std::move(unit)); // an empty unit queues nothing
		send_inventory_snapshot(session);
	}

	void world_runtime::handle_use_item_on_item(client_session& session,
	                                            const hb::shared::net::use_item_on_item_request& request, double now)
	{
		namespace game = hb::shared::game;
		using hb::shared::net::notice_code;
		static_cast<void>(now); // a dye runs no loop-time effect; its cooldown is wall-clock ms like a plain use
		if (session.dead)
		{
			return; // a dead player cannot use items - only revive
		}
		if (!items_may_leave(session, "use on item")) // HB-0845: never spends a tool a unit still to land added
		{
			send_action_notice(session, notice_code::try_again_later);
			return;
		}
		const auto tool = find_inventory_item(session, request.tool_row_id);
		if (tool == session.inventory.end() || tool->location != location_inventory)
		{
			log::warning("dye from character {} with unheld tool row {} (ignored)", session.character_id,
			             request.tool_row_id);
			return;
		}
		const auto target = find_inventory_item(session, request.target_row_id);
		const bool target_held = target != session.inventory.end() && request.target_row_id != request.tool_row_id &&
		                         (target->location == location_inventory || target->location == location_equipped);
		if (!target_held)
		{
			send_action_notice(session, notice_code::dye_target_missing);
			return;
		}
		const item_definition* tool_def = m_items.definition_of(static_cast<int>(tool->item_id));
		const effect_definition* effect =
			tool_def != nullptr ? m_items.effect_fired_on(*tool_def, game::effect_trigger::on_item_use) : nullptr;
		const item_definition* target_def = m_items.definition_of(static_cast<int>(target->item_id));
		const bool is_dye =
			effect != nullptr && static_cast<game::item_effect>(effect->kind) == game::item_effect::dye_item;
		if (!is_dye || target_def == nullptr || !target_def->is_dyable)
		{
			send_action_notice(session, notice_code::item_not_dyable);
			return;
		}
		// Broken gate, parity with handle_use_item.
		if (tool->max_durability > 0 && tool->current_durability == 0)
		{
			send_action_notice(session, notice_code::item_broken);
			return;
		}
		// A dye that would change nothing is refused free.
		if (target->color_id == static_cast<std::uint16_t>(effect->color_id))
		{
			send_action_notice(session, notice_code::item_already_that_colour);
			return;
		}

		// The same per-kind cooldown and item_before_use hook as a plain use (handle_use_item).
		const unix_time::unix_millis now_ms = unix_time::now_unix_millis();
		unix_time::unix_millis& ready_at = session.effect_cooldown_until_ms[effect->kind];
		if (now_ms < ready_at)
		{
			send_action_notice(session, notice_code::on_cooldown);
			return;
		}
		bool apply_effect = true;
		bool use_up = true;
		int cooldown_ms = effect->cooldown_ms;
		static_cast<void>(fire_hook<scripts::hook_item_before_use>(
			held_item{.holder = session, .key = script_key_of(*tool)},
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_item_before_use{.context = context,
				                                     .player_id = session.entity.id(),
				                                     .item_key = script_key_of(*tool),
				                                     .item_type_id = static_cast<int>(tool->item_id),
				                                     .apply_effect = apply_effect,
				                                     .use_up = use_up,
				                                     .cooldown_ms = cooldown_ms};
			}));

		// One unit: the target's colour and the spent dye land together or not at all. The hook may have moved
		// nothing, but re-find both rows rather than trust iterators across it; a vanished row costs no cooldown.
		const auto dyed = find_inventory_item(session, request.target_row_id);
		const auto spent = find_inventory_item(session, request.tool_row_id);
		if (dyed == session.inventory.end() || spent == session.inventory.end())
		{
			return;
		}
		ready_at = now_ms + std::chrono::milliseconds(cooldown_ms);
		if (apply_effect || use_up)
		{
			// HB-0794: the dye counts as a use of its own item.
			m_statistics.add(session.character_id, statistic_table::item_uses, static_cast<std::int64_t>(spent->item_id));
		}
		const unix_time::unix_seconds now_s = std::chrono::floor<std::chrono::seconds>(now_ms);
		const bool target_worn = dyed->location == location_equipped;
		write_unit unit = atomic_unit(unit_item_dye);
		if (apply_effect)
		{
			dyed->color_id = static_cast<std::uint16_t>(effect->color_id);
			unit.ops.push_back(item_row_update(dyed->id, {{"color_id", static_cast<std::int64_t>(dyed->color_id)},
			                                                {"last_updated", unix_time::to_db(now_s)}}));
		}
		if (use_up)
		{
			append_item_usage(session, *spent, *tool_def, now_s, unit); // may erase the dye's entry
		}
		if (!unit.ops.empty())
		{
			enqueue_player_unit(session.character_id, std::move(unit));
		}
		send_inventory_snapshot(session);
		if (apply_effect)
		{
			send_action_notice(session, notice_code::item_dyed);
			if (target_worn)
			{
				broadcast_equipment_change(session); // observers redraw the worn piece in its new colour
			}
		}
	}

	bool world_runtime::apply_item_effect(client_session& session, const effect_definition& effect, double now,
	                                      write_unit& unit)
	{
		namespace game = hb::shared::game;
		switch (static_cast<game::item_effect>(effect.kind))
		{
		case game::item_effect::learn_recipe:
			return read_recipe_note(session, effect, unit);
		case game::item_effect::rejuvenate:
			apply_rejuvenate_item_effect(session, effect, now);
			break;
		case game::item_effect::remove_status:
			apply_remove_status_item_effect(session, effect);
			break;
		case game::item_effect::opens_alchemy:
			break; // the bowl: open_alchemy_bowl, ahead of the generic path (C.1)
		case game::item_effect::cast_on_self:
			return cast_from_item(session, effect.spell_id, now);
		case game::item_effect::heal:
			apply_heal_item_effect(session, effect, now);
			break;
		case game::item_effect::satiate_hunger:
			apply_satiate_item_effect(session, effect);
			break;
		case game::item_effect::restore_mana:
			apply_restore_item_effect(session, session.current_mp, session.max_mp, effect);
			break;
		case game::item_effect::restore_stamina:
			apply_restore_item_effect(session, session.current_sp, session.max_sp, effect);
			break;
		case game::item_effect::cure_poison:
			apply_cure_poison_item_effect(session);
			break;
		case game::item_effect::dye_item:
			break; // needs a target: handle_use_item_on_item, never a plain use
		case game::item_effect::places_gameobject:
			break; // needs a tile: handle_place_gameobject, never a plain use (HB-0660)
		case game::item_effect::magic_damage_bonus:
		case game::item_effect::mana_save:
		case game::item_effect::magic_damage_penalty:
			break; // on_cast kinds, read by the cast (worn_cast_gear); a use never reaches them
		case game::item_effect::none:
		default:
			break;
		}
		return true;
	}

	hb::shared::game::equip_position world_runtime::resolve_equip_target(const client_session& session,
	                                                                     const hb::shared::net::inventory_item& item,
	                                                                     hb::shared::game::equip_position item_position,
	                                                                     std::uint8_t requested_slot) const
	{
		namespace game = hb::shared::game;
		const auto requested = static_cast<game::equip_position>(requested_slot);
		if (item_position != game::equip_position::finger)
		{
			const bool matches = requested == game::equip_position::none || requested == item_position;
			return matches ? item_position : game::equip_position::none;
		}
		if (requested != game::equip_position::none)
		{
			return game::fits_slot(item_position, requested) ? requested : game::equip_position::none;
		}
		bool right_taken = false;
		bool left_taken = false;
		for (const hb::shared::net::inventory_item& worn : session.inventory)
		{
			if (worn.id == item.id || worn.location != location_equipped)
			{
				continue;
			}
			right_taken = right_taken || worn.worn_slot == static_cast<std::uint8_t>(game::equip_position::right_finger);
			left_taken = left_taken || worn.worn_slot == static_cast<std::uint8_t>(game::equip_position::left_finger);
		}
		return game::choose_finger_slot(right_taken, left_taken);
	}

	void world_runtime::apply_cure_poison_item_effect(client_session& session)
	{
		// Through the script bridge's removal: the one path that funnels end_statuses and re-broadcasts the list.
		static_cast<void>(m_script_bridge.clear_status_effect(session.entity.id(), cure_poison_status_name));
	}

	void world_runtime::apply_remove_status_item_effect(client_session& session, const effect_definition& effect)
	{
		// The cure-poison path for any status; a drink with the status absent still spends the potion.
		const status_effect_definition* status = m_spells.status_of(effect.status_effect_id);
		if (status == nullptr)
		{
			log::warning("item effect {}: removes status {}, which the catalog lacks - nothing removed", effect.id,
			             effect.status_effect_id);
			return;
		}
		static_cast<void>(m_script_bridge.clear_status_effect(session.entity.id(), status->internal_name));
	}

	void world_runtime::apply_rejuvenate_item_effect(client_session& session, const effect_definition& effect,
	                                                 double now)
	{
		// One fixed percent (value_min = value_max, B.4) of both pools at once; a drink at full still spends it.
		const int percent = effect.value_min;
		const int hp = std::max(0, session.max_hp * percent / rejuvenate_percent_divisor);
		const int mp = std::max(0, session.max_mp * percent / rejuvenate_percent_divisor);
		apply_health_delta(session, hp, health_source{}, nullptr, now);
		session.current_mp = std::min(session.max_mp, session.current_mp + mp);
		send_player_vitals(session);
	}

	void world_runtime::apply_heal_item_effect(client_session& session, const effect_definition& effect, double now)
	{
		// Heals through the one health path; a roll at full HP still spends the potion (authentic).
		const int amount = m_roll.range(effect.value_min, effect.value_max);
		apply_health_delta(session, amount, health_source{}, nullptr, now);
	}

	void world_runtime::apply_satiate_item_effect(client_session& session, const effect_definition& effect)
	{
		// A roll as a percent of max hunger; eating at full still spends the food.
		const int percent = m_roll.range(effect.value_min, effect.value_max);
		const int gain = std::max(0, static_cast<int>(session.max_hunger * percent / hunger_percent_divisor));
		session.hunger = std::min(session.max_hunger, session.hunger + gain);
		send_player_vitals(session);
	}

	bool world_runtime::item_tints_resolve(std::string& fault) const
	{
		namespace net = hb::shared::net;
		const net::item_catalog_cache catalog =
			net::parse_items_blob(m_cache.structure_bytes(net::cache_resource::items));
		const std::vector<net::appearance_color_cache_row> palette =
			net::parse_appearance_colors_blob(m_cache.structure_bytes(net::cache_resource::appearance_colors));
		const std::uint8_t item_usage = static_cast<std::uint8_t>(hb::shared::game::appearance_usage::item);
		for (const net::item_cache_row& item : catalog.items)
		{
			if (item.color_id == 0)
			{
				continue;
			}
			const bool held = std::ranges::any_of(palette, [&item, item_usage](const net::appearance_color_cache_row& row)
			                                      { return row.usage == item_usage && row.id == item.color_id; });
			if (!held)
			{
				fault = std::format("items: '{}' (id {}) names color_id {}, which appearance_colors has no item row for",
				                    item.item_name, item.id, item.color_id);
				return false;
			}
		}
		// HB-0597: a dye's colour (value_min) is 0 (Clear) or an item colour the palette holds
		const auto dye_kind = static_cast<std::uint8_t>(hb::shared::game::item_effect::dye_item);
		for (const net::item_effect_cache_row& effect : catalog.effects)
		{
			if (effect.kind != dye_kind || effect.value_min == 0)
			{
				continue;
			}
			const auto names_colour = [&effect, item_usage](const net::appearance_color_cache_row& row)
			{ return row.usage == item_usage && static_cast<std::int32_t>(row.id) == effect.value_min; };
			const bool held = std::ranges::any_of(palette, names_colour);
			if (!held || effect.value_max != effect.value_min)
			{
				fault = std::format("item_effects: dye effect {} names colour {}..{}, not one appearance_colors item row",
				                    effect.id, effect.value_min, effect.value_max);
				return false;
			}
		}
		return true;
	}

	void world_runtime::apply_restore_item_effect(client_session& session, int& pool, int maximum,
	                                              const effect_definition& effect)
	{
		// A flat roll into MP or SP, capped at the pool's max; drinking at full still spends the potion, as heal does.
		const int amount = std::max(0, m_roll.range(effect.value_min, effect.value_max));
		pool = std::min(maximum, pool + amount);
		send_player_vitals(session);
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
		const int cap = critical_strike_cap(session);
		vitals.critical_strikes = static_cast<std::uint8_t>(session.critical_strikes);
		vitals.max_critical_strikes = static_cast<std::uint8_t>(cap);
		session.sent_critical_strikes = session.critical_strikes;
		session.sent_max_critical_strikes = cap;
		session.conn.queue_message(vitals.serialize());
	}

	void world_runtime::append_item_usage(client_session& session, hb::shared::net::inventory_item& item,
	                                      const item_definition& def, unix_time::unix_seconds now, write_unit& unit)
	{
		// Count this use against max_usage (<= 0 spends the unit each use) from the session, no read on the tick
		// (db_off_tick 3c); the count does not survive drop/pickup yet, harmless while consumables are max_usage 1.
		const std::uint64_t row_id = item.id; // copied first: the erase below invalidates `item`
		const item_uiid uiid = uiid_of(item);
		const int usage_count = session.item_usage_counts[row_id] + 1;
		const bool unit_spent = def.max_usage <= 0 || usage_count >= def.max_usage;
		if (unit_spent && !session.item_affixes.contains(row_id))
		{
			ledger_burn(unit, bag_of(session.character_id), def.id, 1, ledger_sink::item_use); // HB-0887
		}
		if (!unit_spent)
		{
			session.item_usage_counts[row_id] = usage_count;
			unit.ops.push_back(item_row_update(row_id, {{"usage_count", static_cast<std::int64_t>(usage_count)},
			                                          {"last_updated", unix_time::to_db(now)}}));
		}
		else if (item.quantity > 1)
		{
			item.quantity = static_cast<std::uint32_t>(item.quantity - 1);
			session.item_usage_counts.erase(row_id);
			unit.ops.push_back(item_row_update(row_id, {{"quantity", static_cast<std::int64_t>(item.quantity)},
			                                          {"usage_count", std::int64_t{0}},
			                                          {"last_updated", unix_time::to_db(now)}}));
		}
		else
		{
			const bool affixed = session.item_affixes.contains(row_id);
			session.item_usage_counts.erase(row_id);
			unit.ops.push_back(item_row_remove(row_id));
			queue_whole_item_destroyed(unit, uiid, def, affixed, item_holder::player_items); // HB-0885
			erase_inventory_item(session, row_id, item_departure::consumed);
		}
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
		// HB-0896: a whole item taken from the warehouse holds its slot from the take, before its unit lands
		for (const auto& [token, flight] : m_warehouse_in_flight)
		{
			if (flight.character_id == session.character_id && flight.arriving.has_value())
			{
				slots += row_slots(m_items.definition_of(static_cast<int>(flight.arriving->item.item_id)),
				                   static_cast<int>(flight.arriving->item.quantity));
			}
		}
		return slots;
	}

	int world_runtime::bag_slot_ceiling() const
	{
		constexpr int wire_bound = static_cast<int>(hb::shared::net::max_inventory_items);
		const int limit = m_ground.inventory_max;
		return std::clamp(limit + limit / bag_ceiling_headroom_divisor, std::min(bag_ceiling_floor, wire_bound),
		                  wire_bound);
	}

	int world_runtime::slots_under_ceiling(const client_session& session) const
	{
		return std::max(0, std::min(bag_slot_ceiling() - bag_slots_used(session), rows_free(session)));
	}

	int world_runtime::rows_free(const client_session& session)
	{
		constexpr std::size_t bound = hb::shared::net::max_inventory_items;
		return session.inventory.size() >= bound ? 0 : static_cast<int>(bound - session.inventory.size());
	}

	bool world_runtime::bag_tops_up_at(int slots_used, int slot_limit)
	{
		static_cast<void>(slots_used);
		static_cast<void>(slot_limit);
		return true;
	}

	world_runtime::bag_intake world_runtime::bag_intake_of(const client_session& session,
	                                                       const item_definition& def, int quantity,
	                                                       bool affixed) const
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
		const int free_slots = std::max(0, m_ground.inventory_max - slots_used);
		// Every new row, a currency stack included, also needs room in the snapshot (HB-0282): the grant stops at the
		// same bound, so a caller that asked here never charges for what is not granted.
		const int free_rows = rows_free(session);
		if (cap <= 1 || affixed)
		{
			// Not stacking: one slot per unit, as many as there are free slots. HB-0840: an affixed copy is one unit
			// in its own row, never in a stack.
			const int units = affixed ? std::min(quantity, affix_copy_quantity) : quantity;
			intake.slots_wanted = units;
			intake.slots = std::min({units, free_slots, free_rows});
			intake.accepted = intake.slots;
			return intake;
		}
		// A stacking item is ONE bag stack per item id (user, 2026-10-06, HB-0376): the stack held takes what it has
		// room for and nothing spills into a second; with none held, one new stack of at most max_stack.
		if (const hb::shared::net::inventory_item* held = bag_stack_of(session, def.id))
		{
			// A row at or over its max (legacy data) has no room; gold's room runs to the unlimited cap, never a slot.
			const std::int64_t room = (is_currency || bag_tops_up_at(slots_used, m_ground.inventory_max))
			                              ? std::max<std::int64_t>(0, cap - static_cast<std::int64_t>(held->quantity))
			                              : 0;
			intake.topped_up = static_cast<int>(std::min<std::int64_t>(quantity, room));
			intake.accepted = intake.topped_up; // gold past the cap does not fit: a sale refuses it, nothing is lost
			return intake;
		}
		if (is_currency)
		{
			// a currency takes no slot, but a new stack is a row
			intake.accepted = free_rows > 0 ? static_cast<int>(std::min<std::int64_t>(quantity, cap)) : 0;
			return intake;
		}
		intake.slots_wanted = 1;
		intake.slots = std::min({1, free_slots, free_rows});
		intake.accepted = intake.slots > 0 ? static_cast<int>(std::min<std::int64_t>(quantity, cap)) : 0;
		return intake;
	}

	const hb::shared::net::inventory_item* world_runtime::bag_stack_of(const client_session& session, int item_id)
	{
		for (const hb::shared::net::inventory_item& owned : session.inventory)
		{
			// HB-0840: an affixed copy is never "the stack", whatever its type's max_stack becomes
			if (owned.location == location_inventory && static_cast<int>(owned.item_id) == item_id &&
			    !session.item_affixes.contains(owned.id))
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
			if (slots_used > m_ground.inventory_max)
			{
				++over;
				log::warning("config: '{}' (character {}) holds {} slot(s), over the bag limit {} - it keeps "
				             "everything and takes no new slot until back under",
				             session.name, session.character_id, slots_used, m_ground.inventory_max);
			}
		}
		log::info("config: bag limit lowered to {} slot(s): {} entered character(s) over it",
		          m_ground.inventory_max, over);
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
		slot.z = std::min(slot.z, hb::shared::net::inventory_pos_z_max);
		return slot;
	}

	int world_runtime::grant_item(client_session& session, const item_definition& def, int quantity,
	                              int durability, item_id_sequences& ids, unix_time::unix_seconds stamp,
	                              write_unit& unit, item_origin origin, bool soulbound, std::uint16_t color_id,
	                              const std::optional<item_affix_copy>& affix, const item_identity& identity)
	{
		if (quantity <= 0)
		{
			return 0;
		}
		const std::int64_t now = unix_time::to_db(stamp); // row stamp, whole Unix seconds
		const int cap = stack_cap(def);

		// A stacking item is one bag stack per item id (HB-0376): the stack held takes what it has room for and
		// nothing more is minted; a pickup comes through here too. An affixed copy never stacks (HB-0840).
		if (cap > 1 && !affix.has_value())
		{
			// the row bag_stack_of names; an affixed copy is never the stack (HB-0840)
			const auto held = std::find_if(session.inventory.begin(), session.inventory.end(),
			                               [&def, &session](const hb::shared::net::inventory_item& owned)
			                               {
				                               return owned.location == location_inventory &&
				                                      static_cast<int>(owned.item_id) == def.id &&
				                                      !session.item_affixes.contains(owned.id);
			                               });
			if (held != session.inventory.end())
			{
				const int room = std::max(0, cap - static_cast<int>(held->quantity));
				const int add = std::min(room, quantity);
				if (add > 0)
				{
					held->quantity = static_cast<std::uint32_t>(static_cast<int>(held->quantity) + add);
					unit.ops.push_back(item_row_update(
						held->id, {{"quantity", static_cast<std::int64_t>(held->quantity)}, {"last_updated", now}}));
					// A bound share binds the stack it joins; an unbound share never unbinds a bound one.
					if (soulbound && held->is_soulbound == 0)
					{
						held->is_soulbound = 1;
						unit.ops.push_back(item_row_update(held->id, {{"is_soulbound", std::int64_t{1}}}));
					}
				}
				return add;
			}
		}
		// Mint: one stack of at most max_stack for a stacking item, one row per unit otherwise.
		if (affix.has_value())
		{
			return mint_item_rows(session, def, 1, 1, durability, ids, stamp, unit, origin, soulbound, color_id, affix,
			                      identity);
		}
		return mint_item_rows(session, def, quantity, cap > 1 ? 1 : quantity, durability, ids, stamp, unit, origin,
		                      soulbound, color_id, std::nullopt, identity);
	}

	bool world_runtime::is_whole(const item_definition& def, bool affixed)
	{
		return affixed || stack_cap(def) == 1;
	}

	int world_runtime::mint_item_rows(client_session& session, const item_definition& def, int quantity, int rows,
	                                  int durability, item_id_sequences& ids, unix_time::unix_seconds stamp,
	                                  write_unit& unit, item_origin origin, bool soulbound, std::uint16_t color_id,
	                                  const std::optional<item_affix_copy>& affix, const item_identity& identity)
	{
		// HB-0885 / HB-0898: every row takes a fresh row id. A whole row keeps a handed-off uiid (its link; the caller's
		// compare-and-swap moves its provenance), or mints one with its provenance row ahead of the row; a stackable row
		// has no link.
		const bool whole = is_whole(def, affix.has_value());
		bool kept_uiid_used = false;
		item_creation creation = identity.creation;
		if (creation.kind.has_value() && !creation.map_id.has_value())
		{
			creation.map_id = session.map_id;
		}
		namespace game = hb::shared::game;
		const std::int64_t now = unix_time::to_db(stamp); // row stamp, whole Unix seconds
		// HB-0840: an affixed copy is one unit in one row, and its own maximum (Strong) bounds its durability
		const int cap = affix.has_value() ? 1 : stack_cap(def);
		const int copy_max = affix.has_value() ? affix->max_durability : def.max_durability;
		// Fanned, never past the rows one snapshot carries (currency included): what does not fit is not granted.
		int remaining = quantity;
		for (int row = 0; row < rows && remaining > 0 && session.inventory.size() < hb::shared::net::max_inventory_items;
		     ++row)
		{
			const int mint_quantity = std::min(remaining, cap);
			// Asked per iteration, not hoisted: each mint advances the bag count, or a batch would share one pixel.
			const bag_slot slot = next_bag_slot(session);
			// Numbered here, never by MySQL (user Q5): the row id is on the wire before the row lands.
			const bool keeps_uiid = whole && identity.uiid != item_uiid::none && !kept_uiid_used;
			item_uiid link = keeps_uiid ? identity.uiid : item_uiid::none;
			kept_uiid_used = kept_uiid_used || keeps_uiid;
			if (whole && !keeps_uiid)
			{
				const std::optional<item_uiid> minted =
					mint_whole_identity(ids, unit, def.id, creation, item_holder::player_items, now);
				if (!minted.has_value())
				{
					break; // logged: what does not get a uiid is not granted
				}
				link = *minted;
			}
			const std::int64_t new_row_id = ids.row_ids.take();
			hb::shared::db::fields values = {
				{"account_id", session.account_id},
				{"character_id", session.character_id},
				{"item_id", static_cast<std::int64_t>(def.id)},
				{"quantity", static_cast<std::int64_t>(mint_quantity)},
				{"location", static_cast<std::int64_t>(game::item_location::inventory)},
				{"pos_x", static_cast<std::int64_t>(slot.x)},
				{"pos_y", static_cast<std::int64_t>(slot.y)},
				{"pos_z", static_cast<std::int64_t>(slot.z)},
				{"current_durability", static_cast<std::int64_t>(std::clamp(durability, 0, copy_max))},
				{"is_soulbound", std::int64_t{soulbound ? 1 : 0}},
				{"color_id", static_cast<std::int64_t>(color_id)},
				{"obtained_when", now},
				{"last_updated", now}};
			if (affix.has_value())
			{
				// HB-0840: affix_id only; each caller's roll came from a live carrier or a fresh roll (F.8)
				add_affix_fields(values, affix->roll);
			}
			if (!queue_item_row_insert(unit, def, affix.has_value(), new_row_id, link, std::move(values)))
			{
				break; // the stack rule refused it (logged): nothing more of it is granted
			}
			hb::shared::net::inventory_item bag_item;
			bag_item.id = static_cast<std::uint64_t>(new_row_id);
			bag_item.uiid = static_cast<std::uint32_t>(link);
			bag_item.item_id = static_cast<std::uint32_t>(def.id);
			bag_item.quantity = static_cast<std::uint32_t>(mint_quantity);
			bag_item.location = location_inventory;
			bag_item.pos_x = static_cast<std::int16_t>(slot.x);
			bag_item.pos_y = static_cast<std::int16_t>(slot.y);
			bag_item.pos_z = static_cast<std::uint16_t>(slot.z);
			bag_item.is_soulbound = soulbound ? 1 : 0;
			bag_item.color_id = color_id; // HB-0603: a returning dyed copy keeps its dye
			bag_item.current_durability = static_cast<std::uint16_t>(std::clamp(durability, 0, copy_max));
			bag_item.max_durability = static_cast<std::uint16_t>(copy_max);
			if (affix.has_value())
			{
				bag_item.affix = affix->block;
				bag_item.unit_value = affix->block.affix_id != 0 ? affix->unit_value : 0;
				session.item_affixes[bag_item.id] = affix->roll;
			}
			enlist_inventory_item(session, bag_item, origin);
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

	void world_runtime::apply_bow_shot_wear(client_session& session)
	{
		++session.bow_shots_since_wear;
		if (session.bow_shots_since_wear < m_combat.bow_shots_per_wear)
		{
			return;
		}
		session.bow_shots_since_wear = 0;
		apply_weapon_wear(session);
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

	void world_runtime::flush_durability_sends()
	{
		// Held rows are bounded by the snapshot's own bound, so one update always fits a frame.
		static_assert(hb::shared::net::max_inventory_items <= hb::shared::net::max_item_durability_entries,
		              "every owned row must fit one durability update");
		for (client_session& session : m_clients)
		{
			if (session.durability_unsent.empty())
			{
				continue;
			}
			hb::shared::net::item_durability_update update;
			for (const std::uint64_t row_id : session.durability_unsent)
			{
				const auto found = find_inventory_item(session, row_id);
				if (found != session.inventory.end()) // a row id sold or dropped since is gone
				{
					update.items.push_back({.row_id = row_id, .current_durability = found->current_durability});
				}
			}
			session.durability_unsent.clear();
			if (update.items.empty())
			{
				continue;
			}
			session.conn.queue_message(update.serialize());
			send_shop_sell_offers(session); // HB-0588: wear changes a gear offer
		}
	}

	void world_runtime::wear_item(client_session& session, hb::shared::net::inventory_item& item, int amount)
	{
		if (item.max_durability == 0 || item.current_durability == 0 || amount <= 0)
		{
			return; // indestructible, or already broken (a broken item is never worn, but stay safe)
		}
		// item_on_lose_durability (HB-0395): nothing left to wear wears nothing.
		int wear = amount;
		static_cast<void>(fire_hook<scripts::hook_item_on_lose_durability>(
			held_item{.holder = session, .key = script_key_of(item)},
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_item_on_lose_durability{.context = context,
				                                             .player_id = session.entity.id(),
				                                             .item_key = script_key_of(item),
				                                             .item_type_id = static_cast<int>(item.item_id),
				                                             .base_wear = amount,
				                                             .wear = wear};
			}));
		if (wear <= 0)
		{
			return;
		}
		const int worn_to = std::max(0, static_cast<int>(item.current_durability) - wear);
		item.current_durability = static_cast<std::uint16_t>(worn_to);
		if (worn_to > 0)
		{
			// A dirty-item snapshot, not a write per hit (db_off_tick 3a): flushed on its timer, a save or logout.
			session.worn_item_row_ids.insert(item.id);
			// the client's tooltip / repair displays stay live through the tick's one item_durability_update
			session.durability_unsent.insert(item.id);
			return;
		}
		// Broken: auto-unequipped, unusable until repaired (the gates refuse 0 durability); the bag spot stays.
		// Queued at once, both columns in one statement, so a crash never restores a broken piece as worn.
		static_cast<void>(fire_hook<scripts::hook_item_after_break>(
			held_item{.holder = session, .key = script_key_of(item)},
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_item_after_break{.context = context,
				                                      .player_id = session.entity.id(),
				                                      .item_key = script_key_of(item),
				                                      .item_type_id = static_cast<int>(item.item_id)};
			}));
		unequip_item(session, item, unequip_cause::broken);
		session.worn_item_row_ids.erase(item.id);
		session.durability_unsent.erase(item.id); // the full snapshot below carries it
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		write_unit unit = atomic_unit(unit_durability);
		unit.ops.push_back(item_row_update(item.id, {{"current_durability", std::int64_t{0}},
		                                               {"location", static_cast<std::int64_t>(location_inventory)},
		                                               {"worn_slot", std::int64_t{0}},
		                                               {"last_updated", now}}));
		enqueue_player_unit(session.character_id, std::move(unit));
		send_action_notice(session, hb::shared::net::notice_code::item_broken);
		send_inventory_snapshot(session);
		broadcast_equipment_change(session); // observers drop the broken piece from the player's overlay
		log::info("durability: character {} item row {} BROKE (auto-unequipped)", session.character_id,
		          item.id);
	}
} // namespace hb::server
