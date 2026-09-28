#include "reference_sweep.h"

#include "dialogue_service.h"

#include "shared/game/dialogue.h"
#include "shared/game/item.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <format>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>

namespace hb::server
{

	namespace
	{

		// How many findings one check prints line by line before it only counts. The summary line always carries
		// the full count, so the cap bounds the log on a badly broken database without hiding the size of it.
		constexpr std::size_t detail_lines_per_check = 10;

		// A NULL where a sweep expects a number, a text where it expects a number, a column the row does not
		// carry: each is a table whose shape is not the one this code reads. Thrown as one type, caught once in
		// run_reference_sweep, and turned into a refused boot with the table and column named.
		class sweep_shape_error : public std::runtime_error
		{
		public:
			using std::runtime_error::runtime_error;
		};

		[[nodiscard]] const hb::shared::db::value& cell(const hb::shared::db::row& row, std::string_view table,
		                                                std::string_view column)
		{
			const auto found = row.find(std::string(column));
			if (found == row.end())
			{
				throw sweep_shape_error(std::format("{}.{} is missing from the row", table, column));
			}
			return found->second;
		}

		[[nodiscard]] std::optional<std::int64_t> nullable_int_cell(const hb::shared::db::row& row, std::string_view table,
		                                                            std::string_view column)
		{
			const hb::shared::db::value& value = cell(row, table, column);
			if (std::holds_alternative<std::nullptr_t>(value))
			{
				return std::nullopt;
			}
			if (const auto* whole = std::get_if<std::int64_t>(&value))
			{
				return *whole;
			}
			throw sweep_shape_error(std::format("{}.{} is not an INTEGER", table, column));
		}

		[[nodiscard]] std::int64_t int_cell(const hb::shared::db::row& row, std::string_view table, std::string_view column)
		{
			const std::optional<std::int64_t> value = nullable_int_cell(row, table, column);
			if (!value.has_value())
			{
				throw sweep_shape_error(std::format("{}.{} is NULL in a NOT NULL column", table, column));
			}
			return *value;
		}

		[[nodiscard]] std::optional<std::string> nullable_text_cell(const hb::shared::db::row& row, std::string_view table,
		                                                            std::string_view column)
		{
			const hb::shared::db::value& value = cell(row, table, column);
			if (std::holds_alternative<std::nullptr_t>(value))
			{
				return std::nullopt;
			}
			if (const auto* text = std::get_if<std::string>(&value))
			{
				return *text;
			}
			throw sweep_shape_error(std::format("{}.{} is not TEXT", table, column));
		}

		[[nodiscard]] std::string text_cell(const hb::shared::db::row& row, std::string_view table, std::string_view column)
		{
			std::optional<std::string> value = nullable_text_cell(row, table, column);
			if (!value.has_value())
			{
				throw sweep_shape_error(std::format("{}.{} is NULL in a NOT NULL column", table, column));
			}
			return std::move(*value);
		}

		// A WHOLE-TABLE READ THAT CANNOT MISTAKE A FAILURE FOR AN EMPTY TABLE. database::select answers both with
		// no rows, and the sweep must never confuse them: an items read that failed would otherwise empty the
		// catalog, and every ground item and buy-back row would then be "dangling" and deleted. So an empty answer
		// is double-checked with COUNT(*) - a real empty table counts 0; a failed read (a missing column, a missing
		// table) either counts rows the select did not return or cannot count at all, and both refuse the boot.
		[[nodiscard]] std::vector<hb::shared::db::row> read_table(hb::shared::db::database& db, std::string_view db_name,
		                                                          const std::string& table,
		                                                          const std::vector<std::string>& columns)
		{
			std::vector<hb::shared::db::row> rows = db.select(table, columns, {});
			if (rows.empty())
			{
				const std::int64_t counted = db.count(table, {});
				if (counted != 0)
				{
					throw sweep_shape_error(std::format("{}.{} could not be read ({})", db_name, table,
					                                    counted < 0 ? std::string("the table cannot be counted")
					                                                : std::format("{} row(s) exist but none were returned",
					                                                              counted)));
				}
			}
			return rows;
		}

		// ASCII lowercase - map internal names are [a-z0-9_] by contract, so this only folds an authoring slip.
		[[nodiscard]] std::string lowercase(std::string_view text)
		{
			std::string folded(text);
			std::transform(folded.begin(), folded.end(), folded.begin(),
			               [](std::uint8_t character) { return static_cast<char>(std::tolower(character)); });
			return folded;
		}

		[[nodiscard]] std::string_view mode_name(sweep_mode mode)
		{
			return mode == sweep_mode::apply ? "apply" : "dry run";
		}

		[[nodiscard]] std::string_view verdict_name(sweep_verdict verdict)
		{
			switch (verdict)
			{
			case sweep_verdict::keep:
				return "keep";
			case sweep_verdict::report:
				return "report";
			case sweep_verdict::remove:
				return "remove";
			case sweep_verdict::clear_owner:
				return "clear owner";
			}
			return "unknown";
		}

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
			check_tally(std::string_view check_name, sweep_mode mode, sweep_totals& totals)
				: m_name(check_name), m_mode(mode), m_totals(totals)
			{
			}

			// Records one row's verdict. `subject` is only built for a finding, so a clean table costs no formatting.
			template <typename describe_type>
			void note(sweep_verdict verdict, describe_type&& describe)
			{
				++m_totals.rows_checked;
				if (verdict == sweep_verdict::keep)
				{
					return;
				}
				++m_findings;
				switch (verdict)
				{
				case sweep_verdict::report:
					++m_totals.reported;
					break;
				case sweep_verdict::remove:
					++m_totals.removed;
					break;
				case sweep_verdict::clear_owner:
					++m_totals.owners_cleared;
					break;
				case sweep_verdict::keep:
					break;
				}
				if (m_findings <= detail_lines_per_check)
				{
					log::warning("reference sweep [{}]: {} - {}{}", m_name, describe(), verdict_name(verdict),
					             m_mode == sweep_mode::dry_run && verdict != sweep_verdict::report ? " (dry run: not applied)"
					                                                                              : "");
				}
			}

			~check_tally()
			{
				if (m_findings > detail_lines_per_check)
				{
					log::warning("reference sweep [{}]: {} finding(s) in all, {} not listed", m_name, m_findings,
					             m_findings - detail_lines_per_check);
				}
			}

			check_tally(const check_tally&) = delete;
			check_tally& operator=(const check_tally&) = delete;

		private:
			std::string_view m_name;
			sweep_mode m_mode;
			sweep_totals& m_totals;
			std::size_t m_findings = 0;
		};

		[[nodiscard]] sweep_catalog gather_catalog(hb::shared::db::database& player, hb::shared::db::database& world)
		{
			sweep_catalog catalog;
			for (const hb::shared::db::row& row : read_table(world, "world", "items", {"id"}))
			{
				catalog.item_ids.insert(int_cell(row, "items", "id"));
			}
			for (const hb::shared::db::row& row : read_table(world, "world", "item_effects", {"id"}))
			{
				catalog.item_effect_ids.insert(int_cell(row, "item_effects", "id"));
			}
			for (const hb::shared::db::row& row : read_table(world, "world", "maps", {"internal_name"}))
			{
				catalog.map_names.insert(lowercase(text_cell(row, "maps", "internal_name")));
			}
			for (const hb::shared::db::row& row : read_table(world, "world", "spells", {"spell_name"}))
			{
				catalog.spell_names.insert(text_cell(row, "spells", "spell_name"));
			}
			for (const hb::shared::db::row& row : read_table(world, "world", "creature_spawns", {"id"}))
			{
				catalog.spawn_ids.insert(int_cell(row, "creature_spawns", "id"));
			}
			for (const hb::shared::db::row& row : read_table(world, "world", "creatures", {"id"}))
			{
				catalog.creature_ids.insert(int_cell(row, "creatures", "id"));
			}
			for (const hb::shared::db::row& row : read_table(player, "player", "characters", {"id", "account_id"}))
			{
				catalog.character_accounts.emplace(int_cell(row, "characters", "id"),
				                                   int_cell(row, "characters", "account_id"));
			}
			return catalog;
		}

		// --- player.db: reported, never written ---

		void check_player(hb::shared::db::database& player, const sweep_catalog& catalog, sweep_mode mode,
		                  sweep_totals& totals)
		{
			{
				check_tally tally("player_items.item_id", mode, totals);
				for (const hb::shared::db::row& row :
				     read_table(player, "player", "player_items", {"guid", "character_id", "item_id"}))
				{
					const std::int64_t item_id = int_cell(row, "player_items", "item_id");
					tally.note(classify_player_item(catalog, item_id),
					           [&]
					           {
						           const std::optional<std::int64_t> owner =
							           nullable_int_cell(row, "player_items", "character_id");
						           return std::format("player_items guid {} (character {}) names item {}, which world.items "
						                              "does not hold",
						                              int_cell(row, "player_items", "guid"),
						                              owner.has_value() ? std::to_string(*owner) : std::string("none"),
						                              item_id);
					           });
				}
			}
			{
				check_tally tally("character_position.map_name", mode, totals);
				for (const hb::shared::db::row& row :
				     read_table(player, "player", "character_position", {"character_id", "map_name"}))
				{
					const std::string map_name = text_cell(row, "character_position", "map_name");
					tally.note(classify_character_position(catalog, map_name),
					           [&]
					           {
						           return std::format("character {} stands on map '{}', which world.maps does not hold - "
						                              "the character cannot enter the world until it is moved",
						                              int_cell(row, "character_position", "character_id"), map_name);
					           });
				}
			}
			{
				check_tally tally("character_spells.internal_spell_name", mode, totals);
				for (const hb::shared::db::row& row :
				     read_table(player, "player", "character_spells", {"id", "character_id", "internal_spell_name"}))
				{
					const std::string spell_name = text_cell(row, "character_spells", "internal_spell_name");
					tally.note(classify_character_spell(catalog, spell_name),
					           [&]
					           {
						           return std::format("character_spells row {} (character {}) names spell '{}', which "
						                              "world.spells does not hold - deleted when that character next enters",
						                              int_cell(row, "character_spells", "id"),
						                              int_cell(row, "character_spells", "character_id"), spell_name);
					           });
				}
			}
		}

		// --- gamedata.db: dangling rows removed, dead owners cleared ---

		// The writes a gamedata pass decided on, applied together in one transaction once every row is classified.
		struct gamedata_writes
		{
			std::vector<std::int64_t> buyback_ids;
			std::vector<std::int64_t> ground_item_ids;
			std::vector<std::int64_t> ownerless_ground_item_ids;
			std::vector<std::int64_t> spawned_creature_guids;
			std::vector<std::string> sky_maps;
		};

		[[nodiscard]] gamedata_writes check_gamedata(hb::shared::db::database& gamedata, const sweep_catalog& catalog,
		                                             sweep_mode mode, sweep_totals& totals)
		{
			gamedata_writes writes;
			{
				check_tally tally("buyback_history", mode, totals);
				for (const hb::shared::db::row& row :
				     read_table(gamedata, "gamedata", "buyback_history", {"id", "account_id", "character_id", "item_id"}))
				{
					const std::int64_t id = int_cell(row, "buyback_history", "id");
					const std::int64_t account_id = int_cell(row, "buyback_history", "account_id");
					const std::int64_t character_id = int_cell(row, "buyback_history", "character_id");
					const std::int64_t item_id = int_cell(row, "buyback_history", "item_id");
					const sweep_verdict verdict = classify_buyback(catalog, account_id, character_id, item_id);
					tally.note(verdict,
					           [&]
					           {
						           return std::format("buy-back row {} (character {}, account {}, item {}) references a "
						                              "character or an item that no longer exists",
						                              id, character_id, account_id, item_id);
					           });
					if (verdict == sweep_verdict::remove)
					{
						writes.buyback_ids.push_back(id);
					}
				}
			}
			{
				check_tally tally("ground_items", mode, totals);
				for (const hb::shared::db::row& row :
				     read_table(gamedata, "gamedata", "ground_items",
			                                {"ground_instance_id", "item_id", "map", "owner_character_id"}))
				{
					const std::int64_t id = int_cell(row, "ground_items", "ground_instance_id");
					const std::int64_t item_id = int_cell(row, "ground_items", "item_id");
					const std::string map_name = text_cell(row, "ground_items", "map");
					const std::optional<std::int64_t> owner = nullable_int_cell(row, "ground_items", "owner_character_id");
					const sweep_verdict verdict = classify_ground_item(catalog, item_id, map_name, owner);
					tally.note(verdict,
					           [&]
					           {
						           return verdict == sweep_verdict::clear_owner
						                      ? std::format("ground item {} is owned by character {}, which no longer "
						                                    "exists - freed for anyone",
						                                    id, *owner)
						                      : std::format("ground item {} (item {} on map '{}') references an item or a "
						                                    "map that no longer exists",
						                                    id, item_id, map_name);
					           });
					if (verdict == sweep_verdict::remove)
					{
						writes.ground_item_ids.push_back(id);
					}
					else if (verdict == sweep_verdict::clear_owner)
					{
						writes.ownerless_ground_item_ids.push_back(id);
					}
				}
			}
			{
				check_tally tally("spawned_creatures", mode, totals);
				for (const hb::shared::db::row& row :
				     read_table(gamedata, "gamedata", "spawned_creatures", {"guid", "spawn_id", "creature_id"}))
				{
					const std::int64_t guid = int_cell(row, "spawned_creatures", "guid");
					const std::int64_t spawn_id = int_cell(row, "spawned_creatures", "spawn_id");
					const std::int64_t creature_id = int_cell(row, "spawned_creatures", "creature_id");
					const sweep_verdict verdict = classify_spawned_creature(catalog, spawn_id, creature_id);
					tally.note(verdict,
					           [&]
					           {
						           return std::format("spawned creature {} (spawn {}, creature {}) references a spawn or "
						                              "a creature template world.db no longer holds",
						                              guid, spawn_id, creature_id);
					           });
					if (verdict == sweep_verdict::remove)
					{
						writes.spawned_creature_guids.push_back(guid);
					}
				}
			}
			{
				check_tally tally("sky_state.map", mode, totals);
				for (const hb::shared::db::row& row : read_table(gamedata, "gamedata", "sky_state", {"map"}))
				{
					std::string map_name = text_cell(row, "sky_state", "map");
					const sweep_verdict verdict = classify_sky_state(catalog, map_name);
					tally.note(verdict,
					           [&] { return std::format("sky state for map '{}', which world.maps does not hold", map_name); });
					if (verdict == sweep_verdict::remove)
					{
						writes.sky_maps.push_back(std::move(map_name));
					}
				}
			}
			return writes;
		}

		// Applies the decided writes in ONE transaction: all of them land or none do. A failure is logged and
		// rolled back rather than refusing the boot - see run_reference_sweep's contract.
		void apply_gamedata_writes(hb::shared::db::database& gamedata, const gamedata_writes& writes)
		{
			const std::size_t total = writes.buyback_ids.size() + writes.ground_item_ids.size() +
			                          writes.ownerless_ground_item_ids.size() + writes.spawned_creature_guids.size() +
			                          writes.sky_maps.size();
			if (total == 0)
			{
				return;
			}
			hb::shared::db::database::transaction guard(gamedata);
			bool all_written = true;
			const auto track = [&all_written](std::int64_t affected) { all_written = all_written && affected >= 0; };
			for (const std::int64_t id : writes.buyback_ids)
			{
				track(gamedata.remove("buyback_history", {{"id", id}}));
			}
			for (const std::int64_t id : writes.ground_item_ids)
			{
				track(gamedata.remove("ground_items", {{"ground_instance_id", id}}));
			}
			for (const std::int64_t id : writes.ownerless_ground_item_ids)
			{
				// owner and window together: the row allows one only with the other
				track(gamedata.update("ground_items", {{"owner_character_id", nullptr}, {"owner_protect_until", nullptr}},
				                      {{"ground_instance_id", id}}));
			}
			for (const std::int64_t guid : writes.spawned_creature_guids)
			{
				track(gamedata.remove("spawned_creatures", {{"guid", guid}}));
			}
			for (const std::string& map_name : writes.sky_maps)
			{
				track(gamedata.remove("sky_state", {{"map", map_name}}));
			}
			if (!all_written || !guard.commit())
			{
				log::error("reference sweep: {} gamedata write(s) failed to apply - rolled back, the dangling rows remain "
				           "and are tolerated downstream",
				           total);
			}
		}

		// --- world.db: authored rules, reported ---

		void check_world(hb::shared::db::database& world, const sweep_catalog& catalog, sweep_mode mode,
		                 sweep_totals& totals)
		{
			{
				check_tally tally("npc_offerings typed keys", mode, totals);
				for (const hb::shared::db::row& row :
				     read_table(world, "world", "npc_offerings",
				                {"id", "kind", "talk_node_id", "shop_id", "spell_shop_id"}))
				{
					offering_keys keys;
					keys.kind = int_cell(row, "npc_offerings", "kind");
					keys.talk_node_id = nullable_int_cell(row, "npc_offerings", "talk_node_id");
					keys.shop_id = nullable_int_cell(row, "npc_offerings", "shop_id");
					keys.spell_shop_id = nullable_int_cell(row, "npc_offerings", "spell_shop_id");
					tally.note(classify_offering(keys),
					           [&]
					           {
						           const std::string_view expected = offering_reference_column(static_cast<int>(keys.kind));
						           return std::format("offering {} of kind {} must set {} and leave the other typed keys "
						                              "NULL (talk_node_id {}, shop_id {}, spell_shop_id {})",
						                              int_cell(row, "npc_offerings", "id"), keys.kind,
						                              expected.empty() ? std::string_view("none of them") : expected,
						                              keys.talk_node_id.has_value() ? "set" : "NULL",
						                              keys.shop_id.has_value() ? "set" : "NULL",
						                              keys.spell_shop_id.has_value() ? "set" : "NULL");
					           });
				}
			}
			{
				check_tally tally("status_effects.display_id", mode, totals);
				for (const hb::shared::db::row& row : read_table(world, "world", "status_effects", {"id", "display_id"}))
				{
					tally.note(classify_status_display(nullable_text_cell(row, "status_effects", "display_id")),
					           [&]
					           {
						           return std::format("status effect {} stores display_id '' - 'no aura' is NULL",
						                              int_cell(row, "status_effects", "id"));
					           });
				}
			}
			{
				check_tally tally("items.effect_id", mode, totals);
				for (const hb::shared::db::row& row : read_table(world, "world", "items", {"id", "effect_id"}))
				{
					const std::int64_t effect_id = int_cell(row, "items", "effect_id");
					tally.note(classify_item_effect(catalog, effect_id),
					           [&]
					           {
						           return std::format("item {} names effect {}, which is neither 0 (no effect) nor an "
						                              "item_effects row",
						                              int_cell(row, "items", "id"), effect_id);
					           });
				}
			}
		}

	} // namespace

	// --- the classifiers ---

	sweep_verdict classify_player_item(const sweep_catalog& catalog, std::int64_t item_id)
	{
		return catalog.item_ids.contains(item_id) ? sweep_verdict::keep : sweep_verdict::report;
	}

	sweep_verdict classify_character_position(const sweep_catalog& catalog, std::string_view map_name)
	{
		return catalog.map_names.contains(lowercase(map_name)) ? sweep_verdict::keep : sweep_verdict::report;
	}

	sweep_verdict classify_character_spell(const sweep_catalog& catalog, std::string_view spell_name)
	{
		return catalog.spell_names.contains(std::string(spell_name)) ? sweep_verdict::keep : sweep_verdict::report;
	}

	sweep_verdict classify_buyback(const sweep_catalog& catalog, std::int64_t account_id, std::int64_t character_id,
	                               std::int64_t item_id)
	{
		const auto character = catalog.character_accounts.find(character_id);
		const bool owner_resolves = character != catalog.character_accounts.end() && character->second == account_id;
		return owner_resolves && catalog.item_ids.contains(item_id) ? sweep_verdict::keep : sweep_verdict::remove;
	}

	sweep_verdict classify_ground_item(const sweep_catalog& catalog, std::int64_t item_id, std::string_view map_name,
	                                   const std::optional<std::int64_t>& owner_character_id)
	{
		if (!catalog.item_ids.contains(item_id) || !catalog.map_names.contains(lowercase(map_name)))
		{
			return sweep_verdict::remove;
		}
		if (owner_character_id.has_value() && !catalog.character_accounts.contains(*owner_character_id))
		{
			return sweep_verdict::clear_owner;
		}
		return sweep_verdict::keep;
	}

	sweep_verdict classify_spawned_creature(const sweep_catalog& catalog, std::int64_t spawn_id,
	                                        std::int64_t creature_id)
	{
		return catalog.spawn_ids.contains(spawn_id) && catalog.creature_ids.contains(creature_id) ? sweep_verdict::keep
		                                                                                          : sweep_verdict::remove;
	}

	sweep_verdict classify_sky_state(const sweep_catalog& catalog, std::string_view map_name)
	{
		return catalog.map_names.contains(lowercase(map_name)) ? sweep_verdict::keep : sweep_verdict::remove;
	}

	sweep_verdict classify_offering(const offering_keys& keys)
	{
		const std::string_view expected = offering_reference_column(static_cast<int>(keys.kind));
		const auto matches = [&expected](std::string_view column, const std::optional<std::int64_t>& value)
		{
			// the matching key must be set; every other key must be NULL
			return (expected == column) == value.has_value();
		};
		return matches("talk_node_id", keys.talk_node_id) && matches("shop_id", keys.shop_id) &&
		               matches("spell_shop_id", keys.spell_shop_id)
		           ? sweep_verdict::keep
		           : sweep_verdict::report;
	}

	sweep_verdict classify_status_display(const std::optional<std::string>& display_id)
	{
		return display_id.has_value() && display_id->empty() ? sweep_verdict::report : sweep_verdict::keep;
	}

	sweep_verdict classify_item_effect(const sweep_catalog& catalog, std::int64_t effect_id)
	{
		constexpr auto no_effect = static_cast<std::int64_t>(hb::shared::game::item_effect::none);
		return effect_id == no_effect || catalog.item_effect_ids.contains(effect_id) ? sweep_verdict::keep
		                                                                              : sweep_verdict::report;
	}

	bool run_reference_sweep(hb::shared::db::database& player, hb::shared::db::database& gamedata,
	                         hb::shared::db::database& world, sweep_mode mode)
	{
		const auto started = std::chrono::steady_clock::now();
		sweep_totals totals;
		try
		{
			const sweep_catalog catalog = gather_catalog(player, world);
			check_player(player, catalog, mode, totals);
			const gamedata_writes writes = check_gamedata(gamedata, catalog, mode, totals);
			check_world(world, catalog, mode, totals);
			if (mode == sweep_mode::apply)
			{
				apply_gamedata_writes(gamedata, writes);
			}
		}
		catch (const sweep_shape_error& error)
		{
			log::error("reference sweep: a table does not have the shape this server reads ({}) - refusing to boot",
			           error.what());
			return false;
		}

		const double elapsed_ms =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		// THE COST LINE. Read by whoever measures the sweep (Debug and Release, .claude/docs/
		// performance_measurement.md); the format is part of that measurement, so keep the fields.
		log::info("reference sweep ({}): {} row(s) checked, {} reported, {} removed, {} owner(s) cleared in {:.2f} ms",
		          mode_name(mode), totals.rows_checked, totals.reported, totals.removed, totals.owners_cleared,
		          elapsed_ms);
		return true;
	}

#ifdef DEF_CLAUDE_TESTING
	bool self_test_reference_sweep_classifier()
	{
		hb::shared::util::self_test_checks check;

		namespace game = hb::shared::game;

		constexpr std::int64_t sword = 11;
		constexpr std::int64_t gone_item = 12;
		constexpr auto no_effect = static_cast<std::int64_t>(game::item_effect::none);
		constexpr std::int64_t heal_effect = 1;
		constexpr std::int64_t gone_effect = 9;
		constexpr std::int64_t negative_effect = -1;
		constexpr std::int64_t alice = 100;
		constexpr std::int64_t alice_account = 1;
		constexpr std::int64_t other_account = 2;
		constexpr std::int64_t gone_character = 101;
		constexpr std::int64_t spawn = 5;
		constexpr std::int64_t gone_spawn = 6;
		constexpr std::int64_t slime = 7;
		constexpr std::int64_t gone_creature = 8;
		constexpr std::int64_t talk_node = 3710;
		constexpr std::int64_t shop = 1;

		sweep_catalog catalog;
		catalog.item_ids = {sword};
		catalog.item_effect_ids = {heal_effect};
		catalog.map_names = {"aresden"};
		catalog.spell_names = {"energy_bolt"};
		catalog.spawn_ids = {spawn};
		catalog.creature_ids = {slime};
		catalog.character_accounts = {{alice, alice_account}};

		// PLAYER.DB IS ONLY EVER REPORTED - the three rows that would silently destroy a character's property if a
		// later edit turned them into a delete
		check(classify_player_item(catalog, sword) == sweep_verdict::keep &&
		          classify_player_item(catalog, gone_item) == sweep_verdict::report,
		      "sweep classifier: an owned item naming a missing world item is REPORTED, never removed");
		check(classify_character_position(catalog, "aresden") == sweep_verdict::keep &&
		          classify_character_position(catalog, "AresDen") == sweep_verdict::keep &&
		          classify_character_position(catalog, "nowhere") == sweep_verdict::report,
		      "sweep classifier: a position on a missing map is REPORTED; map names compare case-insensitively");
		check(classify_character_spell(catalog, "energy_bolt") == sweep_verdict::keep &&
		          classify_character_spell(catalog, "forgotten_spell") == sweep_verdict::report,
		      "sweep classifier: a book row naming a missing spell is REPORTED (world entry is what deletes it)");

		// GAMEDATA.DB: dangling rows removed
		check(classify_buyback(catalog, alice_account, alice, sword) == sweep_verdict::keep,
		      "sweep classifier: a buy-back row whose character, account and item all resolve is kept");
		check(classify_buyback(catalog, alice_account, alice, gone_item) == sweep_verdict::remove,
		      "sweep classifier: a buy-back row whose item is gone is REMOVED (the old 'row stays' choice, reversed)");
		check(classify_buyback(catalog, alice_account, gone_character, sword) == sweep_verdict::remove &&
		          classify_buyback(catalog, other_account, alice, sword) == sweep_verdict::remove,
		      "sweep classifier: a buy-back row for a deleted character, or under the wrong account, is REMOVED");

		check(classify_ground_item(catalog, sword, "aresden", std::nullopt) == sweep_verdict::keep &&
		          classify_ground_item(catalog, sword, "aresden", alice) == sweep_verdict::keep,
		      "sweep classifier: a free item and an item owned by a living character are both kept");
		check(classify_ground_item(catalog, sword, "aresden", gone_character) == sweep_verdict::clear_owner,
		      "sweep classifier: an item whose owner was deleted is FREED, not removed - the item still exists");
		check(classify_ground_item(catalog, gone_item, "aresden", std::nullopt) == sweep_verdict::remove &&
		          classify_ground_item(catalog, sword, "nowhere", std::nullopt) == sweep_verdict::remove,
		      "sweep classifier: an item naming a missing item or a missing map is REMOVED");
		check(classify_ground_item(catalog, gone_item, "aresden", gone_character) == sweep_verdict::remove,
		      "sweep classifier: a missing item WINS over a missing owner - nothing is freed that cannot exist");

		check(classify_spawned_creature(catalog, spawn, slime) == sweep_verdict::keep &&
		          classify_spawned_creature(catalog, gone_spawn, slime) == sweep_verdict::remove &&
		          classify_spawned_creature(catalog, spawn, gone_creature) == sweep_verdict::remove,
		      "sweep classifier: a spawned creature whose spawn or template is gone is REMOVED");
		check(classify_sky_state(catalog, "aresden") == sweep_verdict::keep &&
		          classify_sky_state(catalog, "nowhere") == sweep_verdict::remove,
		      "sweep classifier: sky state for a missing map is REMOVED");

		// WORLD.DB: authored rules, reported
		const auto talk_kind = static_cast<std::int64_t>(game::offering_kind::talk);
		const auto shop_kind = static_cast<std::int64_t>(game::offering_kind::shop);
		const auto spell_shop_kind = static_cast<std::int64_t>(game::offering_kind::spell_shop);
		const auto quest_kind = static_cast<std::int64_t>(game::offering_kind::quest);
		check(classify_offering({.kind = talk_kind, .talk_node_id = talk_node}) == sweep_verdict::keep &&
		          classify_offering({.kind = shop_kind, .shop_id = shop}) == sweep_verdict::keep &&
		          classify_offering({.kind = spell_shop_kind, .spell_shop_id = shop}) == sweep_verdict::keep &&
		          classify_offering({.kind = quest_kind}) == sweep_verdict::keep,
		      "sweep classifier: an offering setting exactly its kind's key (or none, for quest) is kept");
		check(classify_offering({.kind = talk_kind}) == sweep_verdict::report,
		      "sweep classifier: a talk offering with no talk_node_id is REPORTED");
		check(classify_offering({.kind = shop_kind, .talk_node_id = talk_node}) == sweep_verdict::report &&
		          classify_offering({.kind = talk_kind, .talk_node_id = talk_node, .shop_id = shop}) ==
		              sweep_verdict::report &&
		          classify_offering({.kind = quest_kind, .spell_shop_id = shop}) == sweep_verdict::report,
		      "sweep classifier: an offering setting the wrong key, or a second key, is REPORTED");

		check(classify_status_display(std::nullopt) == sweep_verdict::keep &&
		          classify_status_display(std::string("aura_illusion")) == sweep_verdict::keep &&
		          classify_status_display(std::string()) == sweep_verdict::report,
		      "sweep classifier: display_id is NULL or a key - the empty string is REPORTED");
		check(classify_item_effect(catalog, no_effect) == sweep_verdict::keep &&
		          classify_item_effect(catalog, heal_effect) == sweep_verdict::keep &&
		          classify_item_effect(catalog, gone_effect) == sweep_verdict::report &&
		          classify_item_effect(catalog, negative_effect) == sweep_verdict::report,
		      "sweep classifier: effect_id is 0 or an item_effects row - anything else is REPORTED");

		return check.ok();
	}
#endif

} // namespace hb::server
