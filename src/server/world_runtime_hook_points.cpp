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
			return scripts::spawn_cause::restored_after_reboot;
		case spawn_kind::boot_fresh:
			return scripts::spawn_cause::new_at_boot;
		case spawn_kind::respawn:
			return scripts::spawn_cause::respawn;
		case spawn_kind::random:
			return scripts::spawn_cause::random;
		case spawn_kind::summon:
			return scripts::spawn_cause::summon;
		case spawn_kind::placed:
			break;
		}
		return scripts::spawn_cause::placed_by_test;
	}

	scripts::delivery_kind world_runtime::delivery_kind_of(damage_delivery delivery)
	{
		switch (delivery)
		{
		case damage_delivery::melee:
			return scripts::delivery_kind::melee;
		case damage_delivery::arrow:
			return scripts::delivery_kind::arrow;
		case damage_delivery::spell:
			return scripts::delivery_kind::spell;
		case damage_delivery::field:
			return scripts::delivery_kind::field;
		case damage_delivery::status_tick:
			return scripts::delivery_kind::status_tick;
		case damage_delivery::other:
			break;
		}
		return scripts::delivery_kind::other;
	}

	scripts::unequip_reason world_runtime::unequip_reason_of(unequip_cause cause)
	{
		switch (cause)
		{
		case unequip_cause::requested:
			return scripts::unequip_reason::taken_off;
		case unequip_cause::displaced:
			return scripts::unequip_reason::replaced;
		case unequip_cause::broken:
			return scripts::unequip_reason::broken;
		case unequip_cause::load_fixup:
			return scripts::unequip_reason::broken_at_login;
		case unequip_cause::requirements_unmet:
			return scripts::unequip_reason::requirements_unmet;
		case unequip_cause::removed:
			break;
		}
		return scripts::unequip_reason::left_bag;
	}

	scripts::map_change_reason world_runtime::map_change_reason_of(map_change_reason reason)
	{
		switch (reason)
		{
		case map_change_reason::login:
			return scripts::map_change_reason::login;
		case map_change_reason::logout:
			return scripts::map_change_reason::logout;
		case map_change_reason::warp:
			return scripts::map_change_reason::warp;
		case map_change_reason::shutdown:
			break;
		}
		return scripts::map_change_reason::shutdown;
	}

	scripts::gold_from world_runtime::gold_from_of(gold_source source)
	{
		switch (source)
		{
		case gold_source::pickup:
			return scripts::gold_from::pickup;
		case gold_source::granted:
			return scripts::gold_from::granted;
		case gold_source::sale:
			break;
		}
		return scripts::gold_from::sale;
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

	scripts::disengage_reason world_runtime::disengage_reason_of(chase_drop_reason drop)
	{
		switch (drop)
		{
		case chase_drop_reason::concealed:
			return scripts::disengage_reason::hidden;
		case chase_drop_reason::leashed:
			return scripts::disengage_reason::beyond_owner_leash;
		case chase_drop_reason::strayed:
			return scripts::disengage_reason::beyond_own_leash;
		case chase_drop_reason::gave_up:
			return scripts::disengage_reason::no_path;
		case chase_drop_reason::keep:
		case chase_drop_reason::target_lost:
			break;
		}
		return scripts::disengage_reason::gone;
	}

	world_runtime::cast_target_rule world_runtime::cast_rule_of(scripts::spell_hits hits)
	{
		return hits == scripts::spell_hits::everyone ? cast_target_rule::everyone : cast_target_rule::faction;
	}

	world_runtime::worn_key_list world_runtime::worn_keys_of(const client_session& player)
	{
		worn_key_list worn;
		for (const hb::shared::net::inventory_item& item : player.inventory)
		{
			if (item.location == location_equipped && worn.count < worn.held.size())
			{
				worn.held[worn.count] = script_key_of(item);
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
			session.item_scripts->build_item(script_key_of(item), static_cast<int>(item.item_id));
		}
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::item_arrived,
		                 .cause = static_cast<int>(origin),
		                 .subject = item.id,
		                 .amount = static_cast<std::int64_t>(item.quantity),
		                 .map_id = session.map_id});
#endif
	}

	void world_runtime::on_item_departing(client_session& session, const hb::shared::net::inventory_item& item,
	                                      [[maybe_unused]] item_departure cause)
	{
		if (session.item_scripts != nullptr)
		{
			session.item_scripts->destroy_item(script_key_of(item));
		}
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::item_departing,
		                 .cause = static_cast<int>(cause),
		                 .subject = item.id,
		                 .amount = static_cast<std::int64_t>(item.quantity),
		                 .map_id = session.map_id});
#endif
	}

	void world_runtime::on_item_unequipped(client_session& session, const hb::shared::net::inventory_item& item,
	                                       unequip_cause cause)
	{
		static_cast<void>(fire_hook<scripts::hook_item_after_unequip>(
			held_item{.holder = session, .key = script_key_of(item)},
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_item_after_unequip{.context = context,
				                                        .player_id = session.entity.id(),
				                                        .item_key = script_key_of(item),
				                                        .item_type_id = static_cast<int>(item.item_id),
				                                        .reason = unequip_reason_of(cause)};
			}));
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::item_unequipped,
		                 .cause = static_cast<int>(cause),
		                 .subject = item.id,
		                 .amount = static_cast<std::int64_t>(item.quantity),
		                 .map_id = session.map_id});
#endif
	}

	std::int64_t world_runtime::on_gold_gaining(client_session& session, std::int64_t amount, gold_source source)
	{
		std::int64_t gained = amount;
		static_cast<void>(fire_hook<scripts::hook_player_on_gain_gold>(
			session, m_now_seconds,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_player_on_gain_gold{.context = context,
				                                         .player_id = session.entity.id(),
				                                         .source = gold_from_of(source),
				                                         .base_gold = amount,
				                                         .gold = gained};
			}));
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::gold_gaining,
		                 .cause = static_cast<int>(source),
		                 .subject = session.entity.id(),
		                 .amount = amount,
		                 .map_id = session.map_id});
#endif
		if (gained <= 0)
		{
			return 0;
		}
		// The caller asked the purse for `amount`; a raise past what it holds is refused, the asked amount stands. A
		// pickup moves the pile's own units and never makes more (HB-0887 F1): its raise is refused the same way.
		if (gained > amount && (source == gold_source::pickup || !gold_fits(session, gained)))
		{
			m_scripts.count_refused_answer(scripts::hook_id::player_on_gain_gold);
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
		static_cast<void>(fire_hook<scripts::hook_creature_after_spawn>(
			placed, now, [kind](const scripts::hook_context& context)
			{ return scripts::hook_creature_after_spawn{.context = context, .cause = spawn_cause_of(kind)}; }));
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
				m_scripts.build_item(script_key_of(item), static_cast<int>(item.item_id));
			}
			// HB-0794: world entry starts the statistics session (a crash's leftover one is closed on the writer first).
			session.statistics_session_id = m_statistics.begin(session.character_id, session.map_id, statistics_time::now());
		}
		else if (reason == map_change_reason::warp)
		{
			m_statistics.map_changed(session.character_id, session.map_id, statistics_time::now());
		}
		resend_own_ability_aura(session, m_now_seconds); // HB-0869: the client reset its aura on entry / map change
		static_cast<void>(fire_hook<scripts::hook_map_after_player_enter>(
			session.map_id, m_now_seconds,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_map_after_player_enter{.context = context,
				                                            .player_id = session.entity.id(),
				                                            .map_id = session.map_id,
				                                            .reason = map_change_reason_of(reason)};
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
		static_cast<void>(fire_hook<scripts::hook_map_after_player_leave>(
			session.map_id, m_now_seconds,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_map_after_player_leave{.context = context,
				                                            .player_id = session.entity.id(),
				                                            .map_id = session.map_id,
				                                            .reason = map_change_reason_of(reason)};
			}));
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::map_left,
		                 .cause = static_cast<int>(reason),
		                 .subject = session.entity.id(),
		                 .map_id = session.map_id});
#endif
		// HB-0794: leaving the world (logout, disconnect, shutdown) ends the statistics session; a warp does not.
		if (reason == map_change_reason::logout || reason == map_change_reason::shutdown)
		{
			// Its own session only: a second connection of the character never ends the live one.
			m_statistics.end(session.character_id, session.statistics_session_id, statistics_time::now());
			session.statistics_session_id = 0;
			// The Statistics tab's pushes end with the world, and a re-entry on this connection starts them afresh.
			session.statistics_subscribed = false;
			session.statistics_owed = false;
			session.statistics_sent_revision = 0;
			session.statistics_sent_at = -1.0;
		}
	}

	void world_runtime::on_boot_done(double now)
	{
		static_cast<void>(fire_hook<scripts::hook_world_after_boot>(
			now, [](const scripts::hook_context& context) { return scripts::hook_world_after_boot{.context = context}; }));
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::boot_done});
#endif
	}

	void world_runtime::on_shutdown()
	{
		static_cast<void>(fire_hook<scripts::hook_world_before_shutdown>(
			m_now_seconds,
			[](const scripts::hook_context& context) { return scripts::hook_world_before_shutdown{.context = context}; }));
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::shutdown});
#endif
	}

	void world_runtime::on_world_second(double now)
	{
		static_cast<void>(fire_hook<scripts::hook_world_every_second>(
			now,
			[](const scripts::hook_context& context)
			{
				return scripts::hook_world_every_second{
					.context = context,
					.unix_seconds = hb::shared::util::to_db(hb::shared::util::now_unix_seconds())};
			}));
#ifdef DEF_CLAUDE_TESTING
		note_fire_point({.point = fire_point::world_second});
#endif
	}

	void world_runtime::step_world_second(double now)
	{
		if (now - m_last_world_second_seconds < world_second_interval_seconds)
		{
			return;
		}
		on_world_second(now);
		m_last_world_second_seconds = now;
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
				held.push_back({.item_key = script_key_of(item), .item_id = static_cast<int>(item.item_id)});
			}
		}
		static_cast<void>(m_scripts.relink_items(held));
	}
} // namespace hb::server
