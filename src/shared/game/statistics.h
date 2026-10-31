#pragma once

#include <cstddef>
#include <cstdint>

// HB-0794: the player statistics' ids, shared so the server counts and the client labels the same numbers (plan
// player_statistics.md). The server keeps the counters; statistics_snapshot (protocol.h) carries them to the owner.

namespace hb::shared::game
{

	// Stat ids (the file's "stats" pairs, the wire's stat entries). Append only: an id is never reused or renumbered.
	enum class statistic : std::uint8_t
	{
		creature_kills = 1,           // creatures this character was credited with killing (credit_creature_kill)
		experience_gained = 2,        // experience banked from play (a GM or test grant is not counted)
		deaths_by_creature = 3,       // deaths whose killing blow came from a creature
		deaths_by_player = 4,         // deaths whose killing blow came from another player
		deaths_other = 5,             // any other death (own field or spell, a debug kill)
		gold_gained = 6,              // gold into the purse: pickups, sales, level gold (no GM grants)
		gold_spent = 7,               // gold out of the purse through any debit: shops, fees, postage, mailed gold
		player_kills = 8,             // other players this character killed (self-harm excluded)
		seconds_played = 9,           // wall-clock seconds in the world
		tiles_traversed = 10,         // accepted steps, walked or run; warps and map moves never count
		tiles_run = 11,               // the run share of tiles_traversed
		gold_picked_up = 12,          // gold picked up from the ground (also inside gold_gained)
		levels_gained = 13,           // levels reached through play
		damage_dealt_creatures = 14,  // HP this character took off creatures
		damage_dealt_players = 15,    // HP this character took off other players
		damage_taken_creatures = 16,  // HP this character lost to creatures
		damage_taken_players = 17,    // HP this character lost to other players
		physical_hits = 18,           // melee swings and arrows that landed
		physical_misses = 19,         // melee swings and arrows that missed, were dodged or were blocked
		critical_hits = 20,           // landed critical swings and arrows (also inside physical_hits)
		gold_from_selling = 21,       // gold a shop paid for sales (also inside gold_gained)
		gold_spent_buying = 22,       // gold paid to shops for wares and buy-backs (also inside gold_spent)
		mail_sent = 23,               // letters sent to players
		mail_opened = 24,             // letters opened for the first time (the received count)
		map_changes = 25,             // warps onto another map (teleport tile, revive, recall)
		chat_lines = 26,              // chat lines delivered, whispers included (a count only, never the text)
		stat_points_spent = 27,       // stat points allocated
		fishing_casts = 28,           // casts that put a line in the water
		fishing_catches = 29,         // fish landed
		revives = 30,                 // revives after a death
		recalls = 31,                 // recalls to town
		crafts_succeeded = 32,        // cooking crafts that produced their output
		crafts_failed = 33,           // cooking crafts that failed their roll
		blows_dodged = 34,            // physical blows this character dodged
		blows_blocked = 35,           // physical blows this character blocked
		sessions = 36,                // world entries (lifetime only means anything; a session holds 1)
	};
	inline constexpr std::size_t statistic_slots = 37; // one past the highest id

	// Table ids (the file's "tables"): each holds [key, value] rows. Append only.
	enum class statistic_table : std::uint8_t
	{
		kills_by_creature = 1,       // key creature id (hb_world creatures.id): kills credited
		item_uses = 2,               // key item id: successful uses or consumes
		spells_cast = 3,             // key spell id: casts that resolved (mana paid)
		gathered = 4,                // key item id: units fished, mined or chopped
		crafted = 5,                 // key item id: units cooked
		seconds_on_map = 6,          // key map id (hb_world maps.id): seconds spent there; sums to seconds_played
		damage_to_creature = 7,      // key creature id: HP taken off that kind of creature
		deaths_to_creature = 8,      // key creature id: deaths whose killing blow it struck
	};
	inline constexpr std::size_t statistic_table_slots = 9; // one past the highest id

} // namespace hb::shared::game
