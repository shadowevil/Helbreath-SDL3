#include "world_runtime.h"

#include "schema_identity.h"

#include "shared/game/dialogue.h"
#include "shared/game/item.h"
#include "shared/game/relationship.h"
#include "shared/game/shop.h"
#include "shared/game/spawn.h"
#include "shared/game/spell.h"
#include "shared/net/ports.h"
#include "shared/net/timing.h"
#include "shared/util/ascii.h"
#include "shared/util/log.h"
#include "shared/util/precise_sleep.h"
#include "shared/util/self_test.h"
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <format>
#include <initializer_list>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <variant>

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
		hb::shared::net::entity_moved message;
		message.object_id = id;
		message.x = subject.tile_x();
		message.y = subject.tile_y();
		message.direction = subject.facing();
		message.running = subject.is_running() ? 1 : 0;
		conn.queue_message(message.serialize());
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
	                             chat_log& chat, persistence_worker& persistence, persistence_worker& cache_reader,
	                             const world_config& config, std::uint16_t interserver_port,
	                             std::uint16_t game_port, std::string bind_address)
		: m_maps(maps), m_creatures(creatures),
		  m_items(items), m_dialogue(dialogue), m_shops(shops), m_spells(spells), m_spell_shops(spell_shops),
		  m_sky(sky), m_chat_log(chat), m_persistence(persistence), m_cache_reader(cache_reader),
		  m_combat(config.combat), m_leveling(config.leveling), m_ground(config.ground),
		  m_creature_tuning(config.creatures), m_player_tuning(config.players), m_chat_tuning(config.chat),
		  m_shop_rates(config.shop),
		  m_bind_address(std::move(bind_address)), m_interserver_port(interserver_port), m_game_port(game_port),
		  m_max_players(config.max_players), m_sim_report_interval_seconds(config.sim_report_seconds),
		  m_npc_activation_radius_tiles(activation_radius_tiles(config.creatures.activation_view_percent))
	{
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
			hb::shared::net::cache_resource::loc_spell,      hb::shared::net::cache_resource::loc_status};
		const std::array<std::string, 1> cache_locales = {std::string(hb::shared::net::cache_default_locale)};
		if (!m_cache.load(world, cache_owned, cache_locales))
		{
			log::warning("cache: world-enter cache failed to load - clients fall back to raw internal names");
		}
		static_cast<void>(supply_object_catalog_cache()); // nobody is connected yet: nothing to push

		// The creature save cycle walks the loaded maps in id order; the tick reaches a map's tiles by its id.
		std::vector<map_identity> loaded = m_maps.loaded_maps();
		std::sort(loaded.begin(), loaded.end(),
		          [](const map_identity& left, const map_identity& right) { return left.id < right.id; });
		for (const map_identity& map : loaded)
		{
			m_activity.add_map(map.id);
			const hb::shared::game::map_data* tiles = m_maps.map_of(map.name);
			m_map_data_by_id.emplace(map.id, tiles);
			if (tiles != nullptr)
			{
				m_tiles.add_map(map.id, tiles->width, tiles->height);
				m_regions_by_id[map.id].build(map_passability(*tiles), tiles->width, tiles->height);
			}
		}

		rebuild_level_table();
	}

	void world_runtime::rebuild_level_table()
	{
		// the per-level requirement table; log the curve at a few milestones for review/tuning
		m_levels.build(m_leveling);
		hb::log::info("leveling: cap {}, curve base {:.1f} L^{:.2f} x{:.2f}, gained x{:.2f}", m_leveling.max_level,
		              m_leveling.base, m_leveling.exponent, m_leveling.curve_factor, m_leveling.gained_factor);
		std::vector<int> curve_review_levels(leveling_review_levels.begin(), leveling_review_levels.end());
		curve_review_levels.push_back(m_leveling.max_level - 1);
		for (const int level : curve_review_levels)
		{
			if (level >= 1 && level < m_leveling.max_level)
			{
				hb::log::info("  level {:>3} -> next requires {} exp", level, m_levels.bracket(level));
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
		const bool bag_limit_lowered = config.ground.inventory_item_max < m_ground.inventory_item_max;
		m_combat = config.combat;
		m_leveling = config.leveling;
		m_shop_rates = config.shop;
		m_ground = config.ground;
		if (bag_limit_lowered)
		{
			log_bags_over_limit(); // accepted as it is (user, 2026-10-01): nothing is taken, intake waits
		}
		m_creature_tuning = config.creatures;
		m_player_tuning = config.players;
		m_chat_tuning = config.chat;
		m_max_players = config.max_players;
		m_sim_report_interval_seconds = config.sim_report_seconds;
		bool radius_follows_config = true;
#ifdef DEF_CLAUDE_TESTING
		radius_follows_config = !m_activation_radius_overridden;
#endif
		if (radius_follows_config)
		{
			m_npc_activation_radius_tiles = activation_radius_tiles(config.creatures.activation_view_percent);
		}
		const bool clock_moved = m_sky.reconfigure(config.sky);
		m_chat_log.reconfigure(config.chat_log);

		const config_swap swap{.curve_moved = m_leveling.base != old_leveling.base ||
		                                      m_leveling.exponent != old_leveling.exponent ||
		                                      m_leveling.curve_factor != old_leveling.curve_factor ||
		                                      m_leveling.max_level != old_leveling.max_level,
		                       .pools_moved = m_combat.max_hp != old_combat.max_hp ||
		                                      m_combat.max_mp != old_combat.max_mp ||
		                                      m_combat.max_sp != old_combat.max_sp,
		                       .hunger_moved = m_combat.hunger_max != old_combat.hunger_max};
		const std::vector<std::uint32_t> levelled = refresh_held_copies(swap);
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
		rules.hand_damage_min = m_combat.hand_damage_min;
		rules.hand_damage_max = m_combat.hand_damage_max;
		rules.str_damage_bonus_per_mille =
			static_cast<std::int32_t>(std::llround(m_combat.str_damage_bonus_max * per_mille_unit));
		rules.defense_k = m_combat.defense_k;
		rules.defense_cap_per_mille = static_cast<std::int32_t>(std::llround(m_combat.defense_cap * per_mille_unit));
		rules.shop_buyback_markup_per_mille = m_shop_rates.buyback_markup_per_mille;
		rules.shop_repair_rate_per_mille = m_shop_rates.repair_rate_per_mille;
		rules.shop_max_buy_quantity = m_shop_rates.max_buy_quantity;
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

	hb::shared::net::preload_response world_runtime::handle_preload(
		const hb::shared::net::preload_request& request, double now, stored_character loaded)
	{
		using hb::shared::net::preload_result;
		if (std::optional<hb::shared::net::preload_response> refusal = unsaveable_refusal(request))
		{
			return *refusal;
		}
		hb::shared::net::preload_response response;
		response.ticket = request.ticket;

		switch (loaded.status)
		{
		case stored_character_status::loaded:
			break;
		case stored_character_status::read_failed:
			// A failed read is not a missing character, and never an empty inventory.
			log::warning("preload refused for character {}: the character read failed", request.character_id);
			response.result = preload_result::server_error;
			return response;
		case stored_character_status::not_found:
			log::warning("preload rejected: no character id {}", request.character_id);
			response.result = preload_result::character_not_found;
			return response;
		case stored_character_status::not_owned:
			log::warning("preload rejected: character {} not owned by account {}", request.character_id,
			             request.account_id);
			response.result = preload_result::character_not_found;
			return response;
		}
		// One session per character: a second would load the same items beside the first's live copy, and both
		// could then drop them (duplication). The old session must close before the character enters again.
		if (find_session_by_character(static_cast<std::int64_t>(request.character_id)) != nullptr)
		{
			log::warning("preload refused for character {}: it is still in the world on another session",
			             request.character_id);
			response.result = preload_result::already_in_game;
			return response;
		}

		// Stored position, falling back to the starting map's initial point when absent.
		std::string map_name{hb::shared::game::starting_map_name};
		int x = hb::shared::game::position_use_initial_point;
		int y = hb::shared::game::position_use_initial_point;
		int direction = hb::shared::game::default_spawn_direction;
		if (loaded.position.has_value())
		{
			const stored_position& position = *loaded.position;
			const std::string* stored_map = m_maps.name_of(position.map_id);
			if (stored_map == nullptr)
			{
				// the character_position key to maps makes this unreachable; never guess a map if it happens
				log::warning("preload rejected: character {} stands on map id {}, which hb_world lacks",
				             request.character_id, position.map_id);
				response.result = preload_result::position_invalid;
				return response;
			}
			map_name = *stored_map;
			x = static_cast<int>(position.x);
			y = static_cast<int>(position.y);
			direction = static_cast<int>(position.direction);
		}

		const auto spawn = m_maps.resolve_spawn(map_name, x, y, direction);
		if (!spawn.has_value())
		{
			response.result = preload_result::position_invalid;
			return response;
		}

		if (m_pending.size() + population() >= m_max_players)
		{
			log::warning("preload rejected: world full ({} in world, {} reserved)", population(),
			             m_pending.size());
			response.result = preload_result::world_full;
			return response;
		}

		log::info("preload reserved: '{}' (id {}) at ({},{}) on '{}' [ticket {}] - {} item(s), {} spell(s), {} "
		          "buy-back row(s), read in {:.1f} ms after {:.1f} ms queued",
		          request.character_name, request.character_id, spawn->x, spawn->y, map_name, request.ticket,
		          loaded.items.size(), loaded.spells.size(), loaded.buyback.size(), loaded.read_milliseconds,
		          loaded.queued_milliseconds);
		pending_entry entry;
		entry.ticket = request.ticket;
		entry.account_id = static_cast<std::int64_t>(request.account_id);
		entry.character_id = static_cast<std::int64_t>(request.character_id);
		entry.character_name = request.character_name;
		entry.map_name = map_name;
		entry.spawn = *spawn;
		entry.deadline_seconds = now + hb::shared::net::preload_claim_timeout_seconds;
		entry.character = std::move(loaded);
		m_pending.reserve(std::move(entry));
		response.result = preload_result::ok;
		return response;
	}

	void world_runtime::accept_peers(double now)
	{
		for (int i = 0; i < max_accepts_per_tick; ++i)
		{
			hb::shared::net::tcp_socket incoming;
			if (m_interserver_listener.accept(incoming) != hb::shared::net::socket_result::ok)
			{
				break;
			}
			m_peers.push_back(peer_session{hb::shared::net::connection(std::move(incoming))});
			m_peers.back().accepted_at_seconds = now;
			m_peers.back().link_id = m_next_link_id++;
			log::info("login link connected ({} active), awaiting its hb_schema hello", m_peers.size());
		}
	}

	bool world_runtime::verify_peer(peer_session& peer, const hb::shared::net::message& received)
	{
		using namespace hb::shared::net;

		const auto id = peek_message_id(received);
		if (!id.has_value() || *id != message_id::interserver_hello)
		{
			log::warning("login link closed: its first message was not interserver_hello (0x{:04x})",
			             id.has_value() ? static_cast<std::uint16_t>(*id) : 0);
			return false;
		}
		const auto hello = interserver_hello::deserialize(received);
		if (!hello.has_value())
		{
			log::warning("login link closed: malformed interserver_hello");
			return false;
		}
		const interserver_hello_response response = answer_interserver_hello(*hello, schema_library_hash());
		peer.conn.queue_message(response.serialize());
		if (response.verdict != interserver_verdict::accepted)
		{
			log::error("login link refused: hb_schema mismatch - world {}, login {}; rebuild both servers from one "
			           "source state",
			           schema_library_hash(), printable_schema_hash(hello->schema_hash));
			return false;
		}
		peer.verified = true;
		log::info("login link verified (hb_schema {})", schema_library_hash());
		return true;
	}

	void world_runtime::dispatch_peer(peer_session& peer, const hb::shared::net::message& received)
	{
		using namespace hb::shared::net;

		const auto id = peek_message_id(received);
		if (!id.has_value())
		{
			return;
		}
		switch (*id)
		{
		case message_id::preload_request:
			route_preload_request(peer, received);
			break;
		case message_id::preload_cancel:
			route_preload_cancel(received);
			break;
		case message_id::character_presence_request:
			route_presence_request(peer, received);
			break;
		default:
			log::warning("unhandled inter-server message id 0x{:04x}", static_cast<std::uint16_t>(*id));
			break;
		}
	}

	void world_runtime::route_preload_request(peer_session& peer, const hb::shared::net::message& received)
	{
		const auto request = hb::shared::net::preload_request::deserialize(received);
		if (!request.has_value())
		{
			log::warning("malformed preload_request - ignored");
			return;
		}
		// Refused now: a read behind a stalled queue would only run out the login server's timeout.
		if (const std::optional<hb::shared::net::preload_response> refusal = unsaveable_refusal(*request))
		{
			peer.conn.queue_message(refusal->serialize());
			return;
		}
		defer_preload(peer.link_id, *request);
	}

	void world_runtime::defer_preload(std::uint64_t link_id, const hb::shared::net::preload_request& request)
	{
		// The read IS the barrier (sect. 4.5, P4): on the writer, in queue order, it sees every unit queued
		// before it - a relog's logout save included - and nothing queued after it.
		const std::uint64_t barrier_serial = ++m_write_serial;
		m_deferred_preloads.insert(request.ticket);
		const auto character_id = static_cast<std::int64_t>(request.character_id);
		const auto account_id = static_cast<std::int64_t>(request.account_id);
		const std::chrono::steady_clock::time_point queued_at = std::chrono::steady_clock::now();
		m_persistence.enqueue(read_job{
			std::string(job_preload),
			[this, link_id, request, barrier_serial, character_id, account_id,
			 queued_at](hb::shared::db::connection& connection) -> persistence_completion
			{
				// R5: the read uses the writer's connection and copied ids; `this` is only copied into the
				// completion, which runs on the tick.
				using milliseconds = std::chrono::duration<double, std::milli>;
				const std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
				connection_row_source source(connection);
				stored_character loaded = load_stored_character(source, character_id, account_id);
				loaded.queued_milliseconds = milliseconds(began - queued_at).count();
				loaded.read_milliseconds = milliseconds(std::chrono::steady_clock::now() - began).count();
				return [this, link_id, request, barrier_serial, loaded = std::move(loaded)]() mutable
				{ answer_preload(link_id, request, barrier_serial, std::move(loaded)); };
			}});
	}

	void world_runtime::answer_preload(std::uint64_t link_id, const hb::shared::net::preload_request& request,
	                                   std::uint64_t barrier_serial, stored_character loaded)
	{
		if (m_deferred_preloads.erase(request.ticket) == 0)
		{
			log::info("preload [ticket {}] cancelled while its read was queued - nothing reserved", request.ticket);
			return;
		}
		hb::shared::net::connection* peer = find_peer(link_id);
		if (peer == nullptr)
		{
			log::warning("preload [ticket {}] dropped: its login link closed while the read was queued",
			             request.ticket);
			return;
		}
		hb::shared::net::preload_response response;
		if (written_since(static_cast<std::int64_t>(request.character_id), barrier_serial))
		{
			// It played and left again behind the read, so what was read is already stale.
			log::warning("preload refused for character {}: written again while its read was queued",
			             request.character_id);
			response.ticket = request.ticket;
			response.result = hb::shared::net::preload_result::server_error;
		}
		else
		{
			response = handle_preload(request, monotonic_seconds(), std::move(loaded));
		}
		peer->queue_message(response.serialize());
	}

	void world_runtime::route_preload_cancel(const hb::shared::net::message& received)
	{
		const auto request = hb::shared::net::preload_cancel::deserialize(received);
		if (!request.has_value())
		{
			log::warning("malformed preload_cancel - ignored");
			return;
		}
		m_pending.cancel(request->ticket);
		m_deferred_preloads.erase(request->ticket);
		log::info("preload cancelled [ticket {}]", request->ticket);
	}

	void world_runtime::route_presence_request(peer_session& peer, const hb::shared::net::message& received)
	{
		const auto request = hb::shared::net::character_presence_request::deserialize(received);
		if (!request.has_value())
		{
			// no reply: the login server times out and refuses the delete, which is the safe answer
			log::warning("malformed character_presence_request - ignored");
			return;
		}
		const hb::shared::net::character_presence_response immediate = handle_character_presence(*request);
		if (immediate.presence != hb::shared::net::character_presence::absent)
		{
			peer.conn.queue_message(immediate.serialize()); // a refusal cannot be stale
			return;
		}
		defer_presence(peer.link_id, *request);
	}

	void world_runtime::defer_presence(std::uint64_t link_id,
	                                   const hb::shared::net::character_presence_request& request)
	{
		// "Absent" lets the login server delete, so it is said only once every unit of the character queued before
		// the question has landed (sect. 4.5): a unit landing after the delete would meet the keys.
		const std::uint64_t barrier_serial = ++m_write_serial;
		m_persistence.enqueue(read_job{
			std::string(job_presence_barrier),
			[this, link_id, request, barrier_serial](hb::shared::db::connection&) -> persistence_completion
			{
				// `this` is only copied into the completion, which runs on the tick (R5).
				return [this, link_id, request, barrier_serial] { answer_presence(link_id, request, barrier_serial); };
			}});
	}

	void world_runtime::answer_presence(std::uint64_t link_id,
	                                    const hb::shared::net::character_presence_request& request,
	                                    std::uint64_t barrier_serial)
	{
		const auto character_id = static_cast<std::int64_t>(request.character_id);
		hb::shared::net::character_presence_response response;
		response.query_id = request.query_id;
		response.presence = settled_presence(find_session_by_character(character_id) != nullptr,
		                                     m_pending.has_character(character_id),
		                                     written_since(character_id, barrier_serial));
		if (response.presence == hb::shared::net::character_presence::absent)
		{
			m_character_last_write.erase(character_id); // settled: nothing of it is in flight
		}
		log::info("presence: character {} (account {}) is {} after its barrier [query {}]", request.character_id,
		          request.account_id,
		          response.presence == hb::shared::net::character_presence::absent ? "absent" : "back in play",
		          request.query_id);
		hb::shared::net::connection* peer = find_peer(link_id);
		if (peer == nullptr)
		{
			return; // the login server's own timeout refuses the delete
		}
		peer->queue_message(response.serialize());
	}

	hb::shared::net::character_presence world_runtime::settled_presence(bool entered_session,
	                                                                    bool pending_reservation,
	                                                                    bool written_after_barrier)
	{
		// Written behind the barrier means it came back and left again: its latest rows may be in flight.
		if (written_after_barrier)
		{
			return hb::shared::net::character_presence::in_world;
		}
		return presence_verdict(entered_session, pending_reservation);
	}

	bool world_runtime::written_since(std::int64_t character_id, std::uint64_t barrier_serial) const
	{
		const auto found = m_character_last_write.find(character_id);
		return found != m_character_last_write.end() && found->second > barrier_serial;
	}

	hb::shared::net::connection* world_runtime::find_peer(std::uint64_t link_id)
	{
		for (peer_session& peer : m_peers)
		{
			if (peer.link_id == link_id && peer.verified)
			{
				return &peer.conn;
			}
		}
		return nullptr;
	}

	hb::shared::net::character_presence world_runtime::presence_verdict(bool entered_session, bool pending_reservation)
	{
		using hb::shared::net::character_presence;
		if (entered_session)
		{
			return character_presence::in_world;
		}
		return pending_reservation ? character_presence::entering : character_presence::absent;
	}

	hb::shared::net::character_presence_response world_runtime::handle_character_presence(
		const hb::shared::net::character_presence_request& request) const
	{
		const auto character_id = static_cast<std::int64_t>(request.character_id);
		hb::shared::net::character_presence_response response;
		response.query_id = request.query_id;
		response.presence = presence_verdict(find_session_by_character(character_id) != nullptr,
		                                     m_pending.has_character(character_id));
		log::info("presence: character {} (account {}) is {} [query {}]", request.character_id, request.account_id,
		          response.presence == hb::shared::net::character_presence::in_world   ? "in the world"
		          : response.presence == hb::shared::net::character_presence::entering ? "entering (reserved)"
		                                                                                : "absent",
		          request.query_id);
		return response;
	}

	void world_runtime::service_peers(double now)
	{
		std::vector<hb::shared::net::message> received;
		for (auto peer = m_peers.begin(); peer != m_peers.end();)
		{
			received.clear();
			const bool alive = peer->conn.pump_receive(received);
			// Messages after a refusal in the same pump are never dispatched.
			bool refused = false;
			for (const auto& incoming : received)
			{
				if (peer->verified)
				{
					dispatch_peer(*peer, incoming);
				}
				else if (!verify_peer(*peer, incoming))
				{
					refused = true;
					break;
				}
			}
			if (!peer->verified && !refused && now - peer->accepted_at_seconds > peer_hello_deadline_seconds)
			{
				log::warning("login link closed: no interserver_hello within {:.0f}s of connecting",
				             peer_hello_deadline_seconds);
				refused = true;
			}
			// flushed BEFORE a refused link closes, so the refusal and the world's hash reach the login server
			if (!alive || !peer->conn.flush() || refused)
			{
				peer->conn.close();
				peer = m_peers.erase(peer);
				log::info("login link disconnected ({} active)", m_peers.size());
				continue;
			}
			++peer;
		}
	}

	void world_runtime::accept_clients()
	{
		for (int i = 0; i < max_accepts_per_tick; ++i)
		{
			hb::shared::net::tcp_socket incoming;
			if (m_game_listener.accept(incoming) != hb::shared::net::socket_result::ok)
			{
				break;
			}
			m_clients.push_back(client_session{hb::shared::net::connection(std::move(incoming)), false, 0, 0,
			                                   std::string{}, std::string{}, hb::shared::game::player{}, 0.0});
			// stamps the fixed pre-entry deadline now, not at its 0.0 default - see client_session::
			// accepted_at_seconds and world_enter_deadline_seconds.
			m_clients.back().accepted_at_seconds = m_now_seconds;
			m_clients.back().accept_sequence = ++m_accept_sequence;
			log::info("client connected ({} session(s))", m_clients.size());
		}
	}

	hb::shared::net::world_enter_response world_runtime::handle_world_enter(
		client_session& session, const hb::shared::net::world_enter_request& request)
	{
		using hb::shared::net::world_enter_result;
		hb::shared::net::world_enter_response response;

		auto claimed = m_pending.claim(request.ticket);
		if (!claimed.has_value() || claimed->character_name != request.character)
		{
			log::warning("world enter rejected: bad/expired ticket or name mismatch [ticket {}]",
			             request.ticket);
			response.result = world_enter_result::bad_ticket;
			return response;
		}

		// Occupancy is re-checked at CLAIM time: preload validates terrain only, so two entries could claim one
		// tile. Same rule as a move (tile_occupied); same-tick claims resolve in processing order.
		const std::string& enter_map_name = claimed->map_name;
		const hb::shared::game::map_data* enter_map = m_maps.map_of(enter_map_name);
		int land_x = claimed->spawn.x;
		int land_y = claimed->spawn.y;
		const bool landed =
			enter_map != nullptr &&
			resolve_landing_tile(
				claimed->spawn.x, claimed->spawn.y, tile_recovery_radius_tiles,
				[this, enter_map, &enter_map_name](int x, int y)
				{ return enter_map->is_passable(x, y) && !tile_occupied(enter_map_name, x, y, 0); },
				land_x, land_y);
		if (!landed)
		{
			// No result value means "tile taken" (adding one is a wire change), so this is server_error.
			log::warning("world enter rejected: no free tile within {} of ({},{}) on '{}' for character {} "
			             "('{}')",
			             tile_recovery_radius_tiles, claimed->spawn.x, claimed->spawn.y, claimed->map_name,
			             claimed->character_id, claimed->character_name);
			response.result = world_enter_result::server_error;
			return response;
		}
		if (land_x != claimed->spawn.x || land_y != claimed->spawn.y)
		{
			log::info("world enter: ({},{}) on '{}' was occupied - landed character {} ('{}') at ({},{}) "
			          "instead",
			          claimed->spawn.x, claimed->spawn.y, claimed->map_name, claimed->character_id,
			          claimed->character_name, land_x, land_y);
			claimed->spawn.x = land_x;
			claimed->spawn.y = land_y;
		}

		// The character the preload read (db_off_tick P4): nothing here reads the database.
		stored_character& preloaded = claimed->character;
		const stored_character_row& row = preloaded.row;

		hb::shared::game::appearance look;
		look.sex = static_cast<std::uint8_t>(row.sex);
		look.skin = static_cast<std::uint8_t>(row.skin);
		look.hair_style = static_cast<std::uint8_t>(row.hair_style);
		look.hair_color = static_cast<std::uint8_t>(row.hair_color);
		look.underwear_color = static_cast<std::uint8_t>(row.underwear_color);
		const std::string name = row.name;
		const auto level = static_cast<std::uint16_t>(row.level);

		// Pool MAXIMA derive from the stats; the current pools are restored from the row below, clamped to them.
		stat_block stats;
		stats.strength = static_cast<int>(row.strength);
		stats.vitality = static_cast<int>(row.vitality);
		stats.dexterity = static_cast<int>(row.dexterity);
		stats.intelligence = static_cast<int>(row.intelligence);
		stats.magic = static_cast<int>(row.magic);
		stats.spirit = static_cast<int>(row.spirit);
		stats.agility = static_cast<int>(row.agility);
		stats.level = static_cast<int>(level);
		int unspent_points = static_cast<int>(row.unspent_stat_points);

		// Stats are enforced, never refused (user, 2026-10-03): a build that fails the check goes back to the base
		// with every earned point to spend again; a sound one only has its unspent pool reconciled.
		const stat_block stored_stats = stats;
		const stat_check checked = check_entry_stats(stats, m_combat.stat_cap_per, m_leveling.points_per_level);
		const bool stats_reset = !checked.reasons.empty();
		if (stats_reset)
		{
			const std::array<int, hb::shared::game::primary_stat_count> old = primary_stats_of(stored_stats);
			log::warning("stat enforcement: character {} ('{}') level {}: {} - stats str {} vit {} dex {} int {} mag {} "
			             "spi {} agi {} reset to {} each; unspent {} -> {}",
			             claimed->character_id, row.name, stats.level, checked.reasons, old[0], old[1], old[2], old[3],
			             old[4], old[5], old[6], hb::shared::net::character_stat_base, unspent_points, checked.unspent);
			unspent_points = checked.unspent;
		}
		else if (checked.unspent != unspent_points)
		{
			log::info("world enter: character {} point reconcile (stored unspent {} -> {}; allocated {}, earned {})",
			          claimed->character_id, unspent_points, checked.unspent, checked.allocated, checked.earned);
			unspent_points = checked.unspent;
		}

		const int max_hp = m_combat.max_hp.evaluate(stats);
		const int max_mp = m_combat.max_mp.evaluate(stats);
		const int max_sp = m_combat.max_sp.evaluate(stats);
		// a reload may have lowered the bar while the character was away
		const int hunger = std::clamp(static_cast<int>(row.hunger), 0, m_combat.hunger_max);

		const std::uint32_t object_id = m_next_object_id++;
		session.entered = true;
		session.character_id = claimed->character_id;
		session.account_id = claimed->account_id;
		session.name = name;
		session.map_name = claimed->map_name;
		session.map_id = map_id_of(session.map_name);
		session.entity.set_id(object_id);
		session.entity.set_tile(static_cast<std::int16_t>(claimed->spawn.x),
		                        static_cast<std::int16_t>(claimed->spawn.y));
		sync_tile(session);
		session.entity.set_direction(static_cast<std::uint8_t>(claimed->spawn.direction));
		session.entity.look() = look;
		// identity: team + PvP state from the character row (default traveler/civilian/innocent for now).
		const auto player_faction =
			static_cast<hb::shared::game::faction>(static_cast<std::uint8_t>(row.faction));
		session.entity.set_faction(player_faction);
		session.entity.set_engagement(
			static_cast<hb::shared::game::engagement>(static_cast<std::uint8_t>(row.engagement)));
		// A count, never a flag (was is_criminal until the standards wave).
		session.entity.set_criminal_count(static_cast<int>(row.criminal_count));
		session.stats = stats; // kept for the vitals formulas + the HP-regen dice roll
		m_held.raise(stats);
		session.unspent_stat_points = unspent_points;
		if (stats_reset)
		{
			persist_stats(session); // the reset build is saved now, through the normal stats unit
		}
		// Restore the saved pools clamped to the max; NULL (never saved, a fresh character) starts full.
		const auto restore_pool = [](const std::optional<std::int64_t>& stored, int maximum)
		{
			return stored.has_value() ? std::clamp(static_cast<int>(*stored), 0, maximum) : maximum;
		};
		recompute_max_pools(session);
		session.current_hp = restore_pool(row.cur_hp, max_hp);
		session.current_mp = restore_pool(row.cur_mp, max_mp);
		session.current_sp = restore_pool(row.cur_sp, max_sp);
		// Nobody enters dead: death is never persisted, and a loaded hp of 0 (a crash before the save) revives to full.
		if (session.current_hp <= 0)
		{
			session.current_hp = max_hp;
		}
		// experience earned into the current level (per-level storage); clamp negatives away
		session.experience = static_cast<std::uint64_t>(std::max<std::int64_t>(0, row.experience));
		session.hunger = hunger;
		session.max_hunger = m_combat.hunger_max;
		// A curve changed while the character was away may owe it levels (HB-0311): settled as a kill would settle
		// them, before the response, so it already carries the new level, points and pools.
		if (settle_level(session))
		{
			log::info("world enter: character {} reached level {} under the current experience curve",
			          claimed->character_id, session.stats.level);
		}
		session.spawn_x = claimed->spawn.x; // respawn point for now (faction-home town comes later)
		session.spawn_y = claimed->spawn.y;

		// Owned items, held as the ready-to-send wire shape. An unknown item_id stays in the database but is not
		// served (the cross-db reference contract).
		session.inventory.clear();
		session.item_usage_counts.clear();
		session.worn_item_guids.clear();
		// The load's own repairs (a NULL durability made concrete, a broken piece taken off), queued write-behind.
		write_unit fixups = atomic_unit(unit_enter_fixup);
		const std::int64_t fixup_stamp = unix_time::to_db(unix_time::now_unix_seconds());
		for (const stored_item& item_row : preloaded.items)
		{
			const int item_id = static_cast<int>(item_row.item_id);
			const item_definition* def = m_items.definition_of(item_id);
			if (def == nullptr)
			{
				log::warning("inventory: character {} owns unknown item_id {} (kept in db, not served)",
				             claimed->character_id, item_id);
				continue;
			}
			// The wire carries per-instance state only; the client resolves the definition from its items cache.
			hb::shared::net::inventory_item item;
			item.guid = static_cast<std::uint64_t>(item_row.guid);
			item.item_id = static_cast<std::uint32_t>(item_id);
			item.quantity = static_cast<std::uint32_t>(item_row.quantity);
			item.location = static_cast<std::uint8_t>(item_row.location);
			item.pos_x = static_cast<std::int16_t>(item_row.pos_x);
			item.pos_y = static_cast<std::int16_t>(item_row.pos_y);
			item.pos_z = static_cast<std::uint8_t>(item_row.pos_z);
			// A NULL durability takes the definition's max once and is written back; an indestructible item (max 0,
			// a stackable like gold) reads 0/0 and keeps its NULL, so a load never rewrites stored data.
			const std::optional<std::int64_t>& stored_durability = item_row.current_durability;
			int durability = def->max_durability;
			if (stored_durability.has_value())
			{
				durability = static_cast<int>(*stored_durability);
			}
			else if (def->max_durability > 0)
			{
				fixups.ops.push_back(
					item_row_update(item.guid, {{"current_durability", static_cast<std::int64_t>(durability)}}));
			}
			durability = std::clamp(durability, 0, def->max_durability);
			item.current_durability = static_cast<std::uint16_t>(durability);
			item.max_durability = static_cast<std::uint16_t>(def->max_durability);
			// A broken item is never worn (user, 2026-09-08). Only the database can hold one equipped, so it is
			// repaired here on load rather than refused by every reader.
			if (item.location == location_equipped && item.max_durability > 0 && item.current_durability == 0)
			{
				item.location = location_inventory;
				fixups.ops.push_back(item_row_update(
					item.guid,
					{{"location", static_cast<std::int64_t>(location_inventory)}, {"last_updated", fixup_stamp}}));
				log::info("durability: character {} entered wearing BROKEN item guid {} - auto-unequipped on "
				          "load (a broken item is never worn)",
				          claimed->character_id, item.guid);
			}
			const int usage_count = static_cast<int>(item_row.usage_count);
			if (usage_count != 0)
			{
				session.item_usage_counts[item.guid] = usage_count;
			}
			session.inventory.push_back(item);
		}
		log::info("inventory: character {} loaded {} item(s)", claimed->character_id, session.inventory.size());
		session.buyback_pool = std::move(preloaded.buyback);

		// The spell book (spells.md 4.14). Statuses are never persisted, so a relog sheds them, as in 1999.
		session.statuses.clear();
		session.cast_armed = false;
		session.cast_released = false;
		load_character_spells(session, preloaded.spells);
		// the client now loads the map and cannot act: nothing hunts or harms the character until it can
		begin_arrival_grace(session, m_now_seconds);
		enqueue_player_unit(session.character_id, std::move(fixups));

		response.result = world_enter_result::ok;
		response.object_id = object_id;
		response.map_name = claimed->map_name;
		response.x = claimed->spawn.x;
		response.y = claimed->spawn.y;
		response.direction = static_cast<std::uint8_t>(claimed->spawn.direction);
		response.look = look;
		response.name = name;
		response.level = static_cast<std::uint16_t>(session.stats.level);
		// Experience into the level plus the next requirement (0 at the cap), so the client's bar is a pure ratio.
		response.experience = session.experience;
		response.experience_next = m_levels.bracket(session.stats.level);
		response.stats = to_wire_stats(session.stats);
		response.unspent_stat_points = static_cast<std::uint16_t>(std::max(0, session.unspent_stat_points));
		response.hp = session.current_hp;
		response.max_hp = session.max_hp;
		response.mp = session.current_mp;
		response.max_mp = session.max_mp;
		response.sp = session.current_sp;
		response.max_sp = session.max_sp;
		response.hunger = session.hunger;
		response.max_hunger = session.max_hunger;
		// the rules (caps, swing, reach, sheet maths, shop rates) follow in world_rules (admit_to_world)
		response.faction = static_cast<std::uint8_t>(session.entity.get_faction());
		response.engagement = static_cast<std::uint8_t>(session.entity.get_engagement());
		response.criminal_count = session.entity.get_criminal_count();
		response.damage_allowed = m_maps.damage_allowed(claimed->map_name) ? 1 : 0;

		// Pools print as current/maximum: a label that showed only the maxima was misread once (2026-09-06).
		log::info("player entered: '{}' (object {}) at ({},{}) on '{}' [hp {}/{} mp {}/{} sp {}/{} hunger {}/{}]",
		          name, object_id, claimed->spawn.x, claimed->spawn.y, claimed->map_name, session.current_hp,
		          session.max_hp, session.current_mp, session.max_mp, session.current_sp, session.max_sp,
		          session.hunger, session.max_hunger);
		return response;
	}

	bool world_runtime::arrival_grace_active(double grace_until, bool dead, double now)
	{
		return !dead && now < grace_until;
	}

	bool world_runtime::input_ends_arrival_grace(hb::shared::net::message_id id)
	{
		using hb::shared::net::message_id;
		return id != message_id::server_time_request && id != message_id::move_request;
	}

	bool world_runtime::arrival_protected(const client_session& session, double now)
	{
		return arrival_grace_active(session.arrival_grace_until, session.dead, now);
	}

	void world_runtime::hold_movement_after(client_session& session, double action_end)
	{
		session.move_hold_until =
			std::max(session.move_hold_until, action_end + hb::shared::game::post_action_move_hold_seconds);
	}

	std::optional<hb::shared::net::move_reject_reason> world_runtime::recovery_refusal(const client_session& session,
	                                                                                  double now)
	{
		if (now < session.flinch_until)
		{
			return hb::shared::net::move_reject_reason::staggered;
		}
		if (now < session.move_hold_until - move_hold_skew_tolerance_seconds)
		{
			return hb::shared::net::move_reject_reason::action_recovery;
		}
		return std::nullopt;
	}

	void world_runtime::begin_arrival_grace(client_session& session, double now)
	{
		session.arrival_grace_until = now + m_player_tuning.arrival_grace_seconds;
		log::debug("arrival grace: '{}' on '{}' is protected for {:.0f} s or until its first input", session.name,
		           session.map_name, m_player_tuning.arrival_grace_seconds);
	}

	void world_runtime::end_arrival_grace(client_session& session, std::string_view input, double now)
	{
		if (session.arrival_grace_until == 0.0)
		{
			return;
		}
		const double deadline = session.arrival_grace_until;
		session.arrival_grace_until = 0.0;
		// The deadline is only cleared here, so a grace that ran out is told apart from one the input cut short.
		if (now >= deadline)
		{
			log::debug("arrival grace: '{}' ended (expired {:.1f} s before the {})", session.name, now - deadline,
			           input);
			return;
		}
		log::debug("arrival grace: '{}' ended ({}, {:.1f} s early)", session.name, input, deadline - now);
	}

	bool world_runtime::pre_entry_timed_out(bool enter_request_received, double accepted_at_seconds, double now,
	                                        double timeout_seconds)
	{
		// Reaps a connection that never tries to enter. The deadline is fixed from accept: only a received
		// world_enter_request retires it, so a trickle of other traffic cannot hold the socket open.
		return !enter_request_received && (now - accepted_at_seconds) > timeout_seconds;
	}

	void world_runtime::service_clients(double tick_now)
	{
		// The simulation runs on the tick's stamp, but each request is timed by its own service time: a stale
		// tick stamp refused normal walking as too_fast (user report 2026-09-08).
		const double service_lag = monotonic_seconds() - tick_now;
		if (service_lag >= loop_hitch_warn_seconds)
		{
			log::warning("world: tick hitch - {:.0f} ms of work before servicing clients (sim {:.0f} ms, "
			             "cache recheck {:.0f} ms, sky {:.0f} ms, resolvers {:.0f} ms, persistence {:.0f} ms)",
			             service_lag * units::milliseconds_per_second, m_phase_sim_seconds * units::milliseconds_per_second,
			             m_phase_cache_seconds * units::milliseconds_per_second,
			             m_phase_sky_seconds * units::milliseconds_per_second,
			             m_phase_resolver_seconds * units::milliseconds_per_second,
			             m_phase_persistence_seconds * units::milliseconds_per_second);
		}

		std::vector<hb::shared::net::message> received;
		for (auto client = m_clients.begin(); client != m_clients.end();)
		{
			received.clear();
			const bool alive = client->conn.pump_receive(received);
			bool drop = false;
			if (!client->entered && !client->enter_request_received)
			{
				// Peek before the deadline check, so a request arriving on the tick the deadline trips still counts.
				// Only this id retires the deadline.
				for (const auto& incoming : received)
				{
					if (hb::shared::net::peek_message_id(incoming) == hb::shared::net::message_id::world_enter_request)
					{
						client->enter_request_received = true;
						break;
					}
				}
			}
			if (pre_entry_timed_out(client->enter_request_received, client->accepted_at_seconds, tick_now,
			                        hb::shared::net::world_enter_deadline_seconds))
			{
				// No peer address yet (tcp_socket has no accessor); queued for plans/network-dual-connection.md 3.11.
				log::warning("world: closing pre-entry session - no world_enter_request within {:.0f}s of "
				             "connecting ({} session(s) open)",
				             hb::shared::net::world_enter_deadline_seconds, m_clients.size());
				drop = true;
			}
			for (const auto& incoming : received)
			{
				const double now = monotonic_seconds(); // this request's arrival time, one read per message
				const auto id = hb::shared::net::peek_message_id(incoming);
				if (id.has_value() && hb::shared::net::is_interserver_message(*id))
				{
					// The login server's half of the protocol never arrives on a game socket, so a sender is forging:
					// refused before routing, unanswered, connection kept (decisions/enter-game-handoff.md).
					log::warning("world: refused inter-server message 0x{:04x} on a client connection (character {})",
					             static_cast<std::uint16_t>(*id), client->character_id);
					continue;
				}
				if (id == hb::shared::net::message_id::cache_sync_request)
				{
					// stateless, so served before OR after entry: the client primes its cache on the loading screen
					// (see decisions/enter-game-handoff.md)
					route_request<hb::shared::net::cache_sync_request, &world_runtime::handle_cache_sync>(*client,
					                                                                                     incoming);
					continue;
				}
				if (client->entered)
				{
					if (id.has_value())
					{
						dispatch_entered_message(*client, *id, incoming, now);
					}
					continue;
				}
				if (!admit_to_world(*client, incoming))
				{
					drop = true; // a rejected enter: send the reason, then drop the connection
				}
			}
			if (!alive || !client->conn.flush() || drop)
			{
				if (client->entered)
				{
					save_player(*client);    // persist the final position before the session is gone
					announce_leave(*client); // tell nearby clients this entity is gone
				}
				client->entered = false; // gone: off the tile it held
				sync_tile(*client);
				client->conn.close();
				client = m_clients.erase(client);
				log::info("client session closed ({} session(s))", m_clients.size());
				continue;
			}
			++client;
		}
	}

	template <typename request_type,
	          void (world_runtime::*handler)(world_runtime::client_session&, const request_type&)>
	void world_runtime::route_request(client_session& session, const hb::shared::net::message& incoming)
	{
		if (const auto request = request_type::deserialize(incoming))
		{
			(this->*handler)(session, *request);
		}
	}

	template <typename request_type,
	          void (world_runtime::*handler)(world_runtime::client_session&, const request_type&, double)>
	void world_runtime::route_timed_request(client_session& session, const hb::shared::net::message& incoming,
	                                        double now)
	{
		if (const auto request = request_type::deserialize(incoming))
		{
			(this->*handler)(session, *request, now);
		}
	}

	void world_runtime::dispatch_entered_message(client_session& session, hb::shared::net::message_id id,
	                                             const hb::shared::net::message& incoming, double now)
	{
		using namespace hb::shared::net;

		// the player acting ends their arrival grace, before the action is judged
		if (input_ends_arrival_grace(id))
		{
			end_arrival_grace(session, "first input", now);
		}

		switch (id)
		{
		case message_id::move_request:
			route_timed_request<move_request, &world_runtime::handle_move>(session, incoming, now);
			break;
		case message_id::attack_request:
			route_timed_request<attack_request, &world_runtime::handle_attack>(session, incoming, now);
			break;
		case message_id::stance_change_request:
			route_timed_request<stance_change_request, &world_runtime::handle_stance_change>(session, incoming, now);
			break;
		case message_id::facing_change_request:
			route_timed_request<facing_change_request, &world_runtime::handle_facing_change>(session, incoming, now);
			break;
		case message_id::spell_arm_request:
			route_timed_request<spell_arm_request, &world_runtime::handle_spell_arm>(session, incoming, now);
			break;
		case message_id::spell_release_request:
			route_timed_request<spell_release_request, &world_runtime::handle_spell_release>(session, incoming, now);
			break;
		case message_id::spell_cancel_request:
			route_timed_request<spell_cancel_request, &world_runtime::handle_spell_cancel>(session, incoming, now);
			break;
		case message_id::server_time_request:
			route_request<server_time_request, &world_runtime::handle_server_time>(session, incoming);
			break;
		case message_id::pickup_request:
			route_request<pickup_request, &world_runtime::handle_pickup>(session, incoming);
			break;
		case message_id::drop_item_request:
			route_request<drop_item_request, &world_runtime::handle_drop>(session, incoming);
			break;
		case message_id::inventory_move_request:
			route_request<inventory_move_request, &world_runtime::handle_inventory_move>(session, incoming);
			break;
		case message_id::equip_request:
			route_request<equip_request, &world_runtime::handle_equip>(session, incoming);
			break;
		case message_id::unequip_request:
			route_request<unequip_request, &world_runtime::handle_unequip>(session, incoming);
			break;
		case message_id::use_item_request:
			route_timed_request<use_item_request, &world_runtime::handle_use_item>(session, incoming, now);
			break;
		case message_id::revive_request:
			route_timed_request<revive_request, &world_runtime::handle_revive>(session, incoming, now);
			break;
		case message_id::resurrect_answer:
			route_timed_request<resurrect_answer, &world_runtime::handle_resurrect_answer>(session, incoming, now);
			break;
		case message_id::allocate_stats_request:
			route_request<allocate_stats_request, &world_runtime::handle_allocate_stats>(session, incoming);
			break;
		case message_id::npc_interact_request:
			route_request<npc_interact_request, &world_runtime::handle_npc_interact>(session, incoming);
			break;
		case message_id::object_interact_request:
			route_timed_request<object_interact_request, &world_runtime::handle_object_interact>(session, incoming, now);
			break;
		case message_id::object_dialog_close_request:
			route_request<object_dialog_close_request, &world_runtime::handle_object_dialog_close>(session, incoming);
			break;
		case message_id::npc_offering_request:
			route_request<npc_offering_request, &world_runtime::handle_npc_offering>(session, incoming);
			break;
		case message_id::npc_choice_request:
			route_request<npc_choice_request, &world_runtime::handle_npc_choice>(session, incoming);
			break;
		case message_id::npc_leave_request:
			route_request<npc_leave_request, &world_runtime::handle_npc_leave>(session, incoming);
			break;
		case message_id::shop_open_request:
			route_request<shop_open_request, &world_runtime::handle_shop_open>(session, incoming);
			break;
		case message_id::shop_buy_request:
			route_request<shop_buy_request, &world_runtime::handle_shop_buy>(session, incoming);
			break;
		case message_id::shop_sell_request:
			route_request<shop_sell_request, &world_runtime::handle_shop_sell>(session, incoming);
			break;
		case message_id::shop_buyback_request:
			route_request<shop_buyback_request, &world_runtime::handle_shop_buyback>(session, incoming);
			break;
		case message_id::shop_repair_request:
			route_request<shop_repair_request, &world_runtime::handle_shop_repair>(session, incoming);
			break;
		case message_id::spell_shop_open_request:
			route_request<spell_shop_open_request, &world_runtime::handle_spell_shop_open>(session, incoming);
			break;
		case message_id::spell_learn_request:
			route_request<spell_learn_request, &world_runtime::handle_spell_learn>(session, incoming);
			break;
		case message_id::chat_send_request:
			route_timed_request<chat_send_request, &world_runtime::handle_chat>(session, incoming, now);
			break;
#ifdef DEF_CLAUDE_TESTING
		case message_id::debug_kill_request:
			route_timed_request<debug_kill_request, &world_runtime::handle_debug_kill>(session, incoming, now);
			break;
#endif
		default:
			break; // no in-world meaning (world_enter_request included): ignored, never answered
		}
	}

	void world_runtime::handle_cache_sync(client_session& session, const hb::shared::net::cache_sync_request& request)
	{
		session.conn.queue_message(m_cache.handle(request).serialize());
	}

	void world_runtime::handle_server_time(client_session& session,
	                                       const hb::shared::net::server_time_request& request)
	{
		hb::shared::net::server_time_response response;
		response.unix_seconds = static_cast<std::uint64_t>(
			std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
				.count());
		response.client_token = request.client_token;
		session.conn.queue_message(response.serialize());
	}

	bool world_runtime::admit_to_world(client_session& session, const hb::shared::net::message& incoming)
	{
		// Receipt already retired the pre-entry deadline, so a malformed body is simply ignored
		// (see decisions/enter-game-handoff.md).
		const auto request = hb::shared::net::world_enter_request::deserialize(incoming);
		if (!request.has_value())
		{
			return true;
		}
		session.conn.queue_message(handle_world_enter(session, *request).serialize());
		if (!session.entered)
		{
			return false;
		}
		session.conn.queue_message(current_rules().serialize()); // HB-0311: the rules ride right behind the response
		announce_enter(session); // exchange appearances with everyone already in range
		send_entry_snapshot(session);
		return true;
	}

	void world_runtime::send_entry_snapshot(client_session& session)
	{
		// the initial inventory: a full-state message, re-sent on any later change
		hb::shared::net::inventory_update inventory;
		inventory.items = session.inventory;
		session.conn.queue_message(inventory.serialize());
		// The spell book as one spell_learned per known spell (see decisions/enter-game-handoff.md).
		for (const int known : session.known_spells)
		{
			hb::shared::net::spell_learned learned;
			learned.spell_id = static_cast<std::uint16_t>(known);
			learned.result = static_cast<std::uint8_t>(hb::shared::game::spell_learn_result::learned);
			session.conn.queue_message(learned.serialize());
		}
		// The sky as it stands, phase durations included (see decisions/enter-game-handoff.md).
		const sky_service::phase_durations phases = m_sky.wire_phase_durations();
		session.conn.queue_message(
			hb::shared::net::world_clock{.time_scaled = m_sky.time_scaled(),
			                             .day_seconds = phases.day_seconds,
			                             .night_seconds = phases.night_seconds}
				.serialize());
		hb::shared::net::map_weather weather;
		weather.map_name = session.map_name;
		const sky_service::sky_levels levels = m_sky.levels_of(session.map_name);
		weather.clouds = levels.clouds;
		weather.weather = levels.weather;
		session.conn.queue_message(weather.serialize());
	}

	void world_runtime::handle_move(client_session& session, const hb::shared::net::move_request& request,
	                                double now)
	{
		namespace game = hb::shared::game;

		// Snap back to the authoritative tile with a reason; only blocked_entity and blocked_terrain license the
		// client to re-path, everything else is an authority correction.
		const auto reject = [&](hb::shared::net::move_reject_reason reason)
		{
			hb::shared::net::move_reject response;
			response.sequence = request.sequence;
			response.x = session.entity.tile_x();
			response.y = session.entity.tile_y();
			response.direction = session.entity.facing();
			response.reason = reason;
			session.conn.queue_message(response.serialize());
			log::debug("move reject: object {} seq {} reason {} (claimed {},{} -> {},{})", session.entity.id(),
			           request.sequence, static_cast<int>(reason), request.from_x, request.from_y, request.to_x,
			           request.to_y);
		};

		// 0. dead: immovable until revived (the authority against a client that ignores its own input lock).
		if (session.dead)
		{
			reject(hb::shared::net::move_reject_reason::immobile);
			return;
		}

		// 0a. committed to a teleport tile: locked until the teleport resolves.
		if (session.teleport_pending)
		{
			reject(hb::shared::net::move_reject_reason::immobile);
			return;
		}

		// 0b. Moving cancels the cast (spells.md 4.35b), on the request's arrival - the client has already let the
		//     cast go. No mana refund: none was spent. The cancel starts the move hold, so 0c refuses this step.
		//     Ahead of the stagger, which changes nothing: a hit cancels before it flinches.
		cancel_cast(session, std::nullopt, now);

		// 0c. Recovery: a stagger, then the post-action hold (HB-0354). Each its own reason, since both clear
		//     themselves and the client may retry rather than abandon the journey.
		if (const auto recovering = recovery_refusal(session, now))
		{
			reject(*recovering);
			return;
		}

		// 0d. a status that blocks movement (a paralyze); the server refuses regardless of what the client shows.
		const status_gates move_gates = gates_of(session.statuses);
		if (move_gates.blocks_move)
		{
			reject(hb::shared::net::move_reject_reason::immobile);
			return;
		}

		// 1. the claimed origin must match where the server has the character (anti-desync / anti-cheat)
		if (request.from_x != session.entity.tile_x() || request.from_y != session.entity.tile_y())
		{
			reject(hb::shared::net::move_reject_reason::bad_origin);
			return;
		}
		// 2. the destination must be a single adjacent tile, and the facing must match that step
		const int dx = request.to_x - request.from_x;
		const int dy = request.to_y - request.from_y;
		if (dx < -1 || dx > 1 || dy < -1 || dy > 1 || (dx == 0 && dy == 0))
		{
			reject(hb::shared::net::move_reject_reason::out_of_range);
			return;
		}
		const game::direction step_dir = game::direction_from_delta(dx, dy);
		if (step_dir != static_cast<game::direction>(request.direction))
		{
			// Step and claimed facing disagree: a malformed request, so its own reason and never a re-path.
			reject(hb::shared::net::move_reject_reason::bad_facing);
			return;
		}
		// 3. the destination must be standable on this map (in-bounds, not blocked, not water)
		const game::map_data* map = m_maps.map_of(session.map_name);
		if (map == nullptr)
		{
			// The session names a map the server does not hold: a server fault, named so it can be diagnosed.
			reject(hb::shared::net::move_reject_reason::map_unavailable);
			return;
		}
		if (!map->is_passable(request.to_x, request.to_y))
		{
			reject(hb::shared::net::move_reject_reason::blocked_terrain);
			return;
		}
		// 4. anti-speedhack: a token-bucket movement budget (see decisions/server-tuning.md); a slowing status
		//    stretches the floor. Spent only on an accepted step, below.
		const double move_floor = move_floor_of(session);
		if (now < session.move_ready_at_seconds)
		{
			// Every number in the test: the report behind this gate was undiagnosable without them.
			log::debug("move too fast: object {} seq {} - now {:.3f}, ready at {:.3f} (short by {:.0f} ms), "
			           "floor {:.0f} ms, speed scale {:.3f}, last step {:.3f}",
			           session.entity.id(), request.sequence, now, session.move_ready_at_seconds,
			           (session.move_ready_at_seconds - now) * units::milliseconds_per_second,
			           move_floor * units::milliseconds_per_second, move_gates.speed_scale,
			           session.last_move_seconds);
			reject(hb::shared::net::move_reject_reason::too_fast);
			return;
		}
		// 5. tile-claim: one body per tile; a race resolves in processing order, and the loser may re-path.
		if (tile_occupied(session.map_name, request.to_x, request.to_y, session.entity.id()))
		{
			// A summon in the way is told to step aside (user, 2026-09-08); the step is still refused, so the
			// one-body-per-tile invariant never bends.
			nudge_summon_aside(session, request.to_x, request.to_y, now);
			reject(hb::shared::net::move_reject_reason::blocked_entity);
			return;
		}

		// Accept. A 0-SP player is forced to walk (the client predicts the same, so there is no mismatch).
		end_arrival_grace(session, "first step", now);
		const bool running = request.running != 0 && session.current_sp > 0;
		session.entity.set_direction(request.direction);
		// The vacated tile: a spell beat landing mid-step needs both halves of the straddle (spells.md 4.4b).
		session.step_from_x = session.entity.tile_x();
		session.step_from_y = session.entity.tile_y();
		session.entity.start_move(step_dir, running);
		sync_tile(session);
		// Only an accepted step charges the budget, so a lost tile race may retry at once (1999's
		// m_bIsMoveBlocked). Do not move this above the validation.
		spend_move_budget(session, now, move_floor);
		// Fully on the tile only once the slide finishes; creatures gate their strikes on this.
		session.settled_at_seconds = now + session.entity.action_duration(session.entity.action());
		hb::shared::net::move_confirm response;
		response.sequence = request.sequence;
		session.conn.queue_message(response.serialize());
		log::debug("move ok: object {} seq {} -> ({},{})", session.entity.id(), request.sequence,
		           request.to_x, request.to_y);
		broadcast_move(session);
		// walking away from a conversation partner ends the conversation once the step crosses the range
		enforce_npc_interaction_range(session);
		enforce_object_dialog_range(session); // and walking away from an object closes its window
		// Running spends stamina and each spent SP nibbles hunger, both carried as fractional debt; walking is free.
		if (running)
		{
			session.last_run_seconds = now; // pause SP regen while running (it resumes a short window after)
			// Debt accrues only while there is SP, so a later refill is never drained in one tile.
			if (session.current_sp > 0)
			{
				session.run_sp_debt += m_combat.run_stamina_per_tile;
				const int sp_to_spend = std::min(session.current_sp, static_cast<int>(session.run_sp_debt));
				if (sp_to_spend > 0)
				{
					session.run_sp_debt -= sp_to_spend;
					session.current_sp -= sp_to_spend;
					session.hunger_debt += sp_to_spend * m_combat.hunger_percent_per_stamina;
					const int hunger_to_spend = std::min(session.hunger, static_cast<int>(session.hunger_debt));
					if (hunger_to_spend > 0)
					{
						session.hunger_debt -= hunger_to_spend;
						session.hunger -= hunger_to_spend;
					}
					// A pool that hit 0 drops its leftover debt, so a later refill is not re-drained by it.
					if (session.current_sp == 0)
						session.run_sp_debt = 0.0;
					if (session.hunger == 0)
						session.hunger_debt = 0.0;
					send_player_vitals(session);
				}
			}
		}

		// A teleport tile starts a teleport that resolve_pending_teleports completes once the slide finishes;
		// the lock is set after the step is accepted, so the step itself still confirms.
		if (const auto teleport = m_maps.teleport_at(session.map_name, request.to_x, request.to_y))
		{
			const hb::shared::game::entity_action slide_action =
				running ? hb::shared::game::entity_action::run
				        : hb::shared::game::entity_action::walk_peace;
			session.teleport_pending = true;
			session.pending_teleport = *teleport;
			// The slide duration from the moving player's own timing table.
			session.teleport_resolve_seconds =
				now + session.entity.action_duration(static_cast<std::uint8_t>(slide_action));
		}
	}

	double world_runtime::move_floor_of(const client_session& session) const
	{
		return min_move_interval_seconds * gates_of(session.statuses).speed_scale;
	}

	double world_runtime::advance_move_budget(double ready_at, double now, double floor_seconds)
	{
		// The bucket's floor: idling banks at most move_burst_steps of allowance, never a minute of credit.
		return std::max(ready_at, now - floor_seconds * move_burst_steps) + floor_seconds;
	}

	std::optional<hb::shared::net::notice_code> world_runtime::stat_gate_notice(int intelligence, int level,
	                                                                           int spirit, int required_int,
	                                                                           int required_level,
	                                                                           int required_spirit)
	{
		// One code fits on the wire, so the first unmet requirement wins and the order is the rule; the INT ->
		// level -> SPI reasoning is at gate 4 of handle_spell_arm (see decisions/world-self-test.md).
		if (intelligence < required_int)
		{
			return hb::shared::net::notice_code::int_too_low;
		}
		if (level < required_level)
		{
			return hb::shared::net::notice_code::level_too_low;
		}
		if (spirit < required_spirit)
		{
			return hb::shared::net::notice_code::spirit_too_low;
		}
		return std::nullopt;
	}

	hb::shared::game::spell_learn_result world_runtime::spell_learn_gate(const spell_learn_gate_input& input)
	{
		using hb::shared::game::spell_learn_result;
		// One result fits on the wire, so the order is the rule (magic-shop.md sect. 8); availability first.
		if (!input.shop_open || !input.sold_here)
		{
			return spell_learn_result::not_available;
		}
		if (input.known)
		{
			return spell_learn_result::already_known; // 1999 stayed silent here
		}
		if (!input.for_sale)
		{
			return spell_learn_result::not_for_sale;
		}
		// STATS BEFORE GOLD, the reverse of 1999: a player short on both hears about the one gold cannot fix.
		// The same `<` as stat_gate_notice, so the shop and the cast gate agree on what meeting a number means.
		if (input.intelligence < input.required_int)
		{
			return spell_learn_result::int_too_low;
		}
		if (input.spirit < input.required_spirit)
		{
			return spell_learn_result::spirit_too_low;
		}
		if (input.gold < input.price)
		{
			return spell_learn_result::not_enough_gold;
		}
		return spell_learn_result::learned;
	}

	void world_runtime::spend_move_budget(client_session& session, double now, double floor_seconds)
	{
		session.move_ready_at_seconds = advance_move_budget(session.move_ready_at_seconds, now, floor_seconds);
		// The step clock, not the speedhack test: perform_warp and the reject log read it.
		session.last_move_seconds = now;
	}

	bool world_runtime::within_interest(const std::string& map_a, int ax, int ay, const std::string& map_b,
	                                    int bx, int by) const
	{
		if (map_a.empty() || map_a != map_b)
		{
			return false;
		}
		return hb::shared::game::chebyshev_distance(ax, ay, bx, by) <= aoi_radius_tiles;
	}

	bool world_runtime::tile_occupied(const std::string& map_name, int x, int y,
	                                  std::uint32_t exclude_id) const
	{
		return tile_occupied(map_id_of(map_name), x, y, exclude_id);
	}

	bool world_runtime::tile_occupied(std::int64_t map_id, int x, int y, std::uint32_t exclude_id) const
	{
		// The index lists living bodies only: a dead player is a corpse and does not block the tile (1999
		// behavior), nor does a slain creature's, or a kill walls a doorway (1999's m_sDeadOwner).
		return m_tiles.occupied(map_id, x, y, exclude_id);
	}

	void world_runtime::sync_tile(client_session& session)
	{
		m_tiles.sync(session.tile_slot, session.entered && !session.dead,
		             tile_index::occupant{session.entity.id(), session.accept_sequence, session.entity.tile_x(),
		                                      session.entity.tile_y(), tile_index::occupant_kind::player},
		             session.map_id);
	}

	void world_runtime::sync_tile(npc& subject)
	{
		m_tiles.sync(subject.tile_slot, !subject.dead,
		             tile_index::occupant{subject.entity.id(), subject.roster_order, subject.entity.tile_x(),
		                                      subject.entity.tile_y(), tile_index::occupant_kind::creature},
		             subject.map_id);
	}

	world_runtime::client_session* world_runtime::find_session_by_sequence(std::uint64_t accept_sequence)
	{
		const auto found = std::lower_bound(m_clients.begin(), m_clients.end(), accept_sequence,
		                                    [](const client_session& client, std::uint64_t sequence)
		                                    { return client.accept_sequence < sequence; });
		return found != m_clients.end() && found->accept_sequence == accept_sequence && found->entered ? &*found
		                                                                                              : nullptr;
	}

	bool world_runtime::stream_to(client_session& observer, std::uint32_t subject_id,
	                              const std::string& subject_map, const hb::shared::game::entity& subject,
	                              const std::string& subject_name, hb::shared::net::entity_kind kind,
	                              int attack_delay_ms)
	{
		// Invisibility is a range test (spells.md 4.50 item 20): a concealed subject is simply out of range, so
		// there is no wire flag for a modified client to ignore. Hot path: concealed_from early-outs on an empty set.
		const bool in_range = within_interest(observer.map_name, observer.entity.tile_x(),
		                                      observer.entity.tile_y(), subject_map, subject.tile_x(),
		                                      subject.tile_y()) &&
		                      !concealed_from(observer, subject_id, subject);
		const bool known = known_contains(observer.known_ids, subject_id);
		if (in_range)
		{
			if (known)
			{
				return true; // already visible - the caller may follow up with a moved
			}
			hb::shared::net::entity_appeared message;
			message.kind = kind;
			message.object_id = subject_id;
			message.x = subject.tile_x();
			message.y = subject.tile_y();
			message.direction = subject.facing();
			message.look = subject.look();           // meaningful for players
			message.display_id = subject.display_id(); // meaningful for creatures (0 for players)
			message.attack_delay_ms = static_cast<std::uint16_t>(attack_delay_ms); // creature swing speed (0 players)
			message.name = subject_name;
			// Identity for the observer's relationship(); engagement and criminal count are player-only.
			message.faction = static_cast<std::uint8_t>(subject.get_faction());
			message.invulnerable = subject.is_invulnerable() ? 1 : 0;
			const auto* as_player = dynamic_cast<const hb::shared::game::player*>(&subject);
			if (as_player != nullptr)
			{
				message.engagement = static_cast<std::uint8_t>(as_player->get_engagement());
				message.criminal_count = as_player->get_criminal_count();
			}
			// Players carry their worn equipment; the dead flag lets an observer arriving after the kill see a corpse.
			if (kind == hb::shared::net::entity_kind::player)
			{
				if (const client_session* owner = find_session(subject_id))
				{
					message.dead = owner->dead ? 1 : 0;
					message.worn = build_worn(*owner);
				}
			}
			else if (const npc* body = find_npc(subject_id))
			{
				message.dead = body->dead ? 1 : 0;
				// Creatures send the template id, never the name: the client localizes it from its creatures cache.
				message.creature_id = static_cast<std::uint16_t>(body->creature_id);
				message.name.clear();
			}
			observer.conn.queue_message(message.serialize());
			observer.known_ids.push_back(subject_id);
			// The subject's live statuses follow the appearance (status effects are broadcast only on change);
			// an empty set is skipped, since the client already assumes it.
			const std::vector<active_status>* live = nullptr;
			if (const client_session* owner = find_session(subject_id))
			{
				live = &owner->statuses;
			}
			else if (const npc* body = find_npc(subject_id))
			{
				live = &body->statuses;
			}
			if (live != nullptr && !live->empty())
			{
				observer.conn.queue_message(
					build_status_effects(subject_id, *live, m_now_seconds).serialize());
			}
			if (as_player != nullptr)
			{
				// entity_appeared has no room for the peace/combat pose, so it follows as a full status message.
				hb::shared::net::entity_status_changed status;
				status.object_id = subject_id;
				status.faction = message.faction;
				status.engagement = message.engagement;
				status.criminal_count = message.criminal_count;
				status.combat_stance = as_player->is_combat_stance() ? 1 : 0;
				status.dead = message.dead;
				observer.conn.queue_message(status.serialize());
			}
			return false; // freshly appeared this call
		}
		if (known)
		{
			hb::shared::net::entity_vanished message;
			message.object_id = subject_id;
			observer.conn.queue_message(message.serialize());
			std::erase(observer.known_ids, subject_id);
		}
		return false;
	}

	bool world_runtime::concealed_from_viewer(const hb::shared::game::combatant_identity& viewer,
	                                          std::uint32_t viewer_id, std::uint32_t subject_id,
	                                          const hb::shared::game::combatant_identity& subject) const
	{
		namespace game = hb::shared::game;

		if (m_concealed_ids.empty() || viewer_id == subject_id)
		{
			// Nobody is hidden from themselves (restream_subject would otherwise ask it of the carrier).
			return false;
		}
		if (m_concealed_ids.find(subject_id) == m_concealed_ids.end())
		{
			return false;
		}
		// The shared relationship, viewer -> subject (not symmetric), so "enemy" means what the nameplate means,
		// criminal rule 0 included.
		return game::compute_relationship(viewer, subject) == game::relationship::enemy;
	}

	bool world_runtime::concealed_from(const client_session& observer, std::uint32_t subject_id,
	                                   const hb::shared::game::entity& subject) const
	{
		namespace game = hb::shared::game;

		if (m_concealed_ids.empty())
		{
			return false; // the hot-path early out, before either identity is built
		}
		const auto* as_player = dynamic_cast<const game::player*>(&subject);
		return concealed_from_viewer(game::identity_of_player(observer.entity), observer.entity.id(),
		                             subject_id,
		                             as_player != nullptr ? game::identity_of_player(*as_player)
		                                                  : game::identity_of_creature(subject));
	}

	void world_runtime::refresh_concealment(std::uint32_t object_id,
	                                        const std::vector<active_status>& statuses)
	{
		const bool now_concealed = gates_of(statuses).concealed;
		const bool was_concealed = m_concealed_ids.find(object_id) != m_concealed_ids.end();
		if (now_concealed == was_concealed)
		{
			return; // the common case by an enormous margin - every status change that is not this spell
		}
		if (now_concealed)
		{
			m_concealed_ids.insert(object_id);
		}
		else
		{
			m_concealed_ids.erase(object_id);
		}
		// The set is updated before the re-stream (stream_to reads it); apply and expiry share this one path.
		restream_subject(object_id);
		log::debug("invisibility: entity {} is now {} to its enemies", object_id,
		           now_concealed ? "HIDDEN" : "visible");
	}

	void world_runtime::restream_subject(std::uint32_t subject_id)
	{
		// Reconcile every observer against the subject, player or creature (a concealed guard is legal data).
		if (const client_session* owner = find_session(subject_id))
		{
			const std::string map = owner->map_name;
			const std::string name = owner->name;
			for (client_session& observer : m_clients)
			{
				if (!observer.entered || observer.entity.id() == subject_id)
				{
					continue;
				}
				// Re-fetched per observer: the subject is one of the sessions this loop walks.
				const client_session* subject = find_session(subject_id);
				if (subject == nullptr)
				{
					return;
				}
				stream_to(observer, subject_id, map, subject->entity, name,
				          hb::shared::net::entity_kind::player);
			}
			return;
		}
		if (npc* body = find_npc(subject_id))
		{
			for (client_session& observer : m_clients)
			{
				if (!observer.entered)
				{
					continue;
				}
				stream_to(observer, subject_id, body->map_name, body->entity, body->internal_name,
				          hb::shared::net::entity_kind::creature, body->attack_delay_ms);
			}
		}
	}

	void world_runtime::broadcast_to_observers_of(std::uint32_t subject_id,
	                                              const hb::shared::net::message& packed, bool include_subject)
	{
		for (client_session& observer : m_clients)
		{
			if (!observer.entered)
			{
				continue;
			}
			// a session never appears in its OWN known_ids, so the subject is addressed by identity
			const bool is_subject = observer.entity.id() == subject_id;
			if ((is_subject && include_subject) || (!is_subject && known_contains(observer.known_ids, subject_id)))
			{
				observer.conn.queue_message(packed);
			}
		}
	}

	void world_runtime::broadcast_move(client_session& mover)
	{
		const std::uint32_t mover_id = mover.entity.id();
		for (client_session& other : m_clients)
		{
			if (&other == &mover || !other.entered)
			{
				continue;
			}
			// the mover stepped -> other sees the step (or a fresh appearance / vanish on a range change)
			if (stream_to(other, mover_id, mover.map_name, mover.entity, mover.name,
			              hb::shared::net::entity_kind::player))
			{
				queue_entity_moved(other.conn, mover_id, mover.entity);
			}
			// the mover's own view of the (stationary) other player: appeared / vanished on a range change
			stream_to(mover, other.entity.id(), other.map_name, other.entity, other.name,
			          hb::shared::net::entity_kind::player);
		}
		// a step can bring sleeping creatures inside the activation radius
		wake_creatures_near(mover, m_now_seconds);
		// the mover's view of every npc may also change as it crosses their interest range
		// Only its own map's creatures can enter or leave its view: a warp clears what it knew of the last map.
		for (const std::uint32_t id : m_activity.roster_of(mover.map_id))
		{
			if (const npc* other = find_npc(id))
			{
				stream_to(mover, id, other->map_name, other->entity, other->internal_name,
				          hb::shared::net::entity_kind::creature, other->attack_delay_ms);
			}
		}
		// the mover's view of static objects, teleport tiles, and ground items also changes as it moves
		stream_objects(mover);
		stream_teleports(mover);
		stream_ground_items(mover);
		stream_ground_fields(mover);
		// A streamed step owes observers a stop (settle_stopped_players); a corpse is never settled to a stand.
		mover.moving_streamed = !mover.dead;
	}

	void world_runtime::broadcast_player_stopped(client_session& mover)
	{
		// The authoritative pose rests too (stance-aware), so a newcomer streams it in at rest.
		mover.entity.start_rest();
		hb::shared::net::entity_stopped message;
		message.object_id = mover.entity.id();
		// the mover already knows it stopped (it never predicted a further step), so this is observers only
		broadcast_to_observers_of(mover.entity.id(), message.serialize(), false);
	}

	void world_runtime::settle_stopped_players(double now)
	{
		for (client_session& session : m_clients)
		{
			if (!session.entered || !session.moving_streamed ||
			    now < session.settled_at_seconds + player_stop_grace_seconds)
			{
				continue;
			}
			session.moving_streamed = false;
			if (session.dead)
			{
				continue; // a corpse holds its dying pose - never settle it back to a stand
			}
			broadcast_player_stopped(session);
		}
	}

	void world_runtime::broadcast_npc_move(npc& subject)
	{
		const std::uint32_t subject_id = subject.entity.id();
		for (client_session& observer : m_clients)
		{
			if (!observer.entered)
			{
				continue;
			}
			if (stream_to(observer, subject_id, subject.map_name, subject.entity, subject.internal_name,
			              hb::shared::net::entity_kind::creature, subject.attack_delay_ms))
			{
				queue_entity_moved(observer.conn, subject_id, subject.entity);
			}
		}
	}

	void world_runtime::broadcast_npc_stopped(npc& subject)
	{
		// The authoritative pose rests too, so a newcomer streams it in at rest.
		subject.entity.start_rest();
		hb::shared::net::entity_stopped message;
		message.object_id = subject.entity.id();
		broadcast_to_observers_of(subject.entity.id(), message.serialize(), false);
	}

	void world_runtime::announce_enter(client_session& newcomer)
	{
		for (client_session& other : m_clients)
		{
			if (&other == &newcomer || !other.entered)
			{
				continue;
			}
			stream_to(newcomer, other.entity.id(), other.map_name, other.entity, other.name,
			          hb::shared::net::entity_kind::player);
			stream_to(other, newcomer.entity.id(), newcomer.map_name, newcomer.entity, newcomer.name,
			          hb::shared::net::entity_kind::player);
		}
		// an arrival wakes what it lands near, before it is shown anything
		wake_creatures_near(newcomer, m_now_seconds);
		for (const std::uint32_t id : m_activity.roster_of(newcomer.map_id))
		{
			if (const npc* other = find_npc(id))
			{
				stream_to(newcomer, id, other->map_name, other->entity, other->internal_name,
				          hb::shared::net::entity_kind::creature, other->attack_delay_ms);
			}
		}
		stream_objects(newcomer);
		stream_teleports(newcomer);
		stream_ground_items(newcomer);
		stream_ground_fields(newcomer);
#ifdef DEF_CLAUDE_TESTING
		stream_creature_spawns(newcomer);
#endif
	}

#ifdef DEF_CLAUDE_TESTING
	void world_runtime::stream_creature_spawns(client_session& observer)
	{
		// Debug: a one-shot dump of the map's spawn regions for the client's spawn-tint overlay.
		for (const creature_spawn_def& spawn : m_creatures.spawns())
		{
			if (spawn.map_name != observer.map_name)
			{
				continue;
			}
			hb::shared::net::creature_spawn_region message;
			message.anchor_x = static_cast<std::int16_t>(spawn.point_x);
			message.anchor_y = static_cast<std::int16_t>(spawn.point_y);
			message.rect_x = static_cast<std::int16_t>(spawn.range_width > 0 ? spawn.range_x : spawn.point_x);
			message.rect_y = static_cast<std::int16_t>(spawn.range_height > 0 ? spawn.range_y : spawn.point_y);
			message.rect_w = static_cast<std::int16_t>(spawn.range_width > 0 ? spawn.range_width : 1);
			message.rect_h = static_cast<std::int16_t>(spawn.range_height > 0 ? spawn.range_height : 1);
			observer.conn.queue_message(message.serialize());
		}
	}
#endif

	void world_runtime::stream_objects(client_session& observer)
	{
		std::vector<map_object_instance> in_range;
		m_maps.objects_streamed_to(observer.map_name, observer.entity.tile_x(), observer.entity.tile_y(), in_range);

		// appeared: in range now, not yet known
		std::unordered_set<std::uint32_t> in_range_ids;
		in_range_ids.reserve(in_range.size());
		for (const map_object_instance& object : in_range)
		{
			in_range_ids.insert(object.object_id);
			if (known_contains(observer.known_object_ids, object.object_id))
			{
				continue;
			}
			hb::shared::net::object_appeared message;
			message.object_id = object.object_id;
			message.display_id = object.display_id;
			message.x = static_cast<std::int16_t>(object.x);
			message.y = static_cast<std::int16_t>(object.y);
			message.gameobject_id = static_cast<std::uint32_t>(object.gameobject_id);
			observer.conn.queue_message(message.serialize());
			observer.known_object_ids.push_back(object.object_id);
		}

		// vanished: known but no longer in range (swap-erase; order does not matter)
		for (std::size_t i = 0; i < observer.known_object_ids.size();)
		{
			const std::uint32_t id = observer.known_object_ids[i];
			if (in_range_ids.contains(id))
			{
				++i;
				continue;
			}
			hb::shared::net::object_vanished message;
			message.object_id = id;
			observer.conn.queue_message(message.serialize());
			observer.known_object_ids[i] = observer.known_object_ids.back();
			observer.known_object_ids.pop_back();
		}
	}

	void world_runtime::stream_teleports(client_session& observer)
	{
		std::vector<map_teleport> in_range;
		m_maps.teleports_in_interest(observer.map_name, observer.entity.tile_x(), observer.entity.tile_y(),
		                             object_aoi_radius_tiles, in_range);

		// appeared: in range now, not yet known. Teleport tiles are keyed by their packed tile.
		std::unordered_set<std::uint32_t> in_range_keys;
		in_range_keys.reserve(in_range.size());
		for (const map_teleport& teleport : in_range)
		{
			const std::uint32_t key = pack_tile_key(teleport.x, teleport.y);
			in_range_keys.insert(key);
			if (known_contains(observer.known_teleport_tiles, key))
			{
				continue;
			}
			hb::shared::net::teleport_tile_appeared message;
			message.x = static_cast<std::int16_t>(teleport.x);
			message.y = static_cast<std::int16_t>(teleport.y);
			observer.conn.queue_message(message.serialize());
			observer.known_teleport_tiles.push_back(key);
		}

		// vanished: known but no longer in range (swap-erase; order does not matter)
		for (std::size_t i = 0; i < observer.known_teleport_tiles.size();)
		{
			const std::uint32_t key = observer.known_teleport_tiles[i];
			if (in_range_keys.contains(key))
			{
				++i;
				continue;
			}
			hb::shared::net::teleport_tile_vanished message;
			message.x = static_cast<std::int16_t>((key >> tile_key_shift) & tile_key_low_mask);
			message.y = static_cast<std::int16_t>(key & tile_key_low_mask);
			observer.conn.queue_message(message.serialize());
			observer.known_teleport_tiles[i] = observer.known_teleport_tiles.back();
			observer.known_teleport_tiles.pop_back();
		}
	}

	bool world_runtime::teleport_allowed(const client_session& session, const map_teleport& teleport) const
	{
		// No requirements yet; the one hook for future per-teleport and map-entry gates.
		static_cast<void>(session);
		static_cast<void>(teleport);
		return true;
	}

	bool world_runtime::perform_warp(client_session& session, const map_teleport& teleport)
	{
		// Resolve the destination via spawn validation (-1 -> the map's initial point, facing south); an invalid
		// one aborts. Returns whether the warp landed.
		const auto spawn =
			m_maps.resolve_spawn(teleport.dest_map, teleport.dest_x, teleport.dest_y, default_spawn_facing);
		if (!spawn)
		{
			log::warning("teleport aborted: '{}' -> {} ({},{}) is not a valid destination", session.name,
			             teleport.dest_map, teleport.dest_x, teleport.dest_y);
			return false;
		}

		// Occupancy: every warp (teleport tile, revive, recall) lands here, on the nearest free tile, or aborts.
		const hb::shared::game::map_data* dest_map_data = m_maps.map_of(teleport.dest_map);
		int dest_x = spawn->x;
		int dest_y = spawn->y;
		const bool landed =
			dest_map_data != nullptr &&
			resolve_landing_tile(
				spawn->x, spawn->y, tile_recovery_radius_tiles,
				[this, dest_map_data, &teleport, &session](int x, int y)
				{
					return dest_map_data->is_passable(x, y) &&
					       !tile_occupied(teleport.dest_map, x, y, session.entity.id());
				},
				dest_x, dest_y);
		if (!landed)
		{
			// Abort as above: the session is untouched, so every caller's abort handling already fits.
			log::warning("teleport aborted: '{}' -> {} ({},{}) has no free tile within {} of it - every "
			             "candidate is occupied",
			             session.name, teleport.dest_map, spawn->x, spawn->y, tile_recovery_radius_tiles);
			return false;
		}
		if (dest_x != spawn->x || dest_y != spawn->y)
		{
			log::info("teleport: '{}' -> {} ({},{}) was occupied - landed at ({},{}) instead", session.name,
			          teleport.dest_map, spawn->x, spawn->y, dest_x, dest_y);
		}

		const std::string from_map = session.map_name;
		// Only a MAP CHANGE makes the client load, so only it is graced: a same-map warp (a recall, a blink)
		// can never be used to shrug off a fight.
		const bool changes_map = from_map != teleport.dest_map;

		// a warp is the hardest possible walk-away: end any open NPC conversation before leaving the map
		end_npc_interaction(session, true);
		end_object_dialog(session, hb::shared::net::object_dialog_end_reason::player_state, true);
		// And any wind-up, or it would land on the map just left; with a notice, since the player did not ask
		// (spells.md 4.35f).
		cancel_cast(session, hb::shared::net::notice_code::cast_interrupted, m_now_seconds);

		// Drop the player from the OLD map's observers FIRST, while the session still names the old map.
		announce_leave(session);

		// Switch map and SNAP the player to the destination (no slide), standing and facing the spawn dir.
		session.map_name = teleport.dest_map;
		session.map_id = map_id_of(session.map_name);
		session.entity.set_tile(static_cast<std::int16_t>(dest_x), static_cast<std::int16_t>(dest_y));
		sync_tile(session);
		session.entity.set_direction(static_cast<std::uint8_t>(spawn->direction));
		// start_rest is stance-aware, so a drawn weapon is not silently sheathed by the warp.
		session.entity.start_rest();
		// The snap ends any step in flight, and its step clock with it (spells.md 4.4b); last_move_seconds
		// itself is the speedhack floor and stays.
		session.moving_streamed = false;
		session.settled_at_seconds = session.last_move_seconds;
		session.step_from_x = session.entity.tile_x();
		session.step_from_y = session.entity.tile_y();

		// The interest sets all reference OLD-map subjects/objects/tiles - clear them so the new map streams
		// fresh, and reset the blocked-teleport log so it is once-per-tile per visit.
		session.known_ids.clear();
		session.known_object_ids.clear();
		session.known_teleport_tiles.clear();
		session.logged_blocked_teleports.clear();
		// Field cells are cleared, unlike known_ground_item_ids: a stale cell's vanish carries a reason and would
		// play a fire's death on a map the player has left.
		session.known_field_cell_ids.clear();

		// Tell the client to load the new map and reset its world state BEFORE the new AOI streams arrive.
		hb::shared::net::world_warp warp;
		warp.map_name = session.map_name;
		warp.x = static_cast<std::int16_t>(dest_x);
		warp.y = static_cast<std::int16_t>(dest_y);
		warp.direction = static_cast<std::uint8_t>(spawn->direction);
		warp.damage_allowed = m_maps.damage_allowed(session.map_name) ? 1 : 0;
		session.conn.queue_message(warp.serialize());
		// the destination's sky rides the same flush, so the arrival fades in under the right weather
		hb::shared::net::map_weather weather;
		weather.map_name = session.map_name;
		const sky_service::sky_levels levels = m_sky.levels_of(session.map_name);
		weather.clouds = levels.clouds;
		weather.weather = levels.weather;
		session.conn.queue_message(weather.serialize());

		// Graced before the new map's creatures are woken and shown the arrival.
		if (changes_map && !session.dead)
		{
			begin_arrival_grace(session, m_now_seconds);
		}

		// Stream the new map in and persist the position immediately.
		announce_enter(session);
		bring_summons(session, m_now_seconds);
		save_player(session);

		log::info("teleport: '{}' warped {} -> {} ({},{})", session.name, from_map, session.map_name, dest_x,
		          dest_y);
		return true;
	}

	void world_runtime::resolve_pending_teleports(double now)
	{
		// A pending teleport fires once the slide ends: allowed warps, refused frees the lock (logged once).
		for (client_session& session : m_clients)
		{
			if (!session.entered || !session.teleport_pending || now < session.teleport_resolve_seconds)
			{
				continue;
			}
			const map_teleport teleport = session.pending_teleport;
			session.teleport_pending = false;
			if (teleport_allowed(session, teleport))
			{
				perform_warp(session, teleport);
			}
			else
			{
				const std::uint32_t key = pack_tile_key(teleport.x, teleport.y);
				if (session.logged_blocked_teleports.insert(key).second)
				{
					log::info("teleport blocked: '{}' at {} ({},{}) -> {} (requirements not met)", session.name,
					          session.map_name, teleport.x, teleport.y, teleport.dest_map);
				}
			}
		}
	}

	void world_runtime::announce_leave(const client_session& leaver)
	{
		const std::uint32_t leaver_id = leaver.entity.id();
		// A leaver is gone, not concealed: the set only ever holds live concealed entities (hygiene).
		m_concealed_ids.erase(leaver_id);
		for (client_session& other : m_clients)
		{
			if (&other == &leaver || !other.entered || !known_contains(other.known_ids, leaver_id))
			{
				continue;
			}
			hb::shared::net::entity_vanished message;
			message.object_id = leaver_id;
			other.conn.queue_message(message.serialize());
			std::erase(other.known_ids, leaver_id);
		}
	}

	std::size_t world_runtime::save_player(client_session& session)
	{
		if (!session.entered || session.character_id == 0)
		{
			return 0;
		}
		// Death is never persisted (user rule): a dead player saves the state they revive into, full hp at home.
		std::string save_map = session.map_name;
		int save_x = session.entity.tile_x();
		int save_y = session.entity.tile_y();
		int save_dir = session.entity.facing();
		int save_hp = session.current_hp;
		if (session.dead)
		{
			save_hp = session.max_hp;
			const map_teleport home = revive_destination(session);
			if (const auto spawn = m_maps.resolve_spawn(home.dest_map, home.dest_x, home.dest_y, default_spawn_facing))
			{
				save_map = home.dest_map;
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
		const std::optional<std::int64_t> save_map_id = m_maps.id_of(save_map);
		if (save_map_id.has_value())
		{
			unit.ops.push_back(position_row_update(session.character_id,
			                                       {{"map_id", *save_map_id},
			                                        {"x", static_cast<std::int64_t>(save_x)},
			                                        {"y", static_cast<std::int64_t>(save_y)},
			                                        {"direction", static_cast<std::int64_t>(save_dir)}}));
		}
		else
		{
			log::error("save position skipped for character {} ('{}'): map '{}' has no hb_world id",
			           session.character_id, session.name, save_map);
		}
		// The pools and the PvP identity (once loaded but never written back).
		unit.ops.push_back(
			character_row_update(session.character_id,
			                     {{"cur_hp", static_cast<std::int64_t>(save_hp)},
			                      {"cur_mp", static_cast<std::int64_t>(session.current_mp)},
			                      {"cur_sp", static_cast<std::int64_t>(session.current_sp)},
			                      {"hunger", static_cast<std::int64_t>(session.hunger)},
			                      {"level", static_cast<std::int64_t>(session.stats.level)},
			                      {"experience", static_cast<std::int64_t>(session.experience)},
			                      {"engagement", static_cast<std::int64_t>(session.entity.get_engagement())},
			                      {"criminal_count", static_cast<std::int64_t>(session.entity.get_criminal_count())}}));
		// The stat block + unspent pool alongside (banks the world-enter reconciliation + any allocation).
		unit.ops.push_back(stats_statement(session));
		take_worn_durability(session, unit);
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
		else
		{
			log::info("{}", line);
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
		m_persistence.enqueue(std::move(unit));
	}

	void world_runtime::take_worn_durability(client_session& session, write_unit& unit)
	{
		if (session.worn_item_guids.empty())
		{
			return;
		}
		const std::int64_t stamp = unix_time::to_db(unix_time::now_unix_seconds());
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (session.worn_item_guids.contains(item.guid))
			{
				unit.ops.push_back(item_row_update(
					item.guid, {{"current_durability", static_cast<std::int64_t>(item.current_durability)},
					            {"last_updated", stamp}}));
			}
		}
		session.worn_item_guids.clear(); // a guid no longer owned left with its row
	}

	void world_runtime::flush_worn_durability()
	{
		for (client_session& session : m_clients)
		{
			if (!session.entered || session.worn_item_guids.empty())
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
		const std::int64_t item_max =
			player.max_of(std::string(player_items_table), std::string(player_items_key));
		const std::int64_t buyback_max =
			gamedata.max_of(std::string(buyback_history_table), std::string(buyback_history_key));
		if (!m_item_guids.seed(item_max) || !m_buyback_ids.seed(buyback_max))
		{
			log::error("world: could not read the highest player_items guid / buyback_history id - the world cannot "
			           "number new rows and will not serve");
			return false;
		}
		log::info("world: new player_items guids from {}, buyback_history ids from {} (MAX + 1)", item_max + 1,
		          buyback_max + 1);
		return true;
	}

	std::vector<hb::shared::net::inventory_item>::iterator
	world_runtime::find_inventory_item(client_session& session, std::uint64_t guid)
	{
		return std::find_if(session.inventory.begin(), session.inventory.end(),
		                    [guid](const hb::shared::net::inventory_item& item) { return item.guid == guid; });
	}

	void world_runtime::erase_inventory_item(client_session& session, std::uint64_t guid)
	{
		std::erase_if(session.inventory,
		              [guid](const hb::shared::net::inventory_item& item) { return item.guid == guid; });
	}

	void world_runtime::handle_inventory_move(client_session& session,
	                                          const hb::shared::net::inventory_move_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot rearrange the bag - only revive
		}
		// only an item this character actually owns (loaded into the session at entry) may be moved
		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end())
		{
			log::warning("inventory move from character {} for unowned item guid {} (ignored)",
			             session.character_id, request.guid);
			return;
		}
		found->pos_x = request.pos_x;
		found->pos_y = request.pos_y;
		found->pos_z = request.pos_z;
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		write_unit unit = atomic_unit(unit_inventory_move);
		unit.ops.push_back(item_row_update(request.guid, {{"pos_x", static_cast<std::int64_t>(request.pos_x)},
		                                                  {"pos_y", static_cast<std::int64_t>(request.pos_y)},
		                                                  {"pos_z", static_cast<std::int64_t>(request.pos_z)},
		                                                  {"last_updated", now}}));
		enqueue_player_unit(session.character_id, std::move(unit));
	}

	void world_runtime::send_inventory_snapshot(client_session& session)
	{
		// Until the packet carries more (HB-0282), rows past the wire's bound are not sent: say so, once per count.
		const std::size_t rows = session.inventory.size();
		const std::size_t dropped =
			rows > hb::shared::net::max_inventory_items ? rows - hb::shared::net::max_inventory_items : 0;
		if (dropped != 0 && dropped != session.snapshot_rows_dropped)
		{
			log::error("inventory: character {} holds {} item row(s) and the snapshot carries {} - {} row(s) the "
			           "client cannot see",
			           session.character_id, rows, hb::shared::net::max_inventory_items, dropped);
		}
		session.snapshot_rows_dropped = dropped;
		hb::shared::net::inventory_update snapshot;
		snapshot.items = session.inventory;
		session.conn.queue_message(snapshot.serialize());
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
			// display_id and slot are definitional, resolved from the item definition for the observers' overlay.
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def == nullptr)
			{
				continue;
			}
			hb::shared::net::worn_item piece;
			piece.display_id = static_cast<std::uint16_t>(def->display_id);
			piece.equip_position = static_cast<std::uint8_t>(def->equip_position);
			worn.push_back(piece);
		}
		return worn;
	}

	void world_runtime::broadcast_equipment_change(client_session& player)
	{
		hb::shared::net::entity_equipment_updated message;
		message.object_id = player.entity.id();
		message.worn = build_worn(player);
		// Observers only: the changer gets the authoritative inventory_update instead.
		broadcast_to_observers_of(player.entity.id(), message.serialize(), false);
	}

	void world_runtime::broadcast_entity_hp(client_session& subject)
	{
		hb::shared::net::entity_hp hp;
		hp.object_id = subject.entity.id();
		hp.hp = subject.current_hp;
		hp.max_hp = subject.max_hp;
		// Observers need it to read a fight: a damage number says what was taken, never what is left.
		broadcast_to_observers_of(subject.entity.id(), hp.serialize(), true);
	}

	void world_runtime::broadcast_status(const client_session& subject)
	{
		hb::shared::net::entity_status_changed status;
		status.object_id = subject.entity.id();
		status.faction = static_cast<std::uint8_t>(subject.entity.get_faction());
		status.engagement = static_cast<std::uint8_t>(subject.entity.get_engagement());
		status.criminal_count = subject.entity.get_criminal_count();
		status.combat_stance = subject.entity.is_combat_stance() ? 1 : 0;
		status.dead = subject.dead ? 1 : 0;
		// The subject receives it too, or its own relationship verdicts go stale from world entry onward.
		broadcast_to_observers_of(subject.entity.id(), status.serialize(), true);
	}

	void world_runtime::adopt_combat_stance(client_session& session, bool combat)
	{
		if (session.entity.is_combat_stance() == combat)
		{
			return;
		}
		// Mid-slide safe: the swap keeps the same timing, so neither the slide nor the gait restarts.
		session.entity.set_combat_stance(combat);
		broadcast_status(session);
	}

	void world_runtime::handle_stance_change(client_session& session,
	                                         const hb::shared::net::stance_change_request& request, double now)
	{
		// Drew or sheathed: the gates a swing passes, since a state that forbids swinging forbids re-gripping.
		// 1. DEAD: a corpse holds the dying pose.
		if (session.dead)
		{
			return;
		}
		// 2. STAGGERED: the same lock handle_move enforces.
		if (now < session.flinch_until)
		{
			return;
		}
		// 3. MID-SWING: the full swing duration (is the blow in flight?), not handle_attack's graced floor.
		if (now - session.last_attack_seconds < static_cast<double>(m_combat.attack_swing_ms) / units::milliseconds_per_second)
		{
			return;
		}
		// 4. FLOOD: last, so it only throttles a request that would otherwise be accepted.
		if (now - session.last_stance_change_seconds < stance_change_min_interval_seconds)
		{
			return;
		}
		// Deliberately not gated on mid-slide (unlike combat_design.md fork 3), or a walking player could never draw.
		const bool combat = request.combat_stance != stance_peace;
		if (session.entity.is_combat_stance() == combat)
		{
			return; // already in that pose: nothing to adopt, nothing to broadcast, no floor to stamp
		}
		session.last_stance_change_seconds = now;
		adopt_combat_stance(session, combat);
	}

	void world_runtime::broadcast_facing(const client_session& subject)
	{
		hb::shared::net::entity_facing_changed message;
		message.object_id = subject.entity.id();
		message.direction = subject.entity.facing();
		// Observers only: the turner already drew its turn, and a refusal is silent since facing gates no mechanic.
		broadcast_to_observers_of(subject.entity.id(), message.serialize(), false);
	}

	void world_runtime::handle_facing_change(client_session& session,
	                                         const hb::shared::net::facing_change_request& request, double now)
	{
		// A turn in place: the thinnest gate list, since facing gates no mechanic and 1999 let a player turn freely.

		// 1. MALFORMED: set_direction would fold an out-of-range byte into a wrong facing, so refuse it.
		if (request.direction >= static_cast<std::uint8_t>(hb::shared::game::direction_count))
		{
			log::debug("facing rejected: object {} claimed direction {} (outside 0-{})", session.entity.id(),
			           static_cast<int>(request.direction), static_cast<int>(hb::shared::game::direction_count) - 1);
			return;
		}
		// 2. DEAD: a corpse holds its dying pose, facing included.
		if (session.dead)
		{
			return;
		}
		// Deliberately not gated on stagger, mid-swing or moving: a turn disturbs no action, and the client's
		// "stopped" precedes the server's by the latency, so a moving gate would refuse legitimate turns.

		// 3. NO-OP: a held right-button re-sends the facing; checked before the floor so it never spends it.
		if (session.entity.facing() == request.direction)
		{
			return;
		}
		// 4. FLOOD. Last, so it only ever throttles a request that would otherwise have been accepted.
		if (now - session.last_facing_change_seconds < facing_change_min_interval_seconds)
		{
			return;
		}
		session.last_facing_change_seconds = now;
		session.entity.set_direction(request.direction);
		broadcast_facing(session); // save_player banks the new facing
	}

	void world_runtime::handle_equip(client_session& session, const hb::shared::net::equip_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot change equipment - only revive
		}
		namespace game = hb::shared::game;
		// the worn SLOT is definitional (no longer on the slimmed inventory_item); resolve it from the item def
		const auto equip_slot_of = [&](const hb::shared::net::inventory_item& item) -> std::uint8_t
		{
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			return def != nullptr ? static_cast<std::uint8_t>(def->equip_position)
			                      : static_cast<std::uint8_t>(game::equip_position::none);
		};

		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end())
		{
			log::warning("equip from character {} for unowned item guid {} (ignored)", session.character_id,
			             request.guid);
			return;
		}
		const std::uint8_t slot = equip_slot_of(*found);
		if (slot == static_cast<std::uint8_t>(game::equip_position::none))
		{
			log::warning("equip: character {} item guid {} has no equip slot (ignored)", session.character_id,
			             request.guid);
			return;
		}
		if (found->location == location_equipped)
		{
			return; // already worn
		}
		// Sex gate (e.g. the female-only Skirt): the client blocks it too; this is the authority backstop.
		if (const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		    def != nullptr && !game::sex_can_wear(def->sex_restriction, session.entity.look().sex))
		{
			log::warning("equip: character {} cannot wear sex-restricted item guid {} (restriction {}, sex {})",
			             session.character_id, request.guid, def->sex_restriction,
			             static_cast<int>(session.entity.look().sex));
			return;
		}
		// Broken gate (plans/completed/shop-dialog.md): unusable until repaired; the authority backstop.
		if (found->max_durability > 0 && found->current_durability == 0)
		{
			send_action_notice(session, hb::shared::net::notice_code::item_broken);
			log::info("equip: character {} tried to equip broken item guid {} (rejected)", session.character_id,
			          request.guid);
			return;
		}

		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		// The equip and whatever it displaced land together.
		write_unit unit = atomic_unit(unit_equip);
		// A displaced piece flips location only, keeping its preserved bag coords (rewriting them dumped it top-left).
		const auto return_to_bag = [&](hb::shared::net::inventory_item& item)
		{
			item.location = location_inventory;
			unit.ops.push_back(item_row_update(
				item.guid, {{"location", static_cast<std::int64_t>(location_inventory)}, {"last_updated", now}}));
		};

		// Free the destination slot; a two-hand weapon and either hand are mutually exclusive.
		for (hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.guid == found->guid || item.location != location_equipped)
			{
				continue;
			}
			const std::uint8_t occupied = equip_slot_of(item);
			const bool same_slot = occupied == slot;
			const bool two_hand_clash = (slot == equip_two_hand &&
			                             (occupied == equip_left_hand || occupied == equip_right_hand)) ||
			                            ((slot == equip_left_hand || slot == equip_right_hand) &&
			                             occupied == equip_two_hand);
			if (same_slot || two_hand_clash)
			{
				return_to_bag(item);
			}
		}

		found->location = location_equipped;
		unit.ops.push_back(item_row_update(
			request.guid, {{"location", static_cast<std::int64_t>(location_equipped)}, {"last_updated", now}}));
		enqueue_player_unit(session.character_id, std::move(unit));
		log::info("inventory: character {} equipped item guid {} to slot {}", session.character_id, request.guid,
		          static_cast<int>(slot));
		send_inventory_snapshot(session);
		broadcast_equipment_change(session); // observers re-skin the now-armed player
	}

	void world_runtime::handle_unequip(client_session& session, const hb::shared::net::unequip_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot change equipment - only revive
		}
		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end() || found->location != location_equipped)
		{
			log::warning("unequip from character {} for item guid {} that is not equipped (ignored)",
			             session.character_id, request.guid);
			return;
		}
		// Flip location only: the bag coords survived the equip, so the item returns to the slot it left.
		found->location = location_inventory;
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		write_unit unit = atomic_unit(unit_equip);
		unit.ops.push_back(item_row_update(
			request.guid, {{"location", static_cast<std::int64_t>(location_inventory)}, {"last_updated", now}}));
		enqueue_player_unit(session.character_id, std::move(unit));
		log::info("inventory: character {} unequipped item guid {}", session.character_id, request.guid);
		send_inventory_snapshot(session);
		broadcast_equipment_change(session); // observers drop the piece from the player's overlay
	}

	void world_runtime::handle_use_item(client_session& session, const hb::shared::net::use_item_request& request,
	                                    double now)
	{
		if (session.dead)
		{
			return; // a dead player cannot drink/use items - only revive
		}
		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end())
		{
			log::warning("use from character {} for unowned item guid {} (ignored)", session.character_id,
			             request.guid);
			return;
		}
		const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		if (def == nullptr || def->effect_type != trigger_on_use || def->effect_id == item_effect_none)
		{
			// not a usable item (no on_use effect): the client should not have offered "use". Ignore silently.
			return;
		}
		// Broken gate, for a future destructible usable item (consumables are indestructible today).
		if (found->max_durability > 0 && found->current_durability == 0)
		{
			send_action_notice(session, hb::shared::net::notice_code::item_broken);
			return;
		}

		// Per-effect cooldown, shared by every item running it, on the in-memory millisecond wall clock (not `now`).
		const unix_time::unix_millis now_ms = unix_time::now_unix_millis();
		const effect_definition* eff = m_items.effect_of(def->effect_id);
		const int cooldown_ms = eff != nullptr ? eff->cooldown_ms : 0;
		unix_time::unix_millis& ready_at = session.effect_cooldown_until_ms[def->effect_id];
		if (now_ms < ready_at)
		{
			send_action_notice(session, hb::shared::net::notice_code::on_cooldown);
			return;
		}

		// run the effect, arm the cooldown, then consume one usage of the unit and re-send the inventory
		apply_item_effect(session, *def, now);
		ready_at = now_ms + std::chrono::milliseconds(cooldown_ms);
		consume_item_usage(session, *found, *def, std::chrono::floor<std::chrono::seconds>(now_ms));
		send_inventory_snapshot(session);
		log::info("inventory: character {} used item guid {} (effect {})", session.character_id, request.guid,
		          def->effect_id);
	}

	void world_runtime::apply_item_effect(client_session& session, const item_definition& def, double now)
	{
		namespace game = hb::shared::game;
		switch (static_cast<game::item_effect>(def.effect_id))
		{
		case game::item_effect::heal:
			apply_heal_item_effect(session, def, now);
			break;
		case game::item_effect::satiate_hunger:
			apply_satiate_item_effect(session, def);
			break;
		case game::item_effect::none:
		default:
			break;
		}
	}

	void world_runtime::apply_heal_item_effect(client_session& session, const item_definition& def, double now)
	{
		// Heals through the one health path; a roll at full HP still spends the potion (authentic). The log names
		// what landed, not the roll, so a potion at full HP reads as healing 0 (HB-0136).
		const int amount = m_roll.range(def.effect_value1, def.effect_value2);
		const int hp_before = session.current_hp;
		apply_health_delta(session, amount, health_source{}, nullptr, now);
		log::info("effect: character {} healed {} of {} rolled -> hp {}/{}", session.character_id,
		          session.current_hp - hp_before, amount, session.current_hp, session.max_hp);
	}

	void world_runtime::apply_satiate_item_effect(client_session& session, const item_definition& def)
	{
		// A roll as a percent of max hunger; eating at full still spends the food.
		const int percent = m_roll.range(def.effect_value1, def.effect_value2);
		const int gain = std::max(0, static_cast<int>(session.max_hunger * percent / hunger_percent_divisor));
		session.hunger = std::min(session.max_hunger, session.hunger + gain);
		send_player_vitals(session);
		log::info("effect: character {} ate for +{}% ({}) -> hunger {}/{}", session.character_id, percent, gain,
		          session.hunger, session.max_hunger);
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
		session.conn.queue_message(vitals.serialize());
	}

	void world_runtime::consume_item_usage(client_session& session, hb::shared::net::inventory_item& item,
	                                       const item_definition& def, unix_time::unix_seconds now)
	{
		// Count this use against max_usage (<= 0 spends the unit each use) from the session, no read on the tick
		// (db_off_tick 3c); the count does not survive drop/pickup yet, harmless while consumables are max_usage 1.
		const std::uint64_t guid = item.guid; // copied first: the erase below invalidates `item`
		const int usage_count = session.item_usage_counts[guid] + 1;
		const bool unit_spent = def.max_usage <= 0 || usage_count >= def.max_usage;
		write_unit unit = atomic_unit(unit_item_use);
		if (!unit_spent)
		{
			session.item_usage_counts[guid] = usage_count;
			unit.ops.push_back(item_row_update(guid, {{"usage_count", static_cast<std::int64_t>(usage_count)},
			                                          {"last_updated", unix_time::to_db(now)}}));
		}
		else if (item.quantity > 1)
		{
			item.quantity = static_cast<std::uint32_t>(item.quantity - 1);
			session.item_usage_counts.erase(guid);
			unit.ops.push_back(item_row_update(guid, {{"quantity", static_cast<std::int64_t>(item.quantity)},
			                                          {"usage_count", std::int64_t{0}},
			                                          {"last_updated", unix_time::to_db(now)}}));
		}
		else
		{
			session.item_usage_counts.erase(guid);
			unit.ops.push_back(item_row_remove(guid));
			erase_inventory_item(session, guid);
		}
		enqueue_player_unit(session.character_id, std::move(unit));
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
		return slots;
	}

	bool world_runtime::bag_tops_up_at(int slots_used, int slot_limit)
	{
		static_cast<void>(slots_used);
		static_cast<void>(slot_limit);
		return true;
	}

	world_runtime::bag_intake world_runtime::bag_intake_of(const client_session& session,
	                                                       const item_definition& def, int quantity) const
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
		// Room in the stacks already held; a row at or over its max has none.
		std::int64_t room = 0;
		if (cap > 1 && (is_currency || bag_tops_up_at(slots_used, m_ground.inventory_item_max)))
		{
			for (const hb::shared::net::inventory_item& owned : session.inventory)
			{
				if (owned.location == location_inventory && static_cast<int>(owned.item_id) == def.id)
				{
					room += std::max<std::int64_t>(0, cap - static_cast<std::int64_t>(owned.quantity));
				}
			}
		}
		intake.topped_up = static_cast<int>(std::min<std::int64_t>(quantity, room));
		if (is_currency)
		{
			intake.accepted = quantity; // gold takes no slot (user, 2026-10-01)
			return intake;
		}
		const std::int64_t leftover = quantity - intake.topped_up;
		const int free_slots = std::max(0, m_ground.inventory_item_max - slots_used);
		intake.slots_wanted = static_cast<int>((leftover + cap - 1) / cap);
		intake.slots = std::min(intake.slots_wanted, free_slots);
		intake.accepted = intake.topped_up + static_cast<int>(std::min<std::int64_t>(leftover, intake.slots * cap));
		return intake;
	}

	int world_runtime::self_grant_slots_wanted(const client_session& session, const spell_definition& spell) const
	{
		namespace game = hb::shared::game;
		std::map<int, int> quantity_by_item;
		std::map<int, const spell_outcome_def*> group_heaviest; // roll_group -> the member wanting the most slots
		for (const spell_outcome_def& outcome : spell.outcomes)
		{
			if (outcome.kind != static_cast<int>(game::outcome_kind::create_item) ||
			    outcome.target != static_cast<int>(game::outcome_target::caster))
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(outcome.item_id);
			if (def == nullptr)
			{
				continue; // an unknown definition grants nothing
			}
			if (outcome.roll_group == 0)
			{
				quantity_by_item[outcome.item_id] += outcome.quantity;
				continue;
			}
			const spell_outcome_def*& heaviest = group_heaviest[outcome.roll_group];
			if (heaviest == nullptr ||
			    bag_intake_of(session, *def, outcome.quantity).slots_wanted >
			        bag_intake_of(session, *m_items.definition_of(heaviest->item_id), heaviest->quantity).slots_wanted)
			{
				heaviest = &outcome;
			}
		}
		for (const auto& [group, heaviest] : group_heaviest)
		{
			static_cast<void>(group);
			quantity_by_item[heaviest->item_id] += heaviest->quantity;
		}
		int slots = 0;
		for (const auto& [item_id, quantity] : quantity_by_item)
		{
			slots += bag_intake_of(session, *m_items.definition_of(item_id), quantity).slots_wanted;
		}
		return slots;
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
			if (slots_used > m_ground.inventory_item_max)
			{
				++over;
				log::warning("config: '{}' (character {}) holds {} slot(s), over the bag limit {} - it keeps "
				             "everything and takes no new slot until back under",
				             session.name, session.character_id, slots_used, m_ground.inventory_item_max);
			}
		}
		log::info("config: bag limit lowered to {} slot(s): {} entered character(s) over it",
		          m_ground.inventory_item_max, over);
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
		slot.z = std::min(slot.z, inventory_pos_z_max);
		return slot;
	}

	void world_runtime::send_action_notice(client_session& session, hb::shared::net::notice_code code)
	{
		hb::shared::net::action_notice notice;
		notice.code = static_cast<std::uint16_t>(code);
		session.conn.queue_message(notice.serialize());
	}

	hb::shared::net::ground_item_appeared world_runtime::make_ground_item_appeared(const ground_item& item) const
	{
		hb::shared::net::ground_item_appeared message;
		message.ground_instance_id = item.instance_id;
		message.x = static_cast<std::int16_t>(item.x);
		message.y = static_cast<std::int16_t>(item.y);
		message.z = static_cast<std::uint16_t>(item.z);
		message.item_id = static_cast<std::uint32_t>(item.item_id);
		// The wire speaks object ids: the owning character's live id, or 0 while offline (protocol.h accepts it).
		if (item.owner_character_id.has_value())
		{
			if (const client_session* owner = find_session_by_character(*item.owner_character_id))
			{
				message.owner_id = owner->entity.id();
			}
		}
		if (item.owner_protect_until.has_value())
		{
			message.owner_protect_until = unix_time::to_wire_millis(*item.owner_protect_until);
		}
		message.quantity = static_cast<std::uint32_t>(item.quantity);
		// display_id + internal name are DEFINITIONAL - the client resolves them from the items cache by item_id
		return message;
	}

	world_runtime::ground_item_windows world_runtime::ground_windows_for(unix_time::unix_millis now,
	                                                                     std::chrono::milliseconds lifetime,
	                                                                     std::chrono::milliseconds owner_protect,
	                                                                     bool owned)
	{
		ground_item_windows windows;
		windows.dropped_at = std::chrono::floor<std::chrono::seconds>(now);
		windows.despawn_at = unix_time::deadline_after(now, lifetime);
		if (owned)
		{
			windows.owner_protect_until = unix_time::deadline_after(now, owner_protect);
		}
		return windows;
	}

	bool world_runtime::clamp_ground_windows(ground_item& item, unix_time::unix_millis now,
	                                         std::chrono::milliseconds lifetime,
	                                         std::chrono::milliseconds owner_protect)
	{
		bool clamped = false;
		const unix_time::unix_seconds latest_despawn = unix_time::deadline_after(now, lifetime);
		if (item.despawn_at > latest_despawn)
		{
			item.despawn_at = latest_despawn;
			clamped = true;
		}
		if (item.owner_protect_until.has_value())
		{
			const unix_time::unix_seconds latest_protect = unix_time::deadline_after(now, owner_protect);
			if (*item.owner_protect_until > latest_protect)
			{
				item.owner_protect_until = latest_protect;
				clamped = true;
			}
		}
		return clamped;
	}

	void world_runtime::load_ground_items(hb::shared::db::database& gamedata)
	{
		m_ground_items.clear();
		std::size_t resumed = 0;
		std::size_t removed = 0;
		std::size_t clamped = 0;
		const unix_time::unix_millis now = unix_time::now_unix_millis();
		const std::chrono::milliseconds lifetime{m_ground.lifetime_ms};
		const std::chrono::milliseconds owner_protect{m_ground.owner_protect_ms};
		const hb::shared::db::row_set ground_rows = gamedata.select_rows("ground_items", {}, {});
		const hb::shared::db::column_index ground_instance_id_at = ground_rows.column("ground_instance_id");
		const hb::shared::db::column_index item_id_at = ground_rows.column("item_id");
		const hb::shared::db::column_index map_id_at = ground_rows.column("map_id");
		const hb::shared::db::column_index x_at = ground_rows.column("x");
		const hb::shared::db::column_index y_at = ground_rows.column("y");
		const hb::shared::db::column_index z_at = ground_rows.column("z");
		const hb::shared::db::column_index quantity_at = ground_rows.column("quantity");
		const hb::shared::db::column_index current_durability_at = ground_rows.column("current_durability");
		const hb::shared::db::column_index owner_character_id_at = ground_rows.column("owner_character_id");
		const hb::shared::db::column_index dropped_at_at = ground_rows.column("dropped_at");
		const hb::shared::db::column_index despawn_at_at = ground_rows.column("despawn_at");
		const hb::shared::db::column_index owner_protect_until_at = ground_rows.column("owner_protect_until");
		for (const hb::shared::db::row_set::row_view row : ground_rows)
		{
			ground_item item;
			item.instance_id = static_cast<std::uint32_t>(as_int64(row.cell(ground_instance_id_at)));
			item.item_id = static_cast<int>(as_int64(row.cell(item_id_at)));
			const std::int64_t map_id = as_int64(row.cell(map_id_at));
			const std::string* map_name = m_maps.name_of(map_id);
			if (map_name == nullptr)
			{
				// defence in depth like the unknown item below: the ground_items key to maps removes such rows first
				log::warning("ground item {}: unknown map id {} (removed)", item.instance_id, map_id);
				gamedata.remove("ground_items", {{"ground_instance_id", static_cast<std::int64_t>(item.instance_id)}});
				++removed;
				continue;
			}
			item.map_name = *map_name;
			item.x = static_cast<int>(as_int64(row.cell(x_at)));
			item.y = static_cast<int>(as_int64(row.cell(y_at)));
			item.z = static_cast<int>(as_int64(row.cell(z_at)));
			item.quantity = static_cast<int>(as_int64(row.cell(quantity_at)));
			if (const std::optional<std::int64_t> durability = as_nullable_int64(row.cell(current_durability_at)))
			{
				item.current_durability = static_cast<int>(*durability);
			}
			item.owner_character_id = as_nullable_int64(row.cell(owner_character_id_at));
			item.dropped_at = unix_time::unix_seconds_from_db(as_int64(row.cell(dropped_at_at)));
			item.despawn_at = unix_time::unix_seconds_from_db(as_int64(row.cell(despawn_at_at)));
			if (const std::optional<std::int64_t> protect = as_nullable_int64(row.cell(owner_protect_until_at)))
			{
				item.owner_protect_until = unix_time::unix_seconds_from_db(*protect);
			}
			// An unknown id is removed: defence in depth, since the ground_items key to items removes such rows first.
			const item_definition* def = m_items.definition_of(item.item_id);
			if (def == nullptr)
			{
				log::warning("ground item {}: unknown item_id {} (removed)", item.instance_id, item.item_id);
				gamedata.remove("ground_items", {{"ground_instance_id", static_cast<std::int64_t>(item.instance_id)}});
				++removed;
				continue;
			}
			item.display_id = def->display_id;
			item.item_name = def->item_name;
			if (clamp_ground_windows(item, now, lifetime, owner_protect))
			{
				// persisted too, so the clamp is made once rather than re-made (and re-logged) at every boot
				std::optional<std::int64_t> protect;
				if (item.owner_protect_until.has_value())
				{
					protect = unix_time::to_db(*item.owner_protect_until);
				}
				gamedata.update("ground_items",
				                {{"despawn_at", unix_time::to_db(item.despawn_at)},
				                 {"owner_protect_until", nullable_cell(protect)}},
				                {{"ground_instance_id", static_cast<std::int64_t>(item.instance_id)}});
				++clamped;
			}
			if (item.instance_id >= m_next_ground_item_id)
			{
				m_next_ground_item_id = item.instance_id + 1; // keep the allocator past every persisted id
			}
			m_ground_items.push_back(std::move(item));
			++resumed;
		}
		log::info("ground items: resumed {} item(s), removed {} with unknown definitions, clamped {} deadline(s) "
		          "past the configured window",
		          resumed, removed, clamped);
	}

	void world_runtime::stream_ground_items(client_session& observer)
	{
		namespace game = hb::shared::game;
		const int ox = observer.entity.tile_x();
		const int oy = observer.entity.tile_y();

		// appeared: every item in range, not just tile tops, so the next is revealed the instant a top is taken.
		std::unordered_set<std::uint32_t> in_range_ids;
		in_range_ids.reserve(m_ground_items.size());
		for (const ground_item& item : m_ground_items)
		{
			if (item.map_name != observer.map_name)
			{
				continue;
			}
			if (game::chebyshev_distance(ox, oy, item.x, item.y) > object_aoi_radius_tiles)
			{
				continue;
			}
			in_range_ids.insert(item.instance_id);
			if (known_contains(observer.known_ground_item_ids, item.instance_id))
			{
				continue;
			}
			observer.conn.queue_message(make_ground_item_appeared(item).serialize());
			observer.known_ground_item_ids.push_back(item.instance_id);
		}

		// vanished: known but no longer in range (swap-erase; order does not matter)
		for (std::size_t i = 0; i < observer.known_ground_item_ids.size();)
		{
			const std::uint32_t id = observer.known_ground_item_ids[i];
			if (in_range_ids.contains(id))
			{
				++i;
				continue;
			}
			hb::shared::net::ground_item_vanished message;
			message.ground_instance_id = id;
			observer.conn.queue_message(message.serialize());
			observer.known_ground_item_ids[i] = observer.known_ground_item_ids.back();
			observer.known_ground_item_ids.pop_back();
		}
	}

	void world_runtime::broadcast_ground_item_vanished(std::uint32_t instance_id)
	{
		hb::shared::net::ground_item_vanished message;
		message.ground_instance_id = instance_id;
		for (client_session& observer : m_clients)
		{
			if (observer.entered && known_contains(observer.known_ground_item_ids, instance_id))
			{
				observer.conn.queue_message(message.serialize());
				std::erase(observer.known_ground_item_ids, instance_id);
			}
		}
	}

	void world_runtime::keep_or_remove_owned_stack(client_session& session,
	                                               std::vector<hb::shared::net::inventory_item>::iterator found,
	                                               int remaining, unix_time::unix_seconds now, write_unit& unit)
	{
		const std::uint64_t guid = found->guid;
		if (remaining <= 0)
		{
			unit.ops.push_back(item_row_remove(guid));
			session.item_usage_counts.erase(guid);
			session.worn_item_guids.erase(guid);
			session.inventory.erase(found);
		}
		else
		{
			found->quantity = static_cast<std::uint32_t>(remaining);
			unit.ops.push_back(item_row_update(
				guid, {{"quantity", static_cast<std::int64_t>(remaining)}, {"last_updated", unix_time::to_db(now)}}));
		}
	}

	std::uint32_t world_runtime::spawn_ground_item(const std::string& map_name, int x, int y,
	                                               const item_definition& def, int quantity,
	                                               std::optional<int> durability,
	                                               std::optional<std::int64_t> owner_character_id, write_unit& unit)
	{
		// The one way an item reaches the ground (drops and Create Food). Returns the placed id, or 0 when the
		// tile's stack is at its cap.
		int on_tile = 0;
		int top_z = -1;
		for (const ground_item& existing : m_ground_items)
		{
			if (existing.map_name == map_name && existing.x == x && existing.y == y)
			{
				++on_tile;
				top_z = std::max(top_z, existing.z);
			}
		}
		if (on_tile >= m_ground.per_tile_max)
		{
			return 0;
		}
		const std::optional<std::int64_t> map_id = m_maps.id_of(map_name);
		if (!map_id.has_value())
		{
			log::error("ground item not placed: map '{}' has no hb_world id", map_name);
			return 0;
		}

		// Whole-second windows that ceil, so neither is ever shorter than configured.
		const ground_item_windows windows =
			ground_windows_for(unix_time::now_unix_millis(), std::chrono::milliseconds{m_ground.lifetime_ms},
			                   std::chrono::milliseconds{m_ground.owner_protect_ms}, owner_character_id.has_value());
		ground_item item;
		item.instance_id = m_next_ground_item_id++;
		item.item_id = def.id;
		item.display_id = def.display_id;
		item.item_name = def.item_name;
		item.map_name = map_name;
		item.x = x;
		item.y = y;
		item.z = top_z + 1; // the new top of the tile's stack
		item.quantity = quantity;
		item.current_durability = durability;
		item.owner_character_id = owner_character_id; // the owning CHARACTER; nullopt = free for all
		item.dropped_at = windows.dropped_at;
		item.despawn_at = windows.despawn_at;
		item.owner_protect_until = windows.owner_protect_until; // set exactly when there is an owner

		std::optional<std::int64_t> stored_durability;
		if (item.current_durability.has_value())
		{
			stored_durability = static_cast<std::int64_t>(*item.current_durability);
		}
		std::optional<std::int64_t> stored_protect;
		if (item.owner_protect_until.has_value())
		{
			stored_protect = unix_time::to_db(*item.owner_protect_until);
		}
		unit.ops.push_back(ground_row_insert(static_cast<std::int64_t>(item.instance_id),
		                                     {{"item_id", static_cast<std::int64_t>(item.item_id)},
		                                      {"map_id", *map_id},
		                                      {"x", static_cast<std::int64_t>(item.x)},
		                                      {"y", static_cast<std::int64_t>(item.y)},
		                                      {"z", static_cast<std::int64_t>(item.z)},
		                                      {"quantity", static_cast<std::int64_t>(item.quantity)},
		                                      {"current_durability", nullable_cell(stored_durability)},
		                                      {"owner_character_id", nullable_cell(item.owner_character_id)},
		                                      {"dropped_at", unix_time::to_db(item.dropped_at)},
		                                      {"despawn_at", unix_time::to_db(item.despawn_at)},
		                                      {"owner_protect_until", nullable_cell(stored_protect)}}));
		const std::uint32_t placed_id = item.instance_id;
		m_ground_items.push_back(std::move(item));

		// stream it to every observer in range on that map (the placer included) by reconciling their sets
		for (client_session& observer : m_clients)
		{
			if (observer.entered && observer.map_name == map_name)
			{
				stream_ground_items(observer);
			}
		}
		return placed_id;
	}

	void world_runtime::handle_drop(client_session& session, const hb::shared::net::drop_item_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot drop items onto the world - only revive
		}
		// Any owned item may be dropped, equipped ones included (the slot is freed implicitly).
		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end())
		{
			log::warning("drop from character {} for unowned item guid {} (ignored)", session.character_id,
			             request.guid);
			return;
		}
		const bool was_equipped = (found->location == location_equipped);

		const int dx = session.entity.tile_x();
		const int dy = session.entity.tile_y();

		// the definition, needed for the display id and the internal name the ground item carries
		const int item_id_local = static_cast<int>(found->item_id);
		const int quantity_local = static_cast<int>(found->quantity);
		const item_definition* def = m_items.definition_of(item_id_local);
		if (def == nullptr)
		{
			log::warning("drop from character {} for item {} with no definition (ignored)", session.character_id,
			             item_id_local);
			return;
		}

		// The picked amount, clamped to the stack; 0 or over drops it all, less splits it.
		int drop_qty = static_cast<int>(request.quantity);
		if (drop_qty <= 0 || drop_qty > quantity_local)
		{
			drop_qty = quantity_local;
		}
		const bool drop_all = drop_qty >= quantity_local;

		// Place first, then take it from the bag, so a full tile never destroys it. Wear travels with the
		// instance, so the ground cannot launder a broken item. The ground row and the bag change are one unit.
		write_unit unit = atomic_unit(unit_drop);
		const std::uint32_t placed = spawn_ground_item(session.map_name, dx, dy, *def, drop_qty,
		                                               static_cast<int>(found->current_durability),
		                                               session.character_id, unit);
		if (placed == 0)
		{
			send_action_notice(session, hb::shared::net::notice_code::ground_tile_full);
			return;
		}
		// split the source: a full drop removes the row + inventory entry; a partial drop keeps the remainder
		keep_or_remove_owned_stack(session, found, drop_all ? 0 : quantity_local - drop_qty,
		                           unix_time::now_unix_seconds(), unit);
		enqueue_player_unit(session.character_id, std::move(unit));
		send_inventory_snapshot(session); // the bag (and, if it was worn, the equipped set) lost the item
		if (was_equipped)
		{
			broadcast_equipment_change(session); // it left the worn set: observers drop the on-character overlay
		}
		log::info("ground items: character {} dropped {}x item guid {} at {} ({},{}) instance {} (kept {})",
		          session.character_id, drop_qty, request.guid, session.map_name, dx, dy, placed,
		          drop_all ? 0 : quantity_local - drop_qty);
	}

	void world_runtime::handle_pickup(client_session& session, const hb::shared::net::pickup_request& request)
	{
		if (session.dead)
		{
			return; // a dead player cannot pick up items - only revive
		}
		// A status that blocks picking up answers with status_forbids (nothing seeded sets it yet).
		if (gates_of(session.statuses).blocks_pickup)
		{
			log::debug("pickup refused: player {} is gated by a status", session.entity.id());
			send_action_notice(session, hb::shared::net::notice_code::status_forbids);
			return;
		}
		static_cast<void>(request.ground_instance_id); // the server re-resolves the authoritative top, ignoring it

		// Shared with Possession (#26, a remote pickup) so the two can never disagree; only the own-tile
		// position and the blocks_pickup gate are hand-pickup specific.
		std::string detail;
		static_cast<void>(take_top_ground_item(session, session.map_name, session.entity.tile_x(),
		                                       session.entity.tile_y(), true, detail));
	}

	bool world_runtime::take_top_ground_item(client_session& session, const std::string& map_name, int x,
	                                         int y, bool enforce_owner_window, std::string& detail)
	{
		namespace game = hb::shared::game;
		const int px = x;
		const int py = y;

		// re-resolve the TOP (highest z) item on the named tile
		ground_item* top = nullptr;
		for (ground_item& item : m_ground_items)
		{
			if (item.map_name == map_name && item.x == px && item.y == py &&
			    (top == nullptr || item.z > top->z))
			{
				top = &item;
			}
		}
		if (top == nullptr)
		{
			detail = "nothing on the tile";
			send_action_notice(session, hb::shared::net::notice_code::item_gone);
			return false;
		}

		const unix_time::unix_millis now_ms = unix_time::now_unix_millis();
		// Owner window, by character id so a relogged owner keeps the claim. Possession respects it too
		// (enforce_owner_window is the one switch if theft should ever be total).
		if (enforce_owner_window && top->owner_character_id.has_value() &&
		    *top->owner_character_id != session.character_id && top->owner_protect_until.has_value() &&
		    now_ms < *top->owner_protect_until)
		{
			detail = "still inside the owner's protection window";
			send_action_notice(session, hb::shared::net::notice_code::not_owner_yet);
			return false;
		}
		const item_definition* def = m_items.definition_of(top->item_id);
		if (def == nullptr)
		{
			detail = "the ground instance names an item that is not in the catalog";
			send_action_notice(session, hb::shared::net::notice_code::item_gone);
			return false;
		}
		// The bag limit, in slots: what fits is taken and the rest stays on the ground (user, 2026-10-01).
		const int ground_quantity = top->quantity;
		const bag_intake intake = bag_intake_of(session, *def, ground_quantity);
		if (intake.accepted <= 0)
		{
			detail = "the taker's bag is full";
			send_action_notice(session, hb::shared::net::notice_code::inventory_full);
			return false;
		}

		// NULL durability enters full; anything else is restored as dropped (broken stays broken).
		const int pickup_durability = top->current_durability.has_value()
		                                  ? std::clamp(*top->current_durability, 0, def->max_durability)
		                                  : def->max_durability;

		// The bag's rows and the ground row's removal (or its smaller quantity) are one unit: a crash either
		// moved the units into the bag or left them on the ground.
		write_unit unit = atomic_unit(unit_pickup);
		const int taken = grant_item(session, *def, intake.accepted, pickup_durability, m_item_guids,
		                             std::chrono::floor<std::chrono::seconds>(now_ms), unit);
		const int left = ground_quantity - taken;
		const std::uint32_t ground_id = top->instance_id;
		if (left > 0)
		{
			top->quantity = left;
			unit.ops.push_back(ground_row_update(static_cast<std::int64_t>(ground_id),
			                                     {{"quantity", static_cast<std::int64_t>(left)}}));
		}
		else
		{
			unit.ops.push_back(ground_row_remove(static_cast<std::int64_t>(ground_id)));
			std::erase_if(m_ground_items, [&](const ground_item& g) { return g.instance_id == ground_id; });
		}
		enqueue_player_unit(session.character_id, std::move(unit));
		broadcast_ground_item_vanished(ground_id);
		if (left > 0)
		{
			// The smaller stack is shown again under its own id: the appear carries the quantity.
			for (client_session& observer : m_clients)
			{
				if (observer.entered && observer.map_name == map_name)
				{
					stream_ground_items(observer);
				}
			}
			send_action_notice(session, hb::shared::net::notice_code::inventory_full);
		}

		send_inventory_snapshot(session);
		detail = std::format("took {}x '{}' (instance {}, {} merged, {} in {} new stack(s), {} left on the ground)",
		                     taken, def->item_name, ground_id, intake.topped_up, taken - intake.topped_up,
		                     intake.slots, left);
		log::info("ground items: character {} picked up {}x ground item {} at {} ({},{}) ({} merged, {} in {} "
		          "new stack(s), {} left on the ground)",
		          session.character_id, taken, ground_id, map_name, px, py, intake.topped_up,
		          taken - intake.topped_up, intake.slots, left);
		return true;
	}

	void world_runtime::despawn_ground_items()
	{
		if (m_ground_items.empty())
		{
			return;
		}
		const unix_time::unix_millis now = unix_time::now_unix_millis();
		for (std::size_t i = 0; i < m_ground_items.size();)
		{
			if (now < m_ground_items[i].despawn_at)
			{
				++i;
				continue;
			}
			const std::uint32_t id = m_ground_items[i].instance_id;
			// Its insert went through the same queue (db_off_tick P3), so FIFO order lands the insert first.
			m_persistence.enqueue(
				single_statement_unit(unit_ground_despawn, ground_row_remove(static_cast<std::int64_t>(id))));
			broadcast_ground_item_vanished(id); // observers drop it; does not touch m_ground_items
			m_ground_items[i] = std::move(m_ground_items.back());
			m_ground_items.pop_back();
			// do not advance i: the swapped-in element still needs checking
		}
	}

	world_runtime::client_session* world_runtime::find_session(std::uint32_t object_id)
	{
		for (client_session& client : m_clients)
		{
			if (client.entered && client.entity.id() == object_id)
			{
				return &client;
			}
		}
		return nullptr;
	}

	const world_runtime::client_session* world_runtime::find_session_by_character(std::int64_t character_id) const
	{
		for (const client_session& client : m_clients)
		{
			if (client.entered && client.character_id == character_id)
			{
				return &client;
			}
		}
		return nullptr;
	}

	npc* world_runtime::find_npc(std::uint32_t object_id)
	{
		const auto found = m_npc_slots.find(object_id);
		return found != m_npc_slots.end() ? &m_npcs[found->second] : nullptr;
	}

	const npc* world_runtime::find_npc(std::uint32_t object_id) const
	{
		const auto found = m_npc_slots.find(object_id);
		return found != m_npc_slots.end() ? &m_npcs[found->second] : nullptr;
	}

	int world_runtime::mitigated_damage(int raw, int defense) const
	{
		if (raw <= 0)
		{
			return 0;
		}
		if (defense <= 0)
		{
			return std::max(1, raw); // no defense (or none yet, e.g. players pre-armor) - full damage, floored at 1
		}
		// Defense removes a capped fraction, min(cap, def/(def+k)): tanky but never immune.
		const double mitigation =
			std::min(m_combat.defense_cap, static_cast<double>(defense) / (defense + m_combat.defense_k));
		return std::max(1, static_cast<int>(std::lround(raw * (1.0 - mitigation))));
	}

	int world_runtime::player_defense(const client_session& session) const
	{
		int defense = 0;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_equipped)
			{
				continue;
			}
			// A broken piece protects nobody (user, 2026-09-08): this line is the rule, the auto-unequip the tidiness.
			if (item.max_durability > 0 && item.current_durability == 0)
			{
				continue;
			}
			// Only armor carries defense (item_service enforces it).
			if (const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id)))
			{
				defense += def->defense;
			}
		}
		// Plus any status bonus, folded in here so defence has one definition; floored at 0 against a debuff.
		return std::max(0, defense + status_defense_bonus(session.statuses));
	}

	bool world_runtime::is_retaliating_against(client_session& subject, std::uint32_t aggressor_id, double now)
	{
		// Answers and prunes expired marks in one walk. Object ids are never reused in a run, so a departed
		// player's mark matches nobody and ages out.
		bool retaliating = false;
		auto keep = subject.aggressors.begin();
		for (auto mark = subject.aggressors.begin(); mark != subject.aggressors.end(); ++mark)
		{
			if (mark->expires_at_seconds <= now)
			{
				continue; // the window closed: forget it
			}
			if (mark->aggressor_id == aggressor_id)
			{
				retaliating = true;
			}
			*keep = *mark;
			++keep;
		}
		subject.aggressors.erase(keep, subject.aggressors.end());
		return retaliating;
	}

	void world_runtime::note_pvp_aggression(client_session& victim, client_session& aggressor, double window_seconds,
	                                        double now)
	{
		if (window_seconds <= 0.0)
		{
			return; // the window is configured off: nobody is ever exempt, so there is nothing worth recording
		}
		const double expiry = now + window_seconds;

		// Retaliation refreshes the striker's own exemption instead of marking them, or both sides of every
		// exchange would end up exempt.
		if (is_retaliating_against(aggressor, victim.entity.id(), now))
		{
			for (aggression_mark& mark : aggressor.aggressors)
			{
				if (mark.aggressor_id == victim.entity.id())
				{
					mark.expires_at_seconds = expiry;
					break;
				}
			}
			return;
		}

		// Unprovoked: the striker is (still) the aggressor of record and each blow extends the window. Recorded
		// for any PvP damage, not only same-faction, so lifting a PvP gate keeps the exemption correct.
		std::erase_if(victim.aggressors,
		              [now](const aggression_mark& mark) { return mark.expires_at_seconds <= now; });
		for (aggression_mark& mark : victim.aggressors)
		{
			if (mark.aggressor_id == aggressor.entity.id())
			{
				mark.expires_at_seconds = expiry;
				return;
			}
		}
		victim.aggressors.push_back(aggression_mark{aggressor.entity.id(), expiry});
		log::debug("pvp aggression: player {} struck player {} unprovoked - {} may answer for {:.0f}s with no brand",
		           aggressor.entity.id(), victim.entity.id(), victim.entity.id(), window_seconds);
	}

	bool world_runtime::harm_is_self_inflicted(const health_source& source, std::uint32_t victim_id)
	{
		// By id, not pointer: a causer that is gone has no session. Id 0 is "nothing caused this".
		return source.id != 0 && source.id == victim_id;
	}

	void world_runtime::note_harm_aggression(client_session& victim, const health_source& source, bool harmed,
	                                         double window_seconds, double now)
	{
		// Recorded on harm, not on the swing, and read only by judge_player_kill; a source with no live session
		// (a creature, a logged-out player) marks nobody.
		if (!harmed || source.player == nullptr || harm_is_self_inflicted(source, victim.entity.id()))
		{
			return;
		}
		note_pvp_aggression(victim, *source.player, window_seconds, now);
	}

	void world_runtime::note_status_aggression(client_session& victim, client_session* author,
	                                           const status_source& source, bool affliction, bool applied,
	                                           double window_seconds, double now)
	{
		// A harmful status is an attack (user, 2026-09-10; spells.md 4.77), judged by the blow's own rule: the
		// author is the source, and only an affliction that actually changed the victim counts.
		note_harm_aggression(victim, health_source{author, source.caster_id}, affliction && applied, window_seconds,
		                     now);
	}

	void world_runtime::judge_player_kill(client_session& killer, client_session& victim, double now)
	{
		namespace game = hb::shared::game;

		// 1999's ClientKilledHandler routing (brand / bounty / war kill); the retaliation exemption is ours, from
		// the user's rule "the first attacker is the criminal" (combat_design.md fork 1).
		if (victim.entity.is_criminal())
		{
			return; // hunting a branded player is sanctioned, never murder (the original pays a bounty here)
		}
		if (victim.entity.get_faction() == game::faction::traveler)
		{
			return; // a traveler is not a protected citizen - the original's ApplyPKpenalty refuses this too
		}
		if (is_retaliating_against(killer, victim.entity.id(), now))
		{
			// Self-defense: the victim opened the fight, so the brand is theirs.
			log::info("pvp kill: player {} ({}) killed player {} ({}) inside the mutual-combat window - no brand",
			          killer.entity.id(), killer.name, victim.entity.id(), victim.name);
			return;
		}
		// The brand (combat_design.md sect. 1): a same-faction victim, or one who never opted into PvP.
		const bool same_faction = killer.entity.get_faction() == victim.entity.get_faction();
		const bool victim_opted_out = victim.entity.get_engagement() == game::engagement::civilian;
		if (!same_faction && !victim_opted_out)
		{
			return; // an enemy-faction combatant: a legitimate war kill (the original's EnemyKillRewardHandler)
		}

		killer.entity.set_criminal_count(killer.entity.get_criminal_count() +
		                                 m_combat.criminal.brand_per_kill);
		broadcast_status(killer); // the killer and every observer: a brand nobody can see is no punishment
		// Banked now: losing a brand to a crash would be a fairness fault.
		save_player(killer);
		log::info("pvp kill: player {} ({}) murdered player {} ({}) - criminal count now {}", killer.entity.id(),
		          killer.name, victim.entity.id(), victim.name, killer.entity.get_criminal_count());
	}

	world_runtime::health_source world_runtime::struck_by(client_session& attacker)
	{
		return health_source{&attacker, attacker.entity.id()};
	}

	world_runtime::health_source world_runtime::struck_by(const npc& attacker)
	{
		// A creature contributes only its id: no experience, no murder judgement.
		return health_source{nullptr, attacker.entity.id()};
	}

	bool world_runtime::apply_health_delta(client_session& victim, int delta, const health_source& source,
	                                       const hb::shared::net::attack_event* swing, double now)
	{
		namespace game = hb::shared::game;

		// Arrival grace (HB-0151): a blow on a player still loading the map lands as zero, exactly like a
		// no-damage-zone swing - announced, but with no harm, stagger, aggression or kill.
		if (delta < 0 && arrival_protected(victim, now))
		{
			log::debug("arrival grace: {} damage from {} to '{}' refused", -delta, source.id, victim.name);
			delta = 0;
		}
		// Zero is neither harmful nor restorative: a peace-stance or no-damage-zone swing still announces itself.
		const bool harmful = delta < 0;
		const bool restorative = delta > 0;

		if (harmful)
		{
			end_npc_interaction(victim, true); // a blow ends any conversation
			// Every blow funnels through here, so being hit breaks the cast once, here (spells.md 4.35a2), with a
			// notice (4.35f), and before the health lands so a lethal blow cancels exactly once.
			cancel_cast(victim, hb::shared::net::notice_code::cast_interrupted, now);

			// Holds that break on damage (Hold Person; spells.md 4.50 item 15), broadcast at once so they drop
			// in step with the hp bar.
			if (break_statuses_on_damage(victim.statuses, delta))
			{
				// Logged with the causer: a silent break once left a concealment's end unexplained in the log.
				log::debug("statuses: player {} broke a status by taking {} damage from {}", victim.entity.id(),
				           -delta, source.id);
				broadcast_status_effects(victim.entity.id(), victim.statuses, now);
			}
		}

		const int hp_before = victim.current_hp;
		victim.current_hp = std::clamp(victim.current_hp + delta, 0, victim.max_hp);
		if (harmful)
		{
			// HB-0255: a creature's blow left no line, so a real loss read as a fault in the log.
			log::debug("damage: player {} '{}' took {} from {} - hp {} -> {}", victim.entity.id(), victim.name, -delta,
			           source.id, hp_before, victim.current_hp);
		}
		// Only a non-restoring change can kill, so a heal at 0 hp is never a death.
		const bool killed = !restorative && victim.current_hp <= 0;

		// Self-damage (your own field or spell) is not PvP: it never enters the aggression record or a murder trial.
		const bool self_inflicted = harm_is_self_inflicted(source, victim.entity.id());
		// The mutual-combat window, by the rule a harmful status shares (spells.md 4.77).
		note_harm_aggression(victim, source, harmful, m_combat.criminal.mutual_combat_window_seconds, now);
		if (harmful && !killed)
		{
			// A surviving hit staggers the player for the hit animation's length.
			victim.flinch_until =
				now + victim.entity.action_duration(static_cast<std::uint8_t>(game::entity_action::hit));
		}
		// Target inheritance (user, 2026-09-08; see decisions/server-tuning.md, summon_defends_summoner): the
		// attacker's summons take the victim, the victim's defend them; self-harm fires neither.
		if (harmful && !killed && !self_inflicted)
		{
			if (source.player != nullptr)
			{
				summons_engage(*source.player, victim.entity.id(), false, now);
			}
			if (source.id != 0)
			{
				summons_engage(victim, source.id, true, now);
			}
		}

		// Announce, then the bar, then die: the killed flag rides the motion, so the swing precedes the corpse.
		if (swing != nullptr)
		{
			hb::shared::net::attack_event event = *swing;
			event.damage = harmful ? -delta : 0; // the damage dealt: overkill reports in full
			event.killed = killed ? 1 : 0;
			broadcast_attack(event);
		}
		broadcast_entity_hp(victim); // every call, blow or not

		if (killed)
		{
			if (source.player != nullptr && !self_inflicted)
			{
				// Judged before kill_player sheds a count, or a criminal's last count turns a bounty into murder.
				judge_player_kill(*source.player, victim, now);
			}
			kill_player(victim, now);
		}
		return killed;
	}

	bool world_runtime::apply_health_delta(npc& victim, int delta, const health_source& source,
	                                       const hb::shared::net::attack_event* swing, double now)
	{
		namespace game = hb::shared::game;

		const bool harmful = delta < 0;
		const bool restorative = delta > 0;

		// Struck or healed from out of every player's range (a guard's blow, a field): it wakes to answer.
		wake_creature(victim, now);

		// Heading back after a leash pull it evades a blow from outside its spawn leash (user, 2026-10-01):
		// nothing below happens. The spell paths ask first, so only a swing reaches here evaded.
		if (harmful && strike_evaded(victim, source.id))
		{
			if (swing != nullptr)
			{
				hb::shared::net::attack_event event = *swing;
				event.hit = hb::shared::net::attack_hit_evaded;
				event.damage = 0;
				event.killed = 0;
				broadcast_attack(event);
			}
			return false;
		}

		// A creature's hold breaks on the same signal a player's does (spells.md 4.50 item 15).
		if (harmful && break_statuses_on_damage(victim.statuses, delta))
		{
			log::debug("statuses: creature {} broke a status by taking {} damage from {}", victim.entity.id(),
			           -delta, source.id);
			broadcast_status_effects(victim.entity.id(), victim.statuses, now);
		}

		victim.current_hp = std::clamp(victim.current_hp + delta, 0, victim.max_hp);
		const bool killed = !restorative && victim.current_hp <= 0;
		if (regen_clock_restarts(harmful, victim.target_id != 0))
		{
			restart_regen_clock(victim, now);
		}

		if (harmful && !killed)
		{
			// A surviving hit staggers the creature for its hit animation's length.
			victim.flinch_until =
				now + victim.entity.action_duration(static_cast<std::uint8_t>(game::creature_action::hit));
			// Retaliation (combat_design sect. 10): an untargeted creature that can wander or is aggressive turns
			// on its attacker; a summon never on its own summoner (their splash lands beside them). A blow that
			// lands on a leash-pulled creature came from inside its spawn leash, and ends the pull (take_target).
			const bool struck_by_own_summoner =
				victim.is_summon() && source.player != nullptr &&
				source.player->character_id == victim.summoner_character_id;
			if (source.id != 0 && !struck_by_own_summoner && victim.target_id == 0 &&
			    victim.state != npc::ai_state::chase && (victim.wander_radius > 0 || victim.is_aggressive))
			{
				take_target(victim, source.id);
				victim.next_decision_time = now; // re-plan toward the attacker immediately
				log::debug("npc {} turns on its attacker {} at {},{}", victim.entity.id(), source.id,
				           victim.entity.tile_x(), victim.entity.tile_y());
			}
		}
		// Target inheritance, offensive half: in the damage funnel so spells count, never on the killing blow.
		if (harmful && !killed && source.player != nullptr)
		{
			summons_engage(*source.player, victim.entity.id(), false, now);
		}

		if (swing != nullptr)
		{
			hb::shared::net::attack_event event = *swing;
			event.damage = harmful ? -delta : 0;
			event.killed = killed ? 1 : 0;
			broadcast_attack(event);
		}
		// No entity_hp for a creature: its hp has never been streamed.

		if (killed)
		{
			if (source.player != nullptr)
			{
				// Experience only for now (authored gold drops are not granted yet).
				const creature_template* tmpl = m_creatures.template_of(victim.creature_id);
				if (tmpl != nullptr)
				{
					grant_experience(*source.player, creature_experience_award(victim, *tmpl));
				}
			}
			kill_creature(victim, now);
		}
		return killed;
	}

	int world_runtime::apply_pool_delta(client_session& subject, hb::shared::game::stat_pool pool, int delta)
	{
		namespace game = hb::shared::game;

		// HP is refused here: it belongs to apply_health_delta, the one HP path.
		int* current = nullptr;
		int maximum = 0;
		switch (pool)
		{
		case game::stat_pool::mp:
			current = &subject.current_mp;
			maximum = subject.max_mp;
			break;
		case game::stat_pool::sp:
			current = &subject.current_sp;
			maximum = subject.max_sp;
			break;
		case game::stat_pool::hp:
			log::warning("pools: player {} - an hp change reached apply_pool_delta; hp belongs to "
			             "apply_health_delta and nothing was applied",
			             subject.entity.id());
			return 0;
		case game::stat_pool::none:
			return 0;
		}

		// Returns what was actually applied, so the log and the player's bar agree.
		const int before = *current;
		*current = std::clamp(before + delta, 0, maximum);
		const int applied = *current - before;
		if (applied != 0)
		{
			send_player_vitals(subject); // MP and SP are owner-private: no observer half
		}
		return applied;
	}

	int world_runtime::apply_pool_delta(npc& subject, hb::shared::game::stat_pool pool, int delta)
	{
		namespace game = hb::shared::game;

		// A creature has mp and no sp: an sp change applies nothing and the caller reports the miss.
		if (pool != game::stat_pool::mp)
		{
			return 0;
		}
		const int before = subject.current_mp;
		subject.current_mp = std::clamp(before + delta, 0, subject.max_mp);
		return subject.current_mp - before; // no stream: a creature's mp has never been on the wire
	}

	void world_runtime::handle_attack(client_session& session, const hb::shared::net::attack_request& request,
	                                  double now)
	{
		namespace game = hb::shared::game;

		// dead: a killed player cannot swing until they revive (the client locks input; enforced here too)
		if (session.dead)
		{
			return;
		}

		// An armed cast is not interrupted by the caster's own swing: the request is dropped.
		if (session.cast_armed)
		{
			return;
		}
		// A status that blocks attacking answers with status_forbids; the two refusals above stay silent,
		// since the client already renders those states.
		const status_gates attack_gates = gates_of(session.statuses);
		if (attack_gates.blocks_attack)
		{
			log::debug("attack refused: player {} is gated by a status", session.entity.id());
			send_action_notice(session, hb::shared::net::notice_code::status_forbids);
			return;
		}

		// Swing floor: the swing duration less a grace, so a client-paced swing always lands (600 - 150 = 450 ms,
		// the 1999 floor); a slowing status stretches it. Too soon is dropped silently.
		const double swing_floor_seconds =
			std::max(0.0, static_cast<double>(m_combat.attack_swing_ms) / units::milliseconds_per_second -
			                  attack_swing_grace_seconds) *
			attack_gates.speed_scale;
		if (now - session.last_attack_seconds < swing_floor_seconds)
		{
			return;
		}

		// The per-swing stance latch, a safety net for a lost stance_change_request. After the swing floor (which
		// bounds its broadcasts), before the target checks (the stance is real either way).
		adopt_combat_stance(session, request.stance != stance_peace);

		// A creature first, else another player - never the attacker itself.
		npc* target_npc = find_npc(request.target_id);
		client_session* target_player = nullptr;
		if (target_npc == nullptr && request.target_id != session.entity.id())
		{
			target_player = find_session(request.target_id);
		}
		if (target_npc == nullptr && target_player == nullptr)
		{
			// Logged: a silent drop once made a player swing look like a client bug.
			log::debug("attack dropped: player {} named unresolvable target {}", session.entity.id(),
			           request.target_id);
			return;
		}

		// One flattened view of either kind, so every gate is written once; only the damage branches on kind.
		const bool target_is_player = target_player != nullptr;
		const game::entity& target_entity =
			target_is_player ? static_cast<const game::entity&>(target_player->entity) : target_npc->entity;
		const std::string& target_map = target_is_player ? target_player->map_name : target_npc->map_name;
		const bool target_dead = target_is_player ? target_player->dead : target_npc->dead;
		// Defense read before the blow lands, so the armour and shields actually on mitigate it.
		const int target_defense =
			target_is_player ? player_defense(*target_player)
			                 : std::max(0, target_npc->defense + status_defense_bonus(target_npc->statuses));

		// a corpse is not a target, and neither is anything standing on another map
		if (target_dead || target_map != session.map_name)
		{
			return;
		}

		// Permission, shared with the client's cursor (relationship.h); this side is the authority.
		const game::attack_permission permission = game::attack_permission_of(
			game::identity_of_player(session.entity),
			target_is_player ? game::identity_of_player(target_player->entity)
			                 : game::identity_of_creature(target_npc->entity),
			m_combat.pvp);
		if (permission == game::attack_permission::forbidden)
		{
			log::debug("attack refused: player {} may not damage target {} (permission gate)", session.entity.id(),
			           request.target_id);
			return;
		}
		// Safe attack mode (spells.md 4.58): 1 protects (the old ctrl_attack inverted), as the cast path reads it.
		if (permission == game::attack_permission::needs_force && request.safe_attack != 0)
		{
			return; // a neutral/friendly target is protected while safe mode is on; the swing is dropped
		}

		// dealing combat ends any open NPC conversation (the keeper stops talking to a brawler)
		end_npc_interaction(session, true);

		// Reach by attack type (no skill-mastery gate yet): a dash lunges one tile from exactly the dash distance
		// then strikes (1999's DEF_OBJECTATTACKMOVE); a critical reaches crit_attack_range; a basic is adjacent.
		int reach = game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(),
		                                     target_entity.tile_x(), target_entity.tile_y());
		if (request.attack_type == attack_type_dash)
		{
			if (reach != dash_distance_tiles)
			{
				return; // a dash is exactly a two-tile lunge; any other distance is not a valid dash
			}
			const int dx = (target_entity.tile_x() > session.entity.tile_x()) -
			               (target_entity.tile_x() < session.entity.tile_x());
			const int dy = (target_entity.tile_y() > session.entity.tile_y()) -
			               (target_entity.tile_y() < session.entity.tile_y());
			const int step_x = session.entity.tile_x() + dx;
			const int step_y = session.entity.tile_y() + dy;
			const game::map_data* map = m_maps.map_of(session.map_name);
			if (map == nullptr || !map->is_passable(step_x, step_y) ||
			    tile_occupied(session.map_name, step_x, step_y, session.entity.id()))
			{
				// Lunge tile blocked: snap back as unspecified, never blocked_*, which would license a re-path.
				hb::shared::net::move_reject snap;
				snap.sequence = 0;
				snap.x = session.entity.tile_x();
				snap.y = session.entity.tile_y();
				snap.direction = session.entity.facing();
				snap.reason = hb::shared::net::move_reject_reason::unspecified;
				session.conn.queue_message(snap.serialize());
				return;
			}
			// the lunge is a real one-tile step, so it records its origin exactly as a walk does (spells.md 4.4b)
			session.step_from_x = session.entity.tile_x();
			session.step_from_y = session.entity.tile_y();
			session.entity.start_move(game::direction_from_delta(dx, dy), false);
			sync_tile(session);
			// Charged to the movement budget like any tile, or a dash chain is a speedhack; logged for the same reason.
			spend_move_budget(session, now, move_floor_of(session));
			log::debug("move ok (dash): object {} -> ({},{})", session.entity.id(), step_x, step_y);
			// Still arriving for the swing's duration, so creatures cannot strike it mid-lunge.
			session.settled_at_seconds = now + static_cast<double>(m_combat.attack_swing_ms) / units::milliseconds_per_second;
			broadcast_move(session);
			reach = hand_melee_reach_tiles; // now adjacent to the target
		}
		else
		{
			const int max_reach = (request.attack_type == attack_type_critical) ? m_combat.crit_attack_range
			                                                                     : hand_melee_reach_tiles;
			if (reach < hand_melee_reach_tiles || reach > max_reach)
			{
				return;
			}
		}

		session.last_attack_seconds = now;
		// The swing ends one full swing after this arrival (the length the client retimes its swing to), and the
		// move hold runs from there (HB-0354). Unslowed, as the client plays it; a dash's client-only impact hold is
		// left out, so the server releases a dash a frame early (lenient by agreement).
		hold_movement_after(session,
		                    now + static_cast<double>(m_combat.attack_swing_ms) / units::milliseconds_per_second);
		// The attacker's output factor (Berserk, spells.md 4.50 item 18), read before the break below, under the
		// statuses on at commit; the swing carries {melee, physical} (spells.md 4.73b).
		const double attacker_output_scale =
			catalog_damage_output_scale(m_spells, session.statuses, game::melee_pass_aspects());
		// The swing is committed (a peace or no-damage swing too), so it breaks a concealment - before the blow,
		// so an enemy is shown the attacker before watching them swing.
		if (break_statuses_on_attack(session.statuses))
		{
			log::debug("statuses: player {} broke a status by attacking target {}", session.entity.id(),
			           request.target_id);
			broadcast_status_effects(session.entity.id(), session.statuses, now);
		}
		// face the target so the swing animation points the right way (recomputed after a possible dash step)
		const game::direction face = game::direction_from_delta(
			target_entity.tile_x() - session.entity.tile_x(), target_entity.tile_y() - session.entity.tile_y());
		session.entity.set_direction(static_cast<std::uint8_t>(face));

		// A peace-stance attack of any type is animation-only (combat_design.md); it still costs the cooldown.
		const bool peace_attack = request.stance == stance_peace;

		// Zone gate: no damage on a no-damage map or when either tile is a no-damage pad; the swing still plays.
		const game::map_data* attack_map = m_maps.map_of(session.map_name);
		const bool zone_blocks =
			!m_maps.damage_allowed(session.map_name) ||
			(attack_map != nullptr &&
			 (attack_map->is_nodamage(session.entity.tile_x(), session.entity.tile_y()) ||
			  attack_map->is_nodamage(target_entity.tile_x(), target_entity.tile_y())));
		const bool no_damage = peace_attack || zone_blocks;

		int damage = 0;
		if (!no_damage)
		{
			// The worn weapon's range replaces the bare-hand range (not additive).
			int dmg_min = m_combat.hand_damage_min;
			int dmg_max = m_combat.hand_damage_max;
			for (const hb::shared::net::inventory_item& worn : session.inventory)
			{
				if (worn.location != location_equipped)
				{
					continue;
				}
				// A broken weapon swings as a bare hand (the rule player_defense states).
				if (worn.max_durability > 0 && worn.current_durability == 0)
				{
					continue;
				}
				const item_definition* weapon_def = m_items.definition_of(static_cast<int>(worn.item_id));
				if (weapon_def != nullptr &&
				    weapon_def->item_type == static_cast<int>(hb::shared::game::item_type::weapon) &&
				    weapon_def->damage_max > 0)
				{
					dmg_min = weapon_def->damage_min;
					dmg_max = weapon_def->damage_max;
					break;
				}
			}
			// Roll, scale by STR (+0% at the base floor to +str_damage_bonus_max at the cap), add the dash/critical
			// bonus. No hit roll yet: that belongs to the skills effort.
			const double str_frac = stat_ramp(session.stats.strength) * m_combat.str_damage_bonus_max;
			int total = static_cast<int>(std::lround(m_roll.range(dmg_min, dmg_max) * (1.0 + str_frac)));
			if (request.attack_type == attack_type_dash)
				total += m_combat.dash_flat_bonus;
			else if (request.attack_type == attack_type_critical)
				total += m_combat.critical_flat_bonus;
			// Berserk scales the raw total, flat bonuses included, before mitigation - a boon, not armour-piercing.
			total = scale_damage_output(total, attacker_output_scale);
			damage = mitigated_damage(total, target_defense);

			// Wear on both sides, outside apply_health_delta: metal met metal, which a spell must not inherit.
			if (target_is_player)
			{
				apply_armor_wear(*target_player);
			}
			apply_weapon_wear(session); // plans/completed/shop-dialog.md phase 2a
		}

		// The motion; apply_health_delta stamps damage and killed from what it applied.
		hb::shared::net::attack_event event;
		event.attacker_id = session.entity.id();
		event.target_id = target_entity.id();
		event.attack_type = request.attack_type;
		// peace basic / no-damage zone: no landed hit -> no damage number
		event.hit = no_damage ? hb::shared::net::attack_hit_missed : hb::shared::net::attack_hit_landed;
		event.stance = request.stance; // which motion played, not whether it harmed

		// The one health path (plans/spells.md sect. 5); a no-damage swing is the same call with a zero delta.
		if (target_is_player)
		{
			apply_health_delta(*target_player, -damage, struck_by(session), &event, now);
		}
		else
		{
			apply_health_delta(*target_npc, -damage, struck_by(session), &event, now);
		}
	}

	double world_runtime::creature_swing_rest_seconds(int attack_delay_ms, int variance_ms, double min_rest_seconds,
	                                                  double speed_scale)
	{
		const double varied_ms = static_cast<double>(attack_delay_ms) - variance_ms;
		return std::max(min_rest_seconds, varied_ms / units::milliseconds_per_second) * speed_scale;
	}

	void world_runtime::begin_creature_swing(npc& subject, const hb::shared::game::entity& victim, double now)
	{
		namespace game = hb::shared::game;

		// Cadence: a slowing status stretches it exactly as it stretches a player's floors.
		const int variance_ms = m_roll.range(0, m_creature_tuning.attack_variance_ms);
		subject.next_attack_time =
			now + creature_swing_rest_seconds(subject.attack_delay_ms, variance_ms,
			                                  m_creature_tuning.attack_min_seconds,
			                                  gates_of(subject.statuses).speed_scale);
		subject.chase_progress_time = std::max(subject.chase_progress_time, now); // a strike attempted is progress
		// face the victim so the swing reads correctly on observers
		const game::direction face = game::direction_from_delta(victim.tile_x() - subject.entity.tile_x(),
		                                                        victim.tile_y() - subject.entity.tile_y());
		subject.entity.set_direction(static_cast<std::uint8_t>(face));
	}

	int world_runtime::scaled_creature_damage(int rolled, double damage_factor)
	{
		return static_cast<int>(std::lround(static_cast<double>(rolled) * damage_factor));
	}

	int world_runtime::roll_creature_damage(const npc& subject)
	{
		return scaled_creature_damage(m_roll.range(subject.damage_min, subject.damage_max),
		                              m_creature_tuning.damage_factor);
	}

	void world_runtime::creature_attack(npc& subject, client_session& target, double now)
	{
		namespace game = hb::shared::game;

		// A target still loading the map is not swung at (HB-0151): no blow, no armour wear; the next decision
		// drops it.
		if (arrival_protected(target, now))
		{
			return;
		}
		// charge the cadence and turn to face: identical whether the victim is a player or another creature
		begin_creature_swing(subject, target.entity, now);

		// The template roll, scaled like every melee site ({melee, physical}), mitigated by the player's defense.
		const int damage = mitigated_damage(
			scale_damage_output(roll_creature_damage(subject),
			                    catalog_damage_output_scale(m_spells, subject.statuses, game::melee_pass_aspects())),
			player_defense(target));
		apply_armor_wear(target); // outside the health path, as in handle_attack

		hb::shared::net::attack_event event;
		event.attacker_id = subject.entity.id();
		event.target_id = target.entity.id();
		event.attack_type = attack_type_basic;
		event.hit = hb::shared::net::attack_hit_landed;
		apply_health_delta(target, -damage, struck_by(subject), &event, now);
	}

	void world_runtime::creature_attack_creature(npc& subject, npc& victim, double now)
	{
		namespace game = hb::shared::game;

		// same attack cadence and facing as a strike against a player (begin_creature_swing)
		begin_creature_swing(subject, victim.entity, now);

		// Mitigated by the victim creature's defense, status bonus included.
		const int damage = mitigated_damage(
			scale_damage_output(roll_creature_damage(subject),
			                    catalog_damage_output_scale(m_spells, subject.statuses, game::melee_pass_aspects())),
			std::max(0, victim.defense + status_defense_bonus(victim.statuses)));

		hb::shared::net::attack_event event;
		event.attacker_id = subject.entity.id();
		event.target_id = victim.entity.id();
		event.attack_type = attack_type_basic;
		event.hit = hb::shared::net::attack_hit_landed;
		apply_health_delta(victim, -damage, struck_by(subject), &event, now); // the victim retaliates in there
	}

	void world_runtime::broadcast_attack(const hb::shared::net::attack_event& event)
	{
		// The union of two streamed sets, not a geometric test, so no observer hears of an attacker it never saw.
		const hb::shared::net::message serialized = event.serialize();
		for (client_session& observer : m_clients)
		{
			if (!observer.entered)
			{
				continue;
			}
			// Participants by identity (not in their own known_ids); attacker 0 reaches the target's observers.
			const std::uint32_t self = observer.entity.id();
			const bool sees = self == event.attacker_id || self == event.target_id ||
			                  known_contains(observer.known_ids, event.attacker_id) ||
			                  known_contains(observer.known_ids, event.target_id);
			if (sees)
			{
				observer.conn.queue_message(serialized);
			}
		}
	}

	void world_runtime::kill_creature(npc& subject, double now)
	{
		// Stop the AI and pose it dying; the corpse stays streamed until reap_dead_creatures retires it.
		// Off the awake list and onto the corpses'; its spawn is one short from now, not from the reaping.
		if (!subject.dead)
		{
			m_activity.mark_dead(subject);
			if (!subject.is_summon())
			{
				--m_alive_per_spawn[subject.spawn_id];
			}
		}
		subject.dead = true;
		sync_tile(subject); // a corpse holds no tile
		subject.dead_since = now;
		subject.target_id = 0;
		subject.leash_pulled = false;
		subject.ignored_target_id = 0;
		subject.ignore_ends_at_home = false;
		subject.evade_logged_ids.clear();
		subject.state = npc::ai_state::wander;
		subject.path.clear();
		subject.path_index = 0;
		subject.moving_streamed = false;
		subject.entity.start_action(hb::shared::game::creature_action::dying);
		// Statuses die with it, except those flagged persists_through_death (spells.md 4.79) - the same shed
		// kill_player makes. Broadcast only when the set changed.
		const auto status_of = [this](int status_effect_id)
		{
			return m_spells.status_of(status_effect_id);
		};
		if (shed_statuses_at_death(subject.statuses, status_of))
		{
			broadcast_status_effects(subject.entity.id(), subject.statuses, now);
		}
		// a dead NPC stops mid-sentence: force-end every conversation held with it
		end_npc_interactions_with(subject.entity.id());
		log::debug("creature {} killed", subject.entity.id());
	}

	std::uint64_t world_runtime::creature_experience_award(const npc& subject, const creature_template& tmpl) const
	{
		// An authored experience_max of 0 grants nothing (bugs/0018): it returns before the floor of 1 below.
		if (tmpl.experience_max == 0)
		{
			return 0;
		}

		// Only hp and defense roll per instance, so difficulty is effective hp, placed in the template's band.
		const auto effective_hp = [softness = m_leveling.creature_defense_softness](double hp, double defense)
		{
			return std::max(1.0, hp) * (1.0 + std::max(0.0, defense) / softness);
		};
		const double ehp = effective_hp(subject.max_hp, subject.defense);
		const double ehp_min = effective_hp(tmpl.hp_min, tmpl.defense_min);
		const double ehp_max = effective_hp(tmpl.hp_max, tmpl.defense_max);

		// Position in [0,1] (a zero-width band is its floor), mapped into the band, scaled; at least 1.
		double position = 0.0;
		if (ehp_max > ehp_min)
			position = std::clamp((ehp - ehp_min) / (ehp_max - ehp_min), 0.0, 1.0);
		const double span = static_cast<double>(std::max(0, tmpl.experience_max - tmpl.experience_min));
		const double base = static_cast<double>(tmpl.experience_min) + position * span;
		const std::int64_t award = std::llround(base * m_leveling.gained_factor);
		return static_cast<std::uint64_t>(std::max<std::int64_t>(1, award));
	}

	void world_runtime::recompute_max_pools(client_session& session)
	{
		session.max_hp = m_combat.max_hp.evaluate(session.stats);
		session.max_mp = m_combat.max_mp.evaluate(session.stats);
		session.max_sp = m_combat.max_sp.evaluate(session.stats);
	}

	void world_runtime::grant_experience(client_session& session, std::uint64_t amount)
	{
		const bool leveled = advance_experience(session, amount);
		// always push the result: the bar moves on every kill, and a level-up also carries the new vital pools.
		send_experience(session);
		// The unspent pool is not on the exp message, so a level-up also pushes the stats.
		if (leveled)
		{
			send_stats_updated(session);
		}
	}

	world_runtime::stat_check world_runtime::check_entry_stats(stat_block& stats, int stat_cap_per,
	                                                           int points_per_level)
	{
		namespace net = hb::shared::net;
		stat_check result;
		result.earned = net::character_creation_points + points_per_level * std::max(0, stats.level - 1);
		const std::array<int*, net::character_stat_count> fields = {&stats.strength, &stats.vitality,
		                                                            &stats.dexterity, &stats.intelligence,
		                                                            &stats.magic,    &stats.spirit,
		                                                            &stats.agility};
		bool over_cap = false;
		bool under_base = false;
		int sum = 0;
		for (const int* field : fields)
		{
			over_cap = over_cap || *field > stat_cap_per;
			under_base = under_base || *field < net::character_stat_base;
			sum += *field;
		}
		result.allocated = sum - stat_base_total;
		const bool over_spent = result.allocated > result.earned;
		const auto note = [&result](bool failed, std::string_view reason)
		{
			if (failed)
			{
				result.reasons += result.reasons.empty() ? std::string(reason) : ", " + std::string(reason);
			}
		};
		note(over_cap, std::format("a stat over the cap {}", stat_cap_per));
		note(under_base, std::format("a stat under the base {}", net::character_stat_base));
		note(over_spent, std::format("{} point(s) spent of {} earned", result.allocated, result.earned));
		if (!result.reasons.empty())
		{
			for (int* field : fields)
			{
				*field = net::character_stat_base;
			}
			result.allocated = 0;
		}
		result.unspent = std::max(0, result.earned - result.allocated);
		return result;
	}

	bool world_runtime::settle_level(client_session& session)
	{
		// Below the cap only: at it, advance_experience drops the experience held into the level.
		if (session.stats.level >= m_levels.max_level())
		{
			return false;
		}
		return advance_experience(session, 0);
	}

	bool world_runtime::advance_experience(client_session& session, std::uint64_t amount)
	{
		const int old_level = session.stats.level;
		int level = session.stats.level;
		std::uint64_t into = session.experience + amount;
		bool leveled = false;

		// Cross every level the total reaches; bracket() is 0 at the cap, which stops the loop.
		for (std::uint64_t need = m_levels.bracket(level); need > 0 && into >= need; need = m_levels.bracket(level))
		{
			into -= need;
			++level;
			leveled = true;
		}
		if (level >= m_levels.max_level())
		{
			level = m_levels.max_level();
			into = 0; // a capped character banks no overflow - the bar sits full with nothing more to earn
		}

		session.stats.level = level;
		session.experience = into;

		if (leveled)
		{
			// New maxes, and a level-up full-heals (as in 1999) unless experience.level_up_full_heal is off; a corpse
			// levelled by a reloaded curve stays a corpse.
			recompute_max_pools(session);
			if (m_leveling.level_up_full_heal && !session.dead)
			{
				session.current_hp = session.max_hp;
				session.current_mp = session.max_mp;
				session.current_sp = session.max_sp;
			}
			m_held.raise(session.stats);
			// grant the level-up stat points for every level actually gained (a multi-level jump grants them all).
			session.unspent_stat_points += (level - old_level) * m_leveling.points_per_level;
			log::info("player {} ({}) reached level {} (hp {} mp {} sp {}, +{} stat points -> {} unspent)",
			          session.entity.id(), session.name, level, session.max_hp, session.max_mp, session.max_sp,
			          (level - old_level) * m_leveling.points_per_level, session.unspent_stat_points);
		}

		return leveled;
	}

	void world_runtime::send_experience(client_session& session)
	{
		hb::shared::net::entity_experience update;
		update.object_id = session.entity.id();
		update.level = static_cast<std::uint16_t>(session.stats.level);
		update.experience = session.experience;
		update.experience_next = m_levels.bracket(session.stats.level);
		update.hp = session.current_hp;
		update.max_hp = session.max_hp;
		update.mp = session.current_mp;
		update.max_mp = session.max_mp;
		update.sp = session.current_sp;
		update.max_sp = session.max_sp;
		session.conn.queue_message(update.serialize());
	}

	void world_runtime::send_stats_updated(client_session& session)
	{
		hb::shared::net::stats_updated update;
		update.stats = to_wire_stats(session.stats);
		update.unspent_stat_points = static_cast<std::uint16_t>(std::max(0, session.unspent_stat_points));
		update.hp = session.current_hp;
		update.max_hp = session.max_hp;
		update.mp = session.current_mp;
		update.max_mp = session.max_mp;
		update.sp = session.current_sp;
		update.max_sp = session.max_sp;
		session.conn.queue_message(update.serialize());
	}

	void world_runtime::handle_allocate_stats(client_session& session,
	                                          const hb::shared::net::allocate_stats_request& request)
	{
		// A dead player cannot allocate (they can do nothing until revived); silently ignore.
		if (session.dead)
		{
			return;
		}
		// The deltas in canonical stat order, bound to the live fields.
		const std::array<int*, hb::shared::net::character_stat_count> targets = {
		    &session.stats.strength, &session.stats.vitality,     &session.stats.dexterity, &session.stats.intelligence,
		    &session.stats.magic,    &session.stats.spirit,       &session.stats.agility};

		// All-or-nothing: a negative delta (respec not enabled), an over-cap stat or an overspend rejects the
		// batch and re-sends the unchanged truth. The unspent pool is what bounds the sum (HB-0312).
		int spent = 0;
		bool valid = true;
		for (std::size_t i = 0; i < hb::shared::net::character_stat_count; ++i)
		{
			const int delta = request.deltas[i];
			if (delta < 0)
			{
				valid = false; // refund/respec not enabled yet
				break;
			}
			if (*targets[i] + delta > m_combat.stat_cap_per)
			{
				valid = false; // would exceed the per-stat cap
				break;
			}
			spent += delta;
		}
		if (!valid || spent > session.unspent_stat_points)
		{
			log::warning("player {} ({}) sent an invalid stat allocation (spent {}, unspent {}) - rejected",
			             session.entity.id(), session.name, spent, session.unspent_stat_points);
			send_stats_updated(session); // re-sync the client to the unchanged authoritative state
			return;
		}
		if (spent == 0)
		{
			return; // an empty batch: nothing to do, and no need to churn the wire
		}

		// Apply, then recompute the maxes; current pools are preserved, not topped up.
		for (std::size_t i = 0; i < hb::shared::net::character_stat_count; ++i)
		{
			*targets[i] += request.deltas[i];
		}
		session.unspent_stat_points -= spent;
		recompute_max_pools(session);
		session.current_hp = std::min(session.current_hp, session.max_hp);
		session.current_mp = std::min(session.current_mp, session.max_mp);
		session.current_sp = std::min(session.current_sp, session.max_sp);

		// persist immediately so a spend survives a crash before the next cadence save, then push the new truth.
		persist_stats(session);
		send_stats_updated(session);
		log::info("player {} ({}) allocated {} stat point(s); {} unspent remain", session.entity.id(), session.name,
		          spent, session.unspent_stat_points);
	}

	void world_runtime::kill_player(client_session& session, double now)
	{
		namespace game = hb::shared::game;
		// Dead where it fell until a revive or a disconnect; the pose goes to dying for later observers.
		session.dead = true;
		sync_tile(session); // a corpse holds no tile
		session.current_hp = 0;
		session.teleport_pending = false; // a pending teleport is void once dead
		session.moving_streamed = false;  // no stop for the last step: the corpse holds the dying pose instead
		// The cast (with its notice, 4.35f) and the statuses end before the broadcast below; only statuses
		// flagged persists_through_death survive (spells.md 4.79). The one place a player's death sheds them.
		cancel_cast(session, hb::shared::net::notice_code::cast_interrupted, now);
		end_object_dialog(session, hb::shared::net::object_dialog_end_reason::player_state, true);
		const auto status_of = [this](int status_effect_id)
		{
			return m_spells.status_of(status_effect_id);
		};
		if (shed_statuses_at_death(session.statuses, status_of))
		{
			broadcast_status_effects(session.entity.id(), session.statuses, now);
		}
		session.entity.start_action(game::entity_action::dying);
		// The criminal counter's only decay, one count per death as in 1999 (see decisions/server-tuning.md);
		// applied before the broadcast so one message carries the death and the count.
		if (m_combat.criminal.decay_on_death && session.entity.is_criminal())
		{
			session.entity.set_criminal_count(session.entity.get_criminal_count() - 1);
			log::info("player {} ({}) died a criminal - count now {}", session.entity.id(), session.name,
			          session.entity.get_criminal_count());
			// Banked now, like the brand: a crash must not reinstate a count already paid for.
			save_player(session);
		}
		// To every observer: the killing blow only reached those who could see the attacker.
		broadcast_status(session);
		log::info("player {} ({}) was killed and awaits revive", session.entity.id(), session.name);
	}

#ifdef DEF_CLAUDE_TESTING
	void world_runtime::handle_debug_kill(client_session& session, const hb::shared::net::debug_kill_request&,
	                                      double now)
	{
		if (session.dead)
		{
			return; // a corpse asking to die again is ignored
		}
		// Debug death on request, through the same health path as a real blow; no attacker, so no swing plays.
		constexpr std::uint32_t attacker_none = 0;
		constexpr std::uint8_t flag_yes = 1; // attack_event's hit flag (killed is stamped by the health path)

		const int damage = session.current_hp; // the blow takes exactly what is left, so the number adds up

		hb::shared::net::attack_event event;
		event.attacker_id = attacker_none;
		event.target_id = session.entity.id();
		event.attack_type = attack_type_basic;
		event.hit = flag_yes;

		// Logged, or a death with nothing nearby is unexplainable.
		log::debug("testing kill honoured for player {} ('{}') on request - no attacker, {} hp removed",
		           session.entity.id(), session.name, damage);
		apply_health_delta(session, -damage, health_source{}, &event, now);
	}
#endif

	map_teleport world_runtime::revive_destination(const client_session& session) const
	{
		namespace game = hb::shared::game;
		// The faction-home town's initial point; a traveler, or an unloaded home map, falls back to the start map.
		std::string home_map(game::starting_map_name);
		switch (session.entity.get_faction())
		{
		case game::faction::aresden: home_map = aresden_home_map; break;
		case game::faction::elvine: home_map = elvine_home_map; break;
		case game::faction::traveler:
		case game::faction::neutral:
		case game::faction::enemy:
		default: break; // traveler (and any non-town faction): the starting map
		}
		if (!m_maps.is_active(home_map))
		{
			home_map = std::string(game::starting_map_name); // unknown/unloaded home: fall back to the start map
		}
		map_teleport home{};
		home.dest_map = home_map;
		home.dest_x = game::position_use_initial_point;
		home.dest_y = game::position_use_initial_point;
		return home;
	}

	void world_runtime::handle_revive(client_session& session, const hb::shared::net::revive_request&, double now)
	{
		if (session.dead)
		{
			revive_player(session, now);
		}
	}

	int world_runtime::revive_hp_of(int max_hp, double fraction)
	{
		// never past the maximum, and never a corpse standing up at 0
		return std::clamp(static_cast<int>(std::floor(static_cast<double>(max_hp) * fraction)), 1, std::max(1, max_hp));
	}

	void world_runtime::revive_player(client_session& session, double now)
	{
		// combat.death.revive_hp_fraction of max hp (full as seeded) and a warp home; dead is cleared first so the
		// re-stream shows a live player, and restored if the warp aborts so Revive can be retried.
		session.current_hp = revive_hp_of(session.max_hp, m_combat.revive_hp_fraction);
		session.dead = false;
		const map_teleport home = revive_destination(session);
		if (!perform_warp(session, home))
		{
			session.dead = true;    // no valid home spawn: remain a corpse, Revive stays available
			sync_tile(session);
			session.current_hp = 0;
			log::error("revive: home spawn for player {} ('{}') did not resolve - staying dead",
			           session.entity.id(), session.name);
			return;
		}
		// A revive resets the movement budget to one floor from now: no free burst, no throttled first step.
		session.move_ready_at_seconds = now + move_floor_of(session);
		session.last_move_seconds = now;
		session.settled_at_seconds = now;
		// A resurrection offer dies with the corpse it was made to, or a second death could accept it. Silent.
		session.resurrect_offer_caster_id = 0;
		session.resurrect_offer_expires_seconds = 0.0;
		session.resurrect_offer_caster_name.clear();

		broadcast_entity_hp(session); // perform_warp does not touch hp
		// Alive again, to every observer: the warp only re-streams those at the destination.
		broadcast_status(session);

		log::info("player {} ({}) revived at the '{}' initial point", session.entity.id(), session.name,
		          home.dest_map);
	}

	void world_runtime::recall_player(client_session& session)
	{
		// Recall (spells.md 4.50 item 6): warp a live player to a random spawn point of their home town.
		map_teleport dest = revive_destination(session); // the faction-home map, initial-point sentinel by default
		const std::vector<spawn_point> points = m_maps.spawn_points_of(dest.dest_map);
		if (!points.empty())
		{
			const int pick = m_roll.range(0, static_cast<int>(points.size()) - 1);
			dest.dest_x = points[static_cast<std::size_t>(pick)].x;
			dest.dest_y = points[static_cast<std::size_t>(pick)].y;
		}
		if (!perform_warp(session, dest))
		{
			log::error("recall: town spawn for player {} ('{}') did not resolve on '{}'", session.entity.id(),
			           session.name, dest.dest_map);
			return;
		}
		log::info("player {} ({}) recalled to a '{}' spawn ({},{})", session.entity.id(), session.name,
		          dest.dest_map, dest.dest_x, dest.dest_y);
	}

	// --- SUMMON CREATURE (#31; .claude/design/plans/spells.md 4.50 item 7) ---

	int world_runtime::live_summon_count(std::int64_t caster_character_id) const
	{
		// A corpse does not count (as for a spawn's cap); id 0 is the "not a summon" sentinel and owns nothing.
		if (caster_character_id == 0)
		{
			return 0;
		}
		const std::vector<std::uint32_t>& summons = m_activity.summons();
		return static_cast<int>(std::count_if(summons.begin(), summons.end(),
		                                      [this, caster_character_id](std::uint32_t id)
		                                      {
			                                      const npc* subject = find_npc(id);
			                                      return subject != nullptr && !subject->dead &&
			                                             subject->summoner_character_id == caster_character_id;
		                                      }));
	}

	world_runtime::client_session* world_runtime::find_session_by_character(std::int64_t character_id)
	{
		if (character_id == 0)
		{
			return nullptr; // 0 is the "no character" sentinel, and it matches nobody (ground_field's reading)
		}
		for (client_session& client : m_clients)
		{
			if (client.entered && client.character_id == character_id)
			{
				return &client;
			}
		}
		return nullptr;
	}

	// --- THE THREE PET RULES, PURE (user, 2026-09-08) ---

	world_runtime::follow_intent world_runtime::summon_follow_intent(bool owner_present, int gap_to_owner,
	                                                                 int follow_distance)
	{
		if (!owner_present)
		{
			// No owner on this map, before any distance; reversible, since the link is a character id.
			return follow_intent::orphaned;
		}
		// At the heel distance is close enough (see decisions/server-tuning.md, summon_follow_distance_tiles).
		return gap_to_owner <= follow_distance ? follow_intent::hold : follow_intent::close;
	}

	std::size_t world_runtime::follow_path_keep(std::size_t path_length, int follow_distance)
	{
		// Drop the tail: the path ends on the owner's occupied tile. A negative distance never extends it.
		const std::size_t drop = static_cast<std::size_t>(std::max(0, follow_distance));
		return path_length > drop ? path_length - drop : 0;
	}

	void world_runtime::take_target(npc& subject, std::uint32_t target_id)
	{
		subject.target_id = target_id;
		subject.chase_contact = {subject.entity.tile_x(), subject.entity.tile_y()};
		subject.state = npc::ai_state::chase;
		subject.path.clear();
		subject.path_index = 0;
		subject.chase_planned = false;
		subject.leash_pulled = false;
		subject.evade_logged_ids.clear();
		subject.post = npc::post_stand::none; // it leaves for the target; return_to_post starts over afterwards
		subject.chase_best_gap = npc::chase_gap_unmeasured; // the give-up clock starts at its first decision
		subject.chase_progress_time = 0.0;
		subject.chase_path_reaches = true; // no search has said otherwise yet
	}

	bool world_runtime::terrain_offers_path(const npc& subject)
	{
		return subject.chase_path_reaches;
	}

	bool world_runtime::path_reaches(const std::vector<hb::shared::game::tile_coord>& path,
	                                 hb::shared::game::tile_coord goal)
	{
		return !path.empty() && path.back() == goal;
	}

	void world_runtime::judge_chase_progress(npc& subject, int gap, bool rooted, double now)
	{
		const bool judged_before = subject.chase_best_gap != npc::chase_gap_unmeasured;
		if (rooted && judged_before)
		{
			subject.chase_progress_time += now - subject.chase_judged_time; // paused, not started over
		}
		subject.chase_judged_time = now;
		const bool nearer = gap < subject.chase_best_gap;
		subject.chase_best_gap = std::min(subject.chase_best_gap, gap);
		// In reach it is waiting on its own swing, and with a path it is waiting on the bodies in its way:
		// neither is being stuck (user, 2026-10-01).
		if (nearer || gap <= subject.attack_radius || terrain_offers_path(subject))
		{
			subject.chase_progress_time = std::max(subject.chase_progress_time, now);
		}
	}

	bool world_runtime::target_ignored(const npc& subject, std::uint32_t target_id, double now)
	{
		return target_id != 0 && subject.ignored_target_id == target_id && now < subject.ignored_target_until;
	}

	void world_runtime::end_ignore_at_home(npc& subject)
	{
		if (!subject.ignore_ends_at_home || !leash_return_done(subject))
		{
			return;
		}
		subject.ignore_ends_at_home = false;
		if (subject.ignored_target_id != 0)
		{
			log::debug("npc {} is home at {},{} - no longer passing over target {}", subject.entity.id(),
			           subject.entity.tile_x(), subject.entity.tile_y(), subject.ignored_target_id);
		}
		subject.ignored_target_id = 0;
	}

	bool world_runtime::chase_stalled(const npc& subject, double now, double give_up_seconds)
	{
		return subject.chase_best_gap != npc::chase_gap_unmeasured &&
		       now - subject.chase_progress_time >= give_up_seconds;
	}

	bool world_runtime::drop_pulls_leash(chase_drop_reason drop, const npc& subject, bool leashed_to_owner)
	{
		if (leashed_to_owner)
		{
			return false;
		}
		const bool sends_home = drop == chase_drop_reason::leashed || drop == chase_drop_reason::strayed ||
		                        drop == chase_drop_reason::gave_up;
		return sends_home && !leash_return_done(subject);
	}

	bool world_runtime::may_acquire(const npc& subject)
	{
		return !subject.leash_pulled;
	}

	bool world_runtime::leash_return_done(const npc& subject)
	{
		// Beside a post another body holds is back (user, 2026-10-01, HB-0274).
		if (subject.wander_radius <= 0 && subject.post == npc::post_stand::beside)
		{
			return true;
		}
		const int from_spawn = hb::shared::game::chebyshev_distance(subject.entity.tile_x(), subject.entity.tile_y(),
		                                                            subject.spawn_x, subject.spawn_y);
		return from_spawn <= std::max(0, subject.wander_radius);
	}

	bool world_runtime::within_spawn_leash(const npc& subject, std::optional<hb::shared::game::tile_coord> striker)
	{
		if (!striker.has_value())
		{
			return false;
		}
		if (subject.leash_radius == creature_template::chase_unlimited)
		{
			return true;
		}
		return hb::shared::game::chebyshev_distance(striker->x, striker->y, subject.spawn_x, subject.spawn_y) <=
		       subject.leash_radius;
	}

	bool world_runtime::strike_evaded(npc& victim, std::uint32_t source_id)
	{
		if (!victim.leash_pulled)
		{
			return false;
		}
		// Where the striker stands, when it stands anywhere on this map.
		std::optional<hb::shared::game::tile_coord> striker;
		if (const client_session* player = find_session(source_id);
		    player != nullptr && player->entered && player->map_id == victim.map_id)
		{
			striker = hb::shared::game::tile_coord{player->entity.tile_x(), player->entity.tile_y()};
		}
		else if (const npc* creature = find_npc(source_id); creature != nullptr && creature->map_id == victim.map_id)
		{
			striker = hb::shared::game::tile_coord{creature->entity.tile_x(), creature->entity.tile_y()};
		}
		if (within_spawn_leash(victim, striker))
		{
			return false;
		}
		// Once per striker per return: a field or a poison would repeat it every tick.
		if (std::ranges::find(victim.evade_logged_ids, source_id) == victim.evade_logged_ids.end())
		{
			victim.evade_logged_ids.push_back(source_id);
			log::debug("npc {} evades {}: outside the leash of its spawn {},{} (leash {}) while it heads back",
			           victim.entity.id(), source_id, victim.spawn_x, victim.spawn_y, victim.leash_radius);
		}
		return true;
	}

	world_runtime::leash_verdict world_runtime::judge_leash(hb::shared::game::tile_coord anchor, int leash_tiles,
	                                                        hb::shared::game::tile_coord here,
	                                                        hb::shared::game::tile_coord target,
	                                                        leash_measure measure)
	{
		namespace game = hb::shared::game;
		leash_verdict verdict;
		if (leash_tiles == creature_template::chase_unlimited)
		{
			return verdict; // no leash: neither the target nor the creature is ever past it
		}
		// The creature's own travel, always; where the target stands only for a pet's leash to its summoner.
		verdict.target_beyond = measure == leash_measure::creature_and_target &&
		                        game::chebyshev_distance(target.x, target.y, anchor.x, anchor.y) > leash_tiles;
		verdict.we_strayed = game::chebyshev_distance(here.x, here.y, anchor.x, anchor.y) > leash_tiles;
		return verdict;
	}

	world_runtime::chase_leash world_runtime::leash_of(const npc& subject, const client_session* present_owner) const
	{
		if (subject.is_summon() && present_owner != nullptr)
		{
			// A pet's anchor is a person.
			return {{present_owner->entity.tile_x(), present_owner->entity.tile_y()},
			        m_combat.spells.summon_leash_tiles, leash_measure::creature_and_target, true};
		}
		return {subject.chase_contact, subject.leash_radius, leash_measure::creature, false};
	}

	bool world_runtime::chase_replan_due(const npc& subject, hb::shared::game::tile_coord here,
	                                     hb::shared::game::tile_coord target)
	{
		if (!subject.chase_planned || subject.chase_planned_target_id != subject.target_id ||
		    subject.chase_planned_target != target)
		{
			return true;
		}
		// The map does not change, so a search from the tile the last one started on finds the same nothing.
		const bool ran_out = subject.path_index >= subject.path.size();
		return ran_out && subject.chase_planned_from != here;
	}

	world_runtime::chase_drop_reason world_runtime::resolve_chase_drop(bool target_ok, bool target_concealed,
	                                                                   bool target_leashed, bool we_strayed,
	                                                                   bool stalled)
	{
		// Gone first: every other reason describes a target that is still there.
		if (!target_ok)
		{
			return chase_drop_reason::target_lost;
		}
		// Concealment before the leashes: it is the one the target chose (spells.md 4.67).
		if (target_concealed)
		{
			return chase_drop_reason::concealed;
		}
		if (target_leashed)
		{
			return chase_drop_reason::leashed;
		}
		if (we_strayed)
		{
			return chase_drop_reason::strayed;
		}
		// Last: every reason above explains the drop better than the clock does.
		if (stalled)
		{
			return chase_drop_reason::gave_up;
		}
		return chase_drop_reason::keep;
	}

	std::string_view world_runtime::chase_drop_reason_name(chase_drop_reason reason)
	{
		switch (reason)
		{
		case chase_drop_reason::keep:
			return "keep";
		case chase_drop_reason::target_lost:
			return "gone";
		case chase_drop_reason::concealed:
			return "concealed";
		case chase_drop_reason::leashed:
			return "leashed";
		case chase_drop_reason::strayed:
			return "strayed";
		case chase_drop_reason::gave_up:
			return "gave_up";
		}
		return "unknown";
	}

	world_runtime::inherit_verdict world_runtime::summon_inherit_verdict(std::int64_t summon_owner_character,
	                                                                     std::int64_t engager_character,
	                                                                     std::uint32_t target_id,
	                                                                     std::uint32_t engager_object_id,
	                                                                     std::int64_t target_owner_character,
	                                                                     bool defensive, bool defends_enabled,
	                                                                     double now, double next_inherit_time)
	{
		// Whose summon, by character (survives a relog); 0 on either side matches nobody.
		if (summon_owner_character == 0 || engager_character == 0 ||
		    summon_owner_character != engager_character)
		{
			return inherit_verdict::not_my_summoner;
		}
		// Never the own summoner (reachable: their own fire field reports them as source and victim).
		if (target_id == engager_object_id)
		{
			return inherit_verdict::owner_is_target;
		}
		// Never a littermate caught in the owner's splash.
		if (target_owner_character != 0 && target_owner_character == summon_owner_character)
		{
			return inherit_verdict::sibling_is_target;
		}
		// The defensive half's switch, before the floor so off consumes no retarget window.
		if (defensive && !defends_enabled)
		{
			return inherit_verdict::defense_disabled;
		}
		// The retarget floor (see decisions/server-tuning.md, summon_retarget_delay_ms).
		if (now < next_inherit_time)
		{
			return inherit_verdict::too_soon;
		}
		return inherit_verdict::accept;
	}

	void world_runtime::summons_engage(const client_session& owner, std::uint32_t target_id, bool defensive,
	                                   double now)
	{
		namespace game = hb::shared::game;

		if (owner.character_id == 0 || target_id == 0)
		{
			return; // nothing to own the summons, or nothing for them to be set on
		}
		// The free test first: this runs off the hot damage funnel, and a cap of 0 means no summon can exist.
		if (m_combat.spells.summon_max_per_caster <= 0)
		{
			return;
		}
		// The target, resolved once for every candidate; target_owner_character is non-zero only for a summon.
		std::int64_t target_owner_character = 0;
		std::string target_map;
		bool target_alive = false;
		game::combatant_identity foe{};
		if (const client_session* victim_player = find_session(target_id); victim_player != nullptr)
		{
			target_alive = !victim_player->dead;
			target_map = victim_player->map_name;
			foe = game::identity_of_player(victim_player->entity);
		}
		else if (const npc* victim_npc = find_npc(target_id); victim_npc != nullptr)
		{
			target_alive = !victim_npc->dead;
			target_map = victim_npc->map_name;
			target_owner_character = victim_npc->summoner_character_id;
			foe = game::identity_of_creature(victim_npc->entity);
		}
		if (!target_alive)
		{
			return; // a corpse is not something to be set on (and an id that resolved to nothing is not either)
		}
		const double floor_seconds =
			static_cast<double>(m_combat.spells.summon_retarget_delay_ms) / units::milliseconds_per_second;
		for (const std::uint32_t summon_id : m_activity.summons())
		{
			npc* listed = find_npc(summon_id);
			if (listed == nullptr || listed->dead)
			{
				continue;
			}
			npc& summon = *listed;
			const inherit_verdict verdict = summon_inherit_verdict(
				summon.summoner_character_id, owner.character_id, target_id, owner.entity.id(),
				target_owner_character, defensive, m_combat.spells.summon_defends_summoner, now,
				summon.next_inherit_time);
			if (verdict != inherit_verdict::accept)
			{
				continue;
			}
			// Same map as the target (not the owner), or it paths into a wall until it expires.
			if (summon.map_name != target_map)
			{
				continue;
			}
			// Already on it: no floor refresh, since the floor bounds changes, not confirmations.
			if (summon.target_id == target_id)
			{
				continue;
			}
			// The summon's own permission decides; only forbidden refuses, since the owner's attack already
			// supplied the force a needs_force target asks for.
			const game::combatant_identity self = game::identity_of_creature(summon.entity);
			if (game::attack_permission_of(self, foe, m_combat.pvp) == game::attack_permission::forbidden)
			{
				continue;
			}
			take_target(summon, target_id);
			summon.next_decision_time = now; // plan toward it on this tick, not on the next half-second
			summon.next_inherit_time = now + floor_seconds;
			log::debug("summon {} inherited target {} from character {} ({})", summon.entity.id(), target_id,
			           owner.character_id, defensive ? "defending" : "attacking");
		}
	}

	void world_runtime::nudge_summon_aside(const client_session& owner, int x, int y, double now)
	{
		namespace game = hb::shared::game;

		if (owner.character_id == 0)
		{
			return;
		}
		const game::map_data* map = m_maps.map_of(owner.map_name);
		if (map == nullptr)
		{
			return;
		}
		for (const std::uint32_t summon_id : m_activity.summons())
		{
			npc* listed = find_npc(summon_id);
			if (listed == nullptr)
			{
				continue;
			}
			npc& summon = *listed;
			if (summon.dead || summon.summoner_character_id != owner.character_id ||
			    summon.map_name != owner.map_name || summon.entity.tile_x() != x || summon.entity.tile_y() != y)
			{
				continue;
			}
			// The free neighbour furthest from the owner, so a corridor clears away from their walk.
			int best_x = 0;
			int best_y = 0;
			int best_gain = 0;
			const int here_gap = game::chebyshev_distance(x, y, owner.entity.tile_x(), owner.entity.tile_y());
			for (int dy = -1; dy <= 1; ++dy)
			{
				for (int dx = -1; dx <= 1; ++dx)
				{
					if (dx == 0 && dy == 0)
					{
						continue;
					}
					const int step_x = x + dx;
					const int step_y = y + dy;
					if (!map->is_passable(step_x, step_y) ||
					    tile_occupied(owner.map_name, step_x, step_y, summon.entity.id()))
					{
						continue;
					}
					const int gain = game::chebyshev_distance(step_x, step_y, owner.entity.tile_x(),
					                                          owner.entity.tile_y()) -
					                 here_gap;
					if (best_gain == 0 || gain > best_gain)
					{
						best_gain = gain == 0 ? 1 : gain; // any free tile beats standing in the doorway
						best_x = step_x;
						best_y = step_y;
					}
				}
			}
			if (best_gain == 0)
			{
				continue; // boxed in: nothing this can do, and the owner's reject stands as it always did
			}
			// A one-tile path taken now; the decision clock waits one interval so decide_npc does not clear it.
			summon.path.assign(1, game::tile_coord{best_x, best_y});
			summon.path_index = 0;
			summon.next_step_time = now;
			summon.next_decision_time = std::max(summon.next_decision_time, now + npc_decision_interval_seconds);
			log::debug("summon {} yielded tile ({},{}) to its summoner (character {}) -> ({},{})",
			           summon.entity.id(), x, y, owner.character_id, best_x, best_y);
		}
	}

	bool world_runtime::find_free_tile_near(int origin_x, int origin_y, int radius,
	                                        const std::function<bool(int, int)>& is_free, int& out_x,
	                                        int& out_y)
	{
		// Ring by ring, nearest first, from ring 1: the origin is the tile being avoided.
		for (int ring = 1; ring <= radius; ++ring)
		{
			// The ring's perimeter only, which keeps the nearest-first order.
			for (int dy = -ring; dy <= ring; ++dy)
			{
				for (int dx = -ring; dx <= ring; ++dx)
				{
					if (std::max(std::abs(dx), std::abs(dy)) != ring)
					{
						continue; // an inner tile: a previous ring already asked about it
					}
					const int candidate_x = origin_x + dx;
					const int candidate_y = origin_y + dy;
					if (is_free(candidate_x, candidate_y))
					{
						out_x = candidate_x;
						out_y = candidate_y;
						return true;
					}
				}
			}
		}
		return false;
	}

	bool world_runtime::resolve_landing_tile(int x, int y, int radius,
	                                         const std::function<bool(int, int)>& is_free, int& out_x,
	                                         int& out_y)
	{
		// Every player placement: here if free, else the nearest free tile within radius. A full refusal walks
		// 3,720 tiles at radius 30, once per placement, never per tick.
		if (is_free(x, y))
		{
			out_x = x;
			out_y = y;
			return true;
		}
		return find_free_tile_near(x, y, radius, is_free, out_x, out_y);
	}

	bool world_runtime::summon_placement_blocked(const client_session& caster,
	                                             const spell_definition& spell) const
	{
		namespace game = hb::shared::game;

		// Only a spell that summons is judged, found by walking its outcomes (the authority, as for the ward gate).
		const bool summons = std::any_of(spell.outcomes.begin(), spell.outcomes.end(),
		                                 [](const spell_outcome_def& outcome)
		                                 {
			                                 return static_cast<game::outcome_kind>(outcome.kind) ==
			                                        game::outcome_kind::summon;
		                                 });
		if (!summons)
		{
			return false;
		}
		const game::map_data* map = m_maps.map_of(caster.map_name);
		if (map == nullptr)
		{
			return false; // no map to search: leave the refusal to the resolver, which says so in its note
		}
		int placed_x = 0;
		int placed_y = 0;
		return !find_free_tile_near(
			caster.entity.tile_x(), caster.entity.tile_y(), m_combat.spells.summon_placement_radius_tiles,
			[this, map, &caster](int x, int y)
			{ return map->is_passable(x, y) && !tile_occupied(caster.map_name, x, y, 0); },
			placed_x, placed_y);
	}

	npc* world_runtime::summon_creature(const client_session& caster, const spell_outcome_def& outcome,
	                                    const std::string& map_name, double now, std::string& note)
	{
		namespace game = hb::shared::game;

		// `outcome` is already the roll group's winner (spells.md 4.50 item 7). The skill filter is not built
		// (no skill system yet; PM instruction).
		const creature_template* tmpl = m_creatures.template_of(outcome.creature_id);
		if (tmpl == nullptr)
		{
			note = std::format("skip - creature {} is not in the catalog", outcome.creature_id);
			return nullptr;
		}
		const int summon_cap = m_combat.spells.summon_max_per_caster;
		const int alive = live_summon_count(caster.character_id);
		if (alive >= summon_cap)
		{
			// The cap bounds the world and is a balance dial (see decisions/server-tuning.md, summon_max_per_caster).
			note = std::format("skip - caster already holds {} summon(s), cap {}", alive, summon_cap);
			return nullptr;
		}
		const game::map_data* map = m_maps.map_of(map_name);
		if (map == nullptr)
		{
			note = std::format("skip - '{}' is not a loaded map", map_name);
			return nullptr;
		}
		// Placed on a free tile near the summoner, never the aim tile (user, 2026-09-08): passable (not merely
		// walkable - no lake) and unoccupied by any body, the summoner included (see decisions/server-tuning.md).
		int x = 0;
		int y = 0;
		if (!find_free_tile_near(caster.entity.tile_x(), caster.entity.tile_y(),
		                         m_combat.spells.summon_placement_radius_tiles,
		                         [this, map, &map_name](int tile_x, int tile_y)
		                         { return map->is_passable(tile_x, tile_y) &&
		                                  !tile_occupied(map_name, tile_x, tile_y, 0); },
		                         x, y))
		{
			// Boxed in: the release gate refuses this, but a tile can fill during the wind-up, so a note, not a notice.
			note = std::format("skip - no free tile within {} of the summoner at ({},{})",
			                   m_combat.spells.summon_placement_radius_tiles, caster.entity.tile_x(),
			                   caster.entity.tile_y());
			return nullptr;
		}

		// A synthetic spawn def, built by the normal creature path; id 0 belongs to no spawn cap.
		creature_spawn_def conjured;
		conjured.id = 0;
		conjured.creature_id = tmpl->id;
		conjured.map_name = map_name;
		conjured.facing = creature_spawn_def::spawn_facing_random;
		npc instance = roll_creature(conjured, *tmpl, x, y);
		// The caster's faction (1999, Game.cpp:19271), or it would attack its summoner; ownership is separate.
		instance.entity.set_faction(caster.entity.get_faction());
		// Owned by character id, never object id, so a relog keeps the pet and its cap (user, 2026-09-08).
		instance.summoner_character_id = caster.character_id;
		// It heels from arrival; decide_npc re-derives the state every tick.
		instance.state = npc::ai_state::follow;
		// duration_ms 0 means the default lifetime, never forever (see decisions/server-tuning.md).
		const int lifetime_ms = outcome.duration_ms > 0 ? outcome.duration_ms
		                                                : m_combat.spells.summon_default_lifetime_ms;
		const double lifetime = static_cast<double>(lifetime_ms) / units::milliseconds_per_second;
		instance.expires_at_seconds = now + lifetime;
		// Never persisted, or every reboot would restore it (see decisions/server-tuning.md, summoner_character_id).
		npc* placed = &add_npc(std::move(instance), now);
		// The note records where it actually landed.
		note = std::format("'{}' guid {} at ({},{}) for {:.0f}s ({} of {} alive)", placed->internal_name,
		                   placed->entity.id(), x, y, lifetime, alive + 1, summon_cap);
		return placed;
	}

	// --- RESURRECTION (#94; .claude/design/plans/spells.md 4.50 item 8) ---

	bool world_runtime::may_resurrect(std::uint32_t caster_id, const std::string& caster_map,
	                                  std::uint32_t target_id, const std::string& target_map, bool target_dead,
	                                  bool target_entered)
	{
		// Entered, dead, not self, same map - and deliberately no faction term: the target is asked, not forced.
		return target_entered && target_dead && target_id != caster_id && target_id != 0 && caster_id != 0 &&
		       caster_map == target_map;
	}

	void world_runtime::offer_resurrection(client_session& target, const client_session& caster, double now)
	{
		// A second offer replaces the first, or one cast could lock a body against every other caster.
		const bool replaced = target.resurrect_offer_caster_id != 0 &&
		                      now < target.resurrect_offer_expires_seconds;
		const int offer_ms = m_combat.spells.resurrect_offer_ms;
		const double offer_seconds = static_cast<double>(offer_ms) / units::milliseconds_per_second;
		target.resurrect_offer_caster_id = caster.entity.id();
		target.resurrect_offer_caster_name = caster.name;
		target.resurrect_offer_expires_seconds = now + offer_seconds;

		// The prompt goes to the dead player only (user: a request, not a forced revive; 1999's own flow); the
		// caster is told nothing, and the name rides raw.
		hb::shared::net::resurrect_offer prompt;
		prompt.caster_id = caster.entity.id();
		prompt.caster_name = caster.name;
		prompt.expires_ms = static_cast<std::uint32_t>(offer_ms);
		target.conn.queue_message(prompt.serialize());

		log::info("resurrect: player {} ('{}') offers to raise player {} ('{}') at '{}' ({},{}) - {:.0f}s to "
		          "answer{}",
		          caster.entity.id(), caster.name, target.entity.id(), target.name, target.map_name,
		          target.entity.tile_x(), target.entity.tile_y(), offer_seconds,
		          replaced ? " (replaces a standing offer)" : "");
	}

	void world_runtime::handle_resurrect_answer(client_session& target,
	                                            const hb::shared::net::resurrect_answer& answer, double now)
	{
		// The offer is checked before the answer is read, so a forged "no" cannot probe for one (silent drop).
		if (target.resurrect_offer_caster_id == 0)
		{
			log::debug("resurrect answer dropped: player {} answered with no standing offer", target.entity.id());
			return;
		}
		if (answer.accept != 0)
		{
			// accept_resurrection re-validates everything: any of it can lapse between prompt and click.
			accept_resurrection(target, now);
			return;
		}
		// A refusal clears the offer, so the next caster may offer at once.
		log::info("resurrect: player {} ('{}') declined player {}'s resurrection", target.entity.id(),
		          target.name, target.resurrect_offer_caster_id);
		target.resurrect_offer_caster_id = 0;
		target.resurrect_offer_expires_seconds = 0.0;
		target.resurrect_offer_caster_name.clear();
	}

	bool world_runtime::accept_resurrection(client_session& target, double now)
	{
		// The offer is re-validated, never trusted: a stale or forged reply is dropped silently (1999 disconnected).
		if (target.resurrect_offer_caster_id == 0)
		{
			log::debug("resurrect accept dropped: player {} has no standing offer", target.entity.id());
			return false;
		}
		if (now >= target.resurrect_offer_expires_seconds)
		{
			log::debug("resurrect accept dropped: player {} answered a lapsed offer", target.entity.id());
			target.resurrect_offer_caster_id = 0;
			return false;
		}
		if (!target.dead)
		{
			// Revived by their own hand while the prompt was up: not a hack, the offer just lapses.
			log::debug("resurrect accept ignored: player {} is already alive", target.entity.id());
			target.resurrect_offer_caster_id = 0;
			return false;
		}
		const std::uint32_t by = target.resurrect_offer_caster_id;
		const std::string by_name = target.resurrect_offer_caster_name;
		target.resurrect_offer_caster_id = 0;
		target.resurrect_offer_expires_seconds = 0.0;
		target.resurrect_offer_caster_name.clear();
		// The offer is spent either way; if no tile is free the body stays down and Revive remains.
		if (!revive_player_in_place(target, now))
		{
			log::info("resurrect: player {} ('{}') accepted player {} ('{}')'s resurrection but could not "
			          "stand up - no free tile near '{}' ({},{})",
			          target.entity.id(), target.name, by, by_name, target.map_name, target.entity.tile_x(),
			          target.entity.tile_y());
			return false;
		}
		log::info("resurrect: player {} ('{}') accepted player {} ('{}')'s resurrection and stood up at '{}' "
		          "({},{}) with {}/{} hp",
		          target.entity.id(), target.name, by, by_name, target.map_name, target.entity.tile_x(),
		          target.entity.tile_y(), target.current_hp, target.max_hp);
		return true;
	}

	bool world_runtime::revive_player_in_place(client_session& session, double now)
	{
		// Revive where they fell (user), no warp. Half hp by default (see decisions/server-tuning.md,
		// resurrect_hp_fraction); occupancy is checked now, since a corpse does not hold its tile.
		const int death_x = session.entity.tile_x();
		const int death_y = session.entity.tile_y();
		const hb::shared::game::map_data* map = m_maps.map_of(session.map_name);
		int stand_x = death_x;
		int stand_y = death_y;
		const bool landed =
			map != nullptr &&
			resolve_landing_tile(
				death_x, death_y, tile_recovery_radius_tiles,
				[this, map, &session](int x, int y)
				{ return map->is_passable(x, y) && !tile_occupied(session.map_name, x, y, session.entity.id()); },
				stand_x, stand_y);
		if (!landed)
		{
			log::warning("resurrect in place refused: no free tile within {} of the death tile ({},{}) on "
			             "'{}' for player {} ('{}') - staying dead",
			             tile_recovery_radius_tiles, death_x, death_y, session.map_name, session.entity.id(),
			             session.name);
			return false;
		}

		// Floored, as the old integer division was.
		session.current_hp = std::max(
			1, static_cast<int>(std::floor(static_cast<double>(session.max_hp) *
			                               m_combat.spells.resurrect_hp_fraction)));
		session.dead = false;
		sync_tile(session);
		// Alive again where they fell: what a corpse let sleep wakes.
		wake_creatures_near(session, now);
		// The same movement-budget reset revive_player does.
		session.move_ready_at_seconds = now + move_floor_of(session);
		session.last_move_seconds = now;
		session.settled_at_seconds = now;
		if (stand_x != death_x || stand_y != death_y)
		{
			// The death tile was taken: perform_warp repositions and tells the owning client (a same-map warp).
			map_teleport nudge{};
			nudge.dest_map = session.map_name;
			nudge.dest_x = stand_x;
			nudge.dest_y = stand_y;
			if (!perform_warp(session, nudge))
			{
				// Unreachable after a fresh check on a single-threaded tick; undone like revive_player's guard.
				session.dead = true;
				sync_tile(session);
				session.current_hp = 0;
				log::error("resurrect in place: nudge to ({},{}) on '{}' failed unexpectedly for player {} "
				           "('{}') - staying dead",
				           stand_x, stand_y, session.map_name, session.entity.id(), session.name);
				return false;
			}
			log::info("resurrect in place: death tile ({},{}) on '{}' was occupied - player {} ('{}') stood "
			          "up at ({},{}) instead",
			          death_x, death_y, session.map_name, session.entity.id(), session.name, stand_x, stand_y);
		}
		else
		{
			session.entity.start_rest();
		}
		// The two broadcasts revive_player sends, for its reasons.
		broadcast_entity_hp(session);
		broadcast_status(session);
		return true;
	}

	void world_runtime::expire_resurrect_offers(double now)
	{
		for (client_session& session : m_clients)
		{
			if (session.resurrect_offer_caster_id == 0 || now < session.resurrect_offer_expires_seconds)
			{
				continue;
			}
			// Silent to both sides: the body not standing up is the whole of the information.
			log::debug("resurrect: player {}'s offer from player {} lapsed unanswered", session.entity.id(),
			           session.resurrect_offer_caster_id);
			session.resurrect_offer_caster_id = 0;
			session.resurrect_offer_expires_seconds = 0.0;
			session.resurrect_offer_caster_name.clear();
		}
	}

	// --- SCAN (#67; .claude/design/plans/spells.md 4.60) ---

	void world_runtime::send_scan_result(client_session& caster, std::uint32_t target_id,
	                                     const std::string& target_name, int hp, int max_hp, int mp,
	                                     int max_mp)
	{
		// A snapshot to the caster alone (spells.md 4.60) on its own message: action_notice has no payload and
		// chat text would be server-composed. The values ride and the client localizes; the name rides raw.
		hb::shared::net::spell_scan_result result;
		result.target_id = target_id;
		result.target_name = target_name;
		result.hp = hp;
		result.max_hp = max_hp;
		result.mp = mp;
		result.max_mp = max_mp;
		caster.conn.queue_message(result.serialize());

		log::info("scan: player {} ('{}') scanned entity {} ('{}') - hp {}/{}, mp {}/{}", caster.entity.id(),
		          caster.name, target_id, target_name, hp, max_hp, mp, max_mp);
	}

	void world_runtime::reap_dead_creatures(double now)
	{
		// A timed cleanup on its own clock, whoever is awake: finished corpses, and summons past their lifetime
		// (an expiry is not a kill - no experience, no loot - so it shares only the retirement).
		m_reap_ids.clear();
		for (const std::uint32_t id : m_activity.corpses())
		{
			const npc* corpse = find_npc(id);
			if (corpse != nullptr && now - corpse->dead_since >= m_combat.corpse_linger_seconds)
			{
				m_reap_ids.push_back(id);
			}
		}
		for (const std::uint32_t id : m_activity.summons())
		{
			const npc* summon = find_npc(id);
			if (summon != nullptr && !summon->dead && summon->expires_at_seconds > 0.0 &&
			    now >= summon->expires_at_seconds)
			{
				log::debug("summon: creature {} ('{}') conjured by character {} expired and vanished", id,
				           summon->internal_name, summon->summoner_character_id);
				m_reap_ids.push_back(id);
			}
		}
		for (const std::uint32_t id : m_reap_ids)
		{
			const npc* retiring = find_npc(id);
			if (retiring == nullptr)
			{
				continue;
			}
			// Retire it: vanish for every observer, drop the persisted row, erase; the spawn slot frees.
			hb::shared::net::entity_vanished message;
			message.object_id = id;
			const hb::shared::net::message serialized = message.serialize();
			for (client_session& observer : m_clients)
			{
				if (observer.entered && known_contains(observer.known_ids, id))
				{
					observer.conn.queue_message(serialized);
					std::erase(observer.known_ids, id);
				}
			}
			// A summon was never persisted, so there is no row to remove.
			if (!retiring->is_summon())
			{
				m_persistence.enqueue(single_statement_unit(
					unit_creature_reap, write_op{write_kind::remove, hb::shared::db::schema_kind::gamedata,
					                             std::string(spawned_creatures_table), {}, {{"guid", static_cast<std::int64_t>(id)}}}));
			}
			remove_npc(id);
		}
	}

	// --- spells (.claude/design/plans/spells.md) ---

	world_runtime::status_gates world_runtime::gates_of(const std::vector<active_status>& statuses) const
	{
		namespace game = hb::shared::game;

		status_gates gates;
		// One running product of speed factors (1.0 normal; legacy world 0078), starting at normal.
		double composed = game::speed_modifier_factor_normal;
		for (const active_status& live : statuses)
		{
			const status_effect_definition* def = m_spells.status_of(live.status_effect_id);
			if (def == nullptr)
			{
				continue; // a status whose catalog row went away gates nothing; the sweep will expire it
			}
			gates = fold_action_gates(gates, *def);
			composed = fold_speed_factor(composed, def->speed_modifier_factor);
		}
		// ONE inversion for the whole entity, after every status has folded in.
		gates.speed_scale = speed_scale_of(composed);
		return gates;
	}

	world_runtime::status_gates world_runtime::fold_action_gates(status_gates running,
	                                                             const status_effect_definition& status)
	{
		// A gate is a permission, so the fold is OR: one status is enough and none can hand it back (spells.md
		// 4.50 items 15, 16, 19). Quantities compose differently (product, sum).
		running.blocks_move = running.blocks_move || status.blocks_move;
		running.blocks_attack = running.blocks_attack || status.blocks_attack;
		running.blocks_cast = running.blocks_cast || status.blocks_cast;
		running.blocks_pickup = running.blocks_pickup || status.blocks_pickup;
		// Two more permissions (legacy world 0101), folded the same way.
		running.concealed = running.concealed || status.hides_from_enemies;
		running.inverts_movement = running.inverts_movement || status.inverts_movement;
		// All-OR is not the rule for a future quantity field: a percentage sums, a factor multiplies with one
		// post-pass clamp, and ORing one silently makes the second application free.
		return running;
	}

	bool world_runtime::outcome_harms_subject(int kind, bool status_is_affliction)
	{
		namespace game = hb::shared::game;

		switch (static_cast<game::outcome_kind>(kind))
		{
		case game::outcome_kind::damage:
		case game::outcome_kind::drain_pool:
			// Both take something away; drain_pool is only ever authored negative-going (4.38).
			return true;
		case game::outcome_kind::apply_status:
			// The row answers it: status_effects.positive 0 is an affliction.
			return status_is_affliction;
		case game::outcome_kind::place_field:
			// A hazard is harm (unreachable today: a field acts on the map, not the occupants).
			return true;
		case game::outcome_kind::none:
		case game::outcome_kind::heal:
		case game::outcome_kind::restore_pool:
		case game::outcome_kind::satiate_hunger:
		case game::outcome_kind::remove_status:
		case game::outcome_kind::create_item:
		case game::outcome_kind::summon:
		case game::outcome_kind::teleport:
		case game::outcome_kind::resurrect:
		case game::outcome_kind::scan_vitals:
		case game::outcome_kind::steal_ground_item:
		case game::outcome_kind::damage_durability:
			break;
		default:
			break;
		}
		// Everything else is not harm, by choice: a new kind is then visibly wrong on a self-cast rather than
		// silently skipped. damage_durability travels with a damage row, which carries the decision.
		return false;
	}

	double world_runtime::fold_speed_factor(double running, double authored)
	{
		// The product of every live status's factor (user, 2026-09-07: "All multiplications should be
		// cumulative"), per status not per stack, unclamped: speed_scale_of floors the product.
		return running * authored;
	}

	double world_runtime::speed_scale_of(double composed_factor)
	{
		namespace game = hb::shared::game;

		// The floor is a game rule (user, 2026-09-07: "a minimum of 0.25 speed would avoid the full stop"),
		// applied once to the product; a full stop is blocks_move's job. Increases are unbounded.
		const double applied = std::max(composed_factor, game::speed_modifier_factor_composed_minimum);
		// Back into action time (the reciprocal of speed): 0.667 stretches an action to 1.5x, the floor caps it at 4x.
		return game::speed_modifier_factor_normal / applied;
	}

	int world_runtime::status_defense_bonus(const std::vector<active_status>& statuses) const
	{
		// Summed, like worn armour (a quantity, not a factor); the mitigation curve bounds the result.
		int bonus = 0;
		for (const active_status& live : statuses)
		{
			const status_effect_definition* def = m_spells.status_of(live.status_effect_id);
			if (def == nullptr)
			{
				continue; // a status whose catalog row went away grants nothing; the sweep will expire it
			}
			bonus += def->defense_bonus;
		}
		return bonus;
	}

	bool world_runtime::status_jumbles_chat(const std::vector<active_status>& statuses) const
	{
		// Almost every speaker carries no status, so this is usually an empty-vector test.
		for (const active_status& live : statuses)
		{
			const status_effect_definition* def = m_spells.status_of(live.status_effect_id);
			if (def != nullptr && def->jumbles_chat)
			{
				return true;
			}
		}
		return false;
	}

	double world_runtime::catalog_protection_scale(const spell_service& catalog,
	                                               const std::vector<active_status>& statuses,
	                                               const hb::shared::game::aspect_set& carried)
	{
		namespace game = hb::shared::game;

		// Protections multiply what they let through (two 30s leave 0.49); 100 leaves 0.0, reported as immune.
		// One pass by aspect membership over the load-time closure (legacy world 0112); the list is sparse.
		double scale = 1.0;
		for (const active_status& live : statuses)
		{
			const status_effect_definition* def = catalog.status_of(live.status_effect_id);
			if (def == nullptr)
			{
				continue;
			}
			for (const status_effect_definition::damage_modifier& modifier : def->damage_modifiers)
			{
				if (!carried.contains(modifier.aspect))
				{
					continue;
				}
				scale = fold_protection_scale(scale, modifier.protection_pct);
			}
		}
		return std::clamp(scale, 0.0, 1.0);
	}

	double world_runtime::fold_protection_scale(double running, int protection_pct)
	{
		namespace game = hb::shared::game;

		// The inversion (legacy world 0078): a row says what is stopped, callers need what gets through.
		const int protection =
			std::clamp(protection_pct, game::magic_protection_pct_none, game::magic_protection_pct_immune);
		return running * static_cast<double>(game::magic_protection_pct_immune - protection) / percent_full;
	}

	bool world_runtime::protection_blocks_status(double protection_scale)
	{
		// One point, not a curve (see the declaration): only a remainder of zero stops a rider.
		return protection_scale <= 0.0;
	}

	int world_runtime::protection_scaled_damage(int amount, double protection_scale)
	{
		// One rounding rule for every warded quantity (spells.md 4.68): nearest, and no floor, so 0.0 is immunity.
		return static_cast<int>(std::lround(static_cast<double>(amount) * protection_scale));
	}

	double world_runtime::catalog_damage_output_scale(const spell_service& catalog,
	                                                  const std::vector<active_status>& statuses,
	                                                  const hb::shared::game::aspect_set& carried)
	{
		namespace game = hb::shared::game;

		// The mirror of the protection walk on the output column (Berserk, spells.md 4.50 item 18); sparse, so
		// no entry is no change. Unclamped: the per-row floor is applied at load.
		double scale = game::damage_modifier_factor_normal;
		for (const active_status& live : statuses)
		{
			const status_effect_definition* def = catalog.status_of(live.status_effect_id);
			if (def == nullptr)
			{
				continue; // a status whose catalog row went away scales nothing; the sweep will expire it
			}
			for (const status_effect_definition::damage_modifier& modifier : def->damage_modifiers)
			{
				if (!carried.contains(modifier.aspect))
				{
					continue;
				}
				scale = fold_damage_output_factor(scale, modifier.damage_modifier_factor);
			}
		}
		return scale;
	}

	double world_runtime::fold_damage_output_factor(double running, double authored)
	{
		// A product, so boons compound (two +50% give 2.25x); no floor or ceiling, since 0.0 means "deals nothing".
		return running * authored;
	}

	int world_runtime::scale_damage_output(int raw, double factor)
	{
		// Nearest, not floored at 1 (that floor is mitigated_damage's); a factor of exactly 1.0 returns raw.
		if (raw <= 0)
		{
			return 0;
		}
		return static_cast<int>(std::lround(static_cast<double>(raw) * factor));
	}

	bool world_runtime::damage_breaks_status(int delta, bool breaks_on_damage)
	{
		// Only a negative delta, as for the cast cancel: a heal or zero blow releases no hold (4.50 item 15).
		return breaks_on_damage && delta < 0;
	}

	bool world_runtime::status_breaks_on(const status_effect_definition& definition, status_break_cause cause)
	{
		// A switch with no default, so a fourth cause is a compile error rather than a silent false.
		switch (cause)
		{
		case status_break_cause::damage:
			return definition.breaks_on_damage;
		case status_break_cause::cast:
			return definition.breaks_on_cast;
		case status_break_cause::attack:
			return definition.breaks_on_attack;
		}
		// An out-of-range cause breaks nothing.
		return false;
	}

	bool world_runtime::break_statuses_for(std::vector<active_status>& statuses, status_break_cause cause) const
	{
		// A status whose catalog row went away is left alone; guessing would delete it on a content edit.
		const std::size_t before = statuses.size();
		std::erase_if(statuses,
		              [this, cause](const active_status& live)
		              {
			              const status_effect_definition* def = m_spells.status_of(live.status_effect_id);
			              return def != nullptr && status_breaks_on(*def, cause);
		              });
		return statuses.size() != before;
	}

	bool world_runtime::break_statuses_on_damage(std::vector<active_status>& statuses, int delta) const
	{
		// Called from the damage funnel, like the cast cancel (spells.md 4.35a2); the delta goes through
		// damage_breaks_status so production runs the rule the self-test drives.
		if (!damage_breaks_status(delta, true))
		{
			return false; // a heal, or a zero blow: nothing was taken, so nothing is released
		}
		return break_statuses_for(statuses, status_break_cause::damage);
	}

	bool world_runtime::break_statuses_on_cast(std::vector<active_status>& statuses) const
	{
		// No filter: starting the cast is the whole event.
		return break_statuses_for(statuses, status_break_cause::cast);
	}

	bool world_runtime::break_statuses_on_attack(std::vector<active_status>& statuses) const
	{
		// No filter, by decision: a mimed punch frees nobody from a hold but still costs a concealment.
		return break_statuses_for(statuses, status_break_cause::attack);
	}

	bool world_runtime::status_survives_death(const status_effect_definition* definition)
	{
		// Only a row that says so survives (spells.md 4.79); a missing row does not, failing toward death's rule.
		return definition != nullptr && definition->persists_through_death;
	}

	bool world_runtime::shed_statuses_at_death(std::vector<active_status>& statuses,
	                                           const std::function<const status_effect_definition*(int)>& status_of)
	{
		// erase_if keeps the survivors in applied order.
		const std::size_t before = statuses.size();
		std::erase_if(statuses,
		              [&status_of](const active_status& live)
		              { return !status_survives_death(status_of(live.status_effect_id)); });
		return statuses.size() != before;
	}

	bool world_runtime::status_expired(double expires_at, double now)
	{
		// The indefinite sentinel is tested first, or the naive comparison expires it on the first sweep.
		if (expires_at <= status_indefinite_expiry)
		{
			return false;
		}
		return expires_at <= now;
	}

	bool world_runtime::expiry_outlasts(double candidate, double current)
	{
		// The sentinel 0.0 sorts below every deadline while meaning later than all of them.
		if (current <= status_indefinite_expiry)
		{
			return false; // nothing outlasts forever - not even another forever, which changes nothing
		}
		if (candidate <= status_indefinite_expiry)
		{
			return true; // forever outlasts every deadline
		}
		return candidate > current;
	}

	void world_runtime::load_character_spells(client_session& session, const std::vector<stored_spell>& spells)
	{
		session.known_spells.clear();
		for (const stored_spell& row : spells)
		{
			const auto spell_id = static_cast<int>(row.spell_id);
			if (m_spells.definition_of(spell_id) == nullptr)
			{
				// The key to spells removes a row whose spell left hb_world, so this spell exists but was skipped at
				// load. The row is kept (player data is never destroyed for a content fault) and not served.
				log::warning("spells: character {} holds spell id {}, which the spell catalog did not load - kept in "
				             "the book table, not served",
				             session.character_id, spell_id);
				continue;
			}
			session.known_spells.push_back(spell_id);
		}
		log::info("spells: character {} knows {} spell(s)", session.character_id, session.known_spells.size());
	}

	bool world_runtime::knows_spell(const client_session& session, int spell_id) const
	{
		return std::find(session.known_spells.begin(), session.known_spells.end(), spell_id) !=
		       session.known_spells.end();
	}

	bool world_runtime::grant_spell(client_session& session, const spell_definition& spell, std::int64_t gold_cost)
	{
		if (knows_spell(session, spell.id))
		{
			return false; // already in the book; UNIQUE (character_id, spell_id) would refuse it too
		}
		// The debit and the book row are one atomic unit (magic-shop.md sect. 8; db_off_tick 3d): they land
		// together or not at all, and the session changes now since nothing waits on MySQL.
		const std::optional<std::vector<gold_debit_step>> debit = plan_gold_debit(session, gold_cost);
		if (!debit.has_value())
		{
			log::warning("spells: character {} cannot cover {} gold for '{}' - not granted", session.character_id,
			             gold_cost, spell.spell_name);
			return false;
		}
		write_unit unit = atomic_unit(unit_spell_learn);
		queue_gold_debit(*debit, unix_time::now_unix_seconds(), unit);
		unit.ops.push_back(spell_row_insert(session.account_id, session.character_id, spell.id));
		enqueue_player_unit(session.character_id, std::move(unit));
		apply_gold_debit(session, *debit);
		session.known_spells.push_back(spell.id);
		if (gold_cost > 0)
		{
			send_inventory_snapshot(session); // the debit rides inventory_update, ahead of spell_learned
		}
		// Acquisition only: spell_learned never revokes (spells.md 4.17).
		hb::shared::net::spell_learned learned;
		learned.spell_id = static_cast<std::uint16_t>(spell.id);
		learned.result = static_cast<std::uint8_t>(hb::shared::game::spell_learn_result::learned);
		session.conn.queue_message(learned.serialize());
		log::info("spells: character {} learned '{}'", session.character_id, spell.spell_name);
		return true;
	}

	void world_runtime::handle_spell_arm(client_session& session,
	                                     const hb::shared::net::spell_arm_request& request, double now)
	{
		namespace game = hb::shared::game;

		// Step 1 of 2 (spells.md 4.32): the five aimless gates. A player-reachable refusal answers with a notice,
		// an anti-cheat one is dropped silently; mana is spent at resolution, and a refusal arms nothing.

		// A re-arm replaces the arm (spells.md 4.35d), cancelled before every gate: the client has already moved on.
		cancel_cast(session, std::nullopt, now);

		// 1. alive, entered, not flinching - and not gated by a status
		if (session.dead || now < session.flinch_until)
		{
			return;
		}
		if (gates_of(session.statuses).blocks_cast)
		{
			// Refused with status_forbids: nothing was interrupted, and the client disarms its optimistic row.
			log::debug("arm refused: player {} is silenced by a status - '{}' not armed", session.entity.id(),
			           request.spell_id);
			send_action_notice(session, hb::shared::net::notice_code::status_forbids);
			return;
		}

		// 2. the spell exists AND the character has learned it. Both halves are anti-cheat, so both are silent.
		const spell_definition* spell = m_spells.definition_of(static_cast<int>(request.spell_id));
		if (spell == nullptr)
		{
			log::debug("cast dropped: player {} named unknown spell {}", session.entity.id(), request.spell_id);
			return;
		}
		if (!knows_spell(session, spell->id))
		{
			// Silent and logged (the explicit rule of spells.md 4.32 wins over its spell_not_known code).
			log::debug("cast dropped: player {} does not know '{}'", session.entity.id(), spell->spell_name);
			return;
		}
		if (spell->behaviour == static_cast<int>(game::spell_behaviour::unimplemented))
		{
			// Seeded but not built: reachable only by racing a content edit, so it is said.
			send_action_notice(session, hb::shared::net::notice_code::cast_failed);
			return;
		}

		// 3. cooldown
		const auto cooling = session.spell_cooldown_until.find(spell->id);
		if (cooling != session.spell_cooldown_until.end() && now < cooling->second)
		{
			send_action_notice(session, hb::shared::net::notice_code::spell_on_cooldown);
			return;
		}

		// 4. INT, level, SPI: defence in depth behind the learn gate. Three codes since 2026-09-09; the first
		//    unmet wins, in the order stat_gate_notice pins (see decisions/world-self-test.md).
		const std::optional<hb::shared::net::notice_code> unmet =
		    stat_gate_notice(session.stats.intelligence, session.stats.level, session.stats.spirit,
		                     spell->required_int, spell->required_level, spell->required_spirit);
		if (unmet.has_value())
		{
			log::debug("cast refused: player {} fails a stat requirement for '{}' (notice {}) - "
			           "int {}/{} level {}/{} spi {}/{}",
			           session.entity.id(), spell->spell_name, static_cast<int>(*unmet),
			           session.stats.intelligence, spell->required_int, session.stats.level,
			           spell->required_level, session.stats.spirit, spell->required_spirit);
			send_action_notice(session, *unmet);
			return;
		}

		// 5. mana: checked here, spent at resolution.
		if (session.current_mp < spell->mana_cost)
		{
			send_action_notice(session, hb::shared::net::notice_code::not_enough_mana);
			return;
		}

		// Armed. Holding still is the player's choice, never a lock: a move cancels (spells.md 4.35b).
		session.cast_armed = true;
		session.cast_released = false;
		session.cast_spell_id = spell->id;
		session.cast_target_id = 0; // no aim yet - it arrives on spell_release_request
		session.cast_tile_x = session.entity.tile_x();
		session.cast_tile_y = session.entity.tile_y();
		session.cast_resolve_seconds = now + static_cast<double>(spell->cast_ms) / units::milliseconds_per_second;
		session.cast_id = m_next_cast_id++;
		// No aim yet: the reported facing, wrapped to 0-7, until the release brings a real aim.
		session.entity.set_direction(request.direction);
		// casting breaks off any open conversation, exactly as swinging does
		end_npc_interaction(session, true);

		// The wind-up breaks a concealment (user, 2026-09-08; see decisions/world-self-test.md): after the aimless
		// gates, before spell_cast_begin, so an enemy is shown the caster before the rune circle.
		if (break_statuses_on_cast(session.statuses))
		{
			log::debug("statuses: player {} broke a status by winding up '{}'", session.entity.id(),
			           spell->spell_name);
			broadcast_status_effects(session.entity.id(), session.statuses, now);
		}

		hb::shared::net::spell_cast_begin begin;
		begin.caster_id = session.entity.id();
		begin.spell_id = static_cast<std::uint16_t>(spell->id);
		// No aim at arm time: no target and the caster's own tile, where the rune circle spawns anyway.
		begin.target_id = 0;
		begin.tile_x = static_cast<std::uint16_t>(std::max(0, static_cast<int>(session.entity.tile_x())));
		begin.tile_y = static_cast<std::uint16_t>(std::max(0, static_cast<int>(session.entity.tile_y())));
		begin.direction = session.entity.facing();
		// Authoritative: observers pace the rune circle to this, never a client constant.
		begin.cast_ms = static_cast<std::uint16_t>(std::clamp(spell->cast_ms, 0, wire_u16_max));
		broadcast_to_observers_of(session.entity.id(), begin.serialize(), true);
		log::debug("cast armed: player {} wound up '{}' ({} ms) - holds until cast or cancelled",
		           session.entity.id(), spell->spell_name, spell->cast_ms);
	}

	// --- spell diagnostics: enum names for log lines only, kept here so nothing on the wire depends on them ---
	[[nodiscard]] std::string_view world_runtime::outcome_kind_name(int kind)
	{
		switch (static_cast<hb::shared::game::outcome_kind>(kind))
		{
		case hb::shared::game::outcome_kind::none: return "none";
		case hb::shared::game::outcome_kind::damage: return "damage";
		case hb::shared::game::outcome_kind::heal: return "heal";
		case hb::shared::game::outcome_kind::restore_pool: return "restore_pool";
		case hb::shared::game::outcome_kind::drain_pool: return "drain_pool";
		case hb::shared::game::outcome_kind::satiate_hunger: return "satiate_hunger";
		case hb::shared::game::outcome_kind::apply_status: return "apply_status";
		case hb::shared::game::outcome_kind::remove_status: return "remove_status";
		case hb::shared::game::outcome_kind::create_item: return "create_item";
		case hb::shared::game::outcome_kind::summon: return "summon";
		case hb::shared::game::outcome_kind::teleport: return "teleport";
		case hb::shared::game::outcome_kind::resurrect: return "resurrect";
		case hb::shared::game::outcome_kind::place_field: return "place_field";
		case hb::shared::game::outcome_kind::scan_vitals: return "scan_vitals";
		case hb::shared::game::outcome_kind::steal_ground_item: return "steal_ground_item";
		case hb::shared::game::outcome_kind::damage_durability: return "damage_durability";
		}
		return "unknown";
	}

	[[nodiscard]] std::string_view world_runtime::stat_pool_name(int pool)
	{
		switch (static_cast<hb::shared::game::stat_pool>(pool))
		{
		case hb::shared::game::stat_pool::none: return "none";
		case hb::shared::game::stat_pool::hp: return "hp";
		case hb::shared::game::stat_pool::mp: return "mp";
		case hb::shared::game::stat_pool::sp: return "sp";
		}
		return "unknown";
	}

	[[nodiscard]] std::string_view world_runtime::outcome_target_name(int target)
	{
		switch (static_cast<hb::shared::game::outcome_target>(target))
		{
		case hb::shared::game::outcome_target::caster: return "caster";
		case hb::shared::game::outcome_target::target_entity: return "target_entity";
		case hb::shared::game::outcome_target::target_tile: return "target_tile";
		case hb::shared::game::outcome_target::area_around_target: return "area_around_target";
		case hb::shared::game::outcome_target::area_around_caster: return "area_around_caster";
		case hb::shared::game::outcome_target::line_caster_to_target: return "line_caster_to_target";
		}
		return "unknown";
	}

	// The beat mode for the resolution record, leading space included; per_tile prints blank, and the modes
	// that draw less than the footprint are named, since their beat counts look like faults (spells.md 4.42).
	[[nodiscard]] std::string_view world_runtime::beat_mode_note(beat_draw_mode mode)
	{
		switch (mode)
		{
		case beat_draw_mode::none: return " UNDRAWN";
		case beat_draw_mode::single_at_aim: return " ONE-BEAT-AT-AIM";
		case beat_draw_mode::direct_only: return " DIRECT-ONLY";
		case beat_draw_mode::per_tile: return "";
		}
		return "";
	}

	// A volley's strike tiles for the resolution record (spells.md 4.48), capped like the victim notes.
	[[nodiscard]] std::string world_runtime::strike_list_note(const std::vector<strike_point>& strikes,
	                                                           int strike_step_ms)
	{
		std::string note;
		std::size_t printed = 0;
		for (const strike_point& strike : strikes)
		{
			if (printed >= spell_debug_max_strike_notes)
			{
				note += std::format("(+{} more)", strikes.size() - printed);
				break;
			}
			// The stagger prints with the tile when authored: it explains which strikes landed together.
			note += strike_step_ms > 0
			            ? std::format("({},{})@{}ms", strike.tile.x, strike.tile.y,
			                          strike.roll_index * strike_step_ms)
			            : std::format("({},{})", strike.tile.x, strike.tile.y);
			++printed;
		}
		return note.empty() ? std::string("none") : note;
	}

	[[nodiscard]] std::string_view world_runtime::attack_permission_name(
		hb::shared::game::attack_permission permission)
	{
		switch (permission)
		{
		case hb::shared::game::attack_permission::allowed: return "allowed";
		case hb::shared::game::attack_permission::needs_force: return "needs_force";
		case hb::shared::game::attack_permission::forbidden: return "forbidden";
		}
		return "unknown";
	}

	void world_runtime::handle_spell_release(client_session& session,
	                                         const hb::shared::net::spell_release_request& request, double now)
	{
		namespace game = hb::shared::game;

		// Step 2 of 2: the aim gates. A refusal refuses this click only and leaves the cast armed (spells.md
		// 4.35a); only the fizzle roll spends it.

		// Nothing armed, or a different spell: unreachable from a correct client, so silent and logged.
		if (!session.cast_armed || session.dead)
		{
			log::debug("release dropped: player {} has nothing armed", session.entity.id());
			return;
		}
		if (session.cast_released)
		{
			log::debug("release dropped: player {} already released cast {}", session.entity.id(),
			           session.cast_id);
			return;
		}
		if (static_cast<int>(request.spell_id) != session.cast_spell_id)
		{
			log::debug("release dropped: player {} released spell {} but armed {}", session.entity.id(),
			           request.spell_id, session.cast_spell_id);
			return;
		}
		const spell_definition* spell = m_spells.definition_of(session.cast_spell_id);
		if (spell == nullptr)
		{
			// the catalog changed under a live wind-up (a cache force-push after a content edit)
			cancel_cast(session, hb::shared::net::notice_code::cast_interrupted, now);
			return;
		}

		// 5b. The silence re-asked where a cast is spent (spells.md 4.50 item 19), since an arm has no expiry. It
		//     refuses the click and holds the arm (4.35a2), answering status_forbids; the gates feed the roll too.
		const status_gates gates = gates_of(session.statuses);
		if (gates.blocks_cast)
		{
			log::debug("release refused: player {} is silenced by a status - '{}' held armed, nothing spent",
			           session.entity.id(), spell->spell_name);
			send_action_notice(session, hb::shared::net::notice_code::status_forbids);
			return;
		}

		// Safe attack mode, sampled at the release (the cast's swing; spells.md 4.58) and snapshot onto the cast.
		const bool safe_attack = request.safe_attack != 0;

		// 6. The aim: an in-bounds tile within range - deliberately not walkable (user, 2026-09-06): a spell may
		//    land on water or a wall.
		int aim_x = static_cast<int>(request.tile_x);
		int aim_y = static_cast<int>(request.tile_y);
		// An entity only chooses a tile (spells.md 4.56): the server resolves the id to its own tile. An unknown
		// id refuses an entity-aimed spell but falls back to the sent tile for a ground-aimed one.
		const bool entity_aimed = spell->target_kind == static_cast<int>(game::spell_target::entity);
		client_session* target_player = nullptr;
		npc* target_npc = nullptr;
		// The id that resolved, re-read by the one-tile tolerance; 0 once the aim fell back to the tile.
		std::uint32_t aimed_entity_id = 0;
		if (request.target_id != 0)
		{
			const bool aimed_at_self = request.target_id == session.entity.id();
			target_npc = find_npc(request.target_id);
			if (target_npc == nullptr && !aimed_at_self)
			{
				target_player = find_session(request.target_id);
			}
			if (target_npc != nullptr)
			{
				aim_x = target_npc->entity.tile_x();
				aim_y = target_npc->entity.tile_y();
				aimed_entity_id = request.target_id;
			}
			else if (target_player != nullptr)
			{
				aim_x = target_player->entity.tile_x();
				aim_y = target_player->entity.tile_y();
				aimed_entity_id = request.target_id;
			}
			else if (aimed_at_self)
			{
				// The caster's own id, resolved to their real tile; kept out of target_player so the permission
				// gate never asks about ourselves.
				aim_x = session.entity.tile_x();
				aim_y = session.entity.tile_y();
				aimed_entity_id = request.target_id;
			}
			else if (entity_aimed)
			{
				// Each refusal logs itself; the arm is still held.
				log::debug("release refused: player {} aimed at unknown entity {}", session.entity.id(),
				           request.target_id);
				send_action_notice(session, hb::shared::net::notice_code::no_valid_target);
				return;
			}
			else
			{
				log::debug("release: player {} named unknown entity {} aiming '{}' - ground-aimed, so the cast "
				           "falls back to the sent tile ({}, {})",
				           session.entity.id(), request.target_id, spell->spell_name, aim_x, aim_y);
			}
		}
		if (spell->target_kind == static_cast<int>(game::spell_target::self))
		{
			aim_x = session.entity.tile_x();
			aim_y = session.entity.tile_y();
		}
		const game::map_data* map = m_maps.map_of(session.map_name);
		if (map == nullptr)
		{
			log::debug("release refused: player {} is on unknown map '{}'", session.entity.id(),
			           session.map_name);
			return; // a server-side state fault; nothing the player did
		}
		// Range first, so an out-of-range aim always answers out_of_range.
		const int aim_reach =
			game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(), aim_x, aim_y);
		if (aim_reach > spell->cast_range_tiles)
		{
			log::debug("release refused: player {} aimed '{}' at ({}, {}) - {} tiles away, range {}",
			           session.entity.id(), spell->spell_name, aim_x, aim_y, aim_reach,
			           spell->cast_range_tiles);
			send_action_notice(session, hb::shared::net::notice_code::out_of_range);
			return;
		}
		if (!map->in_bounds(aim_x, aim_y))
		{
			log::debug("release refused: player {} aimed '{}' off the map at ({}, {})", session.entity.id(),
			           spell->spell_name, aim_x, aim_y);
			send_action_notice(session, hb::shared::net::notice_code::no_valid_target);
			return;
		}

		// 7. ZONE, at the action gate where the actor is known (spells.md 4.31); creatures are never zone-gated.
		//    castable_in_no_damage_zone exempts a spell (spells.md 4.57): the zone stops damage, not offence.
		{
			const bool zone_forbids =
				!m_maps.damage_allowed(session.map_name) ||
				map->is_nodamage(session.entity.tile_x(), session.entity.tile_y()) ||
				map->is_nodamage(aim_x, aim_y);
			if (zone_refuses_spell(spell->category, zone_forbids, spell->castable_in_no_damage_zone))
			{
				log::debug("release refused: player {} - no-damage zone (map '{}' allows {}, caster tile {}, "
				           "aim tile {}, castable_in_no_damage_zone {})",
				           session.entity.id(), session.map_name,
				           m_maps.damage_allowed(session.map_name) ? 1 : 0,
				           map->is_nodamage(session.entity.tile_x(), session.entity.tile_y()) ? "nodamage"
				                                                                             : "ok",
				           map->is_nodamage(aim_x, aim_y) ? "nodamage" : "ok",
				           spell->castable_in_no_damage_zone ? 1 : 0);
				send_action_notice(session, hb::shared::net::notice_code::magic_forbidden);
				return;
			}
		}

		// 7b. A field spell is not castable in safe attack mode (user rule, 2026-09-07): a placed field burns
		//     everyone, its caster included, so it cannot keep safe mode's promise. Keyed on the outcome kind.
		if (safe_attack && spell_places_a_field(*spell))
		{
			log::debug("release refused: player {} cannot cast '{}' - it places a ground field and safe attack "
			           "mode is on",
			           session.entity.id(), spell->spell_name);
			send_action_notice(session, hb::shared::net::notice_code::safe_mode_forbids);
			return;
		}

		// 8. Permission, for an entity-aimed spell's named target only (melee's pair); a ground spell's aim names
		//    a tile, and its victims are judged at the beat.
		if (entity_aimed && spell->category == static_cast<int>(game::spell_category::offensive) &&
		    (target_player != nullptr || target_npc != nullptr))
		{
			const game::attack_permission permission = game::attack_permission_of(
				game::identity_of_player(session.entity),
				target_player != nullptr ? game::identity_of_player(target_player->entity)
				                         : game::identity_of_creature(target_npc->entity),
				m_combat.pvp);
			// Refused when either the player's safe mode or the spell's can_target_friendly protects the
			// target (spells.md 4.58), outright like melee, holding the arm.
			if (permission == game::attack_permission::forbidden ||
			    (permission == game::attack_permission::needs_force &&
			     (safe_attack || !spell->can_target_friendly)))
			{
				log::debug("release refused: player {} may not aim '{}' at {} {} - permission={} "
				           "(safe_attack {}, can_target_friendly {})",
				           session.entity.id(), spell->spell_name, target_player != nullptr ? "player" : "npc",
				           request.target_id, attack_permission_name(permission), safe_attack ? 1 : 0,
				           spell->can_target_friendly ? 1 : 0);
				send_action_notice(session, hb::shared::net::notice_code::no_valid_target);
				return;
			}
		}

		// 8b. Bag slots for grants to the caster, judged before the cost; a roll group counts its heaviest member.
		//     apply_spell_beat re-checks what this cannot see.
		{
			const int slots_wanted = self_grant_slots_wanted(session, *spell);
			const int slots_used = bag_slots_used(session);
			if (slots_wanted > std::max(0, m_ground.inventory_item_max - slots_used))
			{
				log::debug("release refused: player {} cannot cast '{}' - bag holds {}/{} slot(s) and the cast "
				           "would take {} more",
				           session.entity.id(), spell->spell_name, slots_used, m_ground.inventory_item_max,
				           slots_wanted);
				send_action_notice(session, hb::shared::net::notice_code::inventory_full);
				return;
			}
		}

		// 8c. One ward at a time (spells.md 4.46): refused, not replaced, before anything is spent (1999 charged
		//     the mana first, Game.cpp:19327).
		{
			std::string blocked_by;
			if (exclusive_ward_blocked(session, *spell, aim_x, aim_y, safe_attack, now, blocked_by))
			{
				log::debug("release refused: player {} cannot cast '{}' - {}", session.entity.id(),
				           spell->spell_name, blocked_by);
				send_action_notice(session, hb::shared::net::notice_code::already_protected);
				return;
			}
		}

		// 8d. No free tile for a summon (user, 2026-09-08): refused before the cost; summon_creature re-checks.
		//     no_valid_target is the nearest existing code (a dedicated one is a wire change).
		if (summon_placement_blocked(session, *spell))
		{
			log::debug("release refused: player {} cannot cast '{}' - no free tile within {} of ({}, {})",
			           session.entity.id(), spell->spell_name, m_combat.spells.summon_placement_radius_tiles,
			           session.entity.tile_x(), session.entity.tile_y());
			send_action_notice(session, hb::shared::net::notice_code::no_valid_target);
			return;
		}

		// No concealment break here, deliberately: it moved to the wind-up (handle_spell_arm).

		// 9. The success roll, the one gate that spends the cast. A fizzle costs no mana (1999). Mastery defaults
		//    to 100 until skills land; no status shifts the roll since legacy world 0106.
		const int success_chance = std::clamp(spell_mastery_default +
		                                          (session.stats.intelligence - spell_int_roll_floor) /
		                                              spell_int_roll_divisor,
		                                      spell_success_min_pct, spell_success_max_pct);
		if (m_roll.range(1, spell_success_max_pct) > success_chance)
		{
			log::debug("cast fizzled: player {} lost '{}' on the success roll (chance {}%)",
			           session.entity.id(), spell->spell_name, success_chance);
			cancel_cast(session, hb::shared::net::notice_code::cast_failed, now);
			return;
		}

		// Every gate passed; the cast resolves at the wind-up fixed at arm time, never as fast as the player clicks.
		session.cast_released = true;
		// The resolved id, not the requested one.
		session.cast_target_id = aimed_entity_id;
		session.cast_tile_x = aim_x;
		session.cast_tile_y = aim_y;
		// The safe mode it was released under, carried rather than re-read a wind-up later.
		session.cast_safe_attack = safe_attack;
		// Face the aim (a self-cast keeps its facing).
		if (aim_x != session.entity.tile_x() || aim_y != session.entity.tile_y())
		{
			session.entity.set_direction(static_cast<std::uint8_t>(game::direction_from_delta(
				aim_x - session.entity.tile_x(), aim_y - session.entity.tile_y())));
		}
		log::debug("cast released: player {} aimed '{}' at ({}, {}) via {}, resolving in {} ms",
		           session.entity.id(), spell->spell_name, aim_x, aim_y,
		           aimed_entity_id != 0 ? std::format("entity {}", aimed_entity_id)
		                                : std::format("the sent tile ({}, {})", static_cast<int>(request.tile_x),
		                                              static_cast<int>(request.tile_y)),
		           static_cast<int>(std::max(0.0, session.cast_resolve_seconds - now) * units::milliseconds_per_second));
	}

	void world_runtime::handle_spell_cancel(client_session& session, const hb::shared::net::spell_cancel_request&,
	                                        double now)
	{
		cancel_cast(session, std::nullopt, now);
	}

	bool world_runtime::end_cast(client_session& session, double now)
	{
		if (!session.cast_armed)
		{
			return false;
		}
		session.cast_armed = false;
		session.cast_released = false;
		session.cast_spell_id = 0;
		session.cast_target_id = 0;
		session.cast_id = 0;
		// Any cancel, by any route, starts the post-action move hold (HB-0354).
		hold_movement_after(session, now);
		return true;
	}

	void world_runtime::cancel_cast(client_session& session,
	                                std::optional<hb::shared::net::notice_code> reason, double now)
	{
		if (!end_cast(session, now))
		{
			return;
		}
		if (!session.entered)
		{
			return;
		}
		// The retraction, on every route (spells.md 4.35e), to the begin's audience including the caster.
		hb::shared::net::spell_cast_cancelled cancelled;
		cancelled.caster_id = session.entity.id();
		broadcast_to_observers_of(session.entity.id(), cancelled.serialize(), true);
		// A player-caused cancel is silent; a world-caused one (death, a warp) explains itself.
		if (reason.has_value())
		{
			send_action_notice(session, *reason);
		}
	}

	void world_runtime::resolve_pending_casts(double now)
	{
		for (client_session& session : m_clients)
		{
			if (!session.entered || !session.cast_armed)
			{
				continue;
			}
			// An unreleased arm has no expiry (spells.md 4.35a): every exit is under the player's hand.
			if (!session.cast_released)
			{
				continue;
			}
			// RELEASED, but the wind-up may still be running: a release that beat it waits out the remainder.
			if (now < session.cast_resolve_seconds)
			{
				continue;
			}
			const spell_definition* spell = m_spells.definition_of(session.cast_spell_id);
			if (spell == nullptr)
			{
				// the catalog changed under a live wind-up (a cache force-push after a content edit)
				cancel_cast(session, hb::shared::net::notice_code::cast_interrupted, now);
				continue;
			}
			session.cast_armed = false;
			session.cast_released = false;
			// Resolved at this poll, the moment spell_cast_resolved goes out: the hold's cast anchor (HB-0354).
			hold_movement_after(session, now);
			resolve_spell_cast(session, *spell, now);
		}
		// Then drain the scheduled beats (spells.md 4.4a), on the same poll so t = 0 beats land this pass.
		advance_pending_casts(now);
	}

	void world_runtime::collect_line_tiles(int from_x, int from_y, int to_x, int to_y,
	                                       const spell_definition& spell, int splash_radius,
	                                       std::vector<hb::shared::game::tile_coord>& tiles,
	                                       std::vector<tile_source>& sources)
	{
		namespace game = hb::shared::game;

		// The 1999 corridor (Misc.cpp GetPoint2 + ICE_LINEAR): the error term resets every step, cross-checked
		// bit-exact 2026-09-06. What each step paints (the splash square) is ours.
		const int dx_total = to_x - from_x;
		const int dy_total = to_y - from_y;
		if (dx_total == 0 && dy_total == 0)
		{
			return; // aimed at your own feet: there is no corridor
		}
		const int x_inc = dx_total >= 0 ? 1 : -1;
		const int y_inc = dy_total >= 0 ? 1 : -1;
		const int dx = std::abs(dx_total);
		const int dy = std::abs(dy_total);
		const int half_width = std::max(0, spell.line_width_tiles);
		// The per-step splash (PM, 2026-09-07), floored here; the upper bound is the loader's alone.
		const int splash = std::max(line_splash_none, splash_radius);

		for (int step = std::max(1, spell.line_start_tiles); step <= spell.line_length_tiles; ++step)
		{
			int walked_x = from_x;
			int walked_y = from_y;
			int error = 0;
			int taken = 0;
			if (dx > dy)
			{
				for (int index = 0; index <= dx && taken < step; ++index)
				{
					error += dy;
					if (error > dx)
					{
						error -= dx;
						walked_y += y_inc;
					}
					walked_x += x_inc;
					++taken;
				}
			}
			else
			{
				for (int index = 0; index <= dy && taken < step; ++index)
				{
					error += dx;
					if (error > dy)
					{
						error -= dy;
						walked_x += x_inc;
					}
					walked_y += y_inc;
					++taken;
				}
			}

			// The splash square, then the 1999 plus's arms beyond it (a union, so no tile doubles). Only the step
			// tile is direct (user, 2026-09-07); the rest, arms included, is splash, recorded per push.
			for (int splash_y = walked_y - splash; splash_y <= walked_y + splash; ++splash_y)
			{
				for (int splash_x = walked_x - splash; splash_x <= walked_x + splash; ++splash_x)
				{
					tiles.push_back({splash_x, splash_y});
					sources.push_back({0, splash_x == walked_x && splash_y == walked_y});
				}
			}
			for (int arm = splash + 1; arm <= half_width; ++arm)
			{
				// The 1999 plus's arms in their pinned order (W, E, N, S); never direct, being off the walked line.
				const std::array<hb::shared::game::tile_coord, plus_arm_count> arm_tiles = {
					{{walked_x - arm, walked_y}, {walked_x + arm, walked_y}, {walked_x, walked_y - arm},
					 {walked_x, walked_y + arm}}};
				for (const hb::shared::game::tile_coord& arm_tile : arm_tiles)
				{
					tiles.push_back(arm_tile);
					sources.push_back({0, false});
				}
			}
			// Stop within one tile of the aim, as 1999 did.
			if (game::chebyshev_distance(walked_x, walked_y, to_x, to_y) <= 1)
			{
				break;
			}
		}
	}

	void world_runtime::collect_outcome_tiles(const client_session& caster, const spell_definition& spell,
	                                          const spell_outcome_def& outcome, int aim_x, int aim_y,
	                                          std::vector<hb::shared::game::tile_coord>& tiles,
	                                          std::vector<tile_source>& sources) const
	{
		namespace game = hb::shared::game;

		// The footprint's authority is spell_outcomes.radius, never the client's area preview (spells.md 4.32).
		// The centre tile is the impact; the rest of the square is splash.
		const auto rectangle = [&tiles, &sources](int centre_x, int centre_y, int radius)
		{
			for (int y = centre_y - radius; y <= centre_y + radius; ++y)
			{
				for (int x = centre_x - radius; x <= centre_x + radius; ++x)
				{
					tiles.push_back({x, y});
					sources.push_back({0, x == centre_x && y == centre_y});
				}
			}
		};
		// A one-tile footprint is the impact by construction.
		const auto single_tile = [&tiles, &sources](int x, int y)
		{
			tiles.push_back({x, y});
			sources.push_back({0, true});
		};

		switch (static_cast<game::outcome_target>(outcome.target))
		{
		case game::outcome_target::caster:
			single_tile(caster.entity.tile_x(), caster.entity.tile_y());
			break;
		case game::outcome_target::target_entity:
		case game::outcome_target::target_tile:
			single_tile(aim_x, aim_y);
			break;
		case game::outcome_target::area_around_target:
			rectangle(aim_x, aim_y, outcome.radius);
			break;
		case game::outcome_target::area_around_caster:
			rectangle(caster.entity.tile_x(), caster.entity.tile_y(), outcome.radius);
			break;
		case game::outcome_target::line_caster_to_target:
			// radius reaches the corridor too since 2026-09-07 (spells.md 4.50 item 1), as a per-step square; a
			// corridor's impact is its whole walked line (user, 2026-09-07).
			collect_line_tiles(caster.entity.tile_x(), caster.entity.tile_y(), aim_x, aim_y, spell,
			                   outcome.radius, tiles, sources);
			break;
		}
	}

	hb::shared::game::tile_coord world_runtime::multi_strike_anchor(const client_session& caster,
	                                                                const spell_outcome_def& outcome,
	                                                                int aim_x, int aim_y)
	{
		namespace game = hb::shared::game;

		// Caster-centred targets scatter around the caster, the rest around the aim. A corridor never arrives
		// (the loader strips it); the aim is the harmless answer if one does.
		switch (static_cast<game::outcome_target>(outcome.target))
		{
		case game::outcome_target::caster:
		case game::outcome_target::area_around_caster:
			return {caster.entity.tile_x(), caster.entity.tile_y()};
		default:
			return {aim_x, aim_y};
		}
	}

	world_runtime::aim_tolerance_result world_runtime::resolve_aim_tolerance(int aim_x, int aim_y, int target_x,
	                                                                         int target_y, int caster_x,
	                                                                         int caster_y, int cast_range_tiles)
	{
		namespace game = hb::shared::game;

		// The order of spells.md 4.56: tolerance against the aim, then range against the caster.
		const int drift = game::chebyshev_distance(target_x, target_y, aim_x, aim_y);
		if (drift == 0)
		{
			return aim_tolerance_result::on_aim;
		}
		if (drift > spell_target_tolerance_tiles)
		{
			return aim_tolerance_result::beyond_tolerance;
		}
		// The range re-check, or the tolerance would be a free tile of reach.
		if (game::chebyshev_distance(caster_x, caster_y, target_x, target_y) > cast_range_tiles)
		{
			return aim_tolerance_result::beyond_range;
		}
		return aim_tolerance_result::moved;
	}

	int world_runtime::strike_beat_offset_ms(int ramped_ms, int roll_index, int strike_step_ms, bool& clamped)
	{
		// Widened before the add, so a raised ceiling can never wrap negative into a beat due before the cast.
		const std::int64_t stagger = static_cast<std::int64_t>(roll_index) * strike_step_ms;
		const std::int64_t total = static_cast<std::int64_t>(ramped_ms) + stagger;
		if (total > max_beat_offset_ms)
		{
			clamped = true;
			return max_beat_offset_ms;
		}
		return static_cast<int>(total);
	}

	void world_runtime::roll_strike_points(const client_session& caster, const spell_outcome_def& outcome,
	                                       int aim_x, int aim_y, const hb::shared::game::map_data* map,
	                                       std::vector<strike_point>& strikes, int& dropped_off_map)
	{
		const hb::shared::game::tile_coord anchor = multi_strike_anchor(caster, outcome, aim_x, aim_y);

		// A square (scatter_radius is a half-extent), rolled uniformly. Scatter 0 is legal: every strike lands on
		// the anchor as its own beat, and the splash still spreads (Mass Lightning Arrow's shape).
		for (int strike = 0; strike < outcome.strike_count; ++strike)
		{
			const int tile_x = anchor.x + m_roll.range(-outcome.scatter_radius, outcome.scatter_radius);
			const int tile_y = anchor.y + m_roll.range(-outcome.scatter_radius, outcome.scatter_radius);
			if (map != nullptr && !map->in_bounds(tile_x, tile_y))
			{
				// Dropped, not re-rolled or clamped, which would bias the shape; the roll index is not reused.
				++dropped_off_map;
				continue;
			}
			strikes.push_back({{tile_x, tile_y}, strike});
		}
	}

	void world_runtime::collect_strike_footprint(const std::vector<strike_point>& strikes, int splash_radius,
	                                             hb::shared::game::tile_coord anchor, int scatter_radius,
	                                             std::vector<hb::shared::game::tile_coord>& tiles,
	                                             std::vector<tile_source>& sources)
	{
		// The damaged area is max(scatter, splash) around the anchor (PM, 2026-09-07), so a concentrated volley
		// still spreads (user, on Mass Lightning Arrow).
		const int box_radius = strike_box_radius(scatter_radius, splash_radius);
		const int box_min_x = anchor.x - box_radius;
		const int box_max_x = anchor.x + box_radius;
		const int box_min_y = anchor.y - box_radius;
		const int box_max_y = anchor.y + box_radius;

		for (const strike_point& strike : strikes)
		{
			// Clipped in the loop bounds, so no per-tile test can be forgotten.
			const int from_x = std::max(strike.tile.x - splash_radius, box_min_x);
			const int to_x = std::min(strike.tile.x + splash_radius, box_max_x);
			const int from_y = std::max(strike.tile.y - splash_radius, box_min_y);
			const int to_y = std::min(strike.tile.y + splash_radius, box_max_y);
			for (int y = from_y; y <= to_y; ++y)
			{
				for (int x = from_x; x <= to_x; ++x)
				{
					// No de-duplication: each entry is its own strike's, with its own offset and budget. Only a
					// strike's own tile is direct (user, 2026-09-07).
					tiles.push_back({x, y});
					sources.push_back({strike.roll_index, x == strike.tile.x && y == strike.tile.y});
				}
			}
		}
	}

	int world_runtime::pick_roll_group_winner(const std::vector<spell_outcome_def>& outcomes, int roll_group,
	                                          int ticket)
	{
		// The weighted walk, pure for the self-test: members in catalog order, weight 0 never wins, 0 for no group.
		for (const spell_outcome_def& outcome : outcomes)
		{
			if (outcome.roll_group != roll_group)
			{
				continue;
			}
			ticket -= std::max(0, outcome.roll_weight);
			if (ticket <= 0)
			{
				return outcome.id;
			}
		}
		return 0;
	}

	int world_runtime::roll_outcome_magnitude(const spell_outcome_def& outcome, const stat_block& caster)
	{
		// The dice are the server's; the rest is hb::shared::game::scaled_magnitude, the tooltip's formula
		// (spells.md 4.74). Seeded to reproduce the 1999 MAG/3.3 percent.
		return scaled_outcome_roll(outcome, caster, m_roll.range(outcome.magnitude_min, outcome.magnitude_max));
	}

	hb::shared::game::magnitude_band world_runtime::magnitude_band_of(const spell_outcome_def& outcome)
	{
		hb::shared::game::magnitude_band band;
		band.magnitude_min = outcome.magnitude_min;
		band.magnitude_max = outcome.magnitude_max;
		band.magnitude_bonus = outcome.magnitude_bonus;
		band.scale_stat = static_cast<hb::shared::game::stat_code>(outcome.scale_stat);
		band.scale_floor = outcome.scale_floor;
		band.scale_percent_per = outcome.scale_percent_per;
		return band;
	}

	int world_runtime::scaled_outcome_roll(const spell_outcome_def& outcome, const stat_block& caster, int rolled)
	{
		namespace game = hb::shared::game;

		// The caster's stats in wire layout: one layout, one pick, one formula with the client tooltip.
		const game::magnitude_band band = magnitude_band_of(outcome);
		const std::array<int, game::primary_stat_count> stats = primary_stats_of(caster);
		return game::scaled_magnitude(rolled, band, game::primary_stat_of(band.scale_stat, stats));
	}

	world_runtime::client_session* world_runtime::player_at(const std::string& map_name, int x, int y)
	{
		for (client_session& session : m_clients)
		{
			if (session.entered && !session.dead && session.map_name == map_name &&
			    session.entity.tile_x() == x && session.entity.tile_y() == y)
			{
				return &session;
			}
		}
		return nullptr;
	}

	npc* world_runtime::npc_at(const std::string& map_name, int x, int y)
	{
		for (const std::uint32_t id : m_activity.roster_of(map_id_of(map_name)))
		{
			npc* subject = find_npc(id);
			if (subject != nullptr && !subject->dead && subject->entity.tile_x() == x && subject->entity.tile_y() == y)
			{
				return subject;
			}
		}
		return nullptr;
	}

	void world_runtime::broadcast_spell_hit(const hb::shared::net::spell_hit& event)
	{
		const hb::shared::net::message packed = event.serialize();
		for (client_session& observer : m_clients)
		{
			if (!observer.entered)
			{
				continue;
			}
			const std::uint32_t self = observer.entity.id();
			// Observers who know the caster or the target, plus those two. A range test could name an entity the
			// observer was never told about.
			if (self == event.caster_id || self == event.target_id ||
			    known_contains(observer.known_ids, event.caster_id) ||
			    known_contains(observer.known_ids, event.target_id))
			{
				observer.conn.queue_message(packed);
			}
		}
	}

	void world_runtime::announce_resisted(std::uint32_t cast_id, std::uint32_t caster_id,
	                                      std::uint32_t target_id, int spell_id, int element, bool direct)
	{
		// A resisted outcome says so on screen (user, 2026-09-08: "But it should say resisted"), through the
		// existing spell_hit_result::resisted - no new vocabulary.
		announce_no_payload(hb::shared::game::spell_hit_result::resisted, cast_id, caster_id, target_id, spell_id,
		                    element, direct);
	}

	void world_runtime::announce_immune(std::uint32_t cast_id, std::uint32_t caster_id, std::uint32_t target_id,
	                                    int spell_id, int element, bool direct)
	{
		// A rider stopped by a ward reads IMMUNE, not resisted (user, 2026-09-08) - the word the damage outcome
		// already draws for the same victim state.
		announce_no_payload(hb::shared::game::spell_hit_result::immune, cast_id, caster_id, target_id, spell_id,
		                    element, direct);
	}

	void world_runtime::announce_evaded(std::uint32_t cast_id, std::uint32_t caster_id, std::uint32_t target_id,
	                                    int spell_id, int element, bool direct)
	{
		announce_no_payload(hb::shared::game::spell_hit_result::evaded, cast_id, caster_id, target_id, spell_id,
		                    element, direct);
	}

	void world_runtime::announce_no_payload(hb::shared::game::spell_hit_result result, std::uint32_t cast_id,
	                                        std::uint32_t caster_id, std::uint32_t target_id, int spell_id,
	                                        int element, bool direct)
	{
		hb::shared::net::spell_hit hit;
		hit.cast_id = cast_id;
		hit.caster_id = caster_id;
		hit.target_id = target_id;
		hit.spell_id = static_cast<std::uint16_t>(spell_id);
		hit.element = static_cast<std::uint8_t>(element);
		hit.result = static_cast<std::uint8_t>(result);
		// Resist and immunity are the ABSENCE of a payload, stated explicitly; the client draws the word.
		hit.amount = 0;
		hit.killed = 0;
		hit.splash = direct ? 0 : 1;
		broadcast_spell_hit(hit);
	}

	void world_runtime::resolve_spell_cast(client_session& session, const spell_definition& spell, double now)
	{
		namespace game = hb::shared::game;

		const std::uint32_t cast_id = session.cast_id;
		const std::uint32_t caster_id = session.entity.id();
		int aim_x = session.cast_tile_x;
		int aim_y = session.cast_tile_y;

		// retarget_each_tick re-reads the target at resolution (spells.md 4.4), within a one-tile tolerance
		// by identity (4.56); anything further or gone holds the named tile - never a refusal.
		std::string aim_note;
		if (spell.retarget_each_tick && session.cast_target_id != 0)
		{
			int moved_x = 0;
			int moved_y = 0;
			bool alive = false;
			if (const npc* moved = find_npc(session.cast_target_id); moved != nullptr && !moved->dead)
			{
				moved_x = moved->entity.tile_x();
				moved_y = moved->entity.tile_y();
				alive = true;
			}
			else if (const client_session* other = find_session(session.cast_target_id);
			         other != nullptr && other->entered && !other->dead)
			{
				moved_x = other->entity.tile_x();
				moved_y = other->entity.tile_y();
				alive = true;
			}
			if (!alive)
			{
				aim_note = std::format(" | target {} gone, aim held", session.cast_target_id);
			}
			else
			{
				// The decision is resolve_aim_tolerance's; the distances (Chebyshev) are for the record only.
				const int drift = game::chebyshev_distance(moved_x, moved_y, aim_x, aim_y);
				const int reach = game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(),
				                                           moved_x, moved_y);
				switch (resolve_aim_tolerance(aim_x, aim_y, moved_x, moved_y, session.entity.tile_x(),
				                              session.entity.tile_y(), spell.cast_range_tiles))
				{
				case aim_tolerance_result::on_aim:
					// Said out loud so the record tells "did not move" from "the tolerance never ran".
					aim_note = std::format(" | target {} still on the aim", session.cast_target_id);
					break;
				case aim_tolerance_result::beyond_tolerance:
					aim_note =
						std::format(" | target {} drifted {} tiles to ({},{}) - past the {}-tile tolerance, aim held",
					                session.cast_target_id, drift, moved_x, moved_y, spell_target_tolerance_tiles);
					break;
				case aim_tolerance_result::beyond_range:
					aim_note =
						std::format(" | target {} moved to ({},{}), {} tiles out - beyond range {}, aim held",
					                session.cast_target_id, moved_x, moved_y, reach, spell.cast_range_tiles);
					break;
				case aim_tolerance_result::moved:
					aim_note =
						std::format(" | TOLERANCE moved the aim {} tile to target {} at ({},{}) from ({},{})", drift,
					                session.cast_target_id, moved_x, moved_y, aim_x, aim_y);
					aim_x = moved_x;
					aim_y = moved_y;
					break;
				}
			}
		}

		// Mana and cooldown are paid ONCE, here (the 1999 MAGIC_NOEFFECT point, spell_system.md 8.4): a
		// no-target cast still costs, and beats never re-charge (4.4a).
		session.current_mp = std::max(0, session.current_mp - spell.mana_cost);
		send_player_vitals(session);
		if (spell.cooldown_ms > 0)
		{
			session.spell_cooldown_until[spell.id] =
				now + static_cast<double>(spell.cooldown_ms) / units::milliseconds_per_second;
		}

		// The schedule, not the outcome: one application per (outcome, tile) stamped with its wire beat's
		// offset (spells.md 4.4a). The pending cast is self-contained, since the caster may change or leave.
		pending_cast pending;
		pending.cast_id = cast_id;
		pending.caster_id = caster_id;
		pending.map_name = session.map_name;
		pending.spell = spell;
		pending.caster_stats = session.stats;
		pending.caster_identity = game::identity_of_player(session.entity);
		// Snapshot: the beats keep the safe mode the release was made under (spells.md 4.58).
		pending.safe_attack = session.cast_safe_attack;
		pending.aim_x = aim_x;
		pending.aim_y = aim_y;
		pending.started_at = now;

		// retarget_each_tick 0 locks the beats: every application is due at offset 0, reproducing the old
		// instant resolution exactly (4.4a). The wire beat keeps its real offset either way.
		const bool locked = !spell.retarget_each_tick;

		std::vector<hb::shared::game::tile_coord> tiles;
		// Per-tile data parallel to `tiles`: its offset / hit budget and whether it is impact or splash.
		std::vector<tile_source> tile_sources;
		// A multi-strike outcome's rolled strike points (spells.md 4.48), reused across outcomes.
		std::vector<strike_point> strikes;
		std::vector<hb::shared::net::spell_beat> beats;
		// Drawn tiles by pack_tile_key: one drawn tile, one beat, whatever reaches it.
		std::unordered_set<std::uint32_t> beat_tiles;
		// Occupant per footprint tile (0 = nobody): the beat's anchor, and pending.anchored - the DAMAGE
		// footprint's record, so an undrawn outcome's victims do not log as walked-in (4.42).
		std::unordered_map<std::uint32_t, std::uint32_t> tile_anchors;
		// Footprints near an edge run off the map; every tile is bounds-checked before it becomes a beat.
		const hb::shared::game::map_data* cast_map = m_maps.map_of(session.map_name);

		// The resolution record (debug only): one record per cast, emitted when the last beat lands, tile
		// sweep as counts and every victim spelled out with its reason or damage.
		std::string outcome_notes;
		int tiles_collected = 0;
		int tiles_off_map = 0;
		bool beats_truncated = false;
		// A ramped offset hit the u16 ceiling; said in the record rather than inferred from equal offsets.
		bool offsets_clamped = false;

		// The three things a tile is worth, each written once, so the picture and the damage cannot drift.

		// When a tile is due: Chebyshev distance from the CASTER times beat_step_ms (4.45), plus the strike's
		// roll stagger (2026-09-07); clamped to the wire's u16 and flagged in the record.
		auto beat_offset_of_tile = [&](int tile_x, int tile_y, int roll_index = 0, int strike_step_ms = 0)
		{
			const int reach =
				game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(), tile_x, tile_y);
			const int ramped_ms = reach * spell.beat_step_ms;
			return strike_beat_offset_ms(ramped_ms, roll_index, strike_step_ms, offsets_clamped);
		};

		// Who stands here at the resolve: a beat's ANCHOR, never a hit list (spells.md 4.32). Cached per tile,
		// and never added to pending.anchored, which only the damage footprint fills.
		auto occupant_of_tile = [&](std::uint32_t packed, int tile_x, int tile_y) -> std::uint32_t
		{
			if (const auto cached = tile_anchors.find(packed); cached != tile_anchors.end())
			{
				return cached->second;
			}
			const client_session* anchor_player = player_at(session.map_name, tile_x, tile_y);
			const npc* anchor_npc =
				anchor_player == nullptr ? npc_at(session.map_name, tile_x, tile_y) : nullptr;
			const std::uint32_t anchor_id = anchor_player != nullptr ? anchor_player->entity.id()
			                                : anchor_npc != nullptr  ? anchor_npc->entity.id()
			                                                         : 0;
			tile_anchors.emplace(packed, anchor_id);
			return anchor_id;
		};

		// The one place a beat is pushed; it enforces only the cap, which bounds the VISUAL. The callers own
		// de-duplication (emit_beat_on_tile shares one tile set across both drawing modes).
		auto push_beat = [&](int tile_x, int tile_y, int offset_ms, std::uint32_t anchor_id)
		{
			if (beats.size() >= hb::shared::net::max_spell_beats)
			{
				beats_truncated = true;
				return;
			}
			hb::shared::net::spell_beat beat;
			beat.tile_x = static_cast<std::uint16_t>(tile_x);
			beat.tile_y = static_cast<std::uint16_t>(tile_y);
			beat.offset_ms = static_cast<std::uint16_t>(offset_ms);
			beat.variant = 0;
			beat.target_id = anchor_id;
			beats.push_back(beat);
		};
		auto emit_beat_on_tile = [&](std::uint32_t packed, int tile_x, int tile_y, int offset_ms,
		                             std::uint32_t anchor_id)
		{
			if (!beat_tiles.insert(packed).second)
			{
				return; // already drawn by an earlier outcome, in either mode
			}
			push_beat(tile_x, tile_y, offset_ms, anchor_id);
		};

		// A strike's beat is NOT de-duplicated (PM, 2026-09-07): the authored strike count is the sprite count,
		// and staggered strikes on one tile carry different offsets. It neither reads nor claims beat_tiles.
		auto emit_strike_beat = [&](int tile_x, int tile_y, int offset_ms, std::uint32_t anchor_id)
		{ push_beat(tile_x, tile_y, offset_ms, anchor_id); };

		// Weighted pick-one: one member per roll_group, resolved ONCE per cast before any tile is collected, so
		// a loser draws nothing. Weight 0 means never picked; spell_service warns at boot on an all-zero group.
		std::unordered_map<int, int> group_winner; // roll_group -> the winning spell_outcomes.id
		{
			std::map<int, int> group_weight; // ordered, so the log line reads in group order
			for (const spell_outcome_def& outcome : spell.outcomes)
			{
				if (outcome.roll_group != 0)
				{
					group_weight[outcome.roll_group] += std::max(0, outcome.roll_weight);
				}
			}
			for (const auto& [group, total] : group_weight)
			{
				if (total <= 0)
				{
					continue; // no member can be picked; every one of them is skipped below
				}
				// Only the ticket is random; the walk is a pure function the self-test drives exhaustively.
				const int winner = pick_roll_group_winner(spell.outcomes, group, m_roll.range(1, total));
				if (winner != 0)
				{
					group_winner[group] = winner;
				}
			}
		}

		for (std::size_t outcome_index = 0; outcome_index < spell.outcomes.size(); ++outcome_index)
		{
			const spell_outcome_def& outcome = spell.outcomes[outcome_index];
			if (outcome.roll_group != 0)
			{
				const auto winner = group_winner.find(outcome.roll_group);
				if (winner == group_winner.end() || winner->second != outcome.id)
				{
					if (!outcome_notes.empty())
					{
						outcome_notes += ", ";
					}
					outcome_notes += std::format("o{} {} NOT PICKED (group {})", outcome.ordinal,
					                             outcome_kind_name(outcome.kind), outcome.roll_group);
					continue;
				}
			}
			// Place a persistent ground field (ground_fields.md): no tiles and no beats - the cells stream as live
			// objects - so a field-only spell resolves with zero beats.
			if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::place_field)
			{
				// Not branched on (ground_fields.md 9): a zero-cell placement sends no notice after a passed cast;
				// place_ground_field logs it and the per-gate counts go in the note.
				std::string field_note;
				place_ground_field(session, spell, outcome, aim_x, aim_y, cast_id, now, field_note);
				if (!outcome_notes.empty())
				{
					outcome_notes += ", ";
				}
				outcome_notes += std::format("o{} place_field{}", outcome.ordinal, field_note);
				continue;
			}

			// Multi-strike (spells.md 4.48): rolled HERE only, the sole source for both beats and applications.
			// A single-strike outcome never enters this path.
			const bool multi_strike = is_multi_strike(outcome);
			strikes.clear();
			int strikes_off_map = 0;
			tiles.clear();
			tile_sources.clear();
			if (multi_strike)
			{
				roll_strike_points(session, outcome, aim_x, aim_y, cast_map, strikes, strikes_off_map);
				collect_strike_footprint(strikes, outcome.radius,
				                         multi_strike_anchor(session, outcome, aim_x, aim_y),
				                         outcome.scatter_radius, tiles, tile_sources);
			}
			else
			{
				// One strike, roll 0; the collector fills tile_sources since only it knows direct from splash.
				collect_outcome_tiles(session, spell, outcome, aim_x, aim_y, tiles, tile_sources);
			}
			tiles_collected += static_cast<int>(tiles.size());
			// Impact tiles, for the record: "9 tiles, 9 direct" on a radius-1 outcome means the split did not apply.
			const auto direct_tiles = std::count_if(tile_sources.begin(), tile_sources.end(),
			                                        [](const tile_source& source) { return source.direct; });

			// Beats drawn AHEAD of the tile sweep (volley, single_at_aim), so the cap cannot turn them away after a
			// wide per_tile outcome; per_tile draws inside the sweep.
			std::string aim_beat_note(beat_mode_note(outcome.beat_mode));
			if (multi_strike)
			{
				// One beat per strike (PM, 2026-09-07; spells.md 4.48), staggered by the authored strike_step_ms.
				// Mode 0 draws nothing, mode 2 is ignored (logged), mode 3 is what this already does.
				std::string_view drawn_note = " UNDRAWN";
				if (outcome.beat_mode != beat_draw_mode::none && cast_map != nullptr)
				{
					for (const strike_point& strike : strikes)
					{
						// Two strikes on one tile are two beats: the stagger gives them different offsets.
						const std::uint32_t packed_strike = pack_tile_key(strike.tile.x, strike.tile.y);
						emit_strike_beat(strike.tile.x, strike.tile.y,
						                 beat_offset_of_tile(strike.tile.x, strike.tile.y, strike.roll_index,
						                                     outcome.strike_step_ms),
						                 occupant_of_tile(packed_strike, strike.tile.x, strike.tile.y));
					}
					drawn_note = outcome.beat_mode == beat_draw_mode::single_at_aim
					                 ? " (emits_beats 2 IGNORED - a volley is not one beat at the aim)"
					                 : std::string_view();
				}
				// Where the strikes landed, and the damage box max(scatter, splash), so a stacked hit is readable.
				aim_beat_note = std::format(" | {} strikes at {} scatter {} splash {} box {} step {} ms{}{}",
				                            strikes.size(), strike_list_note(strikes, outcome.strike_step_ms),
				                            outcome.scatter_radius, outcome.radius,
				                            strike_box_radius(outcome.scatter_radius, outcome.radius),
				                            outcome.strike_step_ms,
				                            strikes_off_map > 0
				                                ? std::format(" ({} off-map)", strikes_off_map)
				                                : std::string(),
				                            drawn_note);
			}
			else if (outcome.beat_mode == beat_draw_mode::single_at_aim)
			{
				// Mode 2: one beat at the RESOLVED aim (spells.md 4.42), outside the tile loop since the aim may
				// not be in the footprint. Off-map draws nothing; an empty aim draws with anchor 0.
				if (cast_map == nullptr || !cast_map->in_bounds(aim_x, aim_y))
				{
					aim_beat_note = " ONE-BEAT-AT-AIM (aim off-map, nothing drawn)";
				}
				else
				{
					const std::uint32_t packed_aim = pack_tile_key(aim_x, aim_y);
					const int aim_offset_ms = beat_offset_of_tile(aim_x, aim_y);
					const std::uint32_t aim_anchor_id = occupant_of_tile(packed_aim, aim_x, aim_y);
					// Read before the emit: "already drawn" is fine, "lost to the cap" is a visual/damage mismatch.
					const bool aim_already_drawn = beat_tiles.find(packed_aim) != beat_tiles.end();
					const std::size_t beats_before = beats.size();
					emit_beat_on_tile(packed_aim, aim_x, aim_y, aim_offset_ms, aim_anchor_id);
					if (aim_already_drawn)
					{
						aim_beat_note = " ONE-BEAT-AT-AIM (aim already drawn)";
					}
					else if (beats.size() == beats_before)
					{
						aim_beat_note = " ONE-BEAT-AT-AIM (aim beat lost to the cap)";
					}
				}
			}

			// A corridor's pushed and distinct tile counts (PM, 2026-09-07): their ratio is the overlap that rolls
			// a spine target several times. Built for corridors only.
			std::string corridor_note;
			if (!multi_strike && static_cast<game::outcome_target>(outcome.target) ==
			                         game::outcome_target::line_caster_to_target)
			{
				std::unordered_set<std::uint32_t> distinct_tiles;
				distinct_tiles.reserve(tiles.size());
				for (const hb::shared::game::tile_coord& tile : tiles)
				{
					distinct_tiles.insert(pack_tile_key(tile.x, tile.y));
				}
				corridor_note = std::format(" | corridor steps {}..{} width {} splash {} -> {} distinct",
				                            std::max(1, spell.line_start_tiles), spell.line_length_tiles,
				                            std::max(0, spell.line_width_tiles), outcome.radius,
				                            distinct_tiles.size());
			}

			// The direct/splash split, on a damage outcome only (the one kind that reads it). Labelled splash_pct,
			// since "splash" alone already means spell_outcomes.radius in this line.
			const std::string splash_note =
				static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::damage
					? std::format(" | splash_pct {} ({} of {} tiles direct)", outcome.splash_damage_pct,
					              direct_tiles, tiles.size())
					: std::string();

			if (!outcome_notes.empty())
			{
				outcome_notes += ", ";
			}
			// The drawing mode is stated, so "it did nothing" and "it drew once" are answerable here (4.42).
			outcome_notes += std::format("o{} {}/{} tiles {}{}{}{}{}", outcome.ordinal,
			                             outcome_kind_name(outcome.kind), outcome_target_name(outcome.target),
			                             tiles.size(), corridor_note, splash_note, aim_beat_note,
			                             outcome.roll_group != 0
			                                 ? std::format(" PICKED (group {})", outcome.roll_group)
			                                 : std::string());

			// Indexed: tiles and tile_sources are filled in lockstep, so one subscript reads both.
			for (std::size_t tile_index = 0; tile_index < tiles.size(); ++tile_index)
			{
				const hb::shared::game::tile_coord& tile = tiles[tile_index];
				const tile_source& source = tile_sources[tile_index];
				const int tile_roll = source.strike_index;
				if (cast_map == nullptr || !cast_map->in_bounds(tile.x, tile.y))
				{
					++tiles_off_map;
					continue;
				}
				// One offset for the beat and the application (4.4a): ramp by distance from the caster, plus the
				// strike's stagger, gated on multi_strike so a stray step on a single-strike row stays inert.
				const int offset_ms =
					beat_offset_of_tile(tile.x, tile.y, tile_roll, multi_strike ? outcome.strike_step_ms : 0);
				const std::uint32_t packed = pack_tile_key(tile.x, tile.y);
				const std::uint32_t anchor_id = occupant_of_tile(packed, tile.x, tile.y);
				if (anchor_id != 0)
				{
					// The instant-resolution target set, for the record only: compared at retirement for walk-in/out.
					pending.anchored.insert(anchor_id);
				}

				// Per_tile draws every tile, direct_only only impact tiles; other modes skip without claiming the
				// tile. The DAMAGE does not follow the picture: every tile is scheduled below, whatever the mode.
				if (!multi_strike && beat_mode_draws_tile(outcome.beat_mode, source.direct))
				{
					emit_beat_on_tile(packed, tile.x, tile.y, offset_ms, anchor_id);
				}

				// The application, for EVERY in-bounds tile: an empty tile may hold a creature when the beat lands.
				// Corridor overlaps are deliberate re-rolls (collect_line_tiles).
				scheduled_application application;
				application.outcome_index = outcome_index;
				application.tile_x = tile.x;
				application.tile_y = tile.y;
				application.offset_ms = locked ? 0 : offset_ms;
				// Which strike threw it, kept even when locked: the per-strike hit cap is about the projectile.
				application.strike_index = tile_roll;
				// Impact or splash, settled here: the footprint that could answer is gone by the beat.
				application.direct = source.direct;
				pending.applications.push_back(application);
			}
		}

		// Stable: ties keep outcome-ordinal order, so damage lands before a freeze on one tile.
		std::stable_sort(pending.applications.begin(), pending.applications.end(),
		                 [](const scheduled_application& left, const scheduled_application& right)
		                 { return left.offset_ms < right.offset_ms; });
		const int schedule_span_ms =
			pending.applications.empty() ? 0 : pending.applications.back().offset_ms;
		// aim_note carries the target resolution (spells.md 4.56).
		pending.schedule_note = std::format(
			"aim ({},{}) map '{}'{} | outcomes {} [{}] | tiles {} off-map {} | beats {}/{}{} | ramp {} ms/tile | "
			"schedule {} over {} ms{}{}",
			aim_x, aim_y, session.map_name, aim_note, spell.outcomes.size(), outcome_notes, tiles_collected,
			tiles_off_map, beats.size(), hb::shared::net::max_spell_beats,
			beats_truncated ? " CAP REACHED" : "", spell.beat_step_ms, pending.applications.size(),
			schedule_span_ms, offsets_clamped ? " OFFSET CEILING" : "",
			locked ? " LOCKED (retarget_each_tick 0)" : "");

		// One resolve broadcast carrying the whole beat schedule (spells.md 4.18), before the first beat lands.
		// Per-observer culling (4.24) is not implemented: every spell stays inside the render radius.
		hb::shared::net::spell_cast_resolved resolved;
		resolved.cast_id = cast_id;
		resolved.caster_id = caster_id;
		resolved.spell_id = static_cast<std::uint16_t>(spell.id);
		resolved.origin_x = static_cast<std::uint16_t>(std::max(0, static_cast<int>(session.entity.tile_x())));
		resolved.origin_y = static_cast<std::uint16_t>(std::max(0, static_cast<int>(session.entity.tile_y())));
		resolved.direction = session.entity.facing();
		// The RESOLVED aim (after 4.56), the same one that built the beats; the client anchors to it.
		resolved.aim_x = static_cast<std::uint16_t>(std::max(0, aim_x));
		resolved.aim_y = static_cast<std::uint16_t>(std::max(0, aim_y));
		resolved.beats = std::move(beats);
		broadcast_to_observers_of(caster_id, resolved.serialize(), true);

		session.cast_spell_id = 0;
		session.cast_target_id = 0;
		session.cast_id = 0;

		m_pending_casts.push_back(std::move(pending));
		if (locked)
		{
			// resolved now, before anything can move: the whole footprint is judged at the firing instant
			advance_pending_casts(now);
		}
	}

	double world_runtime::step_occupancy(int dest_x, int dest_y, int from_x, int from_y, double started,
	                                     double ends, int x, int y, double now)
	{
		namespace game = hb::shared::game;

		// p, progress through the step. A zero or elapsed window is SETTLED, the safe default; the server keeps
		// its own step clock because the client-side slide is render-only (entity.h:88).
		const double span = ends - started;
		const double progress = span > 0.0 ? std::clamp((now - started) / span, 0.0, 1.0) : 1.0;
		if (x == dest_x && y == dest_y)
		{
			// the tile being ENTERED - or simply STOOD ON, which is the same statement with p = 1
			return progress;
		}
		// The origin half of the straddle, guarded on the clock and on adjacency (a warp must not leave one).
		if (progress >= 1.0 || x != from_x || y != from_y)
		{
			return 0.0;
		}
		if (game::chebyshev_distance(from_x, from_y, dest_x, dest_y) != 1)
		{
			return 0.0;
		}
		// p + (1 - p) == 1: a graze is neither an exploit nor a double charge (spells.md 4.4b).
		return 1.0 - progress;
	}

	void world_runtime::collect_tile_occupants(const std::string& map_name, int x, int y, double now,
	                                           std::vector<tile_occupancy>& occupants)
	{
		occupants.clear();
		for (client_session& client : m_clients)
		{
			if (!client.entered || client.dead || client.map_name != map_name)
			{
				continue;
			}
			const double share =
				step_occupancy(client.entity.tile_x(), client.entity.tile_y(), client.step_from_x,
				               client.step_from_y, client.last_move_seconds, client.settled_at_seconds, x, y, now);
			if (share > 0.0)
			{
				occupants.push_back(tile_occupancy{&client, nullptr, share});
			}
		}
		for (const std::uint32_t id : m_activity.roster_of(map_id_of(map_name)))
		{
			npc* listed = find_npc(id);
			if (listed == nullptr || listed->dead)
			{
				continue;
			}
			npc& subject = *listed;
			// a creature's step is its GLIDE (step_interval), not the move cadence with its rest
			const double share = step_occupancy(subject.entity.tile_x(), subject.entity.tile_y(),
			                                    subject.step_from_x, subject.step_from_y,
			                                    subject.step_started_seconds,
			                                    subject.step_started_seconds + subject.step_interval, x, y, now);
			if (share > 0.0)
			{
				occupants.push_back(tile_occupancy{nullptr, &subject, share});
			}
		}
	}

	world_runtime::client_session* world_runtime::dead_player_at(const std::string& map_name, int x, int y)
	{
		// The complement of player_at (every other caller wants the living). A corpse holds exactly one tile.
		for (client_session& session : m_clients)
		{
			if (session.entered && session.dead && session.map_name == map_name &&
			    session.entity.tile_x() == x && session.entity.tile_y() == y)
			{
				return &session;
			}
		}
		return nullptr;
	}

	void world_runtime::advance_pending_casts(double now)
	{
		// Indexed, not ranged: an index survives a reallocation where a reference would not.
		for (std::size_t index = 0; index < m_pending_casts.size(); ++index)
		{
			pending_cast& pending = m_pending_casts[index];
			while (!pending.abandoned && pending.next < pending.applications.size())
			{
				const scheduled_application& application = pending.applications[pending.next];
				if (now < pending.started_at + application.offset_ms / units::milliseconds_per_second)
				{
					break; // sorted by offset, so the first one that is not due ends the drain
				}
				// The caster is found by id per beat, never held: dead or warped, the beats land on the cast's map;
				// gone, the rest is abandoned, since a null caster cannot be branded for a kill.
				client_session* caster = find_session(pending.caster_id);
				if (caster == nullptr)
				{
					pending.abandoned = true;
					break;
				}
				apply_spell_beat(pending, application, *caster, now);
				++pending.next;
			}
		}

		// The record, one line per retiring cast: sweep, off-map, cap truncation, and every victim's outcome.
		for (const pending_cast& pending : m_pending_casts)
		{
			if (!pending.abandoned && pending.next < pending.applications.size())
			{
				continue;
			}
			// Walk-outs: anchored at the resolve but never reached (4.4a), stated rather than inferred.
			std::string walked_out;
			for (const std::uint32_t anchored_id : pending.anchored)
			{
				if (pending.found.contains(anchored_id))
				{
					continue;
				}
				walked_out += walked_out.empty() ? std::format("{}", anchored_id) : std::format(",{}", anchored_id);
			}
			log::debug("spell resolve: caster {} '{}' cast {} {}{} | victims: {}{}{}", pending.caster_id,
			           pending.spell.spell_name, pending.cast_id, pending.schedule_note,
			           pending.abandoned
			               ? std::format(" | ABANDONED after {}/{} (caster gone)", pending.next,
			                             pending.applications.size())
			               : std::string(),
			           pending.victim_notes.empty() ? std::string("none") : pending.victim_notes,
			           pending.victim_notes_dropped > 0
			               ? std::format(" (+{} more not shown)", pending.victim_notes_dropped)
			               : std::string(),
			           walked_out.empty() ? std::string()
			                              : std::format(" | WALKED-OUT (anchored, never reached): {}", walked_out));
		}
		std::erase_if(m_pending_casts, [](const pending_cast& pending)
		              { return pending.abandoned || pending.next >= pending.applications.size(); });
	}

	void world_runtime::apply_spell_beat(pending_cast& pending, const scheduled_application& application,
	                                     client_session& caster, double now)
	{
		namespace game = hb::shared::game;

		const spell_definition& spell = pending.spell;
		const spell_outcome_def& outcome = spell.outcomes[application.outcome_index];
		const std::uint32_t caster_id = pending.caster_id;

		const auto note_victim = [this, &pending](const std::string& note)
		{
			this->note_victim(pending, note);
		};

		// create_item on the caster or a target entity grants to the bag (below); on a tile or area it places on
		// the ground, on an EMPTY tile too (1999 Create Food, Game.cpp:19282), so it resolves before the loop.
		const bool grants_to_bag = outcome.target == static_cast<int>(game::outcome_target::caster) ||
		                           outcome.target == static_cast<int>(game::outcome_target::target_entity);
		if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::create_item && !grants_to_bag)
		{
			const std::string tile_label =
				std::format("tile ({},{}) o{} +{}ms", application.tile_x, application.tile_y, outcome.ordinal,
				            application.offset_ms);
			const item_definition* def = m_items.definition_of(outcome.item_id);
			const game::map_data* map = m_maps.map_of(pending.map_name);
			if (def == nullptr)
			{
				note_victim(std::format("{} skip create_item {} not in the item catalog", tile_label,
				                        outcome.item_id));
			}
			else if (map == nullptr || !map->is_walkable(application.tile_x, application.tile_y))
			{
				// The 1999 guard: an item is created only where a body could stand (not the aim rule of 2026-09-06).
				note_victim(std::format("{} skip create_item - tile is not walkable", tile_label));
			}
			else
			{
				// No owner, so no owner window: a conjured item is free for all, and its row belongs to nobody.
				write_unit conjured = atomic_unit(unit_ground_conjure);
				const std::uint32_t placed =
					spawn_ground_item(pending.map_name, application.tile_x, application.tile_y, *def,
					                  outcome.quantity, def->max_durability, std::nullopt, conjured);
				if (!conjured.ops.empty())
				{
					m_persistence.enqueue(std::move(conjured));
				}
				note_victim(placed != 0 ? std::format("{} create_item '{}' x{} on the ground (instance {})",
				                                      tile_label, def->item_name, outcome.quantity, placed)
				                        : std::format("{} skip create_item '{}' - tile stack is full",
				                                      tile_label, def->item_name));
				if (placed != 0)
				{
					// Audited at info: an item from nothing leaves no other trace.
					log::info("spell audit: caster {} CREATED {}x '{}' on the ground at {} ({},{}) via '{}' "
					          "cast {} (instance {})",
					          caster_id, outcome.quantity, def->item_name, pending.map_name, application.tile_x,
					          application.tile_y, spell.spell_name, pending.cast_id, placed);
				}
			}
			return; // a ground placement has no per-occupant half; nothing below applies to it
		}

		// Summon (empty tile) and resurrect (a corpse the occupant walk skips) resolve above the loop and roll
		// no chance_pct (no 1999 resist on resurrect, Game.cpp:19965). The label is built lazily.
		const auto tile_label_of = [&application, &outcome]
		{
			return std::format("tile ({},{}) o{} +{}ms", application.tile_x, application.tile_y,
			                   outcome.ordinal, application.offset_ms);
		};
		// Possession (spells.md 4.50 item 29): a remote pickup, on the tile whoever stands there (user). No
		// chance roll; the caster is always the taker.
		if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::steal_ground_item)
		{
			const std::string tile_label = tile_label_of();
			std::string detail;
			const bool took = take_top_ground_item(caster, pending.map_name, application.tile_x,
			                                       application.tile_y, true, detail);
			note_victim(std::format("{} possession: {}", tile_label, detail));
			if (took)
			{
				// Audited at info: an item changed hands by spell, so the log must say whose.
				log::info("spell audit: caster {} POSSESSED the top ground item at {} ({},{}) via '{}' cast {}",
				          caster_id, pending.map_name, application.tile_x, application.tile_y, spell.spell_name,
				          pending.cast_id);
			}
			return; // a tile theft has no per-occupant half
		}
		if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::summon)
		{
			const std::string tile_label = tile_label_of();
			std::string summon_note;
			// The aim is not passed (user, 2026-09-08): the creature lands on a free tile near the SUMMONER.
			const npc* placed = summon_creature(caster, outcome, pending.map_name, now, summon_note);
			note_victim(std::format("{} summon {}", tile_label, summon_note));
			if (placed != nullptr)
			{
				// Audited at info, naming the tile the body actually entered on (not the aim, since 2026-09-08).
				log::info("spell audit: caster {} SUMMONED '{}' (creature {}) on '{}' ({},{}) via '{}' cast {} "
				          "- guid {}, {}/{} summons alive",
				          caster_id, placed->internal_name, placed->creature_id, pending.map_name,
				          placed->entity.tile_x(), placed->entity.tile_y(), spell.spell_name, pending.cast_id,
				          placed->entity.id(), live_summon_count(caster.character_id),
				          m_combat.spells.summon_max_per_caster);
			}
			return;
		}
		if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::resurrect)
		{
			const std::string tile_label = tile_label_of();
			client_session* body = dead_player_at(pending.map_name, application.tile_x, application.tile_y);
			if (body == nullptr)
			{
				// Not a notice: the cast passed its gates, so a late refusal would read as a bug (ground_fields.md 9).
				note_victim(std::format("{} resurrect - no body on the tile", tile_label));
				return;
			}
			if (!may_resurrect(caster_id, pending.map_name, body->entity.id(), body->map_name, body->dead,
			                   body->entered))
			{
				note_victim(std::format("{} resurrect refused on player {}", tile_label, body->entity.id()));
				return;
			}
			offer_resurrection(*body, caster, now);
			note_victim(std::format("{} resurrect OFFERED to player {} ('{}'), {:.0f}s to answer", tile_label,
			                        body->entity.id(), body->name,
			                        static_cast<double>(m_combat.spells.resurrect_offer_ms) /
			                            units::milliseconds_per_second));
			return;
		}

		// Who is on this tile now: a moving entity is on two tiles, each with its share (spells.md 4.4b).
		std::vector<tile_occupancy> occupants;
		collect_tile_occupants(pending.map_name, application.tile_x, application.tile_y, now, occupants);

		// Is this an attack (spells.md 4.58)? A property of the cast, answered once.
		const bool offensive = spell.category == static_cast<int>(game::spell_category::offensive);

		for (const tile_occupancy& who : occupants)
		{
			client_session* victim_player = who.player;
			npc* victim_npc = who.creature;
			const std::uint32_t victim_id =
				victim_player != nullptr ? victim_player->entity.id() : victim_npc->entity.id();
			// The common prefix of every victim note; the hit-cap block below appends its budget answer to it.
			pending.found.insert(victim_id);
			std::string label =
				std::format("{} {} ({},{}) o{} +{}ms x{:.2f}{}", victim_player != nullptr ? "player" : "npc",
				            victim_id, application.tile_x, application.tile_y, outcome.ordinal,
				            application.offset_ms, who.share,
				            pending.anchored.contains(victim_id) ? "" : " WALKED-IN");
			// The graze (spells.md 4.4b) scales damage magnitude only, rounded with no floor. A restore or grant is
			// not a graze: it pays in full, once, on the entity's LOGICAL tile (the slide is render-only).
			const bool on_logical_tile =
				(victim_player != nullptr ? victim_player->entity.tile_x() : victim_npc->entity.tile_x()) ==
					application.tile_x &&
				(victim_player != nullptr ? victim_player->entity.tile_y() : victim_npc->entity.tile_y()) ==
					application.tile_y;

			// The caster in their own spell (spells.md 4.58): skipped if the spell cannot target self, or safe mode
			// is on and the outcome HARMS (outcome_harms_subject) - not by category, which broke self-Cancellation.
			const status_effect_definition* named_status =
				static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::apply_status
					? m_spells.status_of(outcome.status_effect_id)
					: nullptr;
			// An unknown status row reads as an affliction: the safe direction for the caster.
			const bool self_harm = outcome_harms_subject(outcome.kind,
			                                             named_status == nullptr || !named_status->positive);
			if (victim_id == caster_id && (!spell.can_target_self || (self_harm && pending.safe_attack)))
			{
				note_victim(std::format("{} skip self (can_target_self {}, safe_attack {}, harms {})", label,
				                        spell.can_target_self ? 1 : 0, pending.safe_attack ? 1 : 0,
				                        self_harm ? 1 : 0));
				continue;
			}

			// Permission per victim via attack_permission_of, the attacker as snapshotted at the cast. needs_force
			// is skipped under safe mode or !can_target_friendly (4.58); forbidden always is.
			if (offensive && victim_id != caster_id)
			{
				const game::attack_permission permission = game::attack_permission_of(
					pending.caster_identity,
					victim_player != nullptr ? game::identity_of_player(victim_player->entity)
					                         : game::identity_of_creature(victim_npc->entity),
					m_combat.pvp);
				if (permission == game::attack_permission::forbidden ||
				    (permission == game::attack_permission::needs_force &&
				     (pending.safe_attack || !spell.can_target_friendly)))
				{
					// the permission value: forbidden and needs_force are two different causes
					note_victim(std::format("{} skip permission={} (safe_attack {}, can_target_friendly {})",
					                        label, attack_permission_name(permission),
					                        pending.safe_attack ? 1 : 0, spell.can_target_friendly ? 1 : 0));
					continue;
				}
			}

			// Hit caps (user, 2026-09-07) count DAMAGE only, so they sit above the switch (a refusal must
			// `continue`) and are gated on the kind. Heal/restore/create spend nothing; 0 means uncapped.
			const bool spends_hit_budget =
				static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::damage;
			if (spends_hit_budget)
			{
				// Counted on the pending cast (across every beat); a straddled target spends two partials (4.4b).
				int& taken = pending.hits_this_tick[victim_id];
				if (spell.max_hits_per_target_per_tick > 0 && taken >= spell.max_hits_per_target_per_tick)
				{
					note_victim(std::format("{} skip hit cap per_tick {} (taken {})", label,
					                        spell.max_hits_per_target_per_tick, taken));
					continue;
				}
				if (spell.max_hits_per_target_total > 0 && taken >= spell.max_hits_per_target_total)
				{
					note_victim(std::format("{} skip hit cap total {} (taken {})", label,
					                        spell.max_hits_per_target_total, taken));
					continue;
				}
				// The per-strike cap (user, 2026-09-07): a budget per (outcome, strike, victim), under the two
				// cast-wide caps; the tightest wins.
				int& taken_this_strike = pending.hits_this_strike[pack_strike_key(
					application.outcome_index, application.strike_index, victim_id)];
				if (spell.max_hits_per_target_per_strike > 0 &&
				    taken_this_strike >= spell.max_hits_per_target_per_strike)
				{
					note_victim(std::format("{} skip hit cap per_strike {} (strike {} taken {})", label,
					                        spell.max_hits_per_target_per_strike, application.strike_index,
					                        taken_this_strike));
					continue;
				}
				// Charged before the resist roll: a resisted hit still reached you and still costs.
				++taken;
				++taken_this_strike;
				// Stamped on every line this application writes, so a cap is readable.
				label += std::format(" hit #{}", taken);
			}
			else
			{
				// Stamped too, so "cap 3, four outcomes landed" reads as the answer, not a failed cap.
				label += " NOT-A-HIT";
			}

			// A leash-pulled creature evades harm from outside its spawn leash (HB-0272): damage says so every
			// time, a rider once per victim per cast - the immune rule.
			if (victim_npc != nullptr && self_harm && strike_evaded(*victim_npc, caster_id))
			{
				const bool first_word = pending.announced_evaded.insert(victim_id).second;
				if (spends_hit_budget || first_word)
				{
					announce_evaded(pending.cast_id, caster_id, victim_id, spell.id, spell.element, application.direct);
				}
				note_victim(std::format("{} EVADED - leash pull", label));
				continue;
			}

			// Per-target chance roll: the 1999 resist check, as data (chance_pct); a failure is a resisted hit.
			const bool resisted = outcome.chance_pct < outcome_chance_certain_pct &&
			                      m_roll.range(1, outcome_chance_certain_pct) > outcome.chance_pct;

			switch (static_cast<game::outcome_kind>(outcome.kind))
			{
			case game::outcome_kind::damage:
				resolve_damage_outcome(pending, application, caster, spell, outcome, victim_player, victim_npc, victim_id,
				                       caster_id, label, resisted, who.share, now);
				break;
			case game::outcome_kind::heal:
				resolve_heal_outcome(pending, application, caster, spell, outcome, victim_player, victim_npc, victim_id,
				                     caster_id, label, resisted, who.share, now);
				break;
			case game::outcome_kind::apply_status:
				resolve_apply_status_outcome(pending, application, caster, spell, outcome, victim_player, victim_npc, victim_id,
				                             caster_id, label, resisted, who.share, now);
				break;
			case game::outcome_kind::remove_status:
				resolve_remove_status_outcome(pending, application, spell, outcome, victim_player, victim_npc, victim_id,
				                              caster_id, label, resisted, now);
				break;
			case game::outcome_kind::restore_pool:
				resolve_restore_pool_outcome(pending, application, caster, spell, outcome, victim_player, victim_npc, victim_id,
				                             caster_id, label, resisted, on_logical_tile, now);
				break;
			case game::outcome_kind::drain_pool:
				resolve_drain_pool_outcome(pending, application, spell, outcome, victim_player, victim_npc, victim_id, caster_id,
				                           label, resisted, who.share);
				break;
			case game::outcome_kind::teleport:
				resolve_teleport_outcome(pending, application, spell, victim_player, victim_id, caster_id, label, resisted,
				                         on_logical_tile);
				break;
			case game::outcome_kind::scan_vitals:
				resolve_scan_vitals_outcome(pending, application, caster, spell, victim_player, victim_npc, victim_id, caster_id,
				                            label, resisted);
				break;
			case game::outcome_kind::damage_durability:
				resolve_damage_durability_outcome(pending, application, spell, outcome, victim_player, victim_id, caster_id,
				                                  label, resisted, on_logical_tile);
				break;
			case game::outcome_kind::create_item:
				resolve_create_item_grant_outcome(pending, application, spell, outcome, victim_player, victim_id, caster_id,
				                                  label, resisted, on_logical_tile);
				break;
			case game::outcome_kind::none:
				// Cosmetic (spells.md 4.50 item 4): draws and applies nothing, by design. Its own case so the
				// default's "no resolver" never fires on it; the beat was emitted at schedule time.
				break;
			default:
				// Only satiate_hunger (item-only) or a newer hb_world's code reach here, both refused by the boot
				// validator; the tile-level kinds return before the loop.
				log::debug("spells: '{}' outcome {} kind {} has no resolver", spell.spell_name, outcome.id,
				           outcome.kind);
				note_victim(std::format("{} skip kind {} has no resolver", label,
				                        outcome_kind_name(outcome.kind)));
				break;
			}
		}
	}

	void world_runtime::note_victim(pending_cast& pending, const std::string& note)
	{
		note_victim(pending.victim_notes, pending.victim_notes_kept, pending.victim_notes_dropped, note);
	}

	void world_runtime::note_victim(std::string& victim_notes, int& notes_kept, int& notes_dropped,
	                                const std::string& note)
	{
		if (notes_kept >= spell_debug_max_victim_notes)
		{
			++notes_dropped;
			return;
		}
		if (!victim_notes.empty())
		{
			victim_notes += "; ";
		}
		victim_notes += note;
		++notes_kept;
	}

	void world_runtime::resolve_damage_outcome(pending_cast& pending, const scheduled_application& application,
	                                           client_session& caster, const spell_definition& spell,
	                                           const spell_outcome_def& outcome, client_session* victim_player,
	                                           npc* victim_npc, std::uint32_t victim_id, std::uint32_t caster_id,
	                                           const std::string& label, bool resisted, double occupancy_share,
	                                           double now)
	{
		namespace game = hb::shared::game;

		const int rolled = resisted ? 0 : roll_outcome_magnitude(outcome, pending.caster_stats);
		// Order: caster output scale (4.50 item 18) -> splash_pct (user, 2026-09-07) -> graze -> the victim's
		// protection; splash scales this roll, never re-rolls. Aspects are the resolve-time copy (0112).
		const double output_scale = catalog_damage_output_scale(m_spells, caster.statuses, spell.aspects);
		const int rolled_output = scale_damage_output(rolled, output_scale);
		const int splashed = application.direct
			                     ? rolled_output
			                     : splash_scaled_magnitude(rolled_output, outcome.splash_damage_pct);
		const int grazed = graze_paid(splashed, occupancy_share);
		// Magic mitigation (spells.md 4.39): statuses only, never armour, rounded with no floor so an authored
		// 100 is total immunity (legacy world 0078).
		const std::vector<active_status>& victim_statuses =
			victim_player != nullptr ? victim_player->statuses : victim_npc->statuses;
		// The same aspect set on the victim's side (0112): one ward row on an element covers every spell of it.
		const double magic_scale = catalog_protection_scale(m_spells, victim_statuses, spell.aspects);
		const bool immune = !resisted && magic_scale <= 0.0;
		const int amount = protection_scaled_damage(grazed, magic_scale);
		// Experience follows the payload, per application (0084): a splash that is not full payload hands a
		// source with the id but no session, so aggro works and the kill pays nothing (1999).
		const health_source source =
			outcome.grants_experience && takes_full_payload(outcome.splash_damage_pct, application.direct)
				? struck_by(caster)
				: health_source{nullptr, caster_id};
		// The pool before the blow, so the record states the applied delta, not the roll.
		const int hp_before =
			victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
		bool killed = false;
		if (victim_player != nullptr)
		{
			// a player victim always gets the caster's session, so a splash kill is still judged
			killed = apply_health_delta(*victim_player, -amount, health_source{&caster, caster_id},
			                            nullptr, now);
		}
		else
		{
			killed = apply_health_delta(*victim_npc, -amount, source, nullptr, now);
		}
		const int hp_after =
			victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
		// Direct or splash, with the roll before and after the cut, so "why did I take 2" reads left to right.
		const std::string splash_label =
			application.direct ? std::string(" direct")
			                   : std::format(" splash {}%", outcome.splash_damage_pct);
		const std::string splash_cut =
			application.direct ? std::string() : std::format(" -> {}", splashed);
		// The output scale, printed only when it moved something.
		const std::string output_cut =
			output_scale == hb::shared::game::damage_modifier_factor_normal
				? std::string()
				: std::format(" output x{:.2f} -> {}", output_scale, rolled_output);
		note_victim(pending, std::format("{} damage{} rolled {}{}{} grazed {} magic x{:.2f} paid {}{}{} hp "
		                        "{}->{} (applied {}){}",
		                        label, splash_label, rolled, output_cut, splash_cut, grazed, magic_scale,
		                        amount, resisted ? " resisted" : "", immune ? " IMMUNE" : "", hp_before,
		                        hp_after, hp_before - hp_after, killed ? " KILLED" : ""));
		hb::shared::net::spell_hit hit;
		hit.cast_id = pending.cast_id;
		hit.caster_id = caster_id;
		hit.target_id = victim_id;
		hit.spell_id = static_cast<std::uint16_t>(spell.id);
		hit.element = static_cast<std::uint8_t>(spell.element);
		// Three different zeroes: a failed roll is resisted, a ward to nothing is immune, the rest landed.
		hit.result = static_cast<std::uint8_t>(resisted  ? game::spell_hit_result::resisted
		                                       : immune ? game::spell_hit_result::immune
		                                                : game::spell_hit_result::landed);
		hit.killed = killed ? 1 : 0;
		// Direct or splash, for the client's smaller splash number (user, 2026-09-07); from the application,
		// never inferred from the amount.
		hit.splash = application.direct ? 0 : 1;
		hit.amount = amount;
		broadcast_spell_hit(hit);
		if (immune)
		{
			// This cast has said "immune" for this victim, so its status rider will not say it again.
			pending.announced_immune.insert(victim_id);
		}
		return;
	}

	void world_runtime::resolve_heal_outcome(pending_cast& pending, const scheduled_application& application,
	                                         client_session& caster, const spell_definition& spell,
	                                         const spell_outcome_def& outcome, client_session* victim_player,
	                                         npc* victim_npc, std::uint32_t victim_id, std::uint32_t caster_id,
	                                         const std::string& label, bool resisted, double occupancy_share, double now)
	{
		namespace game = hb::shared::game;

		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} heal resisted", label));
			return;
		}
		const int amount = graze_paid(roll_outcome_magnitude(outcome, pending.caster_stats), occupancy_share);
		// Announce what was actually restored, not the roll (a full target drew "+34", user 2026-09-06). Still
		// sent at 0: the client draws no number for it.
		const int hp_before =
			victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
		if (victim_player != nullptr)
		{
			apply_health_delta(*victim_player, amount, health_source{&caster, caster_id}, nullptr, now);
		}
		else
		{
			apply_health_delta(*victim_npc, amount, health_source{&caster, caster_id}, nullptr, now);
		}
		const int hp_after =
			victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
		const int restored = hp_after - hp_before;
		note_victim(pending, std::format("{} heal {} (applied {}) hp {}->{}", label, amount, restored, hp_before,
		                        hp_after));
		hb::shared::net::spell_hit hit;
		hit.cast_id = pending.cast_id;
		hit.caster_id = caster_id;
		hit.target_id = victim_id;
		hit.spell_id = static_cast<std::uint16_t>(spell.id);
		hit.element = static_cast<std::uint8_t>(spell.element);
		hit.result = static_cast<std::uint8_t>(game::spell_hit_result::landed);
		hit.killed = 0;
		// splash stays 0: the falloff is scoped to the damage kind, so a heal is never a splash hit.
		hit.amount = -restored; // healing rides as a NEGATIVE amount (4.32)
		broadcast_spell_hit(hit);
		return;
	}

	void world_runtime::resolve_apply_status_outcome(pending_cast& pending, const scheduled_application& application,
	                                                 client_session& caster, const spell_definition& spell,
	                                                 const spell_outcome_def& outcome, client_session* victim_player,
	                                                 npc* victim_npc, std::uint32_t victim_id, std::uint32_t caster_id,
	                                                 const std::string& label, bool resisted, double occupancy_share,
	                                                 double now)
	{
		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} status {} resisted", label, outcome.status_effect_id));
			return;
		}
		const status_effect_definition* status = m_spells.status_of(outcome.status_effect_id);
		if (status == nullptr)
		{
			note_victim(pending, std::format("{} skip status {} not in catalog", label,
			                        outcome.status_effect_id));
			return;
		}
		// A corpse takes no status: damage (ordinal 1) before freeze (ordinal 2), kept per tile by the stable sort.
		const bool alive = victim_player != nullptr ? !victim_player->dead : !victim_npc->dead;
		if (!alive)
		{
			note_victim(pending, std::format("{} skip status {} on a corpse", label,
			                        outcome.status_effect_id));
			return;
		}
		std::vector<active_status>& list =
			victim_player != nullptr ? victim_player->statuses : victim_npc->statuses;
		// A warded target takes no AFFLICTION rider (user, 2026-09-08): same aspect set as the damage, asked
		// here. Boons still land, or a ward would refuse its own renewal.
		const bool affliction = outcome_harms_subject(outcome.kind, !status->positive);
		// No affliction lands on a player still loading the map (HB-0151); boons do. Silent, like a field's refusals.
		if (affliction && victim_player != nullptr && arrival_protected(*victim_player, now))
		{
			note_victim(pending, std::format("{} status {} SKIPPED - arrival grace", label,
			                        outcome.status_effect_id));
			return;
		}
		const double magic_scale = catalog_protection_scale(m_spells, list, spell.aspects);
		if (affliction && protection_blocks_status(magic_scale))
		{
			// Immune, not resisted, and said once per victim per cast (user, 2026-09-08) - the client does not
			// de-duplicate labels. The log still records every ordinal.
			if (pending.announced_immune.insert(victim_id).second)
			{
				announce_immune(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
				                application.direct);
			}
			// Recorded, with the remainder that caused it.
			note_victim(pending, std::format("{} status {} SKIPPED - IMMUNE magic x{:.2f}", label,
			                        outcome.status_effect_id, magic_scale));
			return;
		}
		// The magnitude is grazed; the duration and whether it lands are not (4.4b) - a status is a state.
		const int scaled_magnitude =
			outcome.magnitude_max > 0 ? graze_paid(roll_outcome_magnitude(outcome, pending.caster_stats), occupancy_share) : 0;
		// Floored where authored (spells.md 4.78): a grazed 0 would never tick and would overwrite a live status.
		const int magnitude = landed_status_magnitude(outcome.magnitude_max, scaled_magnitude);
		const int tick_ms = outcome.tick_ms > 0 ? outcome.tick_ms : status->default_tick_ms;
		// Read before, so the record can name an exclusive-slot refusal (4.46) - a bypassed cast gate.
		const status_effect_definition* rival = live_exclusive_rival(list, *status);
		// The chain of command (spells.md 4.74): a cast's chain is the caster, the cast and the spell.
		const status_source source = cast_status_source(pending);
		const bool applied =
			apply_status(list, *status, magnitude, outcome.duration_ms, tick_ms, source, now);
		// A status runs its whole cycle on a creature, so it is awake from the landing to the expiry.
		if (victim_npc != nullptr)
		{
			wake_creature(*victim_npc, now);
		}
		// A harmful status is an attack (spells.md 4.77): marks the caster like damage does. Not for creatures.
		if (victim_player != nullptr)
		{
			note_status_aggression(*victim_player, &caster, source, affliction, applied,
			                       m_combat.criminal.mutual_combat_window_seconds, now);
		}
		if (applied)
		{
			broadcast_status_effects(victim_id, list, now);
		}
		note_victim(pending, std::format(
			"{} [{}] status {} {} ({} ms)", label, describe_status_source(source), outcome.status_effect_id,
			applied ? "applied"
			        : (rival != nullptr
			               ? std::format("refused - '{}' holds exclusive group {}", rival->internal_name,
			                             status->exclusive_group)
			               : std::string("refused by reapply policy")),
			outcome.duration_ms));
		return;
	}

	void world_runtime::resolve_remove_status_outcome(pending_cast& pending, const scheduled_application& application,
	                                                  const spell_definition& spell, const spell_outcome_def& outcome,
	                                                  client_session* victim_player, npc* victim_npc,
	                                                  std::uint32_t victim_id, std::uint32_t caster_id,
	                                                  const std::string& label, bool resisted, double now)
	{
		// Reads chance_pct since 2026-09-08 (every seeded row authors 100, so this is inert today).
		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} status {} removal resisted", label, outcome.status_effect_id));
			return;
		}
		std::vector<active_status>& list =
			victim_player != nullptr ? victim_player->statuses : victim_npc->statuses;
		const bool removed = erase_status(list, outcome.status_effect_id);
		if (removed)
		{
			broadcast_status_effects(victim_id, list, now);
		}
		note_victim(pending, std::format("{} status {} {}", label, outcome.status_effect_id,
		                        removed ? "removed" : "not carried"));
		return;
	}

	bool world_runtime::erase_status(std::vector<active_status>& statuses, int status_effect_id)
	{
		return std::erase_if(statuses, [status_effect_id](const active_status& live)
		                     { return live.status_effect_id == status_effect_id; }) > 0;
	}

	void world_runtime::resolve_restore_pool_outcome(pending_cast& pending, const scheduled_application& application,
	                                                 client_session& caster, const spell_definition& spell,
	                                                 const spell_outcome_def& outcome, client_session* victim_player,
	                                                 npc* victim_npc, std::uint32_t victim_id, std::uint32_t caster_id,
	                                                 const std::string& label, bool resisted, bool on_logical_tile,
	                                                 double now)
	{
		namespace game = hb::shared::game;

		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} restore resisted", label));
			return;
		}
		if (!on_logical_tile)
		{
			// the straddle's other half: the logical tile's application pays in full
			note_victim(pending, std::format("{} skip restore off the logical tile", label));
			return;
		}
		const auto pool = static_cast<game::stat_pool>(outcome.pool);
		// Not grazed: a restore reaches you or it does not.
		const int amount = roll_outcome_magnitude(outcome, pending.caster_stats);
		if (pool == game::stat_pool::hp)
		{
			// hp goes down THE health path; the overlap with the heal kind is deliberate (spells.md 4.38).
			const int hp_before =
				victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
			if (victim_player != nullptr)
			{
				apply_health_delta(*victim_player, amount, health_source{&caster, caster_id}, nullptr,
				                   now);
			}
			else
			{
				apply_health_delta(*victim_npc, amount, health_source{&caster, caster_id}, nullptr, now);
			}
			const int hp_after =
				victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
			note_victim(pending, std::format("{} restore hp {} (applied {}) {}->{}", label, amount,
			                        hp_after - hp_before, hp_before, hp_after));
			hb::shared::net::spell_hit hit;
			hit.cast_id = pending.cast_id;
			hit.caster_id = caster_id;
			hit.target_id = victim_id;
			hit.spell_id = static_cast<std::uint16_t>(spell.id);
			hit.element = static_cast<std::uint8_t>(spell.element);
			hit.result = static_cast<std::uint8_t>(game::spell_hit_result::landed);
			hit.killed = 0;
			hit.amount = -(hp_after - hp_before); // healing rides as a NEGATIVE amount (4.32)
			broadcast_spell_hit(hit);
			return;
		}
		// MP and SP do not ride spell_hit: it has no pool selector (4.32) and those pools are owner-private.
		// The recipient sees their bar move through vitals_update.
		const int applied = victim_player != nullptr ? apply_pool_delta(*victim_player, pool, amount)
		                                            : apply_pool_delta(*victim_npc, pool, amount);
		note_victim(pending, std::format("{} restore {} {} (applied {})", label, stat_pool_name(outcome.pool),
		                        amount, applied));
		return;
	}

	void world_runtime::resolve_drain_pool_outcome(pending_cast& pending, const scheduled_application& application,
	                                               const spell_definition& spell, const spell_outcome_def& outcome,
	                                               client_session* victim_player, npc* victim_npc,
	                                               std::uint32_t victim_id, std::uint32_t caster_id,
	                                               const std::string& label, bool resisted, double occupancy_share)
	{
		namespace game = hb::shared::game;

		// Stamina Drain (spells.md 4.50 item 5): restore_pool with the sign flipped through apply_pool_delta,
		// but harm, so it grazes and falls off into splash. It spends no hit budget.
		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} drain resisted", label));
			return;
		}
		const auto pool = static_cast<game::stat_pool>(outcome.pool);
		if (pool == game::stat_pool::hp)
		{
			// Unreachable: the validator drops drain on hp, which is damage and needs the damage path.
			note_victim(pending, std::format("{} skip drain on hp - author it as outcome_kind::damage", label));
			return;
		}
		const int rolled = roll_outcome_magnitude(outcome, pending.caster_stats);
		const int splashed = application.direct
			                     ? rolled
			                     : splash_scaled_magnitude(rolled, outcome.splash_damage_pct);
		const int amount = graze_paid(splashed, occupancy_share);
		const int applied = victim_player != nullptr ? apply_pool_delta(*victim_player, pool, -amount)
		                                            : apply_pool_delta(*victim_npc, pool, -amount);
		// No spell_hit, for the restore case's reason: no pool selector, and mp/sp are owner-private.
		note_victim(pending, std::format("{} drain {} {} (applied {}){}", label, stat_pool_name(outcome.pool),
		                        amount, -applied, application.direct ? "" : " SPLASH"));
		return;
	}

	void world_runtime::resolve_teleport_outcome(pending_cast& pending, const scheduled_application& application,
	                                             const spell_definition& spell, client_session* victim_player,
	                                             std::uint32_t victim_id, std::uint32_t caster_id,
	                                             const std::string& label, bool resisted, bool on_logical_tile)
	{
		// Recall (spells.md 4.50 item 6) through recall_player, its only caller since recall_request (0x00B5)
		// was retired on 2026-09-15. A state change: no graze, once, on the logical tile.
		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} teleport resisted", label));
			return;
		}
		if (!on_logical_tile)
		{
			note_victim(pending, std::format("{} skip teleport off the logical tile", label));
			return;
		}
		if (victim_player == nullptr)
		{
			// A creature has no recall point; sending it to the CASTER'S town would invent a destination.
			note_victim(pending, std::format("{} skip teleport on a creature (no recall point)", label));
			return;
		}
		// The victim may now be on another map; later beats stay on the cast's map and simply stop finding them.
		const std::string from_map = victim_player->map_name;
		const int from_x = victim_player->entity.tile_x();
		const int from_y = victim_player->entity.tile_y();
		recall_player(*victim_player);
		note_victim(pending, std::format("{} teleport '{}' ({},{}) -> '{}' ({},{})", label, from_map, from_x,
		                        from_y, victim_player->map_name, victim_player->entity.tile_x(),
		                        victim_player->entity.tile_y()));
		return;
	}

	void world_runtime::resolve_scan_vitals_outcome(pending_cast& pending, const scheduled_application& application,
	                                                client_session& caster, const spell_definition& spell,
	                                                client_session* victim_player, npc* victim_npc,
	                                                std::uint32_t victim_id, std::uint32_t caster_id,
	                                                const std::string& label, bool resisted)
	{
		// Scan (spells.md 4.60): HP and MP of a player or creature, to the caster alone. Resistible, as 1999
		// (Game.cpp:19379-19398); no graze or logical-tile gate, since it is a question.
		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} scan RESISTED", label));
			return;
		}
		const int hp = victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
		const int max_hp = victim_player != nullptr ? victim_player->max_hp : victim_npc->max_hp;
		const int mp = victim_player != nullptr ? victim_player->current_mp : victim_npc->current_mp;
		const int max_mp = victim_player != nullptr ? victim_player->max_mp : victim_npc->max_mp;
		// The name goes raw: server-authored content travels as the internal name.
		const std::string& subject_name =
			victim_player != nullptr ? victim_player->name : victim_npc->internal_name;
		send_scan_result(caster, victim_id, subject_name, hp, max_hp, mp, max_mp);
		note_victim(pending, std::format("{} scan hp {}/{} mp {}/{}", label, hp, max_hp, mp, max_mp));
		return;
	}

	void world_runtime::resolve_damage_durability_outcome(pending_cast& pending,
	                                                      const scheduled_application& application,
	                                                      const spell_definition& spell,
	                                                      const spell_outcome_def& outcome,
	                                                      client_session* victim_player, std::uint32_t victim_id,
	                                                      std::uint32_t caster_id, const std::string& label,
	                                                      bool resisted, bool on_logical_tile)
	{
		// Armor Break (spells.md 4.50 item 31): magnitude is percent of MAXIMUM durability, quantity the piece
		// count. Breaking is wear_item's job (user, 2026-09-08), so four 25% strikes strip a piece.
		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} armor break RESISTED", label));
			return;
		}
		if (victim_player == nullptr)
		{
			// A creature has no worn equipment; noted, not an error (an area break meets both kinds).
			note_victim(pending, std::format("{} skip armor break on a creature (no worn equipment)", label));
			return;
		}
		if (!on_logical_tile)
		{
			// the straddle's other half: durability is a state change, never grazed
			note_victim(pending, std::format("{} skip armor break off the logical tile", label));
			return;
		}
		// Collect, then wear: the pick is over the whole worn set, broken pieces excluded.
		std::vector<hb::shared::net::inventory_item*> worn;
		for (hb::shared::net::inventory_item& item : victim_player->inventory)
		{
			if (item.location == location_equipped && item.max_durability > 0 &&
			    item.current_durability > 0)
			{
				worn.push_back(&item);
			}
		}
		if (worn.empty())
		{
			note_victim(pending, std::format("{} armor break found nothing destructible equipped", label));
			return;
		}
		// Every equipped item type, not just armour: the user said "an attack on players equipped items".
		const int percent = std::clamp(roll_outcome_magnitude(outcome, pending.caster_stats), 0,
		                               static_cast<int>(percent_full));
		// Pieces capped at what is worn; each pick leaves the pool, so they are different items.
		const int wanted = std::max(1, outcome.quantity);
		const int picks = std::min(wanted, static_cast<int>(worn.size()));
		int broke = 0;
		int worn_count = 0;
		for (int pick = 0; pick < picks; ++pick)
		{
			const std::size_t index =
				static_cast<std::size_t>(m_roll.range(0, static_cast<int>(worn.size()) - 1));
			hb::shared::net::inventory_item* piece = worn[index];
			worn.erase(worn.begin() + static_cast<std::ptrdiff_t>(index));
			// At least one point when the percent is non-zero, so cheap gear is not spared by rounding.
			const int amount = std::max(percent > 0 ? 1 : 0,
			                            static_cast<int>(piece->max_durability) * percent /
			                                static_cast<int>(percent_full));
			if (amount <= 0)
			{
				continue;
			}
			// wear_item may unequip but never erases, so the pointer stays valid; an erase must revisit this.
			wear_item(*victim_player, *piece, amount);
			++worn_count;
			if (piece->current_durability == 0)
			{
				++broke;
			}
		}
		note_victim(pending, std::format("{} armor break {}% off {} piece(s), {} broke", label, percent,
		                        worn_count, broke));
		return;
	}

	void world_runtime::resolve_create_item_grant_outcome(pending_cast& pending,
	                                                      const scheduled_application& application,
	                                                      const spell_definition& spell,
	                                                      const spell_outcome_def& outcome,
	                                                      client_session* victim_player, std::uint32_t victim_id,
	                                                      std::uint32_t caster_id, const std::string& label,
	                                                      bool resisted, bool on_logical_tile)
	{
		namespace game = hb::shared::game;

		// Only the bag-granting form reaches here; the tile form was placed above the occupant loop.
		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} create_item resisted", label));
			return;
		}
		if (victim_player == nullptr)
		{
			// a creature has no inventory; spilling on the floor would change what the spell means
			note_victim(pending, std::format("{} skip create_item on a creature (no inventory)", label));
			return;
		}
		if (!on_logical_tile)
		{
			note_victim(pending, std::format("{} skip create_item off the logical tile", label));
			return;
		}
		const item_definition* def = m_items.definition_of(outcome.item_id);
		if (def == nullptr)
		{
			note_victim(pending, std::format("{} skip create_item {} not in the item catalog", label,
			                        outcome.item_id));
			return;
		}
		// A grant that does not fit whole is refused whole, as a shop buy is; spilling would overrule an entity
		// target. Also gated at release before the mana is spent (handle_spell_release). Currency takes no slot.
		if (bag_intake_of(*victim_player, *def, outcome.quantity).accepted < outcome.quantity)
		{
			send_action_notice(*victim_player, hb::shared::net::notice_code::inventory_full);
			note_victim(pending, std::format("{} skip create_item '{}' x{} - bag full ({}/{} slots)", label,
			                        def->item_name, outcome.quantity, bag_slots_used(*victim_player),
			                        m_ground.inventory_item_max));
			return;
		}
		write_unit unit = atomic_unit(unit_item_grant);
		const int granted = grant_item(*victim_player, *def, outcome.quantity, def->max_durability, m_item_guids,
		                               unix_time::now_unix_seconds(), unit);
		enqueue_player_unit(victim_player->character_id, std::move(unit));
		if (granted > 0)
		{
			send_inventory_snapshot(*victim_player);
		}
		note_victim(pending, std::format("{} create_item '{}' x{} (granted {})", label, def->item_name,
		                        outcome.quantity, granted));
		// Audited at info: an item from nothing leaves no other trace.
		log::info("spell audit: '{}' (character {}) CREATED {}x '{}' via '{}' cast {}",
		          victim_player->name, victim_player->character_id, granted, def->item_name,
		          spell.spell_name, pending.cast_id);
		return;
	}

	// --- PERSISTENT GROUND FIELDS (.claude/design/plans/ground_fields.md) ---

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

	bool world_runtime::field_tick_may_strike(bool offensive, bool safe_attack, bool can_target_friendly,
	                                          bool victim_is_caster,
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
		// Everyone else as before: safe attack from the release snapshot decides for protectable targets.
		if (permission == game::attack_permission::forbidden)
		{
			return false;
		}
		if (permission == game::attack_permission::needs_force && (safe_attack || !can_target_friendly))
		{
			return false;
		}
		return true;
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
			if (field == nullptr || field->map_name != observer.map_name)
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
		const game::map_data* map = m_maps.map_of(caster.map_name);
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
			if (map->is_nodamage(x, y))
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
			          spell.spell_name, cast_id, caster.entity.id(), aim_x, aim_y, caster.map_name,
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
				if (owner == nullptr || owner->map_name != caster.map_name ||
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
		field.map_name = caster.map_name;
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
			if (observer.entered && observer.map_name == caster.map_name)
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
		log::debug("fields: placed {} for '{}' cast {} by {} at ({},{}) on '{}'{}", field_id, spell.spell_name,
		           cast_id, caster.entity.id(), aim_x, aim_y, caster.map_name, note);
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

		const game::map_data* map = m_maps.map_of(field.map_name);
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
				collect_tile_occupants(field.map_name, x, y, now, occupants);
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
					if (!field_tick_may_strike(field.offensive, field.safe_attack, field.can_target_friendly,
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
						if (victim_npc != nullptr &&
						    outcome_harms_subject(outcome.kind, rider == nullptr || !rider->positive) &&
						    strike_evaded(*victim_npc, field.caster_id))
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
			           cell.cell_id, cell.x, cell.y, field.map_name, victim_notes,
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
		const int amount = protection_scaled_damage(splashed, magic_scale);
		// No field-specific branding: the shared damage path marks aggression and judge_player_kill brands on
		// the kill (1999 branded at placement). A logged-out caster's field kills unbranded.
		const health_source source =
			victim_player != nullptr
				? health_source{caster, field.caster_id}
				: (outcome.grants_experience &&
				   takes_full_payload(outcome.splash_damage_pct, direct) && caster != nullptr
						? struck_by(*caster)
						: health_source{nullptr, field.caster_id});
		const int hp_before =
			victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
		const bool killed =
			victim_player != nullptr
				? apply_health_delta(*victim_player, -amount, source, nullptr, now)
				: apply_health_delta(*victim_npc, -amount, source, nullptr, now);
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
		hit.amount = amount;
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
			apply_health_delta(*victim_player, amount, source, nullptr, now);
		}
		else
		{
			apply_health_delta(*victim_npc, amount, source, nullptr, now);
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
		const bool applied =
			apply_status(list, *status, magnitude, outcome.duration_ms, tick_ms, source, now);
		// A status runs its whole cycle on a creature, so it is awake from the landing to the expiry.
		if (victim_npc != nullptr)
		{
			wake_creature(*victim_npc, now);
		}
		// A harmful status is an attack (spells.md 4.77), as on the cast path; a logged-out caster marks nobody.
		if (victim_player != nullptr)
		{
			note_status_aggression(*victim_player, caster, source, affliction, applied,
			                       m_combat.criminal.mutual_combat_window_seconds, now);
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
		if (erase_status(list, outcome.status_effect_id))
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
				apply_health_delta(*victim_player, amount, source, nullptr, now);
			}
			else
			{
				apply_health_delta(*victim_npc, amount, source, nullptr, now);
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

	// --- statuses (.claude/design/plans/spell_effects.md sect. 7) ---

	bool world_runtime::apply_status(std::vector<active_status>& statuses,
	                                 const status_effect_definition& status, int magnitude, int duration_ms,
	                                 int tick_ms, const status_source& source, double now)
	{
		namespace game = hb::shared::game;

		// Zero is INDEFINITE (user, 2026-09-08: Invisibility "doesn't expire"); a negative duration is an
		// authoring mistake and lands nothing.
		if (duration_ms < 0)
		{
			return false;
		}
		// Exclusive groups: the ARRIVAL loses (spells.md 4.46), so a cheap shield cannot downgrade a strong one.
		// handle_spell_release refuses before the mana; this enforces it on every other route.
		if (const status_effect_definition* rival = live_exclusive_rival(statuses, status); rival != nullptr)
		{
			log::debug("statuses: '{}' refused - '{}' already holds exclusive group {}", status.internal_name,
			           rival->internal_name, status.exclusive_group);
			return false;
		}

		// The indefinite sentinel, never `now + 0` (a deadline already past); see active_status::expires_at.
		const double expires_at = duration_ms > 0 ? now + static_cast<double>(duration_ms) / units::milliseconds_per_second
		                                          : status_indefinite_expiry;
		const double status_tick_seconds = status_tick_seconds_of(tick_ms);
		const auto found = std::find_if(statuses.begin(), statuses.end(), [&status](const active_status& live)
		                                { return live.status_effect_id == status.id; });
		if (found == statuses.end())
		{
			if (statuses.size() >= hb::shared::net::max_active_statuses)
			{
				return false; // the wire cannot carry more; refusing beats carrying an invisible one
			}
			statuses.push_back(
				fresh_active_status(status.id, magnitude, expires_at, status_tick_seconds, source, now));
			return true;
		}

		// Already carried: the STATUS's reapply policy decides.
		return reapply_active_status(*found, status, magnitude, expires_at, status_tick_seconds, source, now);
	}

	double world_runtime::status_tick_seconds_of(int tick_ms)
	{
		// A row's milliseconds to loop seconds; 0 or less is not periodic.
		return tick_ms > 0 ? static_cast<double>(tick_ms) / units::milliseconds_per_second : 0.0;
	}

	std::uint32_t world_runtime::status_tick_wire_ms(double tick_seconds)
	{
		// Rounded, never truncated (spells.md 4.78): a double quotient can land a hair under its integer (372
		// intervals below a minute, the first at 1001 ms).
		if (tick_seconds <= 0.0)
		{
			return 0;
		}
		return static_cast<std::uint32_t>(std::clamp<std::int64_t>(std::llround(tick_seconds * units::milliseconds_per_second), 0,
		                                                            std::numeric_limits<std::uint32_t>::max()));
	}

	int world_runtime::graze_paid(int rolled, double share)
	{
		// Nearest, no floor: a 5% share deals 5%, even 0. A status floors afterwards (landed_status_magnitude).
		return static_cast<int>(std::lround(static_cast<double>(rolled) * share));
	}

	int world_runtime::landed_status_magnitude(int authored_max, int scaled)
	{
		// An authored magnitude never lands below the tick minimum (legacy world 0115, spells.md 4.78): a 0 never
		// ticks and would overwrite a live poison. No authored magnitude stays 0, the wire's "none".
		if (authored_max <= 0)
		{
			return 0;
		}
		return std::max(hb::shared::game::status_tick_roll_min, scaled);
	}

	active_status world_runtime::fresh_active_status(int status_effect_id, int magnitude, double expires_at,
	                                                 double tick_seconds, const status_source& source, double now)
	{
		active_status fresh;
		fresh.status_effect_id = status_effect_id;
		fresh.magnitude = magnitude;
		fresh.stacks = 1;
		fresh.expires_at = expires_at;
		fresh.tick_interval = tick_seconds;
		fresh.next_tick_at = tick_seconds > 0.0 ? now + tick_seconds : 0.0;
		fresh.source = source;
		return fresh;
	}

	void world_runtime::overwrite_active_status(active_status& live, int magnitude, double expires_at, double tick_seconds,
	                                            const status_source& source, double now)
	{
		live.magnitude = magnitude;
		live.expires_at = expires_at;
		live.tick_interval = tick_seconds;
		live.next_tick_at = tick_seconds > 0.0 ? now + tick_seconds : 0.0;
		// The arrival's provenance too (spells.md 4.74): after an overwrite the status IS the arrival.
		live.source = source;
	}

	bool world_runtime::strongest_active_status(active_status& live, int magnitude, double expires_at, double tick_seconds,
	                                            const status_source& source, double now)
	{
		// A re-cast keeps the strongest and the longest (user, 2026-09-10; spells.md 4.81), each half decided
		// apart, so a weak re-cast is no cheap cure.
		const active_status before = live;

		// The magnitude, with the source and cadence of whichever application supplied it; a tie goes to the arrival.
		if (magnitude >= live.magnitude)
		{
			live.magnitude = magnitude;
			live.source = source;
			live.tick_interval = tick_seconds;
			// Never later than a tick already due, or re-applying faster than the interval would stop it ticking.
			if (tick_seconds <= 0.0)
			{
				live.next_tick_at = 0.0; // the application kept does not tick
			}
			else if (before.next_tick_at > 0.0)
			{
				live.next_tick_at = std::min(before.next_tick_at, now + tick_seconds);
			}
			else
			{
				live.next_tick_at = now + tick_seconds;
			}
		}
		// The later expiry, through expiry_outlasts so the indefinite sentinel orders correctly.
		if (expiry_outlasts(expires_at, live.expires_at))
		{
			live.expires_at = expires_at;
		}
		// STACKS ARE NOT TOUCHED; Poison and Burn author max_stacks 1.
		return live.magnitude != before.magnitude || live.expires_at != before.expires_at ||
		       live.tick_interval != before.tick_interval || live.next_tick_at != before.next_tick_at ||
		       live.source.caster_id != before.source.caster_id || live.source.spell_id != before.source.spell_id ||
		       live.source.cast_id != before.source.cast_id || live.source.field_id != before.source.field_id;
	}

	bool world_runtime::reapply_active_status(active_status& live, const status_effect_definition& status, int magnitude,
	                                          double expires_at, double tick_seconds, const status_source& source,
	                                          double now)
	{
		namespace game = hb::shared::game;

		// Apply_status's already-carried half (spells.md 4.81). An unknown policy is refused and logged (hard rule
		// 9), tested on the integer before the u8 cast could wrap it.
		if (!game::is_known_reapply_policy(status.reapply_policy))
		{
			log::error("statuses: '{}' (id {}) carries reapply_policy {}, which names no policy - the reapply is refused",
			           status.internal_name, status.id, status.reapply_policy);
			return false;
		}
		switch (static_cast<game::reapply_policy>(status.reapply_policy))
		{
		case game::reapply_policy::refuse:
			// the 1999 default (the ICE handler): a second freeze is dropped, silently
			return false;
		case game::reapply_policy::refresh:
			return refresh_active_status(live, expires_at);
		case game::reapply_policy::overwrite:
			// "The arrival wins", across the indefinite sentinel both ways, so no expiry_outlasts here. The
			// magnitude is already floored (spells.md 4.78).
			overwrite_active_status(live, magnitude, expires_at, tick_seconds, source, now);
			return true;
		case game::reapply_policy::stack:
			return stack_active_status(live, status.max_stacks, expires_at);
		case game::reapply_policy::strongest:
			// The worse of the two for the carrier, each half on its own (spells.md 4.81).
			return strongest_active_status(live, magnitude, expires_at, tick_seconds, source, now);
		}
		return false;
	}

	bool world_runtime::refresh_active_status(active_status& live, double expires_at)
	{
		// Keep the magnitude, extend the clock, never shorten it (expiry_outlasts handles the sentinel).
		if (!expiry_outlasts(expires_at, live.expires_at))
		{
			return false;
		}
		live.expires_at = expires_at;
		return true;
	}

	bool world_runtime::stack_active_status(active_status& live, int max_stacks, double expires_at)
	{
		bool changed = false;
		if (live.stacks < max_stacks)
		{
			++live.stacks;
			changed = true;
		}
		// the same never-shorten rule refresh states, and the same sentinel-aware comparison
		return refresh_active_status(live, expires_at) || changed;
	}

	status_source world_runtime::cast_status_source(const pending_cast& pending)
	{
		// A cast applies directly: no field in the chain.
		return status_source{pending.caster_id, pending.spell.id, pending.cast_id, 0};
	}

	status_source world_runtime::field_status_source(const ground_field& field)
	{
		// spell_id is the field's own snapshot, never re-read from the catalog.
		return status_source{field.caster_id, field.spell_id, field.cast_id, field.field_id};
	}

	std::string world_runtime::describe_status_source(const status_source& source)
	{
		return std::format("caster {} spell {} cast {} field {}", source.caster_id, source.spell_id, source.cast_id,
		                   source.field_id);
	}

	const status_effect_definition* world_runtime::live_exclusive_rival(
		const std::vector<active_status>& statuses, const status_effect_definition& status) const
	{
		if (status.exclusive_group == 0)
		{
			// exclusive_group 0 shares the slot with nothing (freeze keeps stacking).
			return nullptr;
		}
		for (const active_status& live : statuses)
		{
			const status_effect_definition* other = m_spells.status_of(live.status_effect_id);
			// A different status only: re-applying the SAME one is reapply_policy's decision.
			if (other != nullptr && other->id != status.id && other->exclusive_group == status.exclusive_group)
			{
				return other;
			}
		}
		return nullptr;
	}

	bool world_runtime::exclusive_ward_blocked(client_session& caster, const spell_definition& spell,
	                                           int aim_x, int aim_y, bool safe_attack, double now,
	                                           std::string& why)
	{
		namespace game = hb::shared::game;

		// The 4.46 gate, before the mana (1999 charged it and did nothing, Game.cpp:19327). It relies on the
		// caller resolving named ids to the entity's tile (4.56); ground-aimed wards would otherwise miss.
		why.clear();
		std::vector<game::tile_coord> tiles;
		// Filled by the collector and unread: this gate asks only how big the footprint is.
		std::vector<tile_source> sources;
		std::vector<tile_occupancy> occupants;
		for (const spell_outcome_def& outcome : spell.outcomes)
		{
			if (static_cast<game::outcome_kind>(outcome.kind) != game::outcome_kind::apply_status)
			{
				continue;
			}
			if (outcome.roll_group != 0)
			{
				// A grouped outcome is a maybe (drawn after this gate); only certainties refuse.
				continue;
			}
			const status_effect_definition* status = m_spells.status_of(outcome.status_effect_id);
			if (status == nullptr || status->exclusive_group == 0)
			{
				continue; // an unknown row applies nothing, and an ungrouped status shares its slot with nobody
			}
			if (is_multi_strike(outcome))
			{
				// A volley names nobody (spells.md 4.48 vs 4.46): strikes scatter at resolve, so it is never gated.
				continue;
			}
			tiles.clear();
			sources.clear();
			collect_outcome_tiles(caster, spell, outcome, aim_x, aim_y, tiles, sources);
			if (tiles.size() != determinate_footprint_tiles)
			{
				// A multi-tile footprint is not gated: the caster picked no one target (the four wards are single-tile,
				// migration 0064).
				continue;
			}
			occupants.clear();
			collect_tile_occupants(caster.map_name, tiles.front().x, tiles.front().y, now, occupants);

			// Refused only when EVERY reachable occupant is blocked: an empty tile is a legal cast (0064), and one
			// unwarded occupant of a straddled tile (4.4b) still gives the cast somewhere to land.
			int reachable = 0;
			int blocked = 0;
			const status_effect_definition* first_rival = nullptr;
			std::uint32_t first_blocked_id = 0;
			for (const tile_occupancy& who : occupants)
			{
				const std::uint32_t victim_id =
					who.player != nullptr ? who.player->entity.id() : who.creature->entity.id();
				// Mirrors the resolver's skips, so the gate only judges entities the cast would reach.
				const bool offensive = spell.category == static_cast<int>(game::spell_category::offensive);
				// The resolver's self-skip: here only affliction statuses harm, and a ward is not one.
				if (victim_id == caster.entity.id() &&
				    (!spell.can_target_self ||
				     (safe_attack && outcome_harms_subject(outcome.kind, !status->positive))))
				{
					continue;
				}
				if (offensive && victim_id != caster.entity.id())
				{
					const game::attack_permission permission = game::attack_permission_of(
						game::identity_of_player(caster.entity),
						who.player != nullptr ? game::identity_of_player(who.player->entity)
						                      : game::identity_of_creature(who.creature->entity),
						m_combat.pvp);
					if (permission == game::attack_permission::forbidden ||
					    (permission == game::attack_permission::needs_force &&
					     (safe_attack || !spell.can_target_friendly)))
					{
						continue;
					}
				}
				++reachable;

				const std::vector<active_status>& live =
					who.player != nullptr ? who.player->statuses : who.creature->statuses;
				const status_effect_definition* rival = live_exclusive_rival(live, *status);
				if (rival == nullptr && static_cast<game::reapply_policy>(status->reapply_policy) ==
				                            game::reapply_policy::refuse)
				{
					// The same status re-cast is reapply_policy's call (migration 0061: the wards refresh); a `refuse`
					// row is refused here, before the mana.
					const auto same = std::find_if(live.begin(), live.end(),
					                               [status](const active_status& carried)
					                               { return carried.status_effect_id == status->id; });
					if (same != live.end())
					{
						rival = status;
					}
				}
				if (rival != nullptr)
				{
					++blocked;
					if (first_rival == nullptr)
					{
						first_rival = rival;
						first_blocked_id = victim_id;
					}
				}
			}
			if (reachable > 0 && blocked == reachable && first_rival != nullptr)
			{
				why = std::format("'{}' would ward entity {} at ({}, {}), which already carries '{}' from "
				                  "exclusive group {}",
				                  status->internal_name, first_blocked_id, tiles.front().x, tiles.front().y,
				                  first_rival->internal_name, status->exclusive_group);
				return true;
			}
		}
		return false;
	}

	hb::shared::net::entity_status_effects world_runtime::build_status_effects(
		std::uint32_t object_id, const std::vector<active_status>& statuses, double now)
	{
		hb::shared::net::entity_status_effects message;
		message.object_id = object_id;
		message.statuses.reserve(std::min(statuses.size(), hb::shared::net::max_active_statuses));
		for (const active_status& live : statuses)
		{
			if (message.statuses.size() >= hb::shared::net::max_active_statuses)
			{
				break;
			}
			hb::shared::net::active_status_entry entry;
			entry.status_effect_id = static_cast<std::uint16_t>(live.status_effect_id);
			// remaining_ms is 64-bit (spells.md 4.41). An indefinite status reports 0, which the client reads as
			// untimed (no countdown pie); stated explicitly rather than reached by arithmetic.
			const double remaining = live.expires_at <= status_indefinite_expiry
			                             ? 0.0
			                             : std::max(0.0, live.expires_at - now) * units::milliseconds_per_second;
			entry.remaining_ms = static_cast<std::uint64_t>(remaining);
			entry.stacks = static_cast<std::uint8_t>(std::clamp(live.stacks, 1, max_wire_stacks));
			// The live magnitude each tick rolls against (spells.md 4.78), fixed at landing; 0 is "none".
			entry.magnitude = static_cast<std::int32_t>(live.magnitude);
			// The interval via status_tick_wire_ms, the exact inverse of apply_status; 0 is "not periodic".
			entry.tick_ms = status_tick_wire_ms(live.tick_interval);
			message.statuses.push_back(entry);
		}
		return message;
	}

	void world_runtime::broadcast_status_effects(std::uint32_t object_id,
	                                             const std::vector<active_status>& statuses, double now)
	{
		// Concealment is reconciled here, where every status change funnels, and before the broadcast so a
		// viewer who lost sight is dropped from known_ids first.
		refresh_concealment(object_id, statuses);
		// The complete set, always: the client replaces wholesale, so an empty list announces an expiry.
		broadcast_to_observers_of(object_id, build_status_effects(object_id, statuses, now).serialize(), true);
	}

	hb::shared::net::spell_hit world_runtime::make_status_tick_hit(std::uint32_t victim_id,
	                                                               std::uint32_t source_id, int applied,
	                                                               bool killed)
	{
		namespace game = hb::shared::game;

		hb::shared::net::spell_hit hit;
		hit.cast_id = 0; // there is no cast; 0 is already this project's word for that
		hit.caster_id = source_id;
		hit.target_id = victim_id;
		hit.spell_id = 0; // a status is not a spell
		// Element 0 is Magic (spells.md 4.73b), how the wards judge a tick; the client keys on spell_id 0.
		hit.element = static_cast<std::uint8_t>(game::damage_element::magic);
		hit.result = static_cast<std::uint8_t>(game::spell_hit_result::landed);
		hit.killed = killed ? 1 : 0;
		hit.splash = 0; // a tick has no footprint, so it is never the splashed part of one
		hit.amount = applied;
		return hit;
	}

	hb::shared::net::spell_hit world_runtime::status_tick_evaded_hit(std::uint32_t victim_id,
	                                                                 std::uint32_t source_id)
	{
		hb::shared::net::spell_hit hit = make_status_tick_hit(victim_id, source_id, 0, false);
		hit.result = static_cast<std::uint8_t>(hb::shared::game::spell_hit_result::evaded);
		return hit;
	}

	std::optional<hb::shared::net::spell_hit> world_runtime::status_tick_announcement(std::uint32_t victim_id,
	                                                                                 std::uint32_t source_id,
	                                                                                 int applied, bool killed)
	{
		// A tick that took nothing says nothing; note_tick still logs it.
		if (applied <= 0)
		{
			return std::nullopt;
		}
		return make_status_tick_hit(victim_id, source_id, applied, killed);
	}

	int world_runtime::status_tick_payable(int amount, int floor_hp, int current_hp)
	{
		// damage_floor_hp above 0 is poison's (never below it); 0 is burn's (kills). Asked of the warded amount.
		return floor_hp > 0 ? std::min(amount, std::max(0, current_hp - floor_hp)) : amount;
	}

	bool world_runtime::status_tick_comes_due(active_status& live, double now)
	{
		if (live.tick_interval <= 0.0 || live.next_tick_at <= 0.0 || now < live.next_tick_at)
		{
			return false; // not periodic, or not yet
		}
		live.next_tick_at = now + live.tick_interval;
		return true;
	}

	bool world_runtime::creature_takes_status_ticks(const npc& subject)
	{
		// Alive is the whole test: every living state ticks alike (see the declaration).
		return !subject.dead;
	}

	bool world_runtime::player_takes_status_ticks(const client_session& session)
	{
		// The player half: alive is the whole of it (spells.md 4.79); a tick on a body would be a second kill.
		return !session.dead;
	}

	void world_runtime::tick_status_effects(double now)
	{
		// One sweep over entities that carry a status. Due ticks are gathered, then applied: a killing tick
		// sheds the vector being walked (burn has no floor, legacy world 0088).
		std::vector<due_status_tick> due;

		// A periodic tick announces itself (user, 2026-09-07: poison damage was invisible) as a landed spell_hit
		// with cast_id 0, spell_id 0 and element 0 (magic); a tick that took nothing sends nothing (4.68).
		const auto announce_status_tick = [this](std::uint32_t victim_id, std::uint32_t source_id, int applied,
		                                         bool killed)
		{
			// status_tick_announcement owns the "nothing for nothing" rule, so the self-test pins it.
			if (const std::optional<hb::shared::net::spell_hit> hit =
			        status_tick_announcement(victim_id, source_id, applied, killed))
			{
				broadcast_spell_hit(*hit);
			}
		};

		// One debug line per due tick, even a nullified one, since the client hears nothing for those.
		const auto note_tick = [](std::string_view kind, std::uint32_t victim_id, std::string_view status_name,
		                          int rolled, double magic_scale, int applied, int hp_before, int hp_after,
		                          bool killed, const status_source& source)
		{
			// The chain of command on every tick (spells.md 4.74).
			log::debug("status tick: {} {} '{}' rolled {} magic x{:.2f} paid {} hp {}->{}{}{} [{}]", kind, victim_id,
			           status_name, rolled, magic_scale, applied, hp_before, hp_after,
			           applied == 0 && magic_scale <= 0.0 ? " NULLIFIED" : "", killed ? " KILLED" : "",
			           describe_status_source(source));
		};

		// takes_ticks is the carrier's own gate, and damage answers whether it killed (spells.md 4.79): a status
		// can outlive its carrier's death.
		const auto sweep = [&](std::vector<active_status>& statuses, std::uint32_t object_id, bool takes_ticks,
		                       auto&& damage)
		{
			if (statuses.empty())
			{
				return;
			}
			due.clear();
			// The victim's wards scale a tick (spells.md 4.68; user, 2026-09-08: "absolute means absolute"): scaled,
			// not dispelled, judged as magic_pass_aspects (0112). Computed once, lazily.
			std::optional<double> magic_scale;
			for (active_status& live : statuses)
			{
				// Roll [status_tick_roll_min, magnitude], floored at damage_floor_hp (poison 1: "should not kill",
				// user 2026-09-10; burn 0). The carrier's movement is never asked.
				if (!status_tick_comes_due(live, now))
				{
					continue;
				}
				// A corpse takes no tick but its clock runs (spells.md 4.79), so a revived body gets no backlog.
				if (!takes_ticks)
				{
					continue;
				}
				if (live.magnitude > 0)
				{
					const status_effect_definition* def = m_spells.status_of(live.status_effect_id);
					if (!magic_scale.has_value())
					{
						magic_scale =
							catalog_protection_scale(m_spells, statuses, hb::shared::game::magic_pass_aspects());
					}
					const int rolled = m_roll.range(hb::shared::game::status_tick_roll_min, live.magnitude);
					due.push_back({rolled, protection_scaled_damage(rolled, *magic_scale),
					               def != nullptr ? def->damage_floor_hp : 0, live.source,
					               def != nullptr ? std::string_view(def->internal_name)
					                              : std::string_view("(unknown)")});
				}
			}
			for (const due_status_tick& tick : due)
			{
				// The remainder is handed down, so the log prints the scale the amount used; always set by now.
				if (damage(tick, magic_scale.value_or(1.0)))
				{
					// The tick killed: the rest are not paid to the corpse, and expiry waits for the next sweep
					// (a status can survive the death, spells.md 4.79).
					return;
				}
			}
			const std::size_t before = statuses.size();
			// Through status_expired, never `expires_at <= now`, which is true for an indefinite status.
			std::erase_if(statuses, [now](const active_status& live)
			              { return status_expired(live.expires_at, now); });
			if (statuses.size() != before)
			{
				// the complete set; an empty list announces the expiry
				broadcast_status_effects(object_id, statuses, now);
			}
		};

		for (client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue;
			}
			// A graced arrival takes no tick, as a corpse does not: the clocks run, so no backlog lands after.
			sweep(session.statuses, session.entity.id(),
			      player_takes_status_ticks(session) && !arrival_protected(session, now),
			      [&](const due_status_tick& tick, double magic_scale)
			      {
				      // The floor is asked of the warded amount.
				      const int applied = status_tick_payable(tick.amount, tick.floor_hp, session.current_hp);
				      // Read before the health call: a kill retires the body (kill_player only marks dead).
				      const std::uint32_t victim_id = session.entity.id();
				      const int hp_before = session.current_hp;
				      bool killed = false;
				      if (applied > 0)
				      {
					      // A tick kill of a player is judged like a spell kill (spells.md 4.74), through the source's
					      // live session; a logged-out source or the victim's own fire judges nobody.
					      killed = apply_health_delta(session, -applied,
					                                  health_source{find_session(tick.source.caster_id),
					                                                tick.source.caster_id},
					                                  nullptr, now);
				      }
				      // After the health call: bar first, number second, as every damage site.
				      announce_status_tick(victim_id, tick.source.caster_id, applied, killed);
				      note_tick("player", victim_id, tick.status_name, tick.rolled, magic_scale, applied, hp_before,
				                session.current_hp, killed, tick.source);
				      return killed;
			      });
		}
		// A status keeps its carrier awake, so the awake list and the corpses hold every creature that has one.
		m_status_ids.assign(m_activity.awake().begin(), m_activity.awake().end());
		m_status_ids.insert(m_status_ids.end(), m_activity.corpses().begin(), m_activity.corpses().end());
		for (const std::uint32_t status_id : m_status_ids)
		{
			npc* listed = find_npc(status_id);
			if (listed == nullptr)
			{
				continue;
			}
			npc& subject = *listed;
			// creature_takes_status_ticks gates the ticks, not the walk (spells.md 4.79), and ignores movement.
			sweep(subject.statuses, subject.entity.id(), creature_takes_status_ticks(subject),
			      [&](const due_status_tick& tick, double magic_scale)
			      {
				      const int applied = status_tick_payable(tick.amount, tick.floor_hp, subject.current_hp);
				      const std::uint32_t victim_id = subject.entity.id();
				      const int hp_before = subject.current_hp;
				      // A leash-pulled creature evades a tick whose source is outside its spawn leash (HB-0272).
				      if (applied > 0 && strike_evaded(subject, tick.source.caster_id))
				      {
					      broadcast_spell_hit(status_tick_evaded_hit(victim_id, tick.source.caster_id));
					      log::debug("status tick: npc {} '{}' EVADED - leash pull [{}]", victim_id, tick.status_name,
					                 describe_status_source(tick.source));
					      return false;
				      }
				      bool killed = false;
				      if (applied > 0)
				      {
					      // No session for a creature victim: a status kill grants no experience (the user's ruling);
					      // the id still drives retaliation.
					      killed = apply_health_delta(subject, -applied, health_source{nullptr, tick.source.caster_id},
					                                  nullptr, now);
				      }
				      announce_status_tick(victim_id, tick.source.caster_id, applied, killed);
				      note_tick("npc", victim_id, tick.status_name, tick.rolled, magic_scale, applied, hp_before,
				                subject.current_hp, killed, tick.source);
				      return killed;
			      });
		}
	}

	// --- NPC dialogue (working/reference/historical/docs/plans/npc-dialogue.md) ---

	// The faction gate for NPC talk: anything but an enemy (travelers reach neutral keepers). Tune it here only.
	[[nodiscard]] bool world_runtime::npc_interaction_allowed(const hb::shared::game::player& player,
	                                                           const hb::shared::game::entity& npc_entity)
	{
		namespace game = hb::shared::game;
		return game::compute_relationship(game::identity_of_player(player),
		                                  game::identity_of_creature(npc_entity)) != game::relationship::enemy;
	}

	void world_runtime::handle_npc_interact(client_session& session,
	                                        const hb::shared::net::npc_interact_request& request)
	{
		namespace game = hb::shared::game;
		if (session.dead)
		{
			return; // a corpse holds no conversations
		}
		npc* target = find_npc(request.npc_guid);
		if (target == nullptr || target->dead || target->map_name != session.map_name)
		{
			return; // unknown, dying, or elsewhere: drop silently (like a stale attack request)
		}
		const creature_template* tmpl = m_creatures.template_of(target->creature_id);
		if (tmpl == nullptr || !tmpl->interactable)
		{
			return; // not a talkable NPC
		}
		if (!npc_interaction_allowed(session.entity, target->entity))
		{
			return; // hostile: no chatting with the enemy
		}
		const int distance = game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(),
		                                              target->entity.tile_x(), target->entity.tile_y());
		if (distance > game::npc_interaction_range_tiles)
		{
			return; // too far: the client approaches first, so this only drops forged/stale requests
		}
		const std::vector<npc_greeting>& greetings = m_dialogue.greetings_of(target->creature_id);
		if (greetings.empty())
		{
			return; // interactable but nothing authored yet: nothing to show
		}
		// opening a new interaction implicitly abandons any previous one (one conversation at a time)
		end_npc_interaction(session, true);
		end_object_dialog(session, hb::shared::net::object_dialog_end_reason::superseded, true);
		const npc_greeting& rolled =
			greetings[static_cast<std::size_t>(m_roll.range(0, static_cast<int>(greetings.size()) - 1))];
		session.talk_npc_guid = request.npc_guid;
		session.talk_node_id = 0; // 0 = the offering menu
		hb::shared::net::npc_interact_open open;
		open.npc_guid = request.npc_guid;
		open.greeting_id = static_cast<std::uint32_t>(rolled.id);
		session.conn.queue_message(open.serialize());
		log::info("npc talk: '{}' opened '{}' (guid {}), greeting '{}'", session.name, target->internal_name,
		          request.npc_guid, rolled.internal_name);
	}

	void world_runtime::handle_npc_offering(client_session& session,
	                                        const hb::shared::net::npc_offering_request& request)
	{
		namespace game = hb::shared::game;
		if (session.talk_npc_guid == 0 || session.talk_npc_guid != request.npc_guid)
		{
			return; // no open conversation with that NPC
		}
		npc* target = find_npc(request.npc_guid);
		if (target == nullptr || target->dead)
		{
			end_npc_interaction(session, true); // partner vanished under us
			return;
		}
		// the offering must be one of THIS creature's rows (a forged id for another NPC is dropped)
		const std::vector<npc_offering>& offerings = m_dialogue.offerings_of(target->creature_id);
		const npc_offering* found = find_offering(offerings, request.offering_id);
		if (found == nullptr)
		{
			return;
		}
		if (found->kind != static_cast<int>(game::offering_kind::talk))
		{
			return; // shop/quest/repair are later slices: accepted-but-inert rows
		}
		if (found->talk_node_id == 0 || m_dialogue.node_of(found->talk_node_id) == nullptr)
		{
			return; // a talk offering with no (valid) entry node: nothing to enter
		}
		session.talk_node_id = static_cast<std::uint32_t>(found->talk_node_id);
		hb::shared::net::npc_talk_state state;
		state.npc_guid = request.npc_guid;
		state.node_id = session.talk_node_id;
		session.conn.queue_message(state.serialize());
		log::info("npc talk: '{}' entered talk node {} on '{}'", session.name, found->talk_node_id,
		          target->internal_name);
	}

	// A forged id for another NPC's row finds nothing: only this creature's offerings are searched.
	const npc_offering* world_runtime::find_offering(const std::vector<npc_offering>& offerings,
	                                                 std::uint32_t offering_id)
	{
		const auto found = std::find_if(offerings.begin(), offerings.end(), [offering_id](const npc_offering& offering)
		                                { return offering.id == static_cast<int>(offering_id); });
		return found != offerings.end() ? &*found : nullptr;
	}

	void world_runtime::handle_npc_choice(client_session& session,
	                                      const hb::shared::net::npc_choice_request& request)
	{
		namespace game = hb::shared::game;
		if (session.talk_npc_guid == 0 || session.talk_npc_guid != request.npc_guid ||
		    session.talk_node_id == 0)
		{
			return; // no open conversation, or still on the offering menu (choices live inside nodes)
		}
		// the choice must belong to the node the conversation actually stands at
		const std::vector<npc_talk_choice>& choices = m_dialogue.choices_of(static_cast<int>(session.talk_node_id));
		const auto found = std::find_if(choices.begin(), choices.end(),
		                                [&](const npc_talk_choice& choice)
		                                { return choice.id == static_cast<int>(request.choice_id); });
		if (found == choices.end())
		{
			return;
		}
		switch (static_cast<game::talk_action>(found->action))
		{
		case game::talk_action::branch:
			follow_talk_branch(session, request.npc_guid, *found);
			break;
		case game::talk_action::close:
			log::info("npc talk: '{}' chose closing '{}'", session.name, found->internal_name);
			end_npc_interaction(session, true);
			break;
		default:
			break; // unknown action value (future authoring): ignore rather than guess
		}
	}

	void world_runtime::follow_talk_branch(client_session& session, std::uint32_t npc_guid,
	                                       const npc_talk_choice& choice)
	{
		if (choice.next_node_id == 0 || m_dialogue.node_of(choice.next_node_id) == nullptr)
		{
			return; // a branch with no (valid) target: authoring hole, ignore the click
		}
		session.talk_node_id = static_cast<std::uint32_t>(choice.next_node_id);
		hb::shared::net::npc_talk_state state;
		state.npc_guid = npc_guid;
		state.node_id = session.talk_node_id;
		session.conn.queue_message(state.serialize());
		log::info("npc talk: '{}' chose '{}' -> node {}", session.name, choice.internal_name, choice.next_node_id);
	}

	void world_runtime::handle_npc_leave(client_session& session, const hb::shared::net::npc_leave_request& request)
	{
		if (session.talk_npc_guid != 0 && session.talk_npc_guid == request.npc_guid)
		{
			end_npc_interaction(session, true);
		}
	}

	void world_runtime::end_npc_interaction(client_session& session, bool notify)
	{
		if (session.talk_npc_guid == 0)
		{
			return;
		}
		if (notify)
		{
			hb::shared::net::npc_interact_end end;
			end.npc_guid = session.talk_npc_guid;
			session.conn.queue_message(end.serialize());
		}
		log::info("npc talk: '{}' ended conversation with guid {}", session.name, session.talk_npc_guid);
		session.talk_npc_guid = 0;
		session.talk_node_id = 0;
		session.shop_id = 0; // an open shop lives inside the interaction; ending it closes the shop too
		session.spell_shop_id = 0; // and so does an open spell shop
	}

	void world_runtime::end_npc_interactions_with(std::uint32_t npc_guid)
	{
		for (client_session& client : m_clients)
		{
			if (client.entered && client.talk_npc_guid == npc_guid)
			{
				end_npc_interaction(client, true);
			}
		}
	}

	void world_runtime::enforce_npc_interaction_range(client_session& session)
	{
		if (session.talk_npc_guid == 0)
		{
			return;
		}
		static_cast<void>(in_range_interaction_partner(session)); // ends the conversation when out of earshot
	}

	const npc* world_runtime::in_range_interaction_partner(client_session& session)
	{
		namespace game = hb::shared::game;
		const npc* target = find_npc(session.talk_npc_guid);
		if (target == nullptr || target->dead || target->map_name != session.map_name)
		{
			end_npc_interaction(session, true); // the partner vanished under us
			return nullptr;
		}
		const int distance = game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(),
		                                              target->entity.tile_x(), target->entity.tile_y());
		if (distance > game::npc_interaction_range_tiles)
		{
			end_npc_interaction(session, true); // walked out of earshot
			return nullptr;
		}
		return target;
	}

	// --- click-to-use game objects (HB-0326) ---

	std::optional<hb::shared::net::notice_code> world_runtime::object_use_refusal(const gameobject_use_rule& rule,
	                                                                             const object_use_input& input)
	{
		using hb::shared::net::notice_code;
		if (input.distance > rule.use_range)
		{
			return notice_code::too_far;
		}
		if (input.level < rule.min_level)
		{
			return notice_code::level_too_low;
		}
		if (rule.faction.has_value() && input.faction != *rule.faction)
		{
			return notice_code::wrong_faction;
		}
		if (rule.required_item_id.has_value() && !input.carries_required_item)
		{
			return notice_code::item_required;
		}
		if (input.now < input.ready_at)
		{
			return notice_code::on_cooldown;
		}
		return std::nullopt;
	}

	bool world_runtime::carries_item(const client_session& session, std::int64_t item_id)
	{
		constexpr auto in_storage = static_cast<std::uint8_t>(hb::shared::game::item_location::storage);
		return std::any_of(session.inventory.begin(), session.inventory.end(),
		                   [item_id](const hb::shared::net::inventory_item& row)
		                   {
			                   return static_cast<std::int64_t>(row.item_id) == item_id && row.quantity > 0 &&
			                          row.location != in_storage;
		                   });
	}

	void world_runtime::handle_object_interact(client_session& session,
	                                           const hb::shared::net::object_interact_request& request, double now)
	{
		namespace game = hb::shared::game;
		if (session.dead)
		{
			return; // a corpse uses nothing
		}
		const map_object_instance* object = m_maps.object_on(session.map_name, request.object_id);
		if (object == nullptr || !known_contains(session.known_object_ids, request.object_id))
		{
			log::debug("object use: '{}' named object {}, unknown or never streamed to it (dropped)", session.name,
			           request.object_id);
			return;
		}
		const gameobject_definition* definition = m_maps.gameobject_of(object->gameobject_id);
		if (definition == nullptr || !definition->interactive())
		{
			log::debug("object use: '{}' clicked object {} (type {}), which is not interactive (dropped)", session.name,
			           request.object_id, object->gameobject_id);
			return;
		}
		const gameobject_use_rule& rule = *definition->use_rule;
		object_use_input input;
		input.distance = game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(), object->x, object->y);
		input.level = session.stats.level;
		input.faction = session.entity.get_faction();
		input.carries_required_item = rule.required_item_id.has_value() && carries_item(session, *rule.required_item_id);
		input.now = now;
		const auto ready = session.object_ready_at_seconds.find(request.object_id);
		if (ready != session.object_ready_at_seconds.end())
		{
			input.ready_at = ready->second;
			if (now >= ready->second)
			{
				session.object_ready_at_seconds.erase(ready); // past its time: the entry has done its job
			}
		}
		if (const std::optional<hb::shared::net::notice_code> refusal = object_use_refusal(rule, input))
		{
			send_action_notice(session, *refusal);
			log::debug("object use: '{}' refused object {} (type {}) at distance {}, notice {}", session.name,
			           request.object_id, object->gameobject_id, input.distance, static_cast<int>(*refusal));
			return;
		}
		// one interaction at a time: an NPC conversation or another object's window ends first
		end_npc_interaction(session, true);
		if (session.dialog_object_id != request.object_id)
		{
			end_object_dialog(session, hb::shared::net::object_dialog_end_reason::superseded, true);
		}
		if (rule.cooldown_seconds > 0)
		{
			session.object_ready_at_seconds[request.object_id] = now + static_cast<double>(rule.cooldown_seconds);
		}
		session.dialog_object_id = request.object_id;
		hb::shared::net::object_dialog_open open;
		open.object_id = request.object_id;
		open.dialog_kind = static_cast<std::uint8_t>(*definition->dialog);
		session.conn.queue_message(open.serialize());
		log::info("object use: '{}' opened dialog {} on object {} (type {}) at ({},{})", session.name,
		          static_cast<int>(open.dialog_kind), request.object_id, object->gameobject_id, object->x, object->y);
	}

	void world_runtime::handle_object_dialog_close(client_session& session,
	                                               const hb::shared::net::object_dialog_close_request& request)
	{
		if (session.dialog_object_id != 0 && session.dialog_object_id == request.object_id)
		{
			end_object_dialog(session, hb::shared::net::object_dialog_end_reason::closed, true);
		}
	}

	void world_runtime::end_object_dialog(client_session& session, hb::shared::net::object_dialog_end_reason reason,
	                                      bool notify)
	{
		if (session.dialog_object_id == 0)
		{
			return;
		}
		if (notify)
		{
			hb::shared::net::object_dialog_end end;
			end.object_id = session.dialog_object_id;
			end.reason = static_cast<std::uint8_t>(reason);
			session.conn.queue_message(end.serialize());
		}
		log::info("object use: '{}' window on object {} ended (reason {})", session.name, session.dialog_object_id,
		          static_cast<int>(reason));
		session.dialog_object_id = 0;
	}

	void world_runtime::enforce_object_dialog_range(client_session& session)
	{
		namespace game = hb::shared::game;
		if (session.dialog_object_id == 0)
		{
			return;
		}
		const map_object_instance* object = m_maps.object_on(session.map_name, session.dialog_object_id);
		const gameobject_definition* definition =
			object != nullptr ? m_maps.gameobject_of(object->gameobject_id) : nullptr;
		if (definition == nullptr || !definition->interactive())
		{
			end_object_dialog(session, hb::shared::net::object_dialog_end_reason::object_gone, true);
			return;
		}
		const int distance =
			game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(), object->x, object->y);
		if (distance > definition->use_rule->use_range)
		{
			end_object_dialog(session, hb::shared::net::object_dialog_end_reason::out_of_range, true);
		}
	}

	// --- shops (.claude/design/plans/completed/shop-dialog.md) ---

	const shop_definition* world_runtime::validate_shop_action(client_session& session, std::uint32_t npc_guid)
	{
		// Every refusal logs which one it was (HB-0133); the ones a player can cause also close the window.
		if (session.dead)
		{
			log::info("shop refused: '{}' (character {}) is dead", session.name, session.character_id);
			return nullptr;
		}
		if (session.shop_id == 0 || session.talk_npc_guid == 0 || session.talk_npc_guid != npc_guid)
		{
			log::info("shop refused: '{}' (character {}) has no shop open with npc {} - a stale or forged request",
			          session.name, session.character_id, npc_guid);
			if (session.talk_npc_guid != npc_guid)
			{
				// The client still shows a shop the server closed: end it there. A different open partner is left
				// alone, since the client closes only the window of the guid named.
				hb::shared::net::npc_interact_end end;
				end.npc_guid = npc_guid;
				session.conn.queue_message(end.serialize());
			}
			return nullptr;
		}
		// Re-validate range on every action; the move-driven auto-end is a race a request must not trust.
		if (in_range_interaction_partner(session) == nullptr)
		{
			// the shopkeeper vanished or the player walked out of trading range: ended, and the window closed
			log::info("shop refused: '{}' (character {}) is out of range of npc {}, or it is gone - shop closed",
			          session.name, session.character_id, npc_guid);
			return nullptr;
		}
		const shop_definition* shop = m_shops.shop_of(static_cast<int>(session.shop_id));
		if (shop == nullptr)
		{
			// the shop definition disappeared (live authoring edit): close the whole interaction
			log::info("shop refused: '{}' (character {}) - shop {} left the catalog - shop closed", session.name,
			          session.character_id, session.shop_id);
			end_npc_interaction(session, true);
			return nullptr;
		}
		return shop;
	}

	void world_runtime::handle_shop_open(client_session& session,
	                                     const hb::shared::net::shop_open_request& request)
	{
		namespace game = hb::shared::game;
		// mirrors handle_npc_offering: a shop opens INSIDE an already-open interaction with that NPC
		if (session.dead || session.talk_npc_guid == 0 || session.talk_npc_guid != request.npc_guid)
		{
			return;
		}
		npc* target = find_npc(request.npc_guid);
		if (target == nullptr || target->dead)
		{
			end_npc_interaction(session, true); // partner vanished under us
			return;
		}
		// the offering must be one of THIS creature's rows, and must actually be a shop offering
		const std::vector<npc_offering>& offerings = m_dialogue.offerings_of(target->creature_id);
		const npc_offering* found = find_offering(offerings, request.offering_id);
		if (found == nullptr || found->kind != static_cast<int>(game::offering_kind::shop))
		{
			return;
		}
		const shop_definition* shop = m_shops.shop_of(found->shop_id);
		if (shop == nullptr)
		{
			log::warning("shop: offering {} on '{}' references unknown shop {} (ignored)", found->id,
			             target->internal_name, found->shop_id);
			return;
		}

		session.shop_id = static_cast<std::uint32_t>(shop->id);
		session.spell_shop_id = 0; // one shop at a time inside an interaction
		session.talk_node_id = 0; // the shop replaces any talk node the conversation stood at

		hb::shared::net::shop_open open;
		open.npc_guid = request.npc_guid;
		open.shop_id = static_cast<std::uint32_t>(shop->id);
		open.can_buy = shop->can_buy ? 1 : 0;
		open.can_sell = shop->can_sell ? 1 : 0;
		open.can_repair = shop->can_repair ? 1 : 0;
		for (const shop_item& listing : m_shops.items_of(shop->id))
		{
			if (open.stock.size() >= hb::shared::net::max_shop_stock)
			{
				break;
			}
			const item_definition* def = m_items.definition_of(listing.item_id);
			if (def == nullptr || def->buy_price < 0)
			{
				continue; // unknown or unbuyable listing: never offered
			}
			hb::shared::net::shop_stock_row row;
			row.item_id = static_cast<std::uint32_t>(listing.item_id);
			row.buy_price = def->buy_price;
			open.stock.push_back(row);
		}
		open.sold = load_buyback_rows(session);
		session.conn.queue_message(open.serialize());
		log::info("shop: '{}' opened '{}' (shop {}) at '{}' - {} ware(s), {} buy-back row(s)", session.name,
		          shop->internal_name, shop->id, target->internal_name, open.stock.size(), open.sold.size());
	}

	std::vector<hb::shared::net::shop_sold_row> world_runtime::load_buyback_rows(const client_session& session) const
	{
		// Sorted newest-first from the session's pool (a dozen at most).
		std::vector<buyback_pool_row> rows;
		for (const buyback_pool_row& row : session.buyback_pool)
		{
			if (m_items.definition_of(row.item_id) == nullptr)
			{
				log::warning("shop: buy-back row {} references unknown item {} (not served)", row.id, row.item_id);
				continue;
			}
			rows.push_back(row);
		}
		std::sort(rows.begin(), rows.end(),
		          [](const buyback_pool_row& a, const buyback_pool_row& b)
		          { return a.sold_at != b.sold_at ? a.sold_at > b.sold_at : a.id > b.id; });
		if (rows.size() > static_cast<std::size_t>(hb::shared::game::shop_buyback_pool_max))
		{
			rows.resize(static_cast<std::size_t>(hb::shared::game::shop_buyback_pool_max));
		}

		std::vector<hb::shared::net::shop_sold_row> sold;
		sold.reserve(rows.size());
		for (const buyback_pool_row& row : rows)
		{
			hb::shared::net::shop_sold_row wire;
			wire.buyback_id = static_cast<std::uint64_t>(row.id);
			wire.item_id = static_cast<std::uint32_t>(row.item_id);
			wire.quantity = static_cast<std::uint32_t>(std::max(1, row.quantity));
			wire.sale_value = row.sale_value;
			sold.push_back(wire);
		}
		return sold;
	}

	void world_runtime::send_shop_state(client_session& session)
	{
		hb::shared::net::shop_state state;
		state.npc_guid = session.talk_npc_guid;
		state.sold = load_buyback_rows(session);
		session.conn.queue_message(state.serialize());
	}

	// --- the Wizard Tower magic shop (.claude/design/plans/completed/magic-shop.md sect. 8) ---

	void world_runtime::handle_spell_shop_open(client_session& session,
	                                           const hb::shared::net::spell_shop_open_request& request)
	{
		namespace game = hb::shared::game;
		// mirrors handle_shop_open: a spell shop opens INSIDE an already-open interaction with that NPC
		if (session.dead || session.talk_npc_guid == 0 || session.talk_npc_guid != request.npc_guid)
		{
			return;
		}
		const npc* target = in_range_interaction_partner(session);
		if (target == nullptr)
		{
			return; // vanished, dead, another map or out of range: the interaction has been ended
		}
		// the offering must be one of THIS creature's rows, and must actually be a spell shop offering
		const std::vector<npc_offering>& offerings = m_dialogue.offerings_of(target->creature_id);
		const npc_offering* found = find_offering(offerings, request.offering_id);
		if (found == nullptr || found->kind != static_cast<int>(game::offering_kind::spell_shop))
		{
			return;
		}
		const spell_shop_definition* shop = m_spell_shops.shop_of(found->spell_shop_id);
		if (shop == nullptr)
		{
			log::warning("spell shop: offering {} on '{}' references unknown spell shop {} (ignored)", found->id,
			             target->internal_name, found->spell_shop_id);
			return;
		}

		session.shop_id = 0; // one shop at a time inside an interaction
		session.spell_shop_id = static_cast<std::uint32_t>(shop->id);
		session.talk_node_id = 0; // the shop replaces any talk node the conversation stood at

		hb::shared::net::spell_shop_open open;
		open.npc_guid = request.npc_guid;
		open.spell_shop_id = static_cast<std::uint32_t>(shop->id);
		for (const spell_shop_listing& listing : m_spell_shops.spells_of(shop->id))
		{
			if (open.spells.size() >= hb::shared::net::max_spell_shop_rows)
			{
				break; // the load already warned about a list past the cap
			}
			const spell_definition* spell = m_spells.definition_of(listing.spell_id);
			if (spell == nullptr)
			{
				continue; // load drops these; guarded so a row can never name a spell the gate cannot find
			}
			hb::shared::net::spell_shop_row row;
			row.spell_id = static_cast<std::uint16_t>(spell->id);
			row.price = spell->buyable ? static_cast<std::int32_t>(spell->learn_cost)
			                           : hb::shared::net::spell_shop_price_not_for_sale;
			open.spells.push_back(row);
		}
		session.conn.queue_message(open.serialize());
		log::info("spell shop: '{}' opened '{}' (spell shop {}) at '{}' - {} spell(s)", session.name,
		          shop->internal_name, shop->id, target->internal_name, open.spells.size());
	}

	const spell_shop_definition* world_runtime::validate_spell_shop_action(client_session& session,
	                                                                       std::uint32_t npc_guid)
	{
		if (session.dead || session.spell_shop_id == 0 || session.talk_npc_guid == 0 ||
		    session.talk_npc_guid != npc_guid)
		{
			return nullptr; // no spell shop open with that NPC (stale/forged request)
		}
		// re-validated on EVERY learn, as the item shop re-validates every action
		if (in_range_interaction_partner(session) == nullptr)
		{
			return nullptr; // the teacher vanished or the player walked out of range: ended
		}
		const spell_shop_definition* shop = m_spell_shops.shop_of(static_cast<int>(session.spell_shop_id));
		if (shop == nullptr)
		{
			end_npc_interaction(session, true); // the definition disappeared under us
			return nullptr;
		}
		return shop;
	}

	void world_runtime::handle_spell_learn(client_session& session, const hb::shared::net::spell_learn_request& request)
	{
		using hb::shared::game::spell_learn_result;
		const spell_shop_definition* shop = validate_spell_shop_action(session, request.npc_guid);
		const spell_definition* spell = m_spells.definition_of(static_cast<int>(request.spell_id));

		// GATHER, THEN DECIDE. The verdict is spell_learn_gate's alone - a pure function pinned by
		// self_test_spell_learn_gate - so the order of refusals cannot drift with the shape of this handler.
		spell_learn_gate_input input;
		input.shop_open = shop != nullptr;
		input.sold_here = shop != nullptr && spell != nullptr && m_spell_shops.sells(shop->id, spell->id);
		if (spell != nullptr)
		{
			input.known = knows_spell(session, spell->id);
			input.for_sale = spell->buyable;
			input.required_int = spell->required_int;
			input.required_spirit = spell->required_spirit;
			input.price = spell->learn_cost;
		}
		input.intelligence = session.stats.intelligence; // exactly the value the cast gate reads
		input.spirit = session.stats.spirit;
		input.gold = player_gold(session);

		spell_learn_result verdict = spell_learn_gate(input);
		if (verdict == spell_learn_result::learned)
		{
			// sold_here held, so spell is not null. grant_spell queues the debit and the book row as one atomic
			// unit and, on success, has already sent inventory_update then spell_learned (learned).
			if (grant_spell(session, *spell, input.price))
			{
				log::info("shop audit: '{}' (character {}) LEARNED '{}' for {} gold at spell shop {}", session.name,
				          session.character_id, spell->spell_name, input.price, shop->id);
				return;
			}
			// every gate passed and the write did not land: nothing was kept, and no narrower code says why
			verdict = spell_learn_result::refused;
		}
		log::debug("spell shop: '{}' (character {}) refused spell {} - result {} (int {}/{} spi {}/{} gold {}/{})",
		           session.name, session.character_id, request.spell_id, static_cast<int>(verdict),
		           input.intelligence, input.required_int, input.spirit, input.required_spirit, input.gold,
		           input.price);
		hb::shared::net::spell_learned refusal;
		refusal.spell_id = request.spell_id;
		refusal.result = static_cast<std::uint8_t>(verdict);
		session.conn.queue_message(refusal.serialize());
	}

	void world_runtime::handle_shop_buy(client_session& session,
	                                    const hb::shared::net::shop_buy_request& request)
	{
		namespace game = hb::shared::game;
		const shop_definition* shop = validate_shop_action(session, request.npc_guid);
		if (shop == nullptr || !shop->can_buy)
		{
			return;
		}
		const int quantity =
			std::clamp(static_cast<int>(request.quantity), 1, std::max(1, m_shop_rates.max_buy_quantity));
		// the ware must be part of THIS shop's listing (a forged item_id for another shop's stock is dropped)
		const std::vector<shop_item>& listings = m_shops.items_of(shop->id);
		const bool stocked = std::any_of(listings.begin(), listings.end(),
		                                 [&](const shop_item& listing)
		                                 { return listing.item_id == static_cast<int>(request.item_id); });
		const item_definition* def = m_items.definition_of(static_cast<int>(request.item_id));
		if (!stocked || def == nullptr || def->buy_price < 0)
		{
			return; // not stocked here / not buyable
		}
		// Bag slots: a purchase that does not fit whole is refused whole, before the charge.
		if (bag_intake_of(session, *def, quantity).accepted < quantity)
		{
			send_action_notice(session, hb::shared::net::notice_code::inventory_full);
			return;
		}
		const std::int64_t cost = static_cast<std::int64_t>(def->buy_price) * quantity;
		if (player_gold(session) < cost)
		{
			send_action_notice(session, hb::shared::net::notice_code::cannot_afford);
			return;
		}
		// The goods and the charge are one atomic unit (db_off_tick 3d): a refusal drops both, a crash keeps
		// neither or both. Nothing waits on MySQL, so the whole quantity is granted and charged.
		write_unit unit = atomic_unit(unit_shop_buy);
		const unix_time::unix_seconds now = unix_time::now_unix_seconds();
		if (!spend_gold(session, cost, unit))
		{
			return; // cannot happen after the check above; charged before granting, so a miss grants nothing
		}
		const int granted = grant_item(session, *def, quantity, def->max_durability, m_item_guids, now, unit);
		enqueue_player_unit(session.character_id, std::move(unit));
		send_inventory_snapshot(session);
		log::info("shop audit: '{}' (character {}) BOUGHT {}x '{}' for {} gold at shop {}", session.name,
		          session.character_id, granted, def->item_name, cost, shop->id);
	}

	void world_runtime::handle_shop_sell(client_session& session,
	                                     const hb::shared::net::shop_sell_request& request)
	{
		namespace game = hb::shared::game;
		const shop_definition* shop = validate_shop_action(session, request.npc_guid);
		if (shop == nullptr)
		{
			return; // logged, and the window closed, by validate_shop_action
		}
		// Every refusal below tells the player and logs which it was (HB-0133).
		if (!shop->can_sell)
		{
			refuse_shop_sell(session, request, hb::shared::net::notice_code::not_sellable, "this shop does not buy");
			return;
		}
		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end() || found->location != location_inventory)
		{
			// not owned / not a bag item (the Sell tab only accepts bag drags)
			refuse_shop_sell(session, request, hb::shared::net::notice_code::item_gone, "the item is not in the bag");
			return;
		}
		const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		if (def == nullptr)
		{
			refuse_shop_sell(session, request, hb::shared::net::notice_code::not_sellable,
			                 "the item has no definition in the catalog");
			return;
		}
		// currency can never be sold (selling gold for gold), and a worthless item has no sale (guard
		// sell_price > 0 so nothing is ever "sold for nothing")
		if (def->item_type == static_cast<int>(game::item_type::currency))
		{
			refuse_shop_sell(session, request, hb::shared::net::notice_code::not_sellable,
			                 std::format("'{}' is currency", def->item_name));
			return;
		}
		if (def->sell_price <= 0)
		{
			refuse_shop_sell(session, request, hb::shared::net::notice_code::not_sellable,
			                 std::format("'{}' has no sale value (sell_price {})", def->item_name, def->sell_price));
			return;
		}

		// capture what is being sold, then split the stack: the client's picked amount, clamped to the stack
		// (0 or over = the whole stack, mirroring a drop). A partial sale keeps the remainder in the bag.
		const int item_id = static_cast<int>(found->item_id);
		const int stack = std::max(1, static_cast<int>(found->quantity));
		const int durability = static_cast<int>(found->current_durability);
		int quantity = static_cast<int>(request.quantity);
		if (quantity <= 0 || quantity > stack)
		{
			quantity = stack;
		}
		const bool sell_all = quantity >= stack;
		const std::int64_t credit = static_cast<std::int64_t>(def->sell_price) * quantity;
		const unix_time::unix_seconds now = unix_time::now_unix_seconds();
		// The stack change, the buy-back row and the gold are one atomic unit (db_off_tick 3d).
		write_unit unit = atomic_unit(unit_shop_sell);
		keep_or_remove_owned_stack(session, found, sell_all ? 0 : stack - quantity, now, unit);

		// track the sale for buy-back while the pool has room; a sale past the cap still sells, it is just
		// no longer recoverable (the client shows the pool full)
		const bool tracked = session.buyback_pool.size() < static_cast<std::size_t>(game::shop_buyback_pool_max);
		if (tracked)
		{
			buyback_pool_row row;
			row.id = m_buyback_ids.take();
			row.item_id = item_id;
			row.quantity = quantity;
			row.sale_value = static_cast<int>(credit);
			row.current_durability = durability;
			row.sold_at = unix_time::to_db(now);
			unit.ops.push_back(buyback_row_insert(row.id, {{"account_id", session.account_id},
			                                               {"character_id", session.character_id},
			                                               {"item_id", static_cast<std::int64_t>(item_id)},
			                                               {"quantity", static_cast<std::int64_t>(quantity)},
			                                               {"sale_value", credit},
			                                               {"current_durability", static_cast<std::int64_t>(durability)},
			                                               {"sold_at", row.sold_at}}));
			session.buyback_pool.push_back(row);
		}
		grant_gold(session, credit, unit);
		enqueue_player_unit(session.character_id, std::move(unit));
		send_inventory_snapshot(session);
		send_shop_state(session);
		log::info("shop audit: '{}' (character {}) SOLD {}x '{}' (guid {}) for {} gold at shop {}{}",
		          session.name, session.character_id, quantity, def->item_name, request.guid, credit, shop->id,
		          tracked ? "" : " [buy-back pool full - not tracked]");
	}

	void world_runtime::refuse_shop_sell(client_session& session, const hb::shared::net::shop_sell_request& request,
	                                     hb::shared::net::notice_code notice, std::string_view reason)
	{
		send_action_notice(session, notice);
		log::info("shop audit: '{}' (character {}) sell of guid {} REFUSED at shop {} - {}", session.name,
		          session.character_id, request.guid, session.shop_id, reason);
	}

	void world_runtime::handle_shop_buyback(client_session& session,
	                                        const hb::shared::net::shop_buyback_request& request)
	{
		const shop_definition* shop = validate_shop_action(session, request.npc_guid);
		if (shop == nullptr)
		{
			return; // buy-back needs an open shop, but no specific capability (the pool is the character's)
		}
		// The session's own pool (loaded at entry): a row of another character is simply not in it.
		const auto pooled = std::find_if(session.buyback_pool.begin(), session.buyback_pool.end(),
		                                 [&request](const buyback_pool_row& row)
		                                 { return row.id == static_cast<std::int64_t>(request.buyback_id); });
		if (pooled == session.buyback_pool.end())
		{
			log::debug("shop: '{}' asked for buy-back row {}, not in its pool (already bought back, or not its own)",
			           session.name, request.buyback_id);
			return;
		}
		const std::int64_t buyback_id = pooled->id;
		const int item_id = pooled->item_id;
		const int quantity = std::max(1, pooled->quantity);
		const int sale_value = pooled->sale_value;
		const std::optional<int> durability = pooled->current_durability;
		const item_definition* def = m_items.definition_of(item_id);
		if (def == nullptr)
		{
			// Not loaded: refused. The buyback_history key to items removes a row whose item left hb_world, so
			// this is defence in depth, and a sale is never destroyed for it.
			return;
		}
		const std::int64_t price = hb::shared::game::shop_buyback_price(sale_value, m_shop_rates);
		if (player_gold(session) < price)
		{
			send_action_notice(session, hb::shared::net::notice_code::cannot_afford);
			return;
		}
		if (bag_intake_of(session, *def, quantity).accepted < quantity)
		{
			send_action_notice(session, hb::shared::net::notice_code::inventory_full);
			return; // refused whole before the charge; the row stays in the pool
		}
		const int restore_durability = durability.has_value() ? std::clamp(*durability, 0, def->max_durability)
		                                                      : def->max_durability;
		// The charge, the goods and the row's removal are one atomic unit (db_off_tick 3d): the row can never be
		// bought back twice, and a refusal leaves the gold, the bag and the pool as they were in the database.
		write_unit unit = atomic_unit(unit_shop_buyback);
		if (!spend_gold(session, price, unit))
		{
			return; // cannot happen after the check above; charged first, so a miss grants nothing
		}
		const int granted = grant_item(session, *def, quantity, restore_durability, m_item_guids,
		                               unix_time::now_unix_seconds(), unit);
		unit.ops.push_back(buyback_row_remove(buyback_id));
		session.buyback_pool.erase(pooled);
		enqueue_player_unit(session.character_id, std::move(unit));
		send_inventory_snapshot(session);
		send_shop_state(session);
		log::info("shop audit: '{}' (character {}) BOUGHT BACK {}x '{}' for {} gold at shop {}", session.name,
		          session.character_id, granted, def->item_name, price, shop->id);
	}

	void world_runtime::handle_shop_repair(client_session& session,
	                                       const hb::shared::net::shop_repair_request& request)
	{
		namespace game = hb::shared::game;
		const shop_definition* shop = validate_shop_action(session, request.npc_guid);
		if (shop == nullptr || !shop->can_repair)
		{
			return; // only the blacksmith repairs (the client hides the tab elsewhere)
		}
		const unix_time::unix_seconds stamp = unix_time::now_unix_seconds();
		const std::int64_t now = unix_time::to_db(stamp); // row stamp, whole Unix seconds
		// The restores and the charge are one atomic unit (db_off_tick 3d).
		write_unit unit = atomic_unit(unit_shop_repair);

		// restore one item's durability in memory + the unit (the caller has validated the charge)
		const auto restore = [&](hb::shared::net::inventory_item& item)
		{
			item.current_durability = item.max_durability;
			session.worn_item_guids.erase(item.guid); // the restore writes the absolute value itself
			unit.ops.push_back(item_row_update(
				item.guid, {{"current_durability", static_cast<std::int64_t>(item.max_durability)},
				            {"last_updated", now}}));
		};
		// the shared client/server cost of repairing one owned item (0 = whole/indestructible/worthless)
		const auto cost_of = [&](const hb::shared::net::inventory_item& item) -> int
		{
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def == nullptr || item.location == static_cast<std::uint8_t>(game::item_location::storage))
			{
				return 0;
			}
			return game::shop_repair_cost(static_cast<int>(item.current_durability),
			                              static_cast<int>(item.max_durability), def->sell_price, m_shop_rates);
		};

		if (request.repair_all != 0)
		{
			// repair-all: the summed cost over every damaged equipped + carried item, all-or-nothing
			std::int64_t total = 0;
			int damaged = 0;
			for (const hb::shared::net::inventory_item& item : session.inventory)
			{
				const int cost = cost_of(item);
				if (cost > 0)
				{
					total += cost;
					++damaged;
				}
			}
			if (damaged == 0 || total <= 0)
			{
				return; // nothing to repair
			}
			if (player_gold(session) < total)
			{
				send_action_notice(session, hb::shared::net::notice_code::cannot_afford);
				return;
			}
			for (hb::shared::net::inventory_item& item : session.inventory)
			{
				if (cost_of(item) > 0)
				{
					restore(item);
				}
			}
			// Charged after the restores: a debit can erase a spent gold stack, which moves the inventory.
			if (!spend_gold(session, total, unit))
			{
				return; // cannot happen after the check above
			}
			enqueue_player_unit(session.character_id, std::move(unit));
			send_inventory_snapshot(session);
			log::info("shop audit: '{}' (character {}) REPAIRED ALL ({} item(s)) for {} gold at shop {}",
			          session.name, session.character_id, damaged, total, shop->id);
			return;
		}

		const auto found = find_inventory_item(session, request.guid);
		if (found == session.inventory.end())
		{
			return;
		}
		const int cost = cost_of(*found);
		if (cost <= 0)
		{
			return; // whole, indestructible, or worthless: nothing to repair for nothing
		}
		if (player_gold(session) < cost)
		{
			send_action_notice(session, hb::shared::net::notice_code::cannot_afford);
			return;
		}
		// Restored before the charge: a debit can erase a spent gold stack, which would invalidate `found`.
		restore(*found);
		if (!spend_gold(session, cost, unit))
		{
			return; // cannot happen after the check above
		}
		enqueue_player_unit(session.character_id, std::move(unit));
		send_inventory_snapshot(session);
		log::info("shop audit: '{}' (character {}) REPAIRED item guid {} for {} gold at shop {}", session.name,
		          session.character_id, request.guid, cost, shop->id);
	}

	// --- gold + inventory mutation helpers (shared by the shop handlers) ---

	std::int64_t world_runtime::player_gold(const client_session& session) const
	{
		namespace game = hb::shared::game;
		std::int64_t total = 0;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_inventory)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def != nullptr && def->item_type == static_cast<int>(game::item_type::currency))
			{
				total += static_cast<std::int64_t>(item.quantity);
			}
		}
		return total;
	}

	bool world_runtime::spend_gold(client_session& session, std::int64_t amount, write_unit& unit)
	{
		if (amount <= 0)
		{
			return true; // nothing to charge (a free ware)
		}
		const std::optional<std::vector<gold_debit_step>> plan = plan_gold_debit(session, amount);
		if (!plan.has_value())
		{
			return false;
		}
		// Into the caller's atomic unit, so the charge lands with what it pays for (db_off_tick 3d).
		queue_gold_debit(*plan, unix_time::now_unix_seconds(), unit);
		apply_gold_debit(session, *plan);
		return true;
	}

	std::optional<std::vector<world_runtime::gold_debit_step>> world_runtime::plan_gold_debit(
		const client_session& session, std::int64_t amount) const
	{
		namespace game = hb::shared::game;
		std::vector<gold_debit_step> plan;
		if (amount <= 0)
		{
			return plan;
		}
		if (player_gold(session) < amount)
		{
			return std::nullopt;
		}
		std::int64_t remaining = amount;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (remaining <= 0)
			{
				break;
			}
			if (item.location != location_inventory)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def == nullptr || def->item_type != static_cast<int>(game::item_type::currency))
			{
				continue;
			}
			const std::int64_t take = std::min<std::int64_t>(remaining, static_cast<std::int64_t>(item.quantity));
			remaining -= take;
			plan.push_back(gold_debit_step{.guid = item.guid, .left = static_cast<std::int64_t>(item.quantity) - take});
		}
		return plan; // remaining is always 0 here, after the funds pre-check above
	}

	void world_runtime::queue_gold_debit(const std::vector<gold_debit_step>& plan, unix_time::unix_seconds now,
	                                     write_unit& unit)
	{
		for (const gold_debit_step& step : plan)
		{
			// What is LEFT, never a subtraction (risk R4): a replayed debit charges once.
			unit.ops.push_back(step.left > 0
			                       ? item_row_update(step.guid, {{"quantity", step.left},
			                                                     {"last_updated", unix_time::to_db(now)}})
			                       : item_row_remove(step.guid));
		}
	}

	void world_runtime::apply_gold_debit(client_session& session, const std::vector<gold_debit_step>& plan)
	{
		for (const gold_debit_step& step : plan)
		{
			if (step.left > 0)
			{
				const auto found = find_inventory_item(session, step.guid);
				if (found != session.inventory.end())
				{
					found->quantity = static_cast<std::uint32_t>(step.left);
				}
				continue;
			}
			erase_inventory_item(session, step.guid);
		}
	}

	void world_runtime::grant_gold(client_session& session, std::int64_t amount, write_unit& unit)
	{
		namespace game = hb::shared::game;
		if (amount <= 0)
		{
			return;
		}
		const item_definition* def = m_items.definition_of(game::gold_item_id);
		if (def == nullptr)
		{
			log::error("shop: gold item definition (id {}) missing - {} gold not granted", game::gold_item_id,
			           amount);
			return;
		}
		// currency never wears
		grant_item(session, *def, static_cast<int>(amount), 0, m_item_guids, unix_time::now_unix_seconds(), unit);
	}

	int world_runtime::grant_item(client_session& session, const item_definition& def, int quantity,
	                              int durability, row_id_sequence& guids, unix_time::unix_seconds stamp,
	                              write_unit& unit)
	{
		namespace game = hb::shared::game;
		if (quantity <= 0)
		{
			return 0;
		}
		const std::int64_t now = unix_time::to_db(stamp); // row stamp, whole Unix seconds
		int remaining = quantity;

		// Top up the bag's existing stacks first (stackable definitions only); a pickup comes through here too.
		const int cap = stack_cap(def);
		if (cap > 1)
		{
			for (hb::shared::net::inventory_item& owned : session.inventory)
			{
				if (remaining <= 0)
				{
					break;
				}
				if (owned.location != location_inventory || static_cast<int>(owned.item_id) != def.id)
				{
					continue;
				}
				const int room = cap - static_cast<int>(owned.quantity);
				if (room <= 0)
				{
					continue;
				}
				const int add = std::min(room, remaining);
				owned.quantity = static_cast<std::uint32_t>(static_cast<int>(owned.quantity) + add);
				unit.ops.push_back(item_row_update(
					owned.guid, {{"quantity", static_cast<std::int64_t>(owned.quantity)}, {"last_updated", now}}));
				remaining -= add;
			}
		}

		// Mint the rest in rows of at most the item's max stack (one per unit for a non-stackable), fanned.
		while (remaining > 0)
		{
			const int mint_quantity = std::min(remaining, cap);
			// Asked per iteration, not hoisted: each mint advances the bag count, or a batch would share one pixel.
			const bag_slot slot = next_bag_slot(session);
			// Numbered here, never by MySQL (user Q5): the guid is on the wire before the row lands.
			const std::int64_t new_guid = guids.take();
			unit.ops.push_back(item_row_insert(
				new_guid,
				{{"account_id", session.account_id},
				 {"character_id", session.character_id},
				 {"item_id", static_cast<std::int64_t>(def.id)},
				 {"quantity", static_cast<std::int64_t>(mint_quantity)},
				 {"location", static_cast<std::int64_t>(game::item_location::inventory)},
				 {"pos_x", static_cast<std::int64_t>(slot.x)},
				 {"pos_y", static_cast<std::int64_t>(slot.y)},
				 {"pos_z", static_cast<std::int64_t>(slot.z)},
				 {"current_durability", static_cast<std::int64_t>(std::clamp(durability, 0, def.max_durability))},
				 {"obtained_when", now},
				 {"last_updated", now}}));
			hb::shared::net::inventory_item bag_item;
			bag_item.guid = static_cast<std::uint64_t>(new_guid);
			bag_item.item_id = static_cast<std::uint32_t>(def.id);
			bag_item.quantity = static_cast<std::uint32_t>(mint_quantity);
			bag_item.location = location_inventory;
			bag_item.pos_x = static_cast<std::int16_t>(slot.x);
			bag_item.pos_y = static_cast<std::int16_t>(slot.y);
			bag_item.pos_z = static_cast<std::uint8_t>(slot.z);
			bag_item.current_durability =
				static_cast<std::uint16_t>(std::clamp(durability, 0, def.max_durability));
			bag_item.max_durability = static_cast<std::uint16_t>(def.max_durability);
			session.inventory.push_back(bag_item);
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

	void world_runtime::wear_item(client_session& session, hb::shared::net::inventory_item& item, int amount)
	{
		if (item.max_durability == 0 || item.current_durability == 0 || amount <= 0)
		{
			return; // indestructible, or already broken (a broken item is never worn, but stay safe)
		}
		const int worn_to = std::max(0, static_cast<int>(item.current_durability) - amount);
		item.current_durability = static_cast<std::uint16_t>(worn_to);
		if (worn_to > 0)
		{
			// A dirty-item snapshot, not a write per hit (db_off_tick 3a): flushed on its timer, a save or logout.
			session.worn_item_guids.insert(item.guid);
			// stream the new durability so the client's tooltip / repair displays stay live
			send_inventory_snapshot(session);
			return;
		}
		// Broken: auto-unequipped, unusable until repaired (the gates refuse 0 durability); the bag spot stays.
		// Queued at once, both columns in one statement, so a crash never restores a broken piece as worn.
		item.location = location_inventory;
		session.worn_item_guids.erase(item.guid);
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds()); // row stamp, whole Unix seconds
		write_unit unit = atomic_unit(unit_durability);
		unit.ops.push_back(item_row_update(item.guid, {{"current_durability", std::int64_t{0}},
		                                               {"location", static_cast<std::int64_t>(location_inventory)},
		                                               {"last_updated", now}}));
		enqueue_player_unit(session.character_id, std::move(unit));
		send_action_notice(session, hb::shared::net::notice_code::item_broken);
		send_inventory_snapshot(session);
		broadcast_equipment_change(session); // observers drop the broken piece from the player's overlay
		log::info("durability: character {} item guid {} BROKE (auto-unequipped)", session.character_id,
		          item.guid);
	}

	// --- chat (.claude/design/plans/completed/chat_system.md) ---

	void world_runtime::handle_chat(client_session& session, const hb::shared::net::chat_send_request& request,
	                                double now)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		// Every rejection is logged, recorded raw in the moderation log, and noticed to the speaker. The client
		// mirrors these rules, so a notice that arrives proves a client gate is missing.
		const auto channel_byte = static_cast<std::uint8_t>(request.channel);
		if (request.channel != net::chat_channel::say && request.channel != net::chat_channel::faction)
		{
			// a raw wire byte, so an unknown value must never reach the routing
			log::debug("chat dropped from '{}': unknown channel {}", session.name,
			           static_cast<std::uint8_t>(request.channel));
			reject_chat(session, channel_byte, request.text, chat_reject_reason::bad_channel);
			return;
		}
		if (request.text.size() > net::chat_text_size)
		{
			log::debug("chat dropped from '{}': {} bytes over the {}-byte cap", session.name,
			           request.text.size(), net::chat_text_size);
			reject_chat(session, channel_byte, request.text, chat_reject_reason::too_long);
			return;
		}
		const std::string_view trimmed = trim_chat_text(request.text);
		if (trimmed.empty())
		{
			log::debug("chat dropped from '{}': nothing left after trimming", session.name);
			reject_chat(session, channel_byte, request.text, chat_reject_reason::empty);
			return;
		}
		for (const char raw : trimmed)
		{
			const auto byte = static_cast<std::uint8_t>(raw);
			if (byte < hb::shared::ascii::printable_first || byte > hb::shared::ascii::printable_last)
			{
				log::debug("chat dropped from '{}': byte 0x{:02x} is outside printable ASCII", session.name,
				           static_cast<std::uint8_t>(byte));
				reject_chat(session, channel_byte, request.text, chat_reject_reason::not_printable);
				return;
			}
		}
		// --- who may speak (strongest gate first) ---
		if (session.dead)
		{
			// A dead player says nothing on any channel (user, 2026-09-04); the client mirrors it with a DEAD chip.
			log::debug("chat dropped from '{}': a dead player may not speak on any channel", session.name);
			reject_chat(session, channel_byte, request.text, chat_reject_reason::dead);
			return;
		}
		const game::faction side = session.entity.get_faction();
		if (request.channel == net::chat_channel::faction && side == game::faction::traveler)
		{
			// a traveler reads both faction channels and speaks on neither; the client already says so
			log::debug("chat dropped from '{}': a traveler may not speak on the faction channel", session.name);
			reject_chat(session, channel_byte, request.text, chat_reject_reason::traveler_faction);
			return;
		}
		if (!take_chat_token(session, now))
		{
			log::debug("chat dropped from '{}': rate limited (1 line per {}s, burst {})", session.name,
			           m_chat_tuning.rate_period_seconds, m_chat_tuning.rate_burst);
			reject_chat(session, channel_byte, request.text, chat_reject_reason::rate_limited);
			return;
		}
		net::chat_message line;
		line.speaker_id = session.entity.id(); // always the real entity id - a receiver that does not know
		                                       // it simply draws no bubble
		line.speaker_name = session.name;      // RAW: server-authored content is never localized on the wire
		line.channel = request.channel;
		line.speaker_side = static_cast<std::uint8_t>(side);
		line.text = std::string(trimmed); // shortcodes stay unresolved - substitution is a client render step
		const int recipients = broadcast_chat(session, line);
		// Logged after the broadcast for the real reach; the text is the trimmed line that went out.
		log_chat_line(session, channel_byte, line.text, chat_reject_reason::accepted, recipients);
	}

	void world_runtime::reject_chat(client_session& session, std::uint8_t channel, std::string_view raw_text,
	                                chat_reject_reason reason)
	{
		namespace net = hb::shared::net;
		if (reason == chat_reject_reason::accepted)
		{
			return; // not a refusal - an accepted line is logged by handle_chat with its real reach
		}
		log_chat_line(session, channel, raw_text, reason, 0);
		// Log and wire reasons are separate vocabularies (a human later, the client now); this switch is the only
		// bridge, written out in full so a new reason shows up in review.
		net::chat_rejected notice;
		switch (reason)
		{
		case chat_reject_reason::rate_limited:
			notice.reason = net::chat_reject::rate_limited;
			break;
		case chat_reject_reason::too_long:
			notice.reason = net::chat_reject::too_long;
			break;
		case chat_reject_reason::not_printable:
			notice.reason = net::chat_reject::not_printable;
			break;
		case chat_reject_reason::empty:
			notice.reason = net::chat_reject::empty;
			break;
		case chat_reject_reason::traveler_faction:
			// the log names the rule, the wire names what the speaker lacks
			notice.reason = net::chat_reject::no_faction;
			break;
		case chat_reject_reason::bad_channel:
			notice.reason = net::chat_reject::bad_channel;
			break;
		case chat_reject_reason::dead:
			notice.reason = net::chat_reject::dead;
			break;
		case chat_reject_reason::accepted:
		default:
			return; // unreachable (guarded above), and an unmapped reason tells the speaker nothing false
		}
		// The speaker only: broadcasting a refusal would amplify a spammer. No text; the client has it.
		session.conn.queue_message(notice.serialize());
	}

	std::string world_runtime::jumble_chat_text(std::string_view text, std::uint32_t seed)
	{
		// Not a tunable (hard rule 10): the duration and the jumbles_chat flag are the data; the alphabet is ASCII.
		std::string out;
		out.reserve(text.size());
		std::uint32_t state = seed;
		for (const char c : text)
		{
			if (c == ' ')
			{
				out.push_back(c); // word boundaries survive - see the header note on why
				continue;
			}
			state = state * jumble_lcg_multiplier + jumble_lcg_increment;
			// the low bit alternates every step and would draw every other letter from half the alphabet
			out.push_back(jumble_alphabet[(state >> jumble_lcg_high_bits_shift) % jumble_alphabet.size()]);
		}
		return out;
	}

	int world_runtime::broadcast_chat(const client_session& speaker, const hb::shared::net::chat_message& line)
	{
		const hb::shared::net::message serialized = line.serialize();
		const std::uint32_t speaker_id = speaker.entity.id();
		const hb::shared::game::faction speaker_side = speaker.entity.get_faction();
		// Confuse Language (spells.md 4.50 item 22): jumbled per recipient at delivery - the speaker's status
		// scrambles outgoing, a listener's incoming. One lazy scramble per line; unafflicted pairs pay nothing.
		const bool speaker_jumbles = status_jumbles_chat(speaker.statuses);
		std::optional<hb::shared::net::message> scrambled;
		const auto scrambled_message = [&]() -> const hb::shared::net::message&
		{
			if (!scrambled.has_value())
			{
				hb::shared::net::chat_message copy = line;
				// Seeded from the roller per line, so the same sentence does not jumble the same way twice.
				copy.text = jumble_chat_text(line.text, static_cast<std::uint32_t>(
				                                            m_roll.range(0, chat_jumble_seed_max)));
				scrambled = copy.serialize();
			}
			return *scrambled;
		};
		int recipients = 0;
		for (client_session& observer : m_clients)
		{
			if (!observer.entered)
			{
				continue;
			}
			bool hears = false;
			if (line.channel == hb::shared::net::chat_channel::say)
			{
				// Say: heard by those who already KNOW the speaker (the interest radius stream_to keeps), as a
				// bubble needs the entity. Faction is irrelevant on say.
				hears = &observer == &speaker || known_contains(observer.known_ids, speaker_id);
			}
			else
			{
				// faction: server-wide; the speaker's side hears it, and a traveler reads both sides
				const hb::shared::game::faction side = observer.entity.get_faction();
				hears = side == speaker_side || side == hb::shared::game::faction::traveler;
			}
			if (hears)
			{
				// Either end: outgoing when the speaker carries it, incoming when this listener does.
				const bool jumbled = speaker_jumbles || status_jumbles_chat(observer.statuses);
				observer.conn.queue_message(jumbled ? scrambled_message() : serialized);
				++recipients;
			}
		}
		log::debug("chat from '{}' on channel {}: {} recipient(s){}", speaker.name,
		           static_cast<std::uint8_t>(line.channel), recipients,
		           speaker_jumbles ? " (speaker is confused - every line jumbled)" : "");
		return recipients;
	}

	void world_runtime::log_chat_line(const client_session& session, std::uint8_t channel,
	                                  std::string_view text, chat_reject_reason reason, int recipients)
	{
		chat_log_entry entry;
		// The account id matters most: bans are per account, and a name is the first thing changed.
		entry.account_id = session.account_id;
		entry.character_id = session.character_id;
		entry.character = session.name;
		entry.side = session.entity.get_faction();
		entry.channel = channel;
		entry.map = session.map_name;
		entry.x = session.entity.tile_x();
		entry.y = session.entity.tile_y();
		entry.text = std::string(text);
		entry.reason = reason;
		entry.recipients = recipients;
		m_chat_log.write(entry);
	}

	bool world_runtime::take_chat_token(client_session& session, double now)
	{
		if (session.chat_tokens_seconds <= 0.0)
		{
			session.chat_tokens_seconds = now; // first line of the session: the bucket starts full
			session.chat_tokens = static_cast<double>(m_chat_tuning.rate_burst);
		}
		const double elapsed = std::max(0.0, now - session.chat_tokens_seconds);
		session.chat_tokens_seconds = now;
		session.chat_tokens = std::min(static_cast<double>(m_chat_tuning.rate_burst),
		                               session.chat_tokens + elapsed / m_chat_tuning.rate_period_seconds);
		if (session.chat_tokens < 1.0)
		{
			return false;
		}
		session.chat_tokens -= 1.0;
		return true;
	}

	world_runtime::client_session* world_runtime::present_owner_of(const npc& subject)
	{
		// By character id, so a relog still finds them; an owner on another map counts as absent.
		client_session* owner = subject.is_summon() ? find_session_by_character(subject.summoner_character_id)
		                                            : nullptr;
		return owner != nullptr && owner->map_id == subject.map_id ? owner : nullptr;
	}

	world_runtime::prey_terms world_runtime::prey_terms_of(const npc& subject, const client_session* present_owner,
	                                                       double now) const
	{
		const chase_leash leash = leash_of(subject, present_owner);
		prey_terms terms;
		terms.self = hb::shared::game::identity_of_creature(subject.entity);
		// A target taken now has this tile for its contact point; a pet's anchor stays its summoner.
		terms.anchor = leash.to_owner ? leash.anchor
		                              : hb::shared::game::tile_coord{subject.entity.tile_x(), subject.entity.tile_y()};
		terms.leash_tiles = leash.tiles;
		terms.measure = leash.measure;
		terms.now = now;
		return terms;
	}

	bool world_runtime::player_is_prey(const npc& subject, const client_session& candidate,
	                                   const prey_terms& terms) const
	{
		namespace game = hb::shared::game;
		// A dead player is a corpse, never a target.
		if (!candidate.entered || candidate.dead || candidate.map_id != subject.map_id)
		{
			return false;
		}
		// The target it gave up on is passed over until its ignore time is out (HB-0278).
		if (target_ignored(subject, candidate.entity.id(), terms.now))
		{
			return false;
		}
		// A guard ignores travelers; a summon never hunts its summoner, whom a criminal brand reads as an enemy.
		const game::combatant_identity identity = game::identity_of_player(candidate.entity);
		if (game::compute_relationship(terms.self, identity) != game::relationship::enemy ||
		    (subject.is_summon() && candidate.character_id == subject.summoner_character_id))
		{
			return false;
		}
		// Invisibility hides from creatures too (spells.md 4.67), and a player still loading the map is not
		// hunted (HB-0151); the chase-drop agrees with both.
		if (concealed_from_viewer(terms.self, subject.entity.id(), candidate.entity.id(), identity) ||
		    arrival_protected(candidate, terms.now))
		{
			return false;
		}
		const game::tile_coord here{subject.entity.tile_x(), subject.entity.tile_y()};
		return judge_leash(terms.anchor, terms.leash_tiles, here,
		                   {candidate.entity.tile_x(), candidate.entity.tile_y()}, terms.measure)
			.holds();
	}

	bool world_runtime::creature_is_prey(const npc& subject, const npc& candidate, const prey_terms& terms) const
	{
		namespace game = hb::shared::game;
		if (&candidate == &subject || candidate.dead || candidate.map_id != subject.map_id ||
		    target_ignored(subject, candidate.entity.id(), terms.now))
		{
			return false;
		}
		// Only creatures this one is hostile to (a guard -> an enemy monster), and only ones it can see.
		const game::combatant_identity identity = game::identity_of_creature(candidate.entity);
		if (game::compute_relationship(terms.self, identity) != game::relationship::enemy ||
		    concealed_from_viewer(terms.self, subject.entity.id(), candidate.entity.id(), identity))
		{
			return false;
		}
		const game::tile_coord here{subject.entity.tile_x(), subject.entity.tile_y()};
		return judge_leash(terms.anchor, terms.leash_tiles, here,
		                   {candidate.entity.tile_x(), candidate.entity.tile_y()}, terms.measure)
			.holds();
	}

	world_runtime::client_session* world_runtime::nearest_prey_player(const npc& subject, int radius,
	                                                                  const prey_terms& terms)
	{
		// The index asks the filters only of a candidate nearer than the best so far; a tie goes to the earlier
		// session, as a scan of m_clients gives it.
		const std::optional<tile_index::occupant> found = m_tiles.nearest(
			subject.map_id, subject.entity.tile_x(), subject.entity.tile_y(), radius,
			tile_index::occupant_kind::player,
			[this, &subject, &terms](const tile_index::occupant& listed)
			{
				const client_session* candidate = find_session_by_sequence(listed.order);
				return candidate != nullptr && player_is_prey(subject, *candidate, terms);
			});
		return found.has_value() ? find_session_by_sequence(found->order) : nullptr;
	}

	npc* world_runtime::nearest_prey_creature(const npc& subject, int radius, const prey_terms& terms)
	{
		// A tie goes to the earlier creature in the map's roster, as a scan of it gives it.
		const std::optional<tile_index::occupant> found = m_tiles.nearest(
			subject.map_id, subject.entity.tile_x(), subject.entity.tile_y(), radius,
			tile_index::occupant_kind::creature,
			[this, &subject, &terms](const tile_index::occupant& listed)
			{
				const npc* candidate = find_npc(listed.id);
				return candidate != nullptr && creature_is_prey(subject, *candidate, terms);
			});
		return found.has_value() ? find_npc(found->id) : nullptr;
	}

	void world_runtime::spawn_npcs(hb::shared::db::database& gamedata)
	{
		namespace game = hb::shared::game;

		// Spawn definitions by id: resume needs each instance's home anchor and ranges; the top-up walks them.
		std::unordered_map<int, const creature_spawn_def*> spawn_by_id;
		for (const creature_spawn_def& spawn : m_creatures.spawns())
		{
			spawn_by_id.emplace(spawn.id, &spawn);
		}

		// Resume the persisted population (gamedata.spawned_creatures): unlike 1999 creatures survive a reboot,
		// a corpse is reaped with its row, and the guid allocator is bumped past every stored id.
		const double now = monotonic_seconds();
		std::size_t resumed = 0;
		boot_placement_report placement;
		const hb::shared::db::row_set creature_rows = gamedata.select_rows(std::string(spawned_creatures_table), {}, {});
		const hb::shared::db::column_index guid_at = creature_rows.column("guid");
		const hb::shared::db::column_index spawn_id_at = creature_rows.column("spawn_id");
		const hb::shared::db::column_index creature_id_at = creature_rows.column("creature_id");
		const hb::shared::db::column_index max_hp_at = creature_rows.column("max_hp");
		const hb::shared::db::column_index current_hp_at = creature_rows.column("current_hp");
		const hb::shared::db::column_index max_mp_at = creature_rows.column("max_mp");
		const hb::shared::db::column_index current_mp_at = creature_rows.column("current_mp");
		const hb::shared::db::column_index defense_at = creature_rows.column("defense");
		const hb::shared::db::column_index x_at = creature_rows.column("x");
		const hb::shared::db::column_index y_at = creature_rows.column("y");
		const hb::shared::db::column_index direction_at = creature_rows.column("direction");
		for (const hb::shared::db::row_set::row_view row : creature_rows)
		{
			const auto guid = static_cast<std::uint32_t>(as_int64(row.cell(guid_at)));
			if (guid >= m_next_creature_guid)
			{
				m_next_creature_guid = guid + 1;
			}
			const int spawn_id = static_cast<int>(as_int64(row.cell(spawn_id_at)));
			const int creature_id = static_cast<int>(as_int64(row.cell(creature_id_at)));
			const creature_template* tmpl = m_creatures.template_of(creature_id);
			const auto spawn_found = spawn_by_id.find(spawn_id);
			if (tmpl == nullptr || spawn_found == spawn_by_id.end())
			{
				// A deactivated spawn or refused template: skipped but kept, so reactivation resumes it; the rows of
				// a removed spawn or creature go with it (spawned_creatures keys cascade).
				continue;
			}

			const creature_spawn_def& spawn = *spawn_found->second;
			saved_creature saved;
			saved.guid = guid;
			saved.max_hp = static_cast<int>(as_int64(row.cell(max_hp_at)));
			saved.current_hp = static_cast<int>(as_int64(row.cell(current_hp_at)));
			saved.max_mp = static_cast<int>(as_int64(row.cell(max_mp_at)));
			saved.current_mp = static_cast<int>(as_int64(row.cell(current_mp_at)));
			saved.defense = static_cast<int>(as_int64(row.cell(defense_at)));
			saved.tile = {static_cast<int>(as_int64(row.cell(x_at))), static_cast<int>(as_int64(row.cell(y_at)))};
			saved.direction = static_cast<int>(as_int64(row.cell(direction_at)));
			// A fake spawn (user, 2026-10-01): the saved tile places nothing, a fresh roll does.
			const double pick_started = monotonic_seconds();
			const boot_tile placed = pick_boot_tile(spawn, m_maps.map_of(spawn.map_name), saved.tile);
			placement.pick_seconds += monotonic_seconds() - pick_started;
			count_boot_tile(placement, placed.source);
			if (placed.source == boot_tile_source::left_out)
			{
				log::warning("world: creature {} of spawn {} has no free tile in its spawn area or on its saved tile "
				             "{},{} - left out of this boot, its row kept",
				             guid, spawn_id, saved.tile.x, saved.tile.y);
				continue;
			}
			const npc& instance = resume_creature(saved, spawn, *tmpl, placed.tile, now);
			placement.rows_stale += instance.save_listed ? 1 : 0;
			++resumed;
		}
		log::info("world: boot placement - {} saved creature(s) rolled onto a fresh tile of their spawn area, {} kept "
		          "their saved tile, {} left out; the rolls took {:.2f} ms; {} row(s) now stale, written by the "
		          "creature save cycle",
		          placement.rolled, placement.kept_saved_tile, placement.left_out,
		          placement.pick_seconds * units::milliseconds_per_second, placement.rows_stale);

		// --- top each active spawn up to its limit with fresh rolls, persisted as ONE unit on the worker ---
		// The rows land after the world serves (db_off_tick 4.8); a crash first only means fresh rolls next boot.
		write_unit fresh_rows;
		fresh_rows.label = std::string(unit_boot_population);
		fresh_rows.report = true;
		std::size_t fresh = 0;
		for (const creature_spawn_def& spawn : m_creatures.spawns())
		{
			const game::map_data* map = m_maps.map_of(spawn.map_name);
			if (map == nullptr)
			{
				continue;
			}
			int alive = m_alive_per_spawn[spawn.id];
			while (alive < spawn.spawn_limit)
			{
				// the creature is chosen per instance: a multi spawner weight-rolls a fresh pick each time
				const creature_template* tmpl = m_creatures.template_of(pick_spawn_creature(spawn));
				if (tmpl == nullptr)
				{
					break; // no usable creature (load validates ids, so this is a safety net)
				}
				// The pick searches the whole rectangle, the anchor and its rings before it gives up, so a miss
				// means no usable tile is left anywhere and every further try would miss the same way (HB-0279).
				const auto tile = pick_spawn_tile(spawn, *map);
				if (!tile)
				{
					log::warning("world: spawn {} on '{}' has no usable tile left in its rectangle, at its anchor or "
					             "around it - {} of its {} creature(s) wait for the respawn timer",
					             spawn.id, spawn.map_name, spawn.spawn_limit - alive, spawn.spawn_limit);
					break;
				}
				npc instance = roll_creature(spawn, *tmpl, tile->x, tile->y);
				fresh_rows.ops.push_back(take_creature_insert(instance, now));
				add_npc(std::move(instance), now);
				++alive;
				++fresh;
			}
		}
		if (!fresh_rows.ops.empty())
		{
			m_persistence.enqueue(std::move(fresh_rows));
		}

		log::info("world: creature population = {} ({} resumed, {} freshly spawned, their rows queued) in {:.1f} ms",
		          m_npcs.size(), resumed, fresh, (monotonic_seconds() - now) * units::milliseconds_per_second);
	}

	world_runtime::boot_tile world_runtime::pick_boot_tile(const creature_spawn_def& spawn,
	                                                       const hb::shared::game::map_data* map,
	                                                       hb::shared::game::tile_coord saved)
	{
		if (map == nullptr)
		{
			return {boot_tile_source::saved, saved}; // its map is not loaded: nothing to roll on, as before
		}
		if (const std::optional<hb::shared::game::tile_coord> rolled = pick_spawn_tile(spawn, *map))
		{
			return {boot_tile_source::rolled, *rolled};
		}
		// A fresh spawn would not be made; a saved creature exists, so it keeps the one tile it is known to fit.
		if (map->is_passable(saved.x, saved.y) && !tile_occupied(spawn.map_name, saved.x, saved.y, 0))
		{
			return {boot_tile_source::saved, saved};
		}
		return {boot_tile_source::left_out, saved};
	}

	void world_runtime::count_boot_tile(boot_placement_report& report, boot_tile_source source)
	{
		switch (source)
		{
		case boot_tile_source::rolled:
			++report.rolled;
			break;
		case boot_tile_source::saved:
			++report.kept_saved_tile;
			break;
		case boot_tile_source::left_out:
			++report.left_out;
			break;
		}
	}

	npc& world_runtime::resume_creature(const saved_creature& row, const creature_spawn_def& spawn,
	                                    const creature_template& tmpl, hb::shared::game::tile_coord tile, double now)
	{
		namespace game = hb::shared::game;

		npc instance;
		instance.map_name = spawn.map_name;
		instance.map_id = map_id_of(instance.map_name);
		init_npc_from_template(instance, tmpl, spawn, m_combat.creature_min_sight_range_tiles);
		// the persisted instance state: guid, rolled-once stats and pools
		instance.max_hp = row.max_hp;
		instance.current_hp = row.current_hp;
		instance.max_mp = row.max_mp;
		instance.current_mp = row.current_mp;
		instance.defense = row.defense;
		instance.entity.set_id(row.guid);
		// Its row as read, first: that is what `saved` must say the row holds.
		instance.entity.set_tile(static_cast<std::int16_t>(row.tile.x), static_cast<std::int16_t>(row.tile.y));
		instance.entity.set_direction(static_cast<std::uint8_t>(row.direction));
		instance.saved = save_image_of(instance);
		instance.last_synced_seconds = now;
		// Then the boot placement: the tile it stands on is its spawn point, as for a fresh spawn.
		instance.spawn_x = tile.x;
		instance.spawn_y = tile.y;
		instance.entity.set_tile(static_cast<std::int16_t>(tile.x), static_cast<std::int16_t>(tile.y));
		if (spawn.facing >= 0)
		{
			instance.entity.set_direction(static_cast<std::uint8_t>(spawn.facing));
		}
		instance.entity.start_action(game::creature_action::stand);
		npc& placed = add_npc(std::move(instance), now);
		if (save_image_of(placed) != placed.saved)
		{
			m_activity.list_for_save(placed);
		}
		return placed;
	}

	int world_runtime::pick_spawn_creature(const creature_spawn_def& spawn)
	{
		if (!spawn.multi_creature)
		{
			return spawn.creature_id;
		}
		const std::vector<spawn_member>& members = m_creatures.members(spawn.id);
		if (members.empty())
		{
			return spawn.creature_id; // a multi spawner with no usable members falls back to its creature_id
		}
		int total = 0;
		for (const spawn_member& member : members)
		{
			total += member.weight;
		}
		int roll = m_roll.range(1, total);
		for (const spawn_member& member : members)
		{
			roll -= member.weight;
			if (roll <= 0)
			{
				return member.creature_id;
			}
		}
		return members.back().creature_id;
	}

	void world_runtime::init_npc_from_template(npc& instance, const creature_template& tmpl,
	                                           const creature_spawn_def& spawn, int min_sight_range_tiles)
	{
		instance.spawn_id = spawn.id;
		apply_creature_template(instance, tmpl, min_sight_range_tiles);
	}

	void world_runtime::apply_creature_template(npc& instance, const creature_template& tmpl,
	                                            int min_sight_range_tiles)
	{
		namespace game = hb::shared::game;
		instance.internal_name = tmpl.internal_name;
		instance.creature_id = tmpl.id;
		instance.wander_radius = tmpl.wander_distance;
		// The sight floor (user, 2026-10-01): only a creature that hunts on sight is lifted to it.
		instance.aggro_radius =
			tmpl.is_aggressive ? std::max(min_sight_range_tiles, tmpl.sight_range) : tmpl.sight_range;
		instance.attack_radius = tmpl.attack_range;
		instance.leash_radius = tmpl.chase_distance;
		instance.is_aggressive = tmpl.is_aggressive;
		instance.damage_min = tmpl.damage_min;
		instance.damage_max = tmpl.damage_max;
		instance.attack_delay_ms = tmpl.attack_delay_ms;
		instance.regen_delay_ms = tmpl.regen_time;
		instance.regen_percent = tmpl.regen_percent;
		instance.regen_tick_ms = tmpl.regen_tick;
		// The team and keeper flag live on the shared entity; set here, in the path spawn and resume share,
		// since a missed mirror in resume once streamed every creature as a traveler.
		instance.entity.set_display_id(tmpl.display_id);
		if (!instance.is_summon())
		{
			instance.entity.set_faction(static_cast<game::faction>(tmpl.faction)); // a summon fights for its summoner
		}
		instance.entity.set_invulnerable(tmpl.invulnerable);
		// Per-tile cadence is 1999's ATime (move_delay_ms): slide for the walk animation, rest the remainder.
		instance.step_interval =
			instance.entity.action_duration(static_cast<std::uint8_t>(game::creature_action::walk));
		instance.step_pause = std::max(
			min_step_pause_seconds,
			static_cast<double>(tmpl.move_delay_ms) / units::milliseconds_per_second - instance.step_interval);
	}

	bool world_runtime::regen_clock_restarts(bool harmed, bool holds_target)
	{
		// User rule: out of combat means neither hurt nor hunting.
		return harmed || holds_target;
	}

	double world_runtime::regen_share_of_max_hp(double regen_percent)
	{
		// User rule: a fraction, so 0.01 is 1% of max HP a tick.
		return regen_percent;
	}

	int world_runtime::regen_tick_amount(int max_hp, double regen_percent)
	{
		const double share = std::max(0.0, regen_share_of_max_hp(regen_percent));
		const double amount = std::floor(static_cast<double>(max_hp) * share);
		// at least 1, so a small creature still heals; at most the pool, so a huge share cannot overflow
		return static_cast<int>(std::clamp(amount, 1.0, static_cast<double>(std::max(1, max_hp))));
	}

	bool world_runtime::regen_authored(const npc& subject)
	{
		return subject.regen_percent > 0.0 && subject.regen_tick_ms > 0;
	}

	void world_runtime::restart_regen_clock(npc& subject, double now)
	{
		subject.regen_ready_time =
			now + static_cast<double>(std::max(0, subject.regen_delay_ms)) / units::milliseconds_per_second;
		if (subject.regenerating)
		{
			subject.regenerating = false;
			log::debug("regen: creature {} '{}' interrupted at hp {}/{} after {:.1f} s", subject.entity.id(),
			           subject.internal_name, subject.current_hp, subject.max_hp, now - subject.regen_started_time);
		}
	}

	void world_runtime::step_creature_regen(npc& subject, double now)
	{
		const bool owed = m_creature_tuning.regen_enabled && !subject.dead && !subject.is_summon() &&
		                  regen_authored(subject) && subject.current_hp < subject.max_hp;
		subject.regen_pending = owed;
		if (!owed)
		{
			// healed some other way, or switched off mid-run
			subject.regenerating = false;
			return;
		}
		if (regen_clock_restarts(false, subject.target_id != 0))
		{
			restart_regen_clock(subject, now);
			return;
		}
		if (now < subject.regen_ready_time)
		{
			return;
		}
		if (!subject.regenerating)
		{
			subject.regenerating = true;
			subject.regen_started_time = now;
			log::debug("regen: creature {} '{}' starts regenerating at hp {}/{} ({} a tick, every {} ms)",
			           subject.entity.id(), subject.internal_name, subject.current_hp, subject.max_hp,
			           regen_tick_amount(subject.max_hp, subject.regen_percent), subject.regen_tick_ms);
		}
		subject.current_hp =
			std::min(subject.max_hp, subject.current_hp + regen_tick_amount(subject.max_hp, subject.regen_percent));
		subject.regen_ready_time = now + static_cast<double>(subject.regen_tick_ms) / units::milliseconds_per_second;
		if (subject.current_hp >= subject.max_hp)
		{
			subject.regenerating = false;
			subject.regen_pending = false;
			log::debug("regen: creature {} '{}' is at full hp {} after {:.1f} s", subject.entity.id(),
			           subject.internal_name, subject.max_hp, now - subject.regen_started_time);
		}
	}

	int world_runtime::scaled_creature_health(int rolled, double health_factor)
	{
		return std::max(1, static_cast<int>(std::lround(static_cast<double>(rolled) * health_factor)));
	}

	double world_runtime::respawn_delay_seconds(int delay_ms, double respawn_rate_factor)
	{
		// a rate, so it divides: 2.0 refills a spawn in half the time
		return static_cast<double>(delay_ms) / units::milliseconds_per_second / respawn_rate_factor;
	}

	npc world_runtime::roll_creature(const creature_spawn_def& spawn, const creature_template& tmpl, int x,
	                                 int y)
	{
		namespace game = hb::shared::game;

		npc instance;
		instance.map_name = spawn.map_name;
		instance.map_id = map_id_of(instance.map_name);
		init_npc_from_template(instance, tmpl, spawn, m_combat.creature_min_sight_range_tiles);

		// rolled-once instance stats (the shared strong rng, replacing the original's iDice)
		// creatures.health_factor scales the roll for this spawn; a creature already alive keeps the HP it rolled
		instance.max_hp = scaled_creature_health(m_roll.range(tmpl.hp_min, tmpl.hp_max), m_creature_tuning.health_factor);
		instance.current_hp = instance.max_hp;
		instance.max_mp = m_roll.range(tmpl.mp_min, tmpl.mp_max);
		instance.current_mp = instance.max_mp;
		instance.defense = m_roll.range(tmpl.defense_min, tmpl.defense_max);

		// Home on the creature's OWN spawn tile, not the shared anchor, which collapsed a spawn into a jam.
		instance.spawn_x = x;
		instance.spawn_y = y;
		instance.entity.set_id(m_next_creature_guid++);
		instance.entity.set_tile(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
		// a fixed facing pins the look (an NPC at its post); otherwise a random one
		if (spawn.facing >= 0)
		{
			instance.entity.set_direction(static_cast<std::uint8_t>(spawn.facing));
		}
		else
		{
			instance.entity.set_direction(
				static_cast<std::uint8_t>(m_roll.range(0, static_cast<int>(game::direction_count) - 1)));
		}
		instance.entity.start_action(game::creature_action::stand);
		return instance;
	}

	npc* world_runtime::spawn_one(const creature_spawn_def& spawn, const hb::shared::game::map_data& map)
	{
		const creature_template* tmpl = m_creatures.template_of(pick_spawn_creature(spawn));
		if (tmpl == nullptr)
		{
			return nullptr;
		}
		const auto tile = pick_spawn_tile(spawn, map);
		if (!tile)
		{
			return nullptr; // nowhere passable in the spawn's rectangle/ring
		}
		npc instance = roll_creature(spawn, *tmpl, tile->x, tile->y);
		m_persistence.enqueue(
			single_statement_unit(unit_creature_respawn, take_creature_insert(instance, m_now_seconds)));
		return &add_npc(std::move(instance), m_now_seconds);
	}

	void world_runtime::respawn_creatures(double now)
	{
		// A timed cleanup on its own clock, whoever is awake. The head counts are kept as creatures spawn and die
		// (a corpse awaiting its reaping does not count toward the cap).
		for (const creature_spawn_def& spawn : m_creatures.spawns())
		{
			const auto found = m_alive_per_spawn.find(spawn.id);
			const int count = found != m_alive_per_spawn.end() ? found->second : 0;
			if (count >= spawn.spawn_limit)
			{
				m_spawn_respawn_time.erase(spawn.id); // at cap: no countdown
				continue;
			}
			const auto timer = m_spawn_respawn_time.find(spawn.id);
			if (timer == m_spawn_respawn_time.end())
			{
				// just noticed it is under its cap: start the (jittered) respawn countdown
				// the jitter and the rate factor are read here, as the countdown starts: a running one keeps its time
				const double delay = respawn_delay_seconds(
					m_roll.range(spawn.respawn_delay_ms, spawn.respawn_delay_ms + m_creature_tuning.respawn_jitter_ms),
					m_creature_tuning.respawn_rate_factor);
				m_spawn_respawn_time[spawn.id] = now + delay;
				continue;
			}
			if (now < timer->second)
			{
				continue; // still counting down
			}
			// the countdown elapsed: roll one fresh instance and stream it to nearby observers so it appears
			const hb::shared::game::map_data* map = m_maps.map_of(spawn.map_name);
			if (map != nullptr)
			{
				if (npc* fresh = spawn_one(spawn, *map))
				{
					// born inside a standing player's range: awake from the start
					if (m_tiles.any_within(fresh->map_id, fresh->entity.tile_x(), fresh->entity.tile_y(),
					                       m_npc_activation_radius_tiles, tile_index::occupant_kind::player))
					{
						wake_creature(*fresh, now);
					}
					for (client_session& observer : m_clients)
					{
						if (observer.entered)
						{
							stream_to(observer, fresh->entity.id(), fresh->map_name, fresh->entity,
							          fresh->internal_name, hb::shared::net::entity_kind::creature,
							          fresh->attack_delay_ms);
						}
					}
				}
			}
			// clear the timer; if still under cap, the next pass starts a fresh countdown (staggered respawns)
			m_spawn_respawn_time.erase(spawn.id);
		}
	}

	std::optional<hb::shared::game::tile_coord> world_runtime::pick_spawn_tile(
		const creature_spawn_def& spawn, const hb::shared::game::map_data& map)
	{
		// The spawn rectangle, (range_x, range_y) plus extent; an empty one is the anchor tile.
		const int origin_x = spawn.range_width > 0 ? spawn.range_x : spawn.point_x;
		const int origin_y = spawn.range_height > 0 ? spawn.range_y : spawn.point_y;
		const int width = spawn.range_width > 0 ? spawn.range_width : 1;
		const int height = spawn.range_height > 0 ? spawn.range_height : 1;

		const std::int64_t map_id = map_id_of(spawn.map_name);
		for (int attempt = 0; attempt < creature_spawn_tile_attempts; ++attempt)
		{
			const int x = origin_x + m_roll.range(0, width - 1);
			const int y = origin_y + m_roll.range(0, height - 1);
			if (map.is_passable(x, y) && !tile_occupied(map_id, x, y, 0))
			{
				return hb::shared::game::tile_coord{x, y};
			}
		}
		// The quick rolls missed - in a walled dungeon rectangle they often do - so roll among the usable tiles only.
		if (const std::optional<hb::shared::game::tile_coord> usable =
		        pick_usable_tile_in(map, map_id, origin_x, origin_y, width, height))
		{
			return usable;
		}
		// fall back to the anchor tile if it is usable
		if (map.is_passable(spawn.point_x, spawn.point_y) && !tile_occupied(map_id, spawn.point_x, spawn.point_y, 0))
		{
			return hb::shared::game::tile_coord{spawn.point_x, spawn.point_y};
		}
		// Rectangle and anchor blocked: search outward ring by ring (the wizard pinned to his desk stands in front).
		for (int radius = 1; radius <= npc_spawn_search_radius; ++radius)
		{
			for (int dy = -radius; dy <= radius; ++dy)
			{
				for (int dx = -radius; dx <= radius; ++dx)
				{
					const int ring = std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy);
					if (ring != radius)
					{
						continue; // only the outer ring at this radius (inner tiles were tried already)
					}
					const int x = spawn.point_x + dx;
					const int y = spawn.point_y + dy;
					if (map.is_passable(x, y) && !tile_occupied(map_id, x, y, 0))
					{
						return hb::shared::game::tile_coord{x, y};
					}
				}
			}
		}
		return std::nullopt;
	}

	std::optional<hb::shared::game::tile_coord> world_runtime::pick_usable_tile_in(
		const hb::shared::game::map_data& map, std::int64_t map_id, int origin_x, int origin_y, int width, int height)
	{
		const int left = std::max(0, origin_x);
		const int top = std::max(0, origin_y);
		const int right = std::min(map.width, origin_x + width);
		const int bottom = std::min(map.height, origin_y + height);
		const auto usable = [&map, map_id, this](int x, int y)
		{ return map.is_passable(x, y) && !tile_occupied(map_id, x, y, 0); };
		int count = 0;
		for (int y = top; y < bottom; ++y)
		{
			for (int x = left; x < right; ++x)
			{
				count += usable(x, y) ? 1 : 0;
			}
		}
		if (count == 0)
		{
			return std::nullopt;
		}
		int remaining = m_roll.range(0, count - 1);
		for (int y = top; y < bottom; ++y)
		{
			for (int x = left; x < right; ++x)
			{
				if (!usable(x, y))
				{
					continue;
				}
				if (remaining == 0)
				{
					return hb::shared::game::tile_coord{x, y};
				}
				--remaining;
			}
		}
		return std::nullopt; // unreachable: the tick changes nothing between the two passes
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
		                             {"guid", "spawn_id", "creature_id", "x", "y", "direction", "max_hp", "current_hp",
		                              "max_mp", "current_mp", "defense"},
		                             {"guid"}};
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
		        static_cast<std::int64_t>(instance.defense)};
	}

	write_op world_runtime::take_creature_insert(npc& instance, double now)
	{
		instance.saved = save_image_of(instance);
		instance.last_synced_seconds = now;
		return shaped_row(write_kind::insert, creature_row_shape(), creature_row(instance, instance.saved));
	}

	std::optional<write_op> world_runtime::take_creature_save(npc& instance, double now, bool force)
	{
		if (instance.dead || instance.is_summon())
		{
			return std::nullopt; // a corpse is about to be reaped (its row removed); a summon has no row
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
		unit.report = true;
		const auto examine = [&step, &unit, now, resave_all](npc& subject)
		{
			++step.examined;
			if (!subject.dead && !subject.is_summon() && save_image_of(subject) != subject.saved)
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
		++m_save_cycle.steps;
		if (step.examined == 0)
		{
			++m_save_cycle.skipped; // nothing on the map was awake since its last step: nothing was scanned
		}
		m_save_cycle.examined += step.examined;
		m_save_cycle.changed += step.changed;
		m_save_cycle.written += step.written;
		m_save_cycle.largest_unit = std::max(m_save_cycle.largest_unit, step.written);
		m_save_cycle.worst_step_seconds = std::max(m_save_cycle.worst_step_seconds, spent);
		if (step.examined != 0)
		{
			log::debug("world: creature save step - map {}: {} creature(s) examined, {} changed, {} row(s) queued in "
			           "{:.2f} ms",
			           *due, step.examined, step.changed, step.written, spent * units::milliseconds_per_second);
		}
		if (spent >= loop_hitch_warn_seconds)
		{
			log::warning("world: creature save step - map {} took {:.1f} ms on the tick for {} row(s) - HITCH", *due,
			             spent * units::milliseconds_per_second, step.written);
		}
		if (m_activity.cycle_wrapped())
		{
			log::info("world: creature save cycle - {} map step(s), {} skipped unscanned, {} creature(s) examined, {} "
			          "changed, {} row(s) queued (largest unit {}), worst step {:.2f} ms on the tick; {} woke, {} "
			          "slept with {} sleep save(s)",
			          m_save_cycle.steps, m_save_cycle.skipped, m_save_cycle.examined, m_save_cycle.changed,
			          m_save_cycle.written, m_save_cycle.largest_unit,
			          m_save_cycle.worst_step_seconds * units::milliseconds_per_second, m_save_cycle.woken,
			          m_save_cycle.slept, m_save_cycle.sleep_saves);
			m_save_cycle = creature_save_cycle{};
		}
	}

	std::int64_t world_runtime::map_id_of(std::string_view map_name) const
	{
		return m_maps.id_of(map_name).value_or(0);
	}

	npc& world_runtime::add_npc(npc instance, double now)
	{
		if (!instance.dead && !instance.is_summon())
		{
			++m_alive_per_spawn[instance.spawn_id];
		}
		m_npc_slots[instance.entity.id()] = m_npcs.size();
		m_npcs.push_back(std::move(instance));
		npc& placed = m_npcs.back();
		m_activity.enlist(placed, now);
		sync_tile(placed);
		return placed;
	}

	void world_runtime::remove_npc(std::uint32_t object_id)
	{
		const auto found = m_npc_slots.find(object_id);
		if (found == m_npc_slots.end())
		{
			return;
		}
		const std::size_t slot = found->second;
		m_tiles.sync(m_npcs[slot].tile_slot, false, tile_index::occupant{.id = object_id}, m_npcs[slot].map_id);
		m_activity.retire(m_npcs[slot]);
		m_npc_slots.erase(found);
		// The last creature takes the freed slot, so no other index moves.
		if (slot + 1 != m_npcs.size())
		{
			m_npcs[slot] = std::move(m_npcs.back());
			m_npc_slots[m_npcs[slot].entity.id()] = slot;
		}
		m_npcs.pop_back();
	}

	void world_runtime::wake_creature(npc& subject, double now)
	{
		if (m_activity.wake(subject, now))
		{
			++m_save_cycle.woken;
			// A crowd woken by one step must not all think on one tick: each first decision falls somewhere in
			// the next decision interval, out of sight in the margin beyond the view range.
			const double first_decision = now + m_roll.range_real(0.0, npc_decision_interval_seconds);
			subject.next_decision_time = first_decision;
			subject.next_step_time = std::max(subject.next_step_time, first_decision);
			// The time asleep is not caught up: a creature woken wounded waits its regen_time first.
			restart_regen_clock(subject, now);
		}
	}

	void world_runtime::wake_creatures_near(const client_session& session, double now)
	{
		namespace game = hb::shared::game;
		// A corpse wakes nothing, as it keeps nothing awake (nearest_player).
		if (!session.entered || session.dead)
		{
			return;
		}
		for (const std::uint32_t id : m_activity.roster_of(session.map_id))
		{
			npc* subject = find_npc(id);
			if (subject == nullptr || subject->awake || subject->dead)
			{
				continue;
			}
			if (game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(), subject->entity.tile_x(),
			                             subject->entity.tile_y()) <= m_npc_activation_radius_tiles)
			{
				wake_creature(*subject, now);
			}
		}
	}

	void world_runtime::sleep_settled_creatures(double now)
	{
		write_unit unit;
		unit.label = std::string(unit_creature_sleep_save);
		std::string written_ids; // the first sleep_save_log_id_limit of them, for the batch's debug line
		for (const std::uint32_t id : m_sleep_ids)
		{
			npc* subject = find_npc(id);
			if (subject == nullptr ||
			    !creature_activity::may_sleep(*subject, now, m_creature_tuning.sleep_grace_seconds))
			{
				continue;
			}
			// The grace clock is refreshed at the decision cadence; the last word is asked here, exactly.
			if (timed_player_near(*subject, m_npc_activation_radius_tiles))
			{
				subject->last_player_near_seconds = now;
				continue;
			}
			// One save through the gate, then no simulation and no saves until it is woken.
			if (std::optional<write_op> row = take_creature_save(*subject, now, false))
			{
				if (unit.ops.size() < sleep_save_log_id_limit)
				{
					written_ids += std::format("{}{}", written_ids.empty() ? "" : ", ", id);
				}
				unit.ops.push_back(std::move(*row));
				++m_save_cycle.sleep_saves;
			}
			m_activity.put_to_sleep(*subject);
			++m_save_cycle.slept;
		}
		if (!unit.ops.empty())
		{
			const std::size_t unnamed =
				unit.ops.size() > sleep_save_log_id_limit ? unit.ops.size() - sleep_save_log_id_limit : 0;
			log::debug("world: creature sleep save - {} row(s) queued: creature(s) {}{}", unit.ops.size(), written_ids,
			           unnamed != 0 ? std::format(" and {} more", unnamed) : std::string());
			m_persistence.enqueue(std::move(unit));
		}
	}

	void world_runtime::bring_summons(const client_session& owner, double now)
	{
		namespace game = hb::shared::game;
		const game::map_data* map = m_maps.map_of(owner.map_name);
		if (owner.character_id == 0 || map == nullptr)
		{
			return;
		}
		for (const std::uint32_t id : m_activity.summons())
		{
			npc* summon = find_npc(id);
			if (summon == nullptr || !summon_left_behind(*summon, owner.character_id, owner.map_id))
			{
				continue;
			}
			int x = 0;
			int y = 0;
			if (!find_free_tile_near(owner.entity.tile_x(), owner.entity.tile_y(),
			                         m_combat.spells.summon_placement_radius_tiles,
			                         [this, map, &owner](int tile_x, int tile_y)
			                         { return map->is_passable(tile_x, tile_y) &&
			                                  !tile_occupied(owner.map_name, tile_x, tile_y, 0); },
			                         x, y))
			{
				log::debug("summon {} stays on '{}' - no free tile beside its summoner on '{}'", id,
				           summon->map_name, owner.map_name);
				continue;
			}
			log::debug("summon {} follows character {} from '{}' to '{}' ({},{})", id, owner.character_id,
			           summon->map_name, owner.map_name, x, y);
			move_summon_to_owner(m_activity, *summon, owner.map_id, owner.map_name, x, y, now);
			sync_tile(*summon);
			// Every observer is reconciled: gone from the map it left, appearing on this one.
			restream_subject(id);
		}
	}

	bool world_runtime::summon_left_behind(const npc& summon, std::int64_t owner_character_id,
	                                       std::int64_t owner_map_id)
	{
		// Character 0 owns nothing (live_summon_count's reading); a corpse stays where it fell.
		return owner_character_id != 0 && !summon.dead && summon.summoner_character_id == owner_character_id &&
		       summon.map_id != owner_map_id;
	}

	void world_runtime::move_summon_to_owner(creature_activity& activity, npc& summon, std::int64_t map_id,
	                                         const std::string& map_name, int x, int y, double now)
	{
		activity.change_map(summon, map_id);
		summon.map_name = map_name;
		summon.entity.set_tile(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
		summon.entity.start_rest();
		// It arrives at heel, with nothing carried over from the map it left.
		summon.spawn_x = x;
		summon.spawn_y = y;
		summon.step_from_x = x;
		summon.step_from_y = y;
		summon.moving_streamed = false;
		summon.target_id = 0;
		summon.leash_pulled = false;
		summon.post = npc::post_stand::none;
		summon.state = npc::ai_state::follow;
		summon.path.clear();
		summon.path_index = 0;
		summon.next_decision_time = now;
		summon.next_step_time = now + summon.step_pause;
	}

	void world_runtime::decide_npc(npc& subject, const hb::shared::game::map_data& map, double now)
	{
		namespace game = hb::shared::game;

		const game::tile_coord here{subject.entity.tile_x(), subject.entity.tile_y()};

		// The owner is re-resolved every decision (user, 2026-09-08). Costs nothing for non-summons.
		client_session* owner = present_owner_of(subject);
		const bool owner_present = owner != nullptr;

		// On its post again after standing off it (HB-0274).
		if (subject.post != npc::post_stand::none && here.x == subject.spawn_x && here.y == subject.spawn_y)
		{
			subject.post = npc::post_stand::none;
			log::debug("npc {} is back on its post {},{}", subject.entity.id(), here.x, here.y);
		}
		const int gap_to_owner =
			owner_present ? game::chebyshev_distance(here.x, here.y, owner->entity.tile_x(),
			                                         owner->entity.tile_y())
			              : 0;
		if (subject.is_summon() && !owner_present)
		{
			// Orphaned: an ordinary creature of the caster's faction, re-anchored where it stands (1999
			// ReleaseFollowMode, Game.cpp:21112). Reversible; one orphaned mid-chase finishes its fight first.
			if (subject.state == npc::ai_state::follow)
			{
				subject.spawn_x = here.x;
				subject.spawn_y = here.y;
				subject.state = npc::ai_state::wander;
				subject.path.clear();
				subject.path_index = 0;
				log::debug("summon {} lost its summoner (character {}) - wandering out its remaining lifetime",
				           subject.entity.id(), subject.summoner_character_id);
			}
		}
		else if (subject.is_summon() && subject.state == npc::ai_state::wander)
		{
			// Re-adopted: the owner is back and the summon has not expired, so it heels again.
			subject.state = npc::ai_state::follow;
			subject.path.clear();
			subject.path_index = 0;
		}

		// Resolve the target (player or creature) to position and map; the logic below needs only where it is.
		int target_x = 0;
		int target_y = 0;
		bool target_valid = false;
		// Can we still see the target? Resolved beside the position, since concealment is about the entity.
		bool target_concealed = false;
		std::int64_t target_map_id = 0;
		if (subject.target_id != 0)
		{
			const game::combatant_identity viewer = game::identity_of_creature(subject.entity);
			if (client_session* target_player = find_session(subject.target_id);
			    target_player != nullptr && !target_player->dead)
			{
				// a dead player resolves invalid, so the chase-drop sends the creature back to wander
				target_valid = true;
				target_map_id = target_player->map_id;
				target_x = target_player->entity.tile_x();
				target_y = target_player->entity.tile_y();
				// A player under arrival grace is dropped through the concealment exit: still there, not ours.
				target_concealed = arrival_protected(*target_player, now) ||
				                   concealed_from_viewer(viewer, subject.entity.id(), target_player->entity.id(),
				                                         game::identity_of_player(target_player->entity));
			}
			else if (npc* target_creature = find_npc(subject.target_id);
			         target_creature != nullptr && !target_creature->dead)
			{
				target_valid = true;
				target_map_id = target_creature->map_id;
				target_x = target_creature->entity.tile_x();
				target_y = target_creature->entity.tile_y();
				// A concealed creature is asked the same question as a concealed player (none are seeded yet).
				target_concealed = concealed_from_viewer(viewer, subject.entity.id(),
				                                         target_creature->entity.id(),
				                                         game::identity_of_creature(target_creature->entity));
			}
		}

		// The leash: the creature's own travel from the point of contact - where it stood as it took the target
		// (HB-0272, HB-0273) - or, for a pet, the pet and its target from the summoner.
		const chase_leash chase = leash_of(subject, owner);
		const bool leashed_to_owner = chase.to_owner;
		const int leash = chase.tiles;
		const game::tile_coord chase_anchor = chase.anchor;

		// While chasing, drop a target that is gone or concealed from us, and break off when we strayed too far.
		if (subject.state == npc::ai_state::chase)
		{
			const bool target_ok = target_valid && target_map_id == subject.map_id;
			const leash_verdict leashed = judge_leash(chase_anchor, leash, here, {target_x, target_y}, chase.measure);
			// The give-up (user, 2026-10-01, HB-0278): the terrain offers no path, and no nearer and no strike
			// attempted for the whole window. A pet leashed to its owner is not asked.
			if (target_ok)
			{
				judge_chase_progress(subject, game::chebyshev_distance(here.x, here.y, target_x, target_y),
				                     gates_of(subject.statuses).blocks_move, now);
			}
			const bool stalled =
				!leashed_to_owner && chase_stalled(subject, now, m_combat.creature_chase_give_up_seconds);
			// Invisibility breaks a chase (spells.md 4.67): a fifth drop reason through the same exit, asked via
			// concealed_from_viewer, so pursuit and acquisition always agree.
			const chase_drop_reason drop =
				resolve_chase_drop(target_ok, target_concealed, leashed.target_beyond, leashed.we_strayed, stalled);
			if (drop != chase_drop_reason::keep)
			{
				// A leash pull (user, 2026-10-01): dropped by the leash or by a give-up outside its wander range,
				// it ignores every target until it is back. A pet heels instead.
				subject.leash_pulled = drop_pulls_leash(drop, subject, leashed_to_owner);
				const bool gave_up = drop == chase_drop_reason::gave_up;
				std::string ignore_note;
				if (gave_up)
				{
					// It does not take that one target again for a while; pulled, only until it is home (user,
					// 2026-10-01).
					++m_report_ai.chase_give_ups;
					subject.ignored_target_id = subject.target_id;
					subject.ignored_target_until = now + m_combat.creature_give_up_ignore_seconds;
					subject.ignore_ends_at_home = subject.leash_pulled;
					ignore_note = subject.ignore_ends_at_home
					                  ? std::format(" - not taking that target again until home or {:.0f} s",
					                                m_combat.creature_give_up_ignore_seconds)
					                  : std::format(" - not taking that target again for {:.0f} s",
					                                m_combat.creature_give_up_ignore_seconds);
				}
				// The evidence line for every drop: most of them show nothing on screen to explain it.
				log::debug("npc {} dropped target {}: {} (at {},{} anchor {},{} leash {}){}{}", subject.entity.id(),
				           subject.target_id, chase_drop_reason_name(drop), here.x, here.y, chase_anchor.x,
				           chase_anchor.y, leash,
				           subject.leash_pulled ? " - ignoring targets until back in its wander range" : "",
				           ignore_note);
				subject.target_id = 0;
				// A pet heels; anything else wanders on from where it stands and may acquire again below.
				subject.state = leashed_to_owner ? npc::ai_state::follow : npc::ai_state::wander;
				subject.path.clear();
				subject.path_index = 0;
				subject.chase_planned = false;
				target_valid = false;
			}
		}

		// Home, wherever that happens: the target it gave up on from outside is fair game again.
		end_ignore_at_home(subject);

		// The leash pull ends where it is back in its wander range (or at heel again).
		if (subject.leash_pulled && (leashed_to_owner || leash_return_done(subject)))
		{
			subject.leash_pulled = false;
			subject.evade_logged_ids.clear();
			log::debug("npc {} back in its wander range at {},{} - taking targets again", subject.entity.id(), here.x,
			           here.y);
		}

		// Acquire the nearest player or creature in aggro range that passes every filter (HB-0267): hostile,
		// seen, past its arrival grace, not its summoner and inside the leash test above. A player wins a tie
		// with a creature. Passive creatures never start a chase; a heeling summon acquires on the same terms.
		if ((subject.state == npc::ai_state::wander || subject.state == npc::ai_state::follow) &&
		    subject.is_aggressive && may_acquire(subject))
		{
			const prey_terms terms = prey_terms_of(subject, owner, now);
			client_session* prey = timed_nearest_prey_player(subject, subject.aggro_radius, terms);
			// A creature is taken only when it stands nearer than that player.
			const int creature_radius =
				prey != nullptr ? game::chebyshev_distance(prey->entity.tile_x(), prey->entity.tile_y(), here.x,
				                                           here.y) - 1
				                : subject.aggro_radius;
			npc* prey_npc = timed_nearest_prey_creature(subject, creature_radius, terms);
			if (prey_npc != nullptr)
			{
				target_x = prey_npc->entity.tile_x();
				target_y = prey_npc->entity.tile_y();
				// hunted from out of every player's range: the prey wakes to fight or flee
				wake_creature(*prey_npc, now);
				take_target(subject, prey_npc->entity.id());
			}
			else if (prey != nullptr)
			{
				target_x = prey->entity.tile_x();
				target_y = prey->entity.tile_y();
				take_target(subject, prey->entity.id());
			}
			if (subject.target_id != 0)
			{
				target_valid = true;
				log::debug("npc {} acquired target {} at {},{}", subject.entity.id(), subject.target_id, here.x,
				           here.y);
			}
		}

		// (re)plan the path for the current state
		if (subject.state == npc::ai_state::chase && target_valid)
		{
			const int range = game::chebyshev_distance(here.x, here.y, target_x, target_y);
			if (range <= subject.attack_radius)
			{
				// within hitting distance: hold position instead of pressing onto the target's tile
				subject.path.clear();
				subject.path_index = 0;
				subject.chase_planned = false;
			}
			else if (chase_replan_due(subject, here, {target_x, target_y}))
			{
				// Not every decision: the path in hand is walked until the target moves, it runs out or a step
				// is blocked (HB-0266). The drop checks and the acquisition above still ran.
				subject.path = timed_find_path(subject.map_id, map, here, {target_x, target_y});
				subject.chase_path_reaches = path_reaches(subject.path, {target_x, target_y});
				subject.path_index = 0;
				subject.chase_planned = true;
				subject.chase_planned_target_id = subject.target_id;
				subject.chase_planned_target = {target_x, target_y};
				subject.chase_planned_from = here;
			}
		}
		else if (subject.state == npc::ai_state::follow)
		{
			// The heel (user: "at least 2 tiles"): the shared mover and A*, planned to the owner's tile with the
			// last follow_distance steps trimmed.
			const follow_intent intent = summon_follow_intent(owner_present, gap_to_owner,
			                                                  m_combat.spells.summon_follow_distance_tiles);
			if (intent == follow_intent::close)
			{
				subject.path =
					timed_find_path(subject.map_id, map, here, {owner->entity.tile_x(), owner->entity.tile_y()});
				subject.path.resize(follow_path_keep(subject.path.size(),
				                                     m_combat.spells.summon_follow_distance_tiles));
				subject.path_index = 0;
			}
			else
			{
				// At heel (orphans are already wandering): stand, with no wander roll.
				subject.path.clear();
				subject.path_index = 0;
			}
		}
		// The wander choice is paced by the creature's own delay in tick_npcs (plan_wander_path): a wanderer's
		// path is left alone here, and is replaced only by an acquisition above.
	}

	world_runtime::client_session* world_runtime::timed_nearest_prey_player(const npc& subject, int radius,
	                                                                        const prey_terms& terms)
	{
		const double started = monotonic_seconds();
		client_session* found = nearest_prey_player(subject, radius, terms);
		++m_report_ai.search_calls;
		m_report_ai.search_seconds += monotonic_seconds() - started;
		return found;
	}

	bool world_runtime::timed_player_near(const npc& subject, int radius)
	{
		const double started = monotonic_seconds();
		const bool in_range = m_tiles.any_within(subject.map_id, subject.entity.tile_x(), subject.entity.tile_y(),
		                                         radius, tile_index::occupant_kind::player);
		++m_report_ai.search_calls;
		m_report_ai.search_seconds += monotonic_seconds() - started;
		return in_range;
	}

	npc* world_runtime::timed_nearest_prey_creature(const npc& subject, int radius, const prey_terms& terms)
	{
		const double started = monotonic_seconds();
		npc* found = nearest_prey_creature(subject, radius, terms);
		++m_report_ai.search_calls;
		m_report_ai.search_seconds += monotonic_seconds() - started;
		return found;
	}

	std::vector<hb::shared::game::tile_coord> world_runtime::timed_find_path(
		std::int64_t map_id, const hb::shared::game::map_data& map, hb::shared::game::tile_coord from,
		hb::shared::game::tile_coord to)
	{
		namespace game = hb::shared::game;
		const map_passability passable(map);
		// A goal no path can reach still gets a search - the creature walks as near as it can - on a budget
		// that finds that nearest tile without burning the full one.
		const game::region_map* regions = regions_of(map_id);
		const bool unreachable = regions != nullptr && regions->unreachable(from, to);
		game::path_options options;
		if (unreachable)
		{
			options.max_expanded_nodes = unreachable_goal_node_budget;
			++m_report_ai.path_unreachable;
		}
		game::path_search_cost cost;
		const double started = monotonic_seconds();
		m_path_scratch.prepare(map.width, map.height);
		std::vector<game::tile_coord> path = game::find_path(passable, from, to, m_path_scratch, options, &cost);
		const double spent = monotonic_seconds() - started;
		++m_report_ai.path_calls;
		m_report_ai.path_seconds += spent;
		m_report_ai.path_max_seconds = std::max(m_report_ai.path_max_seconds, spent);
		const auto expanded = static_cast<std::size_t>(cost.expanded_nodes);
		m_report_ai.path_nodes += expanded;
		m_report_ai.path_max_nodes = std::max(m_report_ai.path_max_nodes, expanded);
		if (cost.budget_spent && !unreachable)
		{
			++m_report_ai.path_budget_hits;
		}
		return path;
	}

	const hb::shared::game::region_map* world_runtime::regions_of(std::int64_t map_id) const
	{
		const auto found = m_regions_by_id.find(map_id);
		return found != m_regions_by_id.end() ? &found->second : nullptr;
	}

	bool world_runtime::timed_tile_occupied(std::int64_t map_id, int x, int y, std::uint32_t exclude_id)
	{
		const double started = monotonic_seconds();
		const bool occupied = tile_occupied(map_id, x, y, exclude_id);
		++m_report_ai.occupancy_calls;
		m_report_ai.occupancy_seconds += monotonic_seconds() - started;
		return occupied;
	}

	void world_runtime::plan_wander_path(npc& subject, const hb::shared::game::map_data& map)
	{
		namespace game = hb::shared::game;
		const game::tile_coord here{subject.entity.tile_x(), subject.entity.tile_y()};

		// A random reachable tile within wander_radius of the spawn point, via the shared m_roll. After a chase
		// its next goal lies inside its own patch again, which is the only thing that brings it back (HB-0265).
		// A posted creature never comes here: return_to_post.
		game::tile_coord goal{subject.spawn_x, subject.spawn_y};
		const game::region_map* regions = regions_of(subject.map_id);
		for (int attempt = 0; attempt < npc_wander_goal_attempts; ++attempt)
		{
			const int gx = subject.spawn_x + m_roll.range(-subject.wander_radius, subject.wander_radius);
			const int gy = subject.spawn_y + m_roll.range(-subject.wander_radius, subject.wander_radius);
			// A tile it cannot walk to (the far bank, a walled yard) is passed over like a blocked one.
			const bool cut_off = regions != nullptr && regions->unreachable(here, {gx, gy});
			// avoid aiming at a tile another entity already holds, so neighbours do not converge on one spot
			if (map.is_passable(gx, gy) && !cut_off &&
			    !timed_tile_occupied(subject.map_id, gx, gy, subject.entity.id()))
			{
				goal = {gx, gy};
				break;
			}
		}
		subject.path = timed_find_path(subject.map_id, map, here, goal);
		subject.path_index = 0;
	}

	std::optional<hb::shared::game::tile_coord> world_runtime::free_tile_beside_post(
		const npc& subject, const hb::shared::game::map_data& map)
	{
		namespace game = hb::shared::game;
		const game::tile_coord here{subject.entity.tile_x(), subject.entity.tile_y()};
		const game::region_map* regions = regions_of(subject.map_id);
		std::optional<game::tile_coord> best;
		int best_distance = 0;
		// The eight tiles around the post, in compass order: the first of the nearest wins.
		for (int index = 0; index < static_cast<int>(game::direction_count); ++index)
		{
			const game::tile_delta step = game::direction_delta(static_cast<game::direction>(index));
			const game::tile_coord beside{subject.spawn_x + step.dx, subject.spawn_y + step.dy};
			const bool cut_off = regions != nullptr && regions->unreachable(here, beside);
			if (!map.is_passable(beside.x, beside.y) || cut_off ||
			    timed_tile_occupied(subject.map_id, beside.x, beside.y, subject.entity.id()))
			{
				continue;
			}
			const int distance = game::chebyshev_distance(here.x, here.y, beside.x, beside.y);
			if (!best.has_value() || distance < best_distance)
			{
				best = beside;
				best_distance = distance;
			}
		}
		return best;
	}

	void world_runtime::settle_beside_post(npc& subject, double now)
	{
		if (subject.post != npc::post_stand::beside)
		{
			log::debug("npc {} settles at {},{} beside its occupied post {},{} - trying the post again every {:.0f} s",
			           subject.entity.id(), subject.entity.tile_x(), subject.entity.tile_y(), subject.spawn_x,
			           subject.spawn_y, m_combat.creature_post_retry_seconds);
		}
		subject.post = npc::post_stand::beside;
		subject.next_post_retry_time = now + m_combat.creature_post_retry_seconds;
		subject.path.clear();
		subject.path_index = 0;
	}

	void world_runtime::return_to_post(npc& subject, const hb::shared::game::map_data& map, double now)
	{
		namespace game = hb::shared::game;
		const game::tile_coord here{subject.entity.tile_x(), subject.entity.tile_y()};
		const game::tile_coord post{subject.spawn_x, subject.spawn_y};

		if (subject.post == npc::post_stand::approaching)
		{
			// The walk toward its held post is over, finished or blocked: here is where it stands.
			settle_beside_post(subject, now);
			return;
		}
		if (subject.post == npc::post_stand::beside && now < subject.next_post_retry_time)
		{
			return; // between tries it stands, and searches for nothing
		}
		if (!timed_tile_occupied(subject.map_id, post.x, post.y, subject.entity.id()))
		{
			// Free: its one goal, as ever. Standing beside it, a walk that fails waits for the next try.
			subject.next_post_retry_time = now + m_combat.creature_post_retry_seconds;
			subject.path = timed_find_path(subject.map_id, map, here, post);
			subject.path_index = 0;
			return;
		}
		// Held by another body (user, 2026-10-01): stand beside it.
		const bool adjacent = game::chebyshev_distance(here.x, here.y, post.x, post.y) <= beside_post_tiles;
		const std::optional<game::tile_coord> beside =
			adjacent ? std::optional<game::tile_coord>{} : free_tile_beside_post(subject, map);
		if (adjacent || (subject.post == npc::post_stand::beside && !beside.has_value()))
		{
			settle_beside_post(subject, now);
			return;
		}
		// To the free tile beside it; with none free, toward the post itself, short of its last step.
		subject.path = timed_find_path(subject.map_id, map, here, beside.value_or(post));
		subject.path_index = 0;
		if (!beside.has_value() && !subject.path.empty() && subject.path.back() == post)
		{
			subject.path.pop_back();
		}
		subject.post = npc::post_stand::approaching;
		if (subject.path.empty())
		{
			settle_beside_post(subject, now);
		}
	}

	void world_runtime::advance_entities(double step_seconds)
	{
		namespace game = hb::shared::game;

		// The server's half of entity.h's timing contract, so action_finished() is true here too.
		if (step_seconds <= 0.0)
		{
			return; // a zero or backwards delta (first tick, clock seeded) advances nothing
		}
		for (client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue; // a half-connected socket has no body in the world yet
			}
			session.entity.advance(step_seconds);
			// A revive inside the dying fall (640 ms) is refused by can_start, so stand them up the frame it ends.
			if (!session.dead &&
			    session.entity.action() == static_cast<std::uint8_t>(game::entity_action::dying) &&
			    session.entity.action_finished())
			{
				session.entity.start_rest();
			}
		}
		// creatures carry the same dying lock (creature.h); a sleeping one stands still, so its clock can wait
		for (const std::vector<std::uint32_t>* ids : {&m_activity.awake(), &m_activity.corpses()})
		{
			for (const std::uint32_t id : *ids)
			{
				if (npc* subject = find_npc(id))
				{
					subject->entity.advance(step_seconds);
				}
			}
		}
	}

	void world_runtime::tick_npcs(double now)
	{
		namespace game = hb::shared::game;
		// Only the awake simulate (creature_activity): a snapshot, since a kill or a wake mid-sweep edits the list.
		m_tick_ids.assign(m_activity.awake().begin(), m_activity.awake().end());
		m_sleep_ids.clear();
		for (const std::uint32_t tick_id : m_tick_ids)
		{
			npc* listed = find_npc(tick_id);
			// a corpse neither thinks, moves nor strikes; reap_dead_creatures retires it
			if (listed == nullptr || listed->dead)
			{
				continue;
			}
			npc& subject = *listed;
			const auto map_found = m_map_data_by_id.find(subject.map_id);
			if (map_found == m_map_data_by_id.end() || map_found->second == nullptr)
			{
				continue;
			}
			const game::map_data* map = map_found->second;

			if (now >= subject.next_decision_time)
			{
				// The grace clock, at the decision cadence: half a second is nothing against the grace.
				if (timed_player_near(subject, m_npc_activation_radius_tiles))
				{
					subject.last_player_near_seconds = now;
				}
				decide_npc(subject, *map, now);
				subject.next_decision_time = now + npc_decision_interval_seconds;
			}

			// Staggered: no strike or step while the flinch plays; the cadence resumes after it without a burst.
			const bool flinching = now < subject.flinch_until;
			if (flinching)
			{
				subject.next_step_time = std::max(subject.next_step_time, subject.flinch_until);
			}

			// Statuses: blocks_move / blocks_attack gate, and `pace` stretches every cadence (the 1999 freeze's
			// +50% action time, on the schedule rather than the animation).
			const status_gates npc_gates = gates_of(subject.statuses);
			const double pace = npc_gates.speed_scale;

			// Melee on its own attack cadence, separate from stepping, against a target within attack_radius.
			if (!flinching && !npc_gates.blocks_attack && subject.state == npc::ai_state::chase &&
			    subject.target_id != 0 && now >= subject.next_attack_time)
			{
				// the attacker must be fully on its tile (not mid-glide) before it may strike
				const bool creature_settled = now >= subject.next_step_time - subject.step_pause;
				const auto in_reach = [&](int tx, int ty)
				{
					return game::chebyshev_distance(subject.entity.tile_x(), subject.entity.tile_y(), tx, ty) <=
					       subject.attack_radius;
				};
				if (client_session* victim = find_session(subject.target_id))
				{
					// a player target must be settled on its tile, and a dead one is no longer struck
					if (!victim->dead && victim->map_id == subject.map_id && creature_settled &&
					    now >= victim->settled_at_seconds &&
					    in_reach(victim->entity.tile_x(), victim->entity.tile_y()))
					{
						creature_attack(subject, *victim, now);
					}
				}
				else if (npc* victim_npc = find_npc(subject.target_id);
				         victim_npc != nullptr && !victim_npc->dead)
				{
					// a CREATURE target's "settled" is its own glide-end (next_step_time - step_pause)
					const bool victim_settled = now >= victim_npc->next_step_time - victim_npc->step_pause;
					if (victim_npc->map_id == subject.map_id && creature_settled && victim_settled &&
					    in_reach(victim_npc->entity.tile_x(), victim_npc->entity.tile_y()))
					{
						creature_attack_creature(subject, *victim_npc, now);
					}
				}
			}

			// The glide has ended and it rests on the tile: tell observers once so the remote leaves its walk.
			if (subject.moving_streamed && now >= subject.next_step_time - subject.step_pause)
			{
				broadcast_npc_stopped(subject);
				subject.moving_streamed = false;
			}

			// An action fires only at the creature's own cadence: a step glides and rests, a stay rests.
			if (now >= subject.next_step_time)
			{
				if (npc_gates.blocks_move)
				{
					// rooted: no step or re-plan, and the schedule is pushed a beat out so it does not spin
					subject.next_step_time = now + subject.step_pause * pace;
				}
				else if (subject.path_index < subject.path.size())
				{
					const game::tile_coord next = subject.path[subject.path_index];
					if (!map->is_passable(next.x, next.y) ||
					    timed_tile_occupied(subject.map_id, next.x, next.y, subject.entity.id()))
					{
						// Blocked: drop the plan, re-decide, and rest a beat so a blocked creature does not spin.
						subject.path.clear();
						subject.path_index = 0;
						subject.chase_planned = false;
						subject.next_decision_time = now;
						subject.next_step_time = now + subject.step_pause * pace;
					}
					else
					{
						const game::direction dir = game::direction_from_delta(
							next.x - subject.entity.tile_x(), next.y - subject.entity.tile_y());
						// The tile vacated and when the glide began: the straddle's other half (spells.md 4.4b).
						subject.step_from_x = subject.entity.tile_x();
						subject.step_from_y = subject.entity.tile_y();
						subject.step_started_seconds = now;
						subject.entity.start_move(dir, false);
						sync_tile(subject);
						++subject.path_index;
						if (subject.state == npc::ai_state::chase)
						{
							// A step of its chase is progress, counted where the glide ends (HB-0278).
							subject.chase_progress_time = now + subject.step_interval;
						}
						// Next step after the glide and the rest; only the rest is slowed (the client owns the glide).
						subject.next_step_time = now + subject.step_interval + subject.step_pause * pace;
						broadcast_npc_move(subject);
						subject.moving_streamed = true;
					}
				}
				else if (subject.state == npc::ai_state::wander && subject.wander_radius <= 0 &&
				         (subject.entity.tile_x() != subject.spawn_x || subject.entity.tile_y() != subject.spawn_y))
				{
					// A posted creature off its post has one goal, the post, and sets off at once: guards alone
					// keep the walk back (user, 2026-10-01). Held by another body, it stands beside it (HB-0274).
					return_to_post(subject, *map, now);
					subject.next_step_time = subject.path_index < subject.path.size()
					                             ? now
					                             : now + subject.step_pause * pace;
				}
				else if (subject.state == npc::ai_state::wander && subject.wander_radius > 0)
				{
					// Path finished: roll to stay one more delay or wander on; either way one delay out.
					if (m_roll.chance(m_creature_tuning.wander_stay_chance))
					{
						subject.next_step_time = now + subject.step_pause * pace;
					}
					else
					{
						plan_wander_path(subject, *map);
						// a found path steps next tick; an empty one (nowhere reachable) rests then re-rolls
						subject.next_step_time = subject.path_index < subject.path.size()
						                             ? now
						                             : now + subject.step_pause * pace;
					}
				}
				else
				{
					// Adjacent, blocked, at heel, or standing on its post: rest a beat; decide_npc re-plans.
					subject.next_step_time = now + subject.step_pause * pace;
				}
			}

			step_creature_regen(subject, now);

			// It finished what it was doing and nobody has been near for the grace: a candidate for sleep.
			if (creature_activity::may_sleep(subject, now, m_creature_tuning.sleep_grace_seconds))
			{
				m_sleep_ids.push_back(tick_id);
			}
		}
		sleep_settled_creatures(now);
	}

	double world_runtime::ramp_fraction(int value, int floor_value, int cap_value)
	{
		// Normalize onto 0..1 between a floor and a cap; the span floors at 1 so a degenerate config is a step.
		const double span = static_cast<double>(std::max(1, cap_value - floor_value));
		return std::clamp((value - floor_value) / span, 0.0, 1.0);
	}

	double world_runtime::stat_ramp(int stat) const
	{
		// A stat onto 0..1 from the base floor to the per-stat cap (STR melee scaling and regen).
		return ramp_fraction(stat, hb::shared::net::character_stat_base, m_combat.stat_cap_per);
	}

	double world_runtime::regen_weight_fraction(const regen_weights& weights, const stat_block& stats,
	                                            int stat_cap_per, int max_level)
	{
		// Level ramps 1..max_level, not across the stat range, which would leave level's share nearly unused.
		double fraction = 0.0;
		for (const auto& [term, share] : weights.terms)
		{
			const std::optional<int> value = stat_term_value(term, stats);
			if (!value.has_value())
			{
				continue; // unrecognized (parse already warned); contributes nothing
			}
			// level is the one term that ramps between its own ends (see above)
			const bool is_level = term == "level";
			fraction += share * ramp_fraction(*value, is_level ? regen_level_floor : regen_stat_floor,
			                                  is_level ? max_level : stat_cap_per);
		}
		// The shares should sum to 1.0 (parse warns); clamped anyway, since an unguarded cap is not a cap.
		return std::clamp(fraction, 0.0, 1.0);
	}

	bool world_runtime::regen_pool(double now, int& current, int max, const regen_config& cfg, double& last,
	                               double& next, const stat_block& stats)
	{
		if (cfg.interval_max_ms <= 0)
		{
			return false;
		}
		// The weighted 0..1 ramps of the stats the pool's config names; which stats is entirely data.
		const double amount_frac =
			regen_weight_fraction(cfg.amount, stats, m_combat.stat_cap_per, m_leveling.max_level);
		const double interval_frac =
			regen_weight_fraction(cfg.interval, stats, m_combat.stat_cap_per, m_leveling.max_level);
		// Roll a base wait in [interval_min, interval_max], then shorten it by the interval weights.
		const auto roll_interval = [&]() -> double
		{
			const double cut = std::min(regen_interval_cut_limit, cfg.interval_cut_max * interval_frac);
			const double base_ms = static_cast<double>(m_roll.range(cfg.interval_min_ms, cfg.interval_max_ms));
			return std::max(regen_interval_floor_seconds, base_ms * (1.0 - cut) / units::milliseconds_per_second);
		};
		if (last == 0.0) // seed on the first visit so a fresh enter waits a full interval before its first tick
		{
			last = now;
			next = roll_interval();
			return false;
		}
		if (now - last < next)
		{
			return false;
		}
		last = now;
		next = roll_interval();
		if (current >= max)
		{
			// Already full. An empty pool (0) still regenerates; HP's only-when-alive rule is at regen_players.
			return false;
		}
		const int base_amount = m_roll.range(cfg.amount_min, cfg.amount_max);
		const int amount =
			std::max(1, static_cast<int>(std::lround(base_amount * (1.0 + cfg.amount_bonus_max * amount_frac))));
		current = std::min(max, current + amount);
		return true;
	}

	void world_runtime::regen_players(double now)
	{
		// SP regen pauses briefly after a running step; the window is config-driven
		const double run_regen_pause_seconds = m_combat.run_regen_pause_seconds;
		for (client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue;
			}
			const stat_block& s = session.stats;
			// Which stats drive each pool is config (combat.regen.<pool>). HP streams via entity_hp and skips the
			// dead; restored_any records whether any pool gained this tick, for the hunger cost.
			bool restored_any = false;
			if (!session.dead &&
			    regen_pool(now, session.current_hp, session.max_hp, m_combat.regen_hp, session.last_hp_regen_seconds,
			               session.next_hp_regen_seconds, s))
			{
				broadcast_entity_hp(session);
				restored_any = true;
			}
			// MP and SP stream via vitals_update; SP only while not running; both refill from 0.
			bool vitals_changed = regen_pool(now, session.current_mp, session.max_mp, m_combat.regen_mp,
			                                 session.last_mp_regen_seconds, session.next_mp_regen_seconds, s);
			if (now - session.last_run_seconds >= run_regen_pause_seconds)
			{
				vitals_changed |= regen_pool(now, session.current_sp, session.max_sp, m_combat.regen_sp,
				                             session.last_sp_regen_seconds, session.next_sp_regen_seconds, s);
			}
			restored_any |= vitals_changed;
			// Recovery costs hunger: regen_hunger_percent of max, once per tick that restored anything, never
			// below 0.
			if (restored_any && session.hunger > 0)
			{
				const int regen_hunger_cost =
					static_cast<int>(session.max_hunger * m_combat.regen_hunger_percent / hunger_percent_divisor);
				if (regen_hunger_cost > 0)
				{
					session.hunger = std::max(0, session.hunger - regen_hunger_cost);
					vitals_changed = true; // hunger dropped -> stream it, even if only HP regenerated this tick
				}
			}
			if (vitals_changed)
			{
				send_player_vitals(session);
			}
		}
	}

	void world_runtime::log_sim_report()
	{
#ifdef DEF_CLAUDE_TESTING
		// Once a report, on the live world: a tile-change site that forgot to sync the index shows up here.
		if (!tiles_match_scan())
		{
			log::error("world: the tile index disagrees with a full scan of the players and creatures");
		}
#endif
		const double mean_seconds =
			m_report_sim_ticks != 0 ? m_report_sim_total_seconds / static_cast<double>(m_report_sim_ticks) : 0.0;
		std::size_t players = 0;
		for (const client_session& session : m_clients)
		{
			if (session.entered)
			{
				++players;
			}
		}
		// Where the awake creatures are: one lookup per awake creature, once a report.
		std::unordered_map<std::int64_t, std::size_t> awake_per_map;
		for (const std::uint32_t id : m_activity.awake())
		{
			if (const npc* subject = find_npc(id))
			{
				++awake_per_map[subject->map_id];
			}
		}
		std::int64_t busiest_map_id = 0;
		std::size_t busiest_awake = 0;
		for (const auto& [map_id, awake] : awake_per_map)
		{
			// the lower id wins a tie, so the line does not flicker between equals
			if (awake > busiest_awake || (awake == busiest_awake && map_id < busiest_map_id))
			{
				busiest_map_id = map_id;
				busiest_awake = awake;
			}
		}
		// The awake figures are this instant's; the peak is the most on any tick the line covers (HB-0258).
		// The creature AI's parts are totals over the window, in ms, each with its call count (HB-0265).
		log::info("world: sim report - {} tick(s), mean {:.3f} ms, max {:.3f} ms; {} of {} creature(s) awake now "
		          "(peak {} since the last report) on {} map(s), busiest map {} with {}; {} player(s); creature ai: "
		          "target search {} call(s) {:.3f} ms, path search {} call(s) {:.3f} ms (max {:.3f} ms; {} node(s) "
		          "expanded, most {}, {} at the node budget, {} toward an unreachable goal), occupancy {} call(s) "
		          "{:.3f} ms, {} chase give-up(s)",
		          m_report_sim_ticks, mean_seconds * units::milliseconds_per_second,
		          m_report_sim_max_seconds * units::milliseconds_per_second, m_activity.awake().size(), m_npcs.size(),
		          m_report_awake_peak, awake_per_map.size(), busiest_map_id, busiest_awake, players,
		          m_report_ai.search_calls, m_report_ai.search_seconds * units::milliseconds_per_second,
		          m_report_ai.path_calls, m_report_ai.path_seconds * units::milliseconds_per_second,
		          m_report_ai.path_max_seconds * units::milliseconds_per_second, m_report_ai.path_nodes,
		          m_report_ai.path_max_nodes, m_report_ai.path_budget_hits, m_report_ai.path_unreachable,
		          m_report_ai.occupancy_calls, m_report_ai.occupancy_seconds * units::milliseconds_per_second,
		          m_report_ai.chase_give_ups);
		m_report_ai = creature_ai_cost{};
		m_report_awake_peak = 0;
		m_report_sim_ticks = 0;
		m_report_sim_total_seconds = 0.0;
		m_report_sim_max_seconds = 0.0;
	}

	int world_runtime::run(hb::shared::db::database& player, hb::shared::db::database& gamedata, double run_seconds)
	{
		// Before a socket opens: every mint and sale from here on numbers its own row (db_off_tick P3).
		if (!seed_row_id_sequences(player, gamedata))
		{
			return 1;
		}
		seed_held_maxima(player);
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

		// Build the creature population from hb_world spawns, resuming persisted instances (the NPC gap noted
		// by the user on 2026-06-14 is closed).
		spawn_npcs(gamedata);

		// resume persisted ground items; not regenerable from hb_world, so a wiped gamedata starts clean
		load_ground_items(gamedata);

		// The boot reads end here: from the loop on, every database call is a persistence job (db_off_tick P4).

		const auto started = std::chrono::steady_clock::now();
		// seed the periodic-save timer so the first world save happens one interval in, not immediately
		m_last_world_save_seconds = std::chrono::duration<double>(started.time_since_epoch()).count();
		// and the cache sweep: the constructor's load is fresh, so the first sweep is one interval in
		m_last_cache_sweep_seconds = m_last_world_save_seconds;
		m_last_sim_report_seconds = m_last_world_save_seconds;
		m_activity.start_cycle(m_last_world_save_seconds);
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
				tick_npcs(now);
				reap_dead_creatures(now); // finished corpses, and summons whose conjured lifetime ran out
				// Resurrection offers expire here (spells.md 4.50 item 8): 50 ms jitter on a 30 s window is invisible.
				expire_resurrect_offers(now);
				if (now - m_last_respawn_seconds >= respawn_check_interval_seconds)
				{
					respawn_creatures(now); // refill spawns toward their cap after kills (the dummy + monsters return)
					m_last_respawn_seconds = now;
				}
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
					m_last_durability_flush_seconds = now;
				}
				m_last_sim_seconds = now;
				m_phase_sim_seconds = monotonic_seconds() - sim_started;
				++m_report_sim_ticks;
				m_report_sim_total_seconds += m_phase_sim_seconds;
				m_report_sim_max_seconds = std::max(m_report_sim_max_seconds, m_phase_sim_seconds);
				m_report_awake_peak = std::max(m_report_awake_peak, m_activity.awake().size());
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
			for (const std::string& map_name : m_sky.consume_dirty())
			{
				hb::shared::net::map_weather weather;
				weather.map_name = map_name;
				const sky_service::sky_levels levels = m_sky.levels_of(map_name);
				weather.clouds = levels.clouds;
				weather.weather = levels.weather;
				const hb::shared::net::message packed = weather.serialize();
				for (client_session& session : m_clients)
				{
					if (session.entered && session.map_name == map_name)
					{
						session.conn.queue_message(packed);
					}
				}
			}
			if (m_sky.checkpoint_due(now))
			{
				// the periodic checkpoint IS the crash tolerance (no shutdown signal); the worker writes it
				enqueue_sky_checkpoint();
			}
			m_phase_sky_seconds = monotonic_seconds() - sky_started;

			const double resolvers_started = monotonic_seconds();
			// The chat moderation log: flushed about once a second, day file rolled at UTC midnight, never fsynced.
			m_chat_log.update(now);

			// Teleports fire on the 2 ms poll, not the 50 ms sim tick, so a ready warp does not wait a tick.
			resolve_pending_teleports(now);

			// Stops on the 2 ms poll too: a late stop is a visible extra stride (1999's DEF_OBJECTSTOP).
			settle_stopped_players(now);

			// Casts resolve on the 2 ms poll, so the spell lands as the wind-up animation ends.
			resolve_pending_casts(now);
			m_phase_resolver_seconds = monotonic_seconds() - resolvers_started;

			// The one hand-over per pass to each worker: what was queued since the last pass goes over, and the
			// finished jobs' completions (barrier answers, cache swaps) apply here, before the clients are serviced.
			const double persistence_started = monotonic_seconds();
			m_persistence.pump();
			m_cache_reader.pump();
			m_phase_persistence_seconds = monotonic_seconds() - persistence_started;

			service_clients(now); // flush queued messages + read/dispatch incoming client packets, every iteration
			if (now - m_last_world_save_seconds >= world_save_interval_seconds)
			{
				save_world(save_trigger_periodic, false); // safety-net flush of every live player
				m_last_world_save_seconds = now;
			}
			step_creature_saves(now); // creatures go one map per step, only the ones awake since its last step
			// A changed worldserver.json is swapped in here, between two ticks, never inside one.
			poll_config_reload(now);
			if (m_sim_report_interval_seconds > 0.0 && now - m_last_sim_report_seconds >= m_sim_report_interval_seconds)
			{
				log_sim_report();
				m_last_sim_report_seconds = now;
			}
			const std::size_t expired = m_pending.sweep(now);
			if (expired != 0)
			{
				log::info("world: {} unclaimed reservation(s) expired", expired);
			}

			if (run_seconds > 0.0 &&
			    std::chrono::duration<double>(tick_start - started).count() >= run_seconds)
			{
				running = false;
				continue;
			}
			hb::shared::util::precise_sleep_until(tick_start + network_poll_interval);
		}

		log::info("world: shutting down ({} player(s), {} login link(s) open)", m_clients.size(),
		          m_peers.size());
		save_world(save_trigger_shutdown, true); // every live player position and the creature population, on a clean shutdown
		enqueue_sky_checkpoint(); // and the clock + per-map weather, so the sky resumes
		// Everything queued lands before the process ends, or is logged as lost when MySQL is gone (user Q3/Q4).
		// The reader first: a recheck in flight only swaps a cache nobody will be sent.
		m_cache_reader.stop_and_drain();
		m_persistence.stop_and_drain();
		m_chat_log.flush();   // and every buffered moderation record (the destructor flushes too, belt and braces)
		m_clients.clear();
		m_peers.clear();
		m_game_listener.close();
		m_interserver_listener.close();
		return 0;
	}

} // namespace hb::server
