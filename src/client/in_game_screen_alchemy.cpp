#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "content_cache.h"
#include "dialogs.h"
#include "item_text.h"
#include "lang.h"
#include "sound_bindings.h"

#include "shared/game/profession.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

// The in-game screen's alchemy (HB-0834): the private recipe book from known_recipes, the cauldron window the bowl
// opens, the debounced hint probe and the brew in hand. Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;
	namespace net = hb::shared::net;

	namespace
	{
		constexpr double milliseconds_per_second = 1000.0;
		constexpr auto alchemy_profession = static_cast<std::uint16_t>(game::profession_alchemy_id);
	} // namespace

	void in_game_screen::handle_alchemy_open(const net::message& incoming)
	{
		const auto open = net::alchemy_open::deserialize(incoming);
		if (!open.has_value())
		{
			return;
		}
		m_alchemy_bowl_row_id = open->bowl_row_id;
		m_alchemy.bowl_row_id = open->bowl_row_id;
		m_alchemy.probe = net::brew_probe_answer::nothing;
		m_alchemy.probe_recipe_id = 0;
		m_alchemy_probe_wait = -1.0;
		++m_alchemy_probe_seq; // an answer still in flight from the last window is not for this one
		refresh_alchemy_view(0.0);
		m_dialogs.open(dialog_id::alchemy); // replaces an open instance in place
		// the reagents come from the bag, so the cauldron opens beside it, never over its slots
		dialog* cauldron = m_dialogs.find(dialog_id::alchemy);
		const dialog* bag = m_dialogs.find(dialog_id::inventory);
		if (cauldron != nullptr && bag != nullptr)
		{
			cauldron->place_clear_of(bag->drawn_bounds(m_context), m_context);
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "alchemy_open",
		               [&](journal_fields& fields) { fields.add("bowl", open->bowl_row_id); });
#endif
	}

	void in_game_screen::handle_known_recipes(const net::message& incoming)
	{
		auto book = net::known_recipes::deserialize(incoming);
		if (!book.has_value() || book->profession_id != alchemy_profession)
		{
			return; // alchemy is the only private book today
		}
		m_alchemy_book = std::move(book->known);
		m_alchemy.unknown_skills = std::move(book->unknown_required_skills);
		m_alchemy.reagent_item_ids = std::move(book->reagent_item_ids);
		std::ranges::sort(m_alchemy.reagent_item_ids);
		rebuild_alchemy_book();
		sync_known_recipe_ids();
		const auto learned = std::ranges::find_if(m_alchemy_book, [&](const net::known_recipe_entry& entry)
		                                          { return entry.recipe_id == book->learned_recipe_id; });
		const std::string name = learned != m_alchemy_book.end()
		                             ? item_text::display_name(m_context.content,
		                                                       make_catalog_item(learned->output.item_id, 1).name)
		                             : std::to_string(book->learned_recipe_id);
		if (book->learned_how == net::recipe_learned_how::discovered)
		{
			m_status_feed.push(status_kind::progress, "feed.recipe_discovered", {name});
		}
		else if (book->learned_how == net::recipe_learned_how::note)
		{
			m_status_feed.push(status_kind::progress, "feed.recipe_learned", {name});
			play_profession_result(true);
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "known_recipes", [&](journal_fields& fields)
		{
			fields.add("how", static_cast<int>(book->learned_how))
				.add("learned", book->learned_recipe_id)
				.add("known", m_alchemy_book.size())
				.add("unknown", m_alchemy.unknown_skills.size())
				.add("reagents", m_alchemy.reagent_item_ids.size());
		});
#endif
	}

	void in_game_screen::rebuild_alchemy_book()
	{
		const content_cache& content = m_context.content;
		m_alchemy.known.clear();
		for (const net::known_recipe_entry& entry : m_alchemy_book)
		{
			alchemy_recipe_row row;
			row.recipe_id = entry.recipe_id;
			row.required_skill = entry.required_skill;
			row.output = make_catalog_item(entry.output.item_id, entry.output.qty);
			row.name = item_text::display_name(content, row.output.name);
			for (const net::recipe_item_cache_row& input : entry.inputs)
			{
				alchemy_ingredient ingredient;
				ingredient.item = make_catalog_item(input.item_id, 1);
				ingredient.name = item_text::display_name(content, ingredient.item.name);
				ingredient.need = input.qty;
				row.inputs.push_back(std::move(ingredient));
			}
			m_alchemy.known.push_back(std::move(row));
		}
		std::ranges::stable_sort(m_alchemy.known, [](const alchemy_recipe_row& a, const alchemy_recipe_row& b)
		                         { return a.required_skill < b.required_skill; });
		++m_alchemy.book_revision;
	}

	void in_game_screen::sync_known_recipe_ids()
	{
		std::vector<std::uint32_t> ids;
		if (profession_learned(alchemy_profession))
		{
			for (const net::known_recipe_entry& entry : m_alchemy_book)
			{
				ids.push_back(entry.recipe_id);
			}
			std::ranges::sort(ids);
		}
		m_context.known_recipe_ids = std::move(ids);
	}

	std::unique_ptr<dialog> in_game_screen::make_alchemy_dialog()
	{
		alchemy_dialog_actions actions;
		actions.probe = [this](std::span<const std::uint32_t> item_ids) { queue_brew_probe(item_ids); };
		actions.brew = [this](int count, std::span<const net::brew_slot> slots) { send_brew_request(count, slots); };
		actions.close = [this]() { close_alchemy_window(); };
		actions.recipe_unmet = [this]() { m_status_feed.push(status_kind::warning, "feed.recipe_requirements_unmet"); };
		actions.make_item = [this](std::uint32_t item_id) { return make_catalog_item(item_id, 1); };
		return std::make_unique<alchemy_dialog>(std::string(lang::get("alchemy.title")), m_context.dialog_font_regular,
		                                        m_alchemy, std::move(actions));
	}

	void in_game_screen::close_alchemy_window()
	{
		if ((m_alchemy.brewing || m_alchemy_brew_pending) && m_networked)
		{
			m_connection.queue(net::brew_cancel_request{}.serialize()); // closing during a brew, or before it starts, stops it
		}
		m_alchemy_brew_pending = false;
		m_alchemy_bowl_row_id = 0;
		m_alchemy.bowl_row_id = 0;
		m_alchemy_probe_wait = -1.0;
		++m_alchemy_probe_seq; // a late answer must not land in the next window
	}

	void in_game_screen::refresh_alchemy_view(double step_seconds)
	{
		if (m_alchemy_bowl_row_id == 0)
		{
			return;
		}
		if (!m_dialogs.is_open(dialog_id::alchemy) && step_seconds > 0.0)
		{
			close_alchemy_window(); // closed some other way than its own dismiss
			return;
		}
		if (find_owned_item_by_row_id(m_alchemy_bowl_row_id) == nullptr)
		{
			// the bowl left the bag (dropped, sold, traded): the window goes with it (contract C.1)
			close_alchemy_window();
			m_dialogs.close_by_id(dialog_id::alchemy);
			return;
		}
		// the book's names and icons read the content cache: rebuild when it changes
		const std::uint64_t book_sources = m_context.content.generation_of(
			{net::cache_resource::items, net::cache_resource::loc_item, net::cache_resource::loc_effect});
		if (book_sources != m_alchemy_cache_generation)
		{
			m_alchemy_cache_generation = book_sources;
			rebuild_alchemy_book();
		}
		// the cauldron sees only the reagent UNITS no other window holds (a letter's attachment, the repair slot):
		// they neither fill a point nor count toward a brew, and the window holds the units its points name
		const bag_reservations& holds = m_dialogs.broker().reservations();
		for (const std::uint32_t item_id : m_alchemy.reagent_item_ids)
		{
			m_alchemy.held[item_id] = 0;
		}
		m_alchemy.reagent_stacks.clear();
		for (const panel_item& item : m_owned_items)
		{
			const auto item_id = static_cast<std::uint32_t>(item.item_id);
			const int free_to_me = holds.free_units_for(item.row_id, item.quantity, dialog_id::alchemy);
			if (free_to_me > 0 && std::ranges::binary_search(m_alchemy.reagent_item_ids, item_id))
			{
				m_alchemy.held[item_id] += free_to_me;
				m_alchemy.reagent_stacks.push_back(alchemy_view::bag_stack{item.row_id, item_id, free_to_me});
			}
		}
		const net::profession_skill_entry* skill = profession_entry(alchemy_profession);
		m_alchemy.skill = skill != nullptr ? skill->skill : 0;
		if (m_alchemy.brewing)
		{
			m_alchemy.brew_elapsed_seconds = std::min(m_alchemy.brew_elapsed_seconds + step_seconds, m_alchemy.brew_seconds);
		}
		if (m_alchemy_probe_wait >= 0.0)
		{
			m_alchemy_probe_wait -= step_seconds;
			if (m_alchemy_probe_wait < 0.0 && m_networked)
			{
				net::brew_probe_request request;
				request.seq = ++m_alchemy_probe_seq;
				request.bowl_row_id = m_alchemy_bowl_row_id;
				request.item_ids = m_alchemy_probe_types;
				m_connection.queue(request.serialize());
			}
		}
	}

	void in_game_screen::queue_brew_probe(std::span<const std::uint32_t> item_ids)
	{
		// the old answer named the old slots: nothing shows until the new one arrives
		m_alchemy.probe = net::brew_probe_answer::nothing;
		m_alchemy.probe_recipe_id = 0;
		m_alchemy_probe_types.assign(item_ids.begin(), item_ids.end());
		m_alchemy_probe_wait = m_alchemy_probe_types.empty() ? -1.0 : alchemy_probe_debounce_seconds;
		if (m_alchemy_probe_types.empty())
		{
			++m_alchemy_probe_seq; // an answer still in flight is for slots that are gone
		}
	}

	void in_game_screen::handle_brew_probe_result(const net::message& incoming)
	{
		const auto result = net::brew_probe_result::deserialize(incoming);
		if (!result.has_value() || result->seq != m_alchemy_probe_seq || m_alchemy_probe_wait >= 0.0)
		{
			return; // an older probe's answer, or a newer probe is about to go: only the latest counts
		}
		m_alchemy.probe = result->answer;
		m_alchemy.probe_recipe_id = result->answer == net::brew_probe_answer::known ? result->recipe_id : 0;
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "brew_probe_result", [&](journal_fields& fields)
		{
			fields.add("seq", result->seq).add("answer", static_cast<int>(result->answer)).add("recipe", result->recipe_id);
		});
#endif
	}

	void in_game_screen::send_brew_request(int count, std::span<const net::brew_slot> slots)
	{
		if (!m_networked || m_alchemy_bowl_row_id == 0 || slots.empty())
		{
			return;
		}
		net::brew_request request;
		request.bowl_row_id = m_alchemy_bowl_row_id;
		request.count = static_cast<std::uint16_t>(std::clamp(count, 1, static_cast<int>(net::cook_count_max)));
		request.slots.assign(slots.begin(), slots.end());
		m_connection.queue(request.serialize());
		m_alchemy_brew_pending = true;
	}

	bool in_game_screen::is_brew_refusal(net::notice_code code, std::uint32_t subject_item_id)
	{
		// What handle_brew_request refuses with; a refusal sends the notice alone, no brew_progress. Only alchemy-only
		// notices count: 52 and 53 are shared with cooking, and clearing on one would hide a real brew still running
		// (a missed clear costs one harmless extra cancel, which the server ignores). 55 names its profession.
		return code == net::notice_code::brew_no_reaction || code == net::notice_code::brew_beyond_skill
		       || (code == net::notice_code::placement_requires_profession && subject_item_id == alchemy_profession);
	}

	void in_game_screen::handle_brew_progress(const net::message& incoming)
	{
		const auto progress = net::brew_progress::deserialize(incoming);
		if (!progress.has_value())
		{
			return;
		}
		m_alchemy_brew_pending = false; // the server has answered the request, whatever the state
		switch (progress->state)
		{
		case net::brew_state::started:
			// the gates passed, so this brew's inputs will be spent: only now does the pot bubble (user, 2026-11-02)
			m_context.audio.play(sound_bindings::event("craft_potion")); // 1999 E41, "Mixing a potion..."
			m_alchemy.brewing = true;
			m_alchemy.brews_left = progress->remaining;
			m_alchemy.brew_seconds = progress->brew_ms / milliseconds_per_second;
			m_alchemy.brew_elapsed_seconds = 0.0;
			break;
		case net::brew_state::brewed:
		{
			m_alchemy.brewed_output = make_catalog_item(progress->output_item_id, progress->output_qty);
			m_alchemy.brewed_name = item_text::display_name(m_context.content, m_alchemy.brewed_output.name);
			++m_alchemy.brewed_revision;
			m_status_feed.push(status_kind::progress, "feed.brew_succeeded", {m_alchemy.brewed_name});
			m_context.audio.play(sound_bindings::event("potion_brewed")); // 1999 E42
			play_profession_result(true); // the menu-type profession rule (user, 2026-10-22), as cooking
			m_alchemy.brews_left = progress->remaining;
			m_alchemy.brew_elapsed_seconds = 0.0;
			break;
		}
		case net::brew_state::ruined:
			m_status_feed.push(status_kind::warning, "feed.brew_ruined");
			m_context.audio.play(sound_bindings::event("potion_brewed"));
			play_profession_result(false);
			m_alchemy.brews_left = progress->remaining;
			m_alchemy.brew_elapsed_seconds = 0.0;
			break;
		case net::brew_state::finished:
		case net::brew_state::cancelled:
		default:
			m_alchemy.brewing = false;
			m_alchemy.brews_left = 0;
			m_alchemy.brew_elapsed_seconds = 0.0;
			break;
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "brew_progress", [&](journal_fields& fields)
		{
			fields.add("state", static_cast<int>(progress->state))
				.add("reason", static_cast<int>(progress->reason))
				.add("recipe", progress->recipe_id)
				.add("output", progress->output_item_id)
				.add("remaining", progress->remaining);
		});
#endif
	}
} // namespace hb::client
