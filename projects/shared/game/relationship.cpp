#include "shared/game/relationship.h"

namespace hb::shared::game
{

combatant_identity identity_of_creature(const entity& subject)
{
	combatant_identity id;
	id.team = subject.get_faction();
	id.is_player = false;
	id.invulnerable = subject.is_invulnerable();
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
	// Rule 1: an invulnerable target (shop/quest keeper) is friendly to everyone - it can never be a foe.
	if (target.invulnerable)
	{
		return relationship::friendly;
	}

	// Rule 2: the target is a CREATURE (monster, wildlife, or a town guard).
	if (!target.is_player)
	{
		// SAME faction never fight (two enemy monsters, two same-town guards, an aresden player + an aresden
		// guard). This is what stops the catch-all 'enemy' faction from making hostile monsters attack each
		// other (and a same-faction guard from reading as a foe).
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
			if (viewer.team == faction::aresden || viewer.team == faction::elvine) return relationship::enemy;
			if (viewer.team == faction::enemy) return relationship::enemy;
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
			if (target.team == faction::traveler) return relationship::neutral;
			if (target.criminal_count > 0) return relationship::enemy;
			if (viewer.team == target.team) return relationship::friendly;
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

} // namespace hb::shared::game
