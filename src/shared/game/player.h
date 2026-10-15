#pragma once

#include "shared/game/animation_table.h"
#include "shared/game/entity.h"
#include "shared/game/entity_action.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace hb::shared::game
{

	// A player character: owns the PLAYER action model (entity_action.h) and the player-only rules; client and server
	// instantiate the same class for the same character.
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

		// Set the stance (false = peace, true = combat), IMMEDIATELY: a stand/walk swaps to its same-timing variant
		// (swap_action) without restarting the slide; mid-attack, the next stand/walk picks it up.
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

		// PvP opt-in (player-only): a civilian cannot initiate attacks on enemy-faction players (relationship.h)
		[[nodiscard]] engagement get_engagement() const { return m_engagement; }
		void set_engagement(engagement value) { m_engagement = value; }

		// criminal counter: > 0 = flagged, and everything reads hostile to them (relationship.h rule 0). The server alone
		// moves it (judge_player_kill, kill_player); clamped at 0.
		[[nodiscard]] int get_criminal_count() const { return m_criminal_count; }
		void set_criminal_count(int value) { m_criminal_count = std::max(0, value); }
		[[nodiscard]] bool is_criminal() const { return m_criminal_count > 0; }

		// Retime both melee swing actions and the bow shot so one full swing lasts `seconds`, the server's authoritative
		// swing speed, so the animation never outpaces a hit; other actions keep the default timing.
		void set_attack_swing_seconds(double seconds)
		{
			if (seconds <= 0.0)
			{
				return;
			}
			// the swing is authored in ms-per-frame (units::milliseconds_per_second, shared by every kind)
			for (const entity_action a :
			     {entity_action::attack_peace, entity_action::attack_combat, entity_action::bow_attack})
			{
				action_timing& timing = m_timings[static_cast<std::size_t>(a)];
				const int frames = std::max(1, static_cast<int>(timing.frames_per_direction));
				timing.frame_period_ms =
					std::max(1, static_cast<int>(seconds * units::milliseconds_per_second / frames + 0.5));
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
		// per-INSTANCE timing: the process table (animations()), with the swing re-timed by set_attack_swing_seconds
		std::array<action_timing, entity_action_count> m_timings = animations().player;
	};

} // namespace hb::shared::game
