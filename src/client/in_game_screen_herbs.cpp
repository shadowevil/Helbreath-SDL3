#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING

#include "shared/game/animation.h" // direction_count
#include "shared/game/direction.h"
#include "shared/game/entity_action.h"
#include "shared/net/protocol.h"

#include <cstdint>
#include <string>
#include <string_view>

// The in-game screen's herbalism (HB-0815, plans/herbalism_contracts.md A): a click on a plant walks in and sends
// object_interact_request (begin_object_use); the server times the 2 s pick, detects every cancel but a plain world
// click, and says how it ended. This side holds the pick-up pose and writes the feed lines. Members declared in
// in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;
	namespace net = hb::shared::net;

	namespace
	{
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] std::string_view herb_phase_name(net::herb_gather_phase phase)
		{
			switch (phase)
			{
			case net::herb_gather_phase::started:
				return "started";
			case net::herb_gather_phase::gathered:
				return "gathered";
			case net::herb_gather_phase::ruined:
				return "ruined";
			case net::herb_gather_phase::cancelled:
				return "cancelled";
			default:
				return "unknown";
			}
		}

		[[nodiscard]] std::string_view herb_reason_name(net::herb_gather_end_reason reason)
		{
			switch (reason)
			{
			case net::herb_gather_end_reason::none:
				return "none";
			case net::herb_gather_end_reason::interrupted:
				return "interrupted";
			case net::herb_gather_end_reason::bag_full:
				return "bag_full";
			case net::herb_gather_end_reason::gone:
				return "gone";
			default:
				return "unknown";
			}
		}
#endif
	}

	void in_game_screen::hold_herb_pose(game::entity& body)
	{
		body.start_action(static_cast<std::uint8_t>(game::entity_action::pickup));
		body.hold_action_frame(herb_hold_frame, herb_hold_periods);
	}

	bool in_game_screen::release_herb_pose(game::entity& body)
	{
		if (static_cast<game::entity_action>(body.action()) != game::entity_action::pickup)
		{
			return false; // a step, a flinch or a death took the body out of the pose already
		}
		body.release_frame_hold();
		return true;
	}

	void in_game_screen::play_herb_gather_sound(voice_handle& voice, double world_x, double world_y,
	                                            std::uint32_t gatherer_id)
	{
		stop_herb_gather_sound(voice);
		voice = m_context.audio.play_stoppable(sound_bindings::event("herb_gather"), world_x, world_y, gatherer_id);
	}

	void in_game_screen::stop_herb_gather_sound(voice_handle& voice)
	{
		// the clip runs the length of a whole pick, so it belongs to the pick (as the cooking loop does to a craft)
		m_context.audio.stop(voice);
		voice = invalid_voice_handle;
	}

	void in_game_screen::release_own_herb_pose()
	{
		if (!m_herb_holding)
		{
			return;
		}
		m_herb_holding = false;
		if (release_herb_pose(m_player))
		{
			// the pickup's own settle (update) stands the body up once frames 2..3 have played
			m_swing_busy_seconds = m_player.action_seconds_left();
		}
	}

	void in_game_screen::cancel_herb_gather_for_click()
	{
		if (m_herb_gather_object_id == 0 || !m_networked)
		{
			return;
		}
		m_connection.queue(net::herb_gather_cancel_request{}.serialize()); // answered cancelled / none: no feed line
		m_herb_gather_object_id = 0;
		stop_herb_gather_sound(m_herb_voice);
		// the body stands now, with no settle pending, so the click's own action (a pickup, a step) is not refused
		if (m_herb_holding)
		{
			m_herb_holding = false;
			if (static_cast<game::entity_action>(m_player.action()) == game::entity_action::pickup)
			{
				m_player.start_rest();
			}
			m_swing_busy_seconds = 0.0;
		}
	}

	void in_game_screen::reset_herb_gather()
	{
		m_herb_gather_object_id = 0;
		m_herb_interrupt_hold = 0.0;
		stop_herb_gather_sound(m_herb_voice);
		release_own_herb_pose();
	}

	void in_game_screen::handle_herb_gather_state(const net::message& incoming)
	{
		const auto state = net::herb_gather_state::deserialize(incoming);
		if (!state.has_value())
		{
			return;
		}
#ifdef DEF_CLAUDE_TESTING
		journal_herb_gather_state(*state);
#endif
		if (state->state == net::herb_gather_phase::started)
		{
			m_herb_gather_object_id = state->object_id;
			// deliberate: a pick that replaced an interrupted one is the news, so the held "you stop gathering" drops
			m_herb_interrupt_hold = 0.0;
			const auto plant = m_map_objects.find(state->object_id);
			const int plant_x = plant != m_map_objects.end() ? plant->second.tile_x : m_player.tile_x();
			const int plant_y = plant != m_map_objects.end() ? plant->second.tile_y : m_player.tile_y();
			// heard at the plant, as a strike sounds at its node
			play_herb_gather_sound(m_herb_voice, plant_x * tile_pixels + tile_pixels / 2.0,
			                       plant_y * tile_pixels + tile_pixels / 2.0, m_player.id());
			if (m_player_dead || m_player.is_moving())
			{
				return; // A.7: a move the player started takes over at once (the server cancels on the step)
			}
			const int dx = plant_x - m_player.tile_x();
			const int dy = plant_y - m_player.tile_y();
			if (dx != 0 || dy != 0)
			{
				m_player.set_direction(static_cast<std::uint8_t>(game::direction_from_delta(dx, dy)));
			}
			m_swing_busy_seconds = 0.0; // a settle still pending from an earlier pickup must not stand the hold up
			hold_herb_pose(m_player);
			m_herb_holding = true;
			return;
		}
		switch (state->state)
		{
		case net::herb_gather_phase::gathered:
			m_status_feed.push(status_kind::loot, "feed.herb_gathered",
			                   {cached_item_name(state->item_id), std::to_string(state->qty)});
			break;
		case net::herb_gather_phase::ruined:
			m_status_feed.push(status_kind::warning, "feed.herb_ruined", {cached_item_name(state->item_id)});
			break;
		case net::herb_gather_phase::cancelled:
			if (state->reason == net::herb_gather_end_reason::interrupted)
			{
				m_herb_interrupt_hold = herb_interrupt_hold_seconds; // shown by update_herb_gathering unless death follows
			}
			else if (state->reason == net::herb_gather_end_reason::bag_full)
			{
				show_local_notice("world.notice.herb_bag_full", status_kind::warning);
			}
			else if (state->reason == net::herb_gather_end_reason::gone)
			{
				show_local_notice("feed.herb_gone", status_kind::info);
			}
			break; // reason none: the player's own click, not news
		default:
			return; // an unknown state: the enums pass unchecked on the wire
		}
		m_herb_gather_object_id = 0;
		stop_herb_gather_sound(m_herb_voice);
		release_own_herb_pose();
	}

	void in_game_screen::handle_herb_gather_motions(const net::message& incoming)
	{
		const auto motions = net::herb_gather_motions::deserialize(incoming);
		if (!motions.has_value())
		{
			return;
		}
		for (const net::herb_gather_motion_entry& entry : motions->entries)
		{
			// an unknown gatherer is ignored; only a player picks
			const auto found = m_remote_entities.find(entry.entity_id);
			if (found == m_remote_entities.end() || found->second.is_creature || found->second.sim == nullptr)
			{
				continue;
			}
			remote_entity& gatherer = found->second;
			if (entry.phase == net::herb_motion_phase::hold)
			{
				if (gatherer.dead || entry.direction >= game::direction_count)
				{
					continue;
				}
				gatherer.sim->set_direction(entry.direction);
				hold_herb_pose(*gatherer.sim);
				gatherer.herb_holding = true;
				// heard at the gatherer: the motion names no plant, and the plant is within a tile of them
				play_herb_gather_sound(gatherer.herb_voice, gatherer.sim->tile_x() * tile_pixels + tile_pixels / 2.0,
				                       gatherer.sim->tile_y() * tile_pixels + tile_pixels / 2.0, entry.entity_id);
			}
			else if (entry.phase == net::herb_motion_phase::finish && gatherer.herb_holding)
			{
				stop_herb_gather_sound(gatherer.herb_voice);
				gatherer.herb_holding = false;
				static_cast<void>(release_herb_pose(*gatherer.sim)); // the remote settle stands it up after
			}
		}
	}

	void in_game_screen::update_herb_gathering(double step_seconds)
	{
		// a hold no end state released ran out: the body stands rather than stay on the last pickup frame
		if (m_herb_holding && m_player.action_finished()
		    && static_cast<game::entity_action>(m_player.action()) == game::entity_action::pickup)
		{
			m_herb_holding = false;
			m_player.start_rest();
		}
		if (m_herb_interrupt_hold <= 0.0)
		{
			return;
		}
		m_herb_interrupt_hold -= step_seconds;
		if (m_herb_interrupt_hold <= 0.0 && !m_player_dead)
		{
			show_local_notice("feed.herb_interrupted", status_kind::info);
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void in_game_screen::journal_herb_gather_state(const net::herb_gather_state& state)
	{
		journal_record(journal_channel::state_player, "herb_gather_state", [&state](journal_fields& fields)
		               {
			               fields.add("state", herb_phase_name(state.state))
				               .add("reason", herb_reason_name(state.reason))
				               .add("object", state.object_id)
				               .add("item_id", state.item_id)
				               .add("qty", state.qty)
				               .add("gather_ms", state.gather_ms);
		               });
	}
#endif
}
