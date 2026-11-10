#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "persistence_player.h"

#include "shared/game/dialogue.h"
#include "shared/game/gameobject.h"
#include "shared/game/item.h"
#include "shared/game/profession.h"
#include "shared/game/spell.h"
#include "shared/util/self_test.h"
#include "shared/util/unix_time.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// HB-0834: the alchemy core (alchemy_contracts.md A, C, G) on the self-test's real catalogs with a synthetic bowl,
// herbs, notes and recipes: the roll curve, the B.2 loader rules, the match, the book, the probe and its rate gate,
// the note, the brew gates, the job, its consumption and its interrupts. Debug builds only.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{
		constexpr int field_half = 4;
		constexpr double now = 1000.0;
		constexpr std::uint32_t player_id = 0x7F000834;
		constexpr std::int64_t player_character = 90'834;
		constexpr std::int64_t minted_row_id_floor = 834'000;
		// Fixture ids, outside every seeded row (990834..990849 grepped unused in src/ on 2026-11-02).
		constexpr int bowl_item_id = self_test_ids::alchemy_bowl_item_id;
		constexpr int bowl_effect_id = self_test_ids::alchemy_bowl_item_id;
		constexpr int herb_a_id = self_test_ids::alchemy_herb_a_id;
		constexpr int herb_b_id = self_test_ids::alchemy_herb_b_id;
		constexpr int herb_c_id = self_test_ids::alchemy_herb_c_id;
		constexpr int potion_id = self_test_ids::alchemy_potion_id;
		constexpr int note_item_id = self_test_ids::alchemy_note_item_id;
		constexpr int note_effect_id = self_test_ids::alchemy_note_item_id;
		constexpr std::int64_t starter_recipe_id = self_test_ids::alchemy_starter_recipe_id; // A + B, starter, skill 1
		constexpr std::int64_t discover_recipe_id = self_test_ids::alchemy_discover_recipe_id; // A x2, discover, skill 1
		constexpr std::int64_t note_recipe_id = self_test_ids::alchemy_note_recipe_id;     // B, note only, skill 300
		constexpr std::int64_t hard_recipe_id = self_test_ids::alchemy_hard_recipe_id;     // C, discover, skill 300
		constexpr std::uint64_t bowl_row_id = self_test_ids::alchemy_bowl_item_id;
		constexpr std::uint64_t herb_a_row_id = self_test_ids::alchemy_herb_a_id;
		constexpr std::uint64_t herb_b_row_id = self_test_ids::alchemy_herb_b_id;
		constexpr std::uint64_t herb_c_row_id = self_test_ids::alchemy_herb_c_id;
		constexpr std::uint64_t note_row_id = self_test_ids::alchemy_note_item_id;
		constexpr std::uint64_t second_note_row_id = self_test_ids::alchemy_second_note_row_id;
		constexpr std::uint64_t far_row_id = self_test_ids::alchemy_far_row_id; // an item id the bag does not hold
		constexpr int hard_skill = 300;
		constexpr int alchemy_skill_max = 400;
		constexpr int alchemy_top_cost = 2500;
		constexpr int brew_ms = 3000;
		constexpr std::uint32_t herb_stock = 200;
		constexpr int stack_max = 999;
		constexpr double after_brew = 3.01; // past one brew's 3000 ms
		constexpr double probe_early = 0.1; // inside the 250 ms probe interval
		constexpr double probe_late = 0.26; // past it
		constexpr int discovery_attempts_max = 40; // 50% a try: 40 ruins in a row is 1 in 2^40
		constexpr std::uint16_t batch_count = 3;
		constexpr std::uint16_t over_stock = herb_stock + 1;
		// P3b fixtures (990850..990860 grepped unused in src/ on 2026-11-02).
		constexpr int trainer_creature_id = self_test_ids::alchemy_trainer_creature_id;
		constexpr int trainer_offering_id = self_test_ids::alchemy_trainer_creature_id;
		constexpr std::uint32_t trainer_ucid = creature_ucid_base + self_test_ids::alchemy_trainer_creature_id;
		constexpr std::uint8_t test_path_id = 200; // a chosen non-Traveler path may learn (HB-0661)
		constexpr std::int64_t late_starter_recipe_id = self_test_ids::alchemy_late_starter_recipe_id; // B + C, a starter added after the learn
		constexpr int rejuvenate_item_id = self_test_ids::alchemy_rejuvenate_item_id;
		constexpr int rejuvenate_effect_id = self_test_ids::alchemy_rejuvenate_item_id;
		constexpr int unfreeze_item_id = self_test_ids::alchemy_unfreeze_item_id;
		constexpr int unfreeze_effect_id = self_test_ids::alchemy_unfreeze_item_id;
		constexpr int ward_item_id = self_test_ids::alchemy_ward_item_id;
		constexpr int ward_effect_id = self_test_ids::alchemy_ward_item_id;
		constexpr std::uint64_t rejuvenate_row_id = self_test_ids::alchemy_rejuvenate_item_id;
		constexpr std::uint64_t unfreeze_row_id = self_test_ids::alchemy_unfreeze_item_id;
		constexpr std::uint64_t ward_row_id = self_test_ids::alchemy_ward_item_id;
		constexpr std::uint64_t filler_row_id_floor = 990'855'000; // the bag-filling stacks of the full-bag test
		constexpr int rejuvenate_percent = 15;
		constexpr int pool_max = 200;
		constexpr int hp_low = 10;
		constexpr int chilled_status_id = 1;          // hb_world status_effects: chilled (B.4)
		constexpr int defense_shield_status_id = 2;   // hb_world status_effects: defense_shield, exclusive group 1
		constexpr int magic_protection_spell_id = 11; // hb_world spells: magic_protection (D.2), its group 1 ward
		constexpr double status_seconds = 60.0;
		constexpr int untimed_tick_ms = 0;
	} // namespace

	bool world_runtime::self_test_alchemy(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		// 1. THE ROLL CURVE (G): 50% at the requirement, linear to 95% a hundred above, capped; 0 below.
		check(game::brew_success_chance_percent(100, 100) == 50 && game::brew_success_chance_percent(150, 100) == 72 &&
		          game::brew_success_chance_percent(200, 100) == 95 &&
		          game::brew_success_chance_percent(400, 100) == 95 && game::brew_success_chance_percent(99, 100) == 0 &&
		          game::brew_success_chance_percent(400, 400) == 50,
		      "alchemy roll: 50% at the requirement, 72% at +50, 95% at +100 and above, 0 below");

		// 2. THE LOADER RULES (B.2) and THE MATCH (C.2): order-free, types AND counts.
		const auto alchemy = [](std::int64_t id, game::recipe_learn_mode mode, int skill, std::vector<recipe_item> inputs)
		{
			recipe_definition recipe;
			recipe.id = id;
			recipe.internal_name = "self_test_brew";
			recipe.profession_id = game::profession_alchemy_id;
			recipe.required_skill = skill;
			recipe.station = game::station_type::alchemy;
			recipe.learn_mode = mode;
			recipe.cook_ms = brew_ms;
			recipe.skill_gain_percent = game::recipe_skill_gain_percent_max;
			std::ranges::sort(inputs, {}, &recipe_item::item_id);
			recipe.inputs = std::move(inputs);
			recipe.outputs = {recipe_item{.item_id = potion_id, .qty = 1}};
			return recipe;
		};
		const recipe_definition starter = alchemy(starter_recipe_id, game::recipe_learn_mode::starter, 1,
		                                          {{.item_id = herb_a_id, .qty = 1}, {.item_id = herb_b_id, .qty = 1}});
		const recipe_definition discover =
			alchemy(discover_recipe_id, game::recipe_learn_mode::discover, 1, {{.item_id = herb_a_id, .qty = 2}});
		const recipe_definition note_only =
			alchemy(note_recipe_id, game::recipe_learn_mode::note, hard_skill, {{.item_id = herb_b_id, .qty = 1}});
		const recipe_definition hard =
			alchemy(hard_recipe_id, game::recipe_learn_mode::discover, hard_skill, {{.item_id = herb_c_id, .qty = 1}});
		{
			std::vector<recipe_definition> judged{starter, discover};
			recipe_definition public_brew =
				alchemy(1, game::recipe_learn_mode::with_profession, 1, {{.item_id = 7, .qty = 1}});
			recipe_definition seven_inputs = alchemy(2, game::recipe_learn_mode::discover, 1, {});
			for (int item = 1; item <= static_cast<int>(net::brew_slot_count_max) + 1; ++item)
			{
				seven_inputs.inputs.push_back(recipe_item{.item_id = item, .qty = 1});
			}
			recipe_definition two_outputs = alchemy(3, game::recipe_learn_mode::discover, 1, {{.item_id = 8, .qty = 1}});
			two_outputs.outputs.push_back(recipe_item{.item_id = potion_id + 1, .qty = 1});
			// the same types as the starter, other counts: a type set names one recipe, the lower id keeps it
			recipe_definition repeat = alchemy(starter_recipe_id + 100, game::recipe_learn_mode::discover, 1,
			                                   {{.item_id = herb_a_id, .qty = 3}, {.item_id = herb_b_id, .qty = 1}});
			recipe_definition cooking = public_brew;
			cooking.id = 4;
			cooking.station = game::station_type::cooking;
			const recipe_definition no_inputs = alchemy(5, game::recipe_learn_mode::discover, 1, {});
			recipe_definition private_cooking = cooking;
			private_cooking.id = 6;
			private_cooking.learn_mode = game::recipe_learn_mode::starter;
			judged.insert(judged.end(), {public_brew, seven_inputs, two_outputs, repeat, cooking, no_inputs, private_cooking});
			const std::size_t dropped = recipe_catalog::drop_invalid_alchemy(judged);
			const auto kept = [&judged](std::int64_t id)
			{ return std::ranges::find(judged, id, &recipe_definition::id) != judged.end(); };
			check(dropped == 6 && kept(starter_recipe_id) && kept(discover_recipe_id) && kept(4) && !kept(1) && !kept(2) &&
			          !kept(3) && !kept(5) && !kept(6) && !kept(starter_recipe_id + 100),
			      "alchemy loader: a public, a 0-input, a 7-input, a two-output and a repeated-type-set alchemy recipe are "
			      "left out, and a private cooking recipe; public cooking is untouched");
		}
		recipe_catalog matcher;
		matcher.self_test_define(starter);
		matcher.self_test_define(discover);
		const recipe_definition* by_types = matcher.alchemy_by_types({herb_b_id, herb_a_id});
		const recipe_definition* exact =
			matcher.alchemy_by_lines({{.item_id = herb_b_id, .qty = 1}, {.item_id = herb_a_id, .qty = 1}});
		check(by_types != nullptr && by_types->id == starter_recipe_id && exact == by_types &&
		          matcher.alchemy_by_lines({{.item_id = herb_b_id, .qty = 2}, {.item_id = herb_a_id, .qty = 1}}) ==
		              nullptr &&
		          matcher.alchemy_by_types({herb_a_id, herb_b_id, herb_c_id}) == nullptr &&
		          matcher.alchemy_by_types({}) == nullptr,
		      "alchemy match: order-free; the types find the recipe, the lines need the counts too; a superset or an "
		      "empty set matches nothing");

		// 3. THE RIG: Alchemy, a bowl, three herbs, a potion, a note of the note-only recipe.
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "alchemy: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		sim.m_now_seconds = now;
		sim.m_clients.reserve(1);
		constexpr std::int64_t alchemy_id = game::profession_alchemy_id;
		std::erase_if(sim.m_profession_roster, [](const profession_definition& row) { return row.id == alchemy_id; });
		sim.m_profession_roster.push_back(profession_definition{.id = static_cast<std::uint16_t>(alchemy_id),
		                                                        .internal_name = "alchemy",
		                                                        .kind = game::profession_kind::primary,
		                                                        .skill_max = alchemy_skill_max,
		                                                        .top_step_cost = alchemy_top_cost,
		                                                        .learn_cost_gold = 0});
		rig.items.self_test_define_effect(effect_definition{.id = bowl_effect_id,
		                                                    .effect_name = "self_test_opens_alchemy",
		                                                    .kind = static_cast<int>(game::item_effect::opens_alchemy),
		                                                    .trigger = static_cast<int>(game::effect_trigger::on_item_use)});
		rig.items.self_test_define_effect(effect_definition{.id = note_effect_id,
		                                                    .effect_name = "self_test_learn_recipe",
		                                                    .kind = static_cast<int>(game::item_effect::learn_recipe),
		                                                    .trigger = static_cast<int>(game::effect_trigger::on_item_use),
		                                                    .recipe_id = static_cast<int>(note_recipe_id)});
		const auto define_item = [&rig](int id, int effect_id)
		{
			item_definition item;
			item.id = id;
			item.item_name = "self_test_alchemy_item";
			item.max_stack = stack_max;
			item.max_usage = 1;
			item.effect_ids[0] = effect_id;
			rig.items.self_test_define(item);
		};
		define_item(bowl_item_id, bowl_effect_id);
		define_item(herb_a_id, 0);
		define_item(herb_b_id, 0);
		define_item(herb_c_id, 0);
		define_item(potion_id, 0);
		define_item(note_item_id, note_effect_id);
		// The rig holds the seeded alchemy recipes (0184); the book checks count the fixture's alone.
		sim.m_recipes.self_test_forget_profession(alchemy_id);
		for (const recipe_definition& recipe : {starter, discover, note_only, hard})
		{
			sim.m_recipes.self_test_define(recipe);
		}

		const game::tile_coord centre = field->centre;
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x, centre.y);
		const auto hold = [&player](std::uint64_t row_id, int item_id, std::uint32_t quantity)
		{
			net::inventory_item item;
			item.id = row_id;
			item.item_id = static_cast<std::uint32_t>(item_id);
			item.quantity = quantity;
			item.location = location_inventory;
			player.inventory.push_back(item);
		};
		hold(bowl_row_id, bowl_item_id, 1);
		hold(herb_a_row_id, herb_a_id, herb_stock);
		hold(herb_b_row_id, herb_b_id, herb_stock);
		hold(herb_c_row_id, herb_c_id, herb_stock);
		const auto units = [&player](int item_id) { return bag_units_of(player, item_id); };
		const auto notice_sent = [&player](std::size_t mark, net::notice_code code)
		{
			return std::ranges::any_of(self_test_queued_messages(player, mark), [code](const net::message& sent)
			{
				const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent);
				return notice.has_value() && notice->code == static_cast<std::uint16_t>(code);
			});
		};
		const auto first_of = []<typename message_type>(const std::vector<net::message>& sent,
		                                               const message_type*) -> std::optional<message_type>
		{
			for (const net::message& each : sent)
			{
				if (const std::optional<message_type> parsed = message_type::deserialize(each))
				{
					return parsed;
				}
			}
			return std::nullopt;
		};
		const auto progress_since = [&player](std::size_t mark)
		{
			std::vector<net::brew_progress> seen;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const auto progress = net::brew_progress::deserialize(sent); progress.has_value())
				{
					seen.push_back(*progress);
				}
			}
			return seen;
		};
		const auto mark_now = [&player]() { return player.conn.queued_bytes().size(); };
		const auto unit_mark = [&sim]() { return sim.m_persistence.self_test_outgoing_units().size(); };
		const auto units_since = [&sim](std::size_t from)
		{
			std::vector<write_unit> queued = sim.m_persistence.self_test_outgoing_units();
			queued.erase(queued.begin(), queued.begin() + static_cast<std::ptrdiff_t>(from));
			return queued;
		};
		const auto inserts_recipe = [](const write_unit& unit, std::int64_t recipe_id)
		{
			return std::ranges::any_of(unit.ops, [recipe_id](const write_op& op)
			{
				const auto recipe = op.values.find("recipe_id");
				return op.kind == write_kind::insert && op.table == character_recipes_table &&
				       recipe != op.values.end() && recipe->second == hb::shared::db::value{recipe_id};
			});
		};
		const auto removes_item = [](const write_unit& unit, std::uint64_t row_id)
		{
			return std::ranges::any_of(unit.ops, [row_id](const write_op& op)
			{
				const auto key = op.condition.find(std::string(player_items_key));
				return op.kind == write_kind::remove && op.table == player_items_table && key != op.condition.end() &&
				       key->second == hb::shared::db::value{static_cast<std::int64_t>(row_id)};
			});
		};
		// The one unit of `label` queued since `from`, or nullopt when none or more than one.
		const auto only_unit = [&units_since](std::size_t from, std::string_view label) -> std::optional<write_unit>
		{
			std::vector<write_unit> queued = units_since(from);
			const auto labelled = [label](const write_unit& unit) { return unit.label == label; };
			if (std::ranges::count_if(queued, labelled) != 1)
			{
				return std::nullopt;
			}
			return *std::ranges::find_if(queued, labelled);
		};
		const auto use = [&sim, &player](std::uint64_t row_id)
		{ sim.handle_use_item(player, net::use_item_request{.row_id = row_id}, now); };
		const auto brew = [&sim, &player](std::vector<net::brew_slot> slots, std::uint16_t count, double at)
		{
			sim.handle_brew_request(
				player, net::brew_request{.bowl_row_id = bowl_row_id, .count = count, .slots = std::move(slots)}, at);
		};
		const std::vector<net::brew_slot> starter_slots{{.item_id = herb_b_id, .qty = 1}, {.item_id = herb_a_id, .qty = 1}};

		// 4. OPENING (C.1): refused without Alchemy (55 naming it), opened with it; never consumed.
		std::size_t mark = mark_now();
		use(bowl_row_id);
		check(notice_sent(mark, net::notice_code::placement_requires_profession) &&
		          !first_of(self_test_queued_messages(player, mark), static_cast<net::alchemy_open*>(nullptr)).has_value(),
		      "alchemy: the bowl without Alchemy answers notice 55 and opens nothing");
		mark = mark_now();
		brew(starter_slots, 1, now);
		check(notice_sent(mark, net::notice_code::placement_requires_profession) && !player.brew.has_value(),
		      "alchemy: a brew without Alchemy is refused with 55");

		// 5. THE BOOK (C.6, G): learned at a trainer, the starters land in the learn's unit, once; an unlearn keeps the
		//    book and a relearn duplicates nothing.
		rig.dialogue.self_test_define_offering(
			npc_offering{.id = trainer_offering_id,
			             .creature_id = trainer_creature_id,
			             .kind = static_cast<int>(game::offering_kind::profession_trainer),
			             .profession_id = static_cast<int>(alchemy_id)});
		npc trainer = self_test_creature(trainer_ucid, field->identity.id, centre.x - 1, centre.y);
		trainer.creature_id = trainer_creature_id;
		static_cast<void>(sim.add_npc(std::move(trainer), now));
		sim.m_archetype_roster = {net::archetype_cache_row{.id = test_path_id, .internal_name = "self_test_path"}};
		player.archetype_id = test_path_id;
		player.talk_npc_ucid = trainer_ucid;
		const net::profession_learn_request learn{.npc_ucid = trainer_ucid,
		                                          .profession_id = static_cast<std::uint16_t>(alchemy_id)};
		std::size_t unit_from = unit_mark();
		mark = mark_now();
		sim.handle_profession_learn(player, learn);
		const std::optional<write_unit> learned_unit = only_unit(unit_from, unit_profession_learn);
		const std::optional<net::known_recipes> starter_book =
			first_of(self_test_queued_messages(player, mark), static_cast<net::known_recipes*>(nullptr));
		check(learned_profession(player, alchemy_id) != nullptr && learned_unit.has_value() && learned_unit->atomic &&
		          std::ranges::any_of(learned_unit->ops, [](const write_op& op)
		                              { return op.kind == write_kind::insert && op.table == character_professions_table; }) &&
		          inserts_recipe(*learned_unit, starter_recipe_id) && !inserts_recipe(*learned_unit, discover_recipe_id) &&
		          knows_recipe(player, starter_recipe_id) && starter_book.has_value() &&
		          starter_book->learned_how == net::recipe_learned_how::starter && starter_book->known.size() == 1,
		      "alchemy book: a trainer learn records the starter in the learn's own atomic unit, then known_recipes(starter)");
		write_unit starters = atomic_unit(unit_recipe_starters);
		check(sim.record_missing_starters(player, alchemy_id, starters) == 0 && starters.ops.empty(),
		      "alchemy book: a second grant records nothing");
		sim.handle_profession_unlearn(
			player, net::profession_unlearn_request{.profession_id = static_cast<std::uint16_t>(alchemy_id)});
		const bool kept_through_unlearn = knows_recipe(player, starter_recipe_id);
		unit_from = unit_mark();
		sim.handle_profession_learn(player, learn);
		const std::optional<write_unit> relearned_unit = only_unit(unit_from, unit_profession_learn);
		check(kept_through_unlearn && learned_profession(player, alchemy_id) != nullptr && relearned_unit.has_value() &&
		          !inserts_recipe(*relearned_unit, starter_recipe_id),
		      "alchemy book: an unlearn keeps the book, and a relearn at the trainer duplicates no starter");
		{
			// HB-0845: a refused learn forgets the profession (and resends the skills); learned again after
			sim.handle_profession_unlearn(
				player, net::profession_unlearn_request{.profession_id = static_cast<std::uint16_t>(alchemy_id)});
			unit_from = unit_mark();
			sim.handle_profession_learn(player, learn);
			const std::optional<write_unit> refused_learn = only_unit(unit_from, unit_profession_learn);
			const bool learned_then = learned_profession(player, alchemy_id) != nullptr;
			const bool watched = refused_learn.has_value() && static_cast<bool>(refused_learn->on_refused);
			const std::size_t refused_mark = mark_now();
			if (watched)
			{
				sim.undo_ledger_postings(refused_learn->ledger);
				refused_learn->on_refused();
			}
			const std::optional<net::profession_skills> resent =
				first_of(self_test_queued_messages(player, refused_mark), static_cast<net::profession_skills*>(nullptr));
			check(learned_then && watched && learned_profession(player, alchemy_id) == nullptr && resent.has_value() &&
			          knows_recipe(player, starter_recipe_id),
			      "alchemy book (HB-0845): a refused profession learn forgets the profession and resends the skills; "
			      "starters recorded by an earlier landed learn stay");
			sim.handle_profession_learn(player, learn);
		}
		player.talk_npc_ucid = 0;
		const net::known_recipes book = sim.build_known_recipes(player, alchemy_id, net::recipe_learned_how::sync, 0);
		const std::vector<std::uint16_t> unknown_skills{1, static_cast<std::uint16_t>(hard_skill),
		                                                static_cast<std::uint16_t>(hard_skill)};
		const std::vector<std::uint32_t> reagents{herb_a_id, herb_b_id, herb_c_id};
		check(book.known.size() == 1 && book.known.front().recipe_id == starter_recipe_id &&
		          book.known.front().inputs.size() == 2 && book.known.front().output.item_id == potion_id &&
		          book.unknown_required_skills == unknown_skills && book.reagent_item_ids == reagents &&
		          net::known_recipes::deserialize(book.serialize()) == book,
		      "alchemy book: known carries the starter's lines, the unknowns only their skills, the reagents every input");
		mark = mark_now();
		use(bowl_row_id);
		const std::optional<net::alchemy_open> opened =
			first_of(self_test_queued_messages(player, mark), static_cast<net::alchemy_open*>(nullptr));
		check(opened.has_value() && opened->bowl_row_id == bowl_row_id && units(bowl_item_id) == 1,
		      "alchemy: with Alchemy the bowl answers alchemy_open with its row and is not consumed");

		// 6. THE PROBE (C.3): types only, held items only; note-only answers nothing; one answer per 250 ms.
		const auto probe = [&sim, &player, &first_of](std::uint8_t seq, std::vector<std::uint32_t> ids, double at)
		{
			const std::size_t from = player.conn.queued_bytes().size();
			sim.handle_brew_probe(
				player, net::brew_probe_request{.seq = seq, .bowl_row_id = bowl_row_id, .item_ids = std::move(ids)}, at);
			return first_of(self_test_queued_messages(player, from), static_cast<net::brew_probe_result*>(nullptr));
		};
		double probe_at = now;
		const auto answer_of = [&probe, &probe_at](std::uint8_t seq, std::vector<std::uint32_t> ids)
		{
			probe_at += probe_late;
			return probe(seq, std::move(ids), probe_at);
		};
		const auto known_answer = answer_of(1, {herb_b_id, herb_a_id});
		const auto maybe_answer = answer_of(2, {herb_a_id});
		const auto note_answer = answer_of(3, {herb_b_id});
		const auto hard_answer = answer_of(4, {herb_c_id});
		const auto unheld_answer = answer_of(5, {static_cast<std::uint32_t>(far_row_id)});
		const auto unmatched_answer = answer_of(6, {herb_a_id, herb_c_id});
		check(known_answer.has_value() && known_answer->answer == net::brew_probe_answer::known &&
		          known_answer->recipe_id == starter_recipe_id && known_answer->seq == 1 && maybe_answer.has_value() &&
		          maybe_answer->answer == net::brew_probe_answer::maybe && maybe_answer->recipe_id == 0 &&
		          note_answer.has_value() && note_answer->answer == net::brew_probe_answer::nothing &&
		          hard_answer.has_value() && hard_answer->answer == net::brew_probe_answer::maybe &&
		          unheld_answer.has_value() && unheld_answer->answer == net::brew_probe_answer::nothing &&
		          unmatched_answer.has_value() && unmatched_answer->answer == net::brew_probe_answer::nothing,
		      "alchemy probe: known names the recipe, maybe for an unknown discoverable one (above skill too), nothing "
		      "for a note-only recipe, an unheld item or no match; order-free");
		const auto early = probe(7, {herb_a_id}, probe_at + probe_early);
		const auto earlier = probe(8, {herb_b_id, herb_a_id}, probe_at + probe_early);
		mark = mark_now();
		sim.step_brew_probes(probe_at + probe_early);
		const bool held_back = self_test_queued_messages(player, mark).empty();
		sim.step_brew_probes(probe_at + probe_late);
		const auto latest = first_of(self_test_queued_messages(player, mark), static_cast<net::brew_probe_result*>(nullptr));
		check(!early.has_value() && !earlier.has_value() && held_back && latest.has_value() && latest->seq == 8 &&
		          latest->answer == net::brew_probe_answer::known && !player.brew_probe_waiting.has_value(),
		      "alchemy probe: probes inside 250 ms wait; the latest is answered when the interval ends");

		// 7. THE NOTE (C.5): the profession, not the skill; consumed once; a second copy is refused 78 and kept.
		hold(note_row_id, note_item_id, 1);
		hold(second_note_row_id, note_item_id, 1);
		mark = mark_now();
		unit_from = unit_mark();
		const hb::shared::util::unix_millis read_at = hb::shared::util::now_unix_millis();
		use(note_row_id);
		const std::optional<net::known_recipes> after_note =
			first_of(self_test_queued_messages(player, mark), static_cast<net::known_recipes*>(nullptr));
		const std::optional<write_unit> note_unit = only_unit(unit_from, unit_recipe_note);
		check(knows_recipe(player, note_recipe_id) && units(note_item_id) == 1 && after_note.has_value() &&
		          after_note->learned_how == net::recipe_learned_how::note && after_note->learned_recipe_id == note_recipe_id,
		      "alchemy note: a note above the reader's skill records its recipe, is consumed and sends known_recipes(note)");
		check(note_unit.has_value() && note_unit->atomic && note_unit->ops.size() == 2 &&
		          inserts_recipe(*note_unit, note_recipe_id) && removes_item(*note_unit, note_row_id) &&
		          units_since(unit_from).size() == 1,
		      "alchemy note: the recipe row and the spent note are ONE atomic unit, through the generic use path");
		const auto note_cooldown = player.effect_cooldown_until_ms.find(static_cast<int>(game::item_effect::learn_recipe));
		check(note_cooldown != player.effect_cooldown_until_ms.end() &&
		          note_cooldown->second >= read_at,
		      "alchemy note: a read arms the learn_recipe kind's cooldown, as any use does");
		player.effect_cooldown_until_ms.clear(); // the next read is judged on its recipe, not the clock
		mark = mark_now();
		unit_from = unit_mark();
		use(second_note_row_id);
		check(notice_sent(mark, net::notice_code::recipe_already_known) && units(note_item_id) == 1 &&
		          units_since(unit_from).empty(),
		      "alchemy note: a note whose recipe is known is refused with 78, kept, and writes nothing");

		// 8. THE BREW GATES (A.4): no match 76 and nothing spent; above skill 77 for known and unknown alike.
		mark = mark_now();
		brew({{.item_id = herb_a_id, .qty = 1}, {.item_id = herb_c_id, .qty = 1}}, 1, now);
		const bool no_reaction = notice_sent(mark, net::notice_code::brew_no_reaction);
		mark = mark_now();
		brew({{.item_id = herb_b_id, .qty = 1}}, 1, now); // the note-only recipe, now known, needs 300
		const bool beyond_known = notice_sent(mark, net::notice_code::brew_beyond_skill);
		mark = mark_now();
		brew({{.item_id = herb_c_id, .qty = 1}}, 1, now); // an unknown 300 recipe
		const bool beyond_unknown = notice_sent(mark, net::notice_code::brew_beyond_skill);
		check(no_reaction && beyond_known && beyond_unknown && !player.brew.has_value() && units(herb_a_id) == herb_stock &&
		          units(herb_b_id) == herb_stock && units(herb_c_id) == herb_stock,
		      "alchemy gates: an unmatched mix answers 76, an above-skill recipe 77 (known or not); nothing is spent");
		// Held before the match (PM ruling): an unheld mix answers 52 whether or not it names a recipe.
		mark = mark_now();
		brew({{.item_id = static_cast<std::uint32_t>(far_row_id), .qty = 1}}, 1, now);
		const bool unheld_unmatched = notice_sent(mark, net::notice_code::cook_missing_ingredients) &&
		                              !notice_sent(mark, net::notice_code::brew_no_reaction);
		mark = mark_now();
		brew({{.item_id = herb_a_id, .qty = over_stock}}, 1, now); // the discover recipe's type, more than is held
		const bool unheld_matched = notice_sent(mark, net::notice_code::cook_missing_ingredients) &&
		                            !notice_sent(mark, net::notice_code::brew_no_reaction);
		mark = mark_now();
		brew({{.item_id = herb_a_id, .qty = herb_stock}, {.item_id = herb_a_id, .qty = herb_stock}}, 1, now);
		const bool split_over = notice_sent(mark, net::notice_code::cook_missing_ingredients);
		check(unheld_unmatched && unheld_matched && split_over && !player.brew.has_value() && units(herb_a_id) == herb_stock,
		      "alchemy gates: a mix of items not held (one type split over slots included) answers 52 before any match");

		// 9. AN INTERRUPT and A CANCEL consume nothing.
		mark = mark_now();
		brew(starter_slots, 1, now);
		const bool started = player.brew.has_value();
		sim.interrupt_gathering(player); // what a step, a swing, a cast, a hit or a warp calls
		const std::vector<net::brew_progress> interrupted = progress_since(mark);
		check(started && !player.brew.has_value() && notice_sent(mark, net::notice_code::brew_interrupted) &&
		          interrupted.size() == 2 && interrupted.back().state == net::brew_state::cancelled &&
		          interrupted.back().reason == net::brew_end_reason::interrupted && units(herb_a_id) == herb_stock,
		      "alchemy job: an interrupt ends the brew cancelled / interrupted with notice 79, nothing consumed");
		mark = mark_now();
		brew(starter_slots, 1, now);
		sim.handle_brew_cancel(player, net::brew_cancel_request{});
		const std::vector<net::brew_progress> cancelled = progress_since(mark);
		check(!player.brew.has_value() && cancelled.size() == 2 && cancelled.back().reason == net::brew_end_reason::none &&
		          !notice_sent(mark, net::notice_code::brew_interrupted) && units(herb_b_id) == herb_stock,
		      "alchemy job: a cancel ends the brew cancelled / none, no notice, nothing consumed");

		// 10. A BATCH of a known recipe: each brew consumes its inputs, success or ruin; the skill moves.
		const std::uint32_t progress_before = learned_profession(player, alchemy_id)->progress;
		mark = mark_now();
		double at = now;
		brew(starter_slots, batch_count, at);
		for (std::uint16_t brewed = 0; brewed < batch_count; ++brewed)
		{
			at += after_brew;
			sim.step_brewing(at);
		}
		const std::vector<net::brew_progress> batch = progress_since(mark);
		const auto count_state = [&batch](net::brew_state state)
		{ return static_cast<int>(std::ranges::count(batch, state, &net::brew_progress::state)); };
		const int successes = count_state(net::brew_state::brewed);
		const int ruins = count_state(net::brew_state::ruined);
		const net::profession_skill_entry* after_batch = learned_profession(player, alchemy_id);
		check(!player.brew.has_value() && successes + ruins == batch_count &&
		          count_state(net::brew_state::finished) == 1 && count_state(net::brew_state::started) == batch_count &&
		          units(herb_a_id) == static_cast<int>(herb_stock) - batch_count &&
		          units(herb_b_id) == static_cast<int>(herb_stock) - batch_count && units(potion_id) == successes &&
		          (after_batch->skill > 1 || after_batch->progress > progress_before),
		      "alchemy job: a batch of 3 brews 3 times, consumes the inputs on success and ruin, grants per success and "
		      "raises the skill");

		// 11. DISCOVERY (C.2, F.8): an unknown recipe brews once whatever the count; a success records it.
		bool found_it = false;
		bool always_once = true;
		bool zero_id_while_unknown = true;
		for (int attempt = 0; attempt < discovery_attempts_max && !found_it; ++attempt)
		{
			mark = mark_now();
			brew({{.item_id = herb_a_id, .qty = 2}}, batch_count, at);
			always_once = always_once && player.brew.has_value() && player.brew->remaining == 1;
			const std::vector<net::brew_progress> started_unknown = progress_since(mark);
			zero_id_while_unknown =
				zero_id_while_unknown && !started_unknown.empty() && started_unknown.front().recipe_id == 0;
			at += after_brew;
			unit_from = unit_mark();
			sim.step_brewing(at);
			found_it = knows_recipe(player, discover_recipe_id);
		}
		const std::optional<net::known_recipes> discovered =
			first_of(self_test_queued_messages(player, mark), static_cast<net::known_recipes*>(nullptr));
		const std::vector<net::brew_progress> last_attempt = progress_since(mark);
		const bool brewed_names_it = std::ranges::any_of(last_attempt, [](const net::brew_progress& entry)
		{
			return entry.state == net::brew_state::brewed && entry.recipe_id == discover_recipe_id &&
			       entry.output_item_id == potion_id;
		});
		check(found_it && always_once && zero_id_while_unknown && brewed_names_it && discovered.has_value() &&
		          discovered->learned_how == net::recipe_learned_how::discovered &&
		          discovered->learned_recipe_id == discover_recipe_id && !player.brew.has_value(),
		      "alchemy discovery: an unknown recipe brews once with recipe_id 0; its first success names it, records it "
		      "and sends known_recipes(discovered)");
		const std::optional<write_unit> discovery_unit = only_unit(unit_from, unit_brew);
		check(discovery_unit.has_value() && discovery_unit->atomic && inserts_recipe(*discovery_unit, discover_recipe_id),
		      "alchemy discovery: the recipe row lands in the brew's own atomic unit, with the inputs and the output");
		{
			// HB-0845: the database refuses that brew - the recipe is forgotten, the inputs come back, the potion goes.
			// Memory is put back as it was after the landed brew for the tests below.
			const std::vector<net::inventory_item> bag_landed = player.inventory;
			const std::vector<std::int64_t> book_landed = player.known_recipe_ids;
			const std::int64_t potions_landed = units(potion_id);
			const std::int64_t herbs_landed = units(herb_a_id);
			const std::size_t refused_mark = mark_now();
			const bool watched = discovery_unit.has_value() && static_cast<bool>(discovery_unit->on_refused);
			if (watched)
			{
				sim.undo_ledger_postings(discovery_unit->ledger);
				discovery_unit->on_refused();
			}
			const std::optional<net::known_recipes> resynced =
				first_of(self_test_queued_messages(player, refused_mark), static_cast<net::known_recipes*>(nullptr));
			check(watched && !knows_recipe(player, discover_recipe_id) && units(potion_id) == potions_landed - 1 &&
			          units(herb_a_id) == herbs_landed + 2 && resynced.has_value() &&
			          resynced->learned_how == net::recipe_learned_how::sync,
			      "alchemy discovery (HB-0845): a refused discovering brew forgets the recipe, gives the herbs back, "
			      "takes the potion and resends the book");
			player.inventory = bag_landed;
			player.known_recipe_ids = book_landed;
		}

		// 12. THE BAG CHANGES UNDER A BREW (A.4 gates 1, 5, 6 at completion): refused, nothing consumed.
		const auto take_out = [&player](std::uint64_t row_id)
		{
			const auto held = std::ranges::find(player.inventory, row_id, &net::inventory_item::id);
			const std::uint32_t quantity = held != player.inventory.end() ? held->quantity : 0;
			std::erase_if(player.inventory, [row_id](const net::inventory_item& item) { return item.id == row_id; });
			return quantity;
		};
		const auto refused_at_completion = [&](std::size_t from)
		{
			const std::vector<net::brew_progress> seen = progress_since(from);
			return !player.brew.has_value() && !seen.empty() && seen.back().state == net::brew_state::cancelled &&
			       seen.back().reason == net::brew_end_reason::refused;
		};
		const int b_before = units(herb_b_id);
		mark = mark_now();
		brew(starter_slots, 1, at);
		const std::uint32_t herb_a_held = take_out(herb_a_row_id);
		at += after_brew;
		sim.step_brewing(at);
		check(refused_at_completion(mark) && notice_sent(mark, net::notice_code::cook_missing_ingredients) &&
		          units(herb_b_id) == b_before,
		      "alchemy job: an input gone from the bag at completion refuses the brew with 52, nothing consumed");
		hold(herb_a_row_id, herb_a_id, herb_a_held);
		const int a_before = units(herb_a_id);
		mark = mark_now();
		brew(starter_slots, 1, at);
		static_cast<void>(take_out(bowl_row_id));
		at += after_brew;
		sim.step_brewing(at);
		check(refused_at_completion(mark) && !notice_sent(mark, net::notice_code::cook_missing_ingredients) &&
		          units(herb_a_id) == a_before && units(herb_b_id) == b_before,
		      "alchemy job: the bowl gone from the bag at completion refuses the brew silently, nothing consumed");
		hold(bowl_row_id, bowl_item_id, 1);
		std::erase_if(player.inventory, [](const net::inventory_item& item) { return item.item_id == potion_id; });
		mark = mark_now();
		brew(starter_slots, 1, at);
		std::uint64_t filler = filler_row_id_floor;
		for (int slot = sim.bag_slots_used(player); slot < sim.m_ground.inventory_max; ++slot)
		{
			hold(filler++, herb_c_id, 1); // one slot each, so the potion has nowhere to go
		}
		at += after_brew;
		sim.step_brewing(at);
		check(refused_at_completion(mark) && notice_sent(mark, net::notice_code::cook_bag_full) &&
		          units(herb_a_id) == a_before && units(herb_b_id) == b_before && units(potion_id) == 0,
		      "alchemy job: a bag filled under the brew refuses it at completion with 53, nothing consumed");
		std::erase_if(player.inventory, [](const net::inventory_item& item) { return item.id >= filler_row_id_floor; });
		mark = mark_now();
		brew(starter_slots, 1, at);
		const bool brewing_before_unlearn = player.brew.has_value();
		sim.handle_profession_unlearn(
			player, net::profession_unlearn_request{.profession_id = static_cast<std::uint16_t>(alchemy_id)});
		check(brewing_before_unlearn && !player.brew.has_value() &&
		          notice_sent(mark, net::notice_code::brew_interrupted) && units(herb_a_id) == a_before,
		      "alchemy job: unlearning Alchemy ends the brew in hand (79), nothing consumed");
		player.talk_npc_ucid = trainer_ucid;
		sim.handle_profession_learn(player, learn);
		player.talk_npc_ucid = 0;

		// 13. WORLD ENTRY (C.6): a starter added after the learn is recorded once, then known_recipes(sync).
		sim.m_recipes.self_test_define(alchemy(late_starter_recipe_id, game::recipe_learn_mode::starter, 1,
		                                       {{.item_id = herb_b_id, .qty = 1}, {.item_id = herb_c_id, .qty = 1}}));
		unit_from = unit_mark();
		mark = mark_now();
		sim.send_recipe_books_on_entry(player);
		const std::optional<write_unit> entry_unit = only_unit(unit_from, unit_recipe_starters);
		const std::optional<net::known_recipes> synced =
			first_of(self_test_queued_messages(player, mark), static_cast<net::known_recipes*>(nullptr));
		const bool topped_up = entry_unit.has_value() && entry_unit->atomic && entry_unit->ops.size() == 1 &&
		                       inserts_recipe(*entry_unit, late_starter_recipe_id) &&
		                       knows_recipe(player, late_starter_recipe_id) && synced.has_value() &&
		                       synced->learned_how == net::recipe_learned_how::sync;
		unit_from = unit_mark();
		mark = mark_now();
		sim.send_recipe_books_on_entry(player);
		check(topped_up && units_since(unit_from).empty() &&
		          first_of(self_test_queued_messages(player, mark), static_cast<net::known_recipes*>(nullptr)).has_value(),
		      "alchemy entry: a starter added later is recorded in one atomic unit with known_recipes(sync); a second "
		      "entry writes nothing and still sends the book");

		// 14. POTION EFFECTS (C.7): rejuvenate's fixed percent, unfreeze ends chilled, a ward potion refused under a
		//     live rival ward and kept.
		rig.items.self_test_define_effect(effect_definition{.id = rejuvenate_effect_id,
		                                                    .effect_name = "self_test_rejuvenate",
		                                                    .kind = static_cast<int>(game::item_effect::rejuvenate),
		                                                    .trigger = static_cast<int>(game::effect_trigger::on_item_use),
		                                                    .value_min = rejuvenate_percent,
		                                                    .value_max = rejuvenate_percent});
		rig.items.self_test_define_effect(effect_definition{.id = unfreeze_effect_id,
		                                                    .effect_name = "self_test_remove_chilled",
		                                                    .kind = static_cast<int>(game::item_effect::remove_status),
		                                                    .trigger = static_cast<int>(game::effect_trigger::on_item_use),
		                                                    .status_effect_id = chilled_status_id});
		rig.items.self_test_define_effect(effect_definition{.id = ward_effect_id,
		                                                    .effect_name = "self_test_cast_magic_protection",
		                                                    .kind = static_cast<int>(game::item_effect::cast_on_self),
		                                                    .trigger = static_cast<int>(game::effect_trigger::on_item_use),
		                                                    .spell_id = magic_protection_spell_id});
		define_item(rejuvenate_item_id, rejuvenate_effect_id);
		define_item(unfreeze_item_id, unfreeze_effect_id);
		define_item(ward_item_id, ward_effect_id);
		hold(rejuvenate_row_id, rejuvenate_item_id, 1);
		player.max_hp = pool_max;
		player.current_hp = hp_low;
		player.max_mp = pool_max;
		player.current_mp = 0;
		use(rejuvenate_row_id);
		constexpr int restored = pool_max * rejuvenate_percent / rejuvenate_percent_divisor;
		check(player.current_hp == hp_low + restored && player.current_mp == restored && units(rejuvenate_item_id) == 0,
		      "alchemy potions: rejuvenate 15 restores exactly 15% of max HP and of max MP, and is spent");

		const status_effect_definition* chilled = rig.spells.status_of(chilled_status_id);
		const status_effect_definition* shield = rig.spells.status_of(defense_shield_status_id);
		const spell_definition* ward_spell = rig.spells.definition_of(magic_protection_spell_id);
		const bool ward_rivals_shield =
			shield != nullptr && shield->exclusive_group != 0 && ward_spell != nullptr &&
			std::ranges::any_of(ward_spell->outcomes, [&rig, shield](const spell_outcome_def& outcome)
			{
				const status_effect_definition* status = rig.spells.status_of(outcome.status_effect_id);
				return static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::apply_status &&
				       status != nullptr && status->id != shield->id && status->exclusive_group == shield->exclusive_group;
			});
		check(chilled != nullptr && chilled->internal_name == "chilled" && ward_rivals_shield,
		      "alchemy potions: the catalog holds chilled (1), and magic protection (11) rivals defense shield (2)");
		if (chilled == nullptr || !ward_rivals_shield)
		{
			return check.ok();
		}
		const auto holds_status = [&player](int status_id)
		{ return std::ranges::any_of(player.statuses, [status_id](const active_status& live)
		                             { return live.status_effect_id == status_id; }); };
		player.statuses.push_back(fresh_active_status(chilled_status_id, 0, now + status_seconds,
		                                              status_tick_seconds_of(untimed_tick_ms), status_source{}, now));
		hold(unfreeze_row_id, unfreeze_item_id, 1);
		use(unfreeze_row_id);
		check(!holds_status(chilled_status_id) && units(unfreeze_item_id) == 0,
		      "alchemy potions: unfreeze ends chilled and is spent");

		player.statuses.clear();
		player.statuses.push_back(fresh_active_status(defense_shield_status_id, 0, now + status_seconds,
		                                              status_tick_seconds_of(untimed_tick_ms), status_source{}, now));
		hold(ward_row_id, ward_item_id, 1);
		mark = mark_now();
		unit_from = unit_mark();
		use(ward_row_id);
		check(notice_sent(mark, net::notice_code::already_protected) && units(ward_item_id) == 1 &&
		          units_since(unit_from).empty() && holds_status(defense_shield_status_id),
		      "alchemy potions: a ward potion under a live rival ward is refused with 19 and NOT spent");
		player.statuses.clear();
		mark = mark_now();
		use(ward_row_id);
		check(units(ward_item_id) == 0 && !notice_sent(mark, net::notice_code::already_protected),
		      "alchemy potions: with no rival ward the same potion casts and is spent");

		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
