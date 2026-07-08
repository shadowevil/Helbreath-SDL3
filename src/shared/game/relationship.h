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
// rule order mirrors design/combat_design.md section 2.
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
	engagement stance = engagement::civilian; // players only (reserved for the civilian PvP gate)
};

// Computes viewer -> target relationship. Pure; safe to call every frame for the hovered target.
[[nodiscard]] relationship compute_relationship(const combatant_identity& viewer,
                                                const combatant_identity& target);

// Flatten a creature into an identity: faction + invulnerable from the base entity; the player-only fields
// (criminal/engagement) stay at their defaults.
[[nodiscard]] combatant_identity identity_of_creature(const entity& subject);

// Flatten a player into an identity: faction + invulnerable plus the player-only criminal/engagement. The
// single place server and client build a player identity, so the two can never drift.
[[nodiscard]] combatant_identity identity_of_player(const player& subject);

} // namespace hb::shared::game
