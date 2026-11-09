#include "world_runtime.h"
#include "persistence_player.h"

#include "shared/game/dialogue.h"
#include "shared/game/item.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

// The world runtime's paths (HB-0629): the creation set granted at a first entry, and the path NPC's choice.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace
	{
		// The wire's "not chosen" archetype id: archetypes.id is CHECKed > 0.
		constexpr std::uint8_t no_archetype = 0;

		// One archetype holding every granted_at_creation row's items (counts summed per item) and spells.
		[[nodiscard]] hb::shared::net::archetype_cache_row merge_creation_sets(
			const std::vector<hb::shared::net::archetype_cache_row>& roster)
		{
			hb::shared::net::archetype_cache_row merged;
			for (const hb::shared::net::archetype_cache_row& row : roster)
			{
				if (!row.granted_at_creation())
				{
					continue;
				}
				for (const hb::shared::net::archetype_item_cache_row& item : row.items)
				{
					const auto held = std::ranges::find(merged.items, item.item_id,
					                                    &hb::shared::net::archetype_item_cache_row::item_id);
					if (held == merged.items.end())
					{
						merged.items.push_back(item);
						continue;
					}
					// the wire's count is a u16: a sum past it is capped (and logged), never wrapped
					const int summed = static_cast<int>(held->count) + static_cast<int>(item.count);
					if (summed > std::numeric_limits<std::uint16_t>::max())
					{
						log::warning("paths: the creation sets sum item {} past {} units - capped at {}", item.item_id,
						             std::numeric_limits<std::uint16_t>::max(),
						             std::numeric_limits<std::uint16_t>::max());
					}
					held->count = static_cast<std::uint16_t>(std::min(summed, int{std::numeric_limits<std::uint16_t>::max()}));
					held->is_equipped = static_cast<std::uint8_t>(held->is_equipped | item.is_equipped);
				}
				for (const std::uint16_t spell_id : row.spell_ids)
				{
					if (std::ranges::find(merged.spell_ids, spell_id) == merged.spell_ids.end())
					{
						merged.spell_ids.push_back(spell_id);
					}
				}
			}
			return merged;
		}
	} // namespace

	void world_runtime::load_archetype_roster()
	{
		namespace net = hb::shared::net;
		m_archetype_roster = net::parse_archetypes_blob(m_cache.structure_bytes(net::cache_resource::archetypes));
	}

	bool world_runtime::items_may_leave(const client_session& session, std::string_view what)
	{
		if (session.starter_grants_pending == 0)
		{
			return true;
		}
		log::info("items: character {} {} refused - a unit that added to its bag is still being written",
		          session.character_id, what);
		return false;
	}

	void world_runtime::hold_unit_characters(const std::vector<std::int64_t>& characters)
	{
#ifdef DEF_CLAUDE_TESTING
		if (m_self_test_units_settle_at_once)
		{
			return;
		}
#endif
		for (const std::int64_t character_id : characters)
		{
			if (client_session* session = find_session_by_character(character_id))
			{
				hold_items_until_grant_settles(*session);
			}
		}
	}

	void world_runtime::hold_items_until_grant_settles(client_session& session)
	{
		++session.starter_grants_pending;
		world_runtime* const runtime = this;
		const std::int64_t character_id = session.character_id;
		// Queued behind the unit: its completion runs once the unit has landed or (after on_refused) been dropped.
		m_persistence.enqueue(read_job{std::string(job_starter_grant_settle),
		                               [runtime, character_id](hb::shared::db::connection&) -> persistence_completion
		                               { return [runtime, character_id]() { runtime->settle_starter_grant(character_id); }; }});
	}

	void world_runtime::settle_starter_grant(std::int64_t character_id)
	{
		if (client_session* session = find_session_by_character(character_id))
		{
			// A session that entered again after the grant starts at 0: never below it.
			session->starter_grants_pending = std::max(0, session->starter_grants_pending - 1);
		}
	}

	bool world_runtime::plan_starter_items(const client_session& session, const hb::shared::net::archetype_cache_row& set,
	                                       bool honour_equip, std::vector<starter_item_plan>& plan) const
	{
		plan.clear();
		int slots_needed = 0;
		int rows_needed = 0;
		std::vector<unique_incoming> incoming; // HB-0843: the whole grant, counted against each owned group at once
		for (const hb::shared::net::archetype_item_cache_row& entry : set.items)
		{
			const item_definition* def = m_items.definition_of(static_cast<int>(entry.item_id));
			if (def == nullptr)
			{
				log::error("paths: archetype {} ('{}') lists item {}, which the item catalog did not load - nothing granted",
				           set.id, set.internal_name, entry.item_id);
				return false;
			}
			starter_item_plan item;
			item.def = def;
			const int count = static_cast<int>(entry.count);
			const int cap = stack_cap(*def);
			if (cap > 1)
			{
				if (const hb::shared::net::inventory_item* held = bag_stack_of(session, def->id))
				{
					item.topped_up = std::clamp(cap - static_cast<int>(held->quantity), 0, count);
				}
			}
			item.minted = count - item.topped_up;
			incoming.push_back({.def = def, .copies = item.minted});
			item.new_rows = cap > 1 ? (item.minted + cap - 1) / cap : item.minted;
			item.wear = honour_equip && entry.is_equipped != 0 && item.new_rows > 0;
			slots_needed += row_slots(def, item.minted);
			rows_needed += item.new_rows;
			plan.push_back(item);
		}
		// HB-0843: a grant past an owned uniqueness group is refused whole (a grouped type never stacks)
		if (const std::optional<int> group = owned_limit_breach_of(session, incoming))
		{
			log::warning("paths: archetype {} ('{}') would give character {} more than unique group {} allows - nothing "
			             "granted",
			             set.id, set.internal_name, session.character_id, *group);
			return false;
		}
		// The grant must land whole: past the plain limit up to the ceiling (the documented gate), never past it.
		return slots_needed <= slots_under_ceiling(session) && rows_needed <= rows_free(session);
	}

	world_runtime::starter_grant_record world_runtime::apply_starter_grant(
		client_session& session, const hb::shared::net::archetype_cache_row& set, const std::vector<starter_item_plan>& plan,
		write_unit& unit, const item_creation& creation)
	{
		item_identity identity;
		identity.creation = creation;
		namespace game = hb::shared::game;
		starter_grant_record record;
		const hb::shared::util::unix_seconds now = hb::shared::util::now_unix_seconds();
		const std::int64_t stamp = hb::shared::util::to_db(now);
		// Every row id held before the grant, and each one minted since as it is recorded: a row not in it is new.
		std::unordered_set<std::uint64_t> seen;
		for (const hb::shared::net::inventory_item& owned : session.inventory)
		{
			seen.insert(owned.id);
		}
		// HB-0887: the creation set and a chosen path mint under their own reasons
		const ledger_source reason =
			creation.kind == item_origin_kind::path_grant ? ledger_source::path_grant : ledger_source::creation_set;
		for (const starter_item_plan& item : plan)
		{
			if (item.topped_up > 0)
			{
				// grant_item tops up the same row bag_stack_of names (the first bag row of the id); the units recorded
				// are what it reports adding
				const hb::shared::net::inventory_item* held = bag_stack_of(session, item.def->id);
				const auto held_row_id = held != nullptr ? static_cast<std::int64_t>(held->id) : std::int64_t{0};
				const int added = grant_item(session, *item.def, item.topped_up, item.def->max_durability, m_item_ids, now,
				                             unit, item_origin::granted, false, 0, std::nullopt, identity);
				if (held != nullptr && added > 0)
				{
					record.topped_up.push_back({held_row_id, added});
				}
				ledger_mint(unit, bag_of(session.character_id), item.def->id, added, reason);
			}
			if (item.minted > 0)
			{
				const int minted = mint_item_rows(session, *item.def, item.minted, item.new_rows, item.def->max_durability,
				                                  m_item_ids, now, unit, item_origin::granted, false, 0, std::nullopt,
				                                  identity);
				ledger_mint(unit, bag_of(session.character_id), item.def->id, minted, reason);
			}
			bool worn = false;
			for (hb::shared::net::inventory_item& owned : session.inventory)
			{
				if (!seen.insert(owned.id).second)
				{
					continue;
				}
				record.minted_row_ids.push_back(owned.id);
				if (!item.wear || worn)
				{
					continue;
				}
				worn = true;
				// Worn only into a free slot the item may take: nothing already worn is displaced. handle_equip's gates
				// apply (slot clash, sex, faction, wear limit, one ability item, soulbound_on_equip) except the
				// item_before_equip script hook and the broken gate: this runs at entry before the player is in the
				// world, and a new item is never broken.
				const auto position = static_cast<game::equip_position>(item.def->equip_position);
				const game::equip_position target =
					position == game::equip_position::none ? game::equip_position::none
					                                       : resolve_equip_target(session, owned, position, 0);
				const bool slot_free = target != game::equip_position::none &&
				                       std::ranges::none_of(session.inventory, [&](const hb::shared::net::inventory_item& other)
				{
					if (other.id == owned.id || other.location != location_equipped)
					{
						return false;
					}
					const item_definition* other_def = m_items.definition_of(static_cast<int>(other.item_id));
					const int other_sub_type =
						other_def != nullptr ? other_def->item_sub_type : static_cast<int>(game::item_sub_type::none);
					return game::worn_pieces_clash(target, item.def->item_sub_type,
					                               static_cast<game::equip_position>(other.worn_slot), other_sub_type);
				});
				if (!slot_free || !game::sex_can_wear(item.def->sex_restriction, session.entity.look().sex) ||
				    !item_serves_faction(session, *item.def) ||
				    equip_limit_breach(session, *item.def, owned, target).has_value())
				{
					log::warning("paths: character {} could not wear '{}' from archetype '{}' - left in the bag",
					             session.character_id, item.def->item_name, set.internal_name);
					continue;
				}
				owned.location = location_equipped;
				owned.worn_slot = static_cast<std::uint8_t>(target);
				session.grants_stale = true; // a granting starter item grants its spell (HB-0643)
				session.special_items_stale = true; // HB-0857 / HB-0863: the settle tells its state and re-cuts max HP
				unit.ops.push_back(item_row_update(owned.id, {{"location", static_cast<std::int64_t>(location_equipped)},
				                                                {"worn_slot", static_cast<std::int64_t>(target)},
				                                                {"last_updated", stamp}}));
				if (item.def->bind_type == static_cast<int>(game::item_bind::soulbound_on_equip))
				{
					owned.is_soulbound = 1;
					unit.ops.push_back(item_row_update(owned.id, {{"is_soulbound", std::int64_t{1}}}));
				}
			}
		}
		// Every listed spell, free and with INT ignored (user, 2026-10-18): the cast-time gate is what holds it back.
		for (const std::uint16_t spell_id : set.spell_ids)
		{
			const int id = static_cast<int>(spell_id);
			if (m_spells.definition_of(id) == nullptr)
			{
				log::warning("paths: archetype '{}' lists spell {}, which the spell catalog did not load - skipped",
				             set.internal_name, id);
				continue;
			}
			if (knows_spell(session, id))
			{
				continue;
			}
			unit.ops.push_back(spell_row_insert(session.account_id, session.character_id, id));
			session.known_spells.push_back(id);
			record.spell_ids.push_back(id);
		}
		return record;
	}

	void world_runtime::revert_starter_grant(std::int64_t character_id, const starter_grant_record& record, bool was_path)
	{
		log::error("paths: the database refused the {} grant of character {} - the session gives it back",
		           was_path ? "path" : "creation", character_id);
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return; // gone: the next entry reads the database, which holds none of it
		}
		bool worn_removed = false;
		for (const std::uint64_t row_id : record.minted_row_ids)
		{
			if (const auto held = find_inventory_item(*session, row_id); held != session->inventory.end())
			{
				worn_removed = worn_removed || held->location == location_equipped;
				session->item_usage_counts.erase(row_id);
				erase_inventory_item(*session, row_id, item_departure::removed);
			}
		}
		for (const item_row_change& change : record.topped_up)
		{
			const auto held = find_inventory_item(*session, static_cast<std::uint64_t>(change.row_id));
			if (held != session->inventory.end())
			{
				held->quantity = static_cast<std::uint32_t>(
					std::max<std::int64_t>(0, static_cast<std::int64_t>(held->quantity) - change.quantity));
			}
		}
		std::erase_if(session->known_spells, [&record](int spell_id)
		              { return std::ranges::find(record.spell_ids, spell_id) != record.spell_ids.end(); });
		// The lock is NOT lifted here: the settle queued behind the unit runs after a refusal too, and lifts it.
		send_inventory_snapshot(*session);
		if (worn_removed)
		{
			broadcast_equipment_change(*session); // observers drop the clothing they were shown
		}
		if (was_path)
		{
			session->archetype_id = no_archetype;
			// failed with archetype 0: the client drops the spells the granted result named
			send_path_choice_result(*session, hb::shared::net::path_choice_outcome::failed, {});
		}
		else
		{
			session->starter_items_granted = false; // tried again at the next entry
		}
	}

	void world_runtime::grant_creation_set(client_session& session)
	{
		const std::vector<hb::shared::net::archetype_cache_row>& roster = archetype_roster();
		const auto creation_count =
			std::ranges::count_if(roster, [](const hb::shared::net::archetype_cache_row& row) { return row.granted_at_creation(); });
		if (creation_count == 0)
		{
			log::warning("paths: no granted_at_creation archetype - character {} enters without a creation set",
			             session.character_id);
			return;
		}
		if (creation_count > 1)
		{
			log::error("paths: {} granted_at_creation archetypes - character {} is granted each", creation_count,
			           session.character_id);
		}
		hb::shared::net::archetype_cache_row set = merge_creation_sets(roster);
		set.internal_name = "creation";
		std::vector<starter_item_plan> plan;
		if (!plan_starter_items(session, set, true, plan))
		{
			log::error("paths: the creation set does not fit character {}'s bag - not granted, tried again next entry",
			           session.character_id);
			return;
		}
		write_unit unit = atomic_unit(unit_starter_items);
		write_op flag = character_row_update(session.character_id, {{"starter_items_granted", std::int64_t{1}}});
		flag.must_match = true;
		unit.ops.push_back(std::move(flag));
		const starter_grant_record record =
			apply_starter_grant(session, set, plan, unit, {.kind = item_origin_kind::creation_set});
		session.starter_items_granted = true;
		world_runtime* runtime = this;
		const std::int64_t character_id = session.character_id;
		unit.on_refused = [runtime, character_id, record]() { runtime->revert_starter_grant(character_id, record, false); };
		enqueue_player_unit(session.character_id, std::move(unit));
		hold_items_until_grant_settles(session);
		log::info("paths: character {} granted the creation set ({} item row(s), {} spell(s))", session.character_id,
		          record.minted_row_ids.size(), record.spell_ids.size());
	}

	void world_runtime::send_path_choice_result(client_session& session, hb::shared::net::path_choice_outcome outcome,
	                                            std::vector<std::uint16_t> spell_ids)
	{
		hb::shared::net::path_choice_result result;
		result.result = outcome;
		result.archetype_id = session.archetype_id;
		result.spell_ids = std::move(spell_ids);
		session.conn.queue_message(result.serialize());
	}

	void world_runtime::handle_path_choice(client_session& session, const hb::shared::net::path_choice_request& request)
	{
		namespace game = hb::shared::game;
		using hb::shared::net::path_choice_outcome;
		// Forged or stale requests drop silently (anti-cheat); only player-reachable refusals answer.
		if (session.dead || session.talk_npc_guid == 0 || session.talk_npc_guid != request.npc_guid)
		{
			log::debug("paths: choice from character {} with no open conversation with {} - dropped", session.character_id,
			           request.npc_guid);
			return;
		}
		const npc* guide = find_npc(request.npc_guid);
		if (guide == nullptr || guide->dead)
		{
			return;
		}
		const std::vector<npc_offering>& offerings = m_dialogue.offerings_of(guide->creature_id);
		if (std::ranges::none_of(offerings, [](const npc_offering& offering)
		                         { return offering.kind == static_cast<int>(game::offering_kind::path_choice); }))
		{
			log::debug("paths: character {} chose at NPC {}, which offers no path - dropped", session.character_id,
			           request.npc_guid);
			return;
		}
		if (session.archetype_id != no_archetype)
		{
			send_path_choice_result(session, path_choice_outcome::already_chosen, {});
			return;
		}
		const std::vector<hb::shared::net::archetype_cache_row>& roster = archetype_roster();
		const auto chosen = std::ranges::find(roster, request.archetype_id, &hb::shared::net::archetype_cache_row::id);
		if (request.archetype_id == no_archetype || chosen == roster.end() || chosen->granted_at_creation())
		{
			log::debug("paths: character {} chose archetype {}, which is no offered path - dropped", session.character_id,
			           request.archetype_id);
			return;
		}
		std::vector<starter_item_plan> plan;
		if (!plan_starter_items(session, *chosen, false, plan))
		{
			send_path_choice_result(session, path_choice_outcome::bag_full, {});
			return;
		}
		// Set first: the double-confirm gate, before the write lands.
		session.archetype_id = chosen->id;
		write_unit unit = atomic_unit(unit_path_choice);
		write_op choice = character_row_update(session.character_id, {{"archetype_id", static_cast<std::int64_t>(chosen->id)}});
		choice.must_match = true;
		unit.ops.push_back(std::move(choice));
		const starter_grant_record record = apply_starter_grant(
			session, *chosen, plan, unit, {.kind = item_origin_kind::path_grant, .ref = static_cast<std::int64_t>(chosen->id)});
		world_runtime* runtime = this;
		const std::int64_t character_id = session.character_id;
		unit.on_refused = [runtime, character_id, record]() { runtime->revert_starter_grant(character_id, record, true); };
		enqueue_player_unit(session.character_id, std::move(unit));
		hold_items_until_grant_settles(session);
		send_inventory_snapshot(session);
		// One result names every granted spell: no spell_learned per spell (the bundling rule).
		std::vector<std::uint16_t> spell_ids;
		for (const int id : record.spell_ids)
		{
			spell_ids.push_back(static_cast<std::uint16_t>(id));
		}
		send_path_choice_result(session, path_choice_outcome::granted, std::move(spell_ids));
		std::string listed_spells;
		for (const int id : record.spell_ids)
		{
			listed_spells += listed_spells.empty() ? std::to_string(id) : std::format(",{}", id);
		}
		log::info("paths: character {} chose '{}' (archetype {}): {} item row(s), spells [{}]", session.character_id,
		          chosen->internal_name, chosen->id, record.minted_row_ids.size() + record.topped_up.size(), listed_spells);
	}

} // namespace hb::server
