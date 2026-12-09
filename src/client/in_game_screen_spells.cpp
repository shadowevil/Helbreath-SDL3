#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "content_cache.h"
#include "dialogs.h"
#include "lang.h"

#include "shared/game/creature.h"
#include "shared/game/entity_action.h" // post_action_move_hold_seconds, shared with the server
#include "shared/game/item.h"          // item_set_bonus (the Hero set flourish)
#include "shared/game/attack_reach.h"   // within_attack_reach, the one attack circle
#include "shared/game/spell.h"          // spell_target
#include "shared/game/tile_geometry.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The in-game screen's spell client: arming, casting, wind-ups, the spell wire messages and their visuals.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;
	namespace units = hb::shared::units;

	//=============================================================================
	// Casting is two clicks (spells.md 4.32): ARM starts the server's wind-up, RELEASE carries the aim.
	// Nothing is predicted; the client decides only which spell and where.
	//=============================================================================

	void in_game_screen::arm_spell(const spell_arm& armed)
	{
		// One request at a time (HB-0851): spam while an arm awaits its begin, or a wind-up runs, sends nothing.
		if (cast_request_in_flight())
		{
			return;
		}
		// A re-arm replaces the arm (spells.md 4.35d); the old arm's cancel echo is expected, not a world cancel.
		// A deferred arm never reached the server, so there is nothing of it to cancel or echo.
		const bool replacing_server_arm = m_networked && m_cast_spell_row_id != 0 && !m_cast_arm_deferred &&
		                                  (m_cast_arm != spell_arm_state::none || is_charging_spell());
		if (replacing_server_arm && armed.spell_id == 0)
		{
			// The new arm is local-only, so cancel the server's arm explicitly before it is overwritten.
			send_spell_cancel();
		}
		if (replacing_server_arm)
		{
			m_cast_cancel_echo_pending = true;
		}
		// Selecting a spell only arms it and asks for the wind-up; everything visible is the server's answer.
		m_last_spell = armed; // HB-0633: Ctrl+1..3 saves it to a slot, 4 recasts it
		m_cast_spell_id = armed.display_id;
		m_cast_spell_row_id = armed.spell_id;
		m_cast_effect_id.clear();
		m_cast_arm = spell_arm_state::armed;
		m_cast_begun = false; // this arm's own spell_cast_begin is still to come
		m_cast_aim_held = false;
		// A cast starts only on an exact tile (HB-0447): mid-step, the walk ends on the landing tile and the arm waits.
		m_has_move_goal = false;
		m_mouse_held = false; // a held walk must not re-path past the landing tile
		m_path.clear();
		m_path_index = 0;
		m_cast_arm_deferred = m_player.move_progress() < 1.0;
		if (m_cast_arm_deferred)
		{
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::visual_effect, "spell_arm_deferred", [&](journal_fields& fields)
			{
				fields.add("spell", m_cast_spell_id);
			});
#endif
			return;
		}
		// Arm with the current facing; the arm request also cancels any previous arm (4.35d).
		send_spell_arm(m_cast_spell_row_id, static_cast<game::direction>(m_player.facing()));
	}

	void in_game_screen::send_deferred_arm()
	{
		if (!m_cast_arm_deferred || m_player.move_progress() < 1.0)
		{
			return;
		}
		m_cast_arm_deferred = false;
		if (m_has_move_goal || m_player.is_moving())
		{
			m_player.start_rest(); // the step has landed: settle on this tile before the wind-up
		}
		m_has_move_goal = false;
		send_spell_arm(m_cast_spell_row_id, static_cast<game::direction>(m_player.facing()));
	}

	bool in_game_screen::cast_request_in_flight() const
	{
		if (!m_networked || m_cast_spell_row_id == 0 || m_cast_arm_deferred)
		{
			return false; // local-only arms and deferred arms have sent nothing
		}
		if (is_charging_spell())
		{
			return true;
		}
		// Awaiting spell_cast_begin; a refusal notice disarms, and a silent drop lapses by the deadline.
		const std::chrono::duration<double> waited = std::chrono::steady_clock::now() - m_cast_arm_sent_at;
		return m_cast_arm == spell_arm_state::armed && !m_cast_begun && waited.count() < cast_arm_answer_seconds;
	}

	bool in_game_screen::cast_aim_open() const
	{
		// A local-only arm or an offline screen has no server wind-up to wait out.
		if (m_cast_spell_row_id == 0 || !m_networked)
		{
			return true;
		}
		return m_cast_begun && !is_charging_spell() && !m_cast_arm_deferred;
	}

	void in_game_screen::aim_held_press_at_ready()
	{
		if (!m_cast_aim_held || m_cast_arm != spell_arm_state::armed || !cast_aim_open())
		{
			return;
		}
		m_cast_aim_held = false;
		// as if clicked at this moment, on whatever is under the cursor now
		cast_armed_spell(m_context.mouse_x, m_context.mouse_y);
	}

	void in_game_screen::cast_armed_spell(int screen_x, int screen_y)
	{
		if (m_cast_spell_id.empty())
		{
			return;
		}
		// No aim before the wind-up is over (HB-0447): the click is ignored; a held press aims at the ready.
		if (!cast_aim_open())
		{
			m_cast_aim_held = true;
#ifdef DEF_CLAUDE_TESTING
			journal_cast_click_ignored(screen_x, screen_y, cast_ignored_charging);
#endif
			return;
		}
		// A destination spell aims at a tile alone, and only a good one is sent (HB-0411).
		if (const hb::shared::net::spell_cache_row* destination = armed_destination_row(); destination != nullptr)
		{
			cast_destination_spell(screen_x, screen_y, *destination);
			return;
		}
		const game::tile_coord cursor_tile = tile_at_screen(screen_x, screen_y);
		// Aim is entity then tile for every spell: the silhouette's own tile, never the pixel's ground tile.
		// Legality is the server's (spells.md 4.56); our own body wins only where it is drawn on top.
		const cursor_pick hit = pick_at(screen_x, screen_y);
		const self_pick self = self_pick_at(screen_x, screen_y, hit);
		const remote_entity* picked = (!self.hides_pick && hit.identifiable) ? remote_of(hit.id) : nullptr;
		std::uint32_t target_id = 0;
		game::tile_coord tile = cursor_tile;
		if (picked != nullptr && picked->sim != nullptr)
		{
			target_id = hit.id;
			tile.x = picked->sim->tile_x();
			tile.y = picked->sim->tile_y();
		}
		else if (self.on_sprite)
		{
			target_id = m_player.id();
			tile.x = m_player.tile_x();
			tile.y = m_player.tile_y();
		}
		// Face the aim as the player turns; a self-cast keeps its facing (direction_to returns south for zero).
		const bool aiming_at_own_tile = tile.x == m_player.tile_x() && tile.y == m_player.tile_y();
		game::direction dir = static_cast<game::direction>(m_player.facing());
		if (!aiming_at_own_tile)
		{
			dir = game::direction_to(m_player.tile_x(), m_player.tile_y(), tile.x, tile.y);
		}
		// The aim goes to the server, which sends back everything shown; the caster turns to face it.
		m_player.set_direction(static_cast<std::uint8_t>(dir));
		send_spell_release(m_cast_spell_row_id, target_id, tile.x, tile.y, dir);
#ifdef DEF_CLAUDE_TESTING
		journal_cast_aim(target_id, tile, cursor_tile, picked == nullptr && self.on_sprite);
#endif

		if (m_cast_spell_row_id != 0)
		{
			// The aim is sent but the arm is not spent: a refused aim stays re-clickable, and further clicks are
			// swallowed until the server answers (it drops a second release as an anti-cheat signal).
			m_cast_arm = spell_arm_state::released;
			return;
		}
		// No server spell (dev Magic page): compose locally with its own movement lock.
		const double from_x = m_player.tile_x() * tile_pixels + tile_pixels / 2.0;
		const double from_y = m_player.tile_y() * tile_pixels + tile_pixels / 2.0;
		const double to_x = tile.x * tile_pixels + tile_pixels / 2.0;
		const double to_y = tile.y * tile_pixels + tile_pixels / 2.0;
		m_spells.cast(m_cast_spell_id, dir, from_x, from_y, to_x, to_y,
		              cast_launch_fraction * caster_body_height);
		m_cast_lock_seconds = m_spells.cast_length(m_cast_spell_id);
		if (m_cast_lock_seconds > 0.0)
		{
			m_has_move_goal = false;
			m_path.clear();
			m_path_index = 0;
		}
		// A local-only cast consumes its arm at the click; a server spell is disarmed by its resolve.
		disarm_spell();
	}

	const hb::shared::net::spell_cache_row* in_game_screen::armed_destination_row() const
	{
		if (m_cast_spell_row_id == 0)
		{
			return nullptr; // a local-only arm has no cache row and no aim rule
		}
		const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(m_cast_spell_row_id);
		const bool destination =
			row != nullptr && row->target_kind == static_cast<std::uint16_t>(game::spell_target::destination);
		return destination ? row : nullptr;
	}

	destination_aim::verdict in_game_screen::destination_verdict(game::tile_coord tile,
	                                                             const hb::shared::net::spell_cache_row& row) const
	{
		if (tile.x == m_player.tile_x() && tile.y == m_player.tile_y())
		{
			return destination_aim::verdict::own_tile;
		}
		// the server's own rule: the shared attack circle (HB-0415), at the row's cast_range_tiles
		if (!game::within_attack_reach(tile.x - m_player.tile_x(), tile.y - m_player.tile_y(), row.cast_range_tiles))
		{
			return destination_aim::verdict::out_of_range;
		}
		return destination_tile_verdict(tile);
	}

	destination_aim::verdict in_game_screen::destination_tile_verdict(game::tile_coord tile) const
	{
		// mirrors the server's destination_tile_open: not our own tile, walkable, no living body
		if (tile.x == m_player.tile_x() && tile.y == m_player.tile_y())
		{
			return destination_aim::verdict::own_tile;
		}
		if (!m_map.is_passable(tile.x, tile.y))
		{
			return destination_aim::verdict::not_walkable;
		}
		if (tile_entity_occupied(tile.x, tile.y))
		{
			return destination_aim::verdict::occupied;
		}
		return destination_aim::verdict::valid;
	}

	void in_game_screen::cast_destination_spell(int screen_x, int screen_y, const hb::shared::net::spell_cache_row& row)
	{
		const game::tile_coord tile = tile_at_screen(screen_x, screen_y);
		const destination_aim::verdict verdict = destination_verdict(tile, row);
		if (verdict != destination_aim::verdict::valid)
		{
			// a bad tile sends nothing and the cast stays armed (the patch is already red under the cursor)
#ifdef DEF_CLAUDE_TESTING
			journal_aim_patch("click_refused", destination_aim::verdict_name(verdict));
#endif
			return;
		}
		const game::direction dir = game::direction_to(m_player.tile_x(), m_player.tile_y(), tile.x, tile.y);
		m_player.set_direction(static_cast<std::uint8_t>(dir));
		// exactly that tile and no target: the entity pick plays no part in a destination
		send_spell_release(m_cast_spell_row_id, 0, tile.x, tile.y, dir);
#ifdef DEF_CLAUDE_TESTING
		journal_cast_aim(0, tile, tile, false);
#endif
		m_destination_aim.lock(m_context.target, tile);
		m_released_destination = tile; // the warp that lands here is our Teleport (begin_warp)
		m_released_destination_seconds = released_destination_window_seconds;
		m_released_destination_is_gm = false;
#ifdef DEF_CLAUDE_TESTING
		journal_aim_patch("lock", destination_aim::verdict_name(verdict));
#endif
		m_cast_arm = spell_arm_state::released; // a refusal walks it back to armed
	}

	bool in_game_screen::gm_teleport_available() const
	{
		// The viewer is a GM when the role-filtered command list carries /teleport (by id); the toggle is the server's.
		const auto& commands = m_context.content.chat_commands();
		return std::any_of(commands.begin(), commands.end(),
		                   [](const hb::shared::game::chat_command_def& entry)
		                   { return entry.id == gm_teleport_command_id; });
	}

	void in_game_screen::request_gm_teleport(int screen_x, int screen_y)
	{
		if (!m_networked || !gm_teleport_available())
		{
			return;
		}
		// a released Teleport spell's claim is never replaced; the GM's own earlier claim is, once it is old enough
		// that a silently dropped request (toggle off, refused tile) cannot lock the GM out
		if (m_released_destination.has_value())
		{
			const double claim_age = released_destination_window_seconds - m_released_destination_seconds;
			if (!m_released_destination_is_gm || claim_age < gm_teleport_retry_seconds)
			{
				return;
			}
		}
		const game::tile_coord tile = tile_at_screen(screen_x, screen_y);
		// the tile rule alone: a GM has no range, and no spell row is involved
		const destination_aim::verdict verdict = destination_tile_verdict(tile);
		if (verdict != destination_aim::verdict::valid)
		{
#ifdef DEF_CLAUDE_TESTING
			journal_aim_patch("click_refused", destination_aim::verdict_name(verdict));
#endif
			return;
		}
		// no facing here: the server may refuse (its toggle is off), so the turn waits for the warp (begin_warp)
		hb::shared::net::gm_teleport_request request;
		request.tile_x = static_cast<std::uint16_t>(tile.x);
		request.tile_y = static_cast<std::uint16_t>(tile.y);
		m_connection.queue(request.serialize());
		m_released_destination = tile; // the warp that lands here is our own teleport (begin_warp): no fade, no reload
		m_released_destination_seconds = released_destination_window_seconds;
		m_released_destination_is_gm = true;
	}

	void in_game_screen::disarm_spell()
	{
		m_cast_spell_id.clear();
		m_cast_spell_row_id = 0;
		m_cast_arm = spell_arm_state::none;
		m_cast_begun = false;
		m_cast_arm_deferred = false;
		m_cast_aim_held = false;
		// The local cast is over: the single reset point for the cancel-echo flag.
		m_cast_cancel_echo_pending = false;
		if (dialog* book = m_dialogs.find(dialog_id::spell_book); book != nullptr)
		{
			static_cast<spell_book_dialog*>(book)->clear_selection();
		}
	}

	bool in_game_screen::has_cancellable_cast() const
	{
		// Any cast the player can still call off (spells.md 4.35 point 4).
		return !m_cast_spell_id.empty() || is_charging_spell();
	}

	void in_game_screen::cancel_armed_cast()
	{
		// The player gave the cast up (right-click or a step): tell the server (4.35c); local arms need nothing.
		const bool server_cast = m_networked && (m_cast_spell_row_id != 0 || is_charging_spell());
		if (server_cast)
		{
			send_spell_cancel(); // sent BEFORE the teardown, so its journal row still names the live cast
		}
		abandon_local_cast();
		if (server_cast)
		{
			// The echo is counted AFTER disarm_spell zeroed the counter, so the spell_cast_cancelled coming
			// back is recognised as our own doing rather than as the world taking a cast away.
			m_cast_cancel_echo_pending = true;
		}
	}

	void in_game_screen::apply_cast_notice(hb::shared::net::notice_code code)
	{
		if (code == hb::shared::net::notice_code::no_valid_target)
		{
			// a GM click-teleport (HB-0678) has no arm to walk back; its refusal still ends the own-teleport claim
			m_released_destination.reset();
		}
		// What a refusal does to the arm (spells.md 4.32); world cancels arrive as spell_cast_cancelled instead.
		switch (code)
		{
		case hb::shared::net::notice_code::out_of_range:
		case hb::shared::net::notice_code::no_valid_target:
		case hb::shared::net::notice_code::magic_forbidden:
		case hb::shared::net::notice_code::already_protected:
		case hb::shared::net::notice_code::safe_mode_forbids:
			// already_protected (4.46) and safe_mode_forbids belong here too: nothing was spent, so the arm is kept.
			return_release_to_armed();
			break;
		case hb::shared::net::notice_code::cast_interrupted:
		case hb::shared::net::notice_code::cast_failed:
			// Over without resolving (fizzle, death, warp): release the wind-up and drop the arm; idempotent.
			abandon_local_cast();
			break;
		case hb::shared::net::notice_code::not_enough_mana:
		case hb::shared::net::notice_code::spell_on_cooldown:
		case hb::shared::net::notice_code::int_too_low:
		case hb::shared::net::notice_code::level_too_low:
		case hb::shared::net::notice_code::spirit_too_low:
			// A refused arm: nothing to end, but the book's lit row must go. The three stat codes act identically.
			disarm_spell();
			break;
		case hb::shared::net::notice_code::status_forbids:
		case hb::shared::net::notice_code::item_required:
		case hb::shared::net::notice_code::hands_not_free:
			// item_required / hands_not_free (HB-0388): a gated spell refused at arm, release or resolve (the last
			// also brings spell_cast_cancelled). Only hands_not_free is cast-only; all take the arm-aware refusal.
			apply_status_refusal();
			break;
		default:
			break; // every other notice is about something that is not a cast
		}
	}

	void in_game_screen::return_release_to_armed()
	{
		if (m_cast_arm == spell_arm_state::released)
		{
			m_cast_arm = spell_arm_state::armed;
			m_released_destination.reset(); // refused: no warp is coming for that tile
			// a destination spell's patch was locked at the click: the refusal sets it tracking again (HB-0411)
			if (m_destination_aim.locked())
			{
				m_destination_aim.unlock();
#ifdef DEF_CLAUDE_TESTING
				journal_aim_patch("unlock", "refused");
#endif
			}
		}
	}

	void in_game_screen::abandon_local_cast()
	{
		m_cast_lock_seconds = 0.0; // the LOCAL-only cast hold, if this was a dev-page cast
		m_released_destination.reset(); // the cast is over without a warp
		// the wind-up's own output goes with the wind-up: pose, rune circle, charge voice, overhead name
		end_local_wind_up();
		m_say.clear_cast(m_player.id());
		disarm_spell(); // arm state + the book's row highlight, and it zeroes the echo counter
	}

	void in_game_screen::apply_status_refusal()
	{
		// With nothing armed it was an attack, a pickup or an object use, and the notice is all there is.
		if (m_cast_arm == spell_arm_state::armed)
		{
			disarm_spell();
		}
		else
		{
			return_release_to_armed();
		}
	}

	void in_game_screen::begin_server_wind_up(double charge_seconds, hb::shared::game::direction facing)
	{
		end_charge_output(); // a second begin replaces the first rather than stacking two circles
		m_server_cast_seconds = charge_seconds;
		// rooted for the wind-up, exactly as the server has us rooted: drop any walk in progress so the
		// caster stops where they stand rather than being rubber-banded back a step at a time
		m_has_move_goal = false;
		m_path.clear();
		m_path_index = 0;
		m_player.set_direction(static_cast<std::uint8_t>(facing));
		m_player.start_action(game::entity_action::spell_charge);

		// the feet effect, paced to fill the wind-up however the sheet was authored
		const double feet_x = m_player.tile_x() * tile_pixels + tile_pixels / 2.0;
		const double feet_y = m_player.tile_y() * tile_pixels + tile_pixels / 2.0;
		// At ground level, under the caster; the handle is kept so a refusal, death or warp can end it (IS-0011).
		m_charge_effect = m_effects.spawn_once(m_effects.binding(spell_charge_role), feet_x, feet_y, m_context.target,
		                                       m_context.archives, charge_seconds, true);

		// The wind-up voice at the clip's natural speed (spells.md 4.82); only an abandoned cast cuts it.
		m_charge_voice = m_context.audio.play_stoppable(
			sound_bindings::character(sound_bindings::character_sound::cast, m_player.look().sex), feet_x,
			feet_y, m_player.id());
	}

	void in_game_screen::end_local_wind_up()
	{
		if (m_server_cast_seconds <= 0.0)
		{
			return;
		}
		m_server_cast_seconds = 0.0;
		// End the wind-up's own output with it (IS-0011); a remote cast's circle must not outlive its caster.
		end_charge_output();
		if (!m_player_dead)
		{
			m_player.start_rest(); // settle out of the charge pose
		}
	}

	void in_game_screen::end_charge_output()
	{
		m_effects.stop(m_charge_effect);
		m_context.audio.stop(m_charge_voice);
		m_charge_effect = invalid_effect_handle;
		m_charge_voice = invalid_voice_handle;
	}

	void in_game_screen::announce_cast_name(std::uint32_t caster_id, std::uint16_t spell_id)
	{
		// THE SPELL'S NAME, never the caster's (4.11): who cast it is answered by which character is playing
		// the animation, and the hover nameplate still answers "who is that" independently.
		const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(spell_id);
		if (row == nullptr || row->spell_name.empty())
		{
			return; // the cache has never delivered this spell: say nothing rather than invent a label
		}
		// server-authored content, resolved through the cache with the RAW internal name as the fallback, so
		// an un-localized spell reads `blizzard` over the caster on purpose (the house localization rule)
		namespace loc = hb::shared::game::localization;
		m_say.announce_cast(caster_id, m_context.content.localization().resolve(
		                                   loc::ns_spell, row->spell_name, loc::field_name, row->spell_name));
	}

	//=============================================================================
	// Spells on the wire (spells.md; protocol.h 0x00BB-0x00BF + 0x00C6 in, 0x00C3-0x00C5 out): the client
	// asks and renders exactly what comes back; the aim arrives on spell_cast_resolved, not on begin.
	//=============================================================================

	void in_game_screen::send_spell_arm(std::uint16_t spell_id, hb::shared::game::direction facing)
	{
		if (spell_id == 0 || !m_networked)
		{
			return; // an arm with no server spell behind it (the dev harness), or an offline screen
		}
		// Step 1: starts the wind-up and carries no aim; the server answers with spell_cast_begin.
		m_cast_arm_sent_at = std::chrono::steady_clock::now();
		hb::shared::net::spell_arm_request arm;
		arm.spell_id = spell_id;
		arm.direction = static_cast<std::uint8_t>(facing);
		m_connection.queue(arm.serialize());
	}

	void in_game_screen::send_spell_release(std::uint16_t spell_id, std::uint32_t target_id, int tile_x,
	                                        int tile_y, hb::shared::game::direction facing)
	{
		if (spell_id == 0 || !m_networked)
		{
			return; // an arm with no server spell behind it (the dev harness), or an offline screen
		}
		// Step 2: sent only once the wind-up is over (HB-0447).
		hb::shared::net::spell_release_request release;
		release.spell_id = spell_id;
		release.target_id = target_id;
		// the aim ALWAYS rides, even for an entity-aimed spell: the fields are fixed-size and the server
		// validates whichever one the spell's target_kind makes meaningful
		release.tile_x = static_cast<std::uint16_t>(std::max(0, tile_x));
		release.tile_y = static_cast<std::uint16_t>(std::max(0, tile_y));
		release.direction = static_cast<std::uint8_t>(facing);
		// The latch and a held Ctrl sampled at the release (spells.md 4.36, HB-0378); the server decides what a
		// held Ctrl means for a cast.
		release.attack_modes = attack_modes_now();
		m_connection.queue(release.serialize());
	}

	void in_game_screen::send_spell_cancel()
	{
		if (!m_networked)
		{
			return; // an offline screen: there is no server holding a cast to release
		}
		// No payload: the server drops whatever this caster has armed; a cancel racing the resolve is a no-op.
		const hb::shared::net::spell_cancel_request cancel;
		m_connection.queue(cancel.serialize());
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "spell_cancel_sent", [&](journal_fields& fields)
		{
			fields.add("spell", m_cast_spell_id)
				.add("remaining_ms", static_cast<std::int64_t>(m_server_cast_seconds * units::milliseconds_per_second + 0.5));
		});
#endif
	}

	void in_game_screen::handle_spell_cast_begin(const hb::shared::net::spell_cast_begin& begin)
	{
		// The server's own cast_ms paces the circle; there is no client number to prefer.
		const double charge_seconds = std::max(0.0, begin.cast_ms / units::milliseconds_per_second);
		// begin.tile_x / tile_y are the caster's tile, not an aim. The overhead spell name (4.11) goes up at begin.
		announce_cast_name(begin.caster_id, begin.spell_id);
		if (begin.caster_id == m_player.id())
		{
			m_cast_begun = true; // the wind-up is the server's now; an instant cast has none to wait out
			// Casting draws the weapon (HB-0389): 1999 UseMagic asked for combat mode as the cast began, after its
			// own checks; the server's begin is that moment. The stance swap leaves the charge pose and arm alone.
			if (!m_player.is_combat_stance())
			{
				request_stance_change(true);
			}
			// Our own cast: the pose, circle, voice and root all start here, paced to the server's cast_ms.
			if (charge_seconds <= 0.0)
			{
				aim_held_press_at_ready(); // an instant cast is ready at once
				return;
			}
			begin_server_wind_up(charge_seconds, static_cast<hb::shared::game::direction>(begin.direction));
#ifdef DEF_CLAUDE_TESTING
			journal_spell_cast_begin(begin);
#endif
			return;
		}
		const auto found = m_remote_entities.find(begin.caster_id);
		if (found == m_remote_entities.end() || found->second.sim == nullptr)
		{
			return; // a caster outside our view: nothing to draw it on
		}
		remote_entity& caster = found->second;
		end_remote_charge(caster); // a second begin replaces the first rather than stacking two circles
		if (charge_seconds <= 0.0)
		{
			return; // an instant cast has no wind-up to show
		}
		caster.charge_seconds_left = charge_seconds;
		// face the caster at what they are aiming at, so the charge pose points the right way
		caster.sim->set_direction(begin.direction);
		caster.sim->start_action(static_cast<std::uint8_t>(game::entity_action::spell_charge));
		// The rune circle on someone else's feet, at ground level, paced to the server's window.
		const double feet_x = caster.sim->tile_x() * tile_pixels + tile_pixels / 2.0;
		const double feet_y = caster.sim->tile_y() * tile_pixels + tile_pixels / 2.0;
		caster.charge_effect = m_effects.spawn_once(m_effects.binding(spell_charge_role), feet_x, feet_y, m_context.target,
		                                            m_context.archives, charge_seconds, true);
		// the caster's voice, positional like every other character sound (a distant cast is quiet)
		play_sound_at(*caster.sim, sound_bindings::character(sound_bindings::character_sound::cast,
		                                                     caster.sim->look().sex));
#ifdef DEF_CLAUDE_TESTING
		journal_spell_cast_begin(begin);
#endif
	}

	void in_game_screen::handle_spell_cast_cancelled(const hb::shared::net::spell_cast_cancelled& cancelled)
	{
		// A wind-up ended without firing on a caster we see: its circle, pose, voice and name come down.
		m_say.clear_cast(cancelled.caster_id);
#ifdef DEF_CLAUDE_TESTING
		const bool own_cast = cancelled.caster_id == m_player.id();
		journal_record(journal_channel::visual_effect, "spell_cast_cancelled", [&](journal_fields& fields)
		{
			fields.add("caster", cancelled.caster_id)
				.add("mine", own_cast)
				.add("echo", own_cast && m_cast_cancel_echo_pending);
		});
#endif
		if (cancelled.caster_id != m_player.id())
		{
			if (const auto found = m_remote_entities.find(cancelled.caster_id); found != m_remote_entities.end())
			{
				end_remote_charge(found->second);
			}
			return;
		}
		m_cast_lock_seconds = 0.0;
		m_released_destination.reset(); // a cancelled cast sends no warp
		end_local_wind_up();
		// Whose cancel was this? Only the re-arm's echo must not disarm; every other cancel does.
		// The flag fails safe: a lost one costs a re-pick, and it is reset on every route that ends a cast.
		if (m_cast_arm == spell_arm_state::none)
		{
			m_cast_cancel_echo_pending = false; // nothing local left to protect: a pending echo is stale
		}
		if (m_cast_cancel_echo_pending)
		{
			m_cast_cancel_echo_pending = false; // one echo per local abandon; the next cancel is news again
			return;
		}
		disarm_spell();
	}

	void in_game_screen::end_remote_charge(remote_entity& caster)
	{
		m_effects.stop(caster.charge_effect);
		caster.charge_effect = invalid_effect_handle;
		if (caster.charge_seconds_left > 0.0 && caster.sim != nullptr && !caster.dead)
		{
			caster.sim->start_rest(); // settle out of the charge pose
		}
		caster.charge_seconds_left = 0.0;
	}

	void in_game_screen::play_set_bonus(std::uint32_t object_id, std::uint8_t set_bonus)
	{
		if (set_bonus != static_cast<std::uint8_t>(game::item_set_bonus::hero_item_flameburst))
		{
			return; // none (or a bonus this client has no look for) plays nothing
		}
		const game::entity* wearer = world_entity_of(object_id);
		if (wearer == nullptr)
		{
			return; // out of view: nobody here sees it
		}
		const double feet_x = wearer->tile_x() * tile_pixels + tile_pixels / 2.0;
		const double feet_y = wearer->tile_y() * tile_pixels + tile_pixels / 2.0;
		m_effects.spawn_once(m_effects.binding(hero_item_flameburst_role), feet_x, feet_y, m_context.target, m_context.archives);
	}

	// GM click-teleport art (HB-0678). Deliberately duplicates what the Teleport spell plays (the gm_teleport record
	// copies "recall" in spells.json) so GM tools never depend on player content: removing spell 65 or Recall leaves
	// this intact. Decision: .claude/design/decisions/gm-tools.md "GM commands are self-contained".
	void in_game_screen::handle_gm_teleport_visual(const hb::shared::net::gm_teleport_visual& visual)
	{
		const double origin_x = visual.from_x * tile_pixels + tile_pixels / 2.0;
		const double origin_y = visual.from_y * tile_pixels + tile_pixels / 2.0;
		const double to_x = visual.to_x * tile_pixels + tile_pixels / 2.0;
		const double to_y = visual.to_y * tile_pixels + tile_pixels / 2.0;
		// one beat at the landing tile: the authored art is the whole picture, as for a one-beat spell resolve
		m_spells.cast_volley_beat(gm_teleport_display_id, static_cast<game::direction>(visual.direction), origin_x,
		                          origin_y, to_x, to_y, cast_launch_fraction * caster_body_height, 0.0, 0, true, 0.0,
		                          0.0, gm_teleport_cast_key);
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "gm_teleport_visual", [&](journal_fields& fields)
		{
			fields.add("mover", visual.mover_id)
				.add("from_x", visual.from_x)
				.add("from_y", visual.from_y)
				.add("to_x", visual.to_x)
				.add("to_y", visual.to_y)
				.add("display", gm_teleport_display_id);
		});
#endif
	}

	void in_game_screen::handle_spell_cast_resolved(const hb::shared::net::spell_cast_resolved& resolved)
	{
		play_set_bonus(resolved.caster_id, resolved.set_bonus);
		// the wind-up is over the moment the cast lands, for a remote caster as much as for us
		if (resolved.caster_id == m_player.id())
		{
			// The cast fired, so its cry plays out (spells.md 4.82); let the handle go before ending the wind-up.
			m_charge_voice = invalid_voice_handle;
			end_local_wind_up();
			// The arm is spent here and only here; the book row un-lights (as Game.cpp:32499).
			disarm_spell();
		}
		else if (const auto found = m_remote_entities.find(resolved.caster_id); found != m_remote_entities.end())
		{
			end_remote_charge(found->second);
		}
		const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(resolved.spell_id);
		// The server starts the cooldown at this release (and only here); a spell_on_cooldown refusal never restarts it.
		if (resolved.caster_id == m_player.id() && row != nullptr && row->cooldown_ms > 0)
		{
			spell_cooldown& cooldown = m_spell_cooldowns[resolved.spell_id];
			cooldown.total_seconds = row->cooldown_ms / units::milliseconds_per_second;
			cooldown.ready_at = std::chrono::steady_clock::now()
			                    + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
			                        std::chrono::duration<double>(cooldown.total_seconds));
		}
		if (row == nullptr || row->display_id.empty())
		{
			// the cache does not hold this spell: draw NOTHING rather than guess at a look. The hits and the
			// statuses still apply - they carry their own meaning - so the cast is felt, not seen.
			hb::log::warning("spell resolve for unknown spell id {} (cache miss) - no visual", resolved.spell_id);
			return;
		}
		const double origin_x = resolved.origin_x * tile_pixels + tile_pixels / 2.0;
		const double origin_y = resolved.origin_y * tile_pixels + tile_pixels / 2.0;
		const auto direction = static_cast<hb::shared::game::direction>(resolved.direction);

		// REMEMBER THE SCHEDULE, so the spell_hit messages that follow can be placed on it. A hit says WHO
		// and HOW MUCH and never WHEN; the beat that named that target is the when.
		resolved_cast& memory = m_resolved_casts.emplace_back();
		memory.cast_id = resolved.cast_id;

		// Beat timing: the wire orders and spaces the beats, the authored volley sets the duration.
		std::vector<int> wire_offsets;
		wire_offsets.reserve(resolved.beats.size());
		for (const hb::shared::net::spell_beat& beat : resolved.beats)
		{
			wire_offsets.push_back(static_cast<int>(beat.offset_ms));
		}
		const std::vector<double> beat_delays = m_spells.beat_delays(row->display_id, wire_offsets);

		// One beat means the authored art is the whole picture; many beats mean the server owns the footprint.
		const bool authored_volley = resolved.beats.size() == 1;

		// The damaged footprint in whole tiles (2n+1 per axis); it sizes both the volley and the climax (spells.md
		// 4.33).
		const double block_width = row->area_x_tiles > 0 ? row->area_x_tiles * 2.0 + 1.0 : 0.0;
		const double block_height = row->area_y_tiles > 0 ? row->area_y_tiles * 2.0 + 1.0 : 0.0;

		// The wire names no look any more (the field was always 0): 0 = compose the pick here.
		constexpr int default_beat_variant = 0;
		// A RAY (God's Hand) voices its own launch and draws the aim beat as its impact (cast_ray, below); the band
		// never reaches the aim, so the beat ON the aim tile is the zone's.
		const bool ray = m_spells.has_ray(row->display_id);
		std::optional<double> ray_arrival;
		bool sounded = ray;
		std::size_t beat_index = 0;
		for (const hb::shared::net::spell_beat& beat : resolved.beats)
		{
			const double delay = beat_delays[beat_index++];
			const double to_x = beat.tile_x * tile_pixels + tile_pixels / 2.0;
			const double to_y = beat.tile_y * tile_pixels + tile_pixels / 2.0;
			const bool ray_zone_beat = ray && beat.tile_x == resolved.aim_x && beat.tile_y == resolved.aim_y;
			// A beat is a tile, not a hit: its target_id is only an anchor for numbers that arrive separately.
			if (ray_zone_beat)
			{
				ray_arrival = std::max(ray_arrival.value_or(0.0), delay);
			}
			else if (authored_volley)
			{
				m_spells.cast_volley_beat(row->display_id, direction, origin_x, origin_y, to_x, to_y,
				                          cast_launch_fraction * caster_body_height, delay, default_beat_variant,
				                          !sounded, block_width, block_height, resolved.cast_id);
			}
			else
			{
				m_spells.cast_beat(row->display_id, direction, origin_x, origin_y, to_x, to_y,
				                   cast_launch_fraction * caster_body_height, delay, default_beat_variant, !sounded,
				                   resolved.cast_id);
			}
			sounded = true;
			if (beat.target_id != 0)
			{
				// the FIRST beat naming a target wins: a corridor may cross the same character twice, and the
				// flinch belongs with the first thing that reached them
				const auto already = std::find_if(memory.anchors.begin(), memory.anchors.end(),
				                                  [&](const std::pair<std::uint32_t, double>& anchor)
				                                  { return anchor.first == beat.target_id; });
				if (already == memory.anchors.end())
				{
					memory.anchors.push_back({beat.target_id, delay});
				}
			}
		}
		// The ray lands with the zone's beat; with none drawn (the aim off-map) it lands after the last beat.
		if (ray)
		{
			double arrival = ray_arrival.value_or(0.0);
			if (!ray_arrival && !beat_delays.empty())
			{
				arrival = *std::max_element(beat_delays.begin(), beat_delays.end());
			}
			m_spells.cast_ray(row->display_id, origin_x, origin_y, resolved.aim_x * tile_pixels + tile_pixels / 2.0,
			                  resolved.aim_y * tile_pixels + tile_pixels / 2.0, arrival, resolved.cast_id);
		}
		// The climax, once, on the aimed tile, after the last beat.
		if (m_spells.has_end_burst(row->display_id) && !beat_delays.empty())
		{
			const double last_beat = *std::max_element(beat_delays.begin(), beat_delays.end());
			const double aim_x = resolved.aim_x * tile_pixels + tile_pixels / 2.0;
			const double aim_y = resolved.aim_y * tile_pixels + tile_pixels / 2.0;
			// THE BLOCK IS THE ROW'S, not the spell file's - measured once above the beat loop, because the
			// volley is now sized by the same box and the two must not be able to disagree.
			m_spells.cast_end_burst(row->display_id, direction, origin_x, origin_y, aim_x, aim_y,
			                        cast_launch_fraction * caster_body_height, last_beat, block_width,
			                        block_height);
		}
		// Place any hits that arrived before their schedule; the server's ordering is not ours to depend on.
		for (pending_impact& impact : m_pending_impacts)
		{
			if (impact.cast_id != resolved.cast_id)
			{
				continue;
			}
			for (const std::pair<std::uint32_t, double>& anchor : memory.anchors)
			{
				if (anchor.first == impact.target_id)
				{
					impact.remaining_seconds = anchor.second;
					break;
				}
			}
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "spell_cast_resolved", [&](journal_fields& fields)
		{
			fields.add("cast", resolved.cast_id)
				.add("caster", resolved.caster_id)
				.add("spell", resolved.spell_id)
				.add("display", row->display_id)
				.add("beats", resolved.beats.size());
		});
#endif
	}

	void in_game_screen::mark_spell_word(pending_impact& impact, std::string_view line_id, bool local_is_involved)
	{
		impact.label = std::string(lang::get(line_id));
		impact.show_number = local_is_involved;
		impact.flinch = false;
	}

	bool in_game_screen::is_local_side(std::uint32_t object_id) const
	{
		if (object_id == m_player.id())
		{
			return true;
		}
		const remote_entity* remote = remote_of(object_id);
		return remote != nullptr && remote->is_creature && remote->summoned && remote->summoner_id == m_player.id();
	}

	bool in_game_screen::readout_is_local(std::uint32_t source_id, std::uint32_t target_id) const
	{
		// Only our side's blows and the ones it takes read out; a fight between two others shows none (HB-0401).
		return is_local_side(source_id) || is_local_side(target_id);
	}

	void in_game_screen::mark_evaded(pending_impact& impact, evade_source source, bool local_is_involved)
	{
		mark_spell_word(impact, evade_word_line, local_is_involved);
		impact.evade = source;
	}

	void in_game_screen::queue_combat_word(std::uint32_t target_id, std::string_view line_id, double impact_seconds,
	                                       bool shown)
	{
		pending_impact impact;
		impact.target_id = target_id;
		impact.remaining_seconds = impact_seconds;
		mark_spell_word(impact, line_id, shown);
		m_pending_impacts.push_back(std::move(impact));
	}

	void in_game_screen::spawn_evade_word(const pending_impact& impact, double foot_world_x,
	                                      double readout_world_y)
	{
		const bool already_showing = std::any_of(m_damage_numbers.begin(), m_damage_numbers.end(),
		                                         [&](const damage_number& number)
		                                         { return number.evade && number.anchor_id == impact.target_id; });
		if (!already_showing)
		{
			spawn_spell_number(impact.target_id, impact.amount, foot_world_x, readout_world_y, impact.from_spell,
			                   impact.element, impact.label, impact.is_heal, impact.splash);
			m_damage_numbers.back().evade = true;
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_damage, "evade_word", [&](journal_fields& fields)
		{
			fields.add("target", impact.target_id)
				.add("source", impact.evade == evade_source::melee ? "melee" : "spell")
				.add("shown", !already_showing);
		});
#endif
	}

	void in_game_screen::mark_spell_landed(pending_impact& impact, const hb::shared::net::spell_hit& hit,
	                                       bool local_is_involved) const
	{
		// amount is damage, or HEALING as a NEGATIVE. A landed payload of 0 is legitimate (a status-only
		// outcome) and reads out as nothing rather than as "-0pts".
		impact.amount = std::abs(hit.amount);
		impact.is_heal = hit.amount < 0;
		// A heal on the local player reads out from the entity_hp push only (user, 2026-09-06: no double "+N");
		// exact because the applied delta and the pool gain are always the same figure.
		impact.show_number =
			local_is_involved && hit.amount != 0 && !(impact.is_heal && hit.target_id == m_player.id());
		// Only damage staggers (user, 2026-09-06): heals and status-only payloads do not flinch.
		impact.flinch = hit.amount > 0;
		// A survived hit sounds its recoil (1999 sent magic damage as the blow's damage motion).
		impact.hit_sounds = impact.from_spell && hit.amount > 0 && hit.killed == 0;
	}

	void in_game_screen::handle_spell_hit(const hb::shared::net::spell_hit& hit)
	{
		const auto result = static_cast<hb::shared::game::spell_hit_result>(hit.result);
		const auto element = static_cast<hb::shared::game::damage_element>(hit.element);
		// Read out on the beat that anchored this target; the ordinary path now that hits follow the resolve.
		double delay = 0.0;
		for (const resolved_cast& cast : m_resolved_casts)
		{
			if (cast.cast_id != hit.cast_id)
			{
				continue;
			}
			for (const std::pair<std::uint32_t, double>& anchor : cast.anchors)
			{
				if (anchor.first == hit.target_id)
				{
					delay = std::max(0.0, anchor.second - cast.age_seconds);
					break;
				}
			}
			break;
		}
		// Only a blow the local player dealt or took reads out; the flinch is not gated.
		const bool local_is_involved = readout_is_local(hit.caster_id, hit.target_id);
		// HB-0354: surviving damage staggers us on the server from now (a heal is a negative amount)
		if (hit.target_id == m_player.id() && hit.amount > 0 && hit.killed == 0)
		{
			note_local_stagger();
		}
		pending_impact impact;
		impact.target_id = hit.target_id;
		impact.remaining_seconds = delay;
		// A spell is decided by spell_id alone: a status tick has spell_id 0 and element 0 (Magic, 4.73b).
		impact.from_spell = hit.spell_id != 0;
		impact.element = element;
		impact.cast_id = hit.cast_id;
		// Direct or splash, straight off the wire; a separate axis from `result`.
		impact.splash = hit.splash != 0;
		switch (result)
		{
		case hb::shared::game::spell_hit_result::resisted:
			// A resist reads out as a word, so it is not mistaken for a cast that never fired.
			mark_spell_word(impact, "spell.hit.resisted", local_is_involved);
			break;
		case hb::shared::game::spell_hit_result::immune:
			mark_spell_word(impact, "spell.hit.immune", local_is_involved);
			break;
		case hb::shared::game::spell_hit_result::evaded:
			mark_evaded(impact, evade_source::spell, local_is_involved);
			break;
		case hb::shared::game::spell_hit_result::landed:
		default:
			mark_spell_landed(impact, hit, local_is_involved);
			break;
		}
		m_pending_impacts.push_back(impact);

		// death: exactly as a killing swing is handled, so a spell kill and a melee kill retire a body the
		// same way (the corpse fades on the server's entity_vanished rather than popping)
		if (hit.killed != 0)
		{
			if (hit.target_id == m_player.id())
			{
				mark_local_player_dead();
				play_sound_at(m_player, sound_bindings::character(sound_bindings::character_sound::dying,
				                                                  m_player.look().sex));
			}
			else if (const auto found = m_remote_entities.find(hit.target_id); found != m_remote_entities.end())
			{
				remote_entity& target = found->second;
				end_remote_charge(target); // a caster killed mid-wind-up takes its circle with it
				target.dead = true;
				if (target.sim != nullptr)
				{
					target.sim->start_action(target.is_creature
					                             ? static_cast<std::uint8_t>(game::creature_action::dying)
					                             : static_cast<std::uint8_t>(game::entity_action::dying));
					if (target.is_creature)
					{
						play_creature_sound(target, sound_bindings::creature_sound::dying);
					}
					else
					{
						play_sound_at(*target.sim,
						              sound_bindings::character(sound_bindings::character_sound::dying,
						                                        target.sim->look().sex));
					}
				}
			}
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_damage, "spell_hit", [&](journal_fields& fields)
		{
			fields.add("cast", hit.cast_id)
				.add("caster", hit.caster_id)
				.add("target", hit.target_id)
				.add("spell", hit.spell_id)
				.add("element", static_cast<int>(hit.element))
				.add("result", static_cast<int>(hit.result))
				.add("killed", hit.killed != 0)
				.add("splash", hit.splash != 0)
				.add("amount", hit.amount)
				.add("delay", delay);
		});
#endif
	}

	void in_game_screen::handle_ground_field_appeared(const hb::shared::net::ground_field_appeared& appeared)
	{
		const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(appeared.spell_id);
		if (row == nullptr || row->display_id.empty())
		{
			// Cache miss: say so once and draw nothing; the hazard's hits still read out.
			hb::log::warning("ground field cell {} names unknown spell id {} (cache miss) - no visual",
			                 appeared.field_cell_id, appeared.spell_id);
			return;
		}
		// THE TILE CENTRE, exactly as a beat's is. A cell is one tile and nothing about it is sub-tile.
		const double world_x = appeared.x * tile_pixels + tile_pixels / 2.0;
		const double world_y = appeared.y * tile_pixels + tile_pixels / 2.0;
		m_spells.place_field_cell(appeared.field_cell_id, appeared.field_id, row->display_id, world_x, world_y,
		                          appeared.age_ms, appeared.remaining_ms);
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "ground_field_appeared", [&](journal_fields& fields)
		{
			fields.add("cell", appeared.field_cell_id)
				.add("field", appeared.field_id)
				.add("spell", appeared.spell_id)
				.add("display", row->display_id)
				.add("tile_x", static_cast<int>(appeared.x))
				.add("tile_y", static_cast<int>(appeared.y))
				.add("age_ms", appeared.age_ms)
				.add("remaining_ms", appeared.remaining_ms)
				.add("caster", appeared.caster_id);
		});
#endif
	}

	void in_game_screen::handle_ground_field_vanished(const hb::shared::net::ground_field_vanished& vanished)
	{
		const auto reason = static_cast<hb::shared::game::field_vanish_reason>(vanished.reason);
		// Expiry and removal play the outro; leaving the interest area does not (unknown codes play it).
		const bool play_outro = reason != hb::shared::game::field_vanish_reason::left_area;
		m_spells.retire_field_cell(vanished.field_cell_id, play_outro);
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "ground_field_vanished", [&](journal_fields& fields)
		{
			fields.add("cell", vanished.field_cell_id)
				.add("reason", static_cast<int>(vanished.reason))
				.add("outro", play_outro);
		});
#endif
	}

	void in_game_screen::handle_status_effects(const hb::shared::net::entity_status_effects& statuses)
	{
		// The message is the complete list: assign, never merge; remaining_ms is only a display hint.
		// The revision bump tells the fade a fresh remaining_ms landed.
		if (statuses.object_id == m_player.id())
		{
			m_player_statuses = statuses.statuses;
			++m_player_statuses_revision;
			// STAMPED HERE, at delivery, because the icon row and the overlay fade both turn remaining_ms into
			// an absolute deadline and the frame that consumes it is later than the frame that received it.
			m_player_statuses_received_at = std::chrono::steady_clock::now();
		}
		else if (const auto found = m_remote_entities.find(statuses.object_id); found != m_remote_entities.end())
		{
			found->second.statuses = statuses.statuses;
			++found->second.statuses_revision;
			found->second.statuses_received_at = std::chrono::steady_clock::now();
		}
#ifdef DEF_CLAUDE_TESTING
		// Journal what the id resolves to as well; an empty pair means the cache is not delivered.
		journal_record(journal_channel::state_entity, "status_effects", [&](journal_fields& fields)
		{
			fields.add("object", statuses.object_id).add("count", statuses.statuses.size());
			if (!statuses.statuses.empty())
			{
				const hb::shared::net::active_status_entry& first = statuses.statuses.front();
				fields.add("first_status", first.status_effect_id)
					.add("first_remaining_ms", first.remaining_ms)
					.add("first_stacks", first.stacks);
				const hb::shared::net::status_effect_cache_row* row =
					m_context.content.status_effect_of(first.status_effect_id);
				fields.add("first_name", row != nullptr ? row->internal_name : std::string{})
					.add("first_aura", row != nullptr ? row->display_id : std::string{});
			}
		});
#endif
	}

	void in_game_screen::handle_spell_scan_result(const hb::shared::net::spell_scan_result& result)
	{
		// The scan answer (spells.md 4.60): a snapshot drawn as a transient reading, composed here from values;
		// the name resolves through the content cache or shows raw.
		const std::string display_name = titled_creature_name(result.target_name); // HB-0638: with its title
		m_status_feed.push(status_kind::info, "world.spell_scan_result",
		                   {display_name, std::to_string(result.hp), std::to_string(result.max_hp),
		                    std::to_string(result.mp), std::to_string(result.max_mp)});
		hb::log::debug("scan: target {} ({}) hp {}/{} mp {}/{}", result.target_id, result.target_name, result.hp,
		               result.max_hp, result.mp, result.max_mp);
	}
} // namespace hb::client
