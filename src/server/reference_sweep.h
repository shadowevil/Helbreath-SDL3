#pragma once

#include "shared/db/database.h"
#include "shared/util/claude_testing.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace hb::server
{

	// THE BOOT REFERENCE SWEEP (standards wave, user decisions 2026-09-16).
	//
	// SQLite enforces a foreign key only inside one file, and this server keeps three: player.db (accounts,
	// characters, their belongings), gamedata.db (the running world's state) and world.db (authored content).
	// They reference each other by id and by name - an owned item names a world.db item, a ground item names a
	// player.db character - and a reference that crosses a file is checked by nothing unless something checks
	// it. This is that something: ONE pass per boot, after the schema is brought into line and the content
	// services have loaded, and BEFORE any socket opens, the creature population is resumed or a ground item
	// is loaded - so nothing downstream ever meets a dangling row it has to decide about on its own.
	//
	// It also checks the world.db rules a column type cannot state (the kind -> typed key rule of
	// npc_offerings, the NULL-never-empty rule of status_effects.display_id, the 0-or-a-row rule of
	// items.effect_id), which are single-file but are not constraints SQLite holds for us.
	//
	// THE POLICY FOLLOWS WHAT THE TABLE HOLDS, and it is the whole design:
	//
	//   reference                                         resolves against                 when it does not
	//   ------------------------------------------------  -------------------------------  ----------------------
	//   player.player_items.item_id                       world.items.id                   REPORT
	//   player.character_position.map_name                world.maps.internal_name         REPORT
	//   player.character_spells.internal_spell_name       world.spells.spell_name          REPORT
	//   gamedata.buyback_history.item_id                  world.items.id                   DELETE the row
	//   gamedata.buyback_history.(character_id, account)  player.characters (id, account)  DELETE the row
	//   gamedata.ground_items.item_id / .map              world.items / world.maps         DELETE the row
	//   gamedata.ground_items.owner_character_id          player.characters.id             CLEAR owner + window
	//   gamedata.spawned_creatures.spawn_id / creature_id world.creature_spawns / creatures DELETE the row
	//   gamedata.sky_state.map                            world.maps.internal_name         DELETE the row
	//   world.npc_offerings typed keys                    the row's own kind               REPORT
	//   world.status_effects.display_id                   NULL or a non-empty key          REPORT
	//   world.items.effect_id                             0 or world.item_effects.id       REPORT
	//
	// PLAYER.DB IS NEVER WRITTEN BY THE SWEEP. It is the one database nothing can rebuild, and a world.db row
	// that vanished may be coming back (a bad deploy, an authoring mistake being reverted): a character's
	// property is reported and left alone. World entry keeps its own narrower rules - an unknown owned item is
	// not served, and a book row naming a spell that no longer exists is deleted (spells.md 4.14).
	// GAMEDATA.DB IS REGENERABLE RUNTIME STATE, so a row that references nothing is removed - except a ground
	// item whose only fault is an owner who no longer exists, which loses the owner and keeps the item.
	// WORLD.DB IS AUTHORED CONTENT whose fixes belong to a migration, so its rules are reported, never healed.
	//
	// A REPORT IS NOT A FAILURE: the boot continues. The sweep refuses the boot only when a table does not
	// have the shape this code reads (a missing column, a cell of the wrong type) - the rest of the server
	// would meet the same mismatch a moment later, with a worse message.

	// What the sweep does with one row.
	enum class sweep_verdict : std::uint8_t
	{
		keep,        // every reference resolves and every rule holds
		report,      // a fault in data the sweep never writes (player.db, world.db) - logged, left as it is
		remove,      // a dangling row of regenerable runtime state (gamedata.db) - deleted
		clear_owner, // a ground item whose owner is gone - owner and protect window set to NULL, item kept
	};

	// apply = do what the verdicts say. dry_run = classify, count, time and log, and write nothing: the
	// `--self-test` boot runs this, so a self-test proves the sweep reads the real schema without ever
	// mutating the database it was pointed at.
	enum class sweep_mode : std::uint8_t
	{
		apply,
		dry_run,
	};

	// Everything a row is resolved against, gathered once per sweep. Map names are held lowercased: the maps
	// and ground_items columns compare NOCASE and character_position is written lowercase by convention only.
	struct sweep_catalog
	{
		std::unordered_set<std::int64_t> item_ids;        // world.items.id
		std::unordered_set<std::int64_t> item_effect_ids; // world.item_effects.id
		std::unordered_set<std::string> map_names;        // world.maps.internal_name, lowercased
		std::unordered_set<std::string> spell_names;      // world.spells.spell_name
		std::unordered_set<std::int64_t> spawn_ids;       // world.creature_spawns.id
		std::unordered_set<std::int64_t> creature_ids;    // world.creatures.id
		std::unordered_map<std::int64_t, std::int64_t> character_accounts; // player.characters.id -> account_id
	};

	// One world.db npc_offerings row's kind and its three typed keys, NULL as nullopt.
	struct offering_keys
	{
		std::int64_t kind = 0;
		std::optional<std::int64_t> talk_node_id;
		std::optional<std::int64_t> shop_id;
		std::optional<std::int64_t> spell_shop_id;
	};

	// --- THE CLASSIFIERS: pure, so self_test_reference_sweep_classifier drives each against a synthetic catalog.

	[[nodiscard]] sweep_verdict classify_player_item(const sweep_catalog& catalog, std::int64_t item_id);
	[[nodiscard]] sweep_verdict classify_character_position(const sweep_catalog& catalog, std::string_view map_name);
	[[nodiscard]] sweep_verdict classify_character_spell(const sweep_catalog& catalog, std::string_view spell_name);
	[[nodiscard]] sweep_verdict classify_buyback(const sweep_catalog& catalog, std::int64_t account_id,
	                                             std::int64_t character_id, std::int64_t item_id);
	// A missing item or map removes the row outright and wins over a missing owner - an item that cannot exist
	// has no owner worth clearing.
	[[nodiscard]] sweep_verdict classify_ground_item(const sweep_catalog& catalog, std::int64_t item_id,
	                                                 std::string_view map_name,
	                                                 const std::optional<std::int64_t>& owner_character_id);
	[[nodiscard]] sweep_verdict classify_spawned_creature(const sweep_catalog& catalog, std::int64_t spawn_id,
	                                                      std::int64_t creature_id);
	[[nodiscard]] sweep_verdict classify_sky_state(const sweep_catalog& catalog, std::string_view map_name);
	// The typed key matching `kind` is set, and the other two are NULL (quest / repair / unknown: all three NULL).
	[[nodiscard]] sweep_verdict classify_offering(const offering_keys& keys);
	// NULL means "no aura"; the empty string it replaced is refused, so there is one spelling of "none".
	[[nodiscard]] sweep_verdict classify_status_display(const std::optional<std::string>& display_id);
	// 0 means "no effect"; anything else must name a world.item_effects row (whose ids start at 1).
	[[nodiscard]] sweep_verdict classify_item_effect(const sweep_catalog& catalog, std::int64_t effect_id);

	// Runs every check above against the three open databases. Logs one line per finding (capped per check)
	// and one summary line carrying the sweep's wall time. Returns false only when a table's shape does not
	// match what the sweep reads - the caller refuses to boot. A failed WRITE is logged, rolled back and
	// survived: every consumer downstream already tolerates the dangling rows the sweep would have removed.
	[[nodiscard]] bool run_reference_sweep(hb::shared::db::database& player, hb::shared::db::database& gamedata,
	                                       hb::shared::db::database& world, sweep_mode mode);

#ifdef DEF_CLAUDE_TESTING
	// THE CLASSIFIER TABLE. Every verdict the policy above names is reached here with a synthetic catalog and
	// no database. The rows that matter most are the ones that fail toward a PASS in a running game: a report
	// on player.db that quietly became a delete (a character loses property and nothing says so), a ground item
	// with a dead owner removed instead of freed, and an item-or-map fault losing to the owner fault.
	[[nodiscard]] bool self_test_reference_sweep_classifier();
#endif

} // namespace hb::server
