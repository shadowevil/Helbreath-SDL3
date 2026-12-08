#include "world_runtime.h"

#include "persistence_provenance.h"

#include "schema/models/models.h"

#include "shared/net/timing.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The world runtime's saves: players, stats, worn durability, creatures and the sky checkpoint.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace unix_time = hb::shared::util;
	namespace units = hb::shared::units;

	std::size_t world_runtime::save_player(client_session& session)
	{
		if (!session.entered || session.character_id == 0)
		{
			return 0;
		}
		// Death is never persisted (user rule): a dead player saves the state they revive into, full hp at home.
		std::int64_t save_map = session.map_id;
		int save_x = session.entity.tile_x();
		int save_y = session.entity.tile_y();
		int save_dir = session.entity.facing();
		int save_hp = session.current_hp;
		if (session.dead)
		{
			save_hp = session.max_hp;
			const map_teleport home = revive_target_for(session).teleport;
			if (const auto spawn =
			        m_maps.resolve_spawn(home.dest_map_id, home.dest_x, home.dest_y, default_spawn_facing))
			{
				save_map = home.dest_map_id;
				save_x = spawn->x;
				save_y = spawn->y;
				save_dir = spawn->direction;
			}
			// An unresolvable home saves full hp at the current tile: still a live state.
		}
		// One atomic unit: position, pools, identity and stats land together, with the wear worn since the last
		// flush, so a crash never restores a position from one moment and pools from another.
		write_unit unit = atomic_unit(unit_player_save);
		// A session's map always came from the catalog, so a miss is a fault: the position stays as last saved.
		if (m_maps.name_of(save_map) != nullptr)
		{
			unit.ops.push_back(position_row_update(session.character_id,
			                                       {{"map_id", save_map},
			                                        {"x", static_cast<std::int64_t>(save_x)},
			                                        {"y", static_cast<std::int64_t>(save_y)},
			                                        {"direction", static_cast<std::int64_t>(save_dir)}}));
		}
		else
		{
			log::error("save position skipped for character {} ('{}'): map id {} is not in hb_world",
			           session.character_id, session.name, save_map);
		}
		// The pools and the PvP identity (once loaded but never written back).
		unit.ops.push_back(
			character_row_update(session.character_id,
			                     {{"cur_hp", static_cast<std::int64_t>(save_hp)},
			                      {"cur_mp", static_cast<std::int64_t>(session.current_mp)},
			                      {"cur_sp", static_cast<std::int64_t>(session.current_sp)},
			                      {"critical_strikes", static_cast<std::int64_t>(session.critical_strikes)},
			                      {"hunger", static_cast<std::int64_t>(session.hunger)},
			                      {"level", static_cast<std::int64_t>(session.stats.level)},
			                      {"experience", static_cast<std::int64_t>(session.experience)},
			                      {"engagement", static_cast<std::int64_t>(session.entity.get_engagement())},
			                      {"criminal_count", static_cast<std::int64_t>(session.entity.get_criminal_count())}}));
		// HB-0767: the jail sentence rides the same unit: its remaining time while it runs (counted down online
		// only), nothing once it is over (release_jail deletes the row).
		if (jail_locked(session))
		{
			unit.ops.push_back(jail_row_overwrite(session.character_id, session.jail_map_id,
			                                      static_cast<std::int64_t>(std::ceil(jail_remaining_seconds(session)))));
		}
		// The stat block + unspent pool alongside (banks the world-enter reconciliation + any allocation).
		unit.ops.push_back(stats_statement(session));
		take_worn_durability(session, unit);
		take_mastery_progress(session, unit); // HB-0490: gains not yet flushed land with the save
		take_profession_progress(session, unit); // HB-0645
		const std::size_t statements = unit.ops.size();
		enqueue_player_unit(session.character_id, std::move(unit));
		log::debug("save queued: character {} -> '{}' ({},{}) dir {}{} - {} statement(s)", session.character_id,
		           save_map, save_x, save_y, save_dir, session.dead ? " (dead -> revived state)" : "", statements);
		return statements;
	}

	write_op world_runtime::stats_statement(const client_session& session)
	{
		return character_row_update(
			session.character_id,
			{{"strength", static_cast<std::int64_t>(session.stats.strength)},
			 {"vitality", static_cast<std::int64_t>(session.stats.vitality)},
			 {"dexterity", static_cast<std::int64_t>(session.stats.dexterity)},
			 {"intelligence", static_cast<std::int64_t>(session.stats.intelligence)},
			 {"magic", static_cast<std::int64_t>(session.stats.magic)},
			 {"spirit", static_cast<std::int64_t>(session.stats.spirit)},
			 {"agility", static_cast<std::int64_t>(session.stats.agility)},
			 {"unspent_stat_points", static_cast<std::int64_t>(std::max(0, session.unspent_stat_points))}});
	}

	void world_runtime::persist_stats(const client_session& session)
	{
		if (!session.entered || session.character_id == 0)
		{
			return;
		}
		m_held.raise(session.stats); // an allocation may be the new highest stat a cap must stay above
		write_unit unit = atomic_unit(unit_player_stats);
		unit.ops.push_back(stats_statement(session));
		enqueue_player_unit(session.character_id, std::move(unit));
	}

	std::size_t world_runtime::save_all_players()
	{
		std::size_t statements = 0;
		for (client_session& session : m_clients)
		{
			if (session.entered)
			{
				statements += save_player(session);
			}
		}
		return statements;
	}

	void world_runtime::save_world(std::string_view trigger, bool with_creatures)
	{
		// Runs after service_clients in the loop, so the tick hitch warning never sees it: timed and reported here.
		// Rows are only queued for the worker; the periodic save is players only (creatures: step_creature_saves).
		const double started = monotonic_seconds();
		const std::size_t player_statements = save_all_players();
		const double players_done = monotonic_seconds();
		const std::size_t creatures = with_creatures ? save_all_creatures(started) : 0;
		const double finished = monotonic_seconds();
		const double total_seconds = finished - started;
		const bool hitch = total_seconds >= loop_hitch_warn_seconds;
		const std::string creature_part =
			with_creatures ? std::format("{} moved creature(s) queued in {:.1f} ms", creatures,
			                             (finished - players_done) * units::milliseconds_per_second)
			               : std::string("creatures are saved by the map cycle");
		const std::string line = std::format(
			"world save ({}): {:.1f} ms on the tick for {} statement(s) - {} player statement(s) queued in {:.1f} ms, {}{}",
			trigger, total_seconds * units::milliseconds_per_second, player_statements + creatures, player_statements,
			(players_done - started) * units::milliseconds_per_second, creature_part, hitch ? " - HITCH" : "");
		if (hitch)
		{
			log::warning("{}", line);
		}
		else if (trigger != save_trigger_periodic)
		{
			log::info("{}", line); // the shutdown save is a milestone; a routine periodic one is not
		}
	}

	void world_runtime::enqueue_player_unit(std::int64_t character_id, write_unit unit)
	{
		if (unit.ops.empty())
		{
			return;
		}
		// The serial the barriers compare against: a character's last unit queued (sect. 4.5).
		m_character_last_write[character_id] = ++m_write_serial;
		unit.characters.push_back(character_id); // HB-0845: named if a shutdown drops it unsaved
		const bool holds = unit.holds_items;
		m_persistence.enqueue(std::move(unit));
		if (holds)
		{
			hold_unit_characters({character_id}); // HB-0845: behind the unit
		}
	}

	void world_runtime::take_worn_durability(client_session& session, write_unit& unit)
	{
		if (session.worn_item_row_ids.empty())
		{
			return;
		}
		const std::int64_t stamp = unix_time::to_db(unix_time::now_unix_seconds());
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (session.worn_item_row_ids.contains(item.id))
			{
				unit.ops.push_back(item_row_update(
					item.id, {{"current_durability", static_cast<std::int64_t>(item.current_durability)},
					            {"last_updated", stamp}}));
			}
		}
		session.worn_item_row_ids.clear(); // a row id no longer owned left with its row
	}

	void world_runtime::flush_worn_durability()
	{
		for (client_session& session : m_clients)
		{
			if (!session.entered || session.worn_item_row_ids.empty())
			{
				continue;
			}
			write_unit unit = atomic_unit(unit_durability);
			take_worn_durability(session, unit);
			enqueue_player_unit(session.character_id, std::move(unit));
		}
	}

	bool world_runtime::seed_row_id_sequences(hb::shared::db::database& player, hb::shared::db::database& gamedata)
	{
		// MAX + 1, read once before the world serves; the world is the one writer of both tables (user Q5).
		// HB-0898: player_items row ids number only rows; the uiids are their own sequence (seed_uiid_sequence).
		const std::int64_t item_max = player.max_of(std::string(player_items_table), std::string(player_items_key));
		if (!seed_uiid_sequence(player))
		{
			return false;
		}
		if (!m_quarantine_ids.seed(player.max_of(std::string(item_quarantine_table), std::string(item_quarantine_key))) ||
		    !m_flag_event_ids.seed(player.max_of(std::string(flag_events_table), std::string(flag_events_key))) ||
		    !m_stack_correction_ids.seed(
				player.max_of(std::string(stack_corrections_table), std::string(stack_corrections_key))) || // HB-0887
		    !m_ledger_audit_ids.seed(player.max_of(std::string(ledger_audits_table), std::string(ledger_audits_key)))) // HB-0889
		{
			log::error("world: could not read the highest item_quarantine / flag_events / stack_corrections / ledger_audits "
			           "id - the world will not serve");
			return false;
		}
		// HB-0889: letters and buy-back rows are numbered past every id a ledger balance names too, so a new holder never
		// takes the id of one whose row is gone (its balances wait for the orphan sweep).
		const std::int64_t buyback_max =
			ledger_seed_floor(gamedata.max_of(std::string(buyback_history_table), std::string(buyback_history_key)),
			                  highest_balance_holder(player, ledger_holder::buyback));
		const std::int64_t command_log_max =
			player.max_of(std::string(chat_command_log_table), std::string(chat_command_log_key));
		const std::int64_t mail_max =
			ledger_seed_floor(player.max_of(std::string(mail_letters_table), std::string(mail_letters_key)),
			                  highest_balance_holder(player, ledger_holder::letter));
		if (!m_mail_letter_ids.seed(mail_max))
		{
			log::error("world: could not read the highest mail_letters id - the world will not serve");
			return false;
		}
		if (!m_command_log_ids.seed(command_log_max))
		{
			log::error("world: could not read the highest chat_command_log id - the world will not serve");
			return false;
		}
		if (!m_placed_object_ids.seed(player.max_of(std::string(placed_gameobjects_table), std::string(placed_gameobjects_key))))
		{
			log::error("world: could not read the highest placed_gameobjects id - the world will not serve");
			return false;
		}
		if (!m_item_ids.row_ids.seed(item_max) || !m_buyback_ids.seed(buyback_max))
		{
			log::error("world: could not read the highest player_items row / buyback_history id - the world cannot "
			           "number new rows and will not serve");
			return false;
		}
		log::info("world: new player_items ids from {}, buyback_history ids from {} (MAX + 1)", item_max + 1,
		          buyback_max + 1);
		return true;
	}

	bool world_runtime::seed_uiid_sequence(hb::shared::db::database& player)
	{
		// Above every uiid any table or the watermark names: a removed top uiid is never issued again (HB-0898).
		const std::int64_t provenance_max = player.max_of(std::string(item_provenance_table), std::string(uiid_column));
		const std::int64_t provenance_id_max =
			player.max_of(std::string(item_provenance_table), std::string(item_provenance_key));
		const std::int64_t flag_max = player.max_of(std::string(flag_events_table), std::string(uiid_column));
		const hb::shared::db::row_set mark =
			player.select_rows(std::string(hb::shared::schema::models::item_uiid_watermark_table),
			                   {std::string(reserved_through_column)},
			                   {{std::string(item_uiid_watermark_key), hb::shared::schema::models::item_uiid_watermark_row_id}});
		if (provenance_max < 0 || provenance_id_max < 0 || flag_max < 0)
		{
			log::error("world: could not read the highest item uiid - the world cannot mint items and will not serve");
			return false;
		}
		const std::int64_t reserved = mark.empty() ? 0 : mark[0].int64(0);
		const std::int64_t high = std::max({provenance_max, provenance_id_max, flag_max, reserved});
		if (!m_item_ids.uiids.seed(high))
		{
			log::error("world: the highest item uiid ({}) is past the last one - the world will not serve", high);
			return false;
		}
		// The first block is written before any socket opens, so the first mint is already covered.
		const std::uint32_t first_block = m_item_ids.uiids.reserve_block();
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		const std::int64_t written = player.upsert(
			std::string(hb::shared::schema::models::item_uiid_watermark_table),
			{{std::string(item_uiid_watermark_key), hb::shared::schema::models::item_uiid_watermark_row_id},
			 {std::string(reserved_through_column), static_cast<std::int64_t>(first_block)},
			 {"reserved_at", now}});
		if (written < 0)
		{
			log::error("world: the item uiid watermark could not be written - the world will not serve");
			return false;
		}
		world_runtime* const runtime = this;
		m_item_ids.uiids.on_raise([runtime](std::uint32_t reserved_through)
		{
			write_unit unit = atomic_unit(unit_uiid_watermark);
			unit.ops.push_back(uiid_watermark_raise(reserved_through, unix_time::to_db(unix_time::now_unix_seconds())));
			runtime->m_persistence.enqueue(std::move(unit));
		});
		warn_uiid_headroom();
		log::info("world: new item uiids from {} (reserved through {})", high + 1, first_block);
		return true;
	}

	void world_runtime::warn_uiid_headroom() const
	{
		const std::uint64_t left = m_item_ids.uiids.remaining();
		if (left < uiid_sequence::last / uiid_error_divisor)
		{
			log::error("world: only {} item uiids are left of {} - whole items stop being minted when they run out", left,
			           uiid_sequence::last);
		}
		else if (left < uiid_sequence::last / uiid_warning_divisor)
		{
			log::warning("world: only {} item uiids are left of {}", left, uiid_sequence::last);
		}
	}

	creature_save_image world_runtime::save_image_of(const npc& instance)
	{
		return creature_save_image{.x = instance.entity.tile_x(),
		                           .y = instance.entity.tile_y(),
		                           .direction = static_cast<int>(instance.entity.facing()),
		                           .current_hp = instance.current_hp,
		                           .current_mp = instance.current_mp};
	}

	void world_runtime::enqueue_sky_checkpoint()
	{
		std::optional<write_unit> unit = m_sky.checkpoint_unit();
		if (!unit.has_value())
		{
			return; // nothing moved since the last one
		}
		unit->on_refused = [this] { on_sky_checkpoint_refused(); };
		m_persistence.enqueue(std::move(*unit));
	}

	void world_runtime::on_sky_checkpoint_refused()
	{
		m_sky.checkpoint_refused();
		enqueue_sky_map_check();
	}

	void world_runtime::enqueue_snow_save(bool all)
	{
		std::optional<write_unit> unit = m_sky.snow().save_unit(m_now_seconds, all);
		if (!unit.has_value())
		{
			return; // no map's snow moved past its throttle
		}
		unit->on_refused = [this]
		{
			m_sky.snow().save_refused();
			enqueue_sky_map_check(); // season_map_state rows go with their map, as sky_state rows do
		};
		m_persistence.enqueue(std::move(*unit));
	}

	void world_runtime::enqueue_sky_map_check()
	{
		// A map deleted from hb_world takes its sky_state row with it, and the key to maps then refuses the
		// upsert: ask which maps are left, so the next checkpoint goes without the missing ones.
		m_persistence.enqueue(read_job{
			std::string(job_sky_maps), [this](hb::shared::db::connection& connection) -> persistence_completion
			{
				connection_row_source source(connection);
				std::optional<std::vector<std::int64_t>> present = sky_service::read_world_map_ids(source);
				if (!present.has_value())
				{
					return {}; // the read failed (logged); the next refusal asks again
				}
				return [this, present = std::move(*present)] { m_sky.drop_missing_maps(present); };
			}});
	}

	const row_shape& world_runtime::creature_row_shape()
	{
		static const row_shape shape{hb::shared::db::schema_kind::gamedata,
		                             std::string(spawned_creatures_table),
		                             {"ucid", "spawn_id", "creature_id", "x", "y", "direction", "max_hp", "current_hp",
		                              "max_mp", "current_mp", "dodge"},
		                             {"ucid"}};
		return shape;
	}

	hb::shared::db::value_row world_runtime::creature_row(const npc& instance, const creature_save_image& image)
	{
		// In creature_row_shape's column order.
		return {static_cast<std::int64_t>(instance.entity.id()),
		        static_cast<std::int64_t>(instance.spawn_id),
		        static_cast<std::int64_t>(instance.creature_id),
		        static_cast<std::int64_t>(image.x),
		        static_cast<std::int64_t>(image.y),
		        static_cast<std::int64_t>(image.direction),
		        static_cast<std::int64_t>(instance.max_hp),
		        static_cast<std::int64_t>(image.current_hp),
		        static_cast<std::int64_t>(instance.max_mp),
		        static_cast<std::int64_t>(image.current_mp),
		        static_cast<std::int64_t>(instance.dodge)};
	}

	write_op world_runtime::take_creature_insert(npc& instance, double now)
	{
		instance.saved = save_image_of(instance);
		instance.last_synced_seconds = now;
		return shaped_row(write_kind::insert, creature_row_shape(), creature_row(instance, instance.saved));
	}

	std::optional<write_op> world_runtime::take_creature_save(npc& instance, double now, bool force)
	{
		if (instance.dead || !instance.is_persisted())
		{
			return std::nullopt; // a corpse is about to be reaped (its row removed); a summon or random spawn has none
		}
		const creature_save_image image = save_image_of(instance);
		if (image == instance.saved && !force)
		{
			return std::nullopt;
		}
		instance.saved = image;
		instance.last_synced_seconds = now;
		return shaped_row(write_kind::overwrite, creature_row_shape(), creature_row(instance, image));
	}

	write_unit world_runtime::take_all_creature_saves(std::vector<npc>& population, double now, bool force)
	{
		write_unit moved;
		moved.label = std::string(unit_creature_save);
		moved.report = true;
		for (npc& instance : population)
		{
			if (std::optional<write_op> row = take_creature_save(instance, now, force))
			{
				moved.ops.push_back(std::move(*row));
			}
		}
		return moved;
	}

	std::size_t world_runtime::save_all_creatures(double now)
	{
		// Shutdown only: every creature the gate passes, as one unit behind every insert queued before it.
		bool resave = false;
#ifdef DEF_CLAUDE_TESTING
		resave = m_resave_every_creature;
#endif
		write_unit moved = take_all_creature_saves(m_npcs, now, resave);
		const std::size_t queued = moved.ops.size();
		if (queued != 0)
		{
			m_persistence.enqueue(std::move(moved));
		}
		return queued;
	}

	world_runtime::creature_save_step world_runtime::save_map_creatures(creature_activity& activity,
	                                                                    std::int64_t map_id, const npc_lookup& find,
	                                                                    persistence_worker& persistence, double now,
	                                                                    bool resave_all)
	{
		creature_save_step step;
		write_unit unit;
		unit.label = std::format("{} (map {})", unit_creature_map_save, map_id);
		const auto examine = [&step, &unit, now, resave_all](npc& subject)
		{
			++step.examined;
			if (!subject.dead && subject.is_persisted() && save_image_of(subject) != subject.saved)
			{
				++step.changed;
			}
			if (std::optional<write_op> row = take_creature_save(subject, now, resave_all))
			{
				unit.ops.push_back(std::move(*row));
			}
		};
		// One lookup per listed creature, and no other: the step's cost is what was awake, never the map or world.
		for (const std::uint32_t id : activity.take_changed(map_id, now))
		{
			npc* subject = find(id);
			if (subject == nullptr)
			{
				continue;
			}
			// Whoever is still awake may change again, so it stays listed for the map's next step.
			subject->save_listed = false;
			if (subject->awake)
			{
				activity.relist(*subject);
			}
			if (!resave_all)
			{
				examine(*subject);
			}
		}
		if (resave_all)
		{
			// The Debug full resave: the whole map, changed or not.
			for (const std::uint32_t id : activity.roster_of(map_id))
			{
				if (npc* subject = find(id))
				{
					examine(*subject);
				}
			}
		}
		step.written = unit.ops.size();
		if (step.written != 0)
		{
			persistence.enqueue(std::move(unit));
		}
		return step;
	}

	void world_runtime::step_creature_saves(double now)
	{
		const std::optional<std::int64_t> due = m_activity.take_due_map(now);
		if (!due.has_value())
		{
			return;
		}
		bool resave = false;
#ifdef DEF_CLAUDE_TESTING
		resave = m_resave_every_creature;
#endif
		// Runs after service_clients, where the tick hitch warning does not look: timed and reported here.
		const double started = monotonic_seconds();
		const creature_save_step step = save_map_creatures(
			m_activity, *due, [this](std::uint32_t id) { return find_npc(id); }, m_persistence, now, resave);
		const double spent = monotonic_seconds() - started;
		if (spent >= loop_hitch_warn_seconds)
		{
			log::warning("world: creature save step - map {} took {:.1f} ms on the tick for {} row(s) - HITCH", *due,
			             spent * units::milliseconds_per_second, step.written);
		}
	}
} // namespace hb::server
