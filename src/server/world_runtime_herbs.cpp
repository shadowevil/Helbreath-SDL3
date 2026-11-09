#include "world_runtime.h"

#include "persistence_player.h"

#include "shared/game/direction.h"
#include "shared/game/gameobject.h"
#include "shared/game/herbalism.h"
#include "shared/game/item.h"
#include "shared/game/profession.h"
#include "shared/util/log.h"
#include "shared/util/unix_time.h"
#include "shared/util/units.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

// The world runtime's herbalism (HB-0815, herbalism_contracts.md): the herb spawner's settings, pools and tick, and a
// gather - started by object_interact_request on a plant, timed 2 s by the server, cancelled by any other action, and
// rolled at the end (20% at skill 1 to 80% at 400; a ruin uses the plant up and teaches too). The pool and respawn
// algorithm is herb_spawner.cpp. Members declared in world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;

	void world_runtime::load_herb_ground(const std::filesystem::path& file)
	{
		m_herb_ground = herb_ground{};
		std::ifstream stream(file, std::ios::binary);
		if (!stream)
		{
			// C.1: logged once; the grass groups (flowers, roots, berries) get no tiles, the shade and cave ones still do
			log::warning("herbs: '{}' not found - no tile counts as grass for the herb spawner", file.string());
			return;
		}
		std::ostringstream text;
		text << stream.rdbuf();
		std::optional<herb_ground> parsed = parse_herb_ground(text.str(), file.string());
		if (!parsed.has_value())
		{
			return;
		}
		m_herb_ground = std::move(*parsed);
		const auto grass_ids = std::ranges::count(m_herb_ground.grass_ids, std::uint8_t{1});
		log::info("herbs: {} grass tile id(s) from '{}' (min share {} permille)", grass_ids, file.string(),
		          m_herb_ground.min_share_permille);
	}

	void world_runtime::load_herb_settings(hb::shared::db::database& world)
	{
		m_herb_settings.clear();
		const hb::shared::db::row_set rows = world.select_rows(
			"maps", {"id", "herb_density", "rock_density", "difficulty_tier", "herb_regrow_players"}, {});
		if (world.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			log::warning("herbs: maps.herb_density could not be read (world migration {} required) - no herbs",
			             required_herb_migration);
			return;
		}
		const hb::shared::db::column_index id_at = rows.column("id");
		const hb::shared::db::column_index density_at = rows.column("herb_density");
		const hb::shared::db::column_index rock_at = rows.column("rock_density");
		const hb::shared::db::column_index tier_at = rows.column("difficulty_tier");
		const hb::shared::db::column_index regrow_at = rows.column("herb_regrow_players");
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			herb_map_settings settings;
			settings.map_id = row.int64(id_at);
			settings.density = static_cast<int>(row.int64(density_at));
			settings.underground = row.int64(rock_at) > 0; // C.2: the dungeon rock spawner's maps are the dungeons
			settings.difficulty_tier = static_cast<int>(row.int64(tier_at));
			settings.regrow_players = static_cast<int>(row.int64(regrow_at));
			if (settings.density <= 0 || !m_maps.is_active(settings.map_id))
			{
				continue;
			}
			if (!herb_map_rated(settings))
			{
				continue;
			}
			m_herb_settings.push_back(settings);
		}
		log::info("herbs: {} map(s) grow herbs", m_herb_settings.size());
	}

	bool world_runtime::herb_map_rated(const herb_map_settings& settings)
	{
		if (settings.difficulty_tier >= 1)
		{
			return true;
		}
		log::warning("herbs: map {} has herb_density {} but difficulty_tier 0 (unrated) - it grows no herbs", settings.map_id,
		             settings.density);
		return false;
	}

	int world_runtime::players_on_map(std::int64_t map_id) const
	{
		return static_cast<int>(std::ranges::count_if(
			m_clients, [map_id](const client_session& session) { return session.entered && session.map_id == map_id; }));
	}

	std::vector<herb_kind> world_runtime::herb_kinds() const
	{
		std::vector<herb_kind> kinds;
		for (const auto& [herb_id, herb] : m_maps.gameobjects().herbs())
		{
			if (m_items.definition_of(static_cast<int>(herb.item_id)) == nullptr)
			{
				log::error("herbs: herb {} '{}' yields item {}, which the world lacks - it never spawns", herb_id,
				           herb.internal_name, herb.item_id);
				continue;
			}
			if (herb.gameobject_ids.empty())
			{
				log::warning("herbs: herb {} '{}' has no world variant (gameobject_herbs) - it never spawns", herb_id,
				             herb.internal_name);
				continue;
			}
			kinds.push_back(herb_kind{.herb_id = herb_id,
			                          .group = herb.group,
			                          .spawn_weight = herb.spawn_weight,
			                          .gameobject_ids = herb.gameobject_ids,
			                          .min_map_tier = herb.min_map_tier});
		}
		return kinds;
	}

	herb_terrain world_runtime::herb_terrain_of(std::int64_t map_id, bool underground) const
	{
		namespace game = hb::shared::game;
		herb_terrain terrain;
		terrain.map = m_maps.map_of(map_id);
		terrain.ground = &m_herb_ground;
		terrain.underground = underground;
		if (terrain.map == nullptr)
		{
			return terrain;
		}
		std::vector<map_object_instance> objects;
		const int whole_map = std::max(terrain.map->width, terrain.map->height);
		m_maps.objects_in_interest(map_id, 0, 0, whole_map, objects);
		for (const map_object_instance& object : objects)
		{
			const game::tile_coord anchor{.x = object.x, .y = object.y};
			terrain.object_anchors.push_back(anchor);
			const gameobject_definition* definition = m_maps.gameobject_of(object.gameobject_id);
			if (definition == nullptr)
			{
				continue;
			}
			std::vector<game::tile_coord>* tiles = nullptr;
			if (definition->category == game::gameobject_category::tree)
			{
				terrain.tree_anchors.push_back(anchor);
				tiles = &terrain.tree_tiles;
			}
			else if (definition->category == game::gameobject_category::building)
			{
				tiles = &terrain.building_tiles;
			}
			if (tiles == nullptr)
			{
				continue;
			}
			tiles->push_back(anchor);
			for (const game::footprint_offset& offset : definition->footprint)
			{
				tiles->push_back(game::tile_coord{.x = object.x + offset.dx, .y = object.y + offset.dy});
			}
		}
		terrain.entry_tiles = m_maps.rock_entry_tiles(map_id); // teleport sources and the arrival tiles into the map
		for (const creature_spawn_def& spawn : m_creatures.spawns())
		{
			if (spawn.map_id == map_id && spawn.range_width == 0 && spawn.range_height == 0)
			{
				terrain.fixed_spawn_points.push_back(game::tile_coord{.x = spawn.point_x, .y = spawn.point_y});
			}
		}
		return terrain;
	}

	void world_runtime::build_herb_spawners()
	{
		m_herb_spawners.clear();
		const std::vector<herb_kind> kinds = herb_kinds();
		if (kinds.empty() && !m_herb_settings.empty())
		{
			log::warning("herbs: the catalog holds no herb that can spawn (world migration {} required) - no herbs",
			             required_herb_migration);
			return;
		}
		// THE BAKE: each herb map's pools from its terrain, once (a derived bake reports its cost).
		double bake_ms_total = 0.0;
		for (const herb_map_settings& settings : m_herb_settings)
		{
			const hb::shared::game::map_data* map = m_maps.map_of(settings.map_id);
			if (map == nullptr)
			{
				continue;
			}
			const auto bake_started = std::chrono::steady_clock::now();
			herb_pools pools = compute_herb_pools(herb_terrain_of(settings.map_id, settings.underground));
			const double bake_ms =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - bake_started).count();
			bake_ms_total += bake_ms;
			const herb_pool_counts counts = pools.counts;
			// C.8: only the herbs this map's tier grows
			herb_spawner spawner(settings.map_id, map->width, map->height, std::move(pools), settings.density,
			                     herbs_for_tier(kinds, settings.difficulty_tier));
			spawner.set_regrow_players(settings.regrow_players);
			const herb_spawner_report state = spawner.report();
			using hb::shared::game::herb_group;
			constexpr std::size_t flower = herb_group_index(herb_group::flower);
			constexpr std::size_t root = herb_group_index(herb_group::root);
			constexpr std::size_t berry = herb_group_index(herb_group::berry);
			constexpr std::size_t mushroom = herb_group_index(herb_group::mushroom);
			constexpr std::size_t glowcap = herb_group_index(herb_group::glowcap);
			log::info("herbs: {} density {}{} - walkable {}, eligible {}; pool/cap flower {}/{}, root {}/{}, berry {}/{}, "
			          "mushroom {}/{}, glowcap {}/{}; {:.1f} ms",
			          m_maps.label_of(settings.map_id), settings.density, settings.underground ? " (underground)" : "",
			          counts.walkable, counts.eligible, state.pool[flower], state.cap[flower], state.pool[root],
			          state.cap[root], state.pool[berry], state.cap[berry], state.pool[mushroom], state.cap[mushroom],
			          state.pool[glowcap], state.cap[glowcap], bake_ms);
			m_herb_spawners.push_back(std::move(spawner));
		}
		log::info("herbs: pool bake for {} map(s) took {:.1f} ms", m_herb_spawners.size(), bake_ms_total);
	}

	void world_runtime::tick_herb_spawners(double now)
	{
		for (herb_spawner& spawner : m_herb_spawners)
		{
			const std::int64_t map_id = spawner.map_id();
			// C.9: only a scaled map needs the head count
			const int players = spawner.regrow_players() > 0 ? players_on_map(map_id) : 0;
			if (spawner.tick(now, m_herb_roll, herb_placer(map_id), players) > 0)
			{
				restream_objects_on(map_id); // once per map, however many came up
			}
		}
	}

	std::optional<std::uint32_t> world_runtime::place_herb_plant(std::int64_t map_id, int x, int y,
	                                                             std::int64_t gameobject_id)
	{
		const gameobject_definition* definition = m_maps.gameobject_of(gameobject_id);
		if (definition == nullptr || body_on_footprint(map_id, *definition, x, y))
		{
			return std::nullopt; // a plant never grows under a body: the slot tries another tile
		}
		return m_maps.place_herb_node(map_id, gameobject_id, x, y);
	}

	herb_place_fn world_runtime::herb_placer(std::int64_t map_id)
	{
		return [this, map_id](int x, int y, std::int64_t gameobject_id) { return place_herb_plant(map_id, x, y, gameobject_id); };
	}

	herb_spawner* world_runtime::herb_spawner_of(std::int64_t map_id)
	{
		const auto found = std::ranges::find(m_herb_spawners, map_id, &herb_spawner::map_id);
		return found != m_herb_spawners.end() ? &*found : nullptr;
	}

	const herb_definition* world_runtime::live_herb_of(const client_session& session, std::uint32_t object_id)
	{
		herb_spawner* spawner = herb_spawner_of(session.map_id);
		const map_object_instance* plant = m_maps.object_on(session.map_id, object_id);
		const gameobject_definition* definition = plant != nullptr ? m_maps.gameobject_of(plant->gameobject_id) : nullptr;
		if (spawner == nullptr || !spawner->owns(object_id) || definition == nullptr || !definition->herb_id.has_value())
		{
			return nullptr;
		}
		return m_maps.gameobjects().herb_of(*definition->herb_id);
	}

	bool world_runtime::herb_claimed_by_other(herb_spawner& spawner, std::uint32_t object_id,
	                                          const client_session& session)
	{
		const std::uint32_t holder = spawner.claimant(object_id);
		if (holder == 0 || holder == session.entity.id())
		{
			return false;
		}
		const client_session* picker = find_session(holder);
		if (picker != nullptr && picker->entered && picker->herb_gather.has_value() &&
		    picker->herb_gather->object_id == object_id)
		{
			return true;
		}
		spawner.release(object_id, holder); // a holder that left without ending its gather (a disconnect)
		return false;
	}

	bool world_runtime::herb_hands_busy(const client_session& session) const
	{
		using hb::shared::game::item_type;
		return std::ranges::any_of(session.inventory, [this](const hb::shared::net::inventory_item& worn)
		{
			if (worn.location != location_equipped)
			{
				return false;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(worn.item_id));
			return def != nullptr && (def->item_type == static_cast<int>(item_type::weapon) ||
			                          def->item_type == static_cast<int>(item_type::tool));
		});
	}

	bool world_runtime::herb_yield_fits(const client_session& session, const item_definition& def, int qty) const
	{
		const bag_intake intake = bag_intake_of(session, def, qty);
		return intake.accepted >= qty && intake.slots <= std::max(0, m_ground.inventory_max - bag_slots_used(session)) &&
		       !owned_limit_breach(session, def, 0, qty).has_value(); // HB-0843
	}

	void world_runtime::handle_herb_gather_start(client_session& session, const map_object_instance& plant, double now)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		const std::uint32_t object_id = plant.object_id;
		const int plant_x = plant.x; // `plant` may move once the interrupts below touch the map's objects
		const int plant_y = plant.y;
		// Gate 1: a live plant of this map's spawner (alive, entered and streamed were the object handler's).
		const herb_definition* herb = live_herb_of(session, object_id);
		herb_spawner* spawner = herb_spawner_of(session.map_id);
		if (herb == nullptr || spawner == nullptr)
		{
			log::debug("herb: '{}' clicked object {}, no live plant of this map (dropped)", session.name, object_id);
			return;
		}
		if (session.herb_gather.has_value() && session.herb_gather->object_id == object_id)
		{
			return; // a second start on the plant in hand is ignored
		}
		interrupt_gathering(session); // a start on another plant ends the first, then runs its own gates
		// Gate 2: the range; plants never block, so standing on it (0) is allowed.
		const int distance = game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(), plant_x, plant_y);
		if (distance > game::herb_gather_range_tiles)
		{
			send_action_notice(session, net::notice_code::too_far);
			return;
		}
		// Gate 3: one picker per plant.
		if (herb_claimed_by_other(*spawner, object_id, session))
		{
			send_action_notice(session, net::notice_code::herb_in_use);
			return;
		}
		// Gates 4 and 5: Herbalism learned, and enough of it.
		const net::profession_skill_entry* learned = learned_profession(session, game::profession_herbalism_id);
		if (learned == nullptr)
		{
			send_action_notice(session, net::notice_code::profession_not_learned);
			return;
		}
		if (learned->skill < herb->required_skill)
		{
			send_action_notice(session, net::notice_code::profession_skill_too_low);
			return;
		}
		// Gate 6: bare hands.
		if (herb_hands_busy(session))
		{
			send_action_notice(session, net::notice_code::herb_weapon_equipped);
			return;
		}
		// Gate 7: room for the yield, checked before the wait (plan 7.4).
		const item_definition* yield = m_items.definition_of(static_cast<int>(herb->item_id));
		if (yield == nullptr)
		{
			log::warning("herb: herb {} yields item {}, which the world lacks (dropped)", herb->id, herb->item_id);
			return;
		}
		if (!herb_yield_fits(session, *yield, herb->yield_qty))
		{
			send_action_notice(session, net::notice_code::herb_bag_full);
			return;
		}

		// Accepted: a new action replaces the old - the conversation, the window, a station use, a line and an arm end.
		end_npc_interaction(session, true);
		interrupt_station_use(session);
		end_object_dialog(session, net::object_dialog_end_reason::superseded, true);
		interrupt_fishing(session);
		cancel_cast(session, std::nullopt, now);
		static_cast<void>(spawner->claim(object_id, session.entity.id()));
		const int dx = plant_x - session.entity.tile_x();
		const int dy = plant_y - session.entity.tile_y();
		if (dx != 0 || dy != 0)
		{
			session.entity.set_direction(static_cast<std::uint8_t>(game::direction_from_delta(dx, dy)));
		}
		session.herb_gather = client_session::herb_gather_job{
			.object_id = object_id,
			.map_id = session.map_id,
			.finishes_at_seconds = now + static_cast<double>(game::herb_gather_ms) / units::milliseconds_per_second,
			.direction = session.entity.facing()};
		net::herb_gather_state started;
		started.state = net::herb_gather_phase::started;
		started.object_id = object_id;
		started.gather_ms = static_cast<std::uint16_t>(game::herb_gather_ms);
		session.conn.queue_message(started.serialize());
		note_herb_motion(session, net::herb_motion_phase::hold);
	}

	void world_runtime::handle_herb_gather_cancel(client_session& session, const hb::shared::net::herb_gather_cancel_request&)
	{
		end_herb_gather(session, hb::shared::net::herb_gather_phase::cancelled, hb::shared::net::herb_gather_end_reason::none);
	}

	void world_runtime::interrupt_gathering(client_session& session)
	{
		interrupt_brewing(session); // HB-0834 C.4: every site that ends a herb pick ends a brew too
		end_herb_gather(session, hb::shared::net::herb_gather_phase::cancelled,
		                hb::shared::net::herb_gather_end_reason::interrupted);
	}

	void world_runtime::end_herb_gather(client_session& session, hb::shared::net::herb_gather_phase phase,
	                                    hb::shared::net::herb_gather_end_reason reason, std::uint32_t item_id,
	                                    std::uint16_t qty)
	{
		if (!session.herb_gather.has_value())
		{
			return;
		}
		const client_session::herb_gather_job job = *session.herb_gather;
		hb::shared::net::herb_gather_state ended;
		ended.state = phase;
		ended.reason = reason;
		ended.object_id = job.object_id;
		ended.item_id = item_id;
		ended.qty = qty;
		session.conn.queue_message(ended.serialize());
		note_herb_motion(session, hb::shared::net::herb_motion_phase::finish);
		if (herb_spawner* spawner = herb_spawner_of(job.map_id))
		{
			spawner->release(job.object_id, session.entity.id());
		}
		session.herb_gather.reset();
	}

	void world_runtime::step_herb_gathering(double now)
	{
		for (client_session& session : m_clients)
		{
			if (!session.herb_gather.has_value())
			{
				continue;
			}
			if (!session.entered || session.dead)
			{
				interrupt_gathering(session);
				continue;
			}
			if (now >= session.herb_gather->finishes_at_seconds)
			{
				complete_herb_gather(session);
			}
		}
	}

	void world_runtime::complete_herb_gather(client_session& session)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		using net::herb_gather_end_reason;
		using net::herb_gather_phase;
		const client_session::herb_gather_job job = *session.herb_gather;
		const auto cancel = [this, &session](herb_gather_end_reason reason)
		{ end_herb_gather(session, herb_gather_phase::cancelled, reason); };
		// Gates 1 and 3 again: the plant may have left the world, or the session the map.
		herb_spawner* spawner = herb_spawner_of(session.map_id);
		const map_object_instance* plant = m_maps.object_on(session.map_id, job.object_id);
		if (job.map_id != session.map_id || spawner == nullptr || !spawner->owns(job.object_id))
		{
			cancel(herb_gather_end_reason::gone);
			return;
		}
		if (plant == nullptr)
		{
			static_cast<void>(spawner->used(job.object_id, m_herb_roll)); // its slot respawns, the cap holds
			cancel(herb_gather_end_reason::gone);
			return;
		}
		const herb_definition* herb = live_herb_of(session, job.object_id);
		if (herb == nullptr || herb_claimed_by_other(*spawner, job.object_id, session))
		{
			cancel(herb_gather_end_reason::gone);
			return;
		}
		const int plant_x = plant->x;
		const int plant_y = plant->y;
		// Gates 2, 5 and 6 again: a step, an unlearn or an equip normally cancels first; these catch the rest.
		const net::profession_skill_entry* learned = learned_profession(session, game::profession_herbalism_id);
		const item_definition* yield = m_items.definition_of(static_cast<int>(herb->item_id));
		if (game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(), plant_x, plant_y) >
		        game::herb_gather_range_tiles ||
		    learned == nullptr || learned->skill < herb->required_skill || herb_hands_busy(session) || yield == nullptr)
		{
			cancel(herb_gather_end_reason::interrupted);
			return;
		}
		// Gate 7: the bag filled during the pick - no roll, the plant left untouched (plan 7.4).
		if (!herb_yield_fits(session, *yield, herb->yield_qty))
		{
			cancel(herb_gather_end_reason::bag_full);
			return;
		}
		const int skill = learned->skill;
		const int chance = game::herb_success_permille(skill);
		bool gathered = m_herb_roll.range(1, game::herb_success_permille_scale) <= chance;
#ifdef DEF_CLAUDE_TESTING
		if (m_forced_herb_success.has_value())
		{
			gathered = *m_forced_herb_success;
		}
#endif
		int granted = 0;
		if (gathered)
		{
			write_unit unit = atomic_unit(unit_herb_gather);
			item_identity identity; // HB-0885: picked by this gatherer from this herb
			identity.creation = {.kind = item_origin_kind::herb_gather, .ref = herb->id, .maker = session.character_id};
			const bag_mark before = mark_bag(session); // HB-0845: a refused pick leaves the bag
			granted = grant_item(session, *yield, herb->yield_qty, yield->max_durability, m_item_ids,
			                     hb::shared::util::now_unix_seconds(), unit, item_origin::granted, false, 0,
			                     std::nullopt, identity);
			ledger_mint(unit, bag_of(session.character_id), yield->id, granted, ledger_source::herb_gather); // HB-0887
			undo_bag_on_refusal(unit, session, before);
			enqueue_player_unit(session.character_id, std::move(unit));
			// HB-0794: a picked herb is a gathered item.
			m_statistics.add(session.character_id, statistic_table::gathered, herb->item_id,
			                 static_cast<std::uint64_t>(std::max(0, granted)));
		}
		log::debug("herb: '{}' {} herb {} at ({},{}): skill {}, chance {} permille", session.name,
		           gathered ? "gathered" : "ruined", herb->id, plant_x, plant_y, skill, chance);
		const int required_skill = herb->required_skill;
		end_herb_gather(session, gathered ? herb_gather_phase::gathered : herb_gather_phase::ruined,
		                herb_gather_end_reason::none, static_cast<std::uint32_t>(herb->item_id),
		                static_cast<std::uint16_t>(std::max(0, granted)));
		if (gathered)
		{
			send_inventory_snapshot(session); // after the gathered state, as cook_progress precedes its inventory_update
		}
		// Either way the plant is used up: it vanishes for its viewers and its slot waits for a new spot in the area.
		if (m_maps.remove_runtime_object(job.object_id))
		{
			restream_objects_on(session.map_id);
		}
		static_cast<void>(spawner->used(job.object_id, m_herb_roll));
		// A ruin teaches as much as a success (user, 2026-10-31): the mining curve, by the gap.
		static_cast<void>(raise_profession(session, game::profession_herbalism_id,
		                                   game::profession_gain_hundredths(skill, required_skill)));
	}

	void world_runtime::note_herb_motion(const client_session& gatherer, hb::shared::net::herb_motion_phase phase)
	{
		if (!gatherer.herb_gather.has_value())
		{
			return;
		}
		const std::uint32_t gatherer_id = gatherer.entity.id();
		const hb::shared::net::herb_gather_motion_entry entry{
			.entity_id = gatherer_id, .phase = phase, .direction = gatherer.herb_gather->direction};
		for (client_session& viewer : m_clients)
		{
			// a session never appears in its own known_ids, so the gatherer is skipped by the same test
			if (viewer.entered && known_contains(viewer.known_ids, gatherer_id))
			{
				viewer.pending_herb_motions.push_back(entry);
			}
		}
	}

	void world_runtime::note_herb_motion_on_appear(client_session& observer, std::uint32_t subject_id)
	{
		const client_session* gatherer = find_session(subject_id);
		if (gatherer == nullptr || !gatherer->herb_gather.has_value())
		{
			return;
		}
		observer.pending_herb_motions.push_back(hb::shared::net::herb_gather_motion_entry{
			.entity_id = subject_id,
			.phase = hb::shared::net::herb_motion_phase::hold,
			.direction = gatherer->herb_gather->direction});
	}

	void world_runtime::flush_herb_gather_motions()
	{
		for (client_session& viewer : m_clients)
		{
			if (viewer.pending_herb_motions.empty())
			{
				continue;
			}
			// A gatherer the viewer no longer knows (gone from view, or disconnected) has nothing left to animate.
			std::erase_if(viewer.pending_herb_motions, [&viewer](const hb::shared::net::herb_gather_motion_entry& entry)
			              { return !known_contains(viewer.known_ids, entry.entity_id); });
			if (viewer.entered)
			{
				for (std::size_t from = 0; from < viewer.pending_herb_motions.size();
				     from += hb::shared::net::max_herb_gather_motions)
				{
					const std::size_t to =
						std::min(viewer.pending_herb_motions.size(), from + hb::shared::net::max_herb_gather_motions);
					hb::shared::net::herb_gather_motions bundle;
					bundle.entries.assign(viewer.pending_herb_motions.begin() + static_cast<std::ptrdiff_t>(from),
					                      viewer.pending_herb_motions.begin() + static_cast<std::ptrdiff_t>(to));
					viewer.conn.queue_message(bundle.serialize());
				}
			}
			viewer.pending_herb_motions.clear();
		}
	}

} // namespace hb::server
