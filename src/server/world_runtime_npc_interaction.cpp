#include "world_runtime.h"
#include "persistence_player.h"

#include "shared/game/dialogue.h"
#include "shared/game/item.h"
#include "shared/game/relationship.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string_view>
#include <vector>

// The world runtime's NPC dialogue and click-to-use game objects.
// Members declared in world_runtime.h.

namespace hb::server
{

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
		interrupt_gathering(session); // an NPC click ends a herb pick (HB-0815)
		npc* target = find_npc(request.npc_ucid);
		if (target == nullptr || target->dead || target->map_id != session.map_id)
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
		session.talk_npc_ucid = request.npc_ucid;
		session.talk_node_id = 0; // 0 = the offering menu
		hb::shared::net::npc_interact_open open;
		open.npc_ucid = request.npc_ucid;
		open.greeting_id = static_cast<std::uint32_t>(rolled.id);
		session.conn.queue_message(open.serialize());
	}

	void world_runtime::handle_npc_offering(client_session& session,
	                                        const hb::shared::net::npc_offering_request& request)
	{
		namespace game = hb::shared::game;
		if (session.talk_npc_ucid == 0 || session.talk_npc_ucid != request.npc_ucid)
		{
			return; // no open conversation with that NPC
		}
		npc* target = find_npc(request.npc_ucid);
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
		if (found->kind == static_cast<int>(game::offering_kind::citizenship))
		{
			handle_citizenship_request(session, *target);
			return;
		}
		if (found->kind == static_cast<int>(game::offering_kind::engagement))
		{
			handle_engagement_request(session, *target, hb::shared::util::to_db(hb::shared::util::now_unix_seconds()));
			return;
		}
		if (found->kind == static_cast<int>(game::offering_kind::path_choice))
		{
			return; // HB-0629: the client opens the path dialog from the cache; the choice is path_choice_request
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
		state.npc_ucid = request.npc_ucid;
		state.node_id = session.talk_node_id;
		session.conn.queue_message(state.serialize());
	}

	std::optional<hb::shared::game::faction> world_runtime::town_of_map(std::int64_t map_id) const
	{
		if (map_id == m_aresden_home_map_id)
		{
			return hb::shared::game::faction::aresden;
		}
		if (map_id == m_elvine_home_map_id)
		{
			return hb::shared::game::faction::elvine;
		}
		for (const std::int64_t exit_map : m_maps.dest_maps_of(map_id))
		{
			if (exit_map == m_aresden_home_map_id)
			{
				return hb::shared::game::faction::aresden;
			}
			if (exit_map == m_elvine_home_map_id)
			{
				return hb::shared::game::faction::elvine;
			}
		}
		return std::nullopt;
	}

	void world_runtime::handle_citizenship_request(client_session& session, const npc& officer)
	{
		namespace game = hb::shared::game;
		using hb::shared::net::notice_code;
		const auto refuse = [&](notice_code code, std::string_view why)
		{
			send_action_notice(session, code);
			log::info("citizenship: '{}' (character {}) REFUSED at officer {} - {}", session.name, session.character_id,
			          officer.entity.id(), why);
		};
		if (session.entity.get_faction() != game::faction::traveler)
		{
			refuse(notice_code::not_traveler, "already a citizen");
			return;
		}
		if (session.stats.level < game::traveler_level_cap)
		{
			refuse(notice_code::below_level_cap, std::format("level {} below the cap", session.stats.level));
			return;
		}
		if (!officer_in_reach(session, officer))
		{
			refuse(notice_code::officer_out_of_range, "out of reach");
			return;
		}
		const std::optional<game::faction> town = town_of_map(officer.map_id);
		if (!town.has_value())
		{
			refuse(notice_code::no_hall_town, std::format("map {} leads to no faction town", officer.map_id));
			return;
		}
		session.entity.set_faction(*town);
		// A new citizen starts civilian (user rule, HB-0519); engagement_changed_at stays unset, so enlisting is open.
		session.entity.set_engagement(game::engagement::civilian);
		write_unit unit = atomic_unit(unit_citizenship);
		unit.ops.push_back(character_row_update(
			session.character_id, {{"faction", static_cast<std::int64_t>(*town)},
			                       {"engagement", static_cast<std::int64_t>(game::engagement::civilian)}}));
		enqueue_player_unit(session.character_id, std::move(unit));
		broadcast_status(session); // the player and every observer read the new faction
		// The banked experience counts again now that the cap is lifted.
		if (settle_level(session))
		{
			send_experience(session);
			send_stats_updated(session);
		}
		send_action_notice(session, notice_code::citizenship_granted);
		end_npc_interaction(session, true);
		log::info("citizenship: '{}' (character {}) became a citizen of faction {} at officer {}", session.name,
		          session.character_id, static_cast<int>(*town), officer.entity.id());
	}

	bool world_runtime::officer_in_reach(const client_session& session, const npc& officer)
	{
		const int distance = hb::shared::game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(),
		                                                          officer.entity.tile_x(), officer.entity.tile_y());
		return officer.map_id == session.map_id && distance <= hb::shared::game::npc_interaction_range_tiles;
	}

	void world_runtime::handle_engagement_request(client_session& session, const npc& officer, std::int64_t now_unix)
	{
		namespace game = hb::shared::game;
		using hb::shared::net::notice_code;
		constexpr std::int64_t seconds_per_minute = 60;
		const auto refuse = [&](notice_code code, std::string_view why)
		{
			send_action_notice(session, code);
			log::info("engagement: '{}' (character {}) REFUSED at officer {} - {}", session.name, session.character_id,
			          officer.entity.id(), why);
		};
		if (!officer_in_reach(session, officer))
		{
			refuse(notice_code::officer_out_of_range, "out of reach");
			return;
		}
		const std::optional<game::faction> town = town_of_map(officer.map_id);
		if (session.entity.get_faction() == game::faction::traveler || !town.has_value() ||
		    *town != session.entity.get_faction())
		{
			refuse(notice_code::not_hall_citizen, "not a citizen of this hall's town");
			return;
		}
		const std::int64_t cooldown_seconds =
			static_cast<std::int64_t>(std::max(0, m_city_hall_tuning.switch_cooldown_minutes)) * seconds_per_minute;
		if (session.engagement_changed_at.has_value() && now_unix - *session.engagement_changed_at < cooldown_seconds)
		{
			refuse(notice_code::switch_cooldown, "switched too recently");
			return;
		}
		const bool to_combatant = session.entity.get_engagement() == game::engagement::civilian;
		if (!to_combatant && session.entity.get_criminal_count() > 0)
		{
			refuse(notice_code::criminal_cannot_return, "a criminal may not return to civilian");
			return;
		}
		const game::engagement next = to_combatant ? game::engagement::combatant : game::engagement::civilian;
		session.entity.set_engagement(next);
		session.engagement_changed_at = now_unix;
		write_unit unit = atomic_unit(unit_engagement_switch);
		unit.ops.push_back(character_row_update(session.character_id,
		                                        {{"engagement", static_cast<std::int64_t>(next)},
		                                         {"engagement_changed_at", now_unix}}));
		enqueue_player_unit(session.character_id, std::move(unit));
		broadcast_status(session); // entity_status_changed: the relationship colour and attack gate on every client
		send_action_notice(session, to_combatant ? notice_code::enlisted_combatant : notice_code::returned_civilian);
		end_npc_interaction(session, true);
		log::info("engagement: '{}' (character {}) is now {}", session.name, session.character_id,
		          to_combatant ? "a combatant" : "a civilian");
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
		if (session.talk_npc_ucid == 0 || session.talk_npc_ucid != request.npc_ucid ||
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
			follow_talk_branch(session, request.npc_ucid, *found);
			break;
		case game::talk_action::close:
			end_npc_interaction(session, true);
			break;
		default:
			break; // unknown action value (future authoring): ignore rather than guess
		}
	}

	void world_runtime::follow_talk_branch(client_session& session, std::uint32_t npc_ucid,
	                                       const npc_talk_choice& choice)
	{
		if (choice.next_node_id == 0 || m_dialogue.node_of(choice.next_node_id) == nullptr)
		{
			return; // a branch with no (valid) target: authoring hole, ignore the click
		}
		session.talk_node_id = static_cast<std::uint32_t>(choice.next_node_id);
		hb::shared::net::npc_talk_state state;
		state.npc_ucid = npc_ucid;
		state.node_id = session.talk_node_id;
		session.conn.queue_message(state.serialize());
	}

	void world_runtime::handle_npc_leave(client_session& session, const hb::shared::net::npc_leave_request& request)
	{
		if (session.talk_npc_ucid != 0 && session.talk_npc_ucid == request.npc_ucid)
		{
			end_npc_interaction(session, true);
		}
	}

	void world_runtime::end_npc_interaction(client_session& session, bool notify)
	{
		if (session.talk_npc_ucid == 0)
		{
			return;
		}
		close_warehouse(session, notify); // HB-0896: the warehouse lives inside the interaction (warehouse_closed first)
		if (notify)
		{
			hb::shared::net::npc_interact_end end;
			end.npc_ucid = session.talk_npc_ucid;
			session.conn.queue_message(end.serialize());
		}
		session.talk_npc_ucid = 0;
		session.talk_node_id = 0;
		session.shop_id = 0; // an open shop lives inside the interaction; ending it closes the shop too
		session.spell_shop_id = 0; // and so does an open spell shop
	}

	void world_runtime::end_npc_interactions_with(std::uint32_t npc_ucid)
	{
		for (client_session& client : m_clients)
		{
			if (client.entered && client.talk_npc_ucid == npc_ucid)
			{
				end_npc_interaction(client, true);
			}
		}
	}

	void world_runtime::enforce_npc_interaction_range(client_session& session)
	{
		if (session.talk_npc_ucid == 0)
		{
			return;
		}
		static_cast<void>(in_range_interaction_partner(session)); // ends the conversation when out of earshot
	}

	const npc* world_runtime::in_range_interaction_partner(client_session& session)
	{
		namespace game = hb::shared::game;
		const npc* target = find_npc(session.talk_npc_ucid);
		if (target == nullptr || target->dead || target->map_id != session.map_id)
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
		const map_object_instance* object = m_maps.object_on(session.map_id, request.object_id);
		if (object == nullptr || !known_contains(session.known_object_ids, request.object_id))
		{
			log::debug("object use: '{}' named object {}, unknown or never streamed to it (dropped)", session.name,
			           request.object_id);
			return;
		}
		const gameobject_definition* definition = m_maps.gameobject_of(object->gameobject_id);
		// HB-0815: a herb plant is picked, not used: the gather has its own gates (world_runtime_herbs.cpp)
		if (definition != nullptr && definition->herb_id.has_value())
		{
			handle_herb_gather_start(session, *object, now);
			return;
		}
		interrupt_gathering(session); // any other object click ends a herb pick
		if (definition == nullptr || object->felled || !definition->interactive()) // a felled tree is streamed as a stump
		{
			log::debug("object use: '{}' clicked object {} (type {}), which is not interactive (dropped)", session.name,
			           request.object_id, object->gameobject_id);
			return;
		}
		if (session.station_locked && session.dialog_object_id == request.object_id)
		{
			return; // that station is already open: a re-click never re-sends the dialog mid-craft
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
		// a station opens only for those who learned its profession (HB-0661)
		if (!station_open_allowed(session, *definition))
		{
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
		session.station_locked = definition->station.has_value(); // a station use locks movement (HB-0661)
		hb::shared::net::object_dialog_open open;
		open.object_id = request.object_id;
		open.dialog_kind = static_cast<std::uint8_t>(*definition->dialog_kind());
		session.conn.queue_message(open.serialize());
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
		// a station window's end drops the craft in hand (nothing consumed) before the window closes (HB-0661)
		if (session.cook.has_value())
		{
			if (notify)
			{
				stop_cooking(session, hb::shared::net::cook_state::cancelled, std::nullopt);
			}
			else
			{
				session.cook.reset();
			}
		}
		if (notify)
		{
			hb::shared::net::object_dialog_end end;
			end.object_id = session.dialog_object_id;
			end.reason = static_cast<std::uint8_t>(reason);
			session.conn.queue_message(end.serialize());
		}
		session.dialog_object_id = 0;
		session.station_locked = false; // and frees the player
	}

	void world_runtime::enforce_object_dialog_range(client_session& session)
	{
		namespace game = hb::shared::game;
		if (session.dialog_object_id == 0)
		{
			return;
		}
		const map_object_instance* object = m_maps.object_on(session.map_id, session.dialog_object_id);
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
} // namespace hb::server
