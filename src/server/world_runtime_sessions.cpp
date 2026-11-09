#include "world_runtime.h"

#include "shared/game/chat_command_parse.h"
#include "shared/game/spell.h"
#include "shared/net/timing.h"
#include "shared/util/hash.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The world runtime's client sessions: accept, world entry, arrival grace, request dispatch, lookups.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace unix_time = hb::shared::util;
	namespace units = hb::shared::units;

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
			                                   std::string{}, hb::shared::game::player{}, 0.0});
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

		// HB-0573: the build gate comes before the ticket is touched, so a refused client leaves its reservation claimable.
		bool gate_enforced = hb::shared::net::build_gate_enforced;
#ifdef DEF_CLAUDE_TESTING
		gate_enforced = gate_enforced || m_test_force_build_gate;
#endif
		const std::uint32_t world_window = hb::shared::net::current_build_window();
		const hb::shared::net::build_check check =
			hb::shared::net::check_build_token(request.build, hb::shared::net::world_enter_request::id,
			                                   hb::shared::net::local_build_identity(), world_window, gate_enforced);
		if (!check.admitted())
		{
			const hb::shared::net::refusal_log_limiter::verdict logged = m_build_refusal_log.note(m_now_seconds);
			if (logged.suppressed > 0)
			{
				log::warning("world enter refused: {} further build refusal(s) not logged", logged.suppressed);
			}
			if (logged.log)
			{
				log::warning("world enter refused - {}: {} [character {}]",
				             check.clock_skew() ? "clock skew" : "build mismatch",
				             hb::shared::net::describe_build_refusal(request.build, check), request.character);
			}
			response.result = check.clock_skew() ? world_enter_result::clock_skew : world_enter_result::build_mismatch;
			if (check.clock_skew())
			{
				response.server_window = world_window;
			}
			return response;
		}

		auto claimed = m_pending.claim(request.ticket);
		// HB-0886: a ban drops the account's reservations; the check here also covers one made since
		if (!claimed.has_value() || claimed->character_name != request.character ||
		    banned_this_run(claimed->account_id))
		{
			log::warning("world enter rejected: bad/expired ticket or name mismatch [ticket {}]",
			             request.ticket);
			response.result = world_enter_result::bad_ticket;
			return response;
		}
		// HB-0900: one character per account; the preload checked it, and this holds it against a claim race
		if (const client_session* holder = find_session_by_account(claimed->account_id))
		{
			log::warning("world enter rejected: account {} already has '{}' in the world [ticket {}]",
			             claimed->account_id, holder->name, request.ticket);
			response.result = world_enter_result::bad_ticket;
			return response;
		}

		// Occupancy is re-checked at CLAIM time: preload validates terrain only, so two entries could claim one
		// tile. Same rule as a move (tile_occupied); same-tick claims resolve in processing order.
		const std::int64_t enter_map_id = claimed->map_id;
		const hb::shared::game::map_data* enter_map = m_maps.map_of(enter_map_id);
		int land_x = claimed->spawn.x;
		int land_y = claimed->spawn.y;
		const bool landed =
			enter_map != nullptr &&
			resolve_landing_tile(
				claimed->spawn.x, claimed->spawn.y, tile_recovery_radius_tiles,
				[this, enter_map, enter_map_id](int x, int y)
				{ return enter_map->is_passable(x, y) && !tile_occupied(enter_map_id, x, y, 0); },
				land_x, land_y);
		if (!landed)
		{
			// No result value means "tile taken" (adding one is a wire change), so this is server_error.
			log::warning("world enter rejected: no free tile within {} of ({},{}) on '{}' for character {} "
			             "('{}')",
			             tile_recovery_radius_tiles, claimed->spawn.x, claimed->spawn.y,
			             m_maps.label_of(claimed->map_id),
			             claimed->character_id, claimed->character_name);
			response.result = world_enter_result::server_error;
			return response;
		}
		if (land_x != claimed->spawn.x || land_y != claimed->spawn.y)
		{
			log::info("world enter: ({},{}) on '{}' was occupied - landed character {} ('{}') at ({},{}) "
			          "instead",
			          claimed->spawn.x, claimed->spawn.y, m_maps.label_of(claimed->map_id), claimed->character_id,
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
		settle_appearance_colors(look, row.name);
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
		evict_linked_copies(claimed->character_id); // HB-0844: from here their live copies answer chat link hovers
		session.account_id = claimed->account_id;
		session.connection_id = claimed->connection_id;
		session.name = name;
		session.map_id = claimed->map_id;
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
		session.engagement_changed_at = row.engagement_changed_at;
		session.warehouse_stage = static_cast<int>(std::min<std::int64_t>(row.warehouse_stage, warehouse_stage_ceiling));
		// A count, never a flag (was is_criminal until the standards wave). A traveler is never a criminal (user,
		// 2026-10-07): a stored count on one is dropped, said once, and saved as 0 with the character.
		const bool traveler = player_faction == hb::shared::game::faction::traveler;
		if (traveler && row.criminal_count > 0)
		{
			log::warning("character {} is a traveler with criminal count {} - a traveler cannot be a criminal, cleared",
			             claimed->character_id, row.criminal_count);
		}
		session.entity.set_criminal_count(traveler ? 0 : static_cast<int>(row.criminal_count));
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
		session.defer_level_gold = true; // HB-0782: the bag loads below; the gold a settled level owes is paid after it
		if (settle_level(session))
		{
			log::info("world enter: character {} reached level {} under the current experience curve",
			          claimed->character_id, session.stats.level);
		}
		// HB-0568: unlimited mana holds MP at its maximum from the first frame.
		if (m_combat.spells.unlimited_mana)
		{
			session.current_mp = session.max_mp;
		}
		// Critical strikes (HB-0424): the stored count, clamped once the bag is loaded (HB-0840: the worn Critical
		// affix raises the cap, so clamping first would lose its strikes on every relog); the minute clock starts now.
		session.critical_strikes = std::max(0, static_cast<int>(row.critical_strikes));
		session.next_critical_strike_seconds = m_now_seconds + critical_strike_regen_seconds;
		session.spawn_x = claimed->spawn.x; // respawn point for now (faction-home town comes later)
		session.spawn_y = claimed->spawn.y;

		// Owned items, held as the ready-to-send wire shape. An unknown item_id stays in the database but is not
		// served (the cross-db reference contract).
		session.inventory.clear();
		session.item_usage_counts.clear();
		session.worn_item_row_ids.clear();
		session.durability_unsent.clear();
		// The load's own repairs (a NULL durability made concrete, a broken piece taken off), queued write-behind.
		write_unit fixups = atomic_unit(unit_enter_fixup);
		if (claimed->recalled)
		{
			// HB-0483: the bad stored position is replaced at once, not at the next periodic save.
			// An upsert: a character with no position row would otherwise be recalled at every login.
			fixups.ops.push_back(position_row_overwrite(claimed->character_id, claimed->map_id, claimed->spawn.x,
			                                            claimed->spawn.y, claimed->spawn.direction));
		}
		const std::int64_t fixup_stamp = unix_time::to_db(unix_time::now_unix_seconds());
		for (const stored_item& item_row : preloaded.items)
		{
			if (item_row.location == static_cast<std::int64_t>(hb::shared::game::item_location::mail))
			{
				continue; // a letter's attachment (HB-0605): the inbox load holds it, never the bag
			}
			if (item_row.location == static_cast<std::int64_t>(hb::shared::game::item_location::storage))
			{
				continue; // HB-0896: a warehouse row; the account's warehouse load holds it, never the bag
			}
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
			item.id = static_cast<std::uint64_t>(item_row.row_id);
			item.uiid = static_cast<std::uint32_t>(item_row.uiid); // HB-0898: 0 for a stack
			item.item_id = static_cast<std::uint32_t>(item_id);
			item.quantity = static_cast<std::uint32_t>(item_row.quantity);
			item.location = static_cast<std::uint8_t>(item_row.location);
			// Narrowed with a range check: a slot past full_body is no slot, and is settled below as a missing one.
			const bool slot_in_range = item_row.worn_slot >= 0 &&
			                           item_row.worn_slot <= static_cast<std::int64_t>(hb::shared::game::equip_position::full_body);
			item.worn_slot =
				item.location == location_equipped && slot_in_range ? static_cast<std::uint8_t>(item_row.worn_slot) : 0;
			if (item.location == location_equipped && item.worn_slot == 0)
			{
				// A row worn before worn_slot existed: settle its slot (a ring's free finger) and write it back.
				const hb::shared::game::equip_position settled = resolve_equip_target(
					session, item, static_cast<hb::shared::game::equip_position>(def->equip_position), 0);
				item.worn_slot = static_cast<std::uint8_t>(settled);
				fixups.ops.push_back(
					item_row_update(item.id, {{"worn_slot", static_cast<std::int64_t>(item.worn_slot)}}));
			}
			item.pos_x = static_cast<std::int16_t>(item_row.pos_x);
			item.pos_y = static_cast<std::int16_t>(item_row.pos_y);
			item.pos_z = static_cast<std::uint16_t>(
				std::clamp<std::int64_t>(item_row.pos_z, 0, hb::shared::net::inventory_pos_z_max));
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
					item_row_update(item.id, {{"current_durability", static_cast<std::int64_t>(durability)}}));
			}
			durability = std::clamp(durability, 0, def->max_durability);
			item.current_durability = static_cast<std::uint16_t>(durability);
			item.max_durability = static_cast<std::uint16_t>(def->max_durability);
			item.is_soulbound = item_row.is_soulbound ? 1 : 0; // HB-0502
			item.color_id = static_cast<std::uint16_t>(item_row.color_id); // HB-0597
			if (item_row.affix.has_value() && !m_items.affix_row_exists(item_row.affix->affix_id))
			{
				// F.8: the affix's row is gone, so the copy is the base item, and is written back as one
				hb::shared::db::fields reverted;
				add_affix_fields(reverted, std::nullopt);
				fixups.ops.push_back(item_row_update(item.id, std::move(reverted)));
			}
			else if (item_row.affix.has_value())
			{
				// HB-0840: the stored affix, read against the CURRENT catalog (an edit moves the copy)
				session.item_affixes[item.id] = *item_row.affix;
				if (item.quantity > static_cast<std::uint32_t>(affix_copy_quantity))
				{
					// an affixed copy is one unit; a larger row is a fault, clamped and written back
					log::warning("inventory: character {} item row {} holds {} affixed units - clamped to {}",
					             claimed->character_id, item.id, item.quantity, affix_copy_quantity);
					item.quantity = static_cast<std::uint32_t>(affix_copy_quantity);
					fixups.ops.push_back(
						item_row_update(item.id, {{"quantity", static_cast<std::int64_t>(affix_copy_quantity)}}));
				}
				const std::optional<int> stored_before = stored_durability.has_value()
				                                             ? std::optional<int>(static_cast<int>(*stored_durability))
				                                             : std::nullopt;
				static_cast<void>(resolve_item_affix(session, item));
				if (stored_before.has_value())
				{
					// resolve clamped to the copy's own maximum; a Strong copy may hold more than the type's
					item.current_durability =
						static_cast<std::uint16_t>(std::clamp(*stored_before, 0, static_cast<int>(item.max_durability)));
				}
			}
			const int usage_count = static_cast<int>(item_row.usage_count);
			if (usage_count != 0)
			{
				session.item_usage_counts[item.id] = usage_count;
			}
			enlist_inventory_item(session, item, item_origin::loaded);
			// A broken item is never worn (user, 2026-09-08). Only the database can hold one equipped, so it is
			// repaired here on load rather than refused by every reader.
			hb::shared::net::inventory_item& loaded = session.inventory.back();
			if (loaded.location == location_equipped && loaded.max_durability > 0 && loaded.current_durability == 0)
			{
				unequip_item(session, loaded, unequip_cause::load_fixup);
				fixups.ops.push_back(item_row_update(
					loaded.id,
					{{"location", static_cast<std::int64_t>(location_inventory)},
					 {"worn_slot", std::int64_t{0}},
					 {"last_updated", fixup_stamp}}));
				log::info("durability: character {} entered wearing BROKEN item row {} - auto-unequipped on "
				          "load (a broken item is never worn)",
				          claimed->character_id, loaded.id);
			}
		}
		// Play cannot pass the snapshot's bound (every grant asks rows_free); only rows written outside the game can.
		// Every row is kept, nothing deleted: the snapshot is refused and logged until the rows come back under it.
		if (session.inventory.size() > hb::shared::net::max_inventory_items)
		{
			log::error("inventory: character {} loaded {} item row(s), past the snapshot's bound of {} - written "
			           "outside the game; the bag will not be sent until it is back under",
			           claimed->character_id, session.inventory.size(), hb::shared::net::max_inventory_items);
		}
		// HB-0843: worn copies past a uniqueness group go to the bag (notice 91 once the entry is out; the one-ability
		// rule E.2 is one such group); the settle then tells the kept ability's state from the stored timer (HB-0868).
		// The bag's own extras past an owned group are mailed home at the inbox load (mail_unique_extras).
		static_cast<void>(shed_unique_worn(session, fixups));
		restore_special_ability_timer(session, preloaded.ability_timer, m_now_seconds,
		                              unix_time::now_unix_millis().time_since_epoch().count());
		session.special_items_stale = true;
		// HB-0863 E.7: the worn Blood cut is in the maximum the response carries; the restored HP clamps under it
		recompute_max_pools(session);
		session.current_hp = std::min(session.current_hp, session.max_hp);
		// HB-0840 E.6: the bag (and its worn Critical affix) is known, so the stored count clamps to the full cap now.
		invalidate_combat_profile(session);
		const int critical_cap = critical_strike_cap(session);
		session.critical_strikes = m_combat.critical_strikes_unlimited
		                               ? critical_cap
		                               : std::clamp(session.critical_strikes, 0, critical_cap);
		session.sent_critical_strikes = session.critical_strikes;
		session.sent_max_critical_strikes = critical_cap;
		invalidate_combat_profile(session); // built early for the cap; masteries and statuses load after this
		session.buyback_pool = std::move(preloaded.buyback);
		for (buyback_pool_row& pooled : session.buyback_pool)
		{
			pooled.affix = live_affix(pooled.affix); // F.8: a deleted affix's copy is the base item
		}
		// HB-0885: every whole id the bag and the pool hold, against what else the database holds of it
		check_entry_items(session, preloaded.presence, fixups);
		// HB-0887: the bag and the pool against their ledger balances, before any grant below posts to them. Their own
		// unit, enqueued first: a ledger refusal never drops the fixups, and a later posting's absolute values land last.
		write_unit ledger_open = atomic_unit(unit_ledger_open);
		check_entry_ledger(session, preloaded.ledger, ledger_open, preloaded.row.created_at);
		distrust_on_refusal(ledger_open); // HB-0890: R10 (c)
		enqueue_player_unit(session.character_id, std::move(ledger_open));
		session.defer_level_gold = false;
		if (session.level_gold_owed > 0)
		{
			pay_level_gold(session, session.level_gold_owed, false); // the entry snapshot carries the bag
			session.level_gold_owed = 0;
		}

		// The spell book (spells.md 4.14). Statuses are never persisted, so a relog sheds them, as in 1999 - through
		// the one removal funnel, as the logout they belong to (HB-0395).
		static_cast<void>(end_statuses(carrier_of(session), session.statuses, status_end_reason::logout,
		                               [](std::vector<active_status>& list)
		                               {
			                               list.clear();
			                               return true;
		                               }));
		session.cast_armed = false;
		session.cast_released = false;
		load_character_spells(session, preloaded.spells);
		// HB-0629: the chosen path, and the creation set on a first entry (after the bag and the book have loaded)
		session.archetype_id = static_cast<std::uint8_t>(row.archetype_id.value_or(0));
		session.starter_items_granted = row.starter_items_granted;
		if (!session.starter_items_granted)
		{
			grant_creation_set(session);
		}
		load_character_masteries(session, preloaded.masteries);
		load_character_professions(session, preloaded.professions); // HB-0645
		load_character_recipes(session, preloaded.known_recipe_ids); // HB-0834
		// HB-0767: a stored sentence is picked up where it stopped (place_entry put the player on the jail map).
		if (preloaded.jail.has_value())
		{
			if (preloaded.jail->remaining_seconds > 0 && is_jail_map(preloaded.jail->map_id))
			{
				// place_entry put the player on that jail map; if it could not, the periodic check returns them.
				restore_jail_lock(session, static_cast<double>(preloaded.jail->remaining_seconds),
				                  preloaded.jail->map_id);
			}
			else
			{
				release_jail(session); // a spent or stranded row: clear it
			}
		}
		// HB-0478: the role, validated against hb_world roles; an unknown level acts as a player.
		session.gm_available = preloaded.gm_available;
		session.account_name = preloaded.account_name; // HB-0562: the chat log names accounts
		load_social(session, preloaded);               // HB-0563: after the faction, which gates friends
		session.role_level = hb::shared::game::player_role_level;
		if (m_chat_commands.is_known_role(preloaded.role_level))
		{
			session.role_level = static_cast<std::uint16_t>(preloaded.role_level);
		}
		else
		{
			log::warning("world: character {} holds role_level {}, which hb_world roles does not define - acting as "
			             "a player", session.character_id, preloaded.role_level);
		}
		// HB-0479: every world enter starts a GM in GM mode
		session.gm_mode = effective_role(session) >= hb::shared::game::gm_role_level;
		// the client now loads the map and cannot act: nothing hunts or harms the character until it can
		begin_arrival_grace(session, m_now_seconds);
		enqueue_player_unit(session.character_id, std::move(fixups));

		response.result = world_enter_result::ok;
		response.object_id = object_id;
		response.map_name = std::string(m_maps.label_of(claimed->map_id));
		response.layout_name = std::string(m_maps.layout_name_of(claimed->map_id)); // HB-0752
		response.map_id = static_cast<std::uint32_t>(claimed->map_id); // HB-0757: the map's own id, not the layout's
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
		response.damage_allowed = m_maps.damage_allowed(claimed->map_id) ? 1 : 0;
		response.critical_strikes = static_cast<std::uint8_t>(session.critical_strikes);
		response.max_critical_strikes = static_cast<std::uint8_t>(critical_cap);
		response.archetype_id = session.archetype_id; // HB-0629
		response.character_id = static_cast<std::uint32_t>(session.character_id); // HB-0633
		response.holiday = static_cast<std::uint8_t>(m_holidays.active()); // HB-0751

		// Pools print as current/maximum: a label that showed only the maxima was misread once (2026-09-06).
		log::info("player entered: '{}' (object {}) at ({},{}) on '{}' [hp {}/{} mp {}/{} sp {}/{} hunger {}/{}]",
		          name, object_id, claimed->spawn.x, claimed->spawn.y, m_maps.label_of(claimed->map_id),
		          session.current_hp,
		          session.max_hp, session.current_mp, session.max_mp, session.current_sp, session.max_sp,
		          session.hunger, session.max_hunger);
		return response;
	}

	void world_runtime::settle_appearance_colors(hb::shared::game::appearance& look,
	                                             std::string_view character_name) const
	{
		namespace net = hb::shared::net;
		using usage = hb::shared::game::appearance_usage;
		const std::vector<net::appearance_color_cache_row> palette =
			net::parse_appearance_colors_blob(m_cache.structure_bytes(net::cache_resource::appearance_colors));
		const std::array settled = {std::pair{usage::skin, &look.skin}, std::pair{usage::hair, &look.hair_color},
		                            std::pair{usage::underwear, &look.underwear_color}};
		for (const auto& [kind, field] : settled)
		{
			const std::uint16_t drawn = net::appearance_color_or_first(palette, kind, *field);
			if (drawn != *field && drawn != 0)
			{
				log::warning("appearance: '{}' holds colour {} of usage {}, which appearance_colors lacks - drawn as {}",
				             character_name, *field, static_cast<int>(kind), drawn);
				*field = static_cast<std::uint8_t>(drawn);
			}
		}
	}

	bool world_runtime::arrival_grace_active(double grace_until, bool dead, double now)
	{
		return !dead && now < grace_until;
	}

	bool world_runtime::input_ends_arrival_grace(hb::shared::net::message_id id)
	{
		using hb::shared::net::message_id;
		// HB-0562: the presence query is the Messages pane's own timer, not the player acting; HB-0844: nor is a hover
		return id != message_id::server_time_request && id != message_id::move_request &&
		       id != message_id::whisper_presence_query && id != message_id::chat_item_lookup_request;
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
	}

	void world_runtime::end_arrival_grace(client_session& session)
	{
		session.arrival_grace_until = 0.0;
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
			bool drop = client->ban_kick || client->forced_logout; // HB-0886 ban, HB-0900 forced logout
			if (drop)
			{
				received.clear();
			}
			if (client->forced_logout)
			{
				// flushed by the close below, ahead of the socket closing
				client->conn.queue_message(
					hb::shared::net::session_ended{hb::shared::net::session_end_reason::logged_in_elsewhere}.serialize());
			}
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
				if (id == hb::shared::net::message_id::cache_ledger_request)
				{
					// stateless like the sync, so served before OR after entry (HB-0796)
					route_request<hb::shared::net::cache_ledger_request, &world_runtime::handle_cache_ledger>(*client,
					                                                                                         incoming);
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
					on_map_left(*client, map_change_reason::logout); // before the save, so what it changes is kept
					announce_social_leave(*client); // HB-0563: its listeners see it offline at the next push
					save_player(*client);    // persist the final position before the session is gone
					park_mail_bag(*client);  // HB-0605: a send or take still in flight can be put back exactly
					announce_leave(*client, hb::shared::game::entity_vanish_reason::removed); // tell nearby clients this entity is gone
					if (client->pet.object_id != 0)
					{
						despawn_pet(*client); // the pet logs out with its owner
					}
					unload_inventory(*client); // after the save, which reads the bag
					ledger_forget_session(*client); // HB-0887: dropped once its queued writes have landed
					leave_warehouse(*client);       // HB-0896: the Shared tab freed; the last of the account drops it
				}
				const bool was_entered = client->entered;
				client->entered = false; // gone: off the tile it held
				sync_tile(*client);
				if (was_entered)
				{
					// Their summons die on the spot, as a killed creature does (user, 2026-10-08, HB-0412).
					dismiss_summons_of(client->character_id, scripts::despawn_reason::summon_owner_left, tick_now);
				}
				m_pending_swings.erase(client->entity.id()); // HB-0637: a swing leaves with its swinger, unannounced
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
			end_arrival_grace(session);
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
		case message_id::use_item_on_item_request:
			route_timed_request<use_item_on_item_request, &world_runtime::handle_use_item_on_item>(session, incoming, now);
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
		case message_id::path_choice_request:
			route_request<path_choice_request, &world_runtime::handle_path_choice>(session, incoming);
			break;
		case message_id::profession_learn_request:
			route_request<profession_learn_request, &world_runtime::handle_profession_learn>(session, incoming);
			break;
		case message_id::place_gameobject_request:
			route_timed_request<place_gameobject_request, &world_runtime::handle_place_gameobject>(session, incoming, now);
			break;
		case message_id::despawn_placed_object_request:
			route_timed_request<despawn_placed_object_request, &world_runtime::handle_despawn_placed_object>(session,
			                                                                                                 incoming, now);
			break;
		case message_id::gm_teleport_request:
			route_request<gm_teleport_request, &world_runtime::handle_gm_teleport>(session, incoming);
			break;
		case message_id::cook_request:
			route_timed_request<cook_request, &world_runtime::handle_cook_request>(session, incoming, now);
			break;
		case message_id::cook_cancel_request:
			route_request<cook_cancel_request, &world_runtime::handle_cook_cancel>(session, incoming);
			break;
		case message_id::brew_probe_request: // HB-0834
			route_timed_request<brew_probe_request, &world_runtime::handle_brew_probe>(session, incoming, now);
			break;
		case message_id::brew_request:
			route_timed_request<brew_request, &world_runtime::handle_brew_request>(session, incoming, now);
			break;
		case message_id::brew_cancel_request:
			route_request<brew_cancel_request, &world_runtime::handle_brew_cancel>(session, incoming);
			break;
		case message_id::special_ability_request: // HB-0857
			route_timed_request<special_ability_request, &world_runtime::handle_special_ability_request>(session,
			                                                                                             incoming, now);
			break;
		case message_id::fishing_cast_request:
			route_timed_request<fishing_cast_request, &world_runtime::handle_fishing_cast>(session, incoming, now);
			break;
		case message_id::fishing_strike_request:
			route_timed_request<fishing_strike_request, &world_runtime::handle_fishing_strike>(session, incoming, now);
			break;
		case message_id::fishing_cancel_request:
			route_request<fishing_cancel_request, &world_runtime::handle_fishing_cancel>(session, incoming);
			break;
		case message_id::herb_gather_cancel_request:
			route_request<herb_gather_cancel_request, &world_runtime::handle_herb_gather_cancel>(session, incoming);
			break;
		case message_id::statistics_request:
			route_timed_request<statistics_request, &world_runtime::handle_statistics_request>(session, incoming, now);
			break;
		case message_id::profession_unlearn_request:
			route_request<profession_unlearn_request, &world_runtime::handle_profession_unlearn>(session, incoming);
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
		case message_id::warehouse_open_request:
			route_request<warehouse_open_request, &world_runtime::handle_warehouse_open>(session, incoming);
			break;
		case message_id::warehouse_store_request:
			route_request<warehouse_store_request, &world_runtime::handle_warehouse_store>(session, incoming);
			break;
		case message_id::warehouse_take_request:
			route_request<warehouse_take_request, &world_runtime::handle_warehouse_take>(session, incoming);
			break;
		case message_id::warehouse_expand_request:
			route_request<warehouse_expand_request, &world_runtime::handle_warehouse_expand>(session, incoming);
			break;
		case message_id::spell_learn_request:
			route_request<spell_learn_request, &world_runtime::handle_spell_learn>(session, incoming);
			break;
		case message_id::chat_send_request:
			route_timed_request<chat_send_request, &world_runtime::handle_chat>(session, incoming, now);
			break;
		case message_id::chat_command_request:
			route_timed_request<chat_command_request, &world_runtime::handle_chat_command>(session, incoming, now);
			break;
		case message_id::chat_value_query:
			route_timed_request<chat_value_query, &world_runtime::handle_chat_value_query>(session, incoming, now);
			break;
		case message_id::whisper_send_request:
			route_timed_request<whisper_send_request, &world_runtime::handle_whisper>(session, incoming, now);
			break;
		case message_id::whisper_presence_query:
			route_timed_request<whisper_presence_query, &world_runtime::handle_whisper_presence_query>(session, incoming,
			                                                                                         now);
			break;
		case message_id::chat_item_lookup_request:
			route_timed_request<chat_item_lookup_request, &world_runtime::handle_chat_item_lookup>(session, incoming, now);
			break;
		case message_id::social_add_request:
			route_timed_request<social_add_request, &world_runtime::handle_social_add>(session, incoming, now);
			break;
		case message_id::social_remove_request:
			route_timed_request<social_remove_request, &world_runtime::handle_social_remove>(session, incoming, now);
			break;
		case message_id::social_visibility_set:
			route_timed_request<social_visibility_set, &world_runtime::handle_social_visibility_set>(session, incoming,
			                                                                                       now);
			break;
		case message_id::mail_inbox_request:
			route_timed_request<mail_inbox_request, &world_runtime::handle_mail_inbox_request>(session, incoming, now);
			break;
		case message_id::mail_open_request:
			route_timed_request<mail_open_request, &world_runtime::handle_mail_open>(session, incoming, now);
			break;
		case message_id::mail_take_request:
			route_timed_request<mail_take_request, &world_runtime::handle_mail_take>(session, incoming, now);
			break;
		case message_id::mail_delete_request:
			route_timed_request<mail_delete_request, &world_runtime::handle_mail_delete>(session, incoming, now);
			break;
		case message_id::mail_send_request:
			route_timed_request<mail_send_request, &world_runtime::handle_mail_send>(session, incoming, now);
			break;
#ifdef DEF_CLAUDE_TESTING
		case message_id::agent_flags:
			route_request<agent_flags, &world_runtime::handle_agent_flags>(session, incoming);
			break;
		case message_id::debug_kill_request:
			route_timed_request<debug_kill_request, &world_runtime::handle_debug_kill>(session, incoming, now);
			break;
		case message_id::debug_teleport_query:
			route_request<debug_teleport_query, &world_runtime::handle_debug_teleport_query>(session, incoming);
			break;
		case message_id::debug_status_request:
			route_timed_request<debug_status_request, &world_runtime::handle_debug_status>(session, incoming, now);
			break;
#endif
		default:
			break; // no in-world meaning (world_enter_request included): ignored, never answered
		}
	}

	void world_runtime::handle_cache_ledger(client_session& session, const hb::shared::net::cache_ledger_request& request)
	{
		hb::shared::net::cache_ledger ledger = m_cache.ledger(request.locale);
		session.cache_locale = ledger.locale;
		// chat_commands (HB-0478) is per session, so it is not in the shared cache: its hash is this session's
		const std::vector<std::uint8_t> bytes = chat_commands_blob(session);
		hb::shared::net::cache_ledger::entry commands;
		commands.resource = static_cast<std::uint16_t>(hb::shared::net::cache_resource::chat_commands);
		commands.hash = hb::shared::util::fnv1a_64(std::span<const std::uint8_t>(bytes));
		ledger.resources.push_back(commands);
		session.conn.queue_message(ledger.serialize());
	}

	void world_runtime::handle_cache_sync(client_session& session, const hb::shared::net::cache_sync_request& request)
	{
		hb::shared::net::cache_sync_response response = m_cache.handle(request);
		// chat_commands (HB-0478) is per session: answered here from the session's role (player before entry)
		for (hb::shared::net::cache_sync_response::entry& entry : response.resources)
		{
			if (entry.resource != static_cast<std::uint16_t>(hb::shared::net::cache_resource::chat_commands))
			{
				continue;
			}
			std::vector<std::uint8_t> bytes = chat_commands_blob(session);
			entry.server_hash = hb::shared::util::fnv1a_64(std::span<const std::uint8_t>(bytes));
			const auto requested = std::ranges::find_if(request.resources,
			                                            [&entry](const auto& asked) { return asked.resource == entry.resource; });
			entry.changed = requested == request.resources.end() || requested->client_hash != entry.server_hash;
			if (entry.changed)
			{
				entry.bytes = std::move(bytes);
			}
		}
		for (const hb::shared::net::cache_sync_response& part : split_cache_sync_response(std::move(response)))
		{
			session.conn.queue_message(part.serialize());
		}
	}

	std::vector<hb::shared::net::cache_sync_response> world_runtime::split_cache_sync_response(
		hb::shared::net::cache_sync_response response)
	{
		// HB-0555: a cold client asks for everything (~75 KB), past the 48 KiB cap, so the answer goes as several
		// responses under it; the client applies each on its own.
		using hb::shared::net::cache_sync_response;
		const std::size_t header_bytes = cache_sync_response{}.serialize().payload.size();
		std::vector<cache_sync_response> parts;
		std::size_t part_bytes = 0;
		for (cache_sync_response::entry& entry : response.resources)
		{
			cache_sync_response alone;
			alone.resources.push_back(std::move(entry));
			const std::size_t entry_bytes = alone.serialize().payload.size() - header_bytes;
			if (header_bytes + entry_bytes > hb::shared::net::max_payload_size)
			{
				log::error("cache: resource {} is {} byte(s), past the {} byte payload cap on its own - it cannot be "
				           "sent until the resource is chunked",
				           alone.resources.front().resource, entry_bytes, hb::shared::net::max_payload_size);
				continue;
			}
			if (parts.empty() || part_bytes + entry_bytes > hb::shared::net::max_payload_size)
			{
				parts.emplace_back();
				part_bytes = header_bytes;
			}
			parts.back().resources.push_back(std::move(alone.resources.front()));
			part_bytes += entry_bytes;
		}
		if (parts.empty())
		{
			parts.emplace_back(); // nothing to send: still answered, as before
		}
		return parts;
	}

	void world_runtime::handle_server_time(client_session& session,
	                                       const hb::shared::net::server_time_request& request)
	{
		hb::shared::net::server_time_response response;
		response.unix_seconds = static_cast<std::uint64_t>(
			std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
				.count());
		response.client_token = request.client_token;
		session.conn.queue_overtaking(response.serialize()); // a clock reply names no entity (HB-0399)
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
		send_chat_commands(session); // HB-0478: the commands at this character's role
		send_own_gm_mode(session);
		announce_social_enter(session); // HB-0563: the lists to the player, the player to its listeners
		begin_mail_load(session);       // HB-0605: the inbox, off the tick; its completion sends mail_unread
		session.pet_stale = true; // a pendant already worn brings its pet out with the arrival
		on_map_entered(session, map_change_reason::login); // whole on both sides: the client has the world
		send_jail_status(session); // HB-0767: a restored sentence starts the player's own countdown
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
		// HB-0643: the worn items' grants, complete, after the learned burst.
		session.granted_spells = worn_spell_grants(session);
		session.grants_stale = false;
		send_spell_grants(session);
		send_character_masteries(session); // HB-0489: complete, to the owner alone
		send_profession_skills(session);   // HB-0645: complete, to the owner alone
		send_recipe_books_on_entry(session); // HB-0834: starters topped up, then the private books
		send_combat_stats(session, true);  // HB-0770: the sheet's combat numbers, to the owner alone
		// The sky as it stands, phase durations included (see decisions/enter-game-handoff.md).
		const sky_service::phase_durations phases = m_sky.wire_phase_durations();
		session.conn.queue_message(
			hb::shared::net::world_clock{.time_scaled = m_sky.time_scaled(),
			                             .day_seconds = phases.day_seconds,
			                             .night_seconds = phases.night_seconds}
				.serialize());
		hb::shared::net::map_weather weather;
		weather.map_name = std::string(m_maps.label_of(session.map_id));
		const sky_service::sky_levels levels = m_sky.levels_of(session.map_id);
		weather.clouds = levels.clouds;
		weather.weather = levels.weather;
		session.conn.queue_message(weather.serialize());
	}

	world_runtime::client_session* world_runtime::find_session_by_sequence(std::uint64_t accept_sequence)
	{
		const auto found = std::lower_bound(m_clients.begin(), m_clients.end(), accept_sequence,
		                                    [](const client_session& client, std::uint64_t sequence)
		                                    { return client.accept_sequence < sequence; });
		return found != m_clients.end() && found->accept_sequence == accept_sequence && found->entered ? &*found
		                                                                                              : nullptr;
	}

	void world_runtime::send_action_notice(client_session& session, hb::shared::net::notice_code code,
	                                       std::uint32_t subject_item_id, std::uint16_t required_value)
	{
		hb::shared::net::action_notice notice;
		notice.code = static_cast<std::uint16_t>(code);
		notice.subject_item_id = subject_item_id;
		notice.required_value = required_value;
		session.conn.queue_message(notice.serialize());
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

	const world_runtime::client_session* world_runtime::find_session_by_account(std::int64_t account_id) const
	{
		if (account_id == 0)
		{
			return nullptr; // a session not yet entered carries 0
		}
		for (const client_session& client : m_clients)
		{
			if (client.entered && client.account_id == account_id)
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
} // namespace hb::server
