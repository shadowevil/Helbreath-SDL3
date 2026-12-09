#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "content_cache.h"
#include "dialogs.h"
#include "frame_timing.h" // gated internally by DEF_CLAUDE_TESTING
#include "item_text.h"    // mastery_name: the mastery-gain feed line (HB-0503)
#include "lang.h"         // the status feed's level-up line (HB-0480)

#include "shared/game/creature.h"
#include "shared/game/entity_action.h" // post_action_move_hold_seconds, shared with the server
#include "shared/game/entity_registry.h"
#include "shared/game/item.h"
#include "shared/game/relationship.h"
#include "shared/game/tile_geometry.h"
#include "shared/net/protocol.h"
#include "shared/net/timing.h" // world_enter_deadline_seconds: the ledger wait ends at the server's entry deadline
#include "shared/util/log.h"
#include "shared/util/units.h" // milliseconds_per_second: walk_ms to the walk's seconds

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The in-game screen's network: the server message pump (poll_network), AOI stream filtering and chat send.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;

	bool in_game_screen::is_streamed_aoi(hb::shared::net::message_id id)
	{
		using msg = hb::shared::net::message_id;
		switch (id)
		{
		case msg::entity_appeared:
		case msg::entity_motion_bundle: // steps and stops; its turns apply live (buffer_motion_bundle)
		case msg::entity_vanished:
		case msg::entity_equipment_updated:
		case msg::entity_status_changed:
		case msg::entity_subtitle_changed: // names an entity the buffered appear may introduce
		case msg::object_appeared:
		case msg::placed_object_lifetimes: // names objects the buffered appear introduces
		case msg::fishing_bobbers:         // HB-0715: names fishers the buffered appear introduces
		case msg::herb_gather_motions:     // HB-0815: names gatherers the buffered appear introduces
		case msg::object_vanished:
		case msg::ground_item_appeared:
		case msg::ground_item_vanished:
		// Field cells must buffer too: the midpoint swap's m_spells.clear() would wipe the destination's cells.
		case msg::ground_field_appeared:
		case msg::ground_field_vanished:
		case msg::teleport_tile_appeared:
		case msg::teleport_tile_vanished:
#ifdef DEF_CLAUDE_TESTING
		case msg::creature_spawn_region:
#endif
			return true;
		default:
			return false;
		}
	}

	std::optional<hb::shared::net::entity_motion_bundle> in_game_screen::read_motion_bundle(
		const hb::shared::net::message& incoming)
	{
		std::optional<hb::shared::net::entity_motion_bundle> bundle =
			hb::shared::net::entity_motion_bundle::deserialize(incoming);
		if (!bundle.has_value() && !m_bad_motion_bundle_logged)
		{
			m_bad_motion_bundle_logged = true;
			hb::log::warning("dropped a malformed entity_motion_bundle ({} bytes); later ones drop unlogged",
			                 incoming.payload.size());
		}
		return bundle;
	}

	void in_game_screen::apply_motion_bundle(const hb::shared::net::message& incoming)
	{
		if (const auto bundle = read_motion_bundle(incoming))
		{
			for (const hb::shared::net::motion_entry& entry : bundle->entries)
			{
				apply_motion_entry(entry);
			}
		}
	}

	void in_game_screen::buffer_motion_bundle(const hb::shared::net::message& incoming)
	{
		const auto bundle = read_motion_bundle(incoming);
		if (!bundle.has_value())
		{
			return;
		}
		// Re-packed in their order, so the replay meets them where the server put them among the other AOI.
		hb::shared::net::entity_motion_bundle deferred;
		for (const hb::shared::net::motion_entry& entry : bundle->entries)
		{
			if (entry.kind == hb::shared::net::motion_kind::turn)
			{
				apply_motion_entry(entry);
			}
			else
			{
				deferred.entries.push_back(entry);
			}
		}
		if (!deferred.entries.empty())
		{
			m_warp_aoi_buffer.push_back(deferred.serialize());
		}
	}

	void in_game_screen::apply_motion_entry(const hb::shared::net::motion_entry& entry)
	{
		switch (entry.kind)
		{
		case hb::shared::net::motion_kind::step:
			apply_motion_step(entry);
			break;
		case hb::shared::net::motion_kind::stop:
			apply_motion_stop(entry);
			break;
		case hb::shared::net::motion_kind::turn:
			apply_motion_turn(entry);
			break;
		}
	}

	void in_game_screen::apply_motion_step(const hb::shared::net::motion_entry& entry)
	{
		const auto found = m_remote_entities.find(entry.object_id);
		if (found == m_remote_entities.end())
		{
			return;
		}
		found->second.sim->slide_to(entry.x, entry.y, static_cast<game::direction>(entry.direction), entry.running);
#ifdef DEF_CLAUDE_TESTING
		journal_entity_moved(entry.object_id, entry.x, entry.y, entry.running);
#endif
	}

	void in_game_screen::apply_motion_stop(const hb::shared::net::motion_entry& entry)
	{
		const auto found = m_remote_entities.find(entry.object_id);
		if (found == m_remote_entities.end())
		{
			return;
		}
		// Movement ended: leave the walk. A one-shot already playing (a swing the server sent ahead of this stop in
		// the same tick) is left to finish, and stands itself up afterwards.
		if (found->second.sim->is_moving())
		{
			found->second.sim->start_rest();
		}
#ifdef DEF_CLAUDE_TESTING
		journal_entity_stopped(entry.object_id, found->second.sim->tile_x(), found->second.sim->tile_y());
#endif
	}

	void in_game_screen::apply_motion_turn(const hb::shared::net::motion_entry& entry)
	{
		// Facing only, no walk and no slide reset.
		const bool is_self = entry.object_id == m_player.id();
		if (is_self)
		{
			// Our own turn is adopted only while we are not driving the facing with a held right button.
			if (!(m_right_held && m_strike_object_id == 0))
			{
				m_player.set_direction(entry.direction);
			}
		}
		else if (const auto found = m_remote_entities.find(entry.object_id); found != m_remote_entities.end())
		{
			found->second.sim->set_direction(entry.direction);
		}
#ifdef DEF_CLAUDE_TESTING
		journal_entity_facing(entry.object_id, entry.direction, is_self);
#endif
	}

	void in_game_screen::send_chat_request(hb::shared::net::chat_channel channel, const std::string& text)
	{
		if (!m_networked)
		{
			return; // chat is server-routed; a local test has nobody to broadcast it
		}
		hb::shared::net::chat_send_request request;
		request.channel = channel;
		request.text = text;
		m_connection.queue(request.serialize());
	}

	bool in_game_screen::send_chat_command_request(std::uint16_t command_id, std::uint16_t request_id,
	                                               const std::vector<std::string>& args)
	{
		if (!m_networked)
		{
			return false; // commands are server-run; a local test has no server to answer
		}
		hb::shared::net::chat_command_request request;
		request.command_id = command_id;
		request.request_id = request_id;
		request.arguments = args;
		m_connection.queue(request.serialize());
		return true;
	}

	void in_game_screen::receive_chat_value_options(const hb::shared::net::chat_value_options& options)
	{
		for (auto& [name, held] : m_held_items_cache)
		{
			if (held.query_id != 0 && held.query_id == options.query_id)
			{
				held.query_id = 0;
				held.status = options.status;
				held.entries = options.entries;
				held.received_at = std::chrono::steady_clock::now();
				m_chat.values_changed();
				return;
			}
		}
		// no match: the input closed (the cache was dropped) or a newer query replaced it
	}

	void in_game_screen::poll_network()
	{
		if (m_connection_closed_on_purpose)
		{
			return; // we left the world: nothing more arrives, and the closed link is not a lost one
		}
		// Probe the server clock and latency; the network thread stamps the send and the reply, so the ping
		// is the wire round trip rather than whole frames.
		if (m_connection.is_established()
		    && (m_server_time_token == 0
		        || std::chrono::duration<double>(std::chrono::steady_clock::now() - m_server_time_sent_at).count()
		               >= server_time_probe_interval_seconds))
		{
			++m_server_time_token;
			hb::shared::net::server_time_request request;
			request.client_token = m_server_time_token;
			// stamped before the hand-over: the network thread may have written it by the time queue returns
			m_server_time_sent_at = std::chrono::steady_clock::now();
			m_connection.queue(request.serialize());
		}

		std::vector<hb::shared::net::message> received;
		const bool alive = m_connection.pump(received);
		bool entry_resent = false; // a clock_skew refusal re-claimed on a new link: the old one's drop is expected
#ifdef DEF_CLAUDE_TESTING
		// the bridge's inject_message: dispatched exactly as if the socket had read them, after its own
		received.insert(received.end(), m_agent_injected.begin(), m_agent_injected.end());
		m_agent_injected.clear();
		sync_agent_flags(); // HB-0723: tell the server this session is (no longer) an agent's
#endif
		// A warp swap just completed: replay the buffered AOI ahead of this pump's messages.
		if (m_warp_replay_ready)
		{
			received.insert(received.begin(), m_warp_aoi_buffer.begin(), m_warp_aoi_buffer.end());
			m_warp_aoi_buffer.clear();
			m_warp_replay_ready = false;
		}
		for (const auto& incoming : received)
		{
			const auto id = hb::shared::net::peek_message_id(incoming);
			// Content cache handshake or live push; re-localizes names next frame, in any phase.
			if (id == hb::shared::net::message_id::cache_ledger)
			{
				on_cache_ledger(hb::shared::net::cache_ledger::deserialize(incoming));
				continue;
			}
			if (id == hb::shared::net::message_id::cache_sync_response)
			{
				if (const auto response = hb::shared::net::cache_sync_response::deserialize(incoming))
				{
					m_context.content.apply(*response);
				}
				continue;
			}
			if (id == hb::shared::net::message_id::cache_update)
			{
				if (const auto update = hb::shared::net::cache_update::deserialize(incoming))
				{
					apply_cache_updates(std::span<const hb::shared::net::cache_update>(&*update, 1));
				}
				continue;
			}
			// A sweep may arrive as several batches (48 KiB cap); each is applied and re-derived on its own.
			if (id == hb::shared::net::message_id::cache_update_batch)
			{
				if (const auto batch = hb::shared::net::cache_update_batch::deserialize(incoming))
				{
					apply_cache_updates(batch->updates);
				}
				continue;
			}
			// The rules follow world_enter_response and re-arrive on a config reload, so handle them in any phase.
			if (id == hb::shared::net::message_id::world_rules)
			{
				if (const auto rules = hb::shared::net::world_rules::deserialize(incoming))
				{
					apply_world_rules(*rules);
				}
				continue;
			}
			// HB-0770: the owner's resolve numbers (after world entry and whenever the profile changes)
			if (id == hb::shared::net::message_id::combat_stats)
			{
				if (const auto stats = hb::shared::net::combat_stats::deserialize(incoming))
				{
					m_combat_stats = *stats;
				}
				continue;
			}
			// HB-0794: the Statistics tab's snapshot, kept in memory only (pushed while it is subscribed)
			if (id == hb::shared::net::message_id::statistics_snapshot)
			{
				if (auto snapshot = hb::shared::net::statistics_snapshot::deserialize(incoming))
				{
					m_statistics = std::move(*snapshot);
					m_statistics_received = true;
					// anchor Time played at the moment of receipt (the first snapshot holding data), never on a later frame
					m_statistics_received_ms = server_now_ms();
					if (!m_statistics_clock.set && m_statistics_received_ms != 0)
					{
						m_statistics_clock = statistics_view::anchor_from(m_statistics, m_statistics_received_ms);
					}
					++m_statistics_revision;
				}
				continue;
			}
			// The server's holiday changed mid-session: store it and re-skin the loaded map's interior ground.
			if (id == hb::shared::net::message_id::holiday_changed)
			{
				if (const auto changed = hb::shared::net::holiday_changed::deserialize(incoming))
				{
					set_active_holiday(changed->holiday);
				}
				continue;
			}
			// The masteries arrive in the entry burst too, so handle them in any phase; each message is complete.
			if (id == hb::shared::net::message_id::character_masteries)
			{
				if (auto masteries = hb::shared::net::character_masteries::deserialize(incoming))
				{
					if (m_character_masteries_known)
					{
						announce_mastery_gains(m_character_masteries, masteries->masteries);
					}
					m_character_masteries_known = true;
					m_character_masteries = std::move(masteries->masteries);
					++m_character_masteries_revision;
					// the item tooltip's Mastery row reads the percent by mastery id (HB-0493)
					m_context.wearer_mastery_pct.assign(mastery_id_slots, no_mastery_pct);
					for (const hb::shared::net::character_mastery_entry& held : m_character_masteries)
					{
						m_context.wearer_mastery_pct[held.mastery_id] = static_cast<int>(held.mastery);
					}
#ifdef DEF_CLAUDE_TESTING
					journal_record(journal_channel::state_player, "character_masteries", [&](journal_fields& fields)
					{
						fields.add("count", m_character_masteries.size());
					});
#endif
				}
				continue;
			}
			// HB-0645: the learned professions arrive in the entry burst too; each message is complete
			if (id == hb::shared::net::message_id::profession_skills)
			{
				if (auto skills = hb::shared::net::profession_skills::deserialize(incoming))
				{
					apply_profession_skills(std::move(*skills));
				}
				continue;
			}
			// HB-0834: the private recipe book follows profession_skills in the entry burst, and every learn after it
			if (id == hb::shared::net::message_id::known_recipes)
			{
				handle_known_recipes(incoming);
				continue;
			}
			// GM /forgetspell revokes a book entry (HB-0732); owner-only, any phase
			if (id == hb::shared::net::message_id::spell_forgotten)
			{
				if (const auto forgotten = hb::shared::net::spell_forgotten::deserialize(incoming))
				{
					apply_spell_forgotten(forgotten->spell_ids);
				}
				continue;
			}
			// Gear-granted spells (HB-0643) follow the spell_learned burst at entry, so they too land in any phase.
			if (id == hb::shared::net::message_id::spell_grants)
			{
				if (const auto grants = hb::shared::net::spell_grants::deserialize(incoming))
				{
					apply_spell_grants(*grants);
				}
				continue;
			}
			// The spell book arrives in the entry burst, so handle it in any phase. Additive, never revoked (4.17).
			if (id == hb::shared::net::message_id::spell_learned)
			{
				if (const auto learned = hb::shared::net::spell_learned::deserialize(incoming))
				{
					if (static_cast<hb::shared::game::spell_learn_result>(learned->result) ==
					    hb::shared::game::spell_learn_result::learned)
					{
						if (m_learned_spells.insert(learned->spell_id).second)
						{
							m_spell_book_dirty = true;
							// Auto-advance fires on this trigger only (magic-shop.md 5c.1).
							m_spell_study_advance_pending = true;
						}
					}
#ifdef DEF_CLAUDE_TESTING
					journal_record(journal_channel::state_player, "spell_learned", [&](journal_fields& fields)
					{
						fields.add("spell", learned->spell_id)
							.add("result", static_cast<int>(learned->result))
							.add("known", m_learned_spells.size());
					});
#endif
					// Speak only the answer to our own pending learn, matched by id.
					if (m_pending_learn_spell_id != 0 && learned->spell_id == m_pending_learn_spell_id)
					{
						m_pending_learn_spell_id = 0;
						announce_spell_learn_result(learned->spell_id,
						                            static_cast<hb::shared::game::spell_learn_result>(learned->result));
					}
				}
				continue;
			}
			if (m_phase == phase::connecting)
			{
				// A notice sent while the server loads the character (level gold owed at entry) precedes the enter
				// response; it is held and shown once the world is live, never dropped.
				if (id == hb::shared::net::message_id::action_notice)
				{
					if (m_entry_notices.size() < max_entry_notices)
					{
						m_entry_notices.push_back(incoming);
					}
					continue;
				}
				const auto spawn = hb::shared::net::world_enter_response::deserialize(incoming);
				if (!spawn.has_value())
				{
					continue;
				}
				if (spawn->result == hb::shared::net::world_enter_result::ok)
				{
					apply_spawn(*spawn);
					for (const hb::shared::net::message& held : m_entry_notices)
					{
						if (const auto notice = hb::shared::net::action_notice::deserialize(held))
						{
							show_notice(static_cast<hb::shared::net::notice_code>(notice->code),
							            notice->subject_item_id, notice->required_value);
						}
					}
					m_entry_notices.clear();
					m_ticket.clear(); // single-use; no reason to keep it for the screen's life
					m_ticket.shrink_to_fit();
				}
				else if (spawn->result == hb::shared::net::world_enter_result::clock_skew && !m_entry_skew_retried)
				{
					// HB-0573 v2: learn the world's window and re-claim once on a fresh connection
					m_entry_skew_retried = true;
					m_entry_notices.clear(); // the first link's notices are never replayed after the second entry
					m_context.session.learn_build_window(spawn->server_window);
					entry_resent = begin_world_entry();
					if (!entry_resent)
					{
						mark_enter_failed("world.enter_failed_connect");
					}
				}
				else
				{
					hb::log::warning("world entry denied (result {})", static_cast<int>(spawn->result));
					mark_enter_failed(enter_refusal_reason_id(spawn->result));
				}
				continue;
			}
			if (m_phase == phase::entered)
			{
				// During a warp fade-out, buffer the new map's AOI for replay after the swap.
				if (m_warp_fade == warp_fade::out && id && is_streamed_aoi(*id))
				{
					if (*id == hb::shared::net::message_id::entity_motion_bundle)
					{
						buffer_motion_bundle(incoming);
					}
					else
					{
						m_warp_aoi_buffer.push_back(incoming);
					}
					continue;
				}
				// Mid-teleport, drop movement reconciliation: it refers to a pre-warp step.
				if (m_warp_fade != warp_fade::none &&
				    (id == hb::shared::net::message_id::move_confirm ||
				     id == hb::shared::net::message_id::move_reject))
				{
					continue;
				}
				// reconcile predicted movement against the server's verdict
				if (id == hb::shared::net::message_id::move_confirm)
				{
					if (m_unconfirmed_moves > 0)
					{
						--m_unconfirmed_moves; // the prediction held; retire one in-flight step
					}
					m_timed_reject_retries = 0; // a step got through: the timed-reject retry budget starts over
				}
				else if (id == hb::shared::net::message_id::move_reject)
				{
					if (const auto reject = hb::shared::net::move_reject::deserialize(incoming))
					{
						reconcile_reject(reject->x, reject->y, reject->direction, reject->reason);
					}
				}
				// remote entities streamed from the server's interest area
				else if (id == hb::shared::net::message_id::entity_appeared)
				{
					if (const auto appeared = hb::shared::net::entity_appeared::deserialize(incoming);
					    appeared && appeared->kind == hb::shared::net::entity_kind::pet)
					{
						on_pet_appeared(*appeared); // a pet is never a remote entity: nothing picks or targets it
					}
					else if (appeared)
					{
						const bool is_creature = appeared->kind == hb::shared::net::entity_kind::creature;
						remote_entity& remote = m_remote_entities[appeared->object_id];
						remote.is_creature = is_creature;
						if (remote.ability_aura != appeared->ability_aura)
						{
							remote.ability_aura = appeared->ability_aura;
							remote.ability_aura_since = std::chrono::steady_clock::now();
						}
						if (is_creature)
						{
							// the registry builds the shared creature for this art
							remote.sim = game::make_entity(m_context.entity_registry, appeared->display_id);
							// key its animation clock to the real per-action frame counts of its pak, so
							// frame_index strides by the true sheet width (else the facing is wrong)
							m_context.creatures.configure_entity(*remote.sim);
							// ...then its template's walk (HB-0394): one tile's glide and leg cycle on the server's own
							// clock; 0 keeps the shared default as the server does, and so does a cache miss
							if (const hb::shared::net::creature_cache_row* kind =
							        m_context.content.creature_of(appeared->creature_id);
							    kind != nullptr && kind->walk_ms > 0)
							{
								static_cast<game::creature&>(*remote.sim)
									.set_walk_seconds(kind->walk_ms / hb::shared::units::milliseconds_per_second);
							}
							// The attack animation keeps its speed; the gap between strikes is the server's attack
							// cadence. A fresh creature already stands; no appearance to apply.
						}
						else
						{
							auto player = std::make_unique<game::player>();
							player->look() = appeared->look;
							player->set_attack_swing_seconds(m_attack_swing_seconds); // world-wide (HB-0315)
							player->start_action(game::entity_action::stand_peace);
							remote.sim = std::move(player);
							remote.worn = worn_to_panel_items(appeared->worn, appeared->worn_glow); // seed the worn-overlay cache
							remote.worn_set_visual = appeared->worn_set_visual;
						}
						remote.gm_mode = appeared->gm_mode; // HB-0479 / HB-0723: the gm_tag or bot_tag overlay
						remote.display_name = appeared->name;      // the player's name (empty for creatures)
						remote.creature_id = appeared->creature_id; // creatures: keys the localized name in the cache
						// HB-0401: a summon and its owner; the owner's enter/leave re-sends this, replacing both
						remote.summoned = (appeared->summon_flags & hb::shared::net::entity_summon_summoned) != 0;
						remote.summoner_id = remote.summoned ? appeared->summoner_id : 0;
						// HB-0430: the owner's name for the plate; the lifetime is non-zero only in the summoner's copy
						remote.summoner_name = remote.summoned ? appeared->summoner_name : std::string{};
						remote.summon_timed = remote.summoned && appeared->summon_remaining_ms > 0;
						remote.summon_expires_at = std::chrono::steady_clock::now() +
						                           std::chrono::milliseconds(appeared->summon_remaining_ms);
						// the script subtitle lines (HB-0395); a re-sighting replaces them whole
						remote.subtitles = appeared->subtitles;
						remote.subtitle_view.stale = true;
						remote.sim->set_id(appeared->object_id);
						remote.sim->set_tile(static_cast<std::int16_t>(appeared->x),
						                     static_cast<std::int16_t>(appeared->y));
						remote.sim->set_direction(appeared->direction);
						// identity for relationship() (nameplate color + cursor). faction + the protection bits live on
						// every entity; engagement + criminal are player-only (set on the player subclass).
						remote.sim->set_faction(static_cast<game::faction>(appeared->faction));
						remote.sim->set_invulnerable(
							(appeared->protection & hb::shared::net::entity_protection_keeper) != 0);
						remote.sim->set_player_proof(
							(appeared->protection & hb::shared::net::entity_protection_player_proof) != 0);
						if (!is_creature)
						{
							auto* remote_player = static_cast<game::player*>(remote.sim.get());
							remote_player->set_engagement(static_cast<game::engagement>(appeared->engagement));
							remote_player->set_criminal_count(appeared->criminal_count);
						}
						// Streamed in as a corpse: flag it dead and hold the dying pose.
						if (appeared->dead != 0)
						{
							remote.dead = true;
							remote.sim->start_action(is_creature
							                             ? static_cast<std::uint8_t>(game::creature_action::dying)
							                             : static_cast<std::uint8_t>(game::entity_action::dying));
						}
#ifdef DEF_CLAUDE_TESTING
						frame_timing::get().note(frame_mark::entities_appeared);
						const auto subtitle_id_of = [&appeared](hb::shared::net::subtitle_slot slot)
						{
							return appeared->subtitles[static_cast<std::size_t>(slot)].subtitle_id;
						};
						journal_record(journal_channel::state_entity, "entity_appeared", [&](journal_fields& fields)
						{
							fields.add("object_id", appeared->object_id)
								.add("kind", is_creature ? "creature" : "player")
								.add("display_id", appeared->display_id)
								.add("name", remote.display_name)
								.add("creature_id", remote.creature_id)
								.add("x", appeared->x)
								.add("y", appeared->y)
								.add("dead", appeared->dead != 0)
								.add("keeper", (appeared->protection & hb::shared::net::entity_protection_keeper) != 0)
								.add("player_proof",
								     (appeared->protection & hb::shared::net::entity_protection_player_proof) != 0)
								.add("summoned", remote.summoned)
								.add("summoner_id", remote.summoner_id)
								.add("summoner_name", remote.summoner_name)
								.add("summon_remaining_ms", appeared->summon_remaining_ms)
								.add("subtitle_entity", subtitle_id_of(hb::shared::net::subtitle_slot::entity))
								.add("subtitle_modifier", subtitle_id_of(hb::shared::net::subtitle_slot::entity_modifier))
								.add("subtitle_behavior", subtitle_id_of(hb::shared::net::subtitle_slot::behavior));
						});
#endif
					}
				}
				else if (id == hb::shared::net::message_id::entity_motion_bundle)
				{
					apply_motion_bundle(incoming);
				}
				else if (id == hb::shared::net::message_id::entity_vanished)
				{
					if (const auto vanished = hb::shared::net::entity_vanished::deserialize(incoming))
					{
						// a pet leaves with nothing to fade; the lookup below then finds no remote and only journals it
						on_pet_vanished(vanished->object_id, vanished->reason);
						const auto found = m_remote_entities.find(vanished->object_id);
						if (found != m_remote_entities.end() && found->second.dead &&
						    found->second.fade_elapsed < 0.0)
						{
							// a slain creature or player the server is retiring: fade the corpse out (update()
							// removes it when the fade completes) rather than popping it instantly
							found->second.fade_elapsed = 0.0;
#ifdef DEF_CLAUDE_TESTING
							journal_entity_left(vanished->object_id, "retired");
#endif
						}
						else
						{
							// A live entity that left our interest area: drop it at once, with its rune circle
							// (IS-0011).
							if (found != m_remote_entities.end())
							{
								end_remote_charge(found->second);
							}
							m_remote_entities.erase(vanished->object_id);
#ifdef DEF_CLAUDE_TESTING
							journal_entity_left(vanished->object_id, "out_of_view");
#endif
						}
					}
				}
				else if (id == hb::shared::net::message_id::entity_gm_mode_changed)
				{
					if (const auto changed = hb::shared::net::entity_gm_mode_changed::deserialize(incoming))
					{
						on_gm_mode_changed(*changed);
					}
				}
				else if (id == hb::shared::net::message_id::entity_equipment_updated)
				{
					if (const auto changed = hb::shared::net::entity_equipment_updated::deserialize(incoming))
					{
						// a visible player equipped/unequipped: override its cached worn overlay (full replace)
						if (changed->object_id == m_player.id())
						{
							// HB-0869: the own aura rides the wearer's own copy (the own gear is the inventory's)
							if (m_player_ability_aura != changed->ability_aura)
							{
								m_player_ability_aura = changed->ability_aura;
								m_player_ability_aura_since = std::chrono::steady_clock::now();
							}
						}
						const auto found = m_remote_entities.find(changed->object_id);
						if (found != m_remote_entities.end())
						{
							if (found->second.ability_aura != changed->ability_aura)
							{
								found->second.ability_aura = changed->ability_aura;
								found->second.ability_aura_since = std::chrono::steady_clock::now();
							}
							found->second.worn = worn_to_panel_items(changed->worn, changed->worn_glow);
							found->second.worn_set_visual = changed->worn_set_visual;
#ifdef DEF_CLAUDE_TESTING
							journal_entity_equipment(changed->object_id, changed->worn.size());
#endif
						}
					}
				}
				else if (id == hb::shared::net::message_id::entity_status_changed)
				{
					// A visible entity's mutable identity or stance changed; the whole set arrives, so assign it.
					if (const auto status = hb::shared::net::entity_status_changed::deserialize(incoming))
					{
						const bool is_self = status->object_id == m_player.id();
						game::entity* subject = nullptr;
						remote_entity* remote = nullptr;
						if (is_self)
						{
							subject = &m_player;
						}
						else
						{
							const auto found = m_remote_entities.find(status->object_id);
							if (found != m_remote_entities.end())
							{
								remote = &found->second;
								subject = found->second.sim.get();
							}
						}
						if (subject != nullptr)
						{
							subject->set_faction(static_cast<game::faction>(status->faction));
							if (is_self)
							{
								m_context.wearer_faction = static_cast<int>(status->faction);
								report_citizenship(); // a granted notice waiting on the new town (HB-0515)
							}
							// Engagement and criminal are player-only state.
							if (is_self || (remote != nullptr && !remote->is_creature))
							{
								auto& as_player = static_cast<game::player&>(*subject);
								as_player.set_engagement(static_cast<game::engagement>(status->engagement));
								as_player.set_criminal_count(status->criminal_count);
								// The peace/combat pose; set_combat_stance swaps variants mid-slide without a hitch.
								const bool combat = status->combat_stance != 0;
								if (as_player.is_combat_stance() != combat)
								{
									as_player.set_combat_stance(combat);
								}
								// The answer to our ask: from here Tab reads the server's pose. A mismatch may be
								// an older broadcast, so the ask stays until answered or lapsed.
								if (is_self && m_stance_request.pending && m_stance_request.combat == combat)
								{
									m_stance_request.pending = false;
								}
							}
							// Dead / revived: the only channel for either on a remote.
							const bool now_dead = status->dead != 0;
							if (remote != nullptr && now_dead != remote->dead)
							{
								remote->dead = now_dead;
								if (now_dead)
								{
									remote->fade_elapsed = -1.0; // a fresh body: not retired, so not fading
									subject->start_action(
										remote->is_creature
											? static_cast<std::uint8_t>(game::creature_action::dying)
											: static_cast<std::uint8_t>(game::entity_action::dying));
								}
								else
								{
									// Revived: stop the corpse fade and stand up once the dying one-shot has finished.
									remote->fade_elapsed = -1.0;
									subject->start_rest();
								}
							}
							else if (is_self && now_dead != m_player_dead)
							{
								// Our own live/dead state is authoritative both ways now: Resurrection revives in place
								// with no warp.
								if (now_dead)
								{
									mark_local_player_dead();
								}
								else if (m_warp_fade == warp_fade::none)
								{
									// Not during a warp: the Revive button's path stands the body up at the fade
									// midpoint.
									mark_local_player_revived();
								}
							}
						}
#ifdef DEF_CLAUDE_TESTING
						journal_entity_status(*status, is_self);
#endif
					}
				}
				else if (id == hb::shared::net::message_id::attack_event)
				{
					if (const auto event = hb::shared::net::attack_event::deserialize(incoming))
					{
						play_set_bonus(event->attacker_id, event->set_bonus);
						// locate the attacker + target among the local player and the streamed remotes
						const auto find_remote = [&](std::uint32_t obj_id) -> remote_entity*
						{
							const auto found = m_remote_entities.find(obj_id);
							return found != m_remote_entities.end() ? &found->second : nullptr;
						};
						remote_entity* attacker_remote =
							event->attacker_id != m_player.id() ? find_remote(event->attacker_id) : nullptr;
						game::entity* attacker =
							event->attacker_id == m_player.id()
								? &m_player
								: (attacker_remote != nullptr ? attacker_remote->sim.get() : nullptr);
						remote_entity* target_remote =
							event->target_id != m_player.id() ? find_remote(event->target_id) : nullptr;
						game::entity* target =
							event->target_id == m_player.id()
								? &m_player
								: (target_remote != nullptr ? target_remote->sim.get() : nullptr);

						const bool by_arrow =
							event->delivery == static_cast<std::uint8_t>(hb::shared::net::attack_delivery::arrow);
						const bool by_spell =
							event->delivery == static_cast<std::uint8_t>(hb::shared::net::attack_delivery::spell);
						// Play a remote attacker's swing, faced at its target; the local player's was predicted on the
						// click, its mining sound included - so the exclusion below is also what stops a double sound.
						if (attacker != nullptr && event->attacker_id != m_player.id())
						{
							if (target != nullptr)
							{
								const game::direction face = game::direction_from_delta(
									target->tile_x() - attacker->tile_x(), target->tile_y() - attacker->tile_y());
								attacker->set_direction(static_cast<std::uint8_t>(face));
							}
							else if (const auto node = m_map_objects.find(event->target_id); node != m_map_objects.end())
							{
								// HB-0645: a strike at a resource node faces its anchor tile
								const game::direction face = game::direction_from_delta(
									node->second.tile_x - attacker->tile_x(), node->second.tile_y - attacker->tile_y());
								attacker->set_direction(static_cast<std::uint8_t>(face));
								play_strike_swing(event->target_id, node->second, event->attacker_id);
							}
							if (attacker_remote != nullptr && attacker_remote->is_creature)
							{
								attacker->start_action(static_cast<std::uint8_t>(game::creature_action::attack));
							}
							else
							{
								// The pose comes from the event's stance, not from whether the blow landed.
								const bool combat_swing = event->stance == stance_combat;
								if (attacker_remote != nullptr && !attacker_remote->is_creature)
								{
									// and it is authoritative for the attacker's stance, so the pose they SETTLE
									// into after the swing matches the one they swung in
									auto& as_player = static_cast<game::player&>(*attacker);
									if (as_player.is_combat_stance() != combat_swing)
									{
										as_player.set_combat_stance(combat_swing);
									}
								}
								// a bow has one shot pose whatever the stance; the melee poses carry no bow art
								game::entity_action pose =
									combat_swing ? game::entity_action::attack_combat : game::entity_action::attack_peace;
								if (by_arrow)
								{
									pose = game::entity_action::bow_attack;
								}
								// HB-0840 W.7: the server's haste shortens this swing or shot evenly, before the slow
								if (attacker_remote != nullptr)
								{
									retime_remote_swing(*attacker_remote, static_cast<int>(event->swing_haste_pct));
								}
								attacker->start_action(static_cast<std::uint8_t>(pose));
								// HB-0775: the server's slow percent stretches this swing's wind-up (0 = full)
								if (attacker_remote != nullptr)
								{
									attacker_remote->swing_slow_pct = static_cast<int>(event->swing_slow_pct);
								}
							}
						}
						else if (event->attacker_id == m_player.id() && !by_spell)
						{
							// HB-0840: the haste is set on a shot too; the slow never is (a shot's is 0)
							adopt_own_swing_haste_pct(static_cast<int>(event->swing_haste_pct));
							if (!by_arrow)
							{
								adopt_own_swing_slow_pct(static_cast<int>(event->swing_slow_pct));
							}
						}

						if (by_arrow)
						{
							begin_arrow_shot(*event, attacker);
						}
						else if (by_spell)
						{
							// HB-0401: the motion of a cast - its harm, numbers and recoil come in the spell's own packets
							play_swing_sound(*event, attacker, attacker_remote);
						}
						else
						{
							resolve_melee_event(*event, attacker, target, attacker_remote, target_remote);
						}
#ifdef DEF_CLAUDE_TESTING
						journal_attack_event(*event);
#endif
					}
				}
				// HB-0637: how pending melee swings ended, at their impact
				else if (id == hb::shared::net::message_id::swing_resolutions)
				{
					apply_swing_resolutions(incoming);
				}
				// HB-0375: a bow shot's hit, sent as its arrow lands; shown no earlier than our drawn arrow does
				else if (id == hb::shared::net::message_id::ranged_impact)
				{
					if (const auto impact = hb::shared::net::ranged_impact::deserialize(incoming))
					{
						handle_ranged_impact(*impact);
					}
				}
				// --- spells (protocol.h 0x00BB-0x00BF; spell_learned is handled above, in any phase) --------
				else if (id == hb::shared::net::message_id::spell_cast_begin)
				{
					if (const auto begin = hb::shared::net::spell_cast_begin::deserialize(incoming))
					{
						handle_spell_cast_begin(*begin);
					}
				}
				else if (id == hb::shared::net::message_id::spell_cast_cancelled)
				{
					if (const auto cancelled = hb::shared::net::spell_cast_cancelled::deserialize(incoming))
					{
						handle_spell_cast_cancelled(*cancelled);
					}
				}
				else if (id == hb::shared::net::message_id::spell_cast_resolved)
				{
					if (const auto resolved = hb::shared::net::spell_cast_resolved::deserialize(incoming))
					{
						handle_spell_cast_resolved(*resolved);
					}
				}
				else if (id == hb::shared::net::message_id::spell_hit)
				{
					if (const auto hit = hb::shared::net::spell_hit::deserialize(incoming))
					{
						handle_spell_hit(*hit);
					}
				}
				else if (id == hb::shared::net::message_id::entity_status_effects)
				{
					if (const auto statuses = hb::shared::net::entity_status_effects::deserialize(incoming))
					{
						handle_status_effects(*statuses);
					}
				}
				else if (id == hb::shared::net::message_id::entity_hp)
				{
					// A vitals push: the local player's drives the HUD; a remote's is only recorded (1999 drew no bar).
					if (const auto hp = hb::shared::net::entity_hp::deserialize(incoming))
					{
						if (hp->object_id != m_player.id())
						{
							const auto found = m_remote_entities.find(hp->object_id);
							if (found != m_remote_entities.end())
							{
								found->second.hp = hp->hp;
								found->second.max_hp = hp->max_hp;
#ifdef DEF_CLAUDE_TESTING
								journal_entity_hp(hp->object_id, hp->hp, hp->max_hp);
#endif
							}
						}
						else
						{
							const int prev_hp = m_vitals.hp;
							m_vitals.hp = hp->hp;
							m_vitals.max_hp = hp->max_hp;
							// An HP gain floats a green "+N" in the left column: the local player's only heal readout
							// (user, 2026-09-06). prev > 0 skips a respawn.
							if (hp->hp > prev_hp && prev_hp > 0)
							{
								spawn_progress_readout(readout_pool::health, hp->hp - prev_hp);
							}
							// defensive: an hp update that drops us to 0 also opens the revive flow (the killing
							// attack_event is the usual trigger; this covers a death that arrives without one).
							if (hp->hp <= 0)
							{
								mark_local_player_dead();
							}
						}
					}
				}
				else if (id == hb::shared::net::message_id::vitals_update)
				{
					// the player's stamina + hunger changed (running spends SP; eating restores hunger). No other
					// message carries these incrementally, so mirror them here and let the HUD bars ease over.
					if (const auto v = hb::shared::net::vitals_update::deserialize(incoming))
					{
						// MP and SP gains float in the left column, from 0 too (a sprint or a cast can empty a pool);
						// not while dead, or before the maximum is known (a revive restores HP only)
						if (!m_player_dead && m_vitals.max_mp > 0 && v->mp > m_vitals.mp)
						{
							spawn_progress_readout(readout_pool::mana, v->mp - m_vitals.mp);
						}
						if (!m_player_dead && m_vitals.max_sp > 0 && v->sp > m_vitals.sp)
						{
							spawn_progress_readout(readout_pool::stamina, v->sp - m_vitals.sp);
						}
						m_vitals.mp = v->mp;
						m_vitals.max_mp = v->max_mp;
						m_vitals.sp = v->sp;
						m_vitals.max_sp = v->max_sp;
						m_vitals.hunger = v->hunger;
						m_vitals.max_hunger = v->max_hunger;
						report_hunger();
						m_critical_strike_count = static_cast<int>(v->critical_strikes); // HB-0424
					}
				}
				else if (id == hb::shared::net::message_id::entity_experience)
				{
					// Level/experience changed; a level-up carries the recomputed, full-healed pools.
					if (const auto xp = hb::shared::net::entity_experience::deserialize(incoming))
					{
						if (xp->object_id == m_player.id())
						{
							// the server states the gain (after every multiplier); 0 is not a gain
							if (xp->experience_gained > 0)
							{
								spawn_progress_readout(readout_pool::experience,
								                       static_cast<int>(std::min<std::uint32_t>(
								                           xp->experience_gained, std::numeric_limits<int>::max())));
							}
							const int new_level = static_cast<int>(xp->level);
							if (m_vitals.level > 0 && new_level > m_vitals.level)
							{
								// the local player gained a level: play the one-shot level-up burst at their feet
								const double px = m_player.tile_x() * tile_pixels + tile_pixels / 2.0;
								const double py = m_player.tile_y() * tile_pixels + tile_pixels / 2.0;
								m_effects.spawn_once("player_levelup", px, py, m_context.target, m_context.archives);
								// the level-up sting, plus the character's own cheer (the original layered both)
								m_context.audio.play(sound_bindings::event("stat_gain"));
								play_sound_at(m_player, sound_bindings::character(
									sound_bindings::character_sound::cheer, m_player.look().sex));
							}
							if (m_vitals.level > 0 && new_level > m_vitals.level)
							{
								m_status_feed.push(status_kind::progress, "feed.level_up", {std::to_string(new_level)});
								m_exp_pending_wraps += new_level - m_vitals.level; // the exp bar runs to full first
							}
							m_vitals.level = new_level;
							m_vitals.experience = xp->experience;
							m_vitals.experience_next = xp->experience_next;
							m_vitals.hp = xp->hp;
							m_vitals.max_hp = xp->max_hp;
							m_vitals.mp = xp->mp;
							m_vitals.max_mp = xp->max_mp;
							m_vitals.sp = xp->sp;
							m_vitals.max_sp = xp->max_sp;
						}
					}
				}
				else if (id == hb::shared::net::message_id::stats_updated)
				{
					// Authoritative progression state after a level-up or allocate attempt: adopt it wholesale.
					if (const auto update = hb::shared::net::stats_updated::deserialize(incoming))
					{
						bool attributes_moved = false;
						for (std::size_t i = 0; i < m_stats.attributes.size(); ++i)
						{
							const int value = static_cast<int>(update->stats[i]);
							attributes_moved = attributes_moved || m_stats.attributes[i] != value;
							m_stats.attributes[i] = value;
						}
						// Book tooltips quote stat-scaled ranges (spells.md 4.74): rebuild only on a real change.
						if (attributes_moved)
						{
							m_spell_book_dirty = true;
						}
						m_stats.unspent_points = static_cast<int>(update->unspent_stat_points);
						m_vitals.hp = update->hp;
						m_vitals.max_hp = update->max_hp;
						m_vitals.mp = update->mp;
						m_vitals.max_mp = update->max_mp;
						m_vitals.sp = update->sp;
						m_vitals.max_sp = update->max_sp;
					}
				}
				else if (id == hb::shared::net::message_id::object_appeared)
				{
					// a static map object entered our interest area (server-streamed); store it for drawing
					if (const auto appeared = hb::shared::net::object_appeared::deserialize(incoming))
					{
						// HB-0750: a tree the server keeps felled arrives as the same id again with felled = 1
						const auto standing = m_map_objects.find(appeared->object_id);
						const bool already_felled = standing != m_map_objects.end() && standing->second.felled;
						if (appeared->felled != 0 && standing != m_map_objects.end() && !already_felled)
						{
							fell_object(standing->first, standing->second); // seen standing: it falls, footprint kept
						}
						else if (appeared->felled == 0 || !already_felled)
						{
							// a re-sent id replaces the old placement, so its old footprint goes first (felled = 0: a
							// regrown tree pops back; felled = 1 on first sight: the stump alone, no fall)
							map_object& object = m_map_objects[appeared->object_id];
							unblock_object_tiles(appeared->object_id, object);
							object = map_object{appeared->display_id, appeared->x, appeared->y, appeared->gameobject_id, {}};
							object.felled = appeared->felled != 0;
							block_object_tiles(appeared->object_id, object);
						}
#ifdef DEF_CLAUDE_TESTING
						frame_timing::get().note(frame_mark::objects_appeared);
						note_seen_object_type(appeared->display_id, appeared->gameobject_id); // HB-0802: dev footprints
						apply_spawn_override(appeared->object_id); // HB-0802: moved or removed on this client
#endif
					}
				}
				else if (id == hb::shared::net::message_id::object_vanished)
				{
					if (const auto vanished = hb::shared::net::object_vanished::deserialize(incoming))
					{
						if (const auto found = m_map_objects.find(vanished->object_id); found != m_map_objects.end())
						{
							unblock_object_tiles(found->first, found->second);
							// HB-0645: a depleted node finishes its fade first (update_object_depletion erases it);
							// HB-0666: so does a placed object (a campfire), which fades out instead of blinking away
							// HB-0750: a felled tree streaming out leaves at once (its fade must not end as a stump)
							if (found->second.felled)
							{
								m_map_objects.erase(found);
							}
							else if ((found->second.placed || resource_interaction(found->first) != nullptr)
							    && !found->second.depleted)
							{
								begin_object_depletion(found->first, 0.0);
							}
							else if (!found->second.depleted)
							{
								m_map_objects.erase(found);
							}
						}
#ifdef DEF_CLAUDE_TESTING
						forget_spawn_override_state(vanished->object_id); // HB-0802: a withheld one leaves too
#endif
						if (vanished->object_id == m_strike_object_id)
						{
							m_strike_object_id = 0;
						}
						// an object out of view takes its window and any walk toward it with it
						if (vanished->object_id == m_object_window_id)
						{
							close_object_window_locally("object_vanished");
						}
						if (vanished->object_id == m_pending_object_use_id)
						{
							set_pending_object_use(0, pending_use_object_vanished);
						}
					}
				}
				else if (id == hb::shared::net::message_id::placed_object_lifetimes)
				{
					handle_placed_object_lifetimes(incoming);
				}
				else if (id == hb::shared::net::message_id::cook_progress)
				{
					handle_cook_progress(incoming);
				}
				else if (id == hb::shared::net::message_id::alchemy_open)
				{
					handle_alchemy_open(incoming); // HB-0834: the bowl's use passed
				}
				else if (id == hb::shared::net::message_id::brew_probe_result)
				{
					handle_brew_probe_result(incoming);
				}
				else if (id == hb::shared::net::message_id::special_ability_state)
				{
					handle_special_ability_state(incoming); // HB-0857: our own worn ability's timer
				}
				else if (id == hb::shared::net::message_id::brew_progress)
				{
					handle_brew_progress(incoming);
				}
				else if (id == hb::shared::net::message_id::fishing_state)
				{
					handle_fishing_state(incoming); // HB-0715: our own line
				}
				else if (id == hb::shared::net::message_id::jail_status)
				{
					handle_jail_status(incoming); // HB-0767: our own jail countdown
				}
				else if (id == hb::shared::net::message_id::fishing_bobbers)
				{
					handle_fishing_bobbers(incoming); // HB-0715: other players' bobbers
				}
				else if (id == hb::shared::net::message_id::herb_gather_state)
				{
					handle_herb_gather_state(incoming); // HB-0815: our own pick
				}
				else if (id == hb::shared::net::message_id::herb_gather_motions)
				{
					handle_herb_gather_motions(incoming); // HB-0815: other players' held pick-up pose
				}
				else if (id == hb::shared::net::message_id::object_dialog_open)
				{
					if (const auto open = hb::shared::net::object_dialog_open::deserialize(incoming))
					{
						handle_object_dialog_open(*open);
					}
				}
				else if (id == hb::shared::net::message_id::object_dialog_end)
				{
					if (const auto end = hb::shared::net::object_dialog_end::deserialize(incoming))
					{
						handle_object_dialog_end(*end);
					}
				}
				else if (id == hb::shared::net::message_id::world_clock)
				{
					// The server's clock is a periodic correction; update() walks t every frame.
					if (const auto clock = hb::shared::net::world_clock::deserialize(incoming))
					{
						apply_world_clock(clock->time_scaled, clock->day_seconds, clock->night_seconds);
					}
				}
				else if (id == hb::shared::net::message_id::map_weather)
				{
					// A map's sky levels, cached per map name since the push can precede the switch; applied now if
					// current.
					if (const auto weather = hb::shared::net::map_weather::deserialize(incoming))
					{
						m_pending_weather_by_map[weather->map_name] = {weather->clouds, weather->weather,
						                                               weather->snow_depth, weather->snow_falls != 0};
						const bool current_map = weather->map_name == m_map_name;
						if (current_map)
						{
							m_sky_clouds01 = weather->clouds / weather_level_max;
							m_sky_weather01 = weather->weather / weather_level_max;
							// HB-0905: the depth glides in (the map's first value snaps); snow or rain switches at once
							m_snow_falls = weather->snow_falls != 0;
							set_snow_target(weather->snow_depth / weather_level_max, false);
						}
#ifdef DEF_CLAUDE_TESTING
						// the levels the push carries, and whether they took effect here (a push can race a warp)
						journal_record(journal_channel::state_map, "weather_changed", [&](journal_fields& fields)
						{
							fields.add("map", weather->map_name)
								.add("clouds", weather->clouds)
								.add("weather", weather->weather)
								.add("clouds01", m_sky_clouds01)
								.add("weather01", m_sky_weather01)
								.add("snow_depth", weather->snow_depth)
								.add("snow_falls", weather->snow_falls)
								.add("applied", current_map);
						});
#endif
					}
				}
				else if (id == hb::shared::net::message_id::ground_item_appeared)
				{
					// an item lying on the ground entered our interest area: track it (the renderer draws the top
					// of each tile's stack; begin_pickup grabs the top)
					if (const auto appeared = hb::shared::net::ground_item_appeared::deserialize(incoming))
					{
						ground_item gi;
						const hb::shared::net::item_cache_row* def = m_context.content.item_of(static_cast<std::uint16_t>(appeared->item_id)); // display_id + name are definitional (items cache)
						gi.display_id = def != nullptr ? def->display_id : 0;
						gi.tile_x = appeared->x;
						gi.tile_y = appeared->y;
						gi.z = appeared->z;
						gi.item_id = appeared->item_id;
						gi.owner_id = appeared->owner_id;
						gi.owner_protect_until = appeared->owner_protect_until;
						gi.quantity = appeared->quantity;
						gi.color_id = appeared->color_id;
						gi.affix_id = appeared->affix_id; // HB-0840: the label composes from it
						gi.item_name = def != nullptr ? def->item_name : std::string{};
						m_ground_items[appeared->ground_instance_id] = std::move(gi);
						if (appeared->fresh == hb::shared::net::ground_item_appeared::fresh_landed)
						{
							// just landed in view (stream-ins and re-sends arrive fresh_known and stay silent)
							play_drop_landing(appeared->ground_instance_id, appeared->x, appeared->y);
						}
					}
				}
				else if (id == hb::shared::net::message_id::ground_item_vanished)
				{
					if (const auto vanished = hb::shared::net::ground_item_vanished::deserialize(incoming))
					{
						m_ground_items.erase(vanished->ground_instance_id);
					}
				}
				else if (id == hb::shared::net::message_id::ground_field_appeared)
				{
					// one burning cell of a persistent hazard - placed just now, or streamed in already alight
					if (const auto appeared = hb::shared::net::ground_field_appeared::deserialize(incoming))
					{
						handle_ground_field_appeared(*appeared);
					}
				}
				else if (id == hb::shared::net::message_id::ground_field_vanished)
				{
					if (const auto vanished = hb::shared::net::ground_field_vanished::deserialize(incoming))
					{
						handle_ground_field_vanished(*vanished);
					}
				}
				else if (id == hb::shared::net::message_id::action_notice)
				{
					// a brief reason an action was rejected (drop onto a full tile, full bag, not-your-loot, ...)
					if (const auto notice = hb::shared::net::action_notice::deserialize(incoming))
					{
						const auto code = static_cast<hb::shared::net::notice_code>(notice->code);
						apply_cast_notice(code);
						drop_refused_purchase(code);
						// HB-0715: a refused cast never answers a cancel, so the quiet it armed must not hide a later
						// interruption (server refusals only: our own aim refusals sent nothing)
						if (m_fishing_cast_pending > 0.0 && is_fishing_refusal(code))
						{
							m_fishing_cast_pending = 0.0;
							m_fishing_cancel_quiet = 0.0;
						}
						if (is_brew_refusal(code, notice->subject_item_id))
						{
							m_alchemy_brew_pending = false; // refused before it started: closing has nothing to cancel
						}
						show_notice(code, notice->subject_item_id, notice->required_value);
#ifdef DEF_CLAUDE_TESTING
						// an object request answered with a refusal (range, level, faction, item, cooldown)
						if (m_object_request_in_flight != 0)
						{
							journal_object_use("object_use_refused", m_object_request_in_flight,
							                   std::to_string(notice->code));
							m_object_request_in_flight = 0;
						}
#endif
					}
				}
				else if (id == hb::shared::net::message_id::resurrect_offer)
				{
					// someone cast Resurrection on our corpse: the question goes on OUR screen and nobody
					// else's, and the answer is ours (spells.md 4.50 item 8)
					if (const auto offer = hb::shared::net::resurrect_offer::deserialize(incoming))
					{
						handle_resurrect_offer(*offer);
					}
				}
				else if (id == hb::shared::net::message_id::spell_scan_result)
				{
					// the Scan answer, to the CASTER alone: a snapshot of the target's pools, composed here
					// from a lang.json template because the values ride and the sentence does not (4.60)
					if (const auto result = hb::shared::net::spell_scan_result::deserialize(incoming))
					{
						handle_spell_scan_result(*result);
					}
				}
				else if (id == hb::shared::net::message_id::world_warp)
				{
					// the server teleported us to another map: play the fade transition (the map switch
					// happens at full black, mid-fade), rather than snapping instantly
					if (const auto warp = hb::shared::net::world_warp::deserialize(incoming))
					{
						begin_warp(*warp);
					}
				}
				else if (id == hb::shared::net::message_id::gm_teleport_visual)
				{
					// a GM click-teleport in view (HB-0678): its art is the client's own record, not a spell resolve
					if (const auto visual = hb::shared::net::gm_teleport_visual::deserialize(incoming))
					{
						handle_gm_teleport_visual(*visual);
					}
				}
				else if (id == hb::shared::net::message_id::teleport_tile_appeared)
				{
					// a teleport tile entered our interest area (server-authoritative; we only mark it)
					if (const auto appeared = hb::shared::net::teleport_tile_appeared::deserialize(incoming))
					{
#ifdef DEF_CLAUDE_TESTING
						note_streamed_teleport(appeared->x, appeared->y, true); // HB-0753: the overrides lay over it
#else
						m_teleport_tiles.insert(pack_tile(appeared->x, appeared->y));
						m_teleport_smoke.invalidate();
						note_path_tile_changed(appeared->x, appeared->y);
#endif
					}
				}
				else if (id == hb::shared::net::message_id::teleport_tile_vanished)
				{
					if (const auto vanished = hb::shared::net::teleport_tile_vanished::deserialize(incoming))
					{
#ifdef DEF_CLAUDE_TESTING
						note_streamed_teleport(vanished->x, vanished->y, false);
#else
						m_teleport_tiles.erase(pack_tile(vanished->x, vanished->y));
						m_teleport_smoke.invalidate();
						note_path_tile_changed(vanished->x, vanished->y);
#endif
					}
				}
				else if (id == hb::shared::net::message_id::server_time_response)
				{
					// world-server clock + latency: store the server time + when we synced (the System tab
					// extrapolates a live value); if the token matches our last probe, record the round-trip.
					if (const auto reply = hb::shared::net::server_time_response::deserialize(incoming))
					{
						// both stamps come off the network thread; a reply it did not time falls back to now
						const auto timing = m_connection.probe_timing_of(reply->client_token);
						const auto reply_at = timing.has_value() ? timing->read_at : std::chrono::steady_clock::now();
						m_context.session.has_server_time = true;
						m_context.session.server_unix_seconds = reply->unix_seconds;
						m_context.session.server_synced_at = reply_at;
						if (reply->client_token == m_server_time_token && timing.has_value())
						{
							m_context.session.has_server_ping = true;
							m_context.session.server_ping_ms =
								std::chrono::duration<double, std::milli>(timing->read_at - timing->written_at).count();
#ifdef DEF_CLAUDE_TESTING
							// how the probe's life splits: game-thread queue -> wire, the wire round trip, and
							// wire -> this frame's drain (the part the ping no longer includes)
							journal_record(journal_channel::net_packet, "latency_probe", [&](journal_fields& fields)
							{
								fields.add("round_trip_us", journal_micros(timing->read_at - timing->written_at))
									.add("queue_to_write_us", journal_micros(timing->written_at - m_server_time_sent_at))
									.add("read_to_drain_us",
									     journal_micros(std::chrono::steady_clock::now() - timing->read_at));
							});
#endif
						}
					}
				}
				else if (id == hb::shared::net::message_id::inventory_update)
				{
					// The full owned-item snapshot: rebuild the bag view wholesale.
					if (const auto update = hb::shared::net::inventory_update::deserialize(incoming))
					{
						if (!m_held_items_cache.empty())
						{
							m_held_items_cache.clear(); // HB-0593: our own bag moved (a GM giving to self): ask again
							m_chat.values_changed();
						}
						const std::vector<std::pair<int, bool>> worn_before = worn_gear();
						const std::vector<panel_item> bag_before = m_owned_items; // what a pickup is proven against
						m_owned_items.clear();
						m_equipped_items.clear();
						m_inventory_received = true;
						for (const auto& owned : update->items)
						{
							// The wire carries per-instance state; the definition resolves from the items cache (raw
							// name kept).
							const hb::shared::net::item_cache_row* def =
								m_context.content.item_of(static_cast<std::uint16_t>(owned.item_id));
							panel_item entry;
							entry.row_id = owned.id;
							entry.uiid = owned.uiid;
							entry.item_id = static_cast<int>(owned.item_id);
							entry.location = owned.location;
							entry.pos_x = owned.pos_x;
							entry.pos_y = owned.pos_y;
							entry.pos_z = owned.pos_z;
							entry.quantity = static_cast<int>(owned.quantity);
							// per-instance wear rides the wire (.claude/design/plans/completed/shop-dialog.md): 0 of a positive max =
							// broken (red icon, equip/use blocked, repairable at a blacksmith)
							entry.current_durability = static_cast<int>(owned.current_durability);
							entry.max_durability = static_cast<int>(owned.max_durability);
							entry.is_soulbound = owned.is_soulbound != 0; // HB-0502: bound by its first equip
							entry.color_id = owned.color_id; // HB-0597: this copy's dye; 0 = the definition's tint
							entry.apply_affix_block(owned.affix, owned.unit_value);
							if (def != nullptr)
							{
								apply_item_definition(entry, *def);
							}
							else
							{
								// Cache miss: a placeholder icon rather than a crash.
								hb::log::warning("inventory: item_id {} not in the items cache (placeholder)",
								                 owned.item_id);
							}
							// the description is resolved from loc_item at render (no interim wire placeholder now
							// that the loc cache is delivered); leave it empty as the fallback.
							entry.description.clear();
							if (owned.location == static_cast<std::uint8_t>(game::item_location::equipped))
							{
								// the worn slot rides the wire; 0 falls back to the item's own position
								entry.worn_slot =
									owned.worn_slot != 0 ? static_cast<int>(owned.worn_slot) : entry.equip_position;
								m_equipped_items.push_back(std::move(entry));
							}
							else if (owned.location == static_cast<std::uint8_t>(game::item_location::inventory))
							{
								m_owned_items.push_back(std::move(entry));
							}
						}
						apply_shop_sell_offers();
						play_confirmed_use_gulps(bag_before);
						report_bag_gains(bag_before);
						report_drop();
						if (m_dye_tool_row_id != 0 && find_owned_item_by_row_id(m_dye_tool_row_id) == nullptr)
						{
							m_dye_tool_row_id = 0; // the dye was spent or moved away: the pick ends
						}
						if (m_item_use_state == item_use_state::placing_object
						    && find_owned_item_by_row_id(m_placing_item_row_id) == nullptr)
						{
							cancel_placing_object(false); // the kit left the bag: nothing to place
						}
						m_context.worn_item_ids.clear();
						for (const panel_item& worn : m_equipped_items)
						{
							m_context.worn_item_ids.push_back(worn.item_id);
						}
						// gold changes only through a snapshot, wear also through item_durability_update: refresh the shop wallet read-outs
						// and re-resolve the repair slot so an open shop tracks the new truth
						refresh_shop_wallet();
						if (auto* shop = m_dialogs.find_as<shop_dialog>(dialog_id::shop))
						{
							shop->refresh_repair_slot();
							refresh_shop_lists(); // a ware's room in its one bag stack moves with the bag
						}
						// the book re-judges its rows when the worn gear changed (item, hands, mana save; HB-0388),
						// and while studying, whose prices colour against this wallet (a learn's debit is sent BEFORE
						// its spell_learned); a refresh resets the book's hover, so not on every bag move
						if (m_spell_shop_npc_ucid != 0 || worn_gear() != worn_before)
						{
							m_spell_book_dirty = true;
						}
					}
					else
					{
						// malformed or over the row bound: keep the last view rather than blank the bag
						hb::log::warning("dropped a malformed inventory_update ({} bytes); keeping the last bag view",
						                 incoming.payload.size());
					}
				}
				else if (id == hb::shared::net::message_id::item_durability_update)
				{
					// HB-0335: per-item wear changes; set the durability in place in the bag and the worn list
					if (const auto update = hb::shared::net::item_durability_update::deserialize(incoming))
					{
						for (const auto& changed : update->items)
						{
							panel_item* target = nullptr;
							for (auto* list : {&m_owned_items, &m_equipped_items})
							{
								for (panel_item& candidate : *list)
								{
									if (candidate.row_id == changed.row_id)
									{
										target = &candidate;
										break;
									}
								}
								if (target != nullptr)
								{
									break;
								}
							}
							if (target == nullptr)
							{
								hb::log::debug("item_durability_update: unknown row_id {}; skipped", changed.row_id);
								continue;
							}
							target->current_durability = static_cast<int>(changed.current_durability);
						}
						// tooltips, tints and bars read the lists live; an open repair slot holds a copy, so refresh it
						refresh_shop_wallet(); // Repair All total follows the new wear
						if (auto* shop = m_dialogs.find_as<shop_dialog>(dialog_id::shop))
						{
							shop->refresh_repair_slot();
						}
					}
					else
					{
						hb::log::warning("dropped a malformed item_durability_update ({} bytes); keeping current state",
						                 incoming.payload.size());
					}
				}
				else if (id == hb::shared::net::message_id::npc_interact_open)
				{
					// an NPC interaction opened: the server rolled the greeting; everything displayable
					// resolves from the dialogue cache by id (.claude/design/decisions/npc-dialogue.md)
					if (const auto open = hb::shared::net::npc_interact_open::deserialize(incoming))
					{
						hb::log::info("npc talk: opened with npc {} (greeting {})", open->npc_ucid,
						              open->greeting_id);
						// the bar needs the creature TEMPLATE id (its cache key) - read it off the streamed remote
						if (const auto remote = m_remote_entities.find(open->npc_ucid);
						    remote != m_remote_entities.end())
						{
							m_npc_bar.open_menu(open->npc_ucid, remote->second.creature_id, open->greeting_id);
						}
					}
				}
				else if (id == hb::shared::net::message_id::npc_talk_state)
				{
					// the conversation moved to a talk node (tree entry or a branch)
					if (const auto state = hb::shared::net::npc_talk_state::deserialize(incoming))
					{
						hb::log::info("npc talk: npc {} at node {}", state->npc_ucid, state->node_id);
						m_npc_bar.show_node(state->npc_ucid, state->node_id);
					}
				}
				else if (id == hb::shared::net::message_id::npc_interact_end)
				{
					// the conversation is over (leave acknowledged, a close choice, or a server force-end)
					if (const auto end = hb::shared::net::npc_interact_end::deserialize(incoming))
					{
						hb::log::info("npc talk: ended with npc {}", end->npc_ucid);
						if (m_npc_bar.active() && m_npc_bar.npc_ucid() == end->npc_ucid)
						{
							m_npc_bar.close();
						}
						// an open shop lives inside the interaction: ending it closes the window too
						if (m_shop_npc_ucid == end->npc_ucid)
						{
							clear_shop_state();
							m_dialogs.close_by_id(dialog_id::shop);
						}
						// ...and so does a study (magic-shop.md 5c.1): the book returns to what it was - a walk out of
						// range arrives here too, since the server answers it with npc_interact_end
						if (m_spell_shop_npc_ucid == end->npc_ucid)
						{
							end_spell_study(false);
						}
						// ...and the warehouse (HB-0896): its ucid clears inside, so the close is not a second leave
						if (m_warehouse_npc_ucid == end->npc_ucid)
						{
							close_warehouse();
						}
						// ...and the path window (HB-0629): the ucid clears first, so the close is not a second leave
						if (m_path_npc_ucid == end->npc_ucid)
						{
							m_path_npc_ucid = 0;
							m_dialogs.close_by_id(dialog_id::path_choice);
						}
						// ...and a trainer's learn confirm (HB-0645): the conversation it would answer is over
						if (m_profession_learn_npc_ucid == end->npc_ucid)
						{
							m_profession_learn_npc_ucid = 0;
							m_dialogs.close_by_id(dialog_id::profession_learn_confirm);
						}
					}
				}
				else if (id == hb::shared::net::message_id::shop_sell_offers)
				{
					handle_shop_sell_offers(incoming);
				}
				else if (id == hb::shared::net::message_id::path_choice_result)
				{
					handle_path_choice_result(incoming);
				}
				else if (id == hb::shared::net::message_id::profession_learn_result)
				{
					handle_profession_learn_result(incoming);
				}
				else if (id == hb::shared::net::message_id::profession_unlearn_result)
				{
					handle_profession_unlearn_result(incoming);
				}
				else if (id == hb::shared::net::message_id::spell_shop_open)
				{
					// the picked Spell Shop offering was honoured: the player's own book opens STUDYING with the
					// teacher's list (.claude/design/plans/completed/magic-shop.md sect. 5c.1)
					if (const auto open = hb::shared::net::spell_shop_open::deserialize(incoming))
					{
						begin_spell_study(*open);
					}
				}
				else if (id == hb::shared::net::message_id::warehouse_open)
				{
					// the picked Warehouse offering was honoured: both tabs' snapshots and the stage tables (HB-0896)
					if (const auto open = hb::shared::net::warehouse_open::deserialize(incoming))
					{
						handle_warehouse_open(*open);
					}
				}
				else if (id == hb::shared::net::message_id::warehouse_tab_update)
				{
					// one tab's fresh snapshot after a store, take or expansion
					if (const auto update = hb::shared::net::warehouse_tab_update::deserialize(incoming))
					{
						handle_warehouse_tab_update(*update);
					}
				}
				else if (id == hb::shared::net::message_id::session_ended)
				{
					// HB-0900: remembered for the drop notice that follows the close; nothing is re-sent
					if (const auto ended = hb::shared::net::session_ended::deserialize(incoming))
					{
						m_session_end_reason = ended->reason;
					}
				}
				else if (id == hb::shared::net::message_id::warehouse_closed)
				{
					close_warehouse(); // the interaction ended (walked away, conversation closed)
				}
				else if (id == hb::shared::net::message_id::shop_open)
				{
					// the picked Shop offering was honoured: open the window with the shop's tabs, wares, and
					// the character's buy-back pool (.claude/design/plans/completed/shop-dialog.md, phase 3)
					if (const auto open = hb::shared::net::shop_open::deserialize(incoming))
					{
						// ONE SHOP AT A TIME INSIDE AN INTERACTION: the server closed a running study when it opened
						// this shop, so the book goes back to what it was before the study began
						end_spell_study(false);
						m_shop_npc_ucid = open->npc_ucid;
						m_shop_sell_offers.clear(); // the new shop's offers follow in shop_sell_offers
						apply_shop_sell_offers();
						m_shop_stock.assign(open->stock.begin(), open->stock.end());
						m_shop_sold.assign(open->sold.begin(), open->sold.end());
						// the window replaces the conversation bar (the bar's plate would cover the window's
						// bottom tab strip); closing the window leaves the keeper, like the bar's Leave
						if (m_npc_bar.active() && m_npc_bar.npc_ucid() == open->npc_ucid)
						{
							m_npc_bar.close();
						}
						if (!m_dialogs.is_open(dialog_id::shop))
						{
							m_dialogs.open(dialog_id::shop);
						}
						if (auto* shop = m_dialogs.find_as<shop_dialog>(dialog_id::shop))
						{
							shop->set_capabilities(open->can_buy != 0, open->can_sell != 0, open->can_repair != 0);
						}
						refresh_shop_lists();
						hb::log::info("shop: opened shop {} at npc {} ({} ware(s), {} buy-back row(s))",
						              open->shop_id, open->npc_ucid, open->stock.size(), open->sold.size());
					}
				}
				else if (id == hb::shared::net::message_id::entity_subtitle_changed)
				{
					if (const auto changed = hb::shared::net::entity_subtitle_changed::deserialize(incoming))
					{
						handle_entity_subtitle_changed(*changed);
					}
				}
				else if (id == hb::shared::net::message_id::script_text)
				{
					if (const auto line = hb::shared::net::script_text::deserialize(incoming))
					{
						handle_script_text(*line);
					}
				}
				else if (id == hb::shared::net::message_id::chat_message)
				{
					// a broadcast line, OUR OWN INCLUDED - the client never echoes locally, so this is the
					// single path every message renders through (.claude/design/plans/completed/chat_system.md)
					if (const auto line = hb::shared::net::chat_message::deserialize(incoming))
					{
						m_chat.receive(*line);
					}
				}
				else if (id == hb::shared::net::message_id::whisper_message)
				{
					// HB-0562: a whisper to us, or the server's echo of one we sent (never echoed locally)
					if (const auto line = hb::shared::net::whisper_message::deserialize(incoming))
					{
						m_chat.receive_whisper(*line);
					}
				}
				else if (id == hb::shared::net::message_id::whisper_undelivered)
				{
					if (const auto notice = hb::shared::net::whisper_undelivered::deserialize(incoming))
					{
						m_chat.receive_undelivered(*notice);
					}
				}
				else if (id == hb::shared::net::message_id::whisper_presence)
				{
					if (const auto answer = hb::shared::net::whisper_presence::deserialize(incoming))
					{
						m_chat.receive_presence(*answer);
					}
				}
				else if (id == hb::shared::net::message_id::chat_item_lookup_result)
				{
					// HB-0844: the hovered link's copy, as it is now (or why not)
					if (const auto answer = hb::shared::net::chat_item_lookup_result::deserialize(incoming))
					{
						m_chat.links().receive(*answer);
					}
				}
				else if (id == hb::shared::net::message_id::social_list)
				{
					// HB-0563: both lists and our visibility, whole, at world entry and after every change
					if (const auto list = hb::shared::net::social_list::deserialize(incoming))
					{
						handle_social_list(*list);
					}
				}
				else if (id == hb::shared::net::message_id::friend_presence)
				{
					if (const auto pushed = hb::shared::net::friend_presence::deserialize(incoming))
					{
						handle_friend_presence(*pushed);
					}
				}
				else if (id == hb::shared::net::message_id::social_result)
				{
					if (const auto result = hb::shared::net::social_result::deserialize(incoming))
					{
						handle_social_result(*result);
					}
				}
				else if (id == hb::shared::net::message_id::mail_inbox)
				{
					// HB-0605: the inbox list, after a request and after every ok send, take or delete
					if (const auto inbox = hb::shared::net::mail_inbox::deserialize(incoming))
					{
						handle_mail_inbox(*inbox);
					}
				}
				else if (id == hb::shared::net::message_id::mail_letter)
				{
					if (const auto letter = hb::shared::net::mail_letter::deserialize(incoming))
					{
						handle_mail_letter(*letter);
					}
				}
				else if (id == hb::shared::net::message_id::mail_result)
				{
					if (const auto result = hb::shared::net::mail_result::deserialize(incoming))
					{
						handle_mail_result(*result);
					}
				}
				else if (id == hb::shared::net::message_id::mail_unread)
				{
					if (const auto unread = hb::shared::net::mail_unread::deserialize(incoming))
					{
						handle_mail_unread(*unread);
					}
				}
				else if (id == hb::shared::net::message_id::chat_command_result)
				{
					// the answer to our command, to us only: a local system line, never chat
					if (const auto result = hb::shared::net::chat_command_result::deserialize(incoming))
					{
						m_chat.receive_command_result(result->request_id, static_cast<std::uint16_t>(result->code), result->arguments);
					}
				}
				else if (id == hb::shared::net::message_id::chat_value_options)
				{
					// HB-0593: a held_item_ref list the palette asked for
					if (const auto options = hb::shared::net::chat_value_options::deserialize(incoming))
					{
						receive_chat_value_options(*options);
					}
				}
				else if (id == hb::shared::net::message_id::chat_rejected)
				{
					// The line we sent was refused, to us only (see chat_overlay::reject).
					if (const auto notice = hb::shared::net::chat_rejected::deserialize(incoming))
					{
						m_chat.reject(notice->reason);
					}
				}
				else if (id == hb::shared::net::message_id::shop_state)
				{
					// the buy-back pool changed (a sell / buy-back landed): adopt the new list; the item and
					// gold moves themselves arrive on the accompanying inventory_update
					if (const auto state = hb::shared::net::shop_state::deserialize(incoming))
					{
						if (m_shop_npc_ucid == state->npc_ucid)
						{
							m_shop_sold.assign(state->sold.begin(), state->sold.end());
							refresh_shop_lists();
						}
					}
				}
#ifdef DEF_CLAUDE_TESTING
				else if (id == hb::shared::net::message_id::debug_teleport_table)
				{
					// HB-0753: the current map's teleport rows and every map, for the teleport editor
					if (const auto table = hb::shared::net::debug_teleport_table::deserialize(incoming))
					{
						on_teleport_table(*table);
					}
				}
				else if (id == hb::shared::net::message_id::creature_spawn_region)
				{
					// DEBUG: a creature spawn region for the tint overlay (home anchor + spawn rectangle)
					if (const auto region = hb::shared::net::creature_spawn_region::deserialize(incoming))
					{
						m_creature_spawns.push_back({region->anchor_x, region->anchor_y, region->rect_x,
						                             region->rect_y, region->rect_w, region->rect_h});
					}
				}
#endif
			}
		}
#ifdef DEF_CLAUDE_TESTING
		// ONE place catches every path that can move a stat (entry, entity_hp, vitals_update,
		// entity_experience, an accepted allocate) instead of four hand-maintained emission sites
		journal_stat_deltas();
#endif
		// no ledger within the entry deadline: the claim never went out, so fail the entry rather than wait on it
		if (alive && m_phase == phase::connecting && !m_entry_claim_sent && !entry_resent &&
		    std::chrono::duration<double>(std::chrono::steady_clock::now() - m_ledger_requested_at).count() >=
		        hb::shared::net::world_enter_deadline_seconds)
		{
			hb::log::warning("no cache ledger from the world within {} s", hb::shared::net::world_enter_deadline_seconds);
			mark_enter_failed("world.enter_failed_connect");
		}
		else if (!alive && m_phase == phase::connecting && !entry_resent)
		{
			hb::log::warning("world connection dropped before entry");
			mark_enter_failed("world.enter_failed_connect");
		}
		// A drop after entry (mid-warp included); mark_connection_lost moves the phase, so it fires once.
		else if (!alive && m_phase == phase::entered)
		{
			mark_connection_lost();
		}
	}

	void in_game_screen::handle_entity_subtitle_changed(const hb::shared::net::entity_subtitle_changed& changed)
	{
		const auto found = m_remote_entities.find(changed.object_id);
		// an entity we do not know, or a slot past the three, changes nothing
		if (found == m_remote_entities.end() || changed.slot >= hb::shared::net::subtitle_slot_count)
		{
			return;
		}
		found->second.subtitles[changed.slot] = changed.line;
		found->second.subtitle_view.stale = true;
#ifdef DEF_CLAUDE_TESTING
		const std::string* text = m_context.content.script_string_of(changed.line.subtitle_id);
		journal_record(journal_channel::state_entity, "subtitle_changed", [&](journal_fields& fields)
		{
			fields.add("object_id", changed.object_id)
				.add("slot", changed.slot)
				.add("subtitle_id", changed.line.subtitle_id)
				.add("has_colour", changed.line.has_colour != 0)
				.add("text", text != nullptr ? std::string_view(*text) : std::string_view{})
				.add("resolved", text != nullptr);
		});
#endif
	}

	void in_game_screen::handle_script_text(const hb::shared::net::script_text& line)
	{
		// The server-notice line (action_notice's), for notify and announce alike; an id the cache lacks shows nothing.
		const std::string* text = m_context.content.script_string_of(line.string_id);
		const bool to_all =
			line.audience == static_cast<std::uint8_t>(hb::shared::net::script_text_audience::announce);
		if (text != nullptr && !text->empty())
		{
			// an announce is the world speaking to everyone; a notify is about this player
			show_notice_text(*text, to_all ? status_kind::world : status_kind::info);
		}
#ifdef DEF_CLAUDE_TESTING
		const bool announced =
			line.audience == static_cast<std::uint8_t>(hb::shared::net::script_text_audience::announce);
		journal_record(journal_channel::state_player, "script_text", [&](journal_fields& fields)
		{
			fields.add("string_id", line.string_id)
				.add("audience", announced ? "announce" : "notify")
				.add("text", text != nullptr ? std::string_view(*text) : std::string_view{})
				.add("resolved", text != nullptr);
		});
#endif
	}

	void in_game_screen::announce_mastery_gains(const std::vector<hb::shared::net::character_mastery_entry>& before,
	                                            const std::vector<hb::shared::net::character_mastery_entry>& after)
	{
		bool gained = false;
		for (const hb::shared::net::character_mastery_entry& now : after)
		{
			int previous = 0;
			for (const hb::shared::net::character_mastery_entry& was : before)
			{
				if (was.mastery_id == now.mastery_id)
				{
					previous = static_cast<int>(was.mastery);
				}
			}
			const int rise = static_cast<int>(now.mastery) - previous;
			if (rise <= 0)
			{
				continue;
			}
			std::string name = item_text::mastery_name(m_context.content, now.mastery_id);
			if (name.empty())
			{
				name = std::to_string(now.mastery_id); // raw until the roster is delivered
			}
			m_status_feed.push(status_kind::progress, "feed.mastery_gain", {std::to_string(rise), std::move(name)});
			gained = true;
		}
		if (gained)
		{
			m_context.audio.play(sound_bindings::event("mastery_gain")); // 1999 E23, once per snapshot
		}
	}

	// HB-0794: the server pushes statistics only while the Statistics tab is showing, so only the edges are sent. A
	// fresh subscribe drops the held snapshot, so the tab shows its loading line, never a stale page.
	void in_game_screen::reconcile_statistics_subscription(bool tab_showing)
	{
		if (tab_showing == m_statistics_subscribed || !m_networked)
		{
			return;
		}
		m_statistics_subscribed = tab_showing;
		if (tab_showing)
		{
			m_statistics_received = false;
		}
		hb::shared::net::statistics_request request;
		request.subscribe = tab_showing ? request.subscribe_value : request.unsubscribe_value;
		m_connection.queue(request.serialize());
	}

} // namespace hb::client
