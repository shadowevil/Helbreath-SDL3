#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "content_cache.h"
#include "dialogs.h"
#include "item_text.h"
#include "lang.h"

#include "shared/game/gameobject.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

// The in-game screen's crafting stations (HB-0661) and the clocks of placed objects (HB-0660): the cooking window,
// the craft in hand, and the despawn countdown. Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;
	namespace net = hb::shared::net;

	namespace
	{
		// the last seconds of a placed object's life (the server cuts a replaced or despawned object to this)
		constexpr double placed_object_tail_seconds = 5.0;
		constexpr double milliseconds_per_second = 1000.0;
	} // namespace

	void in_game_screen::open_cooking_station(std::uint32_t object_id)
	{
		const auto found = m_map_objects.find(object_id);
		const net::gameobject_interaction_cache_row* row =
			found != m_map_objects.end() ? m_context.content.gameobject_interaction_of(found->second.gameobject_id)
			                             : nullptr;
		if (row == nullptr)
		{
			hb::log::warning("cooking station: object {} has no station row", object_id);
			send_object_dialog_close_request();
			return;
		}
		const content_cache& content = m_context.content;
		const std::uint8_t station_type = row->action_kind;
		const std::uint16_t profession_id = content.station_profession(station_type);
		hold_cooking_loop(false); // a reopened station never leaves the loop playing
		m_cooking = cooking_station_view{};
		m_cooking.skill_name = content.profession_name(profession_id);
		for (const net::recipe_cache_row& recipe : content.recipes())
		{
			if (recipe.station_type != station_type || recipe.outputs.empty())
			{
				continue;
			}
			cooking_recipe_row entry;
			entry.recipe_id = recipe.id;
			entry.required_skill = recipe.required_skill;
			entry.cook_ms = recipe.cook_ms;
			entry.output = make_catalog_item(recipe.outputs.front().item_id, recipe.outputs.front().qty);
			entry.name = item_text::display_name(content, entry.output.name);
			// the burn notice names the INPUT's food kind: the first input whose material has a name
			for (const net::recipe_item_cache_row& input : recipe.inputs)
			{
				const net::item_cache_row* source = content.item_of(static_cast<std::uint16_t>(input.item_id));
				if (source == nullptr)
				{
					continue;
				}
				entry.food_kind = item_text::material_name(source->material_type);
				if (!entry.food_kind.empty())
				{
					break;
				}
			}
			for (const net::recipe_item_cache_row& input : recipe.inputs)
			{
				cooking_ingredient ingredient;
				ingredient.item = make_catalog_item(input.item_id, 1);
				ingredient.name = item_text::display_name(content, ingredient.item.name);
				ingredient.need = input.qty;
				entry.inputs.push_back(std::move(ingredient));
			}
			m_cooking.recipes.push_back(std::move(entry));
		}
		std::ranges::stable_sort(m_cooking.recipes, [](const cooking_recipe_row& a, const cooking_recipe_row& b)
		                         { return a.required_skill < b.required_skill; });
		m_cooking_profession_id = profession_id;
		cancel_placing_object(false);
		m_item_use_state = item_use_state::using_station;
		refresh_cooking_view(0.0);
		m_dialogs.open(dialog_id::cooking_station); // replaces an open instance in place
		hb::log::info("object window: cooking station opened at object {}", object_id);
	}

	std::unique_ptr<dialog> in_game_screen::make_cooking_dialog()
	{
		cooking_dialog_actions actions;
		actions.cook = [this](std::uint32_t recipe_id, int count) { send_cook_request(recipe_id, count); };
		actions.cancel_cook = [this]() { send_cook_cancel_request(); };
		actions.close = [this]() { send_object_dialog_close_request(); };
		actions.despawn = [this]() { send_despawn_placed_object_request(); };
		return std::make_unique<cooking_dialog>(std::string(lang::get("cooking.title")), m_context.dialog_font_regular,
		                                        m_cooking, std::move(actions));
	}

	void in_game_screen::close_object_window_dialogs()
	{
		m_dialogs.close_by_id(dialog_id::mailbox);
		m_dialogs.close_by_id(dialog_id::cooking_station);
		if (m_item_use_state == item_use_state::using_station)
		{
			m_item_use_state = item_use_state::none; // the movement lock goes with the window
		}
		hold_cooking_loop(false);
	}

	void in_game_screen::refresh_cooking_view(double step_seconds)
	{
		if (m_item_use_state != item_use_state::using_station)
		{
			return;
		}
		if (!m_dialogs.is_open(dialog_id::cooking_station) && m_object_window_id == 0)
		{
			m_item_use_state = item_use_state::none; // the window is gone: nothing pins the player
			return;
		}
		for (const cooking_recipe_row& recipe : m_cooking.recipes)
		{
			for (const cooking_ingredient& input : recipe.inputs)
			{
				const auto key = static_cast<std::uint32_t>(input.item.item_id);
				m_cooking.held[key] = bag_quantity_of(key);
			}
		}
		const net::profession_skill_entry* skill = profession_entry(m_cooking_profession_id);
		m_cooking.skill = skill != nullptr ? skill->skill : 0;
		if (m_cooking.cooking)
		{
			m_cooking.craft_elapsed_seconds =
				std::min(m_cooking.craft_elapsed_seconds + step_seconds, m_cooking.craft_seconds);
		}
		const auto object = m_map_objects.find(m_object_window_id);
		const bool placed = object != m_map_objects.end() && object->second.placed;
		m_cooking.owner = placed && object->second.placed_yours;
		m_cooking.tail_seconds = placed ? object->second.placed_remaining_seconds : 0.0;
		m_cooking.in_tail = placed && m_cooking.tail_seconds <= placed_object_tail_seconds;
	}

	void in_game_screen::send_cook_request(std::uint32_t recipe_id, int count)
	{
		if (!m_networked || m_object_window_id == 0)
		{
			return;
		}
		net::cook_request request;
		request.object_id = m_object_window_id;
		request.recipe_id = recipe_id;
		request.count = static_cast<std::uint16_t>(std::clamp(count, 1, static_cast<int>(net::cook_count_max)));
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_cook_cancel_request()
	{
		if (!m_networked || m_object_window_id == 0)
		{
			return;
		}
		net::cook_cancel_request request;
		request.object_id = m_object_window_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_despawn_placed_object_request()
	{
		if (!m_networked || m_object_window_id == 0)
		{
			return;
		}
		net::despawn_placed_object_request request;
		request.object_id = m_object_window_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::handle_cook_progress(const net::message& incoming)
	{
		const auto progress = net::cook_progress::deserialize(incoming);
		if (!progress.has_value())
		{
			return;
		}
		const auto recipe = std::ranges::find_if(m_cooking.recipes, [&](const cooking_recipe_row& row)
		                                         { return row.recipe_id == progress->recipe_id; });
		const std::string name = recipe != m_cooking.recipes.end() ? recipe->name : std::to_string(progress->recipe_id);
		switch (progress->state)
		{
		case net::cook_state::started:
			hold_cooking_loop(true);
			m_cooking.crafts_left = progress->remaining;
			m_cooking.craft_seconds = progress->cook_ms / milliseconds_per_second;
			m_cooking.craft_elapsed_seconds = 0.0;
			break;
		case net::cook_state::succeeded:
		case net::cook_state::failed:
		{
			const bool succeeded = progress->state == net::cook_state::succeeded;
			// a burn names the input's food kind (Meat, Fish, Bread); the recipe's output name when it has none
			const bool kind_known = recipe != m_cooking.recipes.end() && !recipe->food_kind.empty();
			m_status_feed.push(succeeded ? status_kind::progress : status_kind::warning,
			                   succeeded ? "feed.cook_succeeded" : "feed.cook_failed",
			                   {succeeded || !kind_known ? name : recipe->food_kind});
			play_profession_result(succeeded); // user rule, 2026-10-22: 1999 Game.cpp 26607-26637
			// the next craft of the batch starts at once; the bar restarts
			m_cooking.crafts_left = progress->remaining;
			m_cooking.craft_elapsed_seconds = 0.0;
			break;
		}
		case net::cook_state::finished:
		case net::cook_state::cancelled:
		default:
			hold_cooking_loop(false);
			m_cooking.crafts_left = 0;
			m_cooking.craft_elapsed_seconds = 0.0;
			break;
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "cook_progress", [&](journal_fields& fields)
		{
			fields.add("state", static_cast<int>(progress->state))
				.add("recipe", progress->recipe_id)
				.add("remaining", progress->remaining);
		});
#endif
	}

	void in_game_screen::handle_placed_object_lifetimes(const net::message& incoming)
	{
		const auto lifetimes = net::placed_object_lifetimes::deserialize(incoming);
		if (!lifetimes.has_value())
		{
			return;
		}
		for (const net::placed_object_lifetime_entry& entry : lifetimes->entries)
		{
			const auto found = m_map_objects.find(entry.object_id);
			if (found == m_map_objects.end())
			{
				continue; // the object left view first
			}
			if (std::ranges::find(m_placed_object_ids, entry.object_id) == m_placed_object_ids.end())
			{
				m_placed_object_ids.push_back(entry.object_id);
			}
			found->second.placed = true;
			found->second.placed_yours = (entry.flags & net::placed_object_flag_yours) != 0;
			found->second.placed_remaining_seconds = entry.remaining_ms / milliseconds_per_second;
		}
	}

	void in_game_screen::tick_placed_objects(double step_seconds)
	{
		// only the placed objects tick; an id whose object left view, or was re-streamed unplaced, drops out
		std::erase_if(m_placed_object_ids, [&](std::uint32_t object_id)
		{
			const auto found = m_map_objects.find(object_id);
			if (found == m_map_objects.end() || !found->second.placed)
			{
				return true;
			}
			found->second.placed_remaining_seconds = std::max(0.0, found->second.placed_remaining_seconds - step_seconds);
			return false;
		});
	}
} // namespace hb::client
