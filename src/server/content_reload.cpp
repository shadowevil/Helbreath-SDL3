#include "content_reload.h"

#include "shared/util/hash.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <span>
#include <utility>
#include <variant>

namespace hb::server
{

	namespace
	{

		// Feeds one fixed-size value into a running FNV-1a stream.
		template <class number>
		[[nodiscard]] std::uint64_t hash_number(number value, std::uint64_t running)
		{
			std::array<std::byte, sizeof(number)> bytes{};
			std::memcpy(bytes.data(), &value, sizeof(number));
			return hb::shared::util::fnv1a_64(std::span<const std::byte>(bytes), running);
		}

		// One cell: its type first, so a NULL, a 0 and an empty text never hash alike; sized values carry their length.
		[[nodiscard]] std::uint64_t hash_cell(const hb::shared::db::value& cell, std::uint64_t running)
		{
			running = hash_number(static_cast<std::uint8_t>(cell.index()), running);
			if (const auto* whole = std::get_if<std::int64_t>(&cell))
			{
				return hash_number(*whole, running);
			}
			if (const auto* real = std::get_if<double>(&cell))
			{
				return hash_number(*real, running);
			}
			if (const auto* text = std::get_if<std::string>(&cell))
			{
				running = hash_number(static_cast<std::uint64_t>(text->size()), running);
				return hb::shared::util::fnv1a_64(std::string_view(*text), running);
			}
			if (const auto* blob = std::get_if<std::vector<std::uint8_t>>(&cell))
			{
				running = hash_number(static_cast<std::uint64_t>(blob->size()), running);
				return hb::shared::util::fnv1a_64(std::span<const std::uint8_t>(*blob), running);
			}
			return running; // NULL: the type tag is the whole cell
		}

		// A fresh catalog loaded into its slot; the reason it cannot serve is left in `failure`.
		template <class service, class... dependencies>
		void load_fresh(hb::shared::db::database& world, std::optional<service>& slot, std::string& failure,
		                const dependencies&... needed)
		{
			slot.emplace();
			if (!slot->load(world, needed...))
			{
				failure = "its load failed (logged above)";
			}
			else if (!slot->report().failed_read().empty())
			{
				failure = std::format("hb_world {} could not be read", slot->report().failed_read());
			}
			if (!failure.empty())
			{
				slot.reset();
			}
		}

		// The fresh and the serving load report of one group; the fresh one is nullptr when nothing was built.
		struct report_pair
		{
			const load_report* fresh = nullptr;
			const load_report* serving = nullptr;
		};

		template <class service>
		[[nodiscard]] report_pair reports(const std::optional<service>& fresh, const service& serving)
		{
			return {fresh.has_value() ? &fresh->report() : nullptr, &serving.report()};
		}

		[[nodiscard]] report_pair reports_of(content_group group, const content_build& build,
		                                     const serving_content& serving)
		{
			switch (group)
			{
			case content_group::items:
				return reports(build.items, serving.items);
			case content_group::creatures:
				return reports(build.creatures, serving.creatures);
			case content_group::spells:
				return reports(build.spells, serving.spells);
			case content_group::dialogue:
				return reports(build.dialogue, serving.dialogue);
			case content_group::shops:
				return reports(build.shops, serving.shops);
			case content_group::spell_shops:
				return reports(build.spell_shops, serving.spell_shops);
			case content_group::gameobjects:
				return reports(build.gameobjects, serving.maps.gameobjects());
			}
			return {};
		}

	} // namespace

	std::string_view content_group_name(content_group group)
	{
		switch (group)
		{
		case content_group::items:
			return "items";
		case content_group::creatures:
			return "creatures";
		case content_group::spells:
			return "spells";
		case content_group::dialogue:
			return "dialogue";
		case content_group::shops:
			return "shops";
		case content_group::spell_shops:
			return "spell shops";
		case content_group::gameobjects:
			return "game objects";
		}
		return "unknown";
	}

	const std::vector<content_reload::table_read>& content_reload::tables_of(content_group group)
	{
		// Each list is what the group's loader reads; a table edit outside it cannot change what the server computes.
		static const std::array<std::vector<table_read>, content_group_count> tables = {
			std::vector<table_read>{{"items", {}},
		                            {"item_effects", {}},
		                            {"item_set_definitions", {}},
		                            {"item_sets", {}},
		                            {"affix_attributes", {}}, // HB-0840 #2: read before affixes
		                            {"affixes", {}},
		                            {"affix_stores", {}},
		                            {"affix_store_entries", {}},
		                            {"localization", {}}},
			std::vector<table_read>{{"creatures", {}},
		                            {"creature_spawns", {}},
		                            {"map_creature_limits", {}},
		                            {"map_random_spawn_rules", {}},
		                            {"map_random_spawn_members", {}},
		                            {"creature_categories", {}}, // HB-0862: the name rides the creatures cache
		                            {"creature_category_members", {}},
		                            {"drop_lists", {}},          // HB-0875: the lists the templates name
		                            {"drop_list_entries", {}},
		                            {"items", {"id", "value"}},  // HB-0875: a list's tie break among equal chances
		                            {"maps", {"id", "internal_name"}}},
			std::vector<table_read>{{"spells", {}},
		                            {"spell_outcomes", {}},
		                            {"spell_aspects", {}},
		                            {"aspects", {}},
		                            {"status_effects", {}},
		                            {"status_effect_damage_modifiers", {}},
		                            {"localization", {}}},
			std::vector<table_read>{
				{"npc_offerings", {}}, {"npc_greetings", {}}, {"npc_talk_nodes", {}}, {"npc_talk_choices", {}}},
			std::vector<table_read>{{"shops", {}},
		                            {"shop_items", {}},
		                            {"shop_item_costs", {}},
		                            {"items", {"id", "item_type"}},
		                            {"warehouse_stages", {}}}, // HB-0896: the warehouse capacity stages
			std::vector<table_read>{{"spell_shops", {}}, {"spell_shop_spells", {}}},
			std::vector<table_read>{{"gameobjects", {"id", "display_id", "category", "no_see_through"}},
		                            {"gameobject_use_rules", {}},
		                            {"gameobject_dialog", {}},
		                            {"gameobject_resource_rules", {}},
		                            {"drop_tables", {}},
		                            {"drop_table_entries", {}},
		                            {"gameobject_footprints", {}}},
		};
		return tables[content_group_index(group)];
	}

	std::optional<std::uint64_t> content_reload::fingerprint(hb::shared::db::database& world, content_group group,
	                                                         const test_spawns_file& test_spawns)
	{
		std::uint64_t running = hb::shared::util::fnv1a_64_standard_offset_basis;
		for (const table_read& source : tables_of(group))
		{
			// Key-ordered by the facade, so equal rows always hash alike.
			const hb::shared::db::row_set rows = world.select_rows(std::string(source.table), source.columns, {});
			if (world.last_failure().kind != hb::shared::db::failure_kind::none)
			{
				return std::nullopt;
			}
			running = hb::shared::util::fnv1a_64(source.table, running);
			running = hash_number(static_cast<std::uint64_t>(rows.size()), running);
			for (const hb::shared::db::row_set::row_view row : rows)
			{
				for (hb::shared::db::column_index column = 0; column < row.width(); ++column)
				{
					running = hash_cell(row.cell(column), running);
				}
			}
		}
#ifdef DEF_CLAUDE_TESTING
		if (group == content_group::creatures)
		{
			// No file (or not DEV) hashes as an empty text: the group still fingerprints alike every check.
			const std::string text = creature_service::test_spawns_text(test_spawns).value_or(std::string());
			running = hash_number(static_cast<std::uint64_t>(text.size()), running);
			running = hb::shared::util::fnv1a_64(std::string_view(text), running);
		}
#else
		static_cast<void>(test_spawns);
#endif
		return running;
	}

	void content_reload::load_group(hb::shared::db::database& world, content_group group, content_build& build,
	                                const test_spawns_file& test_spawns)
	{
		std::string& failure = build.groups[content_group_index(group)].failure;
		switch (group)
		{
		case content_group::items:
			load_fresh(world, build.items, failure);
			break;
		case content_group::creatures:
			load_fresh(world, build.creatures, failure, test_spawns);
			break;
		case content_group::spells:
			load_fresh(world, build.spells, failure);
			break;
		case content_group::dialogue:
			load_fresh(world, build.dialogue, failure);
			break;
		case content_group::shops:
			load_fresh(world, build.shops, failure);
			break;
		case content_group::spell_shops:
		{
			// Listed against the spell catalog this check will serve: the fresh one, or a private copy of the
			// unchanged rows (the serving catalog is the tick's, never read here).
			std::optional<spell_service> unchanged;
			if (!build.spells.has_value())
			{
				load_fresh(world, unchanged, failure);
			}
			const std::optional<spell_service>& listed_from = build.spells.has_value() ? build.spells : unchanged;
			if (listed_from.has_value())
			{
				load_fresh(world, build.spell_shops, failure, *listed_from);
			}
			break;
		}
		case content_group::gameobjects:
			load_fresh(world, build.gameobjects, failure);
			break;
		}
	}

	content_build content_reload::build(hb::shared::db::database& world, const content_fingerprints& serving,
	                                    const test_spawns_file& test_spawns)
	{
		content_build built;
		// F.8: the affix ids first, so a row deleted while the items group is refused or unchanged still reverts
		std::unordered_set<int> affix_ids;
		const std::int64_t affix_read =
			world.for_each_row("affixes", {"id"}, {},
			                   [&affix_ids](const hb::shared::db::live_row& row)
			                   {
				                   affix_ids.insert(static_cast<int>(row.int64(0)));
				                   return true;
			                   });
		if (affix_read < 0 || world.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			return built; // untrusted, as a failed fingerprint
		}
		bool every_read_answered = true;
		for (const content_group group : all_content_groups)
		{
			// Hashed BEFORE the load: an edit landing in between leaves an old fingerprint on a new catalog, and
			// the next check simply reloads it again.
			const std::optional<std::uint64_t> current = fingerprint(world, group, test_spawns);
			if (!current.has_value())
			{
				every_read_answered = false;
				break;
			}
			content_build::group_state& state = built.groups[content_group_index(group)];
			state.fingerprint = *current;
			state.rows_moved = serving[content_group_index(group)] != current;
			state.changed = state.rows_moved;
		}
		if (!every_read_answered)
		{
			return built; // untrusted: nothing is loaded and nothing will be swapped
		}

		// A spell shop lists only spells the catalog holds, so a moved spell catalog re-lists every spell shop.
		const bool spells_moved = built.groups[content_group_index(content_group::spells)].changed;
		built.groups[content_group_index(content_group::spell_shops)].changed |= spells_moved;

		for (const content_group group : all_content_groups)
		{
			content_build::group_state& state = built.groups[content_group_index(group)];
			if (!state.changed)
			{
				continue;
			}
			if (group == content_group::spell_shops && spells_moved && !built.spells.has_value())
			{
				state.failure = "the spell catalog it lists from could not be loaded";
				continue;
			}
			load_group(world, group, built, test_spawns);
		}
		built.affix_rows = std::move(affix_ids);
		built.trusted = true;
		return built;
	}

	std::vector<hb::shared::net::cache_resource> content_reload::gated_resources(content_group group)
	{
		using hb::shared::net::cache_resource;
		// Only what the server computes with is gated: a localization slice is client-only and always goes.
		switch (group)
		{
		case content_group::items:
			return {cache_resource::items, cache_resource::affixes};
		case content_group::creatures:
			return {cache_resource::creatures};
		case content_group::spells:
			return {cache_resource::spells, cache_resource::status_effects};
		case content_group::dialogue:
			return {cache_resource::npc_dialogue};
		case content_group::shops:
		case content_group::spell_shops:
			return {}; // a client gets a shop by packet when it opens one
		case content_group::gameobjects:
			return {}; // resources 7 and 8 are supplied from the applied catalog, never rebuilt from the tables
		}
		return {};
	}

	std::string content_reload::refusal_of(content_group group, const content_build& build,
	                                       const serving_content& serving, const sweep_result& so_far)
	{
		const content_build::group_state& state = build.groups[content_group_index(group)];
		if (!state.failure.empty())
		{
			return state.failure;
		}
		if (group == content_group::spell_shops &&
		    so_far.verdicts[content_group_index(content_group::spells)] == reload_verdict::refused)
		{
			return "it was listed against the refused spell catalog";
		}
		const report_pair found = reports_of(group, build, serving);
		if (found.fresh == nullptr)
		{
			return "no fresh catalog was built";
		}
		if (const std::string* fault = found.fresh->first_new_fault(*found.serving))
		{
			return std::format("the new rows carry a fault the serving ones do not: {}", *fault);
		}
		if (group == content_group::gameobjects)
		{
			return serving.maps.catalog_refusal(*build.gameobjects);
		}
		return {};
	}

	void content_reload::swap_in(content_group group, content_build& build, serving_content& serving)
	{
		switch (group)
		{
		case content_group::items:
			serving.items = std::move(*build.items);
			break;
		case content_group::creatures:
			serving.creatures = std::move(*build.creatures);
			serving.creatures.screen_test_spawns(serving.maps); // HB-0582: the booted maps judge a test spawn's tile
			break;
		case content_group::spells:
			serving.spells = std::move(*build.spells);
			break;
		case content_group::dialogue:
			serving.dialogue = std::move(*build.dialogue);
			break;
		case content_group::shops:
			serving.shops = std::move(*build.shops);
			break;
		case content_group::spell_shops:
			serving.spell_shops = std::move(*build.spell_shops);
			break;
		case content_group::gameobjects:
			// the maps re-apply it at once; the swapped hook brings the runtime's region maps and streams after it
			static_cast<void>(serving.maps.replace_gameobjects(std::move(*build.gameobjects)));
			break;
		}
		serving.fingerprints[content_group_index(group)] = build.groups[content_group_index(group)].fingerprint;
	}

	sweep_result content_reload::apply(content_build build, hb::shared::net::cache_service::rebuilt_set rebuilt,
	                                   serving_content& serving, hb::shared::net::cache_service& cache,
	                                   const sweep_hooks& hooks)
	{
		sweep_result result;
		if (!build.trusted || !rebuilt.trusted)
		{
			result.dropped = true;
			return result;
		}

		// 1. THE SERVER FIRST: every changed catalog that may serve is swapped in, and its live copies refreshed.
		// The animation table (HB-0544) is boot-only: never re-served mid-process, so server and clients pace by one table.
		std::vector<hb::shared::net::cache_resource> withheld = {hb::shared::net::cache_resource::animation};
		for (const content_group group : all_content_groups)
		{
			reload_verdict& verdict = result.verdicts[content_group_index(group)];
			const content_build::group_state& state = build.groups[content_group_index(group)];
			if (!state.changed)
			{
				continue;
			}
			// Spell shops whose own rows stand are only re-listed for a new spell catalog: with that one refused
			// they simply stay as they are, and are re-listed on the check that accepts it.
			const bool only_relisting = group == content_group::spell_shops && !state.rows_moved;
			if (only_relisting &&
			    result.verdicts[content_group_index(content_group::spells)] == reload_verdict::refused)
			{
				continue;
			}
			std::string refusal = refusal_of(group, build, serving, result);
			if (refusal.empty() && hooks.vetted)
			{
				refusal = hooks.vetted(group, build);
			}
			if (!refusal.empty())
			{
				verdict = reload_verdict::refused;
				++result.refused;
				const std::vector<hb::shared::net::cache_resource> gated = gated_resources(group);
				withheld.insert(withheld.end(), gated.begin(), gated.end());
				log::error("content: {} reload REFUSED - {}. The server and its clients keep the old data; the next "
				           "check tries again",
				           content_group_name(group), refusal);
				continue;
			}
			swap_in(group, build, serving);
			verdict = reload_verdict::reloaded;
			++result.reloaded;
			log::info("content: {} reloaded - the server now computes with the new rows", content_group_name(group));
			if (hooks.swapped)
			{
				hooks.swapped(group);
			}
		}

		// 2. THEN THE CLIENTS: a refused group's resources stay as they are, for the connected and the newcomer.
		const auto kept_back = [&withheld](const hb::shared::net::cache_service::rebuilt_resource& resource)
		{ return std::find(withheld.begin(), withheld.end(), resource.resource) != withheld.end(); };
		result.withheld = static_cast<std::size_t>(
			std::count_if(rebuilt.resources.begin(), rebuilt.resources.end(), kept_back));
		std::erase_if(rebuilt.resources, kept_back);
		const hb::shared::net::cache_service::locale_updates updates = cache.apply_rebuild_all(std::move(rebuilt));
		if (hooks.push && !updates.empty())
		{
			hooks.push(updates);
		}
		for (const auto& [locale, list] : updates)
		{
			result.pushed = std::max(result.pushed, list.size()); // resources moved: the fullest locale's count
		}
		return result;
	}

} // namespace hb::server
