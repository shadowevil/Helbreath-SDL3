#pragma once

#include "shared/game/entity.h"
#include "shared/game/player.h"

#include <cstdint>

namespace hb::shared::game
{

	// The RUNTIME relationship between a viewer and a target: friendly | neutral | enemy. Never stored -
	// it is recomputed from the two entities' identity (faction + the player-only engagement/criminal +
	// the invulnerable keeper flag). The SAME function drives the server (damage permission, AI target
	// acquisition) and the client (cursor frame + nameplate color), so the two can never disagree. The
	// rule order mirrors .claude/design/combat_design.md section 2.
	enum class relationship : std::uint8_t
	{
		friendly = 0, // same faction, or an invulnerable keeper
		neutral = 1,  // not friend or foe: attackable, but retaliates only once hit (wildlife, travelers)
		enemy = 2,    // hostile: a creature aggresses, a player may swing with no block
	};

	// A flattened identity snapshot for one party to a relationship test. Both sides build one of these from
	// whatever they hold (the server from a client_session/npc, the client from its player/remote_entity), so
	// compute_relationship stays a pure function of plain data - no entity hierarchy, no RTTI, no I/O.
	struct combatant_identity
	{
		faction team = faction::traveler;
		bool is_player = false;          // false = creature (monster/npc/guard)
		bool invulnerable = false;       // keeper: never damaged (forces friendly)
		int criminal_count = 0;          // players only: > 0 = open target
		engagement stance = engagement::civilian; // players only: the civilian PvP gate (attack_permission_of).
		                                          // NOTE this is the ENGAGEMENT flag, not the peace/combat
		                                          // POSE - two different things called "stance" here.
	};

	// Whether one combatant may DAMAGE another. Deliberately a SEPARATE question from the relationship:
	// the relationship answers "what is this to me" (cursor frame, nameplate colour, AI default), while
	// the permission answers "may I swing at it" - and the two do not line up. A friendly is attackable
	// with safe attack mode off; a traveler reads neutral yet may never be attacked at all.
	//
	// STILL THREE-WAY, AND STILL LOAD-BEARING AFTER 4.58. Safe attack mode did not replace this verdict, it
	// replaced the ANSWER TO ONE THIRD OF IT: `needs_force` names exactly the set of targets whose fate the
	// player's safe mode decides, and the other two verdicts are not the player's to decide at all. Without
	// it there is no way to say "protectable" apart from "hostile" and "never".
	enum class attack_permission : std::uint8_t
	{
		allowed = 0,     // hostile: swing freely, whatever the attacker's safe attack mode says
		// PROTECTABLE. Permitted only with the attacker's SAFE ATTACK MODE OFF (spells.md 4.58) - which
		// before that decision was a held Ctrl, hence the name. The name is kept because renaming it is a
		// shared-header rename the client's cursor code reads too, and the meaning it points at is unchanged:
		// this target is not hostile, so somebody has to say yes before it is struck.
		needs_force = 1,
		forbidden = 2,   // blocked outright - turning safe attack mode off does not open it
	};

	// The two PLAYER-VS-PLAYER damage gates (.claude/design/combat_design.md section 4, step 3). Both are
	// SYMMETRIC on purpose: a one-way immunity would make the immune side a griefer with impunity.
	//   - traveler_immunity: a traveler (a new, unaffiliated player) neither attacks nor is attacked by
	//     another player. Creatures still damage them - this is PvP immunity, not invulnerability.
	//   - civilian_immunity: a civilian (the PvP opt-out, combatant_identity::stance) neither deals
	//     damage to nor takes damage from an ENEMY-FACTION player. A criminal is exempt from it (an
	//     open target is open to everyone).
	// Server-tunable (worldserver.json combat.pvp) and both default ON. Neither gate touches creature
	// combat in any way.
	struct pvp_rules
	{
		bool traveler_immunity = true;
		bool civilian_immunity = true;
	};

	// Computes viewer -> target relationship. Pure; safe to call every frame for the hovered target.
	//
	// RULE 0 - a CRIMINAL VIEWER has no friends: while viewer.criminal_count > 0 every entity reads back as an
	// enemy, whatever its faction, before any other rule is consulted. Ported from the 1999 CLIENT's
	// CGame::_iGetFOE (working/reference/original/Client/Game.cpp:22475-22477), whose very first line is
	// `if (m_iPKCount != 0) return -1;` - the brand's real cost is that the world turns on you. Because THIS
	// function is shared, the single rule reaches everything the original spread over separate systems: the
	// criminal's own cursors and nameplates go red (the original's use), and world_runtime's
	// npc_interaction_allowed now reads every keeper as hostile, so shops and dialogue close to them. Guards
	// already hunted criminals through the independent creature-viewer rule (the original's server-side
	// TargetSearch, working/reference/original/HGServer/Game.cpp:10467-10476); this does not touch that path, and
	// creatures never carry a criminal count so no AI viewer can trip rule 0.
	[[nodiscard]] relationship compute_relationship(const combatant_identity& viewer,
	                                                const combatant_identity& target);

	// Whether `attacker` may damage `target`. Pure, and shared so the server's damage gate and the
	// client's cursor affordance can never disagree - which is the whole reason this file lives in
	// shared/. A NON-player pair (anything involving a creature) keeps the plain relationship rule
	// (hostile = free, anything else is protectable); only a player-vs-player pair consults the two gates.
	// The rules argument defaults to the shipped defaults so a caller with no access to the server's
	// configuration (the client, drawing its cursor) still gets the same verdict. The server always
	// passes its own combat.pvp block; if an operator turns a gate off, the client's cursor is an
	// AFFORDANCE that may then be a shade conservative - the server's refusal remains the authority.
	[[nodiscard]] attack_permission attack_permission_of(const combatant_identity& attacker,
	                                                     const combatant_identity& target,
	                                                     const pvp_rules& rules = pvp_rules{});

	// Flatten a creature into an identity: faction + invulnerable from the base entity; the player-only fields
	// (criminal/engagement) stay at their defaults.
	[[nodiscard]] combatant_identity identity_of_creature(const entity& subject);

	// Flatten a player into an identity: faction + invulnerable plus the player-only criminal/engagement. The
	// single place server and client build a player identity, so the two can never drift.
	[[nodiscard]] combatant_identity identity_of_player(const player& subject);

} // namespace hb::shared::game
