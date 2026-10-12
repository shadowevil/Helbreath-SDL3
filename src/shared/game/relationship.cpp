#include "shared/game/relationship.h"

namespace hb::shared::game
{

	combatant_identity identity_of_creature(const entity& subject)
	{
		combatant_identity id;
		id.team = subject.get_faction();
		id.is_player = false;
		id.invulnerable = subject.is_invulnerable();
		id.player_proof = subject.is_player_proof();
		return id;
	}

	combatant_identity identity_of_player(const player& subject)
	{
		combatant_identity id;
		id.team = subject.get_faction();
		id.is_player = true;
		id.invulnerable = subject.is_invulnerable();
		id.criminal_count = subject.get_criminal_count();
		id.stance = subject.get_engagement();
		return id;
	}

	relationship compute_relationship(const combatant_identity& viewer, const combatant_identity& target)
	{
		// Rule 0: a CRIMINAL VIEWER has no friends, checked FIRST - ahead of the keeper, so shops refuse them too - as
		// 1999's _iGetFOE did (Client/Game.cpp:22477). Only players carry a criminal count.
		if (viewer.criminal_count > 0)
		{
			return relationship::enemy;
		}

		// Rule 1: an invulnerable target (shop/quest keeper) is friendly to everyone - it can never be a foe.
		if (target.invulnerable)
		{
			return relationship::friendly;
		}

		// Rule 2: the target is a CREATURE (monster, wildlife, or a town guard).
		if (!target.is_player)
		{
			// the SAME faction never fights, which stops the catch-all `enemy` faction's monsters attacking each other
			if (viewer.team == target.team)
			{
				return relationship::friendly;
			}
			switch (target.team)
			{
			case faction::enemy:
				return relationship::enemy; // a hostile monster is an enemy to any DIFFERENT-faction viewer
			case faction::neutral:
				return relationship::neutral; // wildlife: attackable, retaliates only once hit
			case faction::aresden:
			case faction::elvine:
				// a town guard: hostile to the opposing faction (player or guard) and to enemy monsters; a
				// traveler / neutral / wildlife viewer sees it as neutral (no auto-hostility).
				if (viewer.team == faction::aresden || viewer.team == faction::elvine)
					return relationship::enemy;
				if (viewer.team == faction::enemy)
					return relationship::enemy;
				return relationship::neutral;
			case faction::traveler:
			default:
				return relationship::neutral;
			}
		}

		// Rule 3: the target is a PLAYER, the viewer is a CREATURE (guard/monster deciding whom to attack).
		if (!viewer.is_player)
		{
			if (viewer.team == faction::enemy)
			{
				return relationship::enemy; // monsters aggress any player (PvE has no traveler immunity)
			}
			if (viewer.team == faction::aresden || viewer.team == faction::elvine)
			{
				// a guard: travelers are immune, criminals are open, otherwise friend-or-foe by faction
				if (target.team == faction::traveler)
					return relationship::neutral;
				if (target.criminal_count > 0)
					return relationship::enemy;
				if (viewer.team == target.team)
					return relationship::friendly;
				return relationship::enemy;
			}
			return relationship::neutral; // passive wildlife: never initiates on a player
		}

		// Rule 4: both are PLAYERS (PvP).
		// either side is a traveler -> neutral with beginner immunity (the permission layer blocks the swing).
		if (viewer.team == faction::traveler || target.team == faction::traveler)
		{
			return relationship::neutral;
		}
		if (target.criminal_count > 0)
		{
			return relationship::enemy; // an open target: anyone may hunt a criminal
		}
		if (viewer.team == target.team)
		{
			return relationship::friendly; // same nation
		}
		return relationship::enemy; // opposing nations (Aresden vs Elvine)
	}

	attack_permission attack_permission_of(const combatant_identity& attacker, const combatant_identity& target,
	                                       const pvp_rules& rules)
	{
		// an invulnerable keeper is never damaged by anyone - turning safe attack mode off does not open it
		if (target.invulnerable)
		{
			return attack_permission::forbidden;
		}
		// a player-proof creature (the neutral guard) is never damaged by a player, Ctrl or not (HB-0401)
		if (attacker.is_player && target.player_proof)
		{
			return attack_permission::forbidden;
		}

		// NOT a player pair: creature combat keeps the plain relationship rule, untouched by the PvP gates. A criminal
		// reads everything hostile (rule 0), as in 1999 (Client/Game.cpp:31823); the keeper check above still wins.
		if (!attacker.is_player || !target.is_player)
		{
			switch (compute_relationship(attacker, target))
			{
			case relationship::enemy:
				return attack_permission::allowed;
			case relationship::neutral:
				return attack_permission::needs_force_neutral;
			case relationship::friendly:
			default:
				return attack_permission::needs_force_friendly;
			}
		}

		// beginner PvP immunity, SYMMETRIC: a traveler can neither attack a player nor be attacked by one.
		// Deliberately both ways - one-way immunity would make every traveler a griefer with impunity.
		if (rules.traveler_immunity && (attacker.team == faction::traveler || target.team == faction::traveler))
		{
			return attack_permission::forbidden;
		}

		// a criminal is an OPEN TARGET: sanctioned hunting, by anyone, and never closed by the civilian gate
		// below (an opt-out that also shielded criminals would make the brand meaningless).
		if (target.criminal_count > 0)
		{
			return attack_permission::allowed;
		}

		// opposing nations: real PvP - unless either side is still a civilian (the opt-out, symmetric for
		// the same reason traveler immunity is: a civilian that could still swing would be a free hit).
		if (attacker.team != target.team)
		{
			if (rules.civilian_immunity &&
			    (attacker.stance == engagement::civilian || target.stance == engagement::civilian))
			{
				return attack_permission::forbidden;
			}
			return attack_permission::allowed;
		}

		// same nation: friendly fire, permitted only with the attacker's safe attack mode off
		return attack_permission::needs_force_friendly;
	}

} // namespace hb::shared::game
