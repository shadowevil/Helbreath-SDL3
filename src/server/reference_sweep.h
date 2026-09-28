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

	// The boot reference sweep (standards wave, 2026-09-16): one pass per boot resolving every cross-database
	// reference among player.db/gamedata.db/world.db (SQLite FKs don't cross files). player.db rows are only
	// ever REPORTed (never rebuildable); gamedata.db rows are regenerable so a dangling one is DELETEd or, for
	// a ground item's missing owner, CLEARed; world.db faults are REPORTed for a migration to fix. A report is
	// not a boot failure - only a wrong table shape refuses the boot.

	// What the sweep does with one row.
	enum class sweep_verdict : std::uint8_t
	{
		keep,        // every reference resolves and every rule holds
		report,      // a fault in data the sweep never writes (player.db, world.db) - logged, left as it is
		remove,      // a dangling row of regenerable runtime state (gamedata.db) - deleted
		clear_owner, // a ground item whose owner is gone - owner and protect window set to NULL, item kept
	};

	// dry_run classifies, counts and logs but writes nothing; the `--self-test` boot runs this mode.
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

	// Returns false only when a table's shape does not match what the sweep reads - the caller refuses to
	// boot. A failed write is logged, rolled back and survived.
	[[nodiscard]] bool run_reference_sweep(hb::shared::db::database& player, hb::shared::db::database& gamedata,
	                                       hb::shared::db::database& world, sweep_mode mode);

#ifdef DEF_CLAUDE_TESTING
	// Every verdict the policy above names, reached with a synthetic catalog and no database.
	[[nodiscard]] bool self_test_reference_sweep_classifier();
#endif

} // namespace hb::server
