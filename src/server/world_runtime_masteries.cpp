#include "world_runtime.h"

#include "persistence_player.h"

#include "shared/util/log.h"

#include "shared/game/item.h"
#include "shared/game/ranged_attack.h"
#include "shared/game/skill_curve.h"
#include "shared/game/spell.h"
#include "shared/game/swing_mastery.h"

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <format>
#include <limits>
#include <string>
#include <utility>
#include <vector>

// The world runtime's masteries (HB-0489, skills plan sect. 7.7): the roster, the character's values, and the one
// write path. Members declared in world_runtime.h.

namespace hb::server
{

	namespace
	{
		// The shared swing rule's view of an item definition; the callers skip a broken item before asking.
		hb::shared::game::swing_item swing_item_of(const item_definition& def, bool broken)
		{
			return {.held = true,
			        .item_type = def.item_type,
			        .damage_max = def.damage_max,
			        .mastery_id = def.mastery_id,
			        .ranged = hb::shared::game::is_ranged_weapon(def.item_type, def.ammo_sub_type),
			        .broken = broken};
		}
	} // namespace

	void world_runtime::load_mastery_roster()
	{
		namespace net = hb::shared::net;
		m_mastery_roster = net::parse_masteries_blob(m_cache.structure_bytes(net::cache_resource::masteries));
	}

	const hb::shared::net::mastery_cache_row* world_runtime::mastery_of(int mastery_id) const
	{
		const auto found = std::ranges::find_if(m_mastery_roster, [mastery_id](const hb::shared::net::mastery_cache_row& row)
		                                        { return row.id == mastery_id; });
		return found != m_mastery_roster.end() ? &*found : nullptr;
	}

	bool world_runtime::item_masteries_resolve(std::string& fault) const
	{
		for (const auto& [id, item] : m_items.definitions())
		{
			if (item.mastery_id != hb::shared::net::mastery_not_applicable && mastery_of(item.mastery_id) == nullptr)
			{
				fault = std::format("items: '{}' (id {}) names mastery_id {}, which masteries has no row for",
				                    item.item_name, item.id, item.mastery_id);
				return false;
			}
		}
		return true;
	}

	bool world_runtime::item_effects_resolve(const item_service& items, const spell_service& spells, std::string& fault)
	{
		namespace game = hb::shared::game;
		const int cast_on_attack = static_cast<int>(game::item_effect::cast_on_attack);
		const int on_attack = static_cast<int>(game::effect_trigger::on_attack);
		const int grants_spell = static_cast<int>(game::item_effect::grants_spell_while_equipped);
		const int on_equip = static_cast<int>(game::effect_trigger::on_equip);
		for (const auto& [id, item] : items.definitions())
		{
			for (const int effect_id : item.effect_ids)
			{
				if (effect_id == game::no_item_effect)
				{
					continue;
				}
				const effect_definition* effect = items.effect_of(effect_id);
				if (effect == nullptr)
				{
					fault = std::format("items: '{}' (id {}) names effect {}, which item_effects has no row for",
					                    item.item_name, item.id, effect_id);
					return false;
				}
				if ((effect->kind == cast_on_attack) != (effect->trigger == on_attack))
				{
					fault = std::format("items: '{}' (id {}) effect {} pairs kind {} with trigger {}; cast_on_attack and "
					                    "on_attack go only together",
					                    item.item_name, item.id, effect->id, effect->kind, effect->trigger);
					return false;
				}
				if (effect->kind == grants_spell && (effect->trigger != on_equip || !item.is_equippable))
				{
					fault = std::format("items: '{}' (id {}) effect {} grants a spell with trigger {}; "
					                    "grants_spell_while_equipped needs on_equip on an equippable item",
					                    item.item_name, item.id, effect->id, effect->trigger);
					return false;
				}
				if (effect->kind == cast_on_attack &&
				    !game::is_melee_weapon_slot(static_cast<game::equip_position>(item.equip_position)))
				{
					fault = std::format("items: '{}' (id {}) casts on attack from equip position {}, not a melee weapon "
					                    "slot",
					                    item.item_name, item.id, item.equip_position);
					return false;
				}
				if (effect->kind != cast_on_attack && effect->kind != grants_spell &&
				    effect->kind != static_cast<int>(game::item_effect::cast_on_self))
				{
					continue;
				}
				const spell_definition* spell = spells.definition_of(effect->spell_id);
				if (spell == nullptr || spell->behaviour == static_cast<int>(game::spell_behaviour::unimplemented))
				{
					fault = std::format("items: '{}' (id {}) effect {} casts spell {}, which is not castable",
					                    item.item_name, item.id, effect->id, effect->spell_id);
					return false;
				}
			}
		}
		return true;
	}

	void world_runtime::load_character_masteries(client_session& session, const std::vector<stored_mastery>& masteries)
	{
		session.masteries.clear();
		for (const stored_mastery& row : masteries)
		{
			const auto mastery_id = static_cast<int>(row.mastery_id);
			if (mastery_id == hb::shared::net::mastery_not_applicable)
			{
				continue; // never a character's mastery (HB-0490)
			}
			if (mastery_of(mastery_id) == nullptr)
			{
				log::warning("masteries: character {} holds mastery id {}, which the roster did not load - kept in the "
				             "table, not served",
				             session.character_id, mastery_id);
				continue;
			}
			session.masteries.push_back(hb::shared::net::character_mastery_entry{
				.mastery_id = static_cast<std::uint8_t>(mastery_id),
				.mastery = static_cast<std::uint8_t>(
					std::clamp<std::int64_t>(row.mastery, 0, hb::shared::net::mastery_max)),
				.progress = static_cast<std::uint32_t>(
					std::clamp<std::int64_t>(row.progress, 0, std::numeric_limits<std::uint32_t>::max()))});
		}
		std::ranges::sort(session.masteries, {}, &hb::shared::net::character_mastery_entry::mastery_id);
	}

	void world_runtime::send_character_masteries(client_session& session)
	{
		hb::shared::net::character_masteries message;
		message.masteries = session.masteries;
		session.conn.queue_message(message.serialize());
	}

	bool world_runtime::set_mastery(client_session& session, int mastery_id, int mastery, std::uint32_t progress)
	{
		if (mastery_of(mastery_id) == nullptr)
		{
			return false;
		}
		const auto value = static_cast<std::uint8_t>(std::clamp<int>(mastery, 0, hb::shared::net::mastery_max));
		hb::shared::net::character_mastery_entry& held = held_mastery(session, mastery_id);
		held.mastery = value;
		held.progress = progress;
		session.masteries_unsaved.erase(static_cast<std::uint8_t>(mastery_id)); // this write carries it
		write_unit unit = atomic_unit(unit_mastery_set);
		unit.ops.push_back(mastery_row_overwrite(session.character_id, mastery_id, value, progress));
		enqueue_player_unit(session.character_id, std::move(unit));
		send_character_masteries(session);
		invalidate_combat_profile(session); // HB-0770: hit ratio and block chance read the masteries
		return true;
	}

	hb::shared::net::character_mastery_entry& world_runtime::held_mastery(client_session& session, int mastery_id)
	{
		const auto id = static_cast<std::uint8_t>(mastery_id);
		const auto held =
			std::ranges::find(session.masteries, id, &hb::shared::net::character_mastery_entry::mastery_id);
		if (held != session.masteries.end())
		{
			return *held;
		}
		const auto at =
			std::ranges::upper_bound(session.masteries, id, {}, &hb::shared::net::character_mastery_entry::mastery_id);
		return *session.masteries.insert(at, hb::shared::net::character_mastery_entry{.mastery_id = id});
	}

	std::uint32_t world_runtime::mastery_step_cost(int from_mastery, int top_step_cost)
	{
		// HB-0645: the curve is shared with professions (shared/game/skill_curve.h); masteries span 0..100.
		return hb::shared::game::skill_step_cost(mastery_curve, from_mastery, top_step_cost);
	}

	world_runtime::mastery_advance world_runtime::advance_mastery(int mastery, std::uint32_t progress,
	                                                             std::uint32_t units, int top_step_cost)
	{
		const hb::shared::game::skill_advance after =
			hb::shared::game::advance_skill(mastery_curve, mastery, progress, units, top_step_cost);
		return mastery_advance{.mastery = after.value, .progress = after.progress};
	}

	void world_runtime::load_mastery_step_costs(hb::shared::db::database& world)
	{
		m_mastery_top_step_cost.clear();
		const hb::shared::db::row_set rows = world.select_rows("masteries", {"id", "top_step_cost"}, {});
		if (world.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			throw std::runtime_error("masteries: top_step_cost could not be read (world migration 0052 required)");
		}
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			m_mastery_top_step_cost[static_cast<int>(row.int64(0))] = static_cast<int>(row.int64(1));
		}
		for (const hb::shared::net::mastery_cache_row& mastery : m_mastery_roster)
		{
			const auto found = m_mastery_top_step_cost.find(mastery.id);
			if (found == m_mastery_top_step_cost.end() || found->second <= 0)
			{
				throw std::runtime_error(std::format("masteries: '{}' (id {}) has no positive top_step_cost",
				                                     mastery.internal_name, mastery.id));
			}
		}
	}

	bool world_runtime::raise_mastery(client_session& session, int mastery_id, std::uint32_t units)
	{
		const auto cost = m_mastery_top_step_cost.find(mastery_id);
		if (units == 0 || mastery_of(mastery_id) == nullptr || cost == m_mastery_top_step_cost.end())
		{
			return false;
		}
		hb::shared::net::character_mastery_entry& held = held_mastery(session, mastery_id);
		const mastery_advance after = advance_mastery(held.mastery, held.progress, units, cost->second);
		const std::uint8_t before_mastery = held.mastery;
		if (after.mastery == held.mastery && after.progress == held.progress)
		{
			return false; // already at 100: nothing moved, nothing to send
		}
		held.mastery = static_cast<std::uint8_t>(after.mastery);
		held.progress = after.progress;
		session.masteries_unsaved.insert(held.mastery_id);
		session.masteries_unsent = true;
		if (after.mastery != static_cast<int>(before_mastery))
		{
			invalidate_combat_profile(session); // HB-0770: hit ratio and block chance read the masteries
		}
		return true;
	}

	int world_runtime::mastery_value(const client_session& session, int mastery_id) const
	{
		const auto found = std::ranges::find_if(session.masteries,
		                                        [mastery_id](const hb::shared::net::character_mastery_entry& held)
		                                        { return held.mastery_id == mastery_id; });
		return found != session.masteries.end() ? static_cast<int>(found->mastery) : 0;
	}

	int world_runtime::mastery_for_gain(mastery_gain_type gain, int element) const
	{
		for (const hb::shared::net::mastery_cache_row& row : m_mastery_roster)
		{
			if (row.gain_type != static_cast<std::uint8_t>(gain))
			{
				continue;
			}
			if (element == any_element || row.element == element)
			{
				return row.id;
			}
		}
		return no_mastery;
	}

	int world_runtime::melee_mastery_of(const client_session& session) const
	{
		// The weapon roll_swing_damage swings: worn, unbroken, melee, with damage.
		for (const hb::shared::net::inventory_item& worn : session.inventory)
		{
			if (worn.location != location_equipped || (worn.max_durability > 0 && worn.current_durability == 0))
			{
				continue;
			}
			const item_definition* weapon = m_items.definition_of(static_cast<int>(worn.item_id));
			// Melee only here: the bow is not drawn (bow_drawn false), the shared rule picks the swinging weapon.
			if (weapon != nullptr && hb::shared::game::trains_swing(swing_item_of(*weapon, false), false))
			{
				return weapon->mastery_id;
			}
		}
		return hand_to_hand_mastery_id;
	}

	bool world_runtime::critical_mastery_full(const client_session& session, const item_definition* bow) const
	{
		const int mastery_id =
			bow != nullptr ? hb::shared::game::swing_mastery_id(swing_item_of(*bow, false), true) : melee_mastery_of(session);
		return hb::shared::game::critical_mastery_full(mastery_value(session, mastery_id));
	}

	const item_definition* world_runtime::equipped_shield(const client_session& session) const
	{
		for (const hb::shared::net::inventory_item& worn : session.inventory)
		{
			if (worn.location != location_equipped)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(worn.item_id));
			if (def != nullptr && def->item_sub_type == static_cast<int>(hb::shared::game::item_sub_type::shield))
			{
				return def;
			}
		}
		return nullptr;
	}

	void world_runtime::note_blow_on_shield(client_session& victim)
	{
		// Gain 1 (block): a hit through the shield is an attempt; a blocked blow is note_blow_blocked's +2.
		if (const item_definition* shield = equipped_shield(victim))
		{
			static_cast<void>(raise_mastery(victim, shield->mastery_id, mastery_units_attempt));
		}
	}

	void world_runtime::note_blow_blocked(client_session& victim)
	{
		if (const item_definition* shield = equipped_shield(victim))
		{
			static_cast<void>(raise_mastery(victim, shield->mastery_id, mastery_units_success));
		}
	}

	void world_runtime::note_spell_resist(client_session& victim, int element, bool resisted)
	{
		const int mastery_id = mastery_for_gain(mastery_gain_type::element_resist, element);
		if (mastery_id != no_mastery)
		{
			static_cast<void>(
				raise_mastery(victim, mastery_id, resisted ? mastery_units_success : mastery_units_attempt));
		}
	}

	void world_runtime::flush_mastery_sends()
	{
		for (client_session& session : m_clients)
		{
			if (session.masteries_unsent)
			{
				session.masteries_unsent = false;
				send_character_masteries(session);
			}
		}
	}

	void world_runtime::take_mastery_progress(client_session& session, write_unit& unit)
	{
		for (const hb::shared::net::character_mastery_entry& held : session.masteries)
		{
			if (session.masteries_unsaved.contains(held.mastery_id))
			{
				unit.ops.push_back(
					mastery_row_overwrite(session.character_id, held.mastery_id, held.mastery, held.progress));
			}
		}
		session.masteries_unsaved.clear();
	}

	void world_runtime::flush_mastery_progress()
	{
		for (client_session& session : m_clients)
		{
			if (!session.entered || session.character_id == 0 || session.masteries_unsaved.empty())
			{
				continue;
			}
			write_unit unit = atomic_unit(unit_mastery_set);
			take_mastery_progress(session, unit);
			enqueue_player_unit(session.character_id, std::move(unit));
		}
	}

} // namespace hb::server
