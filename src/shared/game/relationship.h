#pragma once

#include "shared/game/entity.h"
#include "shared/game/player.h"

#include <cstdint>

namespace hb::shared::game
{

	// The RUNTIME relationship (friendly | neutral | enemy), recomputed from both identities and never stored; one
	// function for server and client, so they cannot disagree (.claude/design/combat_design.md sect. 2).
	enum class relationship : std::uint8_t
	{
		friendly = 0, // same faction, or an invulnerable keeper
		neutral = 1,  // not friend or foe: attackable, but retaliates only once hit (wildlife, travelers)
		enemy = 2,    // hostile: a creature aggresses, a player may swing with no block
	};

	// A flattened identity snapshot for one party, so compute_relationship stays a pure function of plain data
	struct combatant_identity
	{
		faction team = faction::traveler;
		bool is_player = false;          // false = creature (monster/npc/guard)
		bool invulnerable = false;       // keeper: never damaged (forces friendly)
		bool player_proof = false;       // creatures only: no player may damage it (attack_permission_of)
		int criminal_count = 0;          // players only: > 0 = open target
		engagement stance = engagement::civilian; // players only: the civilian PvP gate (attack_permission_of).
		                                          // NOTE this is the ENGAGEMENT flag, not the peace/combat
		                                          // POSE - two different things called "stance" here.
	};

	// Whether one combatant may DAMAGE another - a separate question from the relationship; may_strike applies the
	// attacker's modes to it.
	enum class attack_permission : std::uint8_t
	{
		allowed = 0,     // hostile: swing freely, whatever the attacker's safe attack mode says
		// FRIENDLY: struck only with safe mode OFF and Ctrl held (may_strike, HB-0378).
		needs_force_friendly = 1,
		forbidden = 2,   // blocked outright - turning safe attack mode off does not open it
		// NEUTRAL (wildlife): struck with Ctrl held, safe mode or not (HB-0427).
		needs_force_neutral = 3,
	};

	// Either Ctrl-gated verdict: the target is protectable, not hostile and not forbidden.
	[[nodiscard]] constexpr bool needs_force(attack_permission permission)
	{
		return permission == attack_permission::needs_force_friendly ||
		       permission == attack_permission::needs_force_neutral;
	}

	// The two PLAYER-VS-PLAYER damage gates (.claude/design/combat_design.md sect. 4, step 3), both SYMMETRIC and
	// default ON (worldserver.json combat.pvp); neither touches creature combat.
	struct pvp_rules
	{
		bool traveler_immunity = true; // a traveler neither attacks nor is attacked by a player (creatures still may)
		bool civilian_immunity = true; // a civilian and an ENEMY-FACTION player cannot damage each other, unless criminal

		[[nodiscard]] bool operator==(const pvp_rules&) const = default;
	};

	// Computes viewer -> target relationship; pure. RULE 0: a CRIMINAL viewer reads everything as an enemy, as the
	// 1999 client's _iGetFOE did (Client/Game.cpp:22475), so keepers close their shops to them too.
	[[nodiscard]] relationship compute_relationship(const combatant_identity& viewer,
	                                                const combatant_identity& target);

	// Whether `attacker` may damage `target`; pure and shared, so the server's gate and the client's cursor agree.
	// Only a player pair consults the PvP gates; the default rules let the client ask without the server's config.
	[[nodiscard]] attack_permission attack_permission_of(const combatant_identity& attacker,
	                                                     const combatant_identity& target,
	                                                     const pvp_rules& rules = pvp_rules{});

	// Whether a swing or shot may strike, given the permission and the attacker's two modes (HB-0378, HB-0427): a
	// hostile target always; a neutral one with Ctrl held, even in safe mode; a friendly one only with safe mode OFF
	// and Ctrl held; a forbidden target never.
	[[nodiscard]] constexpr bool may_strike(attack_permission permission, bool safe_mode, bool force_held)
	{
		switch (permission)
		{
		case attack_permission::allowed:
			return true;
		case attack_permission::needs_force_neutral:
			return force_held;
		case attack_permission::needs_force_friendly:
			return !safe_mode && force_held;
		case attack_permission::forbidden:
		default:
			return false;
		}
	}

	// Flatten a creature into an identity: faction, invulnerable and player_proof from the base entity; the player-only
	// (criminal/engagement) stay at their defaults.
	[[nodiscard]] combatant_identity identity_of_creature(const entity& subject);

	// Flatten a player into an identity: faction + invulnerable plus the player-only criminal/engagement. The
	// single place server and client build a player identity, so the two can never drift.
	[[nodiscard]] combatant_identity identity_of_player(const player& subject);

} // namespace hb::shared::game
