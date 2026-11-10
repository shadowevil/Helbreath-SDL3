#include "world_runtime.h"

#include "persistence_player.h"

#include "shared/game/gameobject.h"
#include "shared/game/item.h"
#include "shared/game/profession.h"
#include "shared/util/log.h"
#include "shared/util/unix_time.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

// The world runtime's alchemy (HB-0834, alchemy_contracts.md A and C): the bowl is a bag item that opens the dialog,
// the private recipe book lives in hb_player character_recipes, a probe answers what a set of ingredient types makes,
// and a brew runs on a timer like a cooking craft (world_runtime_cooking.cpp), its inputs consumed on success and
// failure alike. Members declared in world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;

	namespace
	{
		[[nodiscard]] bool is_private(const recipe_definition& recipe)
		{
			return recipe.learn_mode != hb::shared::game::recipe_learn_mode::with_profession;
		}

		[[nodiscard]] double seconds_of_ms(int ms)
		{
			return static_cast<double>(ms) / units::milliseconds_per_second;
		}
	} // namespace

	// --- the catalog and the book ---

	void world_runtime::check_alchemy_catalog()
	{
		namespace game = hb::shared::game;
		for (const auto& [item_id, def] : m_items.definitions())
		{
			for (const int effect_id : def.effect_ids)
			{
				const effect_definition* effect = m_items.effect_of(effect_id);
				if (effect == nullptr || static_cast<game::item_effect>(effect->kind) != game::item_effect::learn_recipe)
				{
					continue;
				}
				const recipe_definition* recipe = m_recipes.find(effect->recipe_id);
				if (recipe == nullptr || !is_private(*recipe))
				{
					// B.2: a note of a public recipe would teach what everyone knows; refused at boot.
					throw std::runtime_error(std::format("alchemy: item '{}' (id {}) teaches recipe {}, which is no "
					                                     "private recipe of the catalog",
					                                     def.item_name, item_id, effect->recipe_id));
				}
			}
		}
		std::size_t alchemy_recipes = 0;
		std::size_t starters = 0;
		std::set<std::int64_t> reagents;
		for (const recipe_definition& recipe : m_recipes.all())
		{
			if (recipe.station != game::station_type::alchemy)
			{
				continue;
			}
			++alchemy_recipes;
			starters += recipe.learn_mode == game::recipe_learn_mode::starter ? 1 : 0;
			for (const recipe_item& input : recipe.inputs)
			{
				reagents.insert(input.item_id);
			}
		}
		log::info("alchemy: {} recipe(s), {} starter(s), {} reagent(s)", alchemy_recipes, starters, reagents.size());
	}

	void world_runtime::load_character_recipes(client_session& session, const std::vector<std::int64_t>& recipe_ids)
	{
		session.known_recipe_ids.clear();
		for (const std::int64_t recipe_id : recipe_ids)
		{
			const recipe_definition* recipe = m_recipes.find(recipe_id);
			if (recipe == nullptr || !is_private(*recipe))
			{
				log::warning("alchemy: character {} knows recipe {}, which is no private recipe of the catalog - kept in "
				             "the table, not served",
				             session.character_id, recipe_id);
				continue;
			}
			session.known_recipe_ids.push_back(recipe_id);
		}
		std::ranges::sort(session.known_recipe_ids);
		const auto [first, last] = std::ranges::unique(session.known_recipe_ids);
		session.known_recipe_ids.erase(first, last);
	}

	bool world_runtime::knows_recipe(const client_session& session, std::int64_t recipe_id)
	{
		return std::ranges::binary_search(session.known_recipe_ids, recipe_id);
	}

	bool world_runtime::recipe_findable(const client_session& session, const recipe_definition& recipe)
	{
		// An unknown note-only recipe is invisible to experiment (F.5).
		return knows_recipe(session, recipe.id) || recipe.learn_mode == hb::shared::game::recipe_learn_mode::discover ||
		       recipe.learn_mode == hb::shared::game::recipe_learn_mode::starter;
	}

	bool world_runtime::profession_has_private_recipes(std::int64_t profession_id) const
	{
		return std::ranges::any_of(m_recipes.all(), [profession_id](const recipe_definition& recipe)
		                           { return recipe.profession_id == profession_id && is_private(recipe); });
	}

	void world_runtime::record_recipe(client_session& session, std::int64_t recipe_id, std::int64_t learned_at,
	                                  write_unit& unit)
	{
		const auto at = std::ranges::lower_bound(session.known_recipe_ids, recipe_id);
		if (at != session.known_recipe_ids.end() && *at == recipe_id)
		{
			return;
		}
		session.known_recipe_ids.insert(at, recipe_id);
		unit.ops.push_back(recipe_row_insert(session.character_id, recipe_id, learned_at));
	}

	std::size_t world_runtime::record_missing_starters(client_session& session, std::int64_t profession_id,
	                                                   write_unit& unit)
	{
		const std::int64_t learned_at = hb::shared::util::to_db(hb::shared::util::now_unix_seconds());
		std::size_t recorded = 0;
		for (const recipe_definition& recipe : m_recipes.all())
		{
			if (recipe.profession_id != profession_id ||
			    recipe.learn_mode != hb::shared::game::recipe_learn_mode::starter || knows_recipe(session, recipe.id))
			{
				continue;
			}
			record_recipe(session, recipe.id, learned_at, unit);
			++recorded;
		}
		return recorded;
	}

	void world_runtime::send_recipe_books_on_entry(client_session& session)
	{
		write_unit unit = atomic_unit(unit_recipe_starters);
		std::vector<std::int64_t> books;
		for (const hb::shared::net::profession_skill_entry& learned : session.professions)
		{
			if (profession_has_private_recipes(learned.profession_id))
			{
				static_cast<void>(record_missing_starters(session, learned.profession_id, unit)); // a starter added later
				books.push_back(learned.profession_id);
			}
		}
		if (!unit.ops.empty())
		{
			enqueue_player_unit(session.character_id, std::move(unit));
		}
		for (const std::int64_t profession_id : books)
		{
			send_known_recipes(session, profession_id, hb::shared::net::recipe_learned_how::sync, 0);
		}
	}

	hb::shared::net::known_recipes world_runtime::build_known_recipes(const client_session& session,
	                                                                  std::int64_t profession_id,
	                                                                  hb::shared::net::recipe_learned_how how,
	                                                                  std::int64_t learned_recipe_id) const
	{
		namespace net = hb::shared::net;
		net::known_recipes book;
		book.profession_id = static_cast<std::uint16_t>(profession_id);
		book.learned_how = how;
		book.learned_recipe_id = static_cast<std::uint32_t>(learned_recipe_id);
		std::set<std::uint32_t> reagents;
		const auto wire_line = [](const recipe_item& line)
		{
			return net::recipe_item_cache_row{.item_id = static_cast<std::uint32_t>(line.item_id),
			                                  .qty = static_cast<std::uint16_t>(line.qty)};
		};
		for (const recipe_definition& recipe : m_recipes.all()) // sorted by id
		{
			if (recipe.profession_id != profession_id)
			{
				continue;
			}
			for (const recipe_item& input : recipe.inputs)
			{
				reagents.insert(static_cast<std::uint32_t>(input.item_id));
			}
			const bool fits_the_wire =
				!recipe.inputs.empty() && recipe.inputs.size() <= net::brew_slot_count_max && recipe.outputs.size() == 1;
			if (!is_private(recipe) || !fits_the_wire)
			{
				continue;
			}
			if (!knows_recipe(session, recipe.id))
			{
				book.unknown_required_skills.push_back(static_cast<std::uint16_t>(recipe.required_skill));
				continue;
			}
			net::known_recipe_entry entry;
			entry.recipe_id = static_cast<std::uint32_t>(recipe.id);
			entry.required_skill = static_cast<std::uint16_t>(recipe.required_skill);
			entry.brew_ms = static_cast<std::uint16_t>(recipe.cook_ms);
			for (const recipe_item& input : recipe.inputs)
			{
				entry.inputs.push_back(wire_line(input));
			}
			entry.output = wire_line(recipe.outputs.front());
			book.known.push_back(std::move(entry));
		}
		std::ranges::sort(book.unknown_required_skills);
		book.reagent_item_ids.assign(reagents.begin(), reagents.end());
		return book;
	}

	void world_runtime::send_known_recipes(client_session& session, std::int64_t profession_id,
	                                       hb::shared::net::recipe_learned_how how, std::int64_t learned_recipe_id)
	{
		session.conn.queue_message(build_known_recipes(session, profession_id, how, learned_recipe_id).serialize());
	}

	// --- the bowl and the notes (bag uses) ---

	bool world_runtime::open_alchemy_bowl(client_session& session, const hb::shared::net::inventory_item& item,
	                                      const effect_definition& effect)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		if (static_cast<game::item_effect>(effect.kind) != game::item_effect::opens_alchemy)
		{
			return false;
		}
		// C.1: never consumed, no cooldown, no statistic; the server keeps no "dialog open" state.
		if (alchemy_bowl_of(session, item.id) == nullptr)
		{
			send_action_notice(session, net::notice_code::item_broken);
			return true;
		}
		if (learned_profession(session, game::profession_alchemy_id) == nullptr)
		{
			send_brew_notice(session, net::notice_code::placement_requires_profession);
			return true;
		}
		session.conn.queue_message(net::alchemy_open{.bowl_row_id = item.id}.serialize());
		return true;
	}

	bool world_runtime::read_recipe_note(client_session& session, const effect_definition& effect, write_unit& unit)
	{
		namespace net = hb::shared::net;
		// C.5: the profession, not the skill; a known recipe keeps the note.
		const recipe_definition* recipe = m_recipes.find(effect.recipe_id);
		if (recipe == nullptr || !is_private(*recipe))
		{
			log::warning("alchemy: '{}' read a note (effect {}) whose recipe {} is no private recipe (refused)",
			             session.name, effect.id, effect.recipe_id);
			send_action_notice(session, net::notice_code::cast_failed);
			return false;
		}
		if (learned_profession(session, recipe->profession_id) == nullptr)
		{
			send_action_notice(session, net::notice_code::placement_requires_profession,
			                   static_cast<std::uint32_t>(recipe->profession_id));
			return false;
		}
		if (knows_recipe(session, recipe->id))
		{
			send_action_notice(session, net::notice_code::recipe_already_known);
			return false;
		}
		// The row joins the caller's unit, which also spends the note: both land or neither.
		record_recipe(session, recipe->id, hb::shared::util::to_db(hb::shared::util::now_unix_seconds()), unit);
		send_known_recipes(session, recipe->profession_id, net::recipe_learned_how::note, recipe->id);
		return true;
	}

	const hb::shared::net::inventory_item* world_runtime::alchemy_bowl_of(client_session& session,
	                                                                     std::uint64_t row_id) const
	{
		const auto held = find_inventory_item(session, row_id);
		if (held == session.inventory.end() || held->location != location_inventory ||
		    (held->max_durability > 0 && held->current_durability == 0))
		{
			return nullptr;
		}
		const item_definition* def = m_items.definition_of(static_cast<int>(held->item_id));
		const effect_definition* effect =
			def != nullptr ? m_items.effect_fired_on(*def, hb::shared::game::effect_trigger::on_item_use) : nullptr;
		const bool opens = effect != nullptr && static_cast<hb::shared::game::item_effect>(effect->kind) ==
		                                            hb::shared::game::item_effect::opens_alchemy;
		return opens ? &*held : nullptr;
	}

	void world_runtime::send_brew_notice(client_session& session, hb::shared::net::notice_code code)
	{
		const bool names_profession = code == hb::shared::net::notice_code::placement_requires_profession;
		send_action_notice(session, code,
		                   names_profession ? static_cast<std::uint32_t>(hb::shared::game::profession_alchemy_id) : 0);
	}

	// --- the probe ---

	hb::shared::net::brew_probe_result world_runtime::answer_brew_probe(
		client_session& session, const hb::shared::net::brew_probe_request& request) const
	{
		namespace net = hb::shared::net;
		net::brew_probe_result result;
		result.seq = request.seq;
		std::vector<std::int64_t> types;
		for (const std::uint32_t item_id : request.item_ids)
		{
			if (bag_units_of(session, item_id) < 1)
			{
				return result; // only what the player holds is asked about
			}
			types.push_back(item_id);
		}
		const recipe_definition* recipe = m_recipes.alchemy_by_types(std::move(types));
		if (recipe == nullptr || !recipe_findable(session, *recipe))
		{
			return result;
		}
		if (knows_recipe(session, recipe->id))
		{
			result.answer = net::brew_probe_answer::known;
			result.recipe_id = static_cast<std::uint32_t>(recipe->id);
			return result;
		}
		result.answer = net::brew_probe_answer::maybe; // skill is not looked at (C.3)
		return result;
	}

	void world_runtime::handle_brew_probe(client_session& session, const hb::shared::net::brew_probe_request& request,
	                                      double now)
	{
		if (session.dead || alchemy_bowl_of(session, request.bowl_row_id) == nullptr ||
		    learned_profession(session, hb::shared::game::profession_alchemy_id) == nullptr)
		{
			return; // gates 1 and 2 drop a probe
		}
		const double interval = seconds_of_ms(hb::shared::game::brew_probe_interval_ms);
		if (session.brew_probe_answered_seconds.has_value() && now < *session.brew_probe_answered_seconds + interval)
		{
			session.brew_probe_waiting = request; // latest wins
			return;
		}
		session.brew_probe_waiting.reset();
		session.brew_probe_answered_seconds = now;
		session.conn.queue_message(answer_brew_probe(session, request).serialize());
	}

	void world_runtime::step_brew_probes(double now)
	{
		const double interval = seconds_of_ms(hb::shared::game::brew_probe_interval_ms);
		for (client_session& session : m_clients)
		{
			if (!session.brew_probe_waiting.has_value() ||
			    (session.brew_probe_answered_seconds.has_value() && now < *session.brew_probe_answered_seconds + interval))
			{
				continue;
			}
			const hb::shared::net::brew_probe_request waiting = *session.brew_probe_waiting;
			session.brew_probe_waiting.reset();
			if (!session.entered)
			{
				continue;
			}
			handle_brew_probe(session, waiting, now); // the gates again, at the answer
		}
	}

	// --- the brew job ---

	std::optional<hb::shared::net::notice_code> world_runtime::brew_refusal(client_session& session,
	                                                                       const recipe_definition& recipe)
	{
		using hb::shared::net::notice_code;
		const hb::shared::net::profession_skill_entry* learned = learned_profession(session, recipe.profession_id);
		if (learned == nullptr)
		{
			return notice_code::placement_requires_profession;
		}
		if (learned->skill < recipe.required_skill)
		{
			return notice_code::brew_beyond_skill; // names no recipe, known or not
		}
		const bool inputs_held = std::ranges::all_of(
			recipe.inputs, [this, &session](const recipe_item& input) { return usable_bag_units(session, input.item_id) >= input.qty; });
		if (!inputs_held)
		{
			return notice_code::cook_missing_ingredients;
		}
		if (!recipe_outputs_fit(session, recipe))
		{
			return notice_code::cook_bag_full;
		}
		return std::nullopt;
	}

	hb::shared::net::brew_progress world_runtime::brew_progress_of(const client_session& session,
	                                                               const recipe_definition& recipe,
	                                                               hb::shared::net::brew_state state)
	{
		hb::shared::net::brew_progress progress;
		progress.state = state;
		progress.recipe_id = knows_recipe(session, recipe.id) ? static_cast<std::uint32_t>(recipe.id) : 0;
		progress.remaining = session.brew.has_value() ? static_cast<std::uint16_t>(session.brew->remaining) : 0;
		progress.brew_ms = static_cast<std::uint16_t>(recipe.cook_ms);
		return progress;
	}

	void world_runtime::handle_brew_request(client_session& session, const hb::shared::net::brew_request& request,
	                                        double now)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		if (session.dead || request.count == 0 || alchemy_bowl_of(session, request.bowl_row_id) == nullptr)
		{
			return; // gate 1: forged or stale, dropped silently
		}
		if (session.brew.has_value())
		{
			log::debug("brew: '{}' asked for a second brew while one runs (dropped)", session.name);
			return;
		}
		if (learned_profession(session, game::profession_alchemy_id) == nullptr)
		{
			send_brew_notice(session, net::notice_code::placement_requires_profession);
			return;
		}
		// Held before the match (PM ruling): a mix of items the caller lacks learns nothing about recipes.
		std::map<std::int64_t, int> asked;
		std::vector<recipe_item> lines;
		for (const net::brew_slot& slot : request.slots)
		{
			asked[slot.item_id] += slot.qty;
			lines.push_back(recipe_item{.item_id = slot.item_id, .qty = slot.qty});
		}
		const bool slots_held = std::ranges::all_of(asked, [this, &session](const auto& line)
		                                            { return usable_bag_units(session, line.first) >= line.second; });
		if (!slots_held)
		{
			send_brew_notice(session, net::notice_code::cook_missing_ingredients);
			return;
		}
		const recipe_definition* recipe = m_recipes.alchemy_by_lines(std::move(lines));
		if (recipe == nullptr || !recipe_findable(session, *recipe))
		{
			send_brew_notice(session, net::notice_code::brew_no_reaction); // gate 3: nothing spent
			return;
		}
		if (const std::optional<net::notice_code> refusal = brew_refusal(session, *recipe))
		{
			send_brew_notice(session, *refusal);
			return;
		}
		// Accepted: a new action replaces the old (A.4).
		end_npc_interaction(session, true);
		interrupt_station_use(session);
		end_object_dialog(session, net::object_dialog_end_reason::superseded, true);
		interrupt_fishing(session);
		interrupt_gathering(session); // before the job exists, so the brew is not ended by it
		cancel_cast(session, std::nullopt, now);
		const bool known = knows_recipe(session, recipe->id);
		session.brew = client_session::brew_job{.bowl_row_id = request.bowl_row_id,
		                                        .recipe_id = recipe->id,
		                                        .remaining = known ? static_cast<int>(request.count) : 1, // F.8
		                                        .finishes_at_seconds = now + seconds_of_ms(recipe->cook_ms)};
		session.conn.queue_message(brew_progress_of(session, *recipe, net::brew_state::started).serialize());
	}

	void world_runtime::handle_brew_cancel(client_session& session, const hb::shared::net::brew_cancel_request&)
	{
		stop_brewing(session, hb::shared::net::brew_end_reason::none, std::nullopt);
	}

	void world_runtime::interrupt_brewing(client_session& session)
	{
		stop_brewing(session, hb::shared::net::brew_end_reason::interrupted,
		             hb::shared::net::notice_code::brew_interrupted);
	}

	void world_runtime::stop_brewing(client_session& session, hb::shared::net::brew_end_reason reason,
	                                 std::optional<hb::shared::net::notice_code> notice)
	{
		if (!session.brew.has_value())
		{
			return;
		}
		hb::shared::net::brew_progress progress;
		progress.state = hb::shared::net::brew_state::cancelled;
		if (const recipe_definition* recipe = m_recipes.find(session.brew->recipe_id))
		{
			progress = brew_progress_of(session, *recipe, hb::shared::net::brew_state::cancelled);
		}
		progress.reason = reason;
		session.brew.reset();
		if (notice.has_value())
		{
			send_brew_notice(session, *notice);
		}
		session.conn.queue_message(progress.serialize());
	}

	void world_runtime::step_brewing(double now)
	{
		for (client_session& session : m_clients)
		{
			if (!session.brew.has_value() || now < session.brew->finishes_at_seconds)
			{
				continue;
			}
			const recipe_definition* recipe = m_recipes.find(session.brew->recipe_id);
			if (!session.entered || session.dead || recipe == nullptr)
			{
				stop_brewing(session, hb::shared::net::brew_end_reason::interrupted, std::nullopt);
				continue;
			}
			if (!items_may_leave(session, "brew"))
			{
				continue; // HB-0845: the inputs wait until the unit that added to the bag has landed or been put back
			}
			complete_brew(session, *recipe, now);
		}
	}

	void world_runtime::complete_brew(client_session& session, const recipe_definition& recipe, double now)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		// Gates 1, 2 and 4-6 again: the bag may have changed under the brew.
		if (alchemy_bowl_of(session, session.brew->bowl_row_id) == nullptr)
		{
			stop_brewing(session, net::brew_end_reason::refused, std::nullopt);
			return;
		}
		if (const std::optional<net::notice_code> refusal = brew_refusal(session, recipe))
		{
			stop_brewing(session, net::brew_end_reason::refused, refusal);
			return;
		}
		const int skill = learned_profession(session, recipe.profession_id)->skill;
		const int chance = game::brew_success_chance_percent(skill, recipe.required_skill);
		const bool succeeded = m_roll.range(1, game::brew_chance_roll_max) <= chance;
		const bool discovered = succeeded && !knows_recipe(session, recipe.id);

		// Inputs go on success AND failure; the output and a discovery land in the same unit.
		write_unit unit = atomic_unit(unit_brew);
		const hb::shared::util::unix_seconds stamp = hb::shared::util::now_unix_seconds();
		const bag_mark before = mark_bag(session); // HB-0845: a refusal gives the inputs back and takes the output
		take_recipe_inputs(session, recipe, stamp, unit);
		if (succeeded)
		{
			grant_recipe_outputs(session, recipe, stamp, unit, item_origin_kind::alchemy);
		}
		if (discovered)
		{
			record_recipe(session, recipe.id, hb::shared::util::to_db(stamp), unit);
		}
		m_statistics.add(session.character_id, succeeded ? statistic::crafts_succeeded : statistic::crafts_failed);
		undo_bag_on_refusal(unit, session, before);
		if (discovered)
		{
			// HB-0845: a refused brew forgets the recipe it discovered
			undo_learning_on_refusal(unit, session.character_id, learned_undo{.recipes = {recipe.id}});
		}
		enqueue_player_unit(session.character_id, std::move(unit));

		client_session::brew_job& job = *session.brew;
		--job.remaining;
		net::brew_progress progress = brew_progress_of(session, recipe, succeeded ? net::brew_state::brewed
		                                                                          : net::brew_state::ruined);
		if (succeeded)
		{
			progress.output_item_id = static_cast<std::uint32_t>(recipe.outputs.front().item_id);
			progress.output_qty = static_cast<std::uint16_t>(recipe.outputs.front().qty);
		}
		session.conn.queue_message(progress.serialize()); // ahead of the inventory_update it causes
		if (discovered)
		{
			send_known_recipes(session, recipe.profession_id, net::recipe_learned_how::discovered, recipe.id);
		}
		send_inventory_snapshot(session);
		// A.3: the gain (and its profession_skills) follows the brew's own messages, success or ruin.
		static_cast<void>(raise_profession(
			session, recipe.profession_id,
			game::profession_gain_hundredths(skill, recipe.required_skill) *
				static_cast<std::uint32_t>(recipe.skill_gain_percent) /
				static_cast<std::uint32_t>(game::recipe_skill_gain_percent_max)));
		if (job.remaining <= 0)
		{
			session.conn.queue_message(brew_progress_of(session, recipe, net::brew_state::finished).serialize());
			session.brew.reset();
			return;
		}
		// The next brew of the batch, gated like the first; a refusal ends the batch with its notice.
		if (const std::optional<net::notice_code> refusal = brew_refusal(session, recipe))
		{
			stop_brewing(session, net::brew_end_reason::refused, refusal);
			return;
		}
		job.finishes_at_seconds = now + seconds_of_ms(recipe.cook_ms);
		session.conn.queue_message(brew_progress_of(session, recipe, net::brew_state::started).serialize());
	}

} // namespace hb::server
