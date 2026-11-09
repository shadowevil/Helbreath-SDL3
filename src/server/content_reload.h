#pragma once

#include "creature_service.h"
#include "dialogue_service.h"
#include "gameobject_catalog.h"
#include "item_service.h"
#include "map_service.h"
#include "shop_service.h"
#include "spell_service.h"
#include "spell_shop_service.h"

#include "shared/db/database.h"
#include "shared/net/cache_service.h"
#include "shared/net/protocol.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace hb::server
{

	// THE CATALOGS THE GAME COMPUTES WITH, each reloaded as one unit when its hb_world rows change (HB-0253). The
	// order is the swap order: spell_shops after spells, since it is validated against the spell catalog.
	enum class content_group : std::uint8_t
	{
		items,       // items, item_effects
		creatures,   // creatures, creature_spawns, map_random_spawn_rules and _members (+ the map names they resolve),
		             // drop_lists and drop_list_entries (+ items.value, their tie break; HB-0875)
		spells,      // spells, outcomes, damage types, the status catalog
		dialogue,    // npc offerings, greetings, talk nodes and choices
		shops,       // shops, shop_items, warehouse_stages (HB-0896)
		spell_shops, // spell_shops, spell_shop_spells
		gameobjects, // gameobjects, gameobject_use_rules, gameobject_dialog, gameobject_resource_rules, drop_tables,
		             // drop_table_entries, gameobject_footprints (HB-0330, HB-0659, HB-0334);
		             // the placements (gameobject_spawns) stay as booted, like the maps and their teleports
	};
	inline constexpr std::size_t content_group_count = 7;
	inline constexpr std::array<content_group, content_group_count> all_content_groups = {
		content_group::items,    content_group::creatures, content_group::spells,     content_group::dialogue,
		content_group::shops,    content_group::spell_shops, content_group::gameobjects};

	[[nodiscard]] constexpr std::size_t content_group_index(content_group group)
	{
		return static_cast<std::size_t>(group);
	}
	[[nodiscard]] std::string_view content_group_name(content_group group);

	// One hash per group over its tables' rows; nullopt = never read, so the next check reloads that group.
	using content_fingerprints = std::array<std::optional<std::uint64_t>, content_group_count>;

	// The serving catalogs (owned by app.cpp) and the fingerprint each was loaded at, as the tick swaps them.
	struct serving_content
	{
		item_service& items;
		creature_service& creatures;
		spell_service& spells;
		dialogue_service& dialogue;
		shop_service& shops;
		spell_shop_service& spell_shops;
		map_service& maps; // holds the object-type catalog and applies it to its placements
		content_fingerprints& fingerprints;
	};

	// WHAT THE READER BUILT FOR ONE CHECK: a fresh catalog for each group whose rows moved. Values only (R5); the
	// tick judges and swaps it in content_reload::apply.
	struct content_build
	{
		struct group_state
		{
			// The group's own rows moved since the serving catalog was loaded.
			bool rows_moved = false;
			// A fresh catalog is wanted: its rows moved, or (spell shops) the spell catalog it lists from did.
			bool changed = false;
			std::uint64_t fingerprint = 0;
			// Why the fresh catalog could not be built; empty when it could (or nothing changed).
			std::string failure;
		};
		std::array<group_state, content_group_count> groups;
		// Set exactly for a changed group that loaded.
		std::optional<item_service> items;
		std::optional<creature_service> creatures;
		std::optional<spell_service> spells;
		std::optional<dialogue_service> dialogue;
		std::optional<shop_service> shops;
		std::optional<spell_shop_service> spell_shops;
		std::optional<gameobject_catalog> gameobjects;
		// HB-0840 F.8: every affixes.id, read first on every check whatever the items verdict; set when trusted.
		std::optional<std::unordered_set<int>> affix_rows;
		// Every fingerprint read answered. An untrusted build is never used: a failed read hashes as "no rows".
		bool trusted = false;
	};

	enum class reload_verdict : std::uint8_t
	{
		unchanged,
		reloaded,
		refused,
	};

	// What the tick does around a swap. `swapped` runs right after a group's catalog is replaced (live copies are
	// refreshed there); `push` sends the check's changed resources per locale, always after every swap of the check.
	struct sweep_hooks
	{
		std::function<void(content_group)> swapped;
		// HB-0840: the runtime's own checks on a fresh catalog before it swaps in (the boot's); a non-empty answer
		// refuses the group as a load fault does.
		std::function<std::string(content_group, const content_build&)> vetted;
		std::function<void(const hb::shared::net::cache_service::locale_updates&)> push;
	};

	struct sweep_result
	{
		// The check was dropped whole: a read failed on the reader, nothing swapped or pushed.
		bool dropped = false;
		std::array<reload_verdict, content_group_count> verdicts{};
		std::size_t reloaded = 0;
		std::size_t refused = 0;
		std::size_t pushed = 0;
		std::size_t withheld = 0; // cache resources kept back because their group was refused
	};

	// THE SERVER SIDE OF THE CACHE CHECK (HB-0253; user, 2026-10-01: "the server should update, then send the update
	// to the clients"). build() on the reader thread, apply() on the tick: swap first, push after, refuse whole.
	class content_reload
	{
	public:
		// --- any thread that owns `world` ---
		// The group's tables hashed row by row; nullopt when a read failed.
		// The creatures group also hashes the DEV test spawns file's text (HB-0582), so an edit to it reloads the group.
		[[nodiscard]] static std::optional<std::uint64_t> fingerprint(hb::shared::db::database& world,
		                                                              content_group group,
		                                                              const test_spawns_file& test_spawns = {});
		// Fingerprints every group, then loads a fresh catalog for each whose fingerprint is not `serving`'s.
		[[nodiscard]] static content_build build(hb::shared::db::database& world, const content_fingerprints& serving,
		                                         const test_spawns_file& test_spawns = {});

		// --- tick thread ---
		// The cache resources a client must not receive while this group's reload is refused.
		[[nodiscard]] static std::vector<hb::shared::net::cache_resource> gated_resources(content_group group);
		// Swaps in each changed group that loaded without a new fault, then swaps the cache and pushes what moved.
		// A refused group keeps its catalog, its fingerprint and its cache resources, and is logged once as an error.
		// The object catalog's resources (7, 8) are not rebuilt from the tables at all: the swapped hook re-supplies
		// them from the catalog the server applies (HB-0334).
		static sweep_result apply(content_build build, hb::shared::net::cache_service::rebuilt_set rebuilt,
		                          serving_content& serving, hb::shared::net::cache_service& cache,
		                          const sweep_hooks& hooks);
		// Why this group's fresh catalog may not serve, or empty: a failed load, a fault the serving one does not
		// carry, (spell shops) a refused spell catalog, or (game objects) what the placed objects refuse. Public so a
		// vetted hook can ask whether another group of the same check will serve (HB-0840).
		[[nodiscard]] static std::string refusal_of(content_group group, const content_build& build,
		                                            const serving_content& serving, const sweep_result& so_far = {});

	private:
		// One table of a group, and the columns the group's loader depends on (empty = every column).
		struct table_read
		{
			std::string_view table;
			std::vector<std::string> columns;
		};
		[[nodiscard]] static const std::vector<table_read>& tables_of(content_group group);

		// Loads `group`'s fresh catalog into `build`; a failure is left in the group's state.
		static void load_group(hb::shared::db::database& world, content_group group, content_build& build,
		                       const test_spawns_file& test_spawns);
		static void swap_in(content_group group, content_build& build, serving_content& serving);
	};

} // namespace hb::server
