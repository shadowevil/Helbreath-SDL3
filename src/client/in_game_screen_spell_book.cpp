#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "content_cache.h"
#include "dialogs.h"
#include "lang.h"

#include "item_text.h"                    // mana_save_pct: an item's summed save
#include "shared/game/caster_gear.h"     // the hand rule and the mana save, as the server applies them (HB-0388)
#include "shared/game/spell_magnitude.h" // the tooltip's ranges, by the formula the server's roll uses
#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The in-game screen's spell book: book rows, magic-shop study and the spell book window.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;

	bool in_game_screen::int_requirement_unmet(int player_int, int required_int) const
	{
		return !m_spell_int_requirement_ignored && player_int < required_int;
	}

	spell_book_entry in_game_screen::make_spell_book_entry(const hb::shared::net::spell_cache_row& row) const
	{
		// One book row from its cache row: every figure is the server's, for both the own and the study book.
		const int player_int = m_stats.attributes[stat_intelligence_index];
		const int player_spirit = m_stats.attributes[attribute_spirit];
		spell_book_entry entry;
		// `id` is the INTERNAL name: the loc_spell entity ('spell.<name>.name') and the raw fallback the
		// house rule shows until that string arrives. display_id is the separate art key.
		entry.id = row.spell_name;
		entry.display_id = row.display_id;
		entry.spell_id = row.id;
		entry.circle = static_cast<int>(row.circle);
		// the cost the server charges: the base under the worn gear's mana save (caster_gear.h)
		entry.mana = game::mana_cost_after_save(static_cast<int>(row.mana_cost), worn_mana_save_pct());
		entry.required_int = static_cast<int>(row.required_int);
		entry.required_spirit = static_cast<int>(row.required_spirit);
		entry.element = static_cast<hb::shared::game::damage_element>(row.element);
		entry.required_item_id = row.required_item_id;
		entry.item_unmet = row.required_item_id != 0 && !wears_item(row.required_item_id);
		entry.requires_wand = row.requires_wand != 0;
		entry.hands_unmet = entry.requires_wand && !game::hands_free_to_cast(worn_hands());
		// Castability is derived, never stored (4.17), and display only; INT before SPI, then the item, then the hands.
		entry.lock = spell_text::spell_lock::none;
		if (int_requirement_unmet(player_int, static_cast<int>(row.required_int)))
		{
			entry.lock = spell_text::spell_lock::insufficient_int;
		}
		else if (player_spirit < static_cast<int>(row.required_spirit))
		{
			entry.lock = spell_text::spell_lock::insufficient_spirit;
		}
		else if (entry.item_unmet)
		{
			entry.lock = spell_text::spell_lock::item_not_equipped;
		}
		else if (entry.hands_unmet)
		{
			entry.lock = spell_text::spell_lock::hands_not_free;
		}
		// The client supplies the placeholder values: each band is scaled by this character's stats (spells.md 4.74)
		// via the server's own shared functions; a band binds only when its computed max is above 0.
		const std::span<const int, game::primary_stat_count> stats(m_stats.attributes);
		const auto stat_for = [&stats](const game::magnitude_band& band)
		{ return game::primary_stat_of(band.scale_stat, stats); };
		const auto bind_range = [&entry](std::string_view min_token, std::string_view max_token,
		                                 game::magnitude_range range)
		{
			if (range.max > 0)
			{
				entry.description_values.emplace_back(min_token, std::to_string(range.min));
				entry.description_values.emplace_back(max_token, std::to_string(range.max));
			}
		};
		const auto bind_duration = [&entry](std::string_view token, int milliseconds)
		{
			if (milliseconds > 0)
			{
				entry.description_values.emplace_back(token, spell_text::duration_text(milliseconds));
			}
		};
		// The spell's own set: its headline band (per cast) and its first status rider.
		bind_range("damage_min", "damage_max",
		           game::scaled_band(row.tooltip_magnitude, stat_for(row.tooltip_magnitude)));
		bind_duration("status_duration", row.tooltip_status_ms);
		bind_range("status_tick_min", "status_tick_max",
		           game::status_tick_range(row.tooltip_status_tick, stat_for(row.tooltip_status_tick)));
		// The ground field's bands use their own tokens, per tick; the cadence never rides the wire.
		bind_duration("field_duration", static_cast<int>(row.tooltip_field_duration_ms));
		bind_range("field_damage_min", "field_damage_max",
		           game::scaled_band(row.tooltip_field_magnitude, stat_for(row.tooltip_field_magnitude)));
		bind_duration("field_status_duration", row.tooltip_field_status_ms);
		bind_range("field_status_tick_min", "field_status_tick_max",
		           game::status_tick_range(row.tooltip_field_status_tick, stat_for(row.tooltip_field_status_tick)));
		return entry;
	}

	double in_game_screen::spell_cooldown_fraction(std::uint16_t spell_id) const
	{
		const auto found = m_spell_cooldowns.find(spell_id);
		if (found == m_spell_cooldowns.end() || found->second.total_seconds <= 0.0)
		{
			return 0.0;
		}
		const double left = std::chrono::duration<double>(found->second.ready_at - std::chrono::steady_clock::now()).count();
		return std::clamp(left / found->second.total_seconds, 0.0, 1.0);
	}

	bool in_game_screen::wears_item(std::uint16_t item_id) const
	{
		return std::ranges::any_of(m_equipped_items, [item_id](const panel_item& worn)
		                           { return worn.item_id == static_cast<int>(item_id); });
	}

	std::vector<std::pair<int, bool>> in_game_screen::worn_gear() const
	{
		std::vector<std::pair<int, bool>> gear;
		gear.reserve(m_equipped_items.size());
		for (const panel_item& worn : m_equipped_items)
		{
			gear.emplace_back(worn.item_id, worn.is_broken()); // a broken piece still fills its hand, saves no mana
		}
		std::ranges::sort(gear);
		return gear;
	}

	int in_game_screen::worn_mana_save_pct() const
	{
		// every worn, unbroken item's save sums, capped (caster_gear.h): the server's own fold
		int save = game::mana_save_pct_none;
		for (const panel_item& worn : m_equipped_items)
		{
			if (!worn.is_broken())
			{
				save = game::add_mana_save_pct(save, item_text::mana_save_pct(m_context.content, worn.effect_ids));
				// HB-0840: a Mana Save affix's own on_cast row folds in beside the type's slots
				save = game::add_mana_save_pct(
					save, std::max(0, item_text::affix_value_of(m_context.content, worn.affix_id,
					                                            game::item_effect::mana_save)));
			}
		}
		return save;
	}

	game::casting_hands in_game_screen::worn_hands() const
	{
		// every worn item fills its hand, broken or not (caster_gear.h)
		game::casting_hands hands;
		for (const panel_item& worn : m_equipped_items)
		{
			hands = game::add_worn_to_hands(hands, worn.equip_position, worn.item_sub_type);
		}
		return hands;
	}

	void in_game_screen::apply_spell_grants(const hb::shared::net::spell_grants& grants)
	{
		// the complete granted set (HB-0643): replace, never merge
		std::unordered_set<std::uint16_t> granted(grants.spell_ids.begin(), grants.spell_ids.end());
		if (granted == m_granted_spells)
		{
			return;
		}
		m_granted_spells = std::move(granted);
		m_spell_book_dirty = true;
		// a revoked spell's arm goes; a cast already winding up is the server's to cancel (spell_cast_cancelled)
		if (m_cast_spell_row_id != 0 && !knows_spell(m_cast_spell_row_id) && !is_charging_spell())
		{
			disarm_spell();
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "spell_grants", [&](journal_fields& fields)
		               { fields.add("count", m_granted_spells.size()); });
#endif
	}

	void in_game_screen::apply_spell_forgotten(const std::vector<std::uint16_t>& spell_ids)
	{
		// GM /forgetspell (HB-0732, bundled HB-0733): only the book entries go; a worn-gear grant keeps a spell castable
		bool book_changed = false;
		bool slots_changed = false;
		for (const std::uint16_t spell_id : spell_ids)
		{
			if (m_learned_spells.erase(spell_id) == 0)
			{
				continue; // never known: silent no-op
			}
			book_changed = true;
			if (knows_spell(spell_id))
			{
				continue;
			}
			for (auto& slot : m_spell_slots)
			{
				if (slot == spell_id)
				{
					slot = 0;
					slots_changed = true;
				}
			}
			if (m_last_spell.has_value() && m_last_spell->spell_id == spell_id)
			{
				m_last_spell.reset();
			}
			if (m_cast_spell_row_id == spell_id && !is_charging_spell())
			{
				disarm_spell();
			}
		}
		if (slots_changed)
		{
			m_profile.set_slots(m_spell_slots);
		}
		if (book_changed)
		{
			m_spell_book_dirty = true;
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "spell_forgotten", [&](journal_fields& fields)
		               { fields.add("count", spell_ids.size()).add("known", m_learned_spells.size()); });
#endif
	}

	bool in_game_screen::precedes_in_book(const spell_book_entry& a, const spell_book_entry& b)
	{
		return a.circle != b.circle ? a.circle < b.circle : a.spell_id < b.spell_id;
	}

	std::vector<spell_book_entry> in_game_screen::build_spell_book_rows() const
	{
		// THE PLAYER'S ROWS. A spell reaches the book by being learned (the spell_learned burst at world entry, plus
		// later acquisitions); make_spell_book_entry turns each into a row from the server's own numbers.
		std::vector<spell_book_entry> rows;
		for (const std::uint16_t spell_id : m_learned_spells)
		{
			const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(spell_id);
			if (row == nullptr)
			{
				continue; // learned, but the cache has not delivered its definition - draw nothing rather than a guess
			}
			rows.push_back(make_spell_book_entry(*row));
		}
		// Gear-granted spells (HB-0643) join the book while worn; one also learned is already a row above.
		for (const std::uint16_t spell_id : m_granted_spells)
		{
			const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(spell_id);
			if (row == nullptr || m_learned_spells.contains(spell_id))
			{
				continue;
			}
			spell_book_entry entry = make_spell_book_entry(*row);
			entry.from_equipment = true;
			rows.push_back(std::move(entry));
		}
		// Stable order (circle, then id): the learned set is a hash set.
		std::sort(rows.begin(), rows.end(), precedes_in_book);
		// No fallback rows: an empty book is the honest answer.
		return rows;
	}

	void in_game_screen::refresh_spell_book()
	{
		m_spell_book_dirty = false;
		// consumed here, whether or not a book is even open: a learn with no book open has nothing to advance
		const bool after_learn = m_spell_study_advance_pending;
		m_spell_study_advance_pending = false;
		if (dialog* book = m_dialogs.find(dialog_id::spell_book); book != nullptr)
		{
			// A studying book re-seats its study rows in place (magic-shop.md 5c.1).
			auto* spell_book = static_cast<spell_book_dialog*>(book);
			spell_book->set_spells(spell_book->studying() ? build_spell_study_rows() : build_spell_book_rows(),
			                       after_learn);
		}
	}

	//=============================================================================
	// The magic shop - the spell book STUDYING (.claude/design/plans/completed/magic-shop.md sect. 5c.1)
	//=============================================================================

	std::vector<spell_book_entry> in_game_screen::build_spell_study_rows() const
	{
		// Every listed plus every known spell, each judged against the player's INT, SPI and gold (display only).
		std::vector<spell_book_entry> rows = build_spell_book_rows();
		const int player_int = m_stats.attributes[stat_intelligence_index];
		const int player_spirit = m_stats.attributes[attribute_spirit];
		// Every row carries a study verdict, known ones included (magic-shop.md sect. 5).
		for (spell_book_entry& mine : rows)
		{
			mine.int_unmet = int_requirement_unmet(player_int, mine.required_int);
			mine.spirit_unmet = player_spirit < mine.required_spirit;
		}
		for (const hb::shared::net::spell_shop_row& offered : m_spell_shop_rows)
		{
			if (knows_spell(offered.spell_id))
			{
				continue; // known or granted (never offered for learning, HB-0643): already among the player's rows above, carrying the `known` state and its figures
			}
			const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(offered.spell_id);
			if (row == nullptr)
			{
				continue; // the cache has not delivered this spell - draw nothing rather than a guess, as above
			}
			spell_book_entry entry = make_spell_book_entry(*row);
			// an unknown spell cannot be cast, so it carries no CAST lock; its gates are the study figures below
			entry.lock = spell_text::spell_lock::none;
			entry.price = offered.price;
			// not for sale is the wire's own constant (and anything below it is malformed, so it reads the same)
			if (offered.price <= hb::shared::net::spell_shop_price_not_for_sale)
			{
				entry.study = spell_study_state::not_for_sale;
			}
			else
			{
				entry.int_unmet = int_requirement_unmet(player_int, entry.required_int);
				entry.spirit_unmet = player_spirit < entry.required_spirit;
				entry.gold_unmet = m_player_gold < offered.price;
				entry.study = (entry.int_unmet || entry.spirit_unmet || entry.gold_unmet) ? spell_study_state::short_of
				                                                                          : spell_study_state::learnable;
			}
			rows.push_back(std::move(entry));
		}
		// THE BOOK'S ORDER, circle then id - the order build_spell_book_rows already keeps - so a learned row
		// stays exactly where it stood as an unknown one, and learning never reshuffles the page being read.
		std::sort(rows.begin(), rows.end(), precedes_in_book);
		return rows;
	}

	std::string in_game_screen::spell_study_title() const
	{
		// The teacher's NAME is server-authored content: it resolves through the content cache and shows RAW on a
		// miss. Only the frame of the sentence is ours, in lang.json.
		std::string teacher;
		if (const auto remote = m_remote_entities.find(m_spell_shop_npc_ucid); remote != m_remote_entities.end())
		{
			if (const hb::shared::net::creature_cache_row* creature = m_context.content.creature_of(remote->second.creature_id);
			    creature != nullptr)
			{
				teacher = titled_creature_name(creature->internal_name); // HB-0638: the title rides the name
			}
		}
		if (teacher.empty())
		{
			return std::string(lang::get("spellbook.title")); // no teacher to name: the book's own title
		}
		return lang::format("spellbook.study_title", {teacher});
	}

	void in_game_screen::begin_spell_study(const hb::shared::net::spell_shop_open& open)
	{
		// One shop at a time: clear the ucid first so the close does not read as a leave.
		if (m_shop_npc_ucid != 0)
		{
			m_shop_npc_ucid = 0;
			m_shop_stock.clear();
			m_shop_sold.clear();
			m_dialogs.close_by_id(dialog_id::shop_confirm);
			m_dialogs.close_by_id(dialog_id::shop);
		}
		const bool already_studying = m_spell_shop_npc_ucid != 0;
		m_spell_shop_npc_ucid = open.npc_ucid;
		m_spell_shop_rows.assign(open.spells.begin(), open.spells.end());
		// the study REPLACES the conversation bar, as the item shop's window does (spell_shop_open sends no
		// npc_interact_end, so closing the bar is the client's job)
		if (m_npc_bar.active() && m_npc_bar.npc_ucid() == open.npc_ucid)
		{
			m_npc_bar.close();
		}
		// STUDYING DISARMS, AND NEVER ARMS: whatever was armed goes before the book turns into a shop
		disarm_spell();
		// Remember what the book WAS, so ending the study can put it back. A second spell_shop_open while already
		// studying keeps the first answer: the book the player had is the one from before the FIRST open.
		if (!already_studying)
		{
			m_study_opened_book = !m_dialogs.is_open(dialog_id::spell_book);
		}
		// Mint the book studying; open() replaces an open instance in place.
		m_dialogs.open(dialog_id::spell_book);
		hb::log::info("spell shop: studying with npc {} (shop {}, {} spell(s), book {})", open.npc_ucid,
		              open.spell_shop_id, open.spells.size(), m_study_opened_book ? "opened" : "switched");
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "spell_study_opened", [&](journal_fields& fields)
		{
			fields.add("npc", open.npc_ucid)
				.add("shop", open.spell_shop_id)
				.add("spells", open.spells.size())
				.add("opened_book", static_cast<int>(m_study_opened_book));
		});
#endif
	}

	void in_game_screen::end_spell_study(bool book_already_closed)
	{
		if (m_spell_shop_npc_ucid == 0)
		{
			return;
		}
		const std::uint32_t teacher = m_spell_shop_npc_ucid;
		// cleared FIRST: the book factory reads it, so the re-mint below comes back in NORMAL mode
		m_spell_shop_npc_ucid = 0;
		m_spell_shop_rows.clear();
		// The pending learn id is kept: a refusal can arrive after npc_interact_end.
		m_dialogs.close_by_id(dialog_id::shop_confirm);
		// Leave the player with what they had: a book from before the study comes back in normal mode.
		if (m_study_opened_book)
		{
			if (!book_already_closed && m_dialogs.is_open(dialog_id::spell_book))
			{
				m_dialogs.close_by_id(dialog_id::spell_book);
			}
		}
		else
		{
			m_dialogs.open(dialog_id::spell_book);
		}
		m_study_opened_book = false;
		hb::log::info("spell shop: study with npc {} ended ({})", teacher,
		              book_already_closed ? "book closed" : "interaction ended");
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "spell_study_ended", [&](journal_fields& fields)
		{
			fields.add("npc", teacher).add("via", book_already_closed ? "book_closed" : "interaction_end");
		});
#endif
	}

	void in_game_screen::send_spell_shop_open_request(std::uint32_t npc_ucid, std::uint32_t offering_id)
	{
		if (!m_networked)
		{
			return; // spell shops are server-run; a local test has no server to answer
		}
		hb::shared::net::spell_shop_open_request request;
		request.npc_ucid = npc_ucid;
		request.offering_id = offering_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_spell_learn_request(std::uint16_t spell_id)
	{
		if (!m_networked || m_spell_shop_npc_ucid == 0 || spell_id == 0)
		{
			return; // the study ended under an open confirm (or a fixture row): nothing to ask anyone
		}
		hb::shared::net::spell_learn_request request;
		request.npc_ucid = m_spell_shop_npc_ucid;
		request.spell_id = spell_id;
		m_connection.queue(request.serialize());
		m_pending_learn_spell_id = spell_id;
		// No sound here: the confirm's Yes already played the interface click.
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "spell_learn_requested", [&](journal_fields& fields)
		{
			fields.add("spell", spell_id).add("npc", request.npc_ucid);
		});
#endif
	}

	void in_game_screen::announce_spell_learn_result(std::uint16_t spell_id, game::spell_learn_result result)
	{
		// Every refusal names its reason (magic-shop.md sect. 4); `refused` stays generic.
		std::string_view line_id;
		switch (result)
		{
		case game::spell_learn_result::learned:
			line_id = "spellbook.learn.learned";
			break;
		case game::spell_learn_result::not_enough_gold:
			line_id = "spellbook.learn.not_enough_gold";
			break;
		case game::spell_learn_result::int_too_low:
			line_id = "spellbook.learn.int_too_low";
			break;
		case game::spell_learn_result::spirit_too_low:
			line_id = "spellbook.learn.spirit_too_low";
			break;
		case game::spell_learn_result::already_known:
			line_id = "spellbook.learn.already_known";
			break;
		case game::spell_learn_result::not_for_sale:
			line_id = "spellbook.learn.not_for_sale";
			break;
		case game::spell_learn_result::not_available:
			line_id = "spellbook.learn.not_available";
			break;
		case game::spell_learn_result::level_too_low:
			line_id = "spellbook.learn.level_too_low";
			break;
		case game::spell_learn_result::refused:
		default:
			line_id = "spellbook.learn.refused";
			break;
		}
		// the spell's NAME resolves through the content cache (raw internal name on a miss, the raw id when the
		// cache has not delivered the spell at all) - server content is never pre-resolved into lang.json
		namespace loc = hb::shared::game::localization;
		std::string name = std::to_string(spell_id);
		if (const hb::shared::net::spell_cache_row* row = m_context.content.spell_of(spell_id); row != nullptr)
		{
			name = m_context.content.localization().resolve(loc::ns_spell, row->spell_name, loc::field_name,
			                                                row->spell_name);
		}
		m_status_feed.push(result == game::spell_learn_result::learned ? status_kind::progress : status_kind::warning,
		                   line_id, {name});
		if (result == game::spell_learn_result::learned)
		{
			// 1999's E23, the success sting - bound as an event in sounds.hba, never named here
			m_context.audio.play(sound_bindings::event("spell_learned"));
		}
	}

	std::unique_ptr<dialog> in_game_screen::make_spell_book_dialog()
	{
		// A study in progress mints the book studying (magic-shop.md 5c.1).
		const bool studying = m_spell_shop_npc_ucid != 0;
		std::vector<spell_book_entry> rows = studying ? std::vector<spell_book_entry>{} : build_spell_book_rows();

		// The dev Magic page lists raw effect ids: an authoring harness, not a player surface.
		std::vector<std::string> preview_spell_ids;
		for (const spell_player::spell_entry& entry : m_spells.spells())
		{
			preview_spell_ids.push_back(entry.id);
		}
		// arming an effect and arming a spell are mutually exclusive (only one thing casts on the next click)
		spell_book_callbacks callbacks;
		callbacks.on_select_effect = [this](const std::string& effect_id)
		{
			m_cast_effect_id = effect_id;
			m_cast_spell_id.clear();
			m_cast_spell_row_id = 0;
			m_cast_arm = spell_arm_state::none; // an effect and a spell are mutually exclusive arms
		};
		callbacks.on_select_spell = [this](const spell_arm& armed) { arm_spell(armed); };
		callbacks.cooldown_fraction_of = [this](std::uint16_t spell_id) { return spell_cooldown_fraction(spell_id); };
		callbacks.on_clear = [this]()
		{
			m_cast_effect_id.clear();
			disarm_spell();
		};
		callbacks.on_set_blend = [this](std::optional<effect_player::blend_mode> blend)
		{ m_cast_blend_override = blend; };
		// Yes on a learnable row's confirm. send_spell_learn_request re-checks that the study is still open, so a
		// confirm that outlived its book sends nothing.
		callbacks.on_learn_spell = [this](std::uint16_t spell_id) { send_spell_learn_request(spell_id); };
		// Study mode's auto-advance toggle, persisted like shop_skip_sell_confirm.
		callbacks.on_set_study_auto_advance = [this](bool on)
		{
			m_context.game.spell_study_auto_advance = on;
			if (m_context.persist_game_settings)
			{
				m_context.persist_game_settings();
			}
		};
		auto book = std::make_unique<spell_book_dialog>(std::move(rows), m_effects.ids(),
		                                                std::move(preview_spell_ids), std::move(callbacks));
		if (studying)
		{
			// before its first draw: no dev tabs. The toggle seeds from the player's persisted choice - default
			// on - so a fresh study session (a new NPC, or re-opening this one) always starts where they left it.
			book->begin_study(spell_study_title(), build_spell_study_rows(), m_context.game.spell_study_auto_advance);
		}
		return book;
	}
} // namespace hb::client
