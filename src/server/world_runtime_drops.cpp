#include "world_runtime.h"

#include "shared/game/affix.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// HB-0875: what a slain creature drops - the passes, the rarest-first list rolls, the affix and gold rolls, and the
// clockwise spiral the drops land on (plans/creature_drops.md 4). Members declared in world_runtime.h.

namespace hb::server
{

	namespace
	{
		namespace game = hb::shared::game;

		// Each spiral ring r holds 8r tiles: four sides of 2r, walked east, south, west, north.
		constexpr int ring_sides = 4;
		constexpr int side_span_per_ring = 2;
		constexpr int south_side = 1; // the side ordinals past the east one (0)
		constexpr int west_side = 2;
		constexpr int north_side = 3;
		constexpr int corpse_index = 0;
		constexpr int sides_of_span = 2; // a ring limit counts tiles on both sides of the corpse
		constexpr int centre_tile = 1;   // the corpse's own tile
		// An affixed or non-stacking copy lands as one unit (an affixed copy never stacks: affix_copy_quantity).
		constexpr int single_copy = affix_copy_quantity;
	}

	game::tile_coord world_runtime::drop_spiral_offset(int index)
	{
		if (index <= corpse_index)
		{
			return {0, 0};
		}
		// ring r starts at index (2r - 1)^2: every tile of the rings inside it, the corpse's included
		int ring = 1;
		int first = 1;
		while (index >= first + ring_sides * side_span_per_ring * ring)
		{
			first += ring_sides * side_span_per_ring * ring;
			++ring;
		}
		const int side = side_span_per_ring * ring;
		const int along = index - first;
		if (along < south_side * side)
		{
			return {ring, 1 - ring + along}; // east side, going south
		}
		if (along < west_side * side)
		{
			return {ring - 1 - (along - south_side * side), ring}; // south side, going west
		}
		if (along < north_side * side)
		{
			return {-ring, ring - 1 - (along - west_side * side)}; // west side, going north
		}
		return {1 - ring + (along - north_side * side), -ring}; // north side, going east
	}

	int world_runtime::drop_spiral_tile_count(int ring_limit)
	{
		const int span = sides_of_span * std::max(0, ring_limit) + centre_tile;
		return span * span;
	}

	std::optional<int> world_runtime::find_drop_tile(int cursor, int ring_limit,
	                                                 const std::function<bool(game::tile_coord)>& usable)
	{
		const int count = drop_spiral_tile_count(ring_limit);
		for (int index = std::max(cursor, corpse_index); index < count; ++index)
		{
			if (usable(drop_spiral_offset(index)))
			{
				return index;
			}
		}
		return std::nullopt;
	}

	int world_runtime::roll_gold_amount(const creature_template& tmpl, double chance_multiplier, const drop_draw& draw)
	{
		if (tmpl.gold_drop_chance <= 0 || tmpl.gold_drop_max <= 0)
		{
			return 0;
		}
		if (!drop_chance_hits(scaled_drop_chance(tmpl.gold_drop_chance, chance_multiplier), draw))
		{
			return 0;
		}
		return draw(tmpl.gold_drop_min, tmpl.gold_drop_max);
	}

	bool world_runtime::place_creature_drop(drop_walk& walk, const drop_copy& copy, write_unit& unit)
	{
		const game::map_data* map = m_maps.map_of(walk.map_id);
		const item_definition* def = m_items.definition_of(copy.item_id);
		if (map == nullptr || def == nullptr)
		{
			++walk.lost; // the map, or the item since a reload, is gone: the copy is skipped
			return false;
		}
		if (is_whole(*def, copy.affix.has_value()) && copy.quantity > 1)
		{
			// HB-0885: whole units walk the spiral one by one, each its own row and id, so a full tile loses none
			drop_copy one = copy;
			one.quantity = 1;
			bool placed_any = false;
			for (int unit_index = 0; unit_index < copy.quantity; ++unit_index)
			{
				placed_any = place_creature_drop(walk, one, unit) || placed_any;
			}
			return placed_any;
		}
		while (true)
		{
			const std::optional<int> index = find_drop_tile(walk.cursor, m_combat.drops.spiral_ring_limit,
			                                                [&](game::tile_coord offset)
			                                                {
				                                                return map->is_passable(walk.corpse_x + offset.x,
				                                                                        walk.corpse_y + offset.y);
			                                                });
			if (!index.has_value())
			{
				++walk.lost;
				return false;
			}
			const game::tile_coord offset = drop_spiral_offset(*index);
			const int x = walk.corpse_x + offset.x;
			const int y = walk.corpse_y + offset.y;
			// Open loot: no owner, so no owner window. HB-0885: dropped by this creature, made by the game.
			item_identity identity;
			identity.creation = {.kind = item_origin_kind::creature_drop, .ref = walk.creature_id};
			const std::uint32_t placed = spawn_ground_item(walk.map_id, x, y, *def, copy.quantity,
			                                               fresh_durability(*def, copy.affix), std::nullopt, unit, 0,
			                                               copy.affix, identity);
			walk.cursor = *index + 1; // a full tile is passed over too, and so is the tile just filled
			if (placed != 0)
			{
				++walk.placed;
				if (!copy.affix.has_value())
				{
					ledger_mint(unit, ground_of(placed), def->id, copy.quantity, ledger_source::creature_drop); // HB-0887
				}
				return true;
			}
		}
	}

	std::vector<world_runtime::drop_copy> world_runtime::roll_drop_list_copies(const drop_list* list,
	                                                                           std::string_view creature_name)
	{
		std::vector<drop_copy> copies;
		if (list == nullptr)
		{
			return copies;
		}
		const drop_draw draw = [this](int low, int high) { return m_drop_roll.range(low, high); };
		const std::optional<drop_grant> grant =
			drop_list_catalog::roll(*list, m_combat.drops.item_chance_multiplier, draw);
		if (!grant.has_value())
		{
			return copies;
		}
		const int item_id = static_cast<int>(grant->item_id);
		const item_definition* def = m_items.definition_of(item_id);
		if (def == nullptr)
		{
			log::warning("creature drops: item {} of '{}' has no definition (skipped)", grant->item_id, creature_name);
			return copies;
		}
		const affix_store_definition* store =
			def->affix_store_id != 0 ? m_items.affix_store_of(def->affix_store_id) : nullptr;
		const int cap = stack_cap(*def);
		// No more copies than the spiral has tiles: the rest could only be lost.
		const int copy_limit = drop_spiral_tile_count(m_combat.drops.spiral_ring_limit);
		if (store == nullptr && cap > 1)
		{
			// a stack above the item's max_stack lands as several full stacks and the remainder
			for (int left = grant->qty; left > 0 && std::cmp_less(copies.size(), copy_limit); left -= cap)
			{
				copies.push_back({.item_id = item_id, .quantity = std::min(left, cap)});
			}
			return copies;
		}
		// an affixed or non-stacking copy is one unit each, an affix rolled for each
		for (int copy = 0; copy < std::min(grant->qty, copy_limit); ++copy)
		{
			copies.push_back({.item_id = item_id,
			                  .quantity = single_copy,
			                  .affix = store != nullptr ? roll_affix_from(*store, *def)
			                                            : std::optional<game::item_affix_roll>{}});
		}
		return copies;
	}

	std::size_t world_runtime::roll_creature_drops(const npc& creature, const client_session* killer, double now)
	{
		const creature_template* tmpl = m_creatures.template_of(creature.creature_id);
		// 1999 NpcDeadItemGenerator: a player's kill only, never a summon's corpse; GM /spawn creatures do drop
		if (killer == nullptr || tmpl == nullptr || tmpl->drops_nothing || creature.is_summon() ||
		    m_maps.map_of(creature.map_id) == nullptr)
		{
			return 0;
		}
		const drop_config& dials = m_combat.drops;
		const drop_draw draw = [this](int low, int high) { return m_drop_roll.range(low, high); };
		const drop_list* primary = m_creatures.drop_lists().list_of(tmpl->primary_drop_list_id);
		const drop_list* secondary = m_creatures.drop_lists().list_of(tmpl->secondary_drop_list_id);
		const int gold_id = m_items.gold_item_id();
		const bool gold_known = m_items.definition_of(gold_id) != nullptr;
		if (!gold_known && !m_drop_gold_missing_logged)
		{
			// the items load refuses a boot without its one gold row, so only a broken catalog reaches this
			log::error("creature drops: no gold item in the items catalog - creatures drop no gold");
			m_drop_gold_missing_logged = true;
		}

		// Every pass's primary and gold land now; its secondary is rolled now too (against the catalog serving at
		// death) and waits for the one landing (plan 4.5a).
		pending_secondary_drop pending;
		pending.corpse_id = creature.entity.id();
		pending.creature_name = tmpl->internal_name;
		pending.walk = {.map_id = creature.map_id,
		                .corpse_x = creature.entity.tile_x(),
		                .corpse_y = creature.entity.tile_y(),
		                .cursor = corpse_index,
		                .creature_id = static_cast<std::int64_t>(creature.creature_id)};
		drop_walk& walk = pending.walk;
		write_unit unit = atomic_unit(unit_creature_drop);
		const std::uint32_t first_pile = m_next_ground_item_id; // HB-0845: a refused drop leaves the ground
		const int passes = draw(tmpl->drop_passes_min, tmpl->drop_passes_max);
		for (int pass = 0; pass < passes; ++pass)
		{
			for (const drop_copy& copy : roll_drop_list_copies(primary, tmpl->internal_name))
			{
				static_cast<void>(place_creature_drop(walk, copy, unit));
			}
			for (drop_copy& copy : roll_drop_list_copies(secondary, tmpl->internal_name))
			{
				pending.copies.push_back(std::move(copy));
			}
			const int amount = roll_gold_amount(*tmpl, dials.gold_chance_multiplier, draw);
			if (amount > 0 && gold_known)
			{
				static_cast<void>(place_creature_drop(walk, {.item_id = gold_id, .quantity = amount}, unit));
			}
		}
		if (!unit.ops.empty())
		{
			undo_piles_on_refusal(unit, first_pile);
			m_persistence.enqueue(std::move(unit));
		}
		const std::size_t placed = walk.placed;
		if (walk.lost > 0)
		{
			log::warning("creature drops: '{}' {} lost {} drop(s) at {} ({},{}): no free tile inside the spiral",
			             tmpl->internal_name, creature.entity.id(), walk.lost, m_maps.label_of(walk.map_id), walk.corpse_x,
			             walk.corpse_y);
		}
		if (!pending.copies.empty())
		{
			const int delay_ms = draw(dials.secondary_delay_min_ms, dials.secondary_delay_max_ms);
			pending.land_at = now + delay_ms / hb::shared::units::milliseconds_per_second;
			pending.walk.placed = 0;
			pending.walk.lost = 0;
			m_pending_secondary_drops.push_back(std::move(pending));
		}
		return placed;
	}

	void world_runtime::land_secondary_drops(double now)
	{
		for (auto pending = m_pending_secondary_drops.begin(); pending != m_pending_secondary_drops.end();)
		{
			if (pending->land_at > now)
			{
				++pending;
				continue;
			}
			// The tiles are judged now: what landed or moved since the death is respected, and the walk goes on
			// from the cursor the death left. The corpse, the killer and the map's creatures are not needed.
			write_unit unit = atomic_unit(unit_creature_drop);
			const std::uint32_t first_pile = m_next_ground_item_id; // HB-0845
			for (const drop_copy& copy : pending->copies)
			{
				static_cast<void>(place_creature_drop(pending->walk, copy, unit));
			}
			if (!unit.ops.empty())
			{
				undo_piles_on_refusal(unit, first_pile);
				m_persistence.enqueue(std::move(unit));
			}
			if (pending->walk.lost > 0)
			{
				log::warning("creature drops: '{}' {} lost {} secondary drop(s) at {} ({},{}): no free tile inside the spiral",
				             pending->creature_name, pending->corpse_id, pending->walk.lost,
				             m_maps.label_of(pending->walk.map_id), pending->walk.corpse_x, pending->walk.corpse_y);
			}
			pending = m_pending_secondary_drops.erase(pending);
		}
	}

	bool world_runtime::corpse_awaits_drops(std::uint32_t corpse_id) const
	{
		return std::ranges::any_of(m_pending_secondary_drops, [corpse_id](const pending_secondary_drop& pending)
		                           { return pending.corpse_id == corpse_id; });
	}

} // namespace hb::server
