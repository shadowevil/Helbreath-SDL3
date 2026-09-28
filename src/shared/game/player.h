#pragma once

#include "shared/game/entity.h"
#include "shared/game/entity_action.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace hb::shared::game
{

	// A player character. Owns the PLAYER action model (the 12-action entity_action set + its timing
	// table, entity_action.h) - the generic entity base knows none of it. Player-specific rules (stats,
	// stance handling, equipment effects on timing) live here too. Both client and server instantiate
	// this same class for the same character.
	class player final : public entity
	{
	public:
		player() = default;

		// keep the generic index overload visible alongside the typed one below
		using entity::start_action;

		// typed convenience so player call sites read in the player's own action vocabulary
		bool start_action(entity_action next)
		{
			return entity::start_action(static_cast<std::uint8_t>(next));
		}

		[[nodiscard]] bool is_combat_stance() const { return m_combat_stance; }

		// Set the stance (false = peace, true = combat). Reflects IMMEDIATELY in the current pose - including
		// mid-slide: a stand/walk swaps to the same-timing combat/peace variant via swap_action, so neither the
		// tile slide nor the gait restarts (no delay on the user's toggle). A mid-attack toggle just sets the
		// flag; the next stand/walk picks it up. Subsequent start_move/start_rest also honor it (walk_action /
		// rest_action are stance-aware below).
		void set_combat_stance(bool combat)
		{
			m_combat_stance = combat;
			switch (static_cast<entity_action>(action()))
			{
			case entity_action::stand_peace:
			case entity_action::stand_combat:
				swap_action(static_cast<std::uint8_t>(combat ? entity_action::stand_combat
				                                              : entity_action::stand_peace));
				break;
			case entity_action::walk_peace:
			case entity_action::walk_combat:
				swap_action(static_cast<std::uint8_t>(combat ? entity_action::walk_combat
				                                              : entity_action::walk_peace));
				break;
			default:
				break;
			}
		}

		// peace <-> combat stance flip (mid-move safe; see set_combat_stance)
		void toggle_stance() { set_combat_stance(!m_combat_stance); }

		// PvP opt-in (player-only). civilian cannot initiate attacks on enemy-faction players; the relationship
		// computation reads it (see relationship.h). Faction lives on the base entity; this and the criminal
		// counter are the player-only identity state.
		[[nodiscard]] engagement get_engagement() const { return m_engagement; }
		void set_engagement(engagement value) { m_engagement = value; }

		// criminal counter: > 0 means flagged (red nameplate; an open target anyone may attack; every entity
		// reads back hostile to them - see relationship.h rule 0). Moved by the server ONLY: +1 for killing a
		// protected player outside the mutual-combat window, -1 for each of the criminal's own deaths
		// (world_runtime's judge_player_kill and kill_player). Clamped at 0.
		[[nodiscard]] int get_criminal_count() const { return m_criminal_count; }
		void set_criminal_count(int value) { m_criminal_count = std::max(0, value); }
		[[nodiscard]] bool is_criminal() const { return m_criminal_count > 0; }

		// Retime the melee swing animations (attack_peace + attack_combat) so one full swing lasts exactly
		// `seconds` - the server's authoritative swing speed (eventually weapon/strength driven). The client
		// calls this at enter so the swing animation matches the server's attack cadence and the player cannot
		// visually swing faster than a hit can land. Other actions keep the default table timing.
		void set_attack_swing_seconds(double seconds)
		{
			if (seconds <= 0.0)
			{
				return;
			}
			// the swing is authored in ms-per-frame (ms_per_second lives in animation.h, shared by every kind)
			for (const entity_action a : {entity_action::attack_peace, entity_action::attack_combat})
			{
				action_timing& timing = m_timings[static_cast<std::size_t>(a)];
				const int frames = std::max(1, static_cast<int>(timing.frames_per_direction));
				timing.frame_period_ms =
					std::max(1, static_cast<int>(seconds * ms_per_second / frames + 0.5));
			}
		}

	protected:
		[[nodiscard]] std::uint8_t action_count() const override
		{
			return static_cast<std::uint8_t>(entity_action_count);
		}

		[[nodiscard]] const action_timing& action_timing_at(std::uint8_t action) const override
		{
			return m_timings[action];
		}

		[[nodiscard]] std::uint8_t rest_action() const override
		{
			return static_cast<std::uint8_t>(m_combat_stance ? entity_action::stand_combat
			                                                  : entity_action::stand_peace);
		}

		[[nodiscard]] std::uint8_t walk_action() const override
		{
			return static_cast<std::uint8_t>(m_combat_stance ? entity_action::walk_combat
			                                                 : entity_action::walk_peace);
		}

		[[nodiscard]] std::uint8_t run_action() const override
		{
			return static_cast<std::uint8_t>(entity_action::run);
		}

		// the player has two walk stances plus run
		[[nodiscard]] bool is_moving_action(std::uint8_t action) const override
		{
			const auto a = static_cast<entity_action>(action);
			return a == entity_action::walk_peace || a == entity_action::walk_combat ||
			       a == entity_action::run;
		}

		// nothing interrupts dying until it finishes
		[[nodiscard]] bool can_start(std::uint8_t next) const override
		{
			static_cast<void>(next);
			return action() != static_cast<std::uint8_t>(entity_action::dying) || action_finished();
		}

	private:
		bool m_combat_stance = false; // false = peace, true = combat (drives walk/rest action + the swing pose)
		engagement m_engagement = engagement::civilian; // PvP opt-in (see get_engagement)
		int m_criminal_count = 0;                        // > 0 = flagged; incremented only by killing a player
		// per-INSTANCE timing: starts at the shared default table, then set_attack_swing_seconds re-times the
		// swing actions to the server's authoritative swing speed (so it can vary per weapon later). Per-instance
		// (not the static table) because the swing speed is character/weapon specific.
		std::array<action_timing, entity_action_count> m_timings = action_timings;
	};

} // namespace hb::shared::game
