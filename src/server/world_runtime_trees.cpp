#include "world_runtime.h"

#include "shared/game/gameobject.h"
#include "shared/game/profession.h"
#include "schema/models/models.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

// Wood Gathering's trees (HB-0750): every static map tree whose type has a resource rule is struck like an ore node,
// but yields logs instead of rolling a harvest chance. A felled tree streams as a stump, keeps its tiles blocked
// and returns at its own spot after tree_respawn_seconds. Tree state is never stored: a restart stands every tree back up
// with fresh logs. Members in world_runtime.h.

namespace hb::server
{

	void world_runtime::seed_tree_nodes()
	{
		// a type that lost its rule in a catalog swap is no longer struck
		std::erase_if(m_resource_nodes, [this](const auto& node)
		{
			if (node.second.tree_map_id == no_map_id)
			{
				return false;
			}
			const map_object_instance* object = m_maps.object_on(node.second.tree_map_id, node.first);
			const gameobject_definition* definition =
				object != nullptr ? m_maps.gameobject_of(object->gameobject_id) : nullptr;
			return definition == nullptr || !definition->resource.has_value();
		});
		std::size_t standing = 0;
		for (const static_resource_node& node : m_maps.static_resource_nodes())
		{
			if (m_maps.is_felled(node.object_id))
			{
				continue; // its state is made when it returns
			}
			++standing;
			if (m_resource_nodes.contains(node.object_id))
			{
				continue; // a swap keeps a standing tree's logs and its log in progress
			}
			const map_object_instance* object = m_maps.object_on(node.map_id, node.object_id);
			const gameobject_definition* definition =
				object != nullptr ? m_maps.gameobject_of(object->gameobject_id) : nullptr;
			if (definition != nullptr && definition->resource.has_value())
			{
				m_resource_nodes.insert_or_assign(node.object_id, fresh_tree_state(node.map_id, *definition->resource));
			}
		}
		log::info("trees: {} strikable static tree(s) standing, {} felled", standing, m_felled_trees.size());
	}

	world_runtime::resource_node_state world_runtime::fresh_tree_state(std::int64_t map_id,
	                                                                  const gameobject_resource_rule& rule)
	{
		namespace game = hb::shared::game;
		resource_node_state state;
		state.tree_map_id = map_id;
		state.hits_left = roll_resource_charges(rule, game::wood_logs_min);
		state.log_draw = m_roll.range(0, game::wood_log_draw_scale - 1);
		return state;
	}

	void world_runtime::land_tree_strike(client_session& session, const pending_swing& swing,
	                                     const resource_strike_gates& gates, resource_node_state& node_state, double now)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		// Every striker's landed strikes count toward the one log in progress; the strike that reaches the count the
		// log's draw asks of this striker's skill cuts it, for whoever landed it (user 2026-10-27).
		++node_state.log_strikes;
		const bool log_due = node_state.log_strikes >= game::wood_strikes_per_log(gates.skill, node_state.log_draw);
		using damage_type = decltype(net::swing_resolution::damage);
		damage_type logs_spent = 0;
		std::optional<resource_drop> drop;
		if (log_due && !gates.rule->yields.empty())
		{
			drop = resource_drop{
				.permille = hb::shared::schema::models::drop_chance_permille_max,
				.grants = m_maps.gameobjects().drop_tables().roll(gates.rule->yields.front().drop_table_id, m_roll)};
		}
		// as mining: an empty grant spends no log, so the next strike rolls the table again
		if (drop.has_value() && !drop->grants.empty())
		{
			logs_spent = static_cast<damage_type>(game::resource_strike_charges);
			node_state.hits_left -= game::resource_strike_charges;
			node_state.log_strikes = 0;
			node_state.log_draw = m_roll.range(0, game::wood_log_draw_scale - 1);
		}
		const bool felled = node_state.hits_left <= 0;
		const std::int64_t gameobject_id = gates.node->gameobject_id;
		broadcast_swing_resolution(net::swing_resolution{.attacker_id = session.entity.id(),
		                                                 .target_id = swing.target_id,
		                                                 .outcome = net::swing_outcome::landed,
		                                                 .attack_type = swing.attack_type,
		                                                 .damage = logs_spent,
		                                                 .killed = static_cast<std::uint8_t>(felled)});
		// The log reaches the ground after the resolution, so clients see the blow before the drop.
		if (logs_spent > 0)
		{
			place_resource_drop(session, *drop, gameobject_id);
		}
		train_and_wear(session, gates);
		if (felled)
		{
			deplete_resource_node(swing.target_id, now); // object_vanished after the resolution
		}
	}

	bool world_runtime::fell_tree(std::uint32_t object_id, std::int64_t map_id, double now)
	{
		namespace game = hb::shared::game;
		if (!m_maps.fell_static_object(object_id).has_value())
		{
			return false;
		}
		restream_objects_on(map_id); // object_appeared felled=1 (the stump) to everyone who knew it
		m_felled_trees.push_back(
			felled_tree{.object_id = object_id, .map_id = map_id, .due_seconds = now + game::tree_respawn_seconds});
		return true;
	}

	void world_runtime::tick_felled_trees(double now)
	{
		for (std::size_t index = 0; index < m_felled_trees.size();)
		{
			const felled_tree tree = m_felled_trees[index];
			if (tree.due_seconds > now)
			{
				++index;
				continue;
			}
			const map_object_instance* object = m_maps.object_on(tree.map_id, tree.object_id);
			const gameobject_definition* definition =
				object != nullptr ? m_maps.gameobject_of(object->gameobject_id) : nullptr;
			// The stump kept its tiles blocked, so nothing can be walled in: no body, item or object check. A type
			// gone from the catalog still stands back up, so no placement stays a stump with no entry waiting.
			if (m_maps.restore_static_object(tree.object_id))
			{
				if (definition != nullptr && definition->resource.has_value())
				{
					m_resource_nodes.insert_or_assign(tree.object_id, fresh_tree_state(tree.map_id, *definition->resource));
				}
				restream_objects_on(tree.map_id); // object_appeared felled=0, the same instance id
			}
			m_felled_trees[index] = m_felled_trees.back();
			m_felled_trees.pop_back();
		}
	}

	double world_runtime::rebuild_regions_of(std::int64_t map_id, region_rebuild_report report)
	{
		const auto tiles = m_map_data_by_id.find(map_id);
		if (tiles == m_map_data_by_id.end() || tiles->second == nullptr)
		{
			return 0.0;
		}
		const double started = monotonic_seconds();
		m_regions_by_id[map_id].build(map_passability(*tiles->second), tiles->second->width, tiles->second->height);
		const double took = monotonic_seconds() - started;
		if (report == region_rebuild_report::past_threshold && took > region_rebuild_report_seconds)
		{
			log::warning("trees: map {} path regions rebuilt in {:.2f} ms, over the {:.0f} ms report line", map_id,
			             took * hb::shared::units::milliseconds_per_second,
			             region_rebuild_report_seconds * hb::shared::units::milliseconds_per_second);
		}
		return took;
	}

} // namespace hb::server
