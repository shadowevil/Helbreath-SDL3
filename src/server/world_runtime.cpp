#include "world_runtime.h"

#include "shared/game/spawn.h"
#include "shared/util/log.h"
#include "shared/util/precise_sleep.h"
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

// The world runtime's core: construction, config and rules reload, the world clock and the main loop.
// Members declared in world_runtime.h.

namespace hb::server
{

	// The monotonic clock every `now` in this file reads: sampled per tick for the simulation and per request
	// for its arrival; the gap between the two is what the hitch warning reports.
	[[nodiscard]] double world_runtime::monotonic_seconds()
	{
		return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	// Strip chat_trim_bytes from both ends of a chat line. Returns an empty view when nothing survives.
	[[nodiscard]] std::string_view world_runtime::trim_chat_text(std::string_view text)
	{
		const std::size_t first = text.find_first_not_of(chat_trim_bytes);
		if (first == std::string_view::npos)
		{
			return {};
		}
		return text.substr(first, text.find_last_not_of(chat_trim_bytes) - first + 1);
	}

	[[nodiscard]] bool world_runtime::known_contains(const std::vector<std::uint32_t>& ids, std::uint32_t id)
	{
		return std::find(ids.begin(), ids.end(), id) != ids.end();
	}

	void world_runtime::queue_entity_moved(hb::shared::net::connection& conn, std::uint32_t id,
	                                       const hb::shared::game::entity& subject)
	{
		hb::shared::net::motion_entry step;
		step.kind = hb::shared::net::motion_kind::step;
		step.object_id = id;
		step.x = subject.tile_x();
		step.y = subject.tile_y();
		step.direction = subject.facing();
		step.running = subject.is_running();
		queue_motion(conn, step);
	}

	void world_runtime::queue_motion(hb::shared::net::connection& conn, const hb::shared::net::motion_entry& entry)
	{
		namespace net = hb::shared::net;
		std::array<std::uint8_t, net::max_motion_entry_size> bytes{};
		const std::size_t size = entry.encode(bytes);
		conn.append_batch_entry(static_cast<std::uint16_t>(net::message_id::entity_motion_bundle),
		                        std::span<const std::uint8_t>(bytes.data(), size), net::max_motion_bundle_entries);
	}

	std::int64_t world_runtime::as_int64(const hb::shared::db::value& column)
	{
		return std::get<std::int64_t>(column);
	}

	// A nullable integer column: NULL reads as nullopt, anything else non-integer still throws. as_int64 on a
	// NULL cell (a fresh character's cur_hp) would throw bad_variant_access and take the server down.
	std::optional<std::int64_t> world_runtime::as_nullable_int64(const hb::shared::db::value& column)
	{
		if (std::holds_alternative<std::nullptr_t>(column))
		{
			return std::nullopt;
		}
		return std::get<std::int64_t>(column);
	}

	// The value a nullable column is written with: the number, or NULL.
	hb::shared::db::value world_runtime::nullable_cell(const std::optional<std::int64_t>& stored)
	{
		if (stored.has_value())
		{
			return *stored;
		}
		return nullptr;
	}

	// Wall-clock time: every timestamp this file persists is whole Unix seconds; the monotonic loop clock
	// (`now`) is a different clock and is never persisted.
	namespace unix_time = hb::shared::util;
	namespace units = hb::shared::units;

	// The wire's stat count and the shared formula's are one fact: the client indexes this array with
	// primary_stat_of to compute its tooltip bands (spells.md 4.74).
	static_assert(hb::shared::net::character_stat_count == hb::shared::game::primary_stat_count,
	              "the wire's seven-stat array and the shared scaling formula must count the same stats");

	// The one stat_block -> wire array mapping, laid out by primary_stats_of - the same order the spell roll
	// reads, so the client's tooltip and the server's roll cannot disagree.
	std::array<std::uint16_t, hb::shared::net::character_stat_count> world_runtime::to_wire_stats(
		const stat_block& s)
	{
		const std::array<int, hb::shared::game::primary_stat_count> ordered = primary_stats_of(s);
		std::array<std::uint16_t, hb::shared::net::character_stat_count> wire{};
		for (std::size_t i = 0; i < wire.size(); ++i)
		{
			wire[i] = static_cast<std::uint16_t>(ordered[i]);
		}
		return wire;
	}

	world_runtime::world_runtime(hb::shared::db::database& world, map_service& maps, creature_service& creatures,
	                             item_service& items, dialogue_service& dialogue, shop_service& shops,
	                             spell_service& spells, spell_shop_service& spell_shops, sky_service& sky,
	                             persistence_worker& persistence, persistence_worker& cache_reader,
	                             const world_config& config, std::uint16_t interserver_port,
	                             std::uint16_t game_port, std::string bind_address,
	                             chat_command_extension extension, scripts::absent_reference_policy absent_references)
		: m_maps(maps), m_creatures(creatures),
		  m_items(items), m_dialogue(dialogue), m_shops(shops), m_spells(spells), m_spell_shops(spell_shops),
		  m_sky(sky), m_persistence(persistence), m_cache_reader(cache_reader),
		  m_scripts(m_creatures, m_items, m_maps, m_spells, absent_references),
		  m_combat(config.combat), m_leveling(config.leveling), m_ground(config.ground),
		  m_creature_tuning(config.creatures), m_player_tuning(config.players), m_chat_tuning(config.chat),
		  m_script_tuning(config.scripts), m_statistics_tuning(config.statistics), m_summon_tuning(config.summons),
		  m_city_hall_tuning(config.city_hall),
		  m_shop_rates(config.shop), m_city_tax_percent(config.city_tax_percent),
		  m_buyback_pool_max(config.buyback_pool_max),
		  m_bind_address(std::move(bind_address)), m_interserver_port(interserver_port), m_game_port(game_port),
		  m_max_players(config.max_players),
		  m_npc_activation_radius_tiles(activation_radius_tiles(config.creatures.activation_view_percent))
	{
		m_statistics.set_sessions_kept(config.statistics.sessions_kept); // HB-0794: the boot value, not only a reload's
		m_ledger_enforce = config.ledger_enforce; // HB-0887
		m_ledger_audit_minutes = config.ledger_audit_minutes; // HB-0889
		m_economy_pause_seconds = config.economy_pause_seconds; // HB-0845
		// HB-0887: a refused unit's postings leave the mirror; set before the first pump applies a completion
		world_runtime* const ledger_owner = this;
		m_persistence.set_ledger_refusal([ledger_owner](const std::vector<ledger_delta>& postings)
		                                 { ledger_owner->undo_ledger_postings(postings); });
		m_starting_map_id = m_maps.id_of(hb::shared::game::starting_map_name).value_or(no_map_id);
		m_aresden_home_map_id = m_maps.id_of(aresden_home_map).value_or(no_map_id);
		m_elvine_home_map_id = m_maps.id_of(elvine_home_map).value_or(no_map_id);
		m_aresden_revival_map_id = m_maps.id_of(aresden_revival_map).value_or(no_map_id);
		m_elvine_revival_map_id = m_maps.id_of(elvine_revival_map).value_or(no_map_id);
		m_aresden_jail_map_id = m_maps.id_of(aresden_jail_map).value_or(no_map_id);
		m_elvine_jail_map_id = m_maps.id_of(elvine_jail_map).value_or(no_map_id);

		// The world-enter cache the client hash-validates against (plans/partial/cache-system.md); refresh_cache
		// re-hashes it on a timer. NPCs are in-world content, so the world server owns npc_dialogue. The object
		// catalog's resources (gameobject_interactions, object_footprints) are not read from the tables: they are
		// supplied from the catalog the maps apply (HB-0334), so there is one source for what blocks and what is used.
		const std::array cache_owned = {
			hb::shared::net::cache_resource::items,          hb::shared::net::cache_resource::creatures,
			hb::shared::net::cache_resource::npc_dialogue,   hb::shared::net::cache_resource::spells,
			hb::shared::net::cache_resource::status_effects, hb::shared::net::cache_resource::loc_item,
			hb::shared::net::cache_resource::loc_effect,     hb::shared::net::cache_resource::loc_map,
			hb::shared::net::cache_resource::loc_creature,   hb::shared::net::cache_resource::loc_dialogue,
			hb::shared::net::cache_resource::loc_spell,      hb::shared::net::cache_resource::loc_status,
			hb::shared::net::cache_resource::appearance_colors, hb::shared::net::cache_resource::loc_chat_command,
			hb::shared::net::cache_resource::masteries,      hb::shared::net::cache_resource::loc_mastery,
			hb::shared::net::cache_resource::animation,      hb::shared::net::cache_resource::archetypes,
			hb::shared::net::cache_resource::loc_archetype,  hb::shared::net::cache_resource::professions,
			hb::shared::net::cache_resource::loc_profession,
			hb::shared::net::cache_resource::recipes,        hb::shared::net::cache_resource::loc_other,
			hb::shared::net::cache_resource::map_roster, // HB-0794: map id -> the loc_map key
			hb::shared::net::cache_resource::affixes,    hb::shared::net::cache_resource::loc_affix}; // HB-0840
		static_assert(cache_owned.size() <= hb::shared::net::max_cache_resources,
		              "the world's cache cannot own more resources than the enum names");
		const std::array<std::string, 1> cache_locales = {std::string(hb::shared::net::cache_default_locale)};
		if (!m_cache.load(world, cache_owned, cache_locales,
		                  hb::shared::net::cache_build_options{.city_tax_percent = m_city_tax_percent}))
		{
			log::warning("cache: world-enter cache failed to load - clients fall back to raw internal names");
		}
		// Animation timing and the hair roster (HB-0544) pace every entity: a table that fails to load or validate
		// refuses the boot, and it is set before anything spawns (entities copy it). Not /reload-able: restart.
		const std::optional<hb::shared::game::animation_table> animation =
			hb::shared::net::parse_animation_blob(m_cache.structure_bytes(hb::shared::net::cache_resource::animation));
		if (!animation.has_value() || !hb::shared::game::set_animations(*animation))
		{
			throw std::runtime_error("animation: hb_world action_timings / hair_styles did not load as a valid table");
		}
		static_cast<void>(supply_object_catalog_cache()); // nobody is connected yet: nothing to push
		m_chat_command_extension = std::move(extension); // before the load that applies it (HB-0568)
		load_chat_commands(world);
		// An item tint the palette lacks would draw wrong on every client: refused at boot (HB-0450).
		std::string tint_fault;
		if (!item_tints_resolve(tint_fault))
		{
			throw std::runtime_error(tint_fault);
		}
		// An item naming no mastery would train nothing (HB-0489): refused at boot, as the tints are.
		load_mastery_roster();
		load_archetype_roster(); // HB-0629: re-parsed after every cache sweep (apply_cache_sweep)
		load_mastery_step_costs(world); // HB-0490: the gain curve's top step per mastery
		load_profession_roster(world);  // HB-0645: refuses the boot on an item or a rule naming no profession
		load_recipe_catalog(world);     // HB-0661: after the roster, which judges each recipe's skill
		load_resource_areas(world);     // HB-0645: the areas fill on the first tick
		load_rock_settings(world);      // HB-0676: the rock maps; their pools are baked in run()
		load_herb_settings(world);      // HB-0815: the herb maps; their pools are baked in run()
		std::string mastery_fault;
		if (!item_masteries_resolve(mastery_fault))
		{
			throw std::runtime_error(mastery_fault);
		}
		// An item casting a spell the catalog cannot cast would swing or read for nothing (HB-0630).
		std::string cast_fault;
		if (!item_effects_resolve(m_items, m_spells, cast_fault))
		{
			throw std::runtime_error(cast_fault);
		}
		// HB-0840: an affix tint the palette lacks, or a poison naming no status, is refused at boot as the tints are.
		std::string affix_fault;
		if (!affixes_resolve(affix_fault))
		{
			throw std::runtime_error(affix_fault);
		}
		// HB-0856 S.6: a special item whose ability or weapon effect could never apply is refused at boot.
		std::string special_fault;
		if (!special_items_resolve(m_items, m_spells, m_creatures, special_fault))
		{
			throw std::runtime_error(special_fault);
		}

		// The creature save cycle walks the loaded maps in id order; the tick reaches a map's tiles by its id.
		std::vector<map_identity> loaded = m_maps.loaded_maps();
		std::sort(loaded.begin(), loaded.end(),
		          [](const map_identity& left, const map_identity& right) { return left.id < right.id; });
		for (const map_identity& map : loaded)
		{
			m_activity.add_map(map.id);
			const hb::shared::game::map_data* tiles = m_maps.map_of(map.id);
			m_map_data_by_id.emplace(map.id, tiles);
			if (tiles != nullptr)
			{
				m_tiles.add_map(map.id, tiles->width, tiles->height);
				// m_map_data_by_id holds the tiles now; the boot's pass is not a serving stall, so it is not reported
				static_cast<void>(rebuild_regions_of(map.id, region_rebuild_report::quiet));
			}
		}
		seed_tree_nodes(); // HB-0750: every static tree with a rule stands with fresh logs

		rebuild_level_table();

		// The script layers (HB-0395): text calls reach the sink from the first fire, and the state source is in place
		// before anything spawns; open_script_files fills it from the files.
		m_scripts.set_modifier_chance_percent(config.scripts.modifier_chance_percent);
		m_scripts.set_text_sink(&m_script_text);
		m_scripts.set_world(&m_script_bridge);
		m_scripts.set_state_source(&m_script_state);
		m_script_state.set_walks(script_state_walks());
	}

	void world_runtime::open_script_files(const std::filesystem::path& scripts_dir, script_state_mode state_mode)
	{
		std::vector<scripts::script_entry*> entries;
		for (const std::unique_ptr<scripts::script_entry>& entry : m_scripts.registry().entries())
		{
			entries.push_back(entry.get());
		}
		// memory_only (the demo) writes no settings file either: a missing one runs on the code defaults in memory.
		m_script_settings.open(scripts_dir, entries,
		                       state_mode == script_state_mode::memory_only
		                           ? scripts::script_settings_files::missing_file_mode::in_memory
		                           : scripts::script_settings_files::missing_file_mode::write_default);
		if (state_mode == script_state_mode::persisted)
		{
			// Left unopened in memory_only: its step, serialize and drain are no-ops and nothing reaches disk.
			m_script_state.open(scripts_dir / scripts::script_state_store::directory_name, entries);
		}
		// Again, now the files are read: the map and world instances are rebuilt with their saved state, and a filter
		// that reads its settings sees the file's values (no creature exists yet).
		m_scripts.set_state_source(&m_script_state);
		static_cast<void>(m_scripts.relink_creatures(m_npcs));
		// Always, even empty: the resource is served from boot, before anyone connects.
		publish_script_strings();
	}

	scripts::script_state_store::instance_walks world_runtime::script_state_walks()
	{
		scripts::script_state_store::instance_walks walks;
		walks.saved_states = [this](const scripts::script_state_store::state_visitor& visit)
		{ m_scripts.for_each_saved_state(visit); };
		walks.instances = [this](const scripts::script_state_store::instance_visitor& visit)
		{ m_scripts.for_each_instance(visit); };
		return walks;
	}

	void world_runtime::poll_script_settings(double now)
	{
		if (!m_script_settings.is_open() ||
		    now - m_last_script_settings_poll_seconds < scripts::script_settings_files::poll_interval_seconds)
		{
			return;
		}
		m_last_script_settings_poll_seconds = now;
		const scripts::script_settings_files::poll_result polled = m_script_settings.poll();
		if (polled.creature_filters_moved)
		{
			static_cast<void>(m_scripts.relink_creatures(m_npcs));
		}
	}

	void world_runtime::publish_script_strings()
	{
		namespace net = hb::shared::net;
		std::vector<std::pair<std::string, std::vector<std::uint8_t>>> per_locale;
		for (const std::string& locale : m_cache.locales())
		{
			per_locale.emplace_back(locale, m_script_strings.blob(locale));
		}
		const net::cache_service::locale_updates updates =
			m_cache.supply_localized(net::cache_resource::script_strings, std::move(per_locale));
		m_script_strings.mark_published();
		if (!updates.empty() && !m_clients.empty())
		{
			push_cache_updates(updates);
		}
	}

	void world_runtime::flush_script_text()
	{
		namespace net = hb::shared::net;
		// The table first: a client holds every id before any message below names it (one push per tick at most).
		if (m_script_strings.dirty())
		{
			publish_script_strings();
		}
		if (!m_script_text.has_pending())
		{
			return;
		}
		for (const scripts::script_text_layer::line_change& change : m_script_text.take_line_changes())
		{
			net::entity_subtitle_changed message;
			message.object_id = change.creature_ucid;
			message.slot = static_cast<std::uint8_t>(change.slot);
			message.line = m_script_text.line_of(change.creature_ucid, change.slot);
			broadcast_to_observers_of(change.creature_ucid, message.serialize(), false);
		}
		for (const scripts::script_text_layer::notice& notice : m_script_text.take_notices())
		{
			const net::message packed =
				net::script_text{.string_id = notice.string_id, .audience = static_cast<std::uint8_t>(notice.audience)}
					.serialize();
			for (client_session& session : m_clients)
			{
				const bool addressed = notice.audience == net::script_text_audience::announce ||
				                       session.entity.id() == notice.player_id;
				if (session.entered && addressed)
				{
					session.conn.queue_message(packed);
				}
			}
		}
	}

	void world_runtime::rebuild_level_table()
	{
		// the per-level requirement table; log the curve at a few milestones for review/tuning
		m_levels.build(m_leveling);
		hb::log::info("leveling: cap {}, curve base {:.1f} L^{:.2f} x{:.2f} e^({:.4f} L), gained x{:.2f}",
		              m_leveling.max_level, m_leveling.base, m_leveling.exponent, m_leveling.curve_factor,
		              m_leveling.growth, m_leveling.gained_factor);
		std::vector<int> curve_review_levels(leveling_review_levels.begin(), leveling_review_levels.end());
		curve_review_levels.push_back(m_leveling.max_level - 1);
		for (const int level : curve_review_levels)
		{
			if (level >= 1 && level < m_leveling.max_level)
			{
				hb::log::debug("  level {:>3} -> next requires {} exp", level, m_levels.bracket(level));
			}
		}
	}

	void world_runtime::apply_config(const world_config& config)
	{
		// One swap between two ticks (HB-0311, and HB-0253's rule): keep the old values, assign the new, bring every
		// copy live state holds up to date, and only then push to the clients.
		const hb::shared::net::world_rules old_rules = current_rules();
		const combat_config old_combat = m_combat;
		const leveling_config old_leveling = m_leveling;
		const bool shop_moved = config.shop != m_shop_rates;
		const bool bag_limit_lowered = config.ground.inventory_max < m_ground.inventory_max;
		m_combat = config.combat;
		m_leveling = config.leveling;
		m_shop_rates = config.shop;
		m_buyback_pool_max = config.buyback_pool_max; // a lower cap trims at the next sale or shop open
		m_ledger_enforce = config.ledger_enforce;     // HB-0887: the next mismatch follows the new mode
		m_ledger_audit_minutes = config.ledger_audit_minutes; // HB-0889: from the next cycle
		m_economy_pause_seconds = config.economy_pause_seconds; // HB-0845: from the next request
		m_ground = config.ground;
		if (bag_limit_lowered)
		{
			log_bags_over_limit(); // accepted as it is (user, 2026-10-01): nothing is taken, intake waits
		}
		m_creature_tuning = config.creatures;
		m_player_tuning = config.players;
		m_chat_tuning = config.chat;
		m_script_tuning = config.scripts;
		m_statistics_tuning = config.statistics;
		m_statistics.set_sessions_kept(config.statistics.sessions_kept); // a lower cap trims at each file's next close
		m_summon_tuning = config.summons;
		m_city_hall_tuning = config.city_hall;
		m_scripts.set_modifier_chance_percent(config.scripts.modifier_chance_percent);
		m_max_players = config.max_players;
		bool radius_follows_config = true;
#ifdef DEF_CLAUDE_TESTING
		radius_follows_config = !m_activation_radius_overridden;
#endif
		if (radius_follows_config)
		{
			m_npc_activation_radius_tiles = activation_radius_tiles(config.creatures.activation_view_percent);
		}
		const bool clock_moved = m_sky.reconfigure(config.sky);

		const config_swap swap{.curve_moved = m_leveling.base != old_leveling.base ||
		                                      m_leveling.exponent != old_leveling.exponent ||
		                                      m_leveling.growth != old_leveling.growth ||
		                                      m_leveling.curve_factor != old_leveling.curve_factor ||
		                                      m_leveling.max_level != old_leveling.max_level,
		                       .pools_moved = m_combat.max_hp != old_combat.max_hp ||
		                                      m_combat.max_mp != old_combat.max_mp ||
		                                      m_combat.max_sp != old_combat.max_sp,
		                       .hunger_moved = m_combat.hunger_max != old_combat.hunger_max};
		const std::vector<std::uint32_t> levelled = refresh_held_copies(swap);
		if (m_combat.physical != old_combat.physical)
		{
			// HB-0770: the physical rules shape every profile; each owner gets its new numbers at the next flush.
			for (client_session& session : m_clients)
			{
				invalidate_combat_profile(session);
			}
		}
		push_after_swap(swap, levelled, old_rules, shop_moved, clock_moved);
	}

	std::vector<std::uint32_t> world_runtime::refresh_held_copies(const config_swap& swap)
	{
		if (swap.curve_moved)
		{
			rebuild_level_table();
		}
		std::vector<std::uint32_t> levelled;
		for (client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue;
			}
			if (swap.pools_moved)
			{
				// a new maximum trims the current pool, never raises it; the dead stay at 0 HP
				recompute_max_pools(session);
				session.current_hp = std::min(session.current_hp, session.max_hp);
				session.current_mp = std::min(session.current_mp, session.max_mp);
				session.current_sp = std::min(session.current_sp, session.max_sp);
			}
			if (swap.hunger_moved)
			{
				session.max_hunger = m_combat.hunger_max;
				session.hunger = std::min(session.hunger, session.max_hunger);
			}
			if (swap.curve_moved && settle_level(session))
			{
				levelled.push_back(session.entity.id());
			}
		}
		if (!levelled.empty())
		{
			log::warning("config: the new experience curve levelled up {} connected character(s)", levelled.size());
		}
		return levelled;
	}

	void world_runtime::push_after_swap(const config_swap& swap, const std::vector<std::uint32_t>& levelled,
	                                    const hb::shared::net::world_rules& old_rules, bool shop_moved, bool clock_moved)
	{
		const hb::shared::net::world_rules rules = current_rules();
		if (rules != old_rules)
		{
			broadcast_world_rules(rules);
		}
		if (shop_moved)
		{
			// an open shop was priced at the old rates: close it, so nothing is bought at a price nobody was shown
			for (client_session& session : m_clients)
			{
				if (session.entered && session.shop_id != 0)
				{
					end_npc_interaction(session, true);
				}
			}
		}
		for (client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue;
			}
			if (swap.curve_moved)
			{
				send_experience(session);
			}
			const bool levelled_up =
				std::find(levelled.begin(), levelled.end(), session.entity.id()) != levelled.end();
			if (swap.pools_moved || levelled_up)
			{
				send_stats_updated(session);
				broadcast_entity_hp(session);
			}
			if (swap.pools_moved || swap.hunger_moved || levelled_up)
			{
				send_player_vitals(session);
			}
			// HB-0568: unlimited mana switched on (or kept on) tops MP up through the one pool path, which streams it.
			if (m_combat.spells.unlimited_mana && !session.dead && session.current_mp < session.max_mp)
			{
				static_cast<void>(apply_pool_delta(session, hb::shared::game::stat_pool::mp,
				                                   session.max_mp - session.current_mp));
			}
		}
		if (clock_moved)
		{
			push_world_clock();
		}
	}

	hb::shared::net::world_rules world_runtime::current_rules() const
	{
		hb::shared::net::world_rules rules;
		rules.stat_cap_per = m_combat.stat_cap_per;
		rules.stat_total_max = stat_total_max(m_combat, m_leveling);
		rules.attack_swing_ms = m_combat.attack_swing_ms;
		rules.crit_attack_range = m_combat.crit_attack_range;
		rules.hand_damage_floor = m_combat.hand_damage_floor;
		rules.hand_str_per_damage_side = m_combat.hand_str_per_damage_side;
		rules.str_damage_ppm_per_point =
			static_cast<std::int32_t>(std::llround(m_combat.str_damage_per_point * parts_per_million));
		rules.shop_repair_rate_per_mille = m_shop_rates.repair_rate_per_mille;
		rules.ranged_max_range_tiles = m_combat.ranged.max_range_tiles;
		rules.spell_int_requirement_ignored = m_combat.spells.ignore_int_requirement ? 1 : 0;
		// HB-0775: the AGI bow bonus and the full swing's slowest percent (the parser holds it to 0..100)
		rules.agi_damage_bonus_per_mille =
			static_cast<std::int32_t>(std::llround(m_combat.agi_damage_bonus_max * per_mille_unit));
		rules.full_swing_slowest_pct = static_cast<std::uint8_t>(m_combat.full_swing_slowest_pct);
		// HB-0840: the haste floor, for the owner's prediction and the observers' motion
		rules.attack_swing_floor_ms = static_cast<std::uint16_t>(
			std::clamp(m_combat.attack_swing_floor_ms, 0, static_cast<int>(std::numeric_limits<std::uint16_t>::max())));
		// HB-0840 G.5: the poison tooltip's interval; the config holds it to 1 s..1 h
		rules.weapon_poison_tick_ms = static_cast<std::uint32_t>(std::max(0, m_combat.weapon_poison_tick_ms));
		return rules;
	}

	void world_runtime::broadcast_world_rules(const hb::shared::net::world_rules& rules)
	{
		const hb::shared::net::message packed = rules.serialize();
		std::size_t sent = 0;
		for (client_session& session : m_clients)
		{
			if (session.entered)
			{
				session.conn.queue_message(packed);
				++sent;
			}
		}
		log::info("config: pushed world_rules to {} client(s)", sent);
	}

	void world_runtime::push_world_clock()
	{
		// the enter snapshot's phase durations: a push is a resync of a clock the client already runs
		const sky_service::phase_durations phases = m_sky.wire_phase_durations();
		const hb::shared::net::message clock =
			hb::shared::net::world_clock{.time_scaled = m_sky.time_scaled(),
			                             .day_seconds = phases.day_seconds,
			                             .night_seconds = phases.night_seconds}
				.serialize();
		for (client_session& session : m_clients)
		{
			if (session.entered)
			{
				session.conn.queue_message(clock);
			}
		}
		m_last_clock_push_seconds = m_now_seconds;
	}

	hb::shared::net::map_weather world_runtime::map_weather_of(std::int64_t map_id) const
	{
		const sky_service::sky_levels levels = m_sky.levels_of(map_id);
		return hb::shared::net::map_weather{.map_name = std::string(m_maps.label_of(map_id)),
		                                    .clouds = levels.clouds,
		                                    .weather = levels.weather,
		                                    .snow_depth = levels.snow_depth,
		                                    .snow_falls = levels.snow_falls};
	}

	void world_runtime::push_moved_weather()
	{
		// The moved skies that are shown: a building's private row is never sent, so it moves nothing; a building
		// hears its town's weather and snow move below.
		std::set<std::int64_t> moved;
		for (const std::int64_t map_id : m_sky.consume_dirty())
		{
			if (m_sky.resolve_reference(map_id) == map_id)
			{
				moved.insert(map_id);
			}
		}
		for (const std::int64_t map_id : m_sky.snow().consume_dirty())
		{
			moved.insert(map_id);
		}
		if (moved.empty())
		{
			return;
		}
		// one map_weather per map, built once, to each entered player whose map shows a moved sky
		std::unordered_map<std::int64_t, hb::shared::net::message> packed;
		for (client_session& session : m_clients)
		{
			if (!session.entered || !moved.contains(m_sky.resolve_reference(session.map_id)))
			{
				continue;
			}
			auto found = packed.find(session.map_id);
			if (found == packed.end())
			{
				found = packed.emplace(session.map_id, map_weather_of(session.map_id).serialize()).first;
			}
			session.conn.queue_message(found->second);
		}
	}

	void world_runtime::load_holiday_schedule(const std::filesystem::path& file)
	{
		const std::size_t loaded = m_holidays.load_file(file);
		static_cast<void>(m_holidays.refresh(holiday_schedule::local_today()));
		log::info("holidays: {} window(s) loaded, active now: {}", loaded, hb::shared::game::holiday_tag(m_holidays.active()));
	}

	hb::shared::game::holiday world_runtime::active_holiday() const
	{
		return m_holidays.active();
	}

	void world_runtime::set_forced_holiday(std::optional<hb::shared::game::holiday> forced)
	{
		if (forced.has_value())
		{
			m_holidays.force(*forced);
		}
		else
		{
			m_holidays.clear_forced();
		}
		refresh_holiday();
	}

	bool world_runtime::holiday_forced() const
	{
		return m_holidays.is_forced();
	}

	void world_runtime::refresh_holiday()
	{
		if (!m_holidays.refresh(holiday_schedule::local_today()))
		{
			return;
		}
		const hb::shared::net::message announced =
			hb::shared::net::holiday_changed{.holiday = static_cast<std::uint8_t>(m_holidays.active())}.serialize();
		std::size_t sent = 0;
		for (client_session& session : m_clients)
		{
			if (session.entered)
			{
				session.conn.queue_message(announced);
				++sent;
			}
		}
		log::info("holidays: now {}, pushed to {} client(s)", hb::shared::game::holiday_tag(m_holidays.active()), sent);
	}

	void world_runtime::poll_config_reload(double now)
	{
		if (m_config_reloader == nullptr || now - m_last_config_poll_seconds < config_reloader::poll_interval_seconds)
		{
			return;
		}
		m_last_config_poll_seconds = now;
		const std::optional<world_config> reloaded = m_config_reloader->poll(m_held);
		if (reloaded.has_value())
		{
			apply_config(*reloaded);
		}
	}

	void world_runtime::seed_held_maxima(hb::shared::db::database& player)
	{
		// What a lowered cap is checked against (user, 2026-10-01): the highest stat, stat total and level stored.
		const std::vector<std::string> columns = {"strength", "vitality", "dexterity", "intelligence",
		                                          "magic",    "spirit",   "agility",   "level"};
		const hb::shared::db::row_set rows = player.select_rows(std::string(characters_table), columns, {});
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			stat_block stats;
			hb::shared::db::column_index column = 0;
			for (int* stat : {&stats.strength, &stats.vitality, &stats.dexterity, &stats.intelligence, &stats.magic,
			                  &stats.spirit, &stats.agility, &stats.level})
			{
				*stat = row.is_null(column) ? 0 : static_cast<int>(row.int64(column));
				++column;
			}
			m_held.raise(stats);
		}
		log::info("world: {} stored character(s) hold at most {} in one stat and level {} - a reload will not lower a "
		          "cap below these",
		          rows.size(), m_held.per_stat, m_held.level);
	}

	world_runtime::~world_runtime()
	{
		m_cache_reader.stop_and_drain();
		m_persistence.stop_and_drain();
	}

	std::size_t world_runtime::population() const
	{
		std::size_t entered = 0;
		for (const client_session& client : m_clients)
		{
			if (client.entered)
			{
				++entered;
			}
		}
		return entered;
	}

	std::optional<hb::shared::net::preload_response> world_runtime::unsaveable_refusal(
		const hb::shared::net::preload_request& request) const
	{
		// No NEW player joins a world that cannot save him (user decision Q3): MySQL unreachable, or the save
		// queue past its soft limit. Everyone already in plays on in memory.
		if (m_persistence.admits_new_logins())
		{
			return std::nullopt;
		}
		log::warning("preload refused for character {}: the world cannot save right now ({} statement(s) "
		             "pending{})",
		             request.character_id, m_persistence.stats().pending_ops,
		             m_persistence.stats().unreachable ? ", MySQL unreachable" : "");
		hb::shared::net::preload_response response;
		response.ticket = request.ticket;
		response.result = hb::shared::net::preload_result::server_error;
		return response;
	}

	int world_runtime::run(hb::shared::db::database& player, hb::shared::db::database& gamedata, double run_seconds)
	{
		// Before a socket opens: every mint and sale from here on numbers its own row (db_off_tick P3).
		if (!seed_row_id_sequences(player, gamedata))
		{
			return 1;
		}
		seed_held_maxima(player);
		sweep_player_statistics(player); // queued on the statistics' writer ahead of any world entry's read
		if (!m_interserver_listener.listen(m_interserver_port, m_bind_address))
		{
			log::error("world: inter-server listen failed on {}:{}", m_bind_address, m_interserver_port);
			return 1;
		}
		log::info("world: inter-server channel listening on port {} (bound to {})", m_interserver_port, m_bind_address);

		if (!m_game_listener.listen(m_game_port, m_bind_address))
		{
			log::error("world: game listen failed on {}:{}", m_bind_address, m_game_port);
			m_interserver_listener.close();
			return 1;
		}
		log::info("world: game port listening on port {} (bound to {})", m_game_port, m_bind_address);

		// A new sequence every boot (HB-0268): unseeded, the creature rng rolled the same tiles, stats and damage
		// in the same order after every restart.
		std::random_device entropy;
		const std::uint64_t high_word = entropy();
		m_roll.seed((high_word << std::numeric_limits<std::uint32_t>::digits) | entropy());
		const std::uint64_t mana_high_word = entropy();
		m_mana_roll.seed((mana_high_word << std::numeric_limits<std::uint32_t>::digits) | entropy());
		const std::uint64_t attack_high_word = entropy();
		m_attack_roll.seed((attack_high_word << std::numeric_limits<std::uint32_t>::digits) | entropy());
		const std::uint64_t rock_high_word = entropy();
		m_rock_roll.seed((rock_high_word << std::numeric_limits<std::uint32_t>::digits) | entropy());
		const std::uint64_t drop_high_word = entropy();
		m_drop_roll.seed((drop_high_word << std::numeric_limits<std::uint32_t>::digits) | entropy());
		const std::uint64_t impact_high_word = entropy();
		m_impact_roll.seed((impact_high_word << std::numeric_limits<std::uint32_t>::digits) | entropy());
		const std::uint64_t herb_high_word = entropy();
		m_herb_roll.seed((herb_high_word << std::numeric_limits<std::uint32_t>::digits) | entropy());

		// HB-0676: the rock pools baked and the rock state restored before any creature stands on a stored rock's tile.
		build_rock_spawners(gamedata);
		build_herb_spawners(); // HB-0815: the herb pools baked; the first tick fills them

		// Build the creature population from hb_world spawns, resuming persisted instances (the NPC gap noted
		// by the user on 2026-06-14 is closed).
		spawn_npcs(gamedata);

		// resume persisted ground items; not regenerable from hb_world, so a wiped gamedata starts clean
		load_ground_items(gamedata);
		load_town_treasuries(gamedata);
		note_buyback_legacy_drop(gamedata); // HB-0894
		// HB-0887: the ledger after every holder it opens (ground piles, treasuries)
		if (!load_stack_ledger(player, gamedata))
		{
			m_game_listener.close();
			m_interserver_listener.close();
			return 1;
		}
		adopt_ground_items(); // HB-0885 / HB-0892: after the ledger, which names the types made whole at this boot
		// HB-0898: the stack rule held over every player_items row before anyone enters; a failed read refuses the boot
		database_row_source sweep_source(player, gamedata);
		if (!sweep_item_links(sweep_source))
		{
			m_game_listener.close();
			m_interserver_listener.close();
			return 1;
		}
		audit_placeable_items();
		load_placed_objects(player); // HB-0660: the campfires placed before the restart that have not yet expired
		null_dead_affix_ids(); // HB-0840 F.10: an affix deleted while the server was down leaves no id behind

		// The boot reads end here: from the loop on, every database call is a persistence job (db_off_tick P4).

		const auto started = std::chrono::steady_clock::now();
		// seed the periodic-save timer so the first world save happens one interval in, not immediately
		m_last_world_save_seconds = std::chrono::duration<double>(started.time_since_epoch()).count();
		// and the cache sweep: the constructor's load is fresh, so the first sweep is one interval in
		m_last_cache_sweep_seconds = m_last_world_save_seconds;
		// HB-0390 (user, 2026-10-07): every map respawns, and every creature simulates, for the boot window.
		open_boot_window(m_last_world_save_seconds);
#ifdef DEF_CLAUDE_TESTING
		m_last_tile_check_seconds = m_last_world_save_seconds;
#endif
		m_activity.start_cycle(m_last_world_save_seconds);
		on_boot_done(m_last_world_save_seconds);
		bool running = true;
		while (running)
		{
			const auto tick_start = std::chrono::steady_clock::now();
			const double now = std::chrono::duration<double>(tick_start.time_since_epoch()).count();
			m_now_seconds = now; // for the few paths that cannot take it as a parameter (see the member)
			// This tick's phase costs for the hitch warning, cleared so a skipped phase reports 0.
			m_phase_sim_seconds = 0.0;
			m_phase_cache_seconds = 0.0;
			m_phase_sky_seconds = 0.0;
			m_phase_resolver_seconds = 0.0;
			m_phase_persistence_seconds = 0.0;

			// Network every iteration: accept and dispatch; service_clients flushes below.
			accept_peers(now);
			accept_clients();
			service_peers(now);

			// Simulation on the fixed 20 Hz tick; its broadcasts flush in the service_clients pass after.
			if (now - m_last_sim_seconds >= std::chrono::duration<double>(tick_interval).count())
			{
				const double sim_started = monotonic_seconds();
				// The animation clock first (can_start's release is set here), on the real elapsed time, clamped;
				// skipped on the first pass, when the seed would make "elapsed" the uptime.
				advance_entities(m_last_sim_seconds > 0.0
				                     ? std::min(now - m_last_sim_seconds, max_advance_step_seconds)
				                     : 0.0);
				wake_boot_rounds(now); // HB-0647: the next boot round, when one is due
				tick_npcs(now);
				land_secondary_drops(now); // HB-0875: before the reaping, so a landed corpse goes this tick
				reap_dead_creatures(now); // finished corpses, and summons whose conjured lifetime ran out
				// Resurrection offers expire here (spells.md 4.50 item 8): 50 ms jitter on a 30 s window is invisible.
				expire_resurrect_offers(now);
				flush_pending_stances(now); // stance requests held by the flood floor land once it passes
				if (now - m_last_respawn_seconds >= respawn_check_interval_seconds)
				{
					respawn_creatures(now); // refill spawns toward their cap after kills (the dummy + monsters return)
					m_last_respawn_seconds = now;
				}
				step_world_second(now);
				tick_resource_areas(now); // HB-0645: depleted nodes return after their area's delay
				tick_felled_trees(now);   // HB-0750: felled trees return at their own spot
				tick_rock_spawners(hb::shared::util::now_unix_seconds()); // HB-0676: wall clock, as the rows store it
				tick_herb_spawners(now);  // HB-0815: the boot fill, then used plants returning in their area
				tick_placed_objects(now); // HB-0660: placed objects past their time go, on a 1 s cadence
				step_cooking(now);        // HB-0661: crafts whose 2 s wait is over complete
				step_fishing(now);        // HB-0715: chance ticks, dips, pulls and missed windows
				step_herb_gathering(now); // HB-0815: picks whose 2 s wait is over complete
				step_brewing(now);        // HB-0834: brews whose wait is over complete
				step_brew_probes(now);    // HB-0834: probes that waited out their 250 ms answer
				regen_players(now);             // slow base HP regen (entity_hp pushes flush in service_clients)
				// The one status sweep: due ticks, expiries, broadcasts; free while nothing is afflicted.
				tick_status_effects(now);
				// Ground fields after statuses (ground_fields.md 4): an expiring ward is gone before a field reads it,
				// a fresh poison never ticks in its landing window, and the status sweep never walks a shed vector.
				tick_ground_fields(now);
				if (now - m_last_despawn_seconds >= ground_despawn_check_interval_seconds)
				{
					despawn_ground_items(); // retire ground items past their per-item despawn_at
					m_last_despawn_seconds = now;
				}
				if (now - m_last_durability_flush_seconds >= durability_flush_interval_seconds)
				{
					flush_worn_durability(); // the dirty-item snapshot: a unit per player whose gear wore
					flush_mastery_progress(); // HB-0490: mastery gains ride the same cadence
					flush_profession_progress(); // HB-0645: and profession gains
					m_last_durability_flush_seconds = now;
				}
				// Script text set this tick: the strings pushed once, then the lines and notices that name them.
				flush_script_text();
				update_friend_presence(); // HB-0563: one friend_presence per viewer per tick, only what changed
				flush_fishing_bobbers();  // HB-0715: one fishing_bobbers per viewer per tick, only what changed
				flush_herb_gather_motions(); // HB-0815: one herb_gather_motions per viewer per tick
#ifdef DEF_CLAUDE_TESTING
				sample_traffic(now);
#endif
				m_last_sim_seconds = now;
				m_phase_sim_seconds = monotonic_seconds() - sim_started;
				note_boot_window_tick(now, m_phase_sim_seconds);
			}

			// The periodic whole-set sweep; the tick only enqueues it (the reader reads, the completion pushes).
			if (now - m_last_cache_sweep_seconds >= hb::shared::net::cache_recheck_interval_seconds)
			{
				const double cache_started = monotonic_seconds();
				refresh_cache(cache_sweep_trigger_periodic);
				m_last_cache_sweep_seconds = now;
				m_phase_cache_seconds = monotonic_seconds() - cache_started;
			}

			const double sky_started = monotonic_seconds();
			// The sky: advance the clock and each map's weather; push the clock on its cadence, weather where it moved.
			m_sky.update(now);
			if (now - m_last_clock_push_seconds >= m_sky.clock_push_seconds())
			{
				push_world_clock();
				m_last_clock_push_seconds = now;
			}
			if (now - m_last_holiday_check_seconds >= holiday_schedule::check_interval_seconds)
			{
				m_last_holiday_check_seconds = now;
				refresh_holiday(); // HB-0751: a date rollover re-skins the interiors, no restart
			}
			push_moved_weather();
			if (m_sky.checkpoint_due(now))
			{
				// the periodic checkpoint IS the crash tolerance (no shutdown signal); the worker writes it
				enqueue_sky_checkpoint();
			}
			if (m_sky.snow().save_due(now))
			{
				enqueue_snow_save(false); // HB-0905: each changed map at most once per sky.snow.save_min_seconds
			}
			m_phase_sky_seconds = monotonic_seconds() - sky_started;

			const double resolvers_started = monotonic_seconds();
			// HB-0562: the chat log's queued lines go to the writer every few seconds; the 7-day purge runs hourly.
			flush_chat_log(now, false);
			purge_old_chat_messages(now);
			sweep_linked_copy_cache(now); // HB-0844: offline owners' linked copies past chat.link_cache_seconds
			step_mail_expiry(now); // HB-0605: letters past their 7 days go home, read off the tick

			// Teleports fire on the 2 ms poll, not the 50 ms sim tick, so a ready warp does not wait a tick.
			resolve_pending_teleports(now);
			update_jail_locks(); // HB-0767: a sentence that ran out starts its release; a prisoner off the jail map is returned

			// Stops on the 2 ms poll too: a late stop is a visible extra stride (1999's DEF_OBJECTSTOP).
			settle_stopped_players(now);
			// HB-0775: worn items the full stats no longer meet come off first, so the pets and grants below follow.
			settle_worn_requirements();
			// Pets follow equip, death and revive on the same poll, so a pendant shows its pet at once.
			settle_pets();
			// Granted spells follow equip on the same poll, ahead of the casts it may end (HB-0643).
			settle_spell_grants(now);
			// HB-0840: a Critical affix that came off drops the strike pool on the same poll.
			settle_critical_strikes();
			// HB-0857 / HB-0863: the worn ability and the Blood max-HP cut follow every worn change on the same poll.
			settle_special_items(now);
			if (now - m_last_ability_sweep_seconds >= special_ability_sweep_seconds)
			{
				m_last_ability_sweep_seconds = now;
				sweep_special_abilities(now); // E.1: expiry and ready, about once a second
			}

			// Casts resolve on the 2 ms poll, so the spell lands as the wind-up animation ends.
			resolve_pending_casts(now);
			// Arrows land on the same poll, so the number shows as the drawn arrow arrives (HB-0375).
			resolve_pending_arrows(now);
			// Melee swings land at their impact on the same poll, a staff's bolt with them (HB-0637).
			resolve_pending_swings(now);
			m_phase_resolver_seconds = monotonic_seconds() - resolvers_started;

			// The one hand-over per pass to each worker: what was queued since the last pass goes over, and the
			// finished jobs' completions (barrier answers, cache swaps) apply here, before the clients are serviced.
			const double persistence_started = monotonic_seconds();
			m_persistence.pump();
			m_cache_reader.pump();
			m_phase_persistence_seconds = monotonic_seconds() - persistence_started;

			flush_durability_sends(); // HB-0335: one 0x00AB per owner per pass, last value per item
			flush_mastery_sends(); // HB-0490: one 0x0205 per owner per pass, however many gains it held
			flush_profession_sends(); // HB-0645: one 0x0222 per owner per pass
			flush_combat_stats();     // HB-0770: one 0x023A per owner whose profile moved this pass
			flush_statistics_pushes(now); // HB-0794: one 0x023C per open Statistics tab per push interval, if it moved
			service_clients(now); // flush queued messages + read/dispatch incoming client packets, every iteration
			settle_ledger(); // HB-0887: every stack touched this pass against its ledger balance
			step_ledger_audit(); // HB-0889: the server-wide audit and orphan sweep, one read at a time
			if (now - m_last_world_save_seconds >= world_save_interval_seconds)
			{
				save_world(save_trigger_periodic, false); // safety-net flush of every live player
				m_last_world_save_seconds = now;
			}
			step_creature_saves(now); // creatures go one map per step, only the ones awake since its last step
			// A changed worldserver.json is swapped in here, between two ticks, never inside one.
			poll_config_reload(now);
			// And the script settings files on the same cadence; the state files on theirs (sect. 5a).
			poll_script_settings(now);
			m_script_state.step(now, m_script_tuning.state_save_seconds);
			// HB-0794: the online players' statistics, every flush_seconds; the tick only hands the changes over.
			m_statistics.step(now, m_statistics_tuning.flush_seconds, statistics_time::now());
#ifdef DEF_CLAUDE_TESTING
			// On the live world: a tile-change site that forgot to sync the index shows up here.
			if (now - m_last_tile_check_seconds >= tile_index_check_interval_seconds)
			{
				if (!tiles_match_scan())
				{
					log::error("world: the tile index disagrees with a full scan of the players and creatures");
				}
				m_last_tile_check_seconds = now;
			}
#endif
			const std::size_t expired = m_pending.sweep(now);
			if (expired != 0)
			{
				log::info("world: {} unclaimed reservation(s) expired", expired);
			}

			const bool expired_run = run_seconds > 0.0 &&
			    std::chrono::duration<double>(tick_start - started).count() >= run_seconds;
			if (expired_run || m_stop_requested.load(std::memory_order_relaxed))
			{
				running = false;
				continue;
			}
			hb::shared::util::precise_sleep_until(tick_start + network_poll_interval);
		}

		log::info("world: shutting down ({} player(s), {} login link(s) open)", m_clients.size(),
		          m_peers.size());
		m_ledger_audit_closed = true; // HB-0889: no audit read is queued from here on
		announce_shutdown();
		// Every script's state, after world_before_shutdown's subscribers ran, landed before the process ends.
		m_script_state.save_and_drain();
		// HB-0794: announce_shutdown closed every session; anything left closes here, then every file lands.
		m_statistics.end_all(statistics_time::now());
		m_statistics.drain();
		save_world(save_trigger_shutdown, true); // every live player position and the creature population, on a clean shutdown
		enqueue_sky_checkpoint(); // and the clock + per-map weather, so the sky resumes
		enqueue_snow_save(true);  // HB-0905: and every map's snow, past its per-map throttle
		// Everything queued lands before the process ends, or is logged as lost when MySQL is gone (user Q3/Q4).
		// The reader first: a recheck in flight only swaps a cache nobody will be sent.
		m_cache_reader.stop_and_drain();
		flush_chat_log(monotonic_seconds(), true); // the last chat lines join the writer's final drain
		m_persistence.stop_and_drain();
		for (client_session& session : m_clients)
		{
			unload_inventory(session); // the save above already read the bags
		}
		m_clients.clear();
		m_peers.clear();
		m_game_listener.close();
		m_interserver_listener.close();
		return 0;
	}
} // namespace hb::server
