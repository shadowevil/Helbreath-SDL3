#include "world_runtime.h"

#include "shared/util/unix_time.h"

#include <cstdint>
#include <vector>

// The world runtime's script hook fire points (HB-0395): one named point per hook, each passed once with its cause.
// The points that begin and end an entity build and tear down its script instances (wave 2) and fire their hooks
// (wave 3); the self-test probe hears every point. Members declared in world_runtime.h.

namespace hb::server
{

	// --- the game's enums as the hook structs carry them ---

	scripts::spawn_cause world_runtime::spawn_cause_of(spawn_kind kind)
	{
		switch (kind)
		{
		case spawn_kind::resumed:
			return scripts::spawn_cause::resumed;
		case spawn_kind::boot_fresh:
			return scripts::spawn_cause::boot_fresh;
		case spawn_kind::respawn:
			return scripts::spawn_cause::respawn;
		case spawn_kind::random:
			return scripts::spawn_cause::random;
		case spawn_kind::summon:
			return scripts::spawn_cause::summon;
		case spawn_kind::placed:
			break;
		}
		return scripts::spawn_cause::placed;
	}

	scripts::damage_kind world_runtime::damage_kind_of(damage_delivery delivery)
	{
		switch (delivery)
		{
		case damage_delivery::melee:
			return scripts::damage_kind::melee;
		case damage_delivery::arrow:
			return scripts::damage_kind::arrow;
		case damage_delivery::spell:
			return scripts::damage_kind::spell;
		case damage_delivery::field:
			return scripts::damage_kind::field;
		case damage_delivery::status_tick:
			return scripts::damage_kind::status_tick;
		case damage_delivery::other:
			break;
		}
		return scripts::damage_kind::other;
	}

	scripts::unequip_reason world_runtime::unequip_reason_of(unequip_cause cause)
	{
		switch (cause)
		{
		case unequip_cause::requested:
			return scripts::unequip_reason::requested;
		case unequip_cause::displaced:
			return scripts::unequip_reason::displaced;
		case unequip_cause::broken:
			return scripts::unequip_reason::broken;
		case unequip_cause::load_fixup:
			return scripts::unequip_reason::load_fixup;
		case unequip_cause::removed:
			break;
		}
		return scripts::unequip_reason::removed;
	}

	scripts::map_change world_runtime::map_change_of(map_change_reason reason)
	{
		switch (reason)
		{
		case map_change_reason::login:
			return scripts::map_change::login;
		case map_change_reason::logout:
			return scripts::map_change::logout;
		case map_change_reason::warp:
			return scripts::map_change::warp;
		case map_change_reason::shutdown:
			break;
		}
		return scripts::map_change::shutdown;
	}

	scripts::gold_from world_runtime::gold_from_of(gold_source source)
	{
		return source == gold_source::pickup ? scripts::gold_from::pickup : scripts::gold_from::sale;
	}

	scripts::pool_kind world_runtime::pool_kind_of(hb::shared::game::stat_pool pool)
	{
		switch (pool)
		{
		case hb::shared::game::stat_pool::mp:
			return scripts::pool_kind::mp;
		case hb::shared::game::stat_pool::sp:
			return scripts::pool_kind::sp;
		case hb::shared::game::stat_pool::hp:
		case hb::shared::game::stat_pool::none:
			break;
		}
		return scripts::pool_kind::hp;
	}

	scripts::target_lost_reason world_runtime::target_lost_of(chase_drop_reason drop)
	{
		switch (drop)
		{
		case chase_drop_reason::concealed:
			return scripts::target_lost_reason::concealed;
		case chase_drop_reason::leashed:
			return scripts::target_lost_reason::leashed;
		case chase_drop_reason::strayed:
			return scripts::target_lost_reason::strayed;
		case chase_drop_reason::gave_up:
			return scripts::target_lost_reason::gave_up;
		case chase_drop_reason::keep:
		case chase_drop_reason::target_lost:
			break;
		}
		return scripts::target_lost_reason::target_lost;
	}

	world_runtime::cast_target_rule world_runtime::cast_rule_of(scripts::cast_target_rule rule)
	{
		return rule == scripts::cast_target_rule::everyone ? cast_target_rule::everyone : cast_target_rule::faction;
	}

	world_runtime::worn_guid_list world_runtime::worn_guids_of(const client_session& player)
	{
		worn_guid_list worn;
		for (const hb::shared::net::inventory_item& item : player.inventory)
		{
			if (item.location == location_equipped && worn.count < worn.held.size())
			{
				worn.held[worn.count] = item.guid;
				++worn.count;
			}
		}
		return worn;
	}

	// --- the points ---

	void world_runtime::on_item_arrived(client_session& session, const hb::shared::net::inventory_item& item,
	                                    [[maybe_unused]] item_origin origin)
	{
		if (session.item_scripts != nullptr)
		{
			session.item_scripts->build_item(item.guid, static_cast<int>(item.item_id));
		}
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::item_arrived,
		                 .cause = static_cast<int>(origin),
		                 .subject = item.guid,
		                 .amount = static_cast<std::int64_t>(item.quantity),
		                 .map_id = session.map_id});
#endif
	}

	void world_runtime::on_item_departing(client_session& session, const hb::shared::net::inventory_item& item,
	                                      [[maybe_unused]] item_departure cause)
	{
		if (session.item_scripts != nullptr)
		{
			session.item_scripts->destroy_item(item.guid);
		}
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::item_departing,
		                 .cause = static_cast<int>(cause),
		                 .subject = item.guid,
		                 .amount = static_cast<std::int64_t>(item.quantity),
		                 .map_id = session.map_id});
#endif
	}

	void world_runtime::on_item_unequipped(client_session& session, const hb::shared::net::inventory_item& item,
	                                       unequip_cause cause)
	{
		static_cast<void>(fire_item_hook<scripts::item_unequipped>(
			session, item.guid,
			[&](const scripts::hook_context& context)
			{
				return scripts::item_unequipped{.context = context,
				                                .player_id = session.entity.id(),
				                                .item_guid = item.guid,
				                                .item_id = static_cast<int>(item.item_id),
				                                .reason = unequip_reason_of(cause)};
			}));
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::item_unequipped,
		                 .cause = static_cast<int>(cause),
		                 .subject = item.guid,
		                 .amount = static_cast<std::int64_t>(item.quantity),
		                 .map_id = session.map_id});
#endif
	}

	std::int64_t world_runtime::on_gold_gaining(client_session& session, std::int64_t amount, gold_source source)
	{
		std::int64_t gained = amount;
		const scripts::hook_flow flow = fire_player_hook<scripts::player_gold_gaining>(
			session, m_now_seconds,
			[&](const scripts::hook_context& context)
			{
				return scripts::player_gold_gaining{.context = context,
				                                    .player_id = session.entity.id(),
				                                    .source = gold_from_of(source),
				                                    .base_amount = amount,
				                                    .amount = gained};
			});
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::gold_gaining,
		                 .cause = static_cast<int>(source),
		                 .subject = session.entity.id(),
		                 .amount = amount,
		                 .map_id = session.map_id});
#endif
		if (flow == scripts::hook_flow::stop || gained <= 0)
		{
			return 0;
		}
		// The caller asked the purse for `amount`; a raise past what it holds is refused, the asked amount stands.
		if (gained > amount && !gold_fits(session, gained))
		{
			m_scripts.count_refusal(scripts::hook_id::player_gold_gaining);
			return amount;
		}
		return gained;
	}

	void world_runtime::on_creature_rolled(npc& instance, spawn_kind kind)
	{
		// Modifier selection (plan creature_scripting 2c): picked here, built into its instance at add_npc.
		if (const creature_template* tmpl = m_creatures.template_of(instance.creature_id))
		{
			instance.modifier = m_scripts.pick_modifier(instance, *tmpl, kind == spawn_kind::summon);
		}
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::creature_rolled,
		                 .cause = static_cast<int>(kind),
		                 .subject = instance.entity.id(),
		                 .map_id = instance.map_id});
#endif
	}

	void world_runtime::on_creature_spawned(npc& placed, spawn_kind kind, double now)
	{
		m_scripts.build_creature(placed, kind == spawn_kind::resumed);
		// Before the first appear packet, so a subtitle set here rides in it.
		static_cast<void>(fire_creature_hook<scripts::creature_spawned>(
			placed, now, [kind](const scripts::hook_context& context)
			{ return scripts::creature_spawned{.context = context, .cause = spawn_cause_of(kind)}; }));
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::creature_spawned,
		                 .cause = static_cast<int>(kind),
		                 .subject = placed.entity.id(),
		                 .map_id = placed.map_id});
#endif
	}

	void world_runtime::on_map_entered(client_session& session, map_change_reason reason)
	{
		// At login the bag it entered with gets its item instances; from here on each arrival builds its own.
		if (reason == map_change_reason::login)
		{
			session.item_scripts = &m_scripts;
			for (const hb::shared::net::inventory_item& item : session.inventory)
			{
				m_scripts.build_item(item.guid, static_cast<int>(item.item_id));
			}
		}
		static_cast<void>(fire_map_hook<scripts::map_player_entered>(
			session.map_id, m_now_seconds,
			[&](const scripts::hook_context& context)
			{
				return scripts::map_player_entered{.context = context,
				                                   .player_id = session.entity.id(),
				                                   .map_id = session.map_id,
				                                   .reason = map_change_of(reason)};
			}));
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::map_entered,
		                 .cause = static_cast<int>(reason),
		                 .subject = session.entity.id(),
		                 .map_id = session.map_id});
#endif
	}

	void world_runtime::on_map_left(client_session& session, map_change_reason reason)
	{
		// The session still names the map it is leaving.
		static_cast<void>(fire_map_hook<scripts::map_player_left>(
			session.map_id, m_now_seconds,
			[&](const scripts::hook_context& context)
			{
				return scripts::map_player_left{.context = context,
				                                .player_id = session.entity.id(),
				                                .map_id = session.map_id,
				                                .reason = map_change_of(reason)};
			}));
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::map_left,
		                 .cause = static_cast<int>(reason),
		                 .subject = session.entity.id(),
		                 .map_id = session.map_id});
#endif
	}

	void world_runtime::on_boot_done(double now)
	{
		static_cast<void>(fire_global_hook<scripts::global_boot_done>(
			now, [](const scripts::hook_context& context) { return scripts::global_boot_done{.context = context}; }));
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::boot_done});
#endif
	}

	void world_runtime::on_shutdown()
	{
		static_cast<void>(fire_global_hook<scripts::global_shutdown>(
			m_now_seconds,
			[](const scripts::hook_context& context) { return scripts::global_shutdown{.context = context}; }));
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::shutdown});
#endif
	}

	void world_runtime::on_global_tick(double now)
	{
		static_cast<void>(fire_global_hook<scripts::global_tick>(
			now,
			[](const scripts::hook_context& context)
			{
				return scripts::global_tick{
					.context = context,
					.server_time = hb::shared::util::to_db(hb::shared::util::now_unix_seconds())};
			}));
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::global_tick});
#endif
	}

	void world_runtime::step_global_tick(double now)
	{
		if (now - m_last_global_tick_seconds < global_tick_interval_seconds)
		{
			return;
		}
		on_global_tick(now);
		m_last_global_tick_seconds = now;
	}

	void world_runtime::announce_shutdown()
	{
		on_shutdown();
		for (client_session& session : m_clients)
		{
			if (session.entered)
			{
				on_map_left(session, map_change_reason::shutdown);
			}
		}
	}

	void world_runtime::relink_item_scripts()
	{
		std::vector<scripts::script_host::live_item> held;
		for (const client_session& session : m_clients)
		{
			if (session.item_scripts == nullptr)
			{
				continue;
			}
			for (const hb::shared::net::inventory_item& item : session.inventory)
			{
				held.push_back({.guid = item.guid, .item_id = static_cast<int>(item.item_id)});
			}
		}
		static_cast<void>(m_scripts.relink_items(held));
	}
} // namespace hb::server
