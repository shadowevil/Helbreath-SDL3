#include "world_runtime.h"

#include "shared/game/dialogue.h"
#include "shared/game/item.h"
#include "shared/game/relationship.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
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
} // namespace hb::server
