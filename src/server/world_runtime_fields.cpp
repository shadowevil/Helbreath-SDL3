#include "world_runtime.h"

#include "shared/game/relationship.h"
#include "shared/game/spell.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

// The world runtime's persistent ground fields: placement, streaming, ticks and cell outcomes.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;

	// --- PERSISTENT GROUND FIELDS (.claude/design/plans/completed/ground_fields.md) ---

	void world_runtime::collect_field_cell_offsets(ground_field_shape shape, int width, int height,
	                                               hb::shared::game::direction facing,
	                                               std::vector<hb::shared::game::tile_coord>& offsets,
	                                               bool& truncated)
	{
		offsets.clear();
		truncated = false;
		switch (shape)
		{
		case ground_field_shape::rect:
			collect_rect_field_offsets(width, height, offsets, truncated);
			break;
		case ground_field_shape::wall:
			collect_wall_field_offsets(width, facing, offsets, truncated);
			break;
		case ground_field_shape::none:
			// none lays nothing rather than a guessed shape
			break;
		}
	}

	void world_runtime::collect_rect_field_offsets(int width, int height,
	                                               std::vector<hb::shared::game::tile_coord>& offsets,
	                                               bool& truncated)
	{
		for (int dy = field_low_offset(height); dy <= field_high_offset(height); ++dy)
		{
			for (int dx = field_low_offset(width); dx <= field_high_offset(width); ++dx)
			{
				push_field_offset(dx, dy, offsets, truncated);
			}
		}
	}

	void world_runtime::collect_wall_field_offsets(int width, hb::shared::game::direction facing,
	                                               std::vector<hb::shared::game::tile_coord>& offsets,
	                                               bool& truncated)
	{
		// Across the cast; field_height is unread on a wall.
		const hb::shared::game::tile_delta across = perpendicular_of(facing);
		for (int i = field_low_offset(width); i <= field_high_offset(width); ++i)
		{
			push_field_offset(i * across.dx, i * across.dy, offsets, truncated);
		}
	}

	// Sizes are full tile counts; an even count puts the extra cell on the POSITIVE side (4 -> -1..+2).
	int world_runtime::field_low_offset(int count)
	{
		return -((count - 1) / 2);
	}

	int world_runtime::field_high_offset(int count)
	{
		return count - 1 + field_low_offset(count);
	}

	// The clamp (max_field_cells) bounds the WIRE, one message per cell; it truncates rather than scales, so
	// the result is recognisably truncated.
	void world_runtime::push_field_offset(int dx, int dy, std::vector<hb::shared::game::tile_coord>& offsets,
	                                      bool& truncated)
	{
		if (offsets.size() >= static_cast<std::size_t>(max_field_cells))
		{
			truncated = true;
			return;
		}
		offsets.push_back({dx, dy});
	}

	bool world_runtime::spell_places_a_field(const spell_definition& spell)
	{
		namespace game = hb::shared::game;

		// One place_field row makes it a field spell for the safe-mode gate, beside any other outcome.
		return std::any_of(spell.outcomes.begin(), spell.outcomes.end(),
		                   [](const spell_outcome_def& outcome)
		                   {
			                   return static_cast<game::outcome_kind>(outcome.kind) ==
			                          game::outcome_kind::place_field;
		                   });
	}

	bool world_runtime::zone_refuses_spell(int category, bool zone_forbids, bool castable_in_no_damage_zone)
	{
		namespace game = hb::shared::game;

		// Offensive AND the zone forbids damage AND not authored exempt (spells.md 4.57). Default is refused, so
		// a forgotten flag costs a convenience; an exempt spell is exempt everywhere.
		return category == static_cast<int>(game::spell_category::offensive) && zone_forbids &&
		       !castable_in_no_damage_zone;
	}

	bool world_runtime::spell_may_strike(hb::shared::game::attack_permission permission, bool safe_attack,
	                                     bool force_held, bool can_target_friendly)
	{
		namespace game = hb::shared::game;
		if (permission == game::attack_permission::forbidden)
		{
			return false;
		}
		if (!game::needs_force(permission))
		{
			return true;
		}
		if (!can_target_friendly)
		{
			return false;
		}
		if (safe_attack)
		{
			return permission == game::attack_permission::needs_force_neutral && force_held;
		}
		return true; // safe mode off: as before HB-0427, no Ctrl asked
	}

	bool world_runtime::field_tick_may_strike(bool offensive, bool safe_attack, bool force_held,
	                                          bool can_target_friendly, bool victim_is_caster,
	                                          hb::shared::game::attack_permission permission)
	{
		namespace game = hb::shared::game;

		// The caster in their own field is always struck: a placed field is not an attack they are making.
		// Without this branch the permission gate would answer needs_force and exempt them again.
		if (victim_is_caster)
		{
			return true;
		}
		// A non-offensive field reaches whoever stands on it.
		if (!offensive)
		{
			return true;
		}
		// Everyone else by the spell rule, under the release's snapshotted modes.
		return spell_may_strike(permission, safe_attack, force_held, can_target_friendly);
	}

	const world_runtime::ground_field* world_runtime::find_ground_field(std::uint32_t field_id) const
	{
		for (const ground_field& field : m_ground_fields)
		{
			if (field.field_id == field_id)
			{
				return &field;
			}
		}
		return nullptr;
	}

	hb::shared::net::ground_field_appeared world_runtime::make_ground_field_appeared(
		const ground_field& field, const ground_field_cell& cell, double now)
	{
		hb::shared::net::ground_field_appeared message;
		message.field_cell_id = cell.cell_id;
		message.field_id = field.field_id;
		message.x = static_cast<std::int16_t>(cell.x);
		message.y = static_cast<std::int16_t>(cell.y);
		message.spell_id = static_cast<std::uint16_t>(field.spell_id);
		// Age and remaining are both from `now`, so one message serves placement (age 0, intro) and stream-in
		// (joins the loop). Clamped at 0: a cell can be read just past expiry.
		const auto to_ms = [](double seconds)
		{
			return static_cast<std::uint32_t>(std::max(0.0, seconds) * units::milliseconds_per_second);
		};
		message.age_ms = to_ms(now - cell.placed_at);
		message.remaining_ms = to_ms(cell.expires_at - now);
		// Presentation only, 0 when the caster is gone: never a live lookup.
		message.caster_id = find_session(field.caster_id) != nullptr ? field.caster_id : 0;
		return message;
	}

	void world_runtime::broadcast_ground_field_vanished(std::uint32_t cell_id,
	                                                    hb::shared::game::field_vanish_reason reason)
	{
		hb::shared::net::ground_field_vanished message;
		message.field_cell_id = cell_id;
		message.reason = static_cast<std::uint8_t>(reason);
		const hb::shared::net::message packed = message.serialize();
		for (client_session& observer : m_clients)
		{
			if (observer.entered && known_contains(observer.known_field_cell_ids, cell_id))
			{
				observer.conn.queue_message(packed);
				std::erase(observer.known_field_cell_ids, cell_id);
			}
		}
	}

	void world_runtime::stream_ground_fields(client_session& observer)
	{
		namespace game = hb::shared::game;
		const int ox = observer.entity.tile_x();
		const int oy = observer.entity.tile_y();
		const double now = m_now_seconds;

		// stream_ground_items' shape, plus a time-dependent appear (age_ms) and a vanish REASON.
		std::unordered_set<std::uint32_t> in_range_ids;
		in_range_ids.reserve(m_ground_field_cells.size());
		for (const ground_field_cell& cell : m_ground_field_cells)
		{
			const ground_field* field = find_ground_field(cell.field_id);
			if (field == nullptr || field->map_id != observer.map_id)
			{
				continue;
			}
			if (game::chebyshev_distance(ox, oy, cell.x, cell.y) > object_aoi_radius_tiles)
			{
				continue;
			}
			in_range_ids.insert(cell.cell_id);
			if (known_contains(observer.known_field_cell_ids, cell.cell_id))
			{
				continue;
			}
			observer.conn.queue_message(make_ground_field_appeared(*field, cell, now).serialize());
			observer.known_field_cell_ids.push_back(cell.cell_id);
		}

		// Out of view is not expired: left_area drops the cell without the outro, since it still burns.
		for (std::size_t i = 0; i < observer.known_field_cell_ids.size();)
		{
			const std::uint32_t id = observer.known_field_cell_ids[i];
			if (in_range_ids.contains(id))
			{
				++i;
				continue;
			}
			hb::shared::net::ground_field_vanished message;
			message.field_cell_id = id;
			message.reason = static_cast<std::uint8_t>(game::field_vanish_reason::left_area);
			observer.conn.queue_message(message.serialize());
			observer.known_field_cell_ids[i] = observer.known_field_cell_ids.back();
			observer.known_field_cell_ids.pop_back();
		}
	}

	std::size_t world_runtime::place_ground_field(client_session& caster, const spell_definition& spell,
	                                              const spell_outcome_def& outcome, int aim_x, int aim_y,
	                                              std::uint32_t cast_id, double now, std::string& note)
	{
		namespace game = hb::shared::game;

		// The payload is copied, never pointed at; null here means a cache force-push rebuilt the catalog.
		const std::vector<spell_outcome_def>* payload = m_spells.outcome_set(outcome.field_outcome_set_id);
		if (payload == nullptr || payload->empty())
		{
			note = std::format(" | field NOT PLACED - outcome set {} is gone from the catalog",
			                   outcome.field_outcome_set_id);
			log::warning("fields: '{}' cast {} names field outcome set {} which is no longer in the catalog - "
			             "nothing placed",
			             spell.spell_name, cast_id, outcome.field_outcome_set_id);
			return 0;
		}
		const game::map_data* map = m_maps.map_of(caster.map_id);
		if (map == nullptr)
		{
			note = " | field NOT PLACED - no map";
			return 0;
		}

		// The wall's axis is direction_to(caster, aim) (staged.md:117-120), matching the client's drawing. An aim
		// on the caster's own tile yields south, so the wall lies east-west; named in the record.
		const bool degenerate_aim = aim_x == caster.entity.tile_x() && aim_y == caster.entity.tile_y();
		const game::direction facing =
			game::direction_to(caster.entity.tile_x(), caster.entity.tile_y(), aim_x, aim_y);

		std::vector<game::tile_coord> offsets;
		bool truncated = false;
		collect_field_cell_offsets(outcome.field_shape, outcome.field_width, outcome.field_height, facing,
		                           offsets, truncated);

		// The per-cell gates (ground_fields.md 9): a field straddles boundaries the aim tile cannot.
		int refused_bounds = 0;
		int refused_blocked = 0;
		int refused_nodamage = 0;
		int replaced = 0;
		std::vector<game::tile_coord> keep;
		keep.reserve(offsets.size());
		for (const game::tile_coord& offset : offsets)
		{
			const int x = aim_x + offset.x;
			const int y = aim_y + offset.y;
			if (!map->in_bounds(x, y))
			{
				++refused_bounds;
				continue;
			}
			// No cell where a player cannot stand, for every field type (1999 checked fire only). is_passable,
			// not is_walkable, which let fire onto water.
			if (!map->is_passable(x, y))
			{
				++refused_blocked;
				continue;
			}
			// A no-damage zone refuses the cell rather than placing a harmless burning wall.
			if (hb::shared::game::is_no_damage_tile(*map, x, y))
			{
				++refused_nodamage;
				continue;
			}
			keep.push_back({x, y});
		}

		if (keep.empty())
		{
			// Every cell refused: mana spent, nothing placed (1999). Logged, no notice, since the cast's own gates
			// passed (ground_fields.md 9).
			note = std::format(" | field NOT PLACED - all {} cell(s) refused ({} off-map, {} not passable, {} "
			                   "no-damage zone)",
			                   offsets.size(), refused_bounds, refused_blocked, refused_nodamage);
			log::info("fields: '{}' cast {} by {} at ({},{}) on '{}' placed NOTHING - every one of its {} "
			          "cell(s) was refused ({} off-map, {} not passable, {} no-damage). The mana is spent and "
			          "the cast does nothing, which is the 1999 behaviour",
			          spell.spell_name, cast_id, caster.entity.id(), aim_x, aim_y, m_maps.label_of(caster.map_id),
			          offsets.size(), refused_bounds, refused_blocked, refused_nodamage);
			return 0;
		}

		// 6a: one cell per (map, tile, field_group), the newest wins (1999 refused the new one, Game.cpp:25502;
		// staged.md 10a). Keyed by group, not spell, because effects share a group; different groups both tick (6b).
		for (const game::tile_coord& tile : keep)
		{
			for (std::size_t i = 0; i < m_ground_field_cells.size();)
			{
				const ground_field_cell& existing = m_ground_field_cells[i];
				const ground_field* owner = find_ground_field(existing.field_id);
				if (owner == nullptr || owner->map_id != caster.map_id ||
				    !same_field_slot(owner->field_group, existing.x, existing.y, outcome.field_group, tile.x,
				                     tile.y))
				{
					++i;
					continue;
				}
				// `removed`, not `expired`: no outro for a cell taken off early.
				broadcast_ground_field_vanished(existing.cell_id, game::field_vanish_reason::removed);
				m_ground_field_cells[i] = m_ground_field_cells.back();
				m_ground_field_cells.pop_back();
				++replaced;
			}
		}
		// a field whose last cell was just replaced away has nothing left to own
		erase_empty_ground_fields();

		ground_field field;
		field.field_id = m_next_field_id++;
		field.caster_id = caster.entity.id();
		// The durable caster identity: a relog must not grant a pass through their own fire.
		field.caster_character_id = caster.character_id;
		field.cast_id = cast_id;
		field.map_id = caster.map_id;
		field.spell_id = spell.id;
		field.spell_name = spell.spell_name;
		field.element = spell.element;
		// The type set, snapshotted (legacy world 0112); `element` is only the display colour.
		field.aspects = spell.aspects;
		field.field_group = outcome.field_group;
		field.tick_interval = static_cast<double>(outcome.tick_ms) / units::milliseconds_per_second;
		// Snapshots, as pending_cast's: a brand earned mid-life must not change who a later tick may strike.
		field.caster_stats = caster.stats;
		field.caster_identity = game::identity_of_player(caster.entity);
		field.safe_attack = caster.cast_safe_attack;
		field.force_held = caster.cast_force_held;
		field.offensive = spell.category == static_cast<int>(game::spell_category::offensive);
		// can_target_self is not snapshotted: a field always reaches its caster (apply_field_cell_tick).
		field.can_target_friendly = spell.can_target_friendly;
		field.payload = *payload;
		// Read before the move; `field` is a husk afterwards.
		const std::uint32_t field_id = field.field_id;
		const double cell_tick_interval = std::max(0.0, field.tick_interval);
		m_ground_fields.push_back(std::move(field));

		for (const game::tile_coord& tile : keep)
		{
			ground_field_cell cell;
			cell.cell_id = m_next_field_cell_id++;
			cell.field_id = field_id;
			cell.x = tile.x;
			cell.y = tile.y;
			cell.placed_at = now;
			cell.expires_at = now + static_cast<double>(outcome.duration_ms) / units::milliseconds_per_second +
			                  static_cast<double>(m_roll.range(field_jitter_min_seconds, field_jitter_max_seconds));
			// First tick one interval in, so crossing a wall does not cost a tick per cell stepped on.
			cell.next_tick_at = now + cell_tick_interval;
			m_ground_field_cells.push_back(cell);
		}

		// Stream to every observer on the map, the placer included (as spawn_ground_item does).
		for (client_session& observer : m_clients)
		{
			if (observer.entered && observer.map_id == caster.map_id)
			{
				stream_ground_fields(observer);
			}
		}

		note = std::format(" | field {} {} {}x{} facing {} -> {} cell(s){}{}{}{}{}", field_id,
		                   outcome.field_shape == ground_field_shape::wall ? "wall" : "rect", outcome.field_width,
		                   outcome.field_shape == ground_field_shape::wall ? 1 : outcome.field_height,
		                   static_cast<int>(facing), keep.size(),
		                   refused_bounds > 0 ? std::format(" ({} off-map)", refused_bounds) : std::string(),
		                   refused_blocked > 0 ? std::format(" ({} not passable)", refused_blocked)
		                                       : std::string(),
		                   refused_nodamage > 0 ? std::format(" ({} no-damage)", refused_nodamage)
		                                        : std::string(),
		                   replaced > 0 ? std::format(" ({} REPLACED, group {})", replaced, outcome.field_group)
		                                : std::string(),
		                   truncated ? std::format(" TRUNCATED at {} cells", max_field_cells)
		                   : degenerate_aim ? std::string(" (aim is the caster's own tile)")
		                                    : std::string());
		return keep.size();
	}

	void world_runtime::tick_ground_fields(double now)
	{
		namespace game = hb::shared::game;

		if (m_ground_field_cells.empty())
		{
			return; // the common case costs one branch
		}
		// One field hits one entity once per sweep (ground_fields.md 6c); cleared, not reallocated, at 20 Hz.
		m_field_hits_this_sweep.clear();

		// Indexed, and the cell copied before the apply: an index survives a reallocation a reference would not.
		for (std::size_t index = 0; index < m_ground_field_cells.size(); ++index)
		{
			if (now < m_ground_field_cells[index].next_tick_at)
			{
				continue;
			}
			// Past expiry, no last tick: the reap below removes it.
			if (now >= m_ground_field_cells[index].expires_at)
			{
				continue;
			}
			const ground_field* field = find_ground_field(m_ground_field_cells[index].field_id);
			if (field == nullptr)
			{
				continue; // orphaned cell; the reap below takes it
			}
			m_ground_field_cells[index].next_tick_at = now + std::max(0.0, field->tick_interval);
			const ground_field_cell cell = m_ground_field_cells[index];
			apply_field_cell_tick(*field, cell, now);
		}

		// The reap, after the tick so a cell's last due tick still lands.
		for (std::size_t i = 0; i < m_ground_field_cells.size();)
		{
			if (now < m_ground_field_cells[i].expires_at &&
			    find_ground_field(m_ground_field_cells[i].field_id) != nullptr)
			{
				++i;
				continue;
			}
			// `expired` is the one reason that plays the outro.
			broadcast_ground_field_vanished(m_ground_field_cells[i].cell_id,
			                                game::field_vanish_reason::expired);
			m_ground_field_cells[i] = m_ground_field_cells.back();
			m_ground_field_cells.pop_back();
		}
		erase_empty_ground_fields();
	}

	void world_runtime::erase_empty_ground_fields()
	{
		std::erase_if(m_ground_fields, [this](const ground_field& field)
		{
			return std::none_of(m_ground_field_cells.begin(), m_ground_field_cells.end(),
			                    [&field](const ground_field_cell& cell)
			                    { return cell.field_id == field.field_id; });
		});
	}

	void world_runtime::apply_field_cell_tick(const ground_field& field, const ground_field_cell& cell,
	                                          double now)
	{
		namespace game = hb::shared::game;

		const game::map_data* map = m_maps.map_of(field.map_id);
		if (map == nullptr)
		{
			return;
		}
		// The caster is looked up by id per tick. A null caster does NOT abandon the field (unlike a pending
		// cast), or disconnecting would cancel your own fire.
		client_session* caster = find_session(field.caster_id);

		// A cell reaches the union of its payload footprints: its own tile, or authored area_around_target (Ice
		// Storm's 5x5). Never 1999's implicit 3x3 per object (ground_fields.md 2).
		int reach = 0;
		for (const spell_outcome_def& outcome : field.payload)
		{
			if (static_cast<game::outcome_target>(outcome.target) == game::outcome_target::area_around_target)
			{
				reach = std::max(reach, std::max(0, outcome.radius));
			}
		}
		// Does one payload row cover one tile of the union? Two comparisons, asked per (row, tile).
		const auto covers = [&cell](const spell_outcome_def& outcome, int x, int y)
		{
			switch (static_cast<game::outcome_target>(outcome.target))
			{
			case game::outcome_target::target_tile:
				return x == cell.x && y == cell.y;
			case game::outcome_target::area_around_target:
				return game::chebyshev_distance(cell.x, cell.y, x, y) <= std::max(0, outcome.radius);
			default:
				return false; // refused at boot; belt and braces
			}
		};

		std::string victim_notes;
		int notes_kept = 0;
		int notes_dropped = 0;
		const auto note_victim = [this, &victim_notes, &notes_kept, &notes_dropped](const std::string& line)
		{
			this->note_victim(victim_notes, notes_kept, notes_dropped, line);
		};

		std::vector<tile_occupancy> occupants;
		for (int y = cell.y - reach; y <= cell.y + reach; ++y)
		{
			for (int x = cell.x - reach; x <= cell.x + reach; ++x)
			{
				if (!map->in_bounds(x, y))
				{
					continue;
				}
				collect_tile_occupants(field.map_id, x, y, now, occupants);
				for (const tile_occupancy& who : occupants)
				{
					// Occupancy is binary on a field, never the graze (ground_fields.md 5): a field is sampled many
					// times, so a graze would only make it weaker against a moving target.
					client_session* victim_player = who.player;
					npc* victim_npc = who.creature;
					const std::uint32_t victim_id =
						victim_player != nullptr ? victim_player->entity.id() : victim_npc->entity.id();

					// A field burns its own caster (user rule, 2026-09-07): once placed it is scenery, and scenery
					// reads no attack mode. The caster is matched by CHARACTER id, so a relog is no escape.
					const bool victim_is_caster = victim_player != nullptr &&
					                              field.caster_character_id != 0 &&
					                              victim_player->character_id == field.caster_character_id;
					// Permission against the identity snapshot, via the shared attack_permission_of; never asked
					// for the caster, whose own verdict would be needs_force.
					game::attack_permission permission = game::attack_permission::allowed;
					if (field.offensive && !victim_is_caster)
					{
						permission = game::attack_permission_of(
							field.caster_identity,
							victim_player != nullptr ? game::identity_of_player(victim_player->entity)
							                         : game::identity_of_creature(victim_npc->entity),
							m_combat.pvp);
					}
					if (!field_tick_may_strike(field.offensive, field.safe_attack, field.force_held, field.can_target_friendly,
					                           victim_is_caster, permission))
					{
						continue;
					}
					// One claim per (field, entity) per sweep (ground_fields.md 6c), after the skips: the straddle
					// cap. The cast-scoped hit caps are not reused, or a field would go inert in a second.
					if (!m_field_hits_this_sweep.insert(pack_field_hit_key(field.field_id, victim_id)).second)
					{
						continue;
					}

					const bool direct = x == cell.x && y == cell.y;
					std::string label = std::format("{} {} ({},{})", victim_player != nullptr ? "player" : "npc",
					                                victim_id, x, y);
					bool evade_said = false; // one evaded word per victim per sweep, damage excepted
					for (const spell_outcome_def& outcome : field.payload)
					{
						if (!covers(outcome, x, y))
						{
							continue;
						}
						// A leash-pulled creature evades the field of a caster outside its spawn leash (HB-0272).
						const status_effect_definition* rider =
							static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::apply_status
								? m_spells.status_of(outcome.status_effect_id)
								: nullptr;
						const bool harms = outcome_harms_subject(outcome.kind, rider == nullptr || !rider->positive);
						// A player-proof creature takes no harm from a player's field of any kind (HB-0401).
						// HB-0638: and an invulnerable one from any field at all.
						if (victim_npc != nullptr && harms &&
						    (victim_npc->entity.is_player_proof() || refuses_harm(*victim_npc)))
						{
							continue;
						}
						if (victim_npc != nullptr && harms && strike_evaded(*victim_npc, field.caster_id))
						{
							if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::damage || !evade_said)
							{
								announce_evaded(field.field_id, field.caster_id, victim_id, field.spell_id, field.element,
								                direct);
								evade_said = true;
							}
							note_victim(std::format("{} o{} EVADED - leash pull", label, outcome.ordinal));
							continue;
						}
						const bool resisted = outcome.chance_pct < outcome_chance_certain_pct &&
						                      m_roll.range(1, outcome_chance_certain_pct) > outcome.chance_pct;
						// Gain 3 (HB-0490): a field's harmful outcome on another player trains that element's resist.
						if (victim_player != nullptr && harms && victim_id != field.caster_id)
						{
							note_spell_resist(*victim_player, field.element, resisted);
						}
						switch (static_cast<game::outcome_kind>(outcome.kind))
						{
						case game::outcome_kind::damage:
							resolve_field_damage_outcome(field, caster, victim_player, victim_npc, victim_id, direct, label, outcome,
							                             resisted, now, victim_notes, notes_kept, notes_dropped);
							break;
						case game::outcome_kind::heal:
							resolve_field_heal_outcome(field, caster, victim_player, victim_npc, victim_id, direct, label,
							                           outcome, resisted, now, victim_notes, notes_kept, notes_dropped);
							break;
						case game::outcome_kind::apply_status:
							resolve_field_apply_status_outcome(field, caster, victim_player, victim_npc, victim_id, direct, label, outcome,
							                                   resisted, now, victim_notes, notes_kept, notes_dropped);
							break;
						case game::outcome_kind::remove_status:
							resolve_field_remove_status_outcome(field, victim_player, victim_npc, victim_id, direct, label, outcome,
							                                    resisted, now, victim_notes, notes_kept, notes_dropped);
							break;
						case game::outcome_kind::restore_pool:
							resolve_field_restore_pool_outcome(field, caster, victim_player, victim_npc, victim_id, direct, label, outcome,
							                                   resisted, now, victim_notes, notes_kept, notes_dropped);
							break;
						case game::outcome_kind::drain_pool:
							resolve_field_drain_pool_outcome(field, victim_player, victim_npc, victim_id, direct, label, outcome, resisted,
							                                 victim_notes, notes_kept, notes_dropped);
							break;
						default:
							// Every other kind is refused as a field payload at boot (field_payload_fault), so only a
							// newer hb_world reaches here. Debug level: a field would repeat it every tick.
							log::debug("fields: field {} '{}' payload outcome {} kind {} has no resolver",
							           field.field_id, field.spell_name, outcome.id,
							           outcome_kind_name(outcome.kind));
							break;
						}
					}
				}
			}
		}

		if (!victim_notes.empty())
		{
			// One line per cell tick that did something; a silent tick writes nothing.
			log::debug("field tick: {} '{}' cell {} ({},{}) on '{}' | {}{}", field.field_id, field.spell_name,
			           cell.cell_id, cell.x, cell.y, m_maps.label_of(field.map_id), victim_notes,
			           notes_dropped > 0 ? std::format(" (+{} more not shown)", notes_dropped) : std::string());
		}
	}

	void world_runtime::resolve_field_damage_outcome(const ground_field& field, client_session* caster,
	                                                 client_session* victim_player, npc* victim_npc,
	                                                 std::uint32_t victim_id, bool direct, const std::string& label,
	                                                 const spell_outcome_def& outcome, bool resisted, double now,
	                                                 std::string& victim_notes, int& notes_kept, int& notes_dropped)
	{
		namespace game = hb::shared::game;

		const int rolled = resisted ? 0 : roll_outcome_magnitude(outcome, field.caster_stats);
		// Splash and mitigation compose as on a beat; no graze. No caster output scale either (4.50 item 18):
		// a field holds a stats snapshot, and a live boon would be a new snapshot column.
		const int splashed =
			direct ? rolled : splash_scaled_magnitude(rolled, outcome.splash_damage_pct);
		const std::vector<active_status>& victim_statuses =
			victim_player != nullptr ? victim_player->statuses : victim_npc->statuses;
		// The field's own aspect snapshot (legacy world 0112): the placing spell may have changed since.
		const double magic_scale = catalog_protection_scale(m_spells, victim_statuses, field.aspects);
		const bool immune = !resisted && magic_scale <= 0.0;
		// HB-0488: a player's worn element absorb, after the statuses
		const double worn_scale = victim_player != nullptr ? worn_element_scale(*victim_player, field.aspects) : 1.0;
		const int amount = protection_scaled_damage(splashed, magic_scale * worn_scale);
		// No field-specific branding: the shared damage path marks aggression and judge_player_kill brands on
		// the kill (1999 branded at placement). A logged-out caster's field kills unbranded.
		const health_source source =
			victim_player != nullptr
				? health_source{caster, field.caster_id}
				: (outcome.grants_experience && caster != nullptr
						? struck_by(*caster)
						: health_source{nullptr, field.caster_id});
		const int hp_before =
			victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
		const health_outcome landed =
			victim_player != nullptr
				? apply_health_delta(*victim_player, -amount, source, nullptr, now, damage_delivery::field)
				: apply_health_delta(*victim_npc, -amount, source, nullptr, now, damage_delivery::field);
		const bool killed = landed.killed;
		const int hp_after =
			victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
		note_victim(victim_notes, notes_kept, notes_dropped, std::format("{} o{} damage{} rolled {} magic x{:.2f} paid {}{}{} hp "
		                        "{}->{}{}",
		                        label, outcome.ordinal,
		                        direct ? "" : std::format(" splash {}%",
		                                                  outcome.splash_damage_pct),
		                        rolled, magic_scale, amount, resisted ? " resisted" : "",
		                        immune ? " IMMUNE" : "", hp_before, hp_after,
		                        killed ? " KILLED" : ""));
		// An immune field tick tells the client nothing (user, 2026-09-08): the ward is on the status bar, and
		// a field would repeat the word every second. Resists still announce; the log records every tick.
		if (immune)
		{
			return;
		}
		hb::shared::net::spell_hit hit;
		// The field id stands in as the cast id (ground_fields.md 8); the client tolerates an unknown cast.
		hit.cast_id = field.field_id;
		hit.caster_id = field.caster_id;
		hit.target_id = victim_id;
		hit.spell_id = static_cast<std::uint16_t>(field.spell_id);
		hit.element = static_cast<std::uint8_t>(field.element);
		hit.result = static_cast<std::uint8_t>(resisted  ? game::spell_hit_result::resisted
		                                       : immune ? game::spell_hit_result::immune
		                                                : game::spell_hit_result::landed);
		hit.killed = killed ? 1 : 0;
		hit.splash = direct ? 0 : 1;
		hit.amount = landed.damage; // what the funnel let through: an arriving player's grace shows 0
		broadcast_spell_hit(hit);
		return;
	}

	void world_runtime::resolve_field_heal_outcome(const ground_field& field, client_session* caster,
	                                               client_session* victim_player, npc* victim_npc,
	                                               std::uint32_t victim_id, bool direct, const std::string& label,
	                                               const spell_outcome_def& outcome, bool resisted, double now,
	                                               std::string& victim_notes, int& notes_kept, int& notes_dropped)
	{
		namespace game = hb::shared::game;

		if (resisted)
		{
			announce_resisted(field.field_id, field.caster_id, victim_id, field.spell_id,
			                  field.element, direct);
			note_victim(victim_notes, notes_kept, notes_dropped, std::format("{} o{} resisted", label, outcome.ordinal));
			return;
		}
		const int amount = roll_outcome_magnitude(outcome, field.caster_stats);
		const int hp_before =
			victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
		const health_source source{caster, field.caster_id};
		if (victim_player != nullptr)
		{
			apply_health_delta(*victim_player, amount, source, nullptr, now, damage_delivery::field);
		}
		else
		{
			apply_health_delta(*victim_npc, amount, source, nullptr, now, damage_delivery::field);
		}
		const int hp_after =
			victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
		note_victim(victim_notes, notes_kept, notes_dropped, std::format("{} o{} heal {} (applied {})", label, outcome.ordinal, amount,
		                        hp_after - hp_before));
		hb::shared::net::spell_hit hit;
		hit.cast_id = field.field_id;
		hit.caster_id = field.caster_id;
		hit.target_id = victim_id;
		hit.spell_id = static_cast<std::uint16_t>(field.spell_id);
		hit.element = static_cast<std::uint8_t>(field.element);
		hit.result = static_cast<std::uint8_t>(game::spell_hit_result::landed);
		hit.amount = -(hp_after - hp_before); // healing rides as a NEGATIVE amount (4.32)
		broadcast_spell_hit(hit);
		return;
	}

	void world_runtime::resolve_field_apply_status_outcome(const ground_field& field, client_session* caster,
	                                                       client_session* victim_player, npc* victim_npc,
	                                                       std::uint32_t victim_id, bool direct,
	                                                       const std::string& label, const spell_outcome_def& outcome,
	                                                       bool resisted, double now, std::string& victim_notes,
	                                                       int& notes_kept, int& notes_dropped)
	{
		if (resisted)
		{
			announce_resisted(field.field_id, field.caster_id, victim_id, field.spell_id,
			                  field.element, direct);
			note_victim(victim_notes, notes_kept, notes_dropped, std::format("{} o{} status {} resisted", label, outcome.ordinal,
			                        outcome.status_effect_id));
			return;
		}
		const status_effect_definition* status = m_spells.status_of(outcome.status_effect_id);
		if (status == nullptr)
		{
			// Noted since 2026-09-08 like every other refusal; unreachable, as the loader drops unknown statuses.
			note_victim(victim_notes, notes_kept, notes_dropped, std::format("{} o{} skip status {} not in catalog", label,
			                        outcome.ordinal, outcome.status_effect_id));
			return;
		}
		// A corpse takes no status: a Fire Wall's damage (ordinal 1) comes before its burn (ordinal 2, legacy world 0113).
		const bool alive = victim_player != nullptr ? !victim_player->dead : !victim_npc->dead;
		if (!alive)
		{
			note_victim(victim_notes, notes_kept, notes_dropped, std::format("{} o{} status {} skipped on a corpse", label,
			                        outcome.ordinal, outcome.status_effect_id));
			return;
		}
		std::vector<active_status>& list =
			victim_player != nullptr ? victim_player->statuses : victim_npc->statuses;
		// A ward that stops the cloud stops its affliction rider (user, 2026-09-08: poison landed under Absolute
		// Magic Protection). Asked here, as on the beat resolver; boons still land.
		const bool affliction = outcome_harms_subject(outcome.kind, !status->positive);
		// The arrival grace refuses it first, as on the cast path (HB-0151).
		if (affliction && victim_player != nullptr && arrival_protected(*victim_player, now))
		{
			note_victim(victim_notes, notes_kept, notes_dropped,
			            std::format("{} o{} status {} SKIPPED - arrival grace", label, outcome.ordinal,
			                        outcome.status_effect_id));
			return;
		}
		// The field's snapshot set, as the damage case (legacy world 0112).
		const double magic_scale = catalog_protection_scale(m_spells, list, field.aspects);
		if (affliction && protection_blocks_status(magic_scale))
		{
			// Refused, recorded, and silent on the wire (user, 2026-09-08: the duplicated labels); a field
			// narrates no refusals at all, even a status-only one.
			note_victim(victim_notes, notes_kept, notes_dropped, std::format("{} o{} status {} SKIPPED - IMMUNE magic x{:.2f}", label,
			                        outcome.ordinal, outcome.status_effect_id, magic_scale));
			return;
		}
		// Magnitude not grazed and duration never: a status is a state; only a zero remainder refuses it.
		const int rolled_magnitude =
			outcome.magnitude_max > 0 ? roll_outcome_magnitude(outcome, field.caster_stats) : 0;
		// The same landing floor as the cast path (spells.md 4.78); inert for today's rows.
		const int magnitude = landed_status_magnitude(outcome.magnitude_max, rolled_magnitude);
		const int tick_ms = outcome.tick_ms > 0 ? outcome.tick_ms : status->default_tick_ms;
		// The chain of command (spells.md 4.74): the field's caster, the field, its cast and spell; no session
		// needed, since the field may outlive them.
		const status_source source = field_status_source(field);
		const status_carrier carrier = victim_player != nullptr ? carrier_of(*victim_player) : carrier_of(*victim_npc);
		const bool applied =
			apply_status(carrier, list, *status, magnitude, outcome.duration_ms, tick_ms, source, now);
		// A status runs its whole cycle on a creature, so it is awake from the landing to the expiry.
		if (victim_npc != nullptr)
		{
			wake_creature(*victim_npc, now, scripts::wake_cause::status_landed);
		}
		// A harmful status is an attack (spells.md 4.77), as on the cast path; a logged-out caster marks nobody.
		if (victim_player != nullptr)
		{
			// HB-0431: a summon's affliction marks its summoner
			note_status_aggression(*victim_player, summoner_standing_in(health_source{caster, source.caster_id}).player,
			                       source, affliction, applied, m_combat.criminal.mutual_combat_window_seconds, now);
		}
		if (applied)
		{
			broadcast_status_effects(victim_id, list, now);
			note_victim(victim_notes, notes_kept, notes_dropped, std::format("{} [{}] o{} status {} applied ({} ms)", label,
			                        describe_status_source(source),
			                        outcome.ordinal, outcome.status_effect_id,
			                        outcome.duration_ms));
		}
		return;
	}

	void world_runtime::resolve_field_remove_status_outcome(const ground_field& field, client_session* victim_player,
	                                                        npc* victim_npc, std::uint32_t victim_id, bool direct,
	                                                        const std::string& label, const spell_outcome_def& outcome,
	                                                        bool resisted, double now, std::string& victim_notes,
	                                                        int& notes_kept, int& notes_dropped)
	{
		// Reads chance_pct, as the cast path does, so dispel is not unreliable only inside clouds.
		if (resisted)
		{
			announce_resisted(field.field_id, field.caster_id, victim_id, field.spell_id,
			                  field.element, direct);
			note_victim(victim_notes, notes_kept, notes_dropped, std::format("{} o{} status {} removal resisted", label,
			                        outcome.ordinal, outcome.status_effect_id));
			return;
		}
		std::vector<active_status>& list =
			victim_player != nullptr ? victim_player->statuses : victim_npc->statuses;
		const status_carrier carrier = victim_player != nullptr ? carrier_of(*victim_player) : carrier_of(*victim_npc);
		const int status_effect_id = outcome.status_effect_id;
		const auto dispel = [status_effect_id](std::vector<active_status>& carried)
		{
			return erase_status(carried, status_effect_id);
		};
		if (end_statuses(carrier, list, status_end_reason::dispelled_by_field, dispel))
		{
			broadcast_status_effects(victim_id, list, now);
			note_victim(victim_notes, notes_kept, notes_dropped, std::format("{} o{} status {} removed", label, outcome.ordinal,
			                        outcome.status_effect_id));
		}
		return;
	}

	void world_runtime::resolve_field_restore_pool_outcome(const ground_field& field, client_session* caster,
	                                                       client_session* victim_player, npc* victim_npc,
	                                                       std::uint32_t victim_id, bool direct,
	                                                       const std::string& label, const spell_outcome_def& outcome,
	                                                       bool resisted, double now, std::string& victim_notes,
	                                                       int& notes_kept, int& notes_dropped)
	{
		namespace game = hb::shared::game;

		if (resisted)
		{
			announce_resisted(field.field_id, field.caster_id, victim_id, field.spell_id,
			                  field.element, direct);
			note_victim(victim_notes, notes_kept, notes_dropped, std::format("{} o{} resisted", label, outcome.ordinal));
			return;
		}
		const auto pool = static_cast<game::stat_pool>(outcome.pool);
		const int amount = roll_outcome_magnitude(outcome, field.caster_stats);
		if (pool == game::stat_pool::hp)
		{
			// hp goes down THE health path, the same call heal makes.
			const health_source source{caster, field.caster_id};
			if (victim_player != nullptr)
			{
				apply_health_delta(*victim_player, amount, source, nullptr, now, damage_delivery::field);
			}
			else
			{
				apply_health_delta(*victim_npc, amount, source, nullptr, now, damage_delivery::field);
			}
		}
		else
		{
			const int applied = victim_player != nullptr
			                        ? apply_pool_delta(*victim_player, pool, amount)
			                        : apply_pool_delta(*victim_npc, pool, amount);
			note_victim(victim_notes, notes_kept, notes_dropped, std::format("{} o{} restore {} {} (applied {})", label,
			                        outcome.ordinal, stat_pool_name(outcome.pool), amount,
			                        applied));
		}
		return;
	}

	void world_runtime::resolve_field_drain_pool_outcome(const ground_field& field, client_session* victim_player,
	                                                     npc* victim_npc, std::uint32_t victim_id, bool direct,
	                                                     const std::string& label, const spell_outcome_def& outcome,
	                                                     bool resisted, std::string& victim_notes, int& notes_kept,
	                                                     int& notes_dropped)
	{
		namespace game = hb::shared::game;

		// Drain mirrors the restore through the signed apply_pool_delta (spells.md 4.50 item 5). No splash or
		// graze: every cell of a field is the same hazard.
		if (resisted)
		{
			announce_resisted(field.field_id, field.caster_id, victim_id, field.spell_id,
			                  field.element, direct);
			note_victim(victim_notes, notes_kept, notes_dropped, std::format("{} o{} resisted", label, outcome.ordinal));
			return;
		}
		const auto pool = static_cast<game::stat_pool>(outcome.pool);
		if (pool == game::stat_pool::hp)
		{
			// Unreachable: the validator drops drain on hp, which is damage.
			return;
		}
		const int amount = roll_outcome_magnitude(outcome, field.caster_stats);
		const int applied = victim_player != nullptr
		                        ? apply_pool_delta(*victim_player, pool, -amount)
		                        : apply_pool_delta(*victim_npc, pool, -amount);
		note_victim(victim_notes, notes_kept, notes_dropped, std::format("{} o{} drain {} {} (applied {})", label, outcome.ordinal,
		                        stat_pool_name(outcome.pool), amount, -applied));
		return;
	}
} // namespace hb::server
