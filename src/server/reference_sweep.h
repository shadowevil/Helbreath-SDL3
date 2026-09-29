#pragma once

#include "shared/db/database.h"
#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hb::server
{

	// Boot reference sweep (2026-09-16): one pass over every cross-database reference (FKs do not span files); faults
	// are REPORTed or, in gamedata.db, DELETEd/CLEARed; none fails the boot (decisions/reference-sweep.md).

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

	// Everything a row is resolved against, gathered once per sweep. Every reference is an integer id since the
	// C1 reshape; the cross-database ones carry no foreign key until P5, so this set is what guards them.
	struct sweep_catalog
	{
		std::unordered_set<std::int64_t> item_ids;        // world.items.id
		std::unordered_set<std::int64_t> item_effect_ids; // world.item_effects.id
		std::unordered_set<std::int64_t> map_ids;         // world.maps.id, every row (existence, not activity)
		std::unordered_set<std::int64_t> spell_ids;       // world.spells.id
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
	[[nodiscard]] sweep_verdict classify_character_position(const sweep_catalog& catalog, std::int64_t map_id);
	[[nodiscard]] sweep_verdict classify_character_spell(const sweep_catalog& catalog, std::int64_t spell_id);
	[[nodiscard]] sweep_verdict classify_buyback(const sweep_catalog& catalog, std::int64_t account_id,
	                                             std::int64_t character_id, std::int64_t item_id);
	// A missing item or map removes the row outright and wins over a missing owner - an item that cannot exist
	// has no owner worth clearing.
	[[nodiscard]] sweep_verdict classify_ground_item(const sweep_catalog& catalog, std::int64_t item_id,
	                                                 std::int64_t map_id,
	                                                 const std::optional<std::int64_t>& owner_character_id);
	// A spawned creature has no map of its own: it stands on its spawn's map (world.creature_spawns.map_id, a
	// same-database foreign key), so a live spawn IS a live map and the spawn check covers both.
	[[nodiscard]] sweep_verdict classify_spawned_creature(const sweep_catalog& catalog, std::int64_t spawn_id,
	                                                      std::int64_t creature_id);
	[[nodiscard]] sweep_verdict classify_sky_state(const sweep_catalog& catalog, std::int64_t map_id);
	// The typed key matching `kind` is set, and the other two are NULL (quest / repair / unknown: all three NULL).
	[[nodiscard]] sweep_verdict classify_offering(const offering_keys& keys);
	// NULL means "no aura"; the empty string it replaced is refused, so there is one spelling of "none".
	[[nodiscard]] sweep_verdict classify_status_display(const std::optional<std::string>& display_id);
	// 0 means "no effect"; anything else must name a world.item_effects row (whose ids start at 1).
	[[nodiscard]] sweep_verdict classify_item_effect(const sweep_catalog& catalog, std::int64_t effect_id);

	// --- the sweep's own machinery, used by reference_sweep.cpp alone ---

	// A NULL where a sweep expects a number, a text where it expects a number, a column the row does not
	// carry: a table shape this code does not read. Caught once in run_reference_sweep, refusing the boot.
	class sweep_shape_error : public std::runtime_error
	{
	public:
		using std::runtime_error::runtime_error;
	};

	// The running totals of one sweep.
	struct sweep_totals
	{
		std::size_t rows_checked = 0;
		std::size_t reported = 0;
		std::size_t removed = 0;
		std::size_t owners_cleared = 0;
	};

	// One check's findings: prints the first detail_lines_per_check, counts the rest, and folds into the totals.
	class check_tally
	{
	public:
		check_tally(std::string_view check_name, sweep_mode mode, sweep_totals& totals);
		~check_tally();
		check_tally(const check_tally&) = delete;
		check_tally& operator=(const check_tally&) = delete;

		// Records one row's verdict; `describe` runs only for a finding, so a clean table costs no formatting.
		// Defined in reference_sweep.cpp, its only caller.
		template <typename describe_type>
		void note(sweep_verdict verdict, describe_type&& describe);

	private:
		// The summary line always carries the full count, so this cap bounds the log without hiding the size.
		static constexpr std::size_t detail_lines_per_check = 10;

		void count_finding(sweep_verdict verdict);
		[[nodiscard]] static std::string_view verdict_name(sweep_verdict verdict);

		std::string_view m_name;
		sweep_mode m_mode = sweep_mode::apply;
		sweep_totals& m_totals;
		std::size_t m_findings = 0;
	};

	// The writes a gamedata pass decided on, applied together in one transaction once every row is classified.
	struct gamedata_writes
	{
		std::vector<std::int64_t> buyback_ids;
		std::vector<std::int64_t> ground_item_ids;
		std::vector<std::int64_t> ownerless_ground_item_ids;
		std::vector<std::int64_t> spawned_creature_guids;
		std::vector<std::int64_t> sky_map_ids;
	};

	// Returns false only when a table's shape does not match what the sweep reads - the caller refuses to
	// boot. A failed write is logged, rolled back and survived.
	[[nodiscard]] bool run_reference_sweep(hb::shared::db::database& player, hb::shared::db::database& gamedata,
	                                       hb::shared::db::database& world, sweep_mode mode);

#ifdef DEF_CLAUDE_TESTING
	// Every verdict the policy above names, reached with a synthetic catalog and no database.
	[[nodiscard]] bool self_test_reference_sweep_classifier();
#endif

} // namespace hb::server
