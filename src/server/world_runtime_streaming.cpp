#include "world_runtime.h"

#include "shared/game/relationship.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <unordered_set>
#include <vector>

// The world runtime's interest and streaming: who sees what, enter / leave / move broadcasts.
// Members declared in world_runtime.h.

namespace hb::server
{

	bool world_runtime::within_interest(std::int64_t map_a, int ax, int ay, std::int64_t map_b, int bx,
	                                    int by) const
	{
		if (map_a == no_map_id || map_a != map_b)
		{
			return false;
		}
		return hb::shared::game::chebyshev_distance(ax, ay, bx, by) <= aoi_radius_tiles;
	}

	bool world_runtime::stream_to(client_session& observer, std::uint32_t subject_id,
	                              std::int64_t subject_map_id, const hb::shared::game::entity& subject,
	                              const std::string& subject_name, hb::shared::net::entity_kind kind,
	                              int attack_delay_ms)
	{
		const bool already_known =
			stream_entity_to(observer, subject_id, subject_map_id, subject, subject_name, kind, attack_delay_ms);
		if (m_pets_out != 0 && kind == hb::shared::net::entity_kind::player)
		{
			reconcile_pet_view(observer, subject_id);
		}
		return already_known;
	}

	bool world_runtime::stream_entity_to(client_session& observer, std::uint32_t subject_id,
	                                     std::int64_t subject_map_id, const hb::shared::game::entity& subject,
	                                     const std::string& subject_name, hb::shared::net::entity_kind kind,
	                                     int attack_delay_ms)
	{
		// Invisibility is a range test (spells.md 4.50 item 20): a concealed subject is simply out of range, so
		// there is no wire flag for a modified client to ignore. Hot path: concealed_from early-outs on an empty set.
		const bool in_range = within_interest(observer.map_id, observer.entity.tile_x(),
		                                      observer.entity.tile_y(), subject_map_id, subject.tile_x(),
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
			message.protection = static_cast<std::uint8_t>((
				subject.is_invulnerable() ? hb::shared::net::entity_protection_keeper : 0) |
				(subject.is_player_proof() ? hb::shared::net::entity_protection_player_proof : 0));
			const auto* as_player = dynamic_cast<const hb::shared::game::player*>(&subject);
			if (as_player != nullptr)
			{
				message.engagement = static_cast<std::uint8_t>(as_player->get_engagement());
				message.criminal_count = as_player->get_criminal_count();
			}
			// Players carry their worn equipment; the dead flag lets an observer arriving after the kill see a corpse.
			if (kind == hb::shared::net::entity_kind::player)
			{
				if (client_session* owner = find_session(subject_id))
				{
					message.dead = owner->dead ? 1 : 0;
					message.worn = build_worn(*owner);
					message.worn_glow = build_worn_glow(*owner); // HB-0858 W.5
					message.ability_aura = ability_aura_of(*owner, m_now_seconds); // HB-0869
					owner->ability_aura_sent = message.ability_aura; // a viewer now holds it, so its end must be broadcast
					message.worn_set_visual = static_cast<std::uint8_t>(worn_set_bonus(*owner).persistent_visual);
					message.gm_mode = announced_gm_mode(*owner);
				}
			}
			else if (const npc* body = find_npc(subject_id))
			{
				message.dead = body->dead ? 1 : 0;
				// Creatures send the template id, never the name: the client localizes it from its creatures cache.
				message.creature_id = static_cast<std::uint16_t>(body->creature_id);
				message.name.clear();
				// Its script subtitle lines (HB-0395), as far as the clients' cache already holds them.
				message.subtitles = m_script_text.appear_lines(subject_id);
				// A summon names its owner's current object id, 0 while the owner is offline (HB-0401).
				if (body->is_summon())
				{
					message.summon_flags = hb::shared::net::entity_summon_summoned;
					const client_session* summoner = find_session_by_character(body->summoner_character_id);
					message.summoner_id = summoner != nullptr ? summoner->entity.id() : 0;
					// HB-0430: the owner's name for all; the countdown for the owner alone.
					if (summoner != nullptr)
					{
						message.summoner_name = summoner->name;
					}
					if (observer.character_id == body->summoner_character_id)
					{
						message.summon_remaining_ms = summon_remaining_ms(*body, m_now_seconds);
					}
				}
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
				note_bobber_on_appear(observer, subject_id); // a line already out joins the next bobber bundle (HB-0715)
				note_herb_motion_on_appear(observer, subject_id); // and a held pick-up its next motion bundle (HB-0815)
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
	}

	void world_runtime::restream_subject(std::uint32_t subject_id)
	{
		// Reconcile every observer against the subject, player or creature (a concealed guard is legal data).
		if (const client_session* owner = find_session(subject_id))
		{
			const std::int64_t map = owner->map_id;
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
				stream_to(observer, subject_id, body->map_id, body->entity, body->internal_name,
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

	void world_runtime::broadcast_motion_to_observers_of(const hb::shared::net::motion_entry& entry)
	{
		for (client_session& observer : m_clients)
		{
			// a session never appears in its OWN known_ids, so the subject itself is skipped by the same test
			if (observer.entered && known_contains(observer.known_ids, entry.object_id))
			{
				queue_motion(observer.conn, entry);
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
			if (stream_to(other, mover_id, mover.map_id, mover.entity, mover.name,
			              hb::shared::net::entity_kind::player))
			{
				queue_entity_moved(other.conn, mover_id, mover.entity);
			}
			// the mover's own view of the (stationary) other player: appeared / vanished on a range change
			stream_to(mover, other.entity.id(), other.map_id, other.entity, other.name,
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
				stream_to(mover, id, other->map_id, other->entity, other->internal_name,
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
		hb::shared::net::motion_entry stop;
		stop.kind = hb::shared::net::motion_kind::stop;
		stop.object_id = mover.entity.id();
		// the mover already knows it stopped (it never predicted a further step), so this is observers only
		broadcast_motion_to_observers_of(stop);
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
			if (stream_to(observer, subject_id, subject.map_id, subject.entity, subject.internal_name,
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
		hb::shared::net::motion_entry stop;
		stop.kind = hb::shared::net::motion_kind::stop;
		stop.object_id = subject.entity.id();
		broadcast_motion_to_observers_of(stop);
	}

	void world_runtime::announce_enter(client_session& newcomer)
	{
		for (client_session& other : m_clients)
		{
			if (&other == &newcomer || !other.entered)
			{
				continue;
			}
			stream_to(newcomer, other.entity.id(), other.map_id, other.entity, other.name,
			          hb::shared::net::entity_kind::player);
			stream_to(other, newcomer.entity.id(), newcomer.map_id, newcomer.entity, newcomer.name,
			          hb::shared::net::entity_kind::player);
		}
		// an arrival wakes what it lands near, before it is shown anything
		wake_creatures_near(newcomer, m_now_seconds);
		for (const std::uint32_t id : m_activity.roster_of(newcomer.map_id))
		{
			if (const npc* other = find_npc(id))
			{
				stream_to(newcomer, id, other->map_id, other->entity, other->internal_name,
				          hb::shared::net::entity_kind::creature, other->attack_delay_ms);
			}
		}
		stream_objects(newcomer);
		stream_teleports(newcomer);
		stream_ground_items(newcomer);
		stream_ground_fields(newcomer);
		// The newcomer's own pet: a session never streams itself, and a warp cleared what it knew.
		if (newcomer.pet.object_id != 0 && !known_contains(newcomer.known_ids, newcomer.pet.object_id))
		{
			show_pet(newcomer, newcomer);
		}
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
			if (spawn.map_id != observer.map_id)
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
		m_maps.objects_streamed_to(observer.map_id, observer.entity.tile_x(), observer.entity.tile_y(), in_range);

		// appeared: in range now, not yet known
		std::unordered_set<std::uint32_t> in_range_ids;
		in_range_ids.reserve(in_range.size());
		std::vector<std::uint32_t> placed_appeared; // HB-0660: their lifetimes follow the appear batch
		for (const map_object_instance& object : in_range)
		{
			in_range_ids.insert(object.object_id);
			const bool known = known_contains(observer.known_object_ids, object.object_id);
			const bool known_felled = known_contains(observer.known_felled_object_ids, object.object_id);
			if (known && known_felled == object.felled)
			{
				continue;
			}
			if (!known && m_placed_objects.contains(object.object_id))
			{
				placed_appeared.push_back(object.object_id);
			}
			hb::shared::net::object_appeared message;
			message.object_id = object.object_id;
			message.display_id = object.display_id;
			message.x = static_cast<std::int16_t>(object.x);
			message.y = static_cast<std::int16_t>(object.y);
			message.gameobject_id = static_cast<std::uint32_t>(object.gameobject_id);
			message.felled = static_cast<std::uint8_t>(object.felled); // HB-0750: the same id again re-flags a known tree
			observer.conn.queue_message(message.serialize());
			if (!known)
			{
				observer.known_object_ids.push_back(object.object_id);
			}
			if (object.felled)
			{
				observer.known_felled_object_ids.push_back(object.object_id);
			}
			else
			{
				std::erase(observer.known_felled_object_ids, object.object_id);
			}
		}
		if (!placed_appeared.empty())
		{
			send_placed_lifetimes(observer, placed_appeared);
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
			std::erase(observer.known_felled_object_ids, id);
			observer.known_object_ids[i] = observer.known_object_ids.back();
			observer.known_object_ids.pop_back();
		}
	}

	void world_runtime::stream_teleports(client_session& observer)
	{
		std::vector<map_teleport> in_range;
		m_maps.teleports_in_interest(observer.map_id, observer.entity.tile_x(), observer.entity.tile_y(),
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

	void world_runtime::announce_leave(const client_session& leaver, hb::shared::game::entity_vanish_reason pet_reason)
	{
		const std::uint32_t leaver_id = leaver.entity.id();
		// A leaver is gone, not concealed: the set only ever holds live concealed entities (hygiene).
		m_concealed_ids.erase(leaver_id);
		for (client_session& other : m_clients)
		{
			if (&other == &leaver || !other.entered)
			{
				continue;
			}
			if (leaver.pet.object_id != 0)
			{
				hide_pet(other, leaver.pet.object_id, pet_reason); // the pet leaves with its owner
			}
			if (!known_contains(other.known_ids, leaver_id))
			{
				continue;
			}
			hb::shared::net::entity_vanished message;
			message.object_id = leaver_id;
			other.conn.queue_message(message.serialize());
			std::erase(other.known_ids, leaver_id);
		}
	}

	world_runtime::pet_out world_runtime::wanted_pet(const client_session& owner) const
	{
		namespace game = hb::shared::game;
		if (!owner.entered || owner.dead)
		{
			return {}; // a corpse has no pet out; the revive brings it back
		}
		for (const hb::shared::net::inventory_item& item : owner.inventory)
		{
			if (item.location != location_equipped)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def == nullptr)
			{
				continue;
			}
			for (const int effect_id : def->effect_ids)
			{
				const effect_definition* effect = m_items.effect_of(effect_id);
				if (effect == nullptr || effect->kind != static_cast<int>(game::item_effect::summon_pet) ||
				    effect->trigger != static_cast<int>(game::effect_trigger::on_equip))
				{
					continue;
				}
				if (effect->pet_id < 0 || effect->pet_id >= pet_id_count || effect->pet_tier < 0 ||
				    effect->pet_tier >= pet_tier_count)
				{
					log::warning("pet: item_effects row {} names pet {} tier {}, outside pets 0-{} and tiers 0-{} "
					             "(no pet)",
					             effect->id, effect->pet_id, effect->pet_tier, pet_id_count - 1,
					             pet_tier_count - 1);
					continue;
				}
				pet_out wanted;
				wanted.pet_id = static_cast<std::uint8_t>(effect->pet_id);
				wanted.tier = static_cast<std::uint8_t>(effect->pet_tier);
				return wanted; // one pet per player: the first worn pendant's
			}
		}
		return {};
	}

	void world_runtime::settle_pets()
	{
		namespace game = hb::shared::game;
		for (client_session& owner : m_clients)
		{
			if (!owner.pet_stale)
			{
				continue;
			}
			owner.pet_stale = false;
			const game::pet_arrival arrival = owner.pet_summoned ? game::pet_arrival::summoned
			                                                     : game::pet_arrival::already_present;
			owner.pet_summoned = false;
			const pet_out wanted = wanted_pet(owner);
			const bool out = owner.pet.object_id != 0;
			if (out && wanted.pet_id == owner.pet.pet_id && wanted.tier == owner.pet.tier)
			{
				continue; // the same pet stays out
			}
			if (out)
			{
				despawn_pet(owner);
			}
			if (wanted.pet_id != hb::shared::net::no_pet_id)
			{
				spawn_pet(owner, wanted, arrival);
			}
		}
	}

	void world_runtime::spawn_pet(client_session& owner, const pet_out& wanted, hb::shared::game::pet_arrival arrival)
	{
		owner.pet = wanted;
		owner.pet.object_id = m_next_object_id++;
		++m_pets_out;
		const std::uint32_t owner_id = owner.entity.id();
		for (client_session& observer : m_clients)
		{
			if (observer.entered && (&observer == &owner || known_contains(observer.known_ids, owner_id)))
			{
				show_pet(observer, owner, arrival);
			}
		}
	}

	void world_runtime::despawn_pet(client_session& owner)
	{
		// Never a corpse: it simply vanishes for everyone who saw it.
		for (client_session& observer : m_clients)
		{
			if (observer.entered)
			{
				hide_pet(observer, owner.pet.object_id, hb::shared::game::entity_vanish_reason::removed);
			}
		}
		owner.pet = {};
		--m_pets_out;
	}

	void world_runtime::show_pet(client_session& observer, const client_session& owner,
	                             hb::shared::game::pet_arrival arrival)
	{
		hb::shared::net::entity_appeared message;
		message.kind = hb::shared::net::entity_kind::pet;
		message.object_id = owner.pet.object_id;
		message.x = owner.entity.tile_x(); // the owner's tile: the client anchors the pet to its owner from here
		message.y = owner.entity.tile_y();
		message.direction = owner.entity.facing();
		message.faction = static_cast<std::uint8_t>(owner.entity.get_faction());
		message.summoner_id = owner.entity.id();
		message.pet_id = owner.pet.pet_id;
		message.pet_tier = owner.pet.tier;
		message.pet_arrival = static_cast<std::uint8_t>(arrival);
		observer.conn.queue_message(message.serialize());
		observer.known_ids.push_back(owner.pet.object_id);
	}

	void world_runtime::hide_pet(client_session& observer, std::uint32_t pet_object_id,
	                             hb::shared::game::entity_vanish_reason reason)
	{
		if (!known_contains(observer.known_ids, pet_object_id))
		{
			return;
		}
		hb::shared::net::entity_vanished message;
		message.object_id = pet_object_id;
		message.reason = static_cast<std::uint8_t>(reason);
		observer.conn.queue_message(message.serialize());
		std::erase(observer.known_ids, pet_object_id);
	}

	void world_runtime::reconcile_pet_view(client_session& observer, std::uint32_t owner_id)
	{
		const client_session* owner = find_session(owner_id);
		if (owner == nullptr || owner->pet.object_id == 0)
		{
			return;
		}
		const bool owner_known = known_contains(observer.known_ids, owner_id);
		const bool pet_known = known_contains(observer.known_ids, owner->pet.object_id);
		if (owner_known && !pet_known)
		{
			show_pet(observer, *owner);
		}
		else if (!owner_known && pet_known)
		{
			hide_pet(observer, owner->pet.object_id, hb::shared::game::entity_vanish_reason::left_view);
		}
	}

	void world_runtime::broadcast_equipment_change(client_session& player)
	{
		hb::shared::net::entity_equipment_updated message;
		message.object_id = player.entity.id();
		message.worn = build_worn(player);
		message.worn_glow = build_worn_glow(player); // HB-0858 W.5
		message.worn_set_visual = static_cast<std::uint8_t>(worn_set_bonus(player).persistent_visual);
		message.ability_aura = ability_aura_of(player, m_now_seconds); // HB-0869
		player.ability_aura_sent = message.ability_aura;
		// Observers only: the changer gets the authoritative inventory_update instead.
		broadcast_to_observers_of(player.entity.id(), message.serialize(), false);
	}

	void world_runtime::refresh_ability_aura(client_session& session, double now)
	{
		const std::uint8_t aura = ability_aura_of(session, now);
		if (!session.entered || aura == session.ability_aura_sent)
		{
			return;
		}
		session.ability_aura_sent = aura;
		// The wearer's own client draws the aura too, so it is included (unlike a worn change)
		broadcast_to_observers_of(session.entity.id(), ability_aura_message(session, aura).serialize(), true);
	}

	void world_runtime::resend_own_ability_aura(client_session& session, double now)
	{
		const std::uint8_t aura = ability_aura_of(session, now);
		if (aura == 0)
		{
			return;
		}
		session.ability_aura_sent = aura;
		session.conn.queue_message(ability_aura_message(session, aura).serialize());
	}

	hb::shared::net::entity_equipment_updated world_runtime::ability_aura_message(const client_session& session,
	                                                                              std::uint8_t aura) const
	{
		hb::shared::net::entity_equipment_updated message;
		message.object_id = session.entity.id();
		message.worn = build_worn(session);
		message.worn_glow = build_worn_glow(session);
		message.worn_set_visual = static_cast<std::uint8_t>(worn_set_bonus(session).persistent_visual);
		message.ability_aura = aura;
		return message;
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

	void world_runtime::broadcast_status(const npc& subject)
	{
		hb::shared::net::entity_status_changed status;
		status.object_id = subject.entity.id();
		status.faction = static_cast<std::uint8_t>(subject.entity.get_faction());
		status.dead = subject.dead ? 1 : 0; // the client lays a remote creature down on this flag, as for a kill
		broadcast_to_observers_of(subject.entity.id(), status.serialize(), false);
	}

	void world_runtime::broadcast_facing(const client_session& subject)
	{
		hb::shared::net::motion_entry turn;
		turn.kind = hb::shared::net::motion_kind::turn;
		turn.object_id = subject.entity.id();
		turn.direction = subject.entity.facing();
		// Observers only: the turner already drew its turn, and a refusal is silent since facing gates no mechanic.
		broadcast_motion_to_observers_of(turn);
	}

#ifdef DEF_CLAUDE_TESTING
	void world_runtime::sample_traffic(double now)
	{
		namespace net = hb::shared::net;
		constexpr std::array motion_ids = {net::message_id::entity_moved, net::message_id::entity_stopped,
		                                   net::message_id::entity_facing_changed};
		constexpr std::array subject_halves = {std::uint16_t{0}, net::traffic_key_non_player_bit};

		for (client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue;
			}
			const net::traffic_tally& tally = session.conn.tally();
			std::uint64_t motion = 0;
			std::uint64_t motion_bytes = 0;
			for (const net::message_id id : motion_ids)
			{
				for (const std::uint16_t half : subject_halves)
				{
					const net::traffic_line& line = tally.by_key[static_cast<std::uint16_t>(id) | half];
					motion += line.messages;
					motion_bytes += line.bytes;
				}
			}
			// HB-0399: bundled motion counts by entry, its bytes by the bundles that carried them
			motion += tally.batch_entries;
			motion_bytes += tally.by_key[static_cast<std::uint16_t>(net::message_id::entity_motion_bundle)].bytes;
			traffic_watch& watch = session.traffic;
			if (watch.base_seconds == 0.0)
			{
				// first tick in the world: what the entry itself sent is not the steady state, so it is left out
				*watch.base = tally;
				watch.base_seconds = now;
			}
			else
			{
				const std::uint64_t this_tick = motion - watch.motion_seen;
				++watch.motion_per_tick[std::min<std::uint64_t>(this_tick, traffic_motion_buckets - 1)];
				watch.motion_bytes_max_tick = std::max(watch.motion_bytes_max_tick, motion_bytes - watch.motion_bytes_seen);
			}
			watch.motion_seen = motion;
			watch.motion_bytes_seen = motion_bytes;
			session.conn.mark_traffic_tick();
			if (now - watch.base_seconds >= traffic_report_interval_seconds)
			{
				report_traffic(session, now);
			}
		}
	}

	void world_runtime::report_traffic(client_session& session, double now)
	{
		namespace net = hb::shared::net;
		constexpr double p50 = 0.50;
		constexpr double p99 = 0.99;

		traffic_watch& watch = session.traffic;
		const net::traffic_tally& tally = session.conn.tally();
		const double window = now - watch.base_seconds;

		struct key_delta
		{
			std::size_t key = 0;
			std::uint64_t messages = 0;
			std::uint64_t bytes = 0;
		};
		std::vector<key_delta> deltas;
		std::uint64_t total_messages = 0;
		std::uint64_t total_bytes = 0;
		for (std::size_t key = 0; key < net::traffic_key_count; ++key)
		{
			const std::uint64_t messages = tally.by_key[key].messages - watch.base->by_key[key].messages;
			if (messages == 0)
			{
				continue;
			}
			const std::uint64_t bytes = tally.by_key[key].bytes - watch.base->by_key[key].bytes;
			deltas.push_back({key, messages, bytes});
			total_messages += messages;
			total_bytes += bytes;
		}
		std::sort(deltas.begin(), deltas.end(),
		          [](const key_delta& a, const key_delta& b) { return a.bytes > b.bytes; });

		// The per-tick motion distribution: mean, p50, p99 and the largest tick.
		std::uint64_t ticks = 0;
		std::uint64_t motion_total = 0;
		std::size_t largest = 0;
		for (std::size_t count = 0; count < traffic_motion_buckets; ++count)
		{
			ticks += watch.motion_per_tick[count];
			motion_total += static_cast<std::uint64_t>(count) * watch.motion_per_tick[count];
			if (watch.motion_per_tick[count] != 0)
			{
				largest = count;
			}
		}
		const auto percentile = [&](double fraction)
		{
			const auto wanted = static_cast<std::uint64_t>(fraction * static_cast<double>(ticks));
			std::uint64_t seen = 0;
			for (std::size_t count = 0; count < traffic_motion_buckets; ++count)
			{
				seen += watch.motion_per_tick[count];
				if (seen > wanted)
				{
					return count;
				}
			}
			return largest;
		};

		std::string keys;
		for (const key_delta& delta : deltas)
		{
			const bool non_player = (delta.key & net::traffic_key_non_player_bit) != 0;
			keys += std::format(" {:04x}{}={:.1f}/s,{:.0f}B/s", delta.key & ~std::size_t{net::traffic_key_non_player_bit},
			                    non_player ? "c" : "", static_cast<double>(delta.messages) / window,
			                    static_cast<double>(delta.bytes) / window);
		}
		log::debug("traffic: '{}' on '{}' view {} over {:.1f} s: {:.1f} msg/s {:.0f} B/s framed, {:.1f} sends/s {:.0f} B/s "
		           "sent, {:.1f} motion runs/s; motion/tick over {} ticks mean {:.2f} p50 {} p99 {} max {}{} "
		           "(largest tick {} B);{}",
		           session.name, m_maps.label_of(session.map_id), session.known_ids.size(), window,
		           static_cast<double>(total_messages) / window, static_cast<double>(total_bytes) / window,
		           static_cast<double>(tally.sends - watch.base->sends) / window,
		           static_cast<double>(tally.sent_bytes - watch.base->sent_bytes) / window,
		           static_cast<double>(tally.motion_runs - watch.base->motion_runs) / window, ticks,
		           ticks == 0 ? 0.0 : static_cast<double>(motion_total) / static_cast<double>(ticks), percentile(p50),
		           percentile(p99), largest, largest == traffic_motion_buckets - 1 ? "+" : "",
		           watch.motion_bytes_max_tick, keys);

		*watch.base = tally;
		watch.base_seconds = now;
		watch.motion_per_tick.fill(0);
		watch.motion_bytes_max_tick = 0;
	}
#endif
} // namespace hb::server
