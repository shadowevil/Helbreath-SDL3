#include "world_runtime.h"

#include "schema/schema.h"
#include "shared/net/cache_service.h"
#include "shared/net/connection.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

// The world runtime's cache check and content reload (HB-0253): the sweep's two halves, and the live state that
// holds copies of a catalog. Members declared in world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;

	namespace
	{
		// the /reload replies' text keys (hb_world localization, HB-0477): {0} groups reloaded, {1} migrations
		// applied, {2} cache resources pushed, and for the partial one {3} the refused groups
		constexpr std::string_view reload_ok_key = "chatcmd.reload.ok";
		constexpr std::string_view reload_partial_key = "chatcmd.reload.ok_partial";
		constexpr std::string_view reload_dropped_reason = "a catalog read failed; nothing was reloaded";
		constexpr std::string_view refused_group_separator = ", ";
	} // namespace

	void world_runtime::request_content_reload(std::string_view issuer)
	{
		log::info("content: reload requested by {} - new data migrations first, then a cache sweep", issuer);
		refresh_cache(cache_sweep_trigger_manual, true);
	}

	void world_runtime::request_content_reload_for(std::int64_t character_id, std::uint16_t command_id,
	                                               std::uint16_t request_id)
	{
		const client_session* caller = find_session_by_character(character_id);
		if (caller == nullptr)
		{
			return;
		}
		m_reload_waiters_next.push_back(reload_waiter{caller->accept_sequence, command_id, request_id});
		request_content_reload(caller->name);
	}

	void world_runtime::refresh_cache(std::string_view reason, bool apply_data_migrations)
	{
		if (m_cache_sweep_in_flight)
		{
			// at most one waits: a stalled reader gathers no pile; a waiting manual request keeps its migrations
			m_cache_sweep_follow_up = std::string(reason);
			m_cache_sweep_follow_up_migrates = m_cache_sweep_follow_up_migrates || apply_data_migrations;
			return;
		}
		// The owned set is read and hashed on the reader thread, never the tick (db_off_tick 1.4) or the writer
		// (sect. 7): hb_world is read-only after boot. The job copies values; the completion runs on the tick (R5).
		m_cache_sweep_in_flight = true;
		if (apply_data_migrations)
		{
			// this sweep migrates, so it answers every /reload asked for until now
			m_reload_waiters_in_flight = std::move(m_reload_waiters_next);
			m_reload_waiters_next.clear();
		}
		m_cache_reader.enqueue(read_job{
			std::string(job_cache_recheck),
			[this, owned = m_cache.owned(), locales = m_cache.locales(), options = m_cache.options(), serving = m_content_fingerprints,
			 trigger = std::string(reason), migrate = apply_data_migrations,
			 assets_dir = m_assets_dir,
			 test_spawns = m_test_spawns_file](hb::shared::db::connection& connection) -> persistence_completion
			{
				using hb::shared::net::cache_service;
				migration_outcome migrations;
				if (migrate)
				{
					migrations = apply_new_data_migrations(connection, assets_dir);
				}
				cache_service::rebuilt_set rebuilt; // untrusted until a rebuild returns
				content_build content;              // and so is this
				try
				{
					hb::shared::db::database& world = connection.view(hb::shared::db::schema_kind::world);
					// The client blobs FIRST, the server's catalogs after (HB-0253): whatever a blob holds, the
					// catalog read after it holds too, so a client is never shown a row the server did not load.
					rebuilt = cache_service::rebuild_all(world, owned, locales, options);
					content = content_reload::build(world, serving, test_spawns);
				}
				catch (const std::exception& failure)
				{
					rebuilt.trusted = false;
					log::error("cache: {} sweep failed on the reader: {}", trigger, failure.what());
				}
				return [this, rebuilt = std::move(rebuilt), content = std::move(content), trigger,
				        migrations = std::move(migrations)]() mutable
				{ apply_cache_sweep(std::move(rebuilt), std::move(content), trigger, migrations); };
			}});
	}

	void world_runtime::push_cache_update(const hb::shared::net::cache_update& update, const std::string& locale)
	{
		// each changed resource goes to every client served in the locale, which re-parses it like a cache_sync refresh
		const hb::shared::net::message serialized = update.serialize();
		std::size_t sent = 0;
		for (client_session& client : m_clients)
		{
			if (client.cache_locale != locale)
			{
				continue;
			}
			client.conn.queue_message(serialized);
			++sent;
		}
		log::info("cache: pushed resource {} (hash {:016x}) to {} client(s) in {}", update.resource, update.server_hash,
		          sent, locale);
	}

	void world_runtime::push_cache_updates(const hb::shared::net::cache_service::locale_updates& updates)
	{
		using hb::shared::net::cache_update_batch;
		for (const auto& [locale, list] : updates)
		{
			if (list.size() == 1)
			{
				push_cache_update(list.front(), locale);
				continue;
			}
			// One batch per payload's worth: an entry that alone overflows still rides as its own batch.
			std::vector<cache_update_batch> batches;
			std::size_t batch_bytes = 0;
			for (const hb::shared::net::cache_update& update : list)
			{
				const std::size_t entry_bytes = cache_update_batch::entry_fixed_size + update.bytes.size();
				if (batches.empty() ||
				    (!batches.back().updates.empty() && batch_bytes + entry_bytes > hb::shared::net::max_payload_size))
				{
					batches.emplace_back();
					batch_bytes = cache_update_batch::header_size;
				}
				batches.back().updates.push_back(update);
				batch_bytes += entry_bytes;
			}
			std::size_t sent = 0;
			for (const cache_update_batch& batch : batches)
			{
				const hb::shared::net::message serialized = batch.serialize();
				sent = 0;
				for (client_session& client : m_clients)
				{
					if (client.cache_locale != locale)
					{
						continue;
					}
					client.conn.queue_message(serialized);
					++sent;
				}
			}
			if (!list.empty())
			{
				log::info("cache: pushed {} resource(s) in {} batch(es) to {} client(s) in {}", list.size(),
				          batches.size(), sent, locale);
			}
		}
	}

	world_runtime::migration_outcome world_runtime::apply_new_data_migrations(hb::shared::db::connection& connection,
	                                                                          const std::filesystem::path& assets_dir)
	{
		migration_outcome outcome;
		// On the cache reader: the call may wait on the migrate lock, and it needs a connection with no open
		// transaction, which a reader job between reads has.
		for (const hb::shared::db::schema_kind kind :
		     {hb::shared::db::schema_kind::world, hb::shared::db::schema_kind::gamedata})
		{
			std::string report;
			std::size_t applied_count = 0;
			const bool applied =
				hb::shared::schema::apply_pending_data_migrations(connection, kind, assets_dir, report, &applied_count);
			const std::string_view label = kind == hb::shared::db::schema_kind::world ? "hb_world" : "hb_gamedata";
			if (applied)
			{
				log::info("content: {} data migrations - {}", label, report);
				outcome.applied += applied_count;
			}
			else
			{
				log::warning("content: {} data migrations not applied - {}", label, report);
				if (outcome.refusal.empty())
				{
					outcome.refusal = std::format("{}: {}", label, report);
				}
			}
		}
		return outcome;
	}

	void world_runtime::apply_cache_sweep(hb::shared::net::cache_service::rebuilt_set rebuilt, content_build content,
	                                      const std::string& reason, const migration_outcome& migrations)
	{
		m_cache_sweep_in_flight = false;
		apply_affix_rows(content); // F.8: before anything else, whatever the items verdict

		serving_content serving{m_items, m_creatures,   m_spells, m_dialogue,
		                        m_shops, m_spell_shops, m_maps,   m_content_fingerprints};
		sweep_hooks hooks;
		hooks.swapped = [this](content_group group) { on_content_reloaded(group); };
		// HB-0840: fresh items or spells pass the boot's affix checks (palette tints, poison statuses) or are refused.
		hooks.vetted = [this, &serving](content_group group, const content_build& fresh)
		{ return affix_reload_fault(group, fresh, serving, serving_palette()); };
		hb::shared::net::cache_service::locale_updates changed;
		hooks.push = [&changed](const hb::shared::net::cache_service::locale_updates& updates)
		{ hb::shared::net::cache_service::merge_updates(changed, updates); };
		const sweep_result result = content_reload::apply(std::move(content), std::move(rebuilt), serving, m_cache, hooks);
		push_cache_updates(changed);
		if (m_inventory_refresh_owed)
		{
			m_inventory_refresh_owed = false;
			refresh_inventories(); // HB-0840 W.9a: the affixes / loc_affix rows are on the wire first
		}
		load_archetype_roster(); // HB-0629: the grant follows what the client is now shown
		if (reason == cache_sweep_trigger_manual)
		{
			log::info("content: manual reload done - {} group(s) reloaded, {} refused, {} cache resource(s) pushed{}",
			          result.reloaded, result.refused, result.pushed, result.dropped ? " (sweep dropped)" : "");
		}
		if (result.dropped)
		{
			log::warning("cache: {} sweep dropped - a catalog read failed on the reader (logged above); nothing "
			             "swapped or pushed",
			             reason);
		}
		answer_reload_waiters(std::move(m_reload_waiters_in_flight), migrations, result);
		m_reload_waiters_in_flight.clear();
		if (m_cache_sweep_follow_up.has_value())
		{
			const std::string follow_up = std::move(*m_cache_sweep_follow_up);
			const bool migrates = m_cache_sweep_follow_up_migrates;
			m_cache_sweep_follow_up.reset();
			m_cache_sweep_follow_up_migrates = false;
			refresh_cache(follow_up, migrates);
		}
	}

	void world_runtime::answer_reload_waiters(std::vector<reload_waiter> waiters, const migration_outcome& migrations,
	                                          const sweep_result& result)
	{
		for (const reload_waiter& waiter : waiters)
		{
			client_session* caller = find_session_by_sequence(waiter.accept_sequence);
			if (caller == nullptr)
			{
				continue; // logged out meanwhile: nobody to answer
			}
			caller->conn.queue_message(reload_reply(waiter, migrations, result).serialize());
		}
	}

	hb::shared::net::chat_command_result world_runtime::reload_reply(const reload_waiter& waiter,
	                                                                 const migration_outcome& migrations,
	                                                                 const sweep_result& result)
	{
		namespace net = hb::shared::net;
		net::chat_command_result reply;
		reply.command_id = waiter.command_id;
		reply.request_id = waiter.request_id;
		if (!migrations.refusal.empty() || result.dropped)
		{
			// the refusal text says "restart required: ..." itself
			reply.code = net::chat_command_notice::command_failed;
			std::string reason = result.dropped ? std::string(reload_dropped_reason) : migrations.refusal;
			if (reason.size() > net::chat_command_result::max_argument_size)
			{
				reason.resize(net::chat_command_result::max_argument_size);
			}
			reply.arguments = {std::move(reason)};
			return reply;
		}
		std::string refused;
		for (const content_group group : all_content_groups)
		{
			if (result.verdicts[content_group_index(group)] != reload_verdict::refused)
			{
				continue;
			}
			if (!refused.empty())
			{
				refused += refused_group_separator;
			}
			refused += content_group_name(group);
		}
		reply.arguments = {std::string(refused.empty() ? reload_ok_key : reload_partial_key),
		                   std::to_string(result.reloaded), std::to_string(migrations.applied),
		                   std::to_string(result.pushed)};
		if (!refused.empty())
		{
			reply.arguments.push_back(std::move(refused));
		}
		return reply;
	}

	void world_runtime::on_content_reloaded(content_group group)
	{
		switch (group)
		{
		case content_group::items:
			drop_removed_affixes(); // F.8: before any reader resolves a copy against the new catalog
			refresh_ground_items();
			m_inventory_refresh_owed = true; // HB-0840 W.9a: after the cache push (apply_cache_sweep)
			relink_item_scripts(); // the item filter steps again (HB-0395)
			close_npc_windows({.item_shops = true}); // an open shop shows the old prices
			break;
		case content_group::creatures:
			refresh_live_creatures();
			static_cast<void>(m_scripts.relink_creatures(m_npcs)); // the filter steps again (HB-0395)
			for (const npc& creature : m_npcs)
			{
				if (!creature.dead)
				{
					static_cast<void>(fire_hook<scripts::hook_creature_after_reload>(
						creature, m_now_seconds, [](const scripts::hook_context& context)
						{ return scripts::hook_creature_after_reload{.context = context}; }));
				}
			}
			break;
		case content_group::spells:
			prune_known_spells();
			m_scripts.recheck_spells(); // a script naming a spell that is gone faults (HB-0395)
			close_npc_windows({.spell_shops = true}); // an open spell shop shows the old learn costs
			break;
		case content_group::dialogue:
			close_npc_windows({.conversations = true}); // a conversation may stand on a node or offering that moved
			break;
		case content_group::shops:
			close_npc_windows({.item_shops = true});
			break;
		case content_group::spell_shops:
			close_npc_windows({.spell_shops = true});
			break;
		case content_group::gameobjects:
			refresh_object_catalog();
			break;
		}
	}

	void world_runtime::refresh_object_catalog()
	{
		const map_service::catalog_swap& swap = m_maps.last_catalog_swap();
		seed_tree_nodes(); // HB-0750: a tree type that gained or lost its rule is struck, or no longer, from now
		// 1. THE SERVER: path regions follow the blocking the maps now hold.
		for (const std::int64_t map_id : swap.blocking_changed_map_ids)
		{
			static_cast<void>(rebuild_regions_of(map_id));
		}
		// 2. THE OBSERVERS: a placement whose art changed is shown again; the stream pass also settles any radius
		// that moved, and an open object dialog whose type stopped being usable ends (object_gone).
		const std::unordered_set<std::uint32_t> restyled(swap.restyled_object_ids.begin(),
		                                                  swap.restyled_object_ids.end());
		std::size_t shown_again = 0;
		for (client_session& observer : m_clients)
		{
			if (!observer.entered)
			{
				continue;
			}
			for (std::size_t i = 0; i < observer.known_object_ids.size();)
			{
				const std::uint32_t object_id = observer.known_object_ids[i];
				if (!restyled.contains(object_id))
				{
					++i;
					continue;
				}
				hb::shared::net::object_vanished gone;
				gone.object_id = object_id;
				observer.conn.queue_message(gone.serialize());
				std::erase(observer.known_felled_object_ids, object_id);
				observer.known_object_ids[i] = observer.known_object_ids.back();
				observer.known_object_ids.pop_back();
				++shown_again;
			}
			stream_objects(observer);
			enforce_object_dialog_range(observer);
		}
		// 3. THE CLIENTS' CACHE: the footprints and use ranges they plan with are now the ones the server applies.
		const hb::shared::net::cache_service::locale_updates updates = supply_object_catalog_cache();
		push_cache_updates(updates);
		std::size_t pushed_resources = 0;
		for (const auto& [locale, list] : updates)
		{
			pushed_resources = std::max(pushed_resources, list.size());
		}
		log::info("content: object catalog applied - {} map region set(s) rebuilt, {} placement(s) shown again with "
		          "new art, {} cache resource(s) pushed",
		          swap.blocking_changed_map_ids.size(), shown_again, pushed_resources);
	}

	hb::shared::net::cache_service::locale_updates world_runtime::supply_object_catalog_cache()
	{
		using hb::shared::net::cache_resource;
		const gameobject_catalog& catalog = m_maps.gameobjects();
		hb::shared::net::cache_service::locale_updates updates;
		hb::shared::net::cache_service::merge_updates(
			updates, m_cache.supply_structure(cache_resource::object_footprints, catalog.footprints_blob()));
		// HB-0757: the server-owned tile flags, from the planes the maps applied. They load at boot and no content
		// reload refreshes them: a map_tile_flags migration needs a restart.
		hb::shared::net::cache_service::merge_updates(
			updates, m_cache.supply_structure(cache_resource::map_tile_flags, m_maps.tile_flags_blob()));
		hb::shared::net::cache_service::merge_updates(
			updates, m_cache.supply_structure(cache_resource::gameobject_interactions, catalog.interactions_blob()));
		return updates;
	}

	void world_runtime::refresh_live_creatures()
	{
		std::size_t refreshed = 0;
		std::size_t clamped = 0;
		std::size_t orphaned = 0;
		std::unordered_set<std::uint32_t> reannounce;
		std::vector<std::uint32_t> test_spawned;
		for (npc& instance : m_npcs)
		{
			if (instance.test_spawn)
			{
				// HB-0582: test spawn ids are file order, so the fresh entries respawn them rather than inherit them.
				test_spawned.push_back(instance.entity.id());
				continue;
			}
			const creature_template* tmpl = m_creatures.template_of(instance.creature_id);
			if (tmpl == nullptr)
			{
				// Its template row is gone: it lives on with the copy it has, said once per template.
				++orphaned;
				if (m_orphaned_creature_ids.insert(instance.creature_id).second)
				{
					log::warning("content: creature template {} ('{}') left hb_world - its live creature(s) keep the "
					             "values they already hold until they die",
					             instance.creature_id, instance.internal_name);
				}
				continue;
			}
			m_orphaned_creature_ids.erase(instance.creature_id);
			const creature_refresh result =
				refresh_creature(instance, *tmpl, m_combat.creature_min_sight_range_tiles);
			++refreshed;
			if (result.vitals_clamped)
			{
				++clamped;
			}
			if (result.reannounce)
			{
				reannounce.insert(instance.entity.id());
			}
		}
		reannounce_creatures(reannounce);
		for (const std::uint32_t id : test_spawned)
		{
			retire_creature(id, scripts::despawn_reason::cleared);
		}
		// A spawn that left the catalog no longer counts down; its live creatures stay until they die.
		const std::vector<creature_spawn_def>& spawns = m_creatures.spawns();
		std::erase_if(m_spawn_respawn_time, [&spawns](const std::pair<const int, double>& timer)
		{
			return std::none_of(spawns.begin(), spawns.end(),
			                    [&timer](const creature_spawn_def& spawn) { return spawn.id == timer.first; });
		});
		// So does a map whose random spawn rule left (HB-0391); its random creatures stay until they die.
		const std::vector<random_spawn_rule>& rules = m_creatures.random_spawns();
		std::erase_if(m_random_respawn_time, [&rules](const std::pair<const std::int64_t, double>& timer)
		{
			return std::none_of(rules.begin(), rules.end(),
			                    [&timer](const random_spawn_rule& rule) { return rule.map_id == timer.first; });
		});
		log::info("content: {} live creature(s) took their templates' new values ({} with a pool clamped, {} whose "
		          "look or swing speed changed, shown again to their observers); {} keep an old copy (template "
		          "gone); {} active spawn(s)",
		          refreshed, clamped, reannounce.size(), orphaned, spawns.size());
	}

	void world_runtime::reannounce_creatures(const std::unordered_set<std::uint32_t>& object_ids)
	{
		if (object_ids.empty())
		{
			return;
		}
		// Walked per observer, over what that observer knows: the cost follows the players, not the population.
		for (client_session& observer : m_clients)
		{
			if (!observer.entered)
			{
				continue;
			}
			std::vector<std::uint32_t> shown_again;
			for (const std::uint32_t known : observer.known_ids)
			{
				if (object_ids.contains(known))
				{
					shown_again.push_back(known);
				}
			}
			for (const std::uint32_t object_id : shown_again)
			{
				hb::shared::net::entity_vanished gone;
				gone.object_id = object_id;
				observer.conn.queue_message(gone.serialize());
				std::erase(observer.known_ids, object_id);
				// Told again at once when still in range, now with what entity_appeared carries after the reload.
				if (const npc* body = find_npc(object_id))
				{
					stream_to(observer, object_id, body->map_id, body->entity, body->internal_name,
					          hb::shared::net::entity_kind::creature, body->attack_delay_ms);
				}
			}
		}
	}

	void world_runtime::refresh_ground_items()
	{
		std::size_t moved = 0;
		std::size_t orphaned = 0;
		for (ground_item& item : m_ground_items)
		{
			const item_definition* def = m_items.definition_of(item.item_id);
			if (def == nullptr)
			{
				++orphaned; // every reader already skips an item with no definition; it despawns on its own clock
				continue;
			}
			if (item.display_id != def->display_id || item.item_name != def->item_name)
			{
				item.display_id = def->display_id;
				item.item_name = def->item_name;
				++moved;
			}
		}
		log::info("content: {} ground item(s) checked - {} re-resolved a display id or name, {} have no definition "
		          "any more",
		          m_ground_items.size(), moved, orphaned);
	}

	void world_runtime::refresh_inventories()
	{
		std::size_t resent = 0;
		for (client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue;
			}
			bool changed = false;
			bool wears = false;
			for (hb::shared::net::inventory_item& item : session.inventory)
			{
				const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
				if (def == nullptr)
				{
					continue;
				}
				wears |= item.location == location_equipped;
				const std::uint16_t durability_before = item.current_durability;
				// HB-0840 (F.3, F.8): a copy re-reads its affix, price and maximum from the current catalog; a row whose
				// affix was dropped clears its block here
				const bool refreshed = session.item_affixes.contains(item.id) || item.affix.affix_id != 0
				                           ? resolve_item_affix(session, item)
				                           : refresh_item_durability(item, def->max_durability);
				if (refreshed)
				{
					changed = true;
					if (item.current_durability != durability_before)
					{
						session.worn_item_row_ids.insert(item.id); // the durability flush writes the new value
					}
				}
			}
			if (wears)
			{
				// HB-0843: a reload that adds a group or lowers a limit sheds the worn extras to the bag (E.2 included)
				write_unit shed_unit = atomic_unit(unit_equip);
				if (shed_unique_worn(session, shed_unit) > 0)
				{
					enqueue_player_unit(session.character_id, std::move(shed_unit));
					changed = true;
				}
				session.special_items_stale = true; // a changed ability row is told again; the timer stays (HB-0868)
				session.ability_state_restored = true; // told as restored, not as an equip (HB-0869)
			}
			// HB-0843: the bag's copies past an owned group go home (after the shed, so a shed copy can go too)
			if (mail_unique_extras(session) > 0)
			{
				send_mail_unread(session);
				if (mailbox_in_reach(session))
				{
					send_mail_inbox(session);
				}
			}
			if (changed)
			{
				send_inventory_snapshot(session);
				++resent;
			}
			if (wears)
			{
				broadcast_equipment_change(session); // a worn piece's look and slot come from its definition
				// HB-0840 E.6: worn effects and affix values are rebuilt, and a lowered Critical +N clamps the pool
				invalidate_combat_profile(session);
				clamp_critical_strikes(session);
			}
		}
		log::info("content: {} inventory(ies) re-sent with a changed maximum durability or affix", resent);
	}

	void world_runtime::prune_known_spells()
	{
		std::size_t pruned = 0;
		for (client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue;
			}
			session.grants_stale = true; // a content push may change what a worn item grants (HB-0643)
			invalidate_combat_profile(session); // HB-0770: and its defense, block chance and effects
			pruned += std::erase_if(session.known_spells,
			                        [this](int spell_id) { return m_spells.definition_of(spell_id) == nullptr; });
		}
		log::info("content: {} known spell(s) left entered characters' books (their spell left the catalog)", pruned);
	}

	void world_runtime::close_npc_windows(const stale_npc_windows& stale)
	{
		std::size_t closed = 0;
		for (client_session& session : m_clients)
		{
			if (!session.entered || session.talk_npc_guid == 0)
			{
				continue;
			}
			const bool shows_old_rows = stale.conversations || (stale.item_shops && session.shop_id != 0) ||
			                            (stale.spell_shops && session.spell_shop_id != 0) ||
			                            (stale.item_shops && session.warehouse_offering_id != 0); // HB-0896: its stages
			if (shows_old_rows)
			{
				end_npc_interaction(session, true);
				++closed;
			}
		}
		if (closed != 0)
		{
			log::info("content: {} open NPC window(s) closed - they showed rows that were just replaced", closed);
		}
	}

	world_runtime::creature_refresh world_runtime::refresh_creature(npc& instance, const creature_template& tmpl,
	                                                                int min_sight_range_tiles)
	{
		// What entity_appeared told observers, before and after.
		const auto announced = [](const npc& subject)
		{
			return std::tuple(subject.entity.display_id(), subject.attack_delay_ms, subject.entity.get_faction(),
			                  subject.entity.is_invulnerable());
		};
		// A rolled value pulled into its template's range, whichever way the two bounds were authored.
		const auto into_range = [](int rolled, int low, int high)
		{ return std::clamp(rolled, std::min(low, high), std::max(low, high)); };

		const auto before = announced(instance);
		const int max_hp_before = instance.max_hp;
		const int max_mp_before = instance.max_mp;
		apply_creature_template(instance, tmpl, min_sight_range_tiles);
		instance.max_hp = into_range(instance.max_hp, tmpl.hp_min, tmpl.hp_max);
		instance.current_hp = std::min(instance.current_hp, instance.max_hp);
		instance.max_mp = into_range(instance.max_mp, tmpl.mp_min, tmpl.mp_max);
		instance.current_mp = std::min(instance.current_mp, instance.max_mp);
		instance.dodge = into_range(instance.dodge, tmpl.dodge_min, tmpl.dodge_max);

		creature_refresh refreshed;
		refreshed.reannounce = announced(instance) != before;
		refreshed.vitals_clamped = instance.max_hp != max_hp_before || instance.max_mp != max_mp_before;
		return refreshed;
	}

	bool world_runtime::refresh_item_durability(hb::shared::net::inventory_item& item, int max_durability)
	{
		const auto fresh_max = static_cast<std::uint16_t>(std::max(0, max_durability));
		if (item.max_durability == fresh_max)
		{
			return false;
		}
		// 0/0 reads as indestructible, so an item that just became wearable starts whole rather than broken.
		const bool was_indestructible = item.max_durability == 0;
		item.max_durability = fresh_max;
		item.current_durability = was_indestructible ? fresh_max : std::min(item.current_durability, fresh_max);
		return true;
	}

} // namespace hb::server
