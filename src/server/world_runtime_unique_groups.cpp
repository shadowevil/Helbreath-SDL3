#include "world_runtime.h"

#include "persistence_player.h"

#include "shared/game/item.h"
#include "shared/game/loc_reference.h"
#include "shared/util/log.h"
#include "shared/util/unix_time.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

// HB-0843 uniqueness groups: one counter for both scopes. A copy counts once toward every group its type, its type's
// effect slots, its affix and that affix's slots reach. Owned = the bag and the worn items (plus a whole item still
// arriving from the warehouse); equipped = the worn items. Members declared in world_runtime.h.

namespace hb::server
{

	namespace
	{
		namespace game = hb::shared::game;

		[[nodiscard]] bool is_held_on_person(const hb::shared::net::inventory_item& row)
		{
			return row.location == static_cast<std::uint8_t>(game::item_location::inventory) ||
			       row.location == static_cast<std::uint8_t>(game::item_location::equipped);
		}
	} // namespace

	int world_runtime::worn_slot_order(const hb::shared::net::inventory_item& item, const item_definition& def)
	{
		return item.worn_slot != 0 ? item.worn_slot : def.equip_position;
	}

	std::vector<int> world_runtime::copy_unique_groups(const item_definition& def, int affix_id) const
	{
		const affix_definition* admitted = affix_id != 0 ? admitted_affix_of(def, affix_id) : nullptr;
		return m_items.unique_groups_of(def, admitted != nullptr ? admitted->id : 0);
	}

	std::vector<int> world_runtime::row_unique_groups(const client_session& session,
	                                                  const hb::shared::net::inventory_item& row) const
	{
		const item_definition* def = m_items.definition_of(static_cast<int>(row.item_id));
		if (def == nullptr)
		{
			return {};
		}
		const std::optional<game::item_affix_roll> roll = item_affix_of(session, row.id);
		return copy_unique_groups(*def, roll.has_value() ? roll->affix_id : 0);
	}

	int world_runtime::owned_copies(const client_session& session, int group_id) const
	{
		int held = 0;
		for (const hb::shared::net::inventory_item& row : session.inventory)
		{
			if (is_held_on_person(row) && std::ranges::binary_search(row_unique_groups(session, row), group_id))
			{
				++held;
			}
		}
		for (const std::vector<int>& arriving : arriving_unique_groups(session))
		{
			held += std::ranges::binary_search(arriving, group_id) ? 1 : 0;
		}
		return held;
	}

	std::vector<std::vector<int>> world_runtime::arriving_unique_groups(const client_session& session) const
	{
		// a whole item taken from the warehouse is the bag's from the take, before its unit lands (HB-0896)
		std::vector<std::vector<int>> arriving_groups;
		for (const auto& [token, flight] : m_warehouse_in_flight)
		{
			if (flight.character_id != session.character_id || !flight.arriving.has_value())
			{
				continue;
			}
			const item_definition* arriving = m_items.definition_of(static_cast<int>(flight.arriving->item.item_id));
			const int arriving_affix = flight.arriving->affix.has_value() ? flight.arriving->affix->affix_id : 0;
			if (arriving != nullptr)
			{
				arriving_groups.push_back(copy_unique_groups(*arriving, arriving_affix));
			}
		}
		return arriving_groups;
	}

	int world_runtime::owned_unique_room(const client_session& session, const item_definition& def, int affix_id) const
	{
		int room = unique_room_unlimited;
		for (const int group_id : copy_unique_groups(def, affix_id))
		{
			const unique_group_definition* group = m_items.unique_group_of(group_id);
			if (group != nullptr && group->scope == game::unique_scope::owned)
			{
				room = std::min(room, std::max(0, group->max_count - owned_copies(session, group_id)));
			}
		}
		return room;
	}

	std::optional<int> world_runtime::owned_limit_breach(const client_session& session, const item_definition& def,
	                                                     int affix_id, int incoming) const
	{
		return owned_limit_breach_of(session, {{.def = &def, .affix_id = affix_id, .copies = incoming}});
	}

	std::optional<world_runtime::unique_limit> world_runtime::owned_unique_limit(std::int64_t character_id, int item_id,
	                                                                             int affix_id) const
	{
		const client_session* session = find_session_by_character(character_id);
		const item_definition* def = m_items.definition_of(item_id);
		if (session == nullptr || def == nullptr)
		{
			return std::nullopt;
		}
		const std::optional<int> group_id = owned_limit_breach(*session, *def, affix_id, 1);
		const unique_group_definition* group = group_id ? m_items.unique_group_of(*group_id) : nullptr;
		if (group == nullptr)
		{
			return std::nullopt;
		}
		return unique_limit{.group_name = group->internal_name, .max_count = group->max_count};
	}

	std::optional<int> world_runtime::owned_limit_breach_of(const client_session& session,
	                                                        const std::vector<unique_incoming>& incoming) const
	{
		std::map<int, int> adding; // owned group id -> copies the whole grant adds (sorted: the lowest id names it)
		for (const unique_incoming& entry : incoming)
		{
			if (entry.def == nullptr || entry.copies <= 0)
			{
				continue;
			}
			for (const int group_id : copy_unique_groups(*entry.def, entry.affix_id))
			{
				const unique_group_definition* group = m_items.unique_group_of(group_id);
				if (group != nullptr && group->scope == game::unique_scope::owned)
				{
					adding[group_id] += entry.copies;
				}
			}
		}
		for (const auto& [group_id, copies] : adding)
		{
			if (owned_copies(session, group_id) + copies > m_items.unique_group_of(group_id)->max_count)
			{
				return group_id;
			}
		}
		return std::nullopt;
	}

	std::optional<int> world_runtime::equip_limit_breach(const client_session& session, const item_definition& def,
	                                                     const hb::shared::net::inventory_item& equipping,
	                                                     game::equip_position target) const
	{
		const std::vector<int> groups = row_unique_groups(session, equipping);
		for (const int group_id : groups)
		{
			const unique_group_definition* group = m_items.unique_group_of(group_id);
			if (group == nullptr || group->scope != game::unique_scope::equipped)
			{
				continue;
			}
			int worn = 0;
			for (const hb::shared::net::inventory_item& row : session.inventory)
			{
				if (row.id == equipping.id || row.location != location_equipped)
				{
					continue;
				}
				const item_definition* worn_def = m_items.definition_of(static_cast<int>(row.item_id));
				if (worn_def == nullptr)
				{
					continue;
				}
				// a piece this equip takes off (the same slot, both hands, a robe and pants) does not count
				const auto worn_slot = static_cast<game::equip_position>(worn_slot_order(row, *worn_def));
				if (game::worn_pieces_clash(target, def.item_sub_type, worn_slot, worn_def->item_sub_type))
				{
					continue;
				}
				if (std::ranges::binary_search(row_unique_groups(session, row), group_id))
				{
					++worn;
				}
			}
			if (worn + 1 > group->max_count)
			{
				return group_id;
			}
		}
		return std::nullopt;
	}

	void world_runtime::send_unique_refusal(client_session& session, hb::shared::net::notice_code code, int item_id,
	                                        int group_id)
	{
		send_action_notice(session, code, static_cast<std::uint32_t>(item_id), static_cast<std::uint16_t>(group_id));
	}

	bool world_runtime::refuse_owned_limit(client_session& session, const item_definition& def, int affix_id,
	                                       int incoming)
	{
		const std::optional<int> group = owned_limit_breach(session, def, affix_id, incoming);
		if (!group.has_value())
		{
			return false;
		}
		send_unique_refusal(session, hb::shared::net::notice_code::item_unique_held, def.id, *group);
		return true;
	}

	int world_runtime::shed_unique_worn(client_session& session, write_unit& unit)
	{
		std::vector<hb::shared::net::inventory_item*> worn;
		for (hb::shared::net::inventory_item& row : session.inventory)
		{
			if (row.location == location_equipped && m_items.definition_of(static_cast<int>(row.item_id)) != nullptr)
			{
				worn.push_back(&row);
			}
		}
		const auto order_of = [this](const hb::shared::net::inventory_item* row)
		{
			return std::pair{worn_slot_order(*row, *m_items.definition_of(static_cast<int>(row->item_id))), row->id};
		};
		std::ranges::sort(worn, [&order_of](const auto* a, const auto* b) { return order_of(a) < order_of(b); });
		const std::int64_t stamp = hb::shared::util::to_db(hb::shared::util::now_unix_seconds()); // row stamp
		std::map<int, int> kept; // group id -> worn copies kept
		int shed = 0;
		for (hb::shared::net::inventory_item* row : worn)
		{
			const std::vector<int> groups = row_unique_groups(session, *row);
			const unique_group_definition* breached = nullptr;
			for (const int group_id : groups)
			{
				const unique_group_definition* group = m_items.unique_group_of(group_id);
				if (group != nullptr && kept[group_id] >= group->max_count)
				{
					breached = group;
					break;
				}
			}
			if (breached == nullptr)
			{
				for (const int group_id : groups)
				{
					++kept[group_id];
				}
				continue;
			}
			// A worn row already counts against the bag, so taking it off always fits (the PM's E.2 ruling, 2026-11-04).
			unequip_item(session, *row, unequip_cause::load_fixup);
			unit.ops.push_back(item_row_update(row->id, {{"location", static_cast<std::int64_t>(location_inventory)},
			                                               {"worn_slot", std::int64_t{0}},
			                                               {"last_updated", stamp}}));
			if (breached->scope == game::unique_scope::equipped)
			{
				session.unique_moved.push_back({.item_id = row->item_id,
				                                .group_id = breached->id,
				                                .code = hb::shared::net::notice_code::unique_unequipped});
			}
			session.special_items_stale = true; // the settle tells the move and the worn ability again
			log::info("unique: character {} wore row {} (item {}) past unique group '{}' (limit {}) - moved to the bag",
			          session.character_id, row->id, row->item_id, breached->internal_name, breached->max_count);
			++shed;
		}
		return shed;
	}

	std::size_t world_runtime::mail_unique_extras(client_session& session)
	{
		namespace loc = hb::shared::game::loc_reference;
		if (!session.mail_loaded)
		{
			return 0; // the inbox load runs it
		}
		// HB-0845: a unit that added to the bag may still be refused and put its row back elsewhere; mailing that row
		// now would leave it in two places. The next reload or login runs this again.
		if (!items_may_leave(session, "unique letter home"))
		{
			return 0;
		}
		// worn copies are kept first (by slot), then the bag's by row id: the oldest stays
		std::vector<const hb::shared::net::inventory_item*> held;
		for (const hb::shared::net::inventory_item& row : session.inventory)
		{
			if (is_held_on_person(row) && m_items.definition_of(static_cast<int>(row.item_id)) != nullptr)
			{
				held.push_back(&row);
			}
		}
		const auto order_of = [this](const hb::shared::net::inventory_item* row)
		{
			const bool in_bag = row->location != location_equipped;
			const int slot = in_bag ? 0 : worn_slot_order(*row, *m_items.definition_of(static_cast<int>(row->item_id)));
			return std::tuple{in_bag, slot, row->id};
		};
		std::ranges::sort(held, [&order_of](const auto* a, const auto* b) { return order_of(a) < order_of(b); });
		std::map<int, int> kept; // owned group id -> copies kept
		// a whole item still arriving from the warehouse is the bag's already (owned_copies counts it): it is kept.
		// A guard only: a warehouse take holds the character, so items_may_leave above already returned.
		for (const std::vector<int>& arriving : arriving_unique_groups(session))
		{
			for (const int group_id : arriving)
			{
				++kept[group_id];
			}
		}
		std::vector<std::pair<hb::shared::net::inventory_item, const unique_group_definition*>> leaving;
		for (const hb::shared::net::inventory_item* row : held)
		{
			std::vector<const unique_group_definition*> owned;
			for (const int group_id : row_unique_groups(session, *row))
			{
				const unique_group_definition* group = m_items.unique_group_of(group_id);
				if (group != nullptr && group->scope == game::unique_scope::owned)
				{
					owned.push_back(group);
				}
			}
			const auto over = std::ranges::find_if(owned, [&kept](const unique_group_definition* group)
			                                       { return kept[group->id] >= group->max_count; });
			const item_definition& def = *m_items.definition_of(static_cast<int>(row->item_id));
			const bool may_go = row->location != location_equipped && mail_item_may_travel(def, *row, true) &&
			                    !(is_whole_held(session, *row) && item_frozen(uiid_of(*row)));
			if (over != owned.end() && may_go)
			{
				leaving.emplace_back(*row, *over);
				continue;
			}
			if (over != owned.end())
			{
				log::warning("unique: character {} holds row {} (item {}) past unique group '{}' but it may not travel "
				             "now - it stays",
				             session.character_id, row->id, row->item_id, (*over)->internal_name);
			}
			for (const unique_group_definition* group : owned)
			{
				++kept[group->id];
			}
		}
		std::size_t letters = 0;
		for (const auto& [row, group] : leaving)
		{
			const item_definition& def = *m_items.definition_of(static_cast<int>(row.item_id));
			const std::optional<std::string> subject = loc::build({.key = std::string(unique_letter_subject_key)});
			const std::optional<std::string> body = loc::build(
				{.key = std::string(unique_letter_body_key),
				 .arguments = {{.name = "item", .kind = loc::argument_kind::item, .value = def.item_name},
				               {.name = "group", .kind = loc::argument_kind::unique_group, .value = group->internal_name},
				               {.name = "n", .kind = loc::argument_kind::integer, .value = std::to_string(group->max_count)}}});
			if (!subject.has_value() || !body.has_value())
			{
				log::error("unique: item '{}' or group '{}' breaks the loc reference grammar - row {} of character {} "
				           "stays",
				           def.item_name, group->internal_name, row.id, session.character_id);
				continue;
			}
			log::warning("unique: character {} holds row {} (item '{}') past unique group '{}' (limit {}) - mailed home",
			             session.character_id, row.id, def.item_name, group->internal_name, group->max_count);
			letters += mail_bag_rows_home(session, {row}, *subject, *body);
			session.unique_moved.push_back(
				{.item_id = row.item_id, .group_id = group->id, .code = hb::shared::net::notice_code::unique_mailed});
			session.special_items_stale = true;
		}
		return letters;
	}

} // namespace hb::server
