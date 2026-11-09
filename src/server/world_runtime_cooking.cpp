#include "world_runtime.h"

#include "persistence_player.h"

#include "shared/game/gameobject.h"
#include "shared/game/profession.h"
#include "shared/util/log.h"
#include "shared/util/unix_time.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

// The world runtime's cooking at stations (HB-0661): a station's window opens for those who learned Cooking, a cook
// request runs one craft per recipe wait, and the inputs are consumed (and the output granted on a roll that follows
// the mining harvest curve) only when a wait completes - a cancel or an interrupt consumes nothing. Members declared in
// world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;

	void world_runtime::load_recipe_catalog(hb::shared::db::database& world)
	{
		m_recipes.load(world);
		const std::size_t dropped = m_recipes.drop_unresolved(
			[this](std::int64_t profession_id)
			{
				const profession_definition* profession = profession_of(profession_id);
				return profession != nullptr ? profession->skill_max : 0;
			},
			[this](std::int64_t item_id) { return m_items.definition_of(static_cast<int>(item_id)) != nullptr; });
		if (dropped != 0)
		{
			log::warning("recipes: {} recipe(s) left out for naming a profession, skill or item the world lacks", dropped);
		}
		check_alchemy_catalog(); // HB-0834
	}

	std::int64_t world_runtime::station_profession_of(hb::shared::game::station_type station)
	{
		switch (station)
		{
		case hb::shared::game::station_type::cooking:
			return hb::shared::game::profession_cooking_id;
		case hb::shared::game::station_type::alchemy:
			return hb::shared::game::profession_alchemy_id;
		}
		return 0;
	}

	bool world_runtime::station_open_allowed(client_session& session, const gameobject_definition& station)
	{
		if (!station.station.has_value())
		{
			return true;
		}
		const std::int64_t profession_id = station_profession_of(*station.station);
		if (profession_id == 0 || learned_profession(session, profession_id) == nullptr)
		{
			send_action_notice(session, hb::shared::net::notice_code::profession_not_learned);
			return false;
		}
		return true;
	}

	int world_runtime::bag_units_of(const client_session& session, std::int64_t item_id)
	{
		int held = 0;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location == location_inventory && static_cast<std::int64_t>(item.item_id) == item_id)
			{
				held += static_cast<int>(item.quantity);
			}
		}
		return held;
	}

	int world_runtime::usable_bag_units(const client_session& session, std::int64_t item_id) const
	{
		int held = 0;
		int stacked = 0;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			// HB-0885: a whole copy the verdict holds is no ingredient
			if (item.location != location_inventory || static_cast<std::int64_t>(item.item_id) != item_id ||
			    item_frozen(uiid_of(item)))
			{
				continue;
			}
			int& counted = session.item_affixes.contains(item.id) ? held : stacked;
			counted += static_cast<int>(item.quantity);
		}
		// HB-0887: never more of a stack than the ledger holds
		return held + static_cast<int>(ledger_spendable(session, static_cast<int>(item_id), stacked));
	}

	bool world_runtime::recipe_outputs_fit(const client_session& session, const recipe_definition& recipe) const
	{
		int new_slots = 0;
		std::vector<unique_incoming> incoming; // HB-0843: every output, against each owned group at once
		for (const recipe_item& output : recipe.outputs)
		{
			const item_definition* def = m_items.definition_of(static_cast<int>(output.item_id));
			if (def == nullptr)
			{
				return false;
			}
			const bag_intake intake = bag_intake_of(session, *def, output.qty);
			if (intake.accepted < output.qty)
			{
				return false;
			}
			new_slots += intake.slots;
			incoming.push_back({.def = def, .copies = output.qty});
		}
		// an output past an owned uniqueness group does not fit either
		return !owned_limit_breach_of(session, incoming).has_value() &&
		       new_slots <= std::max(0, m_ground.inventory_max - bag_slots_used(session));
	}

	std::optional<hb::shared::net::notice_code> world_runtime::cook_refusal(const client_session& session,
	                                                                       const recipe_definition& recipe) const
	{
		using hb::shared::net::notice_code;
		const auto learned = std::ranges::find(session.professions, recipe.profession_id,
		                                       [](const hb::shared::net::profession_skill_entry& entry)
		                                       { return std::int64_t{entry.profession_id}; });
		if (learned == session.professions.end())
		{
			return notice_code::profession_not_learned;
		}
		if (learned->skill < recipe.required_skill)
		{
			return notice_code::profession_skill_too_low;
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

	void world_runtime::take_recipe_inputs(client_session& session, const recipe_definition& recipe,
	                                       hb::shared::util::unix_seconds stamp, write_unit& unit)
	{
		for (const recipe_item& input : recipe.inputs)
		{
			int left = input.qty;
			while (left > 0)
			{
				// HB-0885: a frozen whole ingredient is never spent (bag_units_of never counted it)
				const auto stack = std::ranges::find_if(
					session.inventory,
					[this, &input](const hb::shared::net::inventory_item& item)
					{
						return item.location == location_inventory &&
						       static_cast<std::int64_t>(item.item_id) == input.item_id &&
						       !item_frozen(uiid_of(item));
					});
				if (stack == session.inventory.end())
				{
					break; // the caller counted the units: unreachable
				}
				const int taken = std::min(left, static_cast<int>(stack->quantity));
				const bool used_up = taken >= static_cast<int>(stack->quantity);
				const item_uiid uiid = uiid_of(*stack);
				const bool affixed = session.item_affixes.contains(stack->id);
				keep_or_remove_owned_stack(session, stack, static_cast<int>(stack->quantity) - taken, stamp, unit);
				if (!affixed)
				{
					ledger_burn(unit, bag_of(session.character_id), static_cast<int>(input.item_id), taken,
					            ledger_sink::recipe_input); // HB-0887
				}
				const item_definition* def = m_items.definition_of(static_cast<int>(input.item_id));
				if (used_up && def != nullptr)
				{
					// HB-0885: a whole ingredient is gone for good
					queue_whole_item_destroyed(unit, uiid, *def, affixed, item_holder::player_items);
				}
				left -= taken;
			}
		}
	}

	void world_runtime::grant_recipe_outputs(client_session& session, const recipe_definition& recipe,
	                                         hb::shared::util::unix_seconds stamp, write_unit& unit, item_origin_kind kind)
	{
		item_identity identity;
		identity.creation = {.kind = kind, .ref = recipe.id, .maker = session.character_id};
		for (const recipe_item& output : recipe.outputs)
		{
			const item_definition* def = m_items.definition_of(static_cast<int>(output.item_id));
			if (def != nullptr)
			{
				const int made = grant_item(session, *def, output.qty, def->max_durability, m_item_ids, stamp, unit,
				                            item_origin::granted, false, 0, std::nullopt, identity);
				m_statistics.add(session.character_id, statistic_table::crafted, output.item_id,
				                 static_cast<std::uint64_t>(std::max(0, made))); // HB-0794
				ledger_mint(unit, bag_of(session.character_id), def->id, made,
				            kind == item_origin_kind::alchemy ? ledger_source::alchemy : ledger_source::cooking); // HB-0887
			}
		}
	}

	void world_runtime::handle_cook_request(client_session& session, const hb::shared::net::cook_request& request,
	                                        double now)
	{
		namespace net = hb::shared::net;
		if (session.dead)
		{
			return;
		}
		// The station window must be open on this very object (opening ran the range, learned and use gates).
		const map_object_instance* object = session.station_locked && session.dialog_object_id == request.object_id
		                                        ? m_maps.object_on(session.map_id, request.object_id)
		                                        : nullptr;
		const gameobject_definition* station = object != nullptr ? m_maps.gameobject_of(object->gameobject_id) : nullptr;
		const recipe_definition* recipe = m_recipes.find(request.recipe_id);
		if (station == nullptr || !station->station.has_value() || recipe == nullptr ||
		    recipe->station != *station->station)
		{
			log::debug("cook: '{}' named recipe {} at object {}, which is no open station for it (dropped)", session.name,
			           request.recipe_id, request.object_id);
			return;
		}
		if (session.cook.has_value())
		{
			log::debug("cook: '{}' asked for a second batch while one runs (dropped)", session.name);
			return;
		}
		const auto answer_cancelled = [this, &session, recipe](std::optional<net::notice_code> notice)
		{
			if (notice.has_value())
			{
				send_action_notice(session, *notice);
			}
			net::cook_progress progress;
			progress.state = net::cook_state::cancelled;
			progress.recipe_id = static_cast<std::uint32_t>(recipe->id);
			progress.cook_ms = static_cast<std::uint16_t>(recipe->cook_ms);
			session.conn.queue_message(progress.serialize());
		};
		if (const std::optional<net::notice_code> refusal = cook_refusal(session, *recipe))
		{
			answer_cancelled(refusal); // the notice says why; cancelled lets the window reset its bar
			return;
		}
		session.cook = client_session::cook_job{
			.recipe_id = recipe->id,
			.remaining = static_cast<int>(request.count),
			.cook_ms = recipe->cook_ms,
			.finishes_at_seconds = now + static_cast<double>(recipe->cook_ms) / units::milliseconds_per_second};
		net::cook_progress progress;
		progress.state = net::cook_state::started;
		progress.recipe_id = static_cast<std::uint32_t>(recipe->id);
		progress.remaining = request.count;
		progress.cook_ms = static_cast<std::uint16_t>(recipe->cook_ms);
		session.conn.queue_message(progress.serialize());
	}

	void world_runtime::handle_cook_cancel(client_session& session, const hb::shared::net::cook_cancel_request& request)
	{
		if (!session.station_locked || session.dialog_object_id != request.object_id)
		{
			return;
		}
		// Cancel stops the craft in hand and frees the player: the window closes, as a hit closes it.
		stop_cooking(session, hb::shared::net::cook_state::cancelled, std::nullopt);
		end_object_dialog(session, hb::shared::net::object_dialog_end_reason::closed, true);
	}

	void world_runtime::stop_cooking(client_session& session, hb::shared::net::cook_state state,
	                                 std::optional<hb::shared::net::notice_code> notice)
	{
		if (!session.cook.has_value())
		{
			return;
		}
		hb::shared::net::cook_progress progress;
		progress.state = state;
		progress.recipe_id = static_cast<std::uint32_t>(session.cook->recipe_id);
		progress.cook_ms = static_cast<std::uint16_t>(session.cook->cook_ms);
		session.cook.reset();
		if (notice.has_value())
		{
			send_action_notice(session, *notice);
		}
		session.conn.queue_message(progress.serialize());
	}

	void world_runtime::interrupt_station_use(client_session& session)
	{
		if (!session.station_locked)
		{
			return;
		}
		stop_cooking(session, hb::shared::net::cook_state::cancelled, hb::shared::net::notice_code::cook_interrupted);
		end_object_dialog(session, hb::shared::net::object_dialog_end_reason::player_state, true);
	}

	void world_runtime::step_cooking(double now)
	{
		for (client_session& session : m_clients)
		{
			if (!session.entered || !session.cook.has_value() || now < session.cook->finishes_at_seconds)
			{
				continue;
			}
			const recipe_definition* recipe = m_recipes.find(session.cook->recipe_id);
			if (recipe == nullptr || session.dead || !session.station_locked)
			{
				stop_cooking(session, hb::shared::net::cook_state::cancelled, std::nullopt);
				continue;
			}
			if (!items_may_leave(session, "cook"))
			{
				continue; // HB-0845: the inputs wait until the unit that added to the bag has landed or been put back
			}
			complete_cook_craft(session, *recipe, now);
		}
	}

	void world_runtime::complete_cook_craft(client_session& session, const recipe_definition& recipe, double now)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		// Every gate again at the end of the wait: the bag may have changed under the craft.
		if (const std::optional<net::notice_code> refusal = cook_refusal(session, recipe))
		{
			stop_cooking(session, net::cook_state::cancelled, refusal);
			return;
		}
		net::profession_skill_entry* learned = learned_profession(session, recipe.profession_id);
		const int skill = learned->skill;
		// Success on the mining harvest curve: 10% at the recipe's skill, 100% fifty above it.
		const int chance = game::profession_harvest_chance_percent(skill, recipe.required_skill);
		const bool succeeded = m_roll.range(1, game::profession_harvest_chance_full) <= chance;

		// The inputs go and the output lands as one unit; a failed craft loses the inputs and grants nothing.
		write_unit unit = atomic_unit(unit_cook);
		const hb::shared::util::unix_seconds stamp = hb::shared::util::now_unix_seconds();
		const bag_mark before = mark_bag(session); // HB-0845: a refusal gives the inputs back and takes the output
		take_recipe_inputs(session, recipe, stamp, unit);
		if (succeeded)
		{
			grant_recipe_outputs(session, recipe, stamp, unit, item_origin_kind::cooking);
		}
		m_statistics.add(session.character_id, succeeded ? statistic::crafts_succeeded : statistic::crafts_failed);
		undo_bag_on_refusal(unit, session, before);
		enqueue_player_unit(session.character_id, std::move(unit));

		// The skill, by the gap, scaled by the recipe's share (one profession_skills per pass, however many gains).
		static_cast<void>(raise_profession(
			session, recipe.profession_id,
			game::profession_gain_hundredths(skill, recipe.required_skill) * static_cast<std::uint32_t>(recipe.skill_gain_percent) /
				static_cast<std::uint32_t>(game::recipe_skill_gain_percent_max)));

		client_session::cook_job& job = *session.cook;
		--job.remaining;
		net::cook_progress progress;
		progress.state = succeeded ? net::cook_state::succeeded : net::cook_state::failed;
		progress.recipe_id = static_cast<std::uint32_t>(recipe.id);
		progress.remaining = static_cast<std::uint16_t>(job.remaining);
		progress.cook_ms = static_cast<std::uint16_t>(recipe.cook_ms);
		session.conn.queue_message(progress.serialize()); // ahead of the inventory_update it causes
		send_inventory_snapshot(session);
		if (job.remaining <= 0)
		{
			progress.state = net::cook_state::finished;
			session.cook.reset();
			session.conn.queue_message(progress.serialize());
			return;
		}
		// The next craft of the batch, gated like the first; a refusal ends the batch with its notice.
		if (const std::optional<net::notice_code> refusal = cook_refusal(session, recipe))
		{
			stop_cooking(session, net::cook_state::cancelled, refusal);
			return;
		}
		job.finishes_at_seconds = now + static_cast<double>(job.cook_ms) / units::milliseconds_per_second;
		progress.state = net::cook_state::started;
		session.conn.queue_message(progress.serialize());
	}

} // namespace hb::server
