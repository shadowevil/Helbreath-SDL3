#include "world_runtime.h"
#include "persistence_player.h"

#include "shared/game/dialogue.h"
#include "shared/game/item.h"
#include "shared/game/shop.h"
#include "shared/game/spell.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

// The world runtime's shops: item shops, the magic shop and spell learning, gold debits and grants.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace unix_time = hb::shared::util;

	std::optional<hb::shared::net::notice_code> world_runtime::stat_gate_notice(int intelligence, int level,
	                                                                           int spirit, int required_int,
	                                                                           int required_level,
	                                                                           int required_spirit)
	{
		// One code fits on the wire, so the first unmet requirement wins and the order is the rule; the INT ->
		// level -> SPI reasoning is at gate 4 of handle_spell_arm (see decisions/world-self-test.md).
		if (intelligence < required_int)
		{
			return hb::shared::net::notice_code::int_too_low;
		}
		if (level < required_level)
		{
			return hb::shared::net::notice_code::level_too_low;
		}
		if (spirit < required_spirit)
		{
			return hb::shared::net::notice_code::spirit_too_low;
		}
		return std::nullopt;
	}

	hb::shared::game::spell_learn_result world_runtime::spell_learn_gate(const spell_learn_gate_input& input)
	{
		using hb::shared::game::spell_learn_result;
		// One result fits on the wire, so the order is the rule (magic-shop.md sect. 8); availability first.
		if (!input.shop_open || !input.sold_here)
		{
			return spell_learn_result::not_available;
		}
		if (input.known)
		{
			return spell_learn_result::already_known; // 1999 stayed silent here
		}
		if (!input.for_sale)
		{
			return spell_learn_result::not_for_sale;
		}
		// STATS BEFORE GOLD, the reverse of 1999: a player short on both hears about the one gold cannot fix.
		// The same `<` as stat_gate_notice, so the shop and the cast gate agree on what meeting a number means.
		if (input.intelligence < input.required_int)
		{
			return spell_learn_result::int_too_low;
		}
		if (input.spirit < input.required_spirit)
		{
			return spell_learn_result::spirit_too_low;
		}
		if (input.gold < input.price)
		{
			return spell_learn_result::not_enough_gold;
		}
		return spell_learn_result::learned;
	}

	// --- shops (.claude/design/plans/completed/shop-dialog.md) ---

	const shop_definition* world_runtime::validate_shop_action(client_session& session, std::uint32_t npc_guid)
	{
		// Every refusal logs which one it was (HB-0133); the ones a player can cause also close the window.
		if (session.dead)
		{
			log::info("shop refused: '{}' (character {}) is dead", session.name, session.character_id);
			return nullptr;
		}
		if (session.shop_id == 0 || session.talk_npc_guid == 0 || session.talk_npc_guid != npc_guid)
		{
			log::info("shop refused: '{}' (character {}) has no shop open with npc {} - a stale or forged request",
			          session.name, session.character_id, npc_guid);
			if (session.talk_npc_guid != npc_guid)
			{
				// The client still shows a shop the server closed: end it there. A different open partner is left
				// alone, since the client closes only the window of the row id named.
				hb::shared::net::npc_interact_end end;
				end.npc_guid = npc_guid;
				session.conn.queue_message(end.serialize());
			}
			return nullptr;
		}
		// Re-validate range on every action; the move-driven auto-end is a race a request must not trust.
		if (in_range_interaction_partner(session) == nullptr)
		{
			// the shopkeeper vanished or the player walked out of trading range: ended, and the window closed
			log::info("shop refused: '{}' (character {}) is out of range of npc {}, or it is gone - shop closed",
			          session.name, session.character_id, npc_guid);
			return nullptr;
		}
		const shop_definition* shop = m_shops.shop_of(static_cast<int>(session.shop_id));
		if (shop == nullptr)
		{
			// the shop definition disappeared (live authoring edit): close the whole interaction
			log::info("shop refused: '{}' (character {}) - shop {} left the catalog - shop closed", session.name,
			          session.character_id, session.shop_id);
			end_npc_interaction(session, true);
			return nullptr;
		}
		// Every request, not only the open, meets the faction check (HB-0532): citizenship may change mid-shop.
		if (!shop_access_allowed(session, *shop))
		{
			return nullptr;
		}
		return shop;
	}

	bool world_runtime::shop_access_allowed(client_session& session, const shop_definition& shop)
	{
		if (shop_serves(session, shop))
		{
			return true;
		}
		// The conversation stays open; only the shop is refused (HB-0527).
		send_action_notice(session, hb::shared::net::notice_code::shop_wrong_faction);
		log::info("shop refused: '{}' (character {}, faction {}) may not use shop {} (faction {})", session.name,
		          session.character_id, static_cast<int>(session.entity.get_faction()), shop.id,
		          shop.faction_restriction);
		return false;
	}

	const row_shape& world_runtime::town_treasury_shape()
	{
		static const row_shape shape{hb::shared::db::schema_kind::gamedata, std::string(town_treasuries_table),
		                             {"faction", "gold", "tax_remainder"}, {"faction"}};
		return shape;
	}

	void world_runtime::load_town_treasuries(hb::shared::db::database& gamedata)
	{
		resume_town_treasuries(
			gamedata.select_rows(std::string(town_treasuries_table), {"faction", "gold", "tax_remainder"}, {}));
		log::debug("shop: {} town treasur(y/ies) resumed", m_town_treasuries.size());
	}

	void world_runtime::resume_town_treasuries(const hb::shared::db::row_set& rows)
	{
		m_town_treasuries.clear();
		const hb::shared::db::column_index faction_at = rows.column("faction");
		const hb::shared::db::column_index gold_at = rows.column("gold");
		const hb::shared::db::column_index remainder_at = rows.column("tax_remainder");
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			const auto town = static_cast<hb::shared::game::faction>(as_int64(row.cell(faction_at)));
			town_treasury& held = m_town_treasuries[town];
			held.gold = std::max<std::int64_t>(0, as_int64(row.cell(gold_at)));
			held.tax_remainder =
				std::clamp<std::int64_t>(as_int64(row.cell(remainder_at)), 0, hb::shared::game::city_tax_percent_whole - 1);
		}
	}

	std::int64_t world_runtime::credit_city_tax(std::optional<hb::shared::game::faction> town, std::int64_t trade_total,
	                                            write_unit& unit)
	{
		if (!town.has_value() || trade_total <= 0 || m_city_tax_percent <= 0)
		{
			return 0;
		}
		// The exact share in hundredths, plus the fraction carried from earlier trades (user ruling, HB-0516).
		town_treasury& held = m_town_treasuries[*town];
		const std::int64_t exact = trade_total * m_city_tax_percent + held.tax_remainder;
		held.tax_remainder = exact % hb::shared::game::city_tax_percent_whole;
		const std::int64_t share = exact / hb::shared::game::city_tax_percent_whole;
		deposit_town_gold(town, share, unit);
		return share;
	}

	void world_runtime::deposit_town_gold(std::optional<hb::shared::game::faction> town, std::int64_t gold,
	                                      write_unit& unit)
	{
		if (!town.has_value() || gold < 0)
		{
			return;
		}
		town_treasury& held = m_town_treasuries[*town];
		held.gold += gold;
		// Absolute values in the trade's own unit: a missing row comes back, and a replay lands the same values.
		unit.ops.push_back(shaped_row(write_kind::overwrite, town_treasury_shape(),
		                              {static_cast<std::int64_t>(*town), held.gold, held.tax_remainder}));
	}

	bool world_runtime::shop_serves(const client_session& session, const shop_definition& shop)
	{
		return session.gm_mode ||
		       hb::shared::game::faction_can_use(shop.faction_restriction, static_cast<int>(session.entity.get_faction()));
	}

	bool world_runtime::shop_serves_item(const client_session& session, const item_definition& def) const
	{
		return session.gm_mode || item_serves_faction(session, def);
	}

	hb::shared::game::shop_sale_offer world_runtime::sale_offer(const client_session& session,
	                                                            const hb::shared::net::inventory_item& item,
	                                                            const item_definition& def,
	                                                            const shop_definition& shop) const
	{
		namespace game = hb::shared::game;
		if (def.item_type == static_cast<int>(game::item_type::currency) || !def.is_sellable)
		{
			return {};
		}
		// gear is what the catalog gives a durability; its wear reads against the instance's own maximum
		const int max_durability = def.max_durability > 0 ? std::max<int>(1, item.max_durability) : 0;
		const bool traveler = session.entity.get_faction() == game::faction::traveler;
		// HB-0840 (D11): an affixed copy sells for its own value (the affix's price rule), shown and paid alike
		return game::shop_sale_unit_offer(copy_value(def, item.affix.affix_id), shop.buy_rate_per_mille,
		                                  static_cast<int>(item.current_durability), max_durability, traveler,
		                                  m_city_tax_percent);
	}

	void world_runtime::send_shop_sell_offers(client_session& session)
	{
		const shop_definition* shop = session.shop_id != 0 ? m_shops.shop_of(static_cast<int>(session.shop_id)) : nullptr;
		if (shop == nullptr || session.talk_npc_guid == 0)
		{
			return;
		}
		hb::shared::net::shop_sell_offers offers;
		offers.npc_guid = session.talk_npc_guid;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_inventory)
			{
				continue;
			}
			hb::shared::net::shop_sell_offer_row row;
			row.row_id = item.id;
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (shop->can_sell && def != nullptr)
			{
				const hb::shared::game::shop_sale_offer offer = sale_offer(session, item, *def, *shop);
				row.sellable = offer.sellable ? 1 : 0;
				row.unit_offer = offer.sellable ? offer.unit : 0;
			}
			offers.offers.push_back(row);
		}
		// the bag is bounded by the snapshot's own bound, which is this list's cap
		if (!offers.fits())
		{
			return;
		}
		session.conn.queue_message(offers.serialize());
	}

	world_runtime::currency_charge world_runtime::listing_charge(const shop_item& listing, int quantity)
	{
		currency_charge charge;
		charge[m_items.gold_item_id()] = static_cast<std::int64_t>(listing.gold_price) * quantity;
		for (const listing_cost& part : listing.costs)
		{
			charge[part.currency_item_id] += static_cast<std::int64_t>(part.amount) * quantity;
		}
		return charge;
	}

	std::optional<int> world_runtime::short_currency(const client_session& session,
	                                                 const currency_charge& charge) const
	{
		for (const auto& [currency_item_id, amount] : charge)
		{
			if (spendable_currency(session, currency_item_id) < amount)
			{
				return currency_item_id;
			}
		}
		return std::nullopt;
	}

	bool world_runtime::spend_charge(client_session& session, const currency_charge& charge, write_unit& unit)
	{
		// Every currency planned first, nothing touched: one map key per currency, so the plans never overlap.
		std::vector<std::vector<gold_debit_step>> plans;
		for (const auto& [currency_item_id, amount] : charge)
		{
			std::optional<std::vector<gold_debit_step>> plan = plan_currency_debit(session, currency_item_id, amount);
			if (!plan.has_value())
			{
				return false;
			}
			plans.push_back(std::move(*plan));
		}
		const unix_time::unix_seconds now = unix_time::now_unix_seconds();
		for (const std::vector<gold_debit_step>& plan : plans)
		{
			queue_gold_debit(plan, now, unit);
			apply_gold_debit(session, plan);
		}
		for (const auto& [currency_item_id, amount] : charge)
		{
			statistics_note_gold_spent(session, currency_item_id, amount); // HB-0794
		}
		return true;
	}

	void world_runtime::handle_shop_open(client_session& session,
	                                     const hb::shared::net::shop_open_request& request)
	{
		namespace game = hb::shared::game;
		// mirrors handle_npc_offering: a shop opens INSIDE an already-open interaction with that NPC
		if (session.dead || session.talk_npc_guid == 0 || session.talk_npc_guid != request.npc_guid)
		{
			return;
		}
		npc* target = find_npc(request.npc_guid);
		if (target == nullptr || target->dead)
		{
			end_npc_interaction(session, true); // partner vanished under us
			return;
		}
		// the offering must be one of THIS creature's rows, and must actually be a shop offering
		const std::vector<npc_offering>& offerings = m_dialogue.offerings_of(target->creature_id);
		const npc_offering* found = find_offering(offerings, request.offering_id);
		if (found == nullptr || found->kind != static_cast<int>(game::offering_kind::shop))
		{
			return;
		}
		const shop_definition* shop = m_shops.shop_of(found->shop_id);
		if (shop == nullptr)
		{
			log::warning("shop: offering {} on '{}' references unknown shop {} (ignored)", found->id,
			             target->internal_name, found->shop_id);
			return;
		}
		if (!shop_access_allowed(session, *shop))
		{
			return;
		}

		close_warehouse(session, true); // HB-0896: one window at a time inside an interaction
		session.shop_id = static_cast<std::uint32_t>(shop->id);
		session.spell_shop_id = 0; // one shop at a time inside an interaction
		session.talk_node_id = 0; // the shop replaces any talk node the conversation stood at

		hb::shared::net::shop_open open;
		open.npc_guid = request.npc_guid;
		open.shop_id = static_cast<std::uint32_t>(shop->id);
		open.can_buy = shop->can_buy ? 1 : 0;
		open.can_sell = shop->can_sell ? 1 : 0;
		open.can_repair = shop->can_repair ? 1 : 0;
		for (const shop_item& listing : m_shops.items_of(shop->id))
		{
			if (open.stock.size() >= hb::shared::net::max_shop_stock)
			{
				break;
			}
			const item_definition* def = m_items.definition_of(listing.item_id);
			if (def == nullptr || !shop_serves_item(session, *def))
			{
				continue; // unknown, unbuyable or another faction's (HB-0463) listing: never offered
			}
			hb::shared::net::shop_stock_row row;
			row.item_id = static_cast<std::uint32_t>(listing.item_id);
			row.buy_price = listing.gold_price;
			for (const listing_cost& cost : listing.costs)
			{
				row.costs.push_back(hb::shared::net::shop_cost_row{
					.currency_item_id = static_cast<std::uint32_t>(cost.currency_item_id),
					.amount = static_cast<std::uint32_t>(cost.amount)});
			}
			open.stock.push_back(std::move(row));
		}
		// A cap lowered live drops the oldest extras here, so the pool shown is the pool kept (HB-0537).
		write_unit trimmed = atomic_unit(unit_shop_buyback);
		if (trim_buyback_pool(session, shop->id, static_cast<std::size_t>(m_buyback_pool_max), trimmed) > 0)
		{
			enqueue_player_unit(session.character_id, std::move(trimmed));
		}
		open.sold = load_buyback_rows(session);
		session.conn.queue_message(open.serialize());
		send_shop_sell_offers(session);
	}

	std::size_t world_runtime::trim_buyback_pool(client_session& session, int shop_id, std::size_t keep,
	                                             write_unit& unit)
	{
		const auto of_shop = [shop_id](const buyback_pool_row& row) { return row.shop_id == shop_id; };
		std::size_t dropped = 0;
		while (static_cast<std::size_t>(std::ranges::count_if(session.buyback_pool, of_shop)) > keep)
		{
			auto oldest = session.buyback_pool.end();
			for (auto row = session.buyback_pool.begin(); row != session.buyback_pool.end(); ++row)
			{
				// HB-0885: a copy the verdict holds is never evicted; the pool may stand over its cap meanwhile
				if (!of_shop(*row) || item_frozen(row->uiid))
				{
					continue;
				}
				if (oldest == session.buyback_pool.end() || row->sold_at < oldest->sold_at ||
				    (row->sold_at == oldest->sold_at && row->id < oldest->id))
				{
					oldest = row;
				}
			}
			if (oldest == session.buyback_pool.end())
			{
				break; // every row over the cap is frozen
			}
			unit.ops.push_back(buyback_row_remove(oldest->id));
			if (oldest->uiid == item_uiid::none && !oldest->affix.has_value())
			{
				ledger_burn(unit, buyback_of(oldest->id), oldest->item_id, oldest->quantity, ledger_sink::buyback_trim);
			}
			const item_definition* def = m_items.definition_of(oldest->item_id);
			if (oldest->uiid != item_uiid::none && def != nullptr)
			{
				// HB-0885: evicted from the pool is gone for good; the row goes first (its key points at provenance)
				queue_whole_item_destroyed(unit, oldest->uiid, *def, oldest->affix.has_value(), item_holder::buyback_history);
			}
			session.buyback_pool.erase(oldest);
			++dropped;
		}
		return dropped;
	}

	std::vector<hb::shared::net::shop_sold_row> world_runtime::load_buyback_rows(const client_session& session) const
	{
		// Sorted newest-first from the session's pool (a dozen at most).
		std::vector<buyback_pool_row> rows;
		for (const buyback_pool_row& row : session.buyback_pool)
		{
			if (row.shop_id != static_cast<int>(session.shop_id))
			{
				continue; // another shop's sale: bought back only there (HB-0538)
			}
			if (m_items.definition_of(row.item_id) == nullptr)
			{
				log::warning("shop: buy-back row {} references unknown item {} (not served)", row.id, row.item_id);
				continue;
			}
			rows.push_back(row);
		}
		std::sort(rows.begin(), rows.end(),
		          [](const buyback_pool_row& a, const buyback_pool_row& b)
		          { return a.sold_at != b.sold_at ? a.sold_at > b.sold_at : a.id > b.id; });
		// newest first, so a trim keeps the newest
		if (rows.size() > static_cast<std::size_t>(m_buyback_pool_max))
		{
			rows.resize(static_cast<std::size_t>(m_buyback_pool_max));
		}

		std::vector<hb::shared::net::shop_sold_row> sold;
		sold.reserve(rows.size());
		for (const buyback_pool_row& row : rows)
		{
			hb::shared::net::shop_sold_row wire;
			wire.buyback_id = static_cast<std::uint64_t>(row.id);
			wire.item_id = static_cast<std::uint32_t>(row.item_id);
			wire.quantity = static_cast<std::uint32_t>(std::max(1, row.quantity));
			wire.sale_value = row.sale_value;
			// HB-0840: the sold copy's affix, read against the current catalog, so the row names and tips it
			const item_definition* def = m_items.definition_of(row.item_id);
			if (row.affix.has_value() && def != nullptr)
			{
				wire.affix = affix_copy_of(*def, *row.affix).block;
			}
			wire.uiid = static_cast<std::uint32_t>(row.uiid); // HB-0898: 0 for a stack
			sold.push_back(wire);
		}
		return sold;
	}

	void world_runtime::send_shop_state(client_session& session)
	{
		hb::shared::net::shop_state state;
		state.npc_guid = session.talk_npc_guid;
		state.sold = load_buyback_rows(session);
		session.conn.queue_message(state.serialize());
	}

	// --- the Wizard Tower magic shop (.claude/design/plans/completed/magic-shop.md sect. 8) ---

	void world_runtime::handle_spell_shop_open(client_session& session,
	                                           const hb::shared::net::spell_shop_open_request& request)
	{
		namespace game = hb::shared::game;
		// mirrors handle_shop_open: a spell shop opens INSIDE an already-open interaction with that NPC
		if (session.dead || session.talk_npc_guid == 0 || session.talk_npc_guid != request.npc_guid)
		{
			return;
		}
		const npc* target = in_range_interaction_partner(session);
		if (target == nullptr)
		{
			return; // vanished, dead, another map or out of range: the interaction has been ended
		}
		// the offering must be one of THIS creature's rows, and must actually be a spell shop offering
		const std::vector<npc_offering>& offerings = m_dialogue.offerings_of(target->creature_id);
		const npc_offering* found = find_offering(offerings, request.offering_id);
		if (found == nullptr || found->kind != static_cast<int>(game::offering_kind::spell_shop))
		{
			return;
		}
		const spell_shop_definition* shop = m_spell_shops.shop_of(found->spell_shop_id);
		if (shop == nullptr)
		{
			log::warning("spell shop: offering {} on '{}' references unknown spell shop {} (ignored)", found->id,
			             target->internal_name, found->spell_shop_id);
			return;
		}

		close_warehouse(session, true); // HB-0896: one window at a time inside an interaction
		session.shop_id = 0; // one shop at a time inside an interaction
		session.spell_shop_id = static_cast<std::uint32_t>(shop->id);
		session.talk_node_id = 0; // the shop replaces any talk node the conversation stood at

		hb::shared::net::spell_shop_open open;
		open.npc_guid = request.npc_guid;
		open.spell_shop_id = static_cast<std::uint32_t>(shop->id);
		for (const spell_shop_listing& listing : m_spell_shops.spells_of(shop->id))
		{
			if (open.spells.size() >= hb::shared::net::max_spell_shop_rows)
			{
				break; // the load already warned about a list past the cap
			}
			const spell_definition* spell = m_spells.definition_of(listing.spell_id);
			if (spell == nullptr)
			{
				continue; // load drops these; guarded so a row can never name a spell the gate cannot find
			}
			hb::shared::net::spell_shop_row row;
			row.spell_id = static_cast<std::uint16_t>(spell->id);
			row.price = spell->buyable ? static_cast<std::int32_t>(spell->learn_cost)
			                           : hb::shared::net::spell_shop_price_not_for_sale;
			open.spells.push_back(row);
		}
		session.conn.queue_message(open.serialize());
	}

	const spell_shop_definition* world_runtime::validate_spell_shop_action(client_session& session,
	                                                                       std::uint32_t npc_guid)
	{
		if (session.dead || session.spell_shop_id == 0 || session.talk_npc_guid == 0 ||
		    session.talk_npc_guid != npc_guid)
		{
			return nullptr; // no spell shop open with that NPC (stale/forged request)
		}
		// re-validated on EVERY learn, as the item shop re-validates every action
		if (in_range_interaction_partner(session) == nullptr)
		{
			return nullptr; // the teacher vanished or the player walked out of range: ended
		}
		const spell_shop_definition* shop = m_spell_shops.shop_of(static_cast<int>(session.spell_shop_id));
		if (shop == nullptr)
		{
			end_npc_interaction(session, true); // the definition disappeared under us
			return nullptr;
		}
		return shop;
	}

	void world_runtime::handle_spell_learn(client_session& session, const hb::shared::net::spell_learn_request& request)
	{
		using hb::shared::game::spell_learn_result;
		if (!items_may_leave(session, "spell learn")) // HB-0845: never paid from gold a unit still to land added
		{
			send_action_notice(session, hb::shared::net::notice_code::try_again_later);
			return;
		}
		const spell_shop_definition* shop = validate_spell_shop_action(session, request.npc_guid);
		const spell_definition* spell = m_spells.definition_of(static_cast<int>(request.spell_id));

		// GATHER, THEN DECIDE. The verdict is spell_learn_gate's alone - a pure function pinned by
		// self_test_spell_learn_gate - so the order of refusals cannot drift with the shape of this handler.
		spell_learn_gate_input input;
		input.shop_open = shop != nullptr;
		input.sold_here = shop != nullptr && spell != nullptr && m_spell_shops.sells(shop->id, spell->id);
		if (spell != nullptr)
		{
			input.known = knows_spell(session, spell->id);
			input.for_sale = spell->buyable;
			input.required_int = m_combat.spells.ignore_int_requirement ? 0 : spell->required_int;
			input.required_spirit = spell->required_spirit;
			input.price = spell->learn_cost;
		}
		input.intelligence = session.stats.intelligence; // exactly the value the cast gate reads
		input.spirit = session.stats.spirit;
		input.gold = spendable_gold(session);

		spell_learn_result verdict = spell_learn_gate(input);
		if (verdict == spell_learn_result::learned)
		{
			// sold_here held, so spell is not null. grant_spell queues the debit and the book row as one atomic
			// unit and, on success, has already sent inventory_update then spell_learned (learned).
			if (grant_spell(session, *spell, input.price))
			{
				log::info("shop audit: '{}' (character {}) LEARNED '{}' for {} gold at spell shop {}", session.name,
				          session.character_id, spell->spell_name, input.price, shop->id);
				return;
			}
			// every gate passed and the write did not land: nothing was kept, and no narrower code says why
			verdict = spell_learn_result::refused;
		}
		log::debug("spell shop: '{}' (character {}) refused spell {} - result {} (int {}/{} spi {}/{} gold {}/{})",
		           session.name, session.character_id, request.spell_id, static_cast<int>(verdict),
		           input.intelligence, input.required_int, input.spirit, input.required_spirit, input.gold,
		           input.price);
		hb::shared::net::spell_learned refusal;
		refusal.spell_id = request.spell_id;
		refusal.result = static_cast<std::uint8_t>(verdict);
		session.conn.queue_message(refusal.serialize());
	}

	void world_runtime::handle_shop_buy(client_session& session,
	                                    const hb::shared::net::shop_buy_request& request)
	{
		namespace game = hb::shared::game;
		const shop_definition* shop = validate_shop_action(session, request.npc_guid);
		if (shop == nullptr || !shop->can_buy)
		{
			return;
		}
		// HB-0845: the price is never paid from units a unit still to land added
		if (!items_may_leave(session, "buy") || economy_paused(session, "buy"))
		{
			send_action_notice(session, hb::shared::net::notice_code::try_again_later);
			return;
		}
		// the ware must be part of THIS shop's listing (a forged item_id for another shop's stock is dropped)
		const shop_item* listing = m_shops.listing_of(shop->id, static_cast<int>(request.item_id));
		const item_definition* def = m_items.definition_of(static_cast<int>(request.item_id));
		if (listing == nullptr || def == nullptr)
		{
			return; // not stocked here / not buyable
		}
		if (!shop_serves_item(session, *def))
		{
			send_action_notice(session, hb::shared::net::notice_code::item_wrong_faction); // never listed: forged
			return;
		}
		// HB-0843: no room left in an owned uniqueness group refuses before the charge; some room clamps the buy
		const int unique_room = owned_unique_room(session, *def, 0);
		if (refuse_owned_limit(session, *def, 0))
		{
			return;
		}
		// Clamped, never refused for asking too much: at most one full stack per purchase, one at a time for anything
		// that does not stack, and no more than the bag takes (one stack per item id, HB-0376) or a group allows.
		const std::int64_t asked = static_cast<std::int64_t>(request.quantity);
		const std::int64_t purchase_max =
			std::min<std::int64_t>(game::shop_purchase_max(def->max_stack), unique_room);
		const int wanted = static_cast<int>(std::clamp<std::int64_t>(asked, 1, purchase_max));
		const int quantity = bag_intake_of(session, *def, wanted).accepted;
		if (quantity <= 0)
		{
			send_action_notice(session, hb::shared::net::notice_code::inventory_full); // refused before the charge
			return;
		}
		// The WHOLE charge checked before anything is spent (HB-0506, HB-0531): a shortfall names it, changes nothing.
		const currency_charge charge = listing_charge(*listing, quantity);
		const std::int64_t cost = charge.at(m_items.gold_item_id()); // the gold part: taxed and audited
		if (spendable_gold(session) < cost)
		{
			send_action_notice(session, hb::shared::net::notice_code::cannot_afford);
			return;
		}
		if (const std::optional<int> short_of = short_currency(session, charge))
		{
			send_action_notice(session, hb::shared::net::notice_code::not_enough_currency,
			                   static_cast<std::uint32_t>(*short_of));
			return;
		}
		// The goods and every charge are one atomic unit (db_off_tick 3d): a refusal drops all, a crash keeps
		// none or all. Nothing waits on MySQL, so the whole quantity is granted and charged.
		const ledger_account bag = bag_of(session.character_id);
		for (const auto& [currency_item_id, amount] : charge)
		{
			if (!ledger_covers(bag, currency_item_id, amount, cause_of(ledger_sink::shop_charge)))
			{
				send_action_notice(session, hb::shared::net::notice_code::cannot_afford); // HB-0887: the ledger refuses
				return;
			}
		}
		write_unit unit = atomic_unit(unit_shop_buy);
		const unix_time::unix_seconds now = unix_time::now_unix_seconds();
		const bag_mark before = mark_bag(session); // HB-0845: a refused buy gives the price back and takes the goods
		if (!spend_charge(session, charge, unit))
		{
			return; // cannot happen after the check above; all or nothing, so a miss charges and grants nothing
		}
		item_identity identity; // HB-0885: bought at this shop by this character
		identity.creation = {.kind = item_origin_kind::shop_buy, .ref = static_cast<std::int64_t>(shop->id),
		                     .maker = session.character_id};
		const int granted = grant_item(session, *def, quantity, def->max_durability, m_item_ids, now, unit,
		                               item_origin::bought, false, 0, std::nullopt, identity);
		const std::optional<hb::shared::game::faction> town = town_of_map(session.map_id);
		const std::int64_t tax = credit_city_tax(town, cost, unit);
		// HB-0887: the price leaves the bag - the town's share to its treasury, the rest out of the world
		for (const auto& [currency_item_id, amount] : charge)
		{
			const std::int64_t to_town = currency_item_id == m_items.gold_item_id() ? tax : 0;
			ledger_burn(unit, bag, currency_item_id, amount - to_town, ledger_sink::shop_charge);
			if (to_town > 0 && town.has_value())
			{
				ledger_move(unit, bag, treasury_of(*town), currency_item_id, to_town, ledger_move_kind::tax);
			}
		}
		ledger_mint(unit, bag, def->id, granted, ledger_source::shop_buy);
		m_statistics.add(session.character_id, statistic::gold_spent_buying,
		             static_cast<std::uint64_t>(std::max<std::int64_t>(0, cost))); // HB-0794
		undo_bag_on_refusal(unit, session, before);
		// the exact share this buy added, in hundredths: its gold and the fraction it carried (credit_city_tax)
		const std::int64_t tax_hundredths = town.has_value() && cost > 0 && m_city_tax_percent > 0
		                                        ? cost * m_city_tax_percent
		                                        : 0;
		if (tax_hundredths > 0)
		{
			// the town's cut never landed either: taken out of the treasury (its remainder too) with the price given back
			world_runtime* const runtime = this;
			persistence_completion bag_undo = std::move(unit.on_refused);
			unit.on_refused = [runtime, town, tax_hundredths, bag_undo]()
			{
				if (bag_undo)
				{
					bag_undo();
				}
				constexpr std::int64_t whole = hb::shared::game::city_tax_percent_whole;
				town_treasury& held = runtime->m_town_treasuries[*town];
				// a later trade's carry is kept: only this buy's hundredths come out of the running total
				const std::int64_t total =
					std::max<std::int64_t>(0, held.gold * whole + held.tax_remainder - tax_hundredths);
				held.gold = total / whole;
				held.tax_remainder = total % whole;
				write_unit fix = atomic_unit(unit_refusal_fix);
				runtime->deposit_town_gold(town, 0, fix); // the treasury's absolute value, the cut out again
				runtime->m_persistence.enqueue(std::move(fix));
			};
		}
		enqueue_player_unit(session.character_id, std::move(unit));
		send_inventory_snapshot(session);
		log::info("shop audit: '{}' (character {}) BOUGHT {}x '{}' for {} gold at shop {}", session.name,
		          session.character_id, granted, def->item_name, cost, shop->id);
	}

	void world_runtime::handle_shop_sell(client_session& session,
	                                     const hb::shared::net::shop_sell_request& request)
	{
		namespace game = hb::shared::game;
		const shop_definition* shop = validate_shop_action(session, request.npc_guid);
		if (shop == nullptr)
		{
			return; // logged by validate_shop_action (a dead-session or stale request closes the window; a faction refusal leaves it open)
		}
		if (!items_may_leave(session, "sell"))
		{
			send_inventory_snapshot(session); // HB-0629: only while a starter grant is written; the item stays
			return;
		}
		if (economy_paused(session, "sell")) // HB-0845
		{
			refuse_shop_sell(session, request, hb::shared::net::notice_code::try_again_later, "the database is out of reach");
			return;
		}
		// Every refusal below tells the player and logs which it was (HB-0133).
		if (!shop->can_sell)
		{
			refuse_shop_sell(session, request, hb::shared::net::notice_code::not_sellable, "this shop does not buy");
			return;
		}
		const auto found = find_inventory_item(session, request.row_id);
		if (found == session.inventory.end() || found->location != location_inventory)
		{
			// not owned / not a bag item (the Sell tab only accepts bag drags)
			refuse_shop_sell(session, request, hb::shared::net::notice_code::item_gone, "the item is not in the bag");
			return;
		}
		const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		if (def == nullptr)
		{
			refuse_shop_sell(session, request, hb::shared::net::notice_code::not_sellable,
			                 "the item has no definition in the catalog");
			return;
		}
		// currency can never be sold (selling gold for gold), and a worthless item has no sale (guard
		// a value > 0 so nothing is ever "sold for nothing")
		if (def->item_type == static_cast<int>(game::item_type::currency))
		{
			refuse_shop_sell(session, request, hb::shared::net::notice_code::not_sellable,
			                 std::format("'{}' is currency", def->item_name));
			return;
		}
		if (!def->is_sellable)
		{
			refuse_shop_sell(session, request, hb::shared::net::notice_code::not_sellable,
			                 std::format("'{}' is not sellable", def->item_name));
			return;
		}
		// HB-0588: the one shared price - buy rate, wear (a broken item has no sale, as in 1999), the traveler halving
		// and the tax; a unit worth nothing here has no sale. The client was shown this same offer.
		const hb::shared::game::shop_sale_offer offer = sale_offer(session, *found, *def, *shop);
		if (!offer.sellable)
		{
			refuse_shop_sell(session, request, hb::shared::net::notice_code::not_sellable,
			                 std::format("'{}' has no sale value here (value {}, buy rate {}, durability {}/{})",
			                             def->item_name, def->value, shop->buy_rate_per_mille, found->current_durability,
			                             found->max_durability));
			return;
		}

		// capture what is being sold, then split the stack: the client's picked amount, clamped to the stack
		// (0 or over = the whole stack, mirroring a drop). A partial sale keeps the remainder in the bag.
		const int item_id = static_cast<int>(found->item_id);
		const int stack = std::max(1, static_cast<int>(found->quantity));
		const int durability = static_cast<int>(found->current_durability);
		const bool sold_bound = found->is_soulbound != 0; // HB-0502: the buy-back copy keeps it
		const std::uint16_t sold_colour = found->color_id; // HB-0603: and its dye
		// HB-0840; F.8: never a deleted affix's id
		const std::optional<hb::shared::game::item_affix_roll> sold_affix = live_affix(item_affix_of(session, found->id));
		// HB-0885: a whole copy keeps its uiid into the pool; a frozen one is not sold
		const bool whole = is_whole(*def, session.item_affixes.contains(found->id));
		const item_uiid sold_uiid = uiid_of(*found);
		if (whole && (item_frozen(sold_uiid) || sold_uiid == item_uiid::none))
		{
			send_inventory_snapshot(session);
			return;
		}
		int quantity = static_cast<int>(request.quantity);
		if (quantity <= 0 || quantity > stack || whole)
		{
			quantity = stack; // HB-0885: a whole row is sold whole, never split across two holders of one uiid
		}
		const bool sell_all = quantity >= stack;
		// HB-0564/0588: the player is paid exactly the pushed offer - the after-tax unit price x quantity - since the
		// tax rate never reaches the client; the town takes the rest of the trade total.
		const std::int64_t sale_total = offer.pre_tax * quantity;
		const std::int64_t credit = static_cast<std::int64_t>(offer.unit) * quantity;
		// The purse takes gold only up to its cap: a sale whose credit would not fit is refused before anything
		// changes, so no gold is ever dropped in silence.
		if (!gold_fits(session, credit))
		{
			refuse_shop_sell(session, request, hb::shared::net::notice_code::inventory_full,
			                 std::format("the {} gold credit would pass the purse cap", credit));
			return;
		}
		const ledger_account bag = bag_of(session.character_id);
		if (!whole && !ledger_covers(bag, item_id, quantity, cause_of(ledger_move_kind::sell)))
		{
			refuse_shop_sell(session, request, hb::shared::net::notice_code::not_sellable,
			                 "the ledger holds less than the sale"); // HB-0887
			return;
		}
		const unix_time::unix_seconds now = unix_time::now_unix_seconds();
		// The stack change, the buy-back row and the gold are one atomic unit (db_off_tick 3d).
		write_unit unit = atomic_unit(unit_shop_sell);
		// HB-0885: what a refusal puts back - the row, the evicted pool rows, the gold and the town's cut
		shop_sale_undo undo;
		undo.character_id = session.character_id;
		undo.account_id = session.account_id;
		undo.sold = bag_copy_of(session, *found);
		keep_or_remove_owned_stack(session, found, sell_all ? 0 : stack - quantity, now, unit, item_departure::sold);

		// Tracked for buy-back: a full pool drops its oldest row in this same unit to make room (HB-0537). A cap of 0
		// tracks nothing.
		const std::size_t pool_cap = static_cast<std::size_t>(m_buyback_pool_max);
		const bool tracked = pool_cap > 0;
		const std::vector<buyback_pool_row> pool_before = session.buyback_pool;
		trim_buyback_pool(session, shop->id, tracked ? pool_cap - 1 : 0, unit);
		for (const buyback_pool_row& pooled : pool_before)
		{
			if (std::ranges::none_of(session.buyback_pool, [&pooled](const buyback_pool_row& kept) { return kept.id == pooled.id; }))
			{
				undo.evicted.push_back(pooled);
			}
		}
		if (tracked)
		{
			buyback_pool_row row;
			row.id = m_buyback_ids.take();
			row.shop_id = shop->id;
			row.item_id = item_id;
			row.quantity = quantity;
			row.sale_value = static_cast<int>(credit);
			row.current_durability = durability;
			row.sold_at = unix_time::to_db(now);
			row.is_soulbound = sold_bound;
			row.color_id = sold_colour;
			row.affix = sold_affix;
			if (whole)
			{
				// HB-0885: the pool row is the item sold, its provenance moved there in the same unit
				row.uiid = sold_uiid;
				unit.ops.push_back(provenance_handoff(sold_uiid, item_holder::player_items, item_holder::buyback_history,
				                                      session.character_id, unix_time::to_db(now)));
			}
			unit.ops.push_back(buyback_row_insert(row.id, buyback_row_fields(session, row)));
			m_ledger.mark_loaded(buyback_of(row.id)); // HB-0887: a new holder, empty until the posting below
			if (!whole)
			{
				ledger_move(unit, bag, buyback_of(row.id), item_id, quantity, ledger_move_kind::sell);
			}
			undo.pool_row_id = row.id;
			session.buyback_pool.push_back(row);
		}
		else if (whole)
		{
			// sold to nowhere: gone for good
			queue_whole_item_destroyed(unit, sold_uiid, *def, sold_affix.has_value(), item_holder::player_items);
		}
		else
		{
			ledger_burn(unit, bag, item_id, quantity, ledger_sink::buyback_trim); // HB-0887: no pool, gone for good
		}
		const std::unordered_map<std::uint64_t, std::int64_t> gold_before = row_quantities(session.inventory, m_items.gold_item_id());
		const std::int64_t credited = grant_gold(session, credit, gold_source::sale, unit);
		ledger_mint(unit, bag, m_items.gold_item_id(), credited, ledger_source::sale_proceeds); // HB-0887
		if (credited > 0)
		{
			// HB-0794: exactly what the purse took (the shown price; the town's cut never enters it).
			m_statistics.add(session.character_id, statistic::gold_gained, static_cast<std::uint64_t>(credited));
			m_statistics.add(session.character_id, statistic::gold_from_selling, static_cast<std::uint64_t>(credited));
		}
		undo.credited = credited;
		if (credited > 0)
		{
			// HB-0885: held until the unit lands, so nothing spends it before a refusal can take it back
			undo.escrow_token = ++m_shop_sale_serial;
			m_shop_sales[undo.escrow_token] = shop_sale_escrow{.character_id = session.character_id, .gold = credited};
			m_sale_escrow[session.character_id] += credited;
		}
		const std::uint64_t escrow_token = undo.escrow_token;
		for (const auto& [row_id, held] : row_quantities(session.inventory, m_items.gold_item_id()))
		{
			if (!gold_before.contains(row_id))
			{
				undo.unlanded_gold_row_id = row_id; // minted by this sale: its row lands with it or not at all
			}
		}
		undo.town = town_of_map(session.map_id);
		const std::int64_t town_before = undo.town.has_value() ? m_town_treasuries[*undo.town].gold : 0;
		deposit_town_gold(undo.town, sale_total - credit, unit);
		if (undo.town.has_value())
		{
			ledger_mint(unit, treasury_of(*undo.town), m_items.gold_item_id(), sale_total - credit,
			            ledger_source::sale_proceeds); // HB-0887: the town's cut of what the shop paid
		}
		undo.town_gold = undo.town.has_value() ? m_town_treasuries[*undo.town].gold - town_before : 0;
		world_runtime* const runtime = this;
		// the undo first, then any verdict a destruction in the unit asked for (queue_whole_item_destroyed)
		persistence_completion verdicts = std::move(unit.on_refused);
		unit.on_refused = [runtime, undo = std::move(undo), verdicts]()
		{
			runtime->revert_shop_sale(undo);
			if (verdicts)
			{
				verdicts();
			}
		};
		if (whole && tracked)
		{
			watch_handoff(unit, sold_uiid); // after the undo: it runs first, then the verdict reads
		}
		enqueue_player_unit(session.character_id, std::move(unit));
		if (escrow_token != 0)
		{
			// Queued behind the unit: it runs once the unit has landed (a refusal ended the escrow first)
			m_persistence.enqueue(read_job{std::string(job_shop_sale_settle),
			                               [runtime, escrow_token](hb::shared::db::connection&) -> persistence_completion
			                               { return [runtime, escrow_token]() { runtime->settle_shop_sale(escrow_token); }; }});
		}
		send_inventory_snapshot(session);
		send_shop_state(session);
		log::info("shop audit: '{}' (character {}) SOLD {}x '{}' (row {}) for {} gold at shop {}{}",
		          session.name, session.character_id, quantity, def->item_name, request.row_id, credit, shop->id,
		          tracked ? "" : " [buy-back off - not tracked]");
	}

	hb::shared::db::fields world_runtime::buyback_row_fields(const client_session& session, const buyback_pool_row& row)
	{
		std::optional<std::int64_t> durability;
		if (row.current_durability.has_value())
		{
			durability = static_cast<std::int64_t>(*row.current_durability);
		}
		hb::shared::db::fields values = {{"account_id", session.account_id},
		                                 {"character_id", session.character_id},
		                                 {"shop_id", static_cast<std::int64_t>(row.shop_id)},
		                                 {"item_id", static_cast<std::int64_t>(row.item_id)},
		                                 {"quantity", static_cast<std::int64_t>(row.quantity)},
		                                 {"sale_value", static_cast<std::int64_t>(row.sale_value)},
		                                 {"current_durability", nullable_cell(durability)},
		                                 {"sold_at", row.sold_at},
		                                 {"is_soulbound", std::int64_t{row.is_soulbound ? 1 : 0}},
		                                 {"color_id", static_cast<std::int64_t>(row.color_id)},
		                                 {std::string(item_provenance_link), link_cell(row.uiid)}}; // HB-0898
		add_affix_fields(values, row.affix); // HB-0840: a bought-back copy is the copy sold
		return values;
	}

	void world_runtime::revert_shop_sale(const shop_sale_undo& undo)
	{
		log::warning("shop: the database refused a sale of character {} (row {}) - the bag, the pool and the gold are "
		             "put back",
		             undo.character_id, undo.sold.item.id);
		const bag_mark corrected_from = mark_bag_of(undo.character_id);
		write_unit fix = atomic_unit(unit_shop_sell);
		static_cast<void>(release_sale_credit(undo.escrow_token)); // the credit comes out below, escrow and all
		if (undo.town.has_value() && undo.town_gold > 0)
		{
			town_treasury& held = m_town_treasuries[*undo.town];
			held.gold = std::max<std::int64_t>(0, held.gold - undo.town_gold);
			deposit_town_gold(undo.town, 0, fix); // the treasury's absolute values, the cut taken out again
		}
		// The credit never landed: memory gives it back, and the stack's absolute value is written as it now stands.
		const item_definition* gold = m_items.definition_of(m_items.gold_item_id());
		const std::int64_t unrecovered =
			gold != nullptr ? withdraw_bag_units(undo.character_id, undo.account_id, *gold, undo.credited,
			                                     undo.unlanded_gold_row_id, fix)
			                : undo.credited;
		if (unrecovered > 0)
		{
			log::error("shop: character {} kept {} gold of a refused sale's {} credit (already spent)", undo.character_id,
			           unrecovered, undo.credited);
		}
		if (client_session* seller = find_session_by_character(undo.character_id))
		{
			std::erase_if(seller->buyback_pool, [&undo](const buyback_pool_row& row) { return row.id == undo.pool_row_id; });
			for (const buyback_pool_row& evicted : undo.evicted)
			{
				seller->buyback_pool.push_back(evicted); // its removal never landed either
			}
			if (seller->shop_id != 0)
			{
				send_shop_state(*seller);
			}
		}
		restore_bag_copy(undo.character_id, undo.sold, fix);
		guard_correction(fix, corrected_from); // HB-0845
		enqueue_player_unit(undo.character_id, std::move(fix));
		release_mail_parking(undo.character_id);
	}

	void world_runtime::revert_shop_buyback(const shop_buyback_undo& undo)
	{
		log::warning("shop: the database refused a buy-back of character {} (buy-back row {}) - the pool, the bag and the "
		             "gold are put back",
		             undo.character_id, undo.pooled.id);
		const bag_mark corrected_from = mark_bag_of(undo.character_id);
		write_unit fix = atomic_unit(unit_shop_buyback);
		client_session* buyer = find_session_by_character(undo.character_id);
		// A stack the charge emptied still stands in the table: it goes, and the refund lands on today's stack.
		for (const std::uint64_t row_id : undo.spent_gold_row_ids)
		{
			if (buyer == nullptr || find_inventory_item(*buyer, row_id) == buyer->inventory.end())
			{
				fix.ops.push_back(item_row_remove(row_id));
			}
		}
		const item_definition* gold = m_items.definition_of(m_items.gold_item_id());
		const std::int64_t unpaid =
			gold != nullptr ? deposit_bag_units(undo.character_id, undo.account_id, *gold, undo.price, fix) : undo.price;
		if (unpaid > 0)
		{
			log::error("shop: character {} was refunded {} of {} gold for a refused buy-back", undo.character_id,
			           undo.price - unpaid, undo.price);
		}
		withdraw_granted_rows(undo.character_id, undo.item_id, undo.bag_before, fix);
		if (buyer != nullptr)
		{
			const auto pooled = std::ranges::find_if(buyer->buyback_pool, [&undo](const buyback_pool_row& row)
			                                         { return row.id == undo.pooled.id; });
			if (pooled != buyer->buyback_pool.end())
			{
				*pooled = undo.pooled; // a remainder re-numbered by the refused unit: that id never landed
			}
			else
			{
				buyer->buyback_pool.push_back(undo.pooled);
			}
			if (buyer->shop_id != 0)
			{
				send_shop_state(*buyer);
			}
		}
		guard_correction(fix, corrected_from); // HB-0845
		enqueue_player_unit(undo.character_id, std::move(fix));
	}

	void world_runtime::refuse_shop_sell(client_session& session, const hb::shared::net::shop_sell_request& request,
	                                     hb::shared::net::notice_code notice, std::string_view reason)
	{
		send_action_notice(session, notice);
		log::info("shop audit: '{}' (character {}) sell of row {} REFUSED at shop {} - {}", session.name,
		          session.character_id, request.row_id, session.shop_id, reason);
	}

	void world_runtime::handle_shop_buyback(client_session& session,
	                                        const hb::shared::net::shop_buyback_request& request)
	{
		const shop_definition* shop = validate_shop_action(session, request.npc_guid);
		if (shop == nullptr || !shop->can_sell)
		{
			return; // buy-back belongs to a shop that buys (HB-0506: a buy-only vendor has no buy-back)
		}
		if (!items_may_leave(session, "buy-back") || economy_paused(session, "buy-back")) // HB-0845
		{
			send_action_notice(session, hb::shared::net::notice_code::try_again_later);
			return;
		}
		// The session's own pool (loaded at entry): a row of another character is simply not in it.
		const auto pooled = std::find_if(session.buyback_pool.begin(), session.buyback_pool.end(),
		                                 [&request, shop](const buyback_pool_row& row)
		                                 {
			                                 // only this shop's own sales (HB-0538)
			                                 return row.id == static_cast<std::int64_t>(request.buyback_id) &&
			                                        row.shop_id == shop->id;
		                                 });
		if (pooled == session.buyback_pool.end())
		{
			// already bought back, evicted past the cap (HB-0537), or not its own: gone, and the list is refreshed
			send_action_notice(session, hb::shared::net::notice_code::item_gone);
			send_shop_state(session);
			return;
		}
		const std::int64_t buyback_id = pooled->id;
		const item_uiid pooled_uiid = pooled->uiid; // HB-0885: a whole copy's own uiid
		const bool pooled_whole = pooled_uiid != item_uiid::none;
		if (item_frozen(pooled_uiid))
		{
			send_shop_state(session);
			return;
		}
		const int item_id = pooled->item_id;
		const int quantity = std::max(1, pooled->quantity);
		const int sale_value = pooled->sale_value;
		const std::optional<int> durability = pooled->current_durability;
		const item_definition* def = m_items.definition_of(item_id);
		if (def == nullptr)
		{
			// Not loaded: refused. The buyback_history key to items removes a row whose item left hb_world, so
			// this is defence in depth, and a sale is never destroyed for it.
			return;
		}
		if (!shop_serves_item(session, *def))
		{
			send_action_notice(session, hb::shared::net::notice_code::item_wrong_faction);
			return; // another faction's piece (HB-0463); the row stays in the pool
		}
		if (refuse_owned_limit(session, *def, pooled->affix.has_value() ? pooled->affix->affix_id : 0))
		{
			return; // past an owned uniqueness group (HB-0843); the row stays in the pool
		}
		// A buy-back is a purchase (user, 2026-10-06): it takes what the one bag stack has room for (HB-0376) and
		// the rest stays in the pool row.
		const int taken = bag_intake_of(session, *def, quantity, pooled->affix.has_value()).accepted;
		if (taken <= 0)
		{
			send_action_notice(session, hb::shared::net::notice_code::inventory_full);
			return; // refused before the charge; the row stays in the pool
		}
		// The taken share of the sale, rounded down; it costs exactly what the seller received (HB-0564), untaxed.
		const int taken_sale_value = static_cast<int>(static_cast<std::int64_t>(sale_value) * taken / quantity);
		const std::int64_t price = hb::shared::game::shop_buyback_price(taken_sale_value, m_shop_rates);
		if (spendable_gold(session) < price)
		{
			send_action_notice(session, hb::shared::net::notice_code::cannot_afford);
			return;
		}
		// HB-0840: the sold copy's affix comes back with it, bounded by its own maximum
		const std::optional<item_affix_copy> returned_affix =
			pooled->affix.has_value() ? std::optional<item_affix_copy>(affix_copy_of(*def, *pooled->affix))
			                          : std::nullopt;
		const int copy_max = returned_affix.has_value() ? returned_affix->max_durability : def->max_durability;
		const int restore_durability = durability.has_value() ? std::clamp(*durability, 0, copy_max) : copy_max;
		// The charge, the goods and the row's removal (or its smaller remainder) are one atomic unit (db_off_tick
		// 3d): the row can never be bought back twice, and a refusal leaves the gold, the bag and the pool as they
		// were in the database.
		const ledger_account bag = bag_of(session.character_id);
		if (!ledger_covers(bag, m_items.gold_item_id(), price, cause_of(ledger_sink::shop_charge)))
		{
			send_action_notice(session, hb::shared::net::notice_code::cannot_afford); // HB-0887: the ledger refuses
			return;
		}
		write_unit unit = atomic_unit(unit_shop_buyback);
		// HB-0885: what a refusal puts back - the gold (each stack the charge emptied included), the pool row, the bag
		const std::optional<std::vector<gold_debit_step>> charge = plan_currency_debit(session, m_items.gold_item_id(), price);
		if (!charge.has_value())
		{
			return; // cannot happen after the check above; charged first, so a miss grants nothing
		}
		shop_buyback_undo undo;
		undo.character_id = session.character_id;
		undo.account_id = session.account_id;
		undo.item_id = item_id;
		undo.pooled = *pooled;
		undo.price = price;
		undo.bag_before = row_quantities(session.inventory, item_id);
		for (const gold_debit_step& step : *charge)
		{
			if (step.left <= 0)
			{
				undo.spent_gold_row_ids.push_back(step.row_id);
			}
		}
		queue_gold_debit(*charge, unix_time::now_unix_seconds(), unit);
		apply_gold_debit(session, *charge);
		statistics_note_gold_spent(session, m_items.gold_item_id(), price);
		m_statistics.add(session.character_id, statistic::gold_spent_buying,
		             static_cast<std::uint64_t>(std::max<std::int64_t>(0, price))); // HB-0794
		ledger_burn(unit, bag, m_items.gold_item_id(), price, ledger_sink::shop_charge); // HB-0887: untaxed (HB-0564)
		const bool stack_row = !pooled_whole && !returned_affix.has_value();
		item_identity identity;
		identity.uiid = pooled_uiid; // HB-0898: a fresh bag row, the same link
		const int granted = grant_item(session, *def, taken, restore_durability, m_item_ids,
		                               unix_time::now_unix_seconds(), unit, item_origin::bought_back,
		                               pooled->is_soulbound, pooled->color_id, returned_affix, identity);
		if (taken < quantity)
		{
			pooled->quantity = quantity - taken;
			pooled->sale_value = sale_value - taken_sale_value;
			hb::shared::db::fields smaller{{"quantity", static_cast<std::int64_t>(pooled->quantity)},
			                               {"sale_value", static_cast<std::int64_t>(pooled->sale_value)}};
			if (pooled_whole)
			{
				// HB-0885: the uiid went into the bag; the units left in the pool take a fresh one, its provenance first
				const std::optional<item_uiid> fresh = mint_whole_identity(
					unit, item_id, {}, item_holder::buyback_history, unix_time::to_db(unix_time::now_unix_seconds()));
				// no uiid left: the remainder stays unlinked, which the next entry adopts
				pooled->uiid = fresh.value_or(item_uiid::none);
				smaller[std::string(item_provenance_link)] = link_cell(pooled->uiid);
			}
			unit.ops.push_back(buyback_row_update(buyback_id, std::move(smaller)));
		}
		else
		{
			write_op removal = buyback_row_remove(buyback_id);
			removal.must_match = pooled_whole; // HB-0885: a whole copy must still be in the pool
			unit.ops.push_back(std::move(removal));
			session.buyback_pool.erase(pooled);
		}
		if (stack_row)
		{
			ledger_move(unit, buyback_of(buyback_id), bag, item_id, taken, ledger_move_kind::buy_back); // HB-0887
		}
		if (pooled_whole && granted > 0)
		{
			unit.ops.push_back(provenance_handoff(pooled_uiid, item_holder::buyback_history, item_holder::player_items,
			                                      session.character_id, unix_time::to_db(unix_time::now_unix_seconds())));
		}
		world_runtime* const runtime = this;
		unit.on_refused = [runtime, undo = std::move(undo)]() { runtime->revert_shop_buyback(undo); };
		unit.holds_items = true; // HB-0845: the copy bought back leaves the bag only once the unit has landed
		if (pooled_whole && granted > 0)
		{
			watch_handoff(unit, pooled_uiid); // after the undo: it runs first, then the verdict reads
		}
		enqueue_player_unit(session.character_id, std::move(unit));
		send_inventory_snapshot(session);
		send_shop_state(session);
		log::info("shop audit: '{}' (character {}) BOUGHT BACK {}x '{}' of {} for {} gold at shop {}", session.name,
		          session.character_id, granted, def->item_name, quantity, price, shop->id);
	}

	void world_runtime::handle_shop_repair(client_session& session,
	                                       const hb::shared::net::shop_repair_request& request)
	{
		namespace game = hb::shared::game;
		const shop_definition* shop = validate_shop_action(session, request.npc_guid);
		if (shop == nullptr || !shop->can_repair)
		{
			return; // only the blacksmith repairs (the client hides the tab elsewhere)
		}
		if (!items_may_leave(session, "repair")) // HB-0845: never paid from gold a unit still to land added
		{
			send_action_notice(session, hb::shared::net::notice_code::try_again_later);
			return;
		}
		const unix_time::unix_seconds stamp = unix_time::now_unix_seconds();
		const std::int64_t now = unix_time::to_db(stamp); // row stamp, whole Unix seconds
		// The restores and the charge are one atomic unit (db_off_tick 3d).
		write_unit unit = atomic_unit(unit_shop_repair);

		// restore one item's durability in memory + the unit (the caller has validated the charge)
		const auto restore = [&](hb::shared::net::inventory_item& item)
		{
			item.current_durability = item.max_durability;
			session.worn_item_row_ids.erase(item.id); // the restore writes the absolute value itself
			session.durability_unsent.erase(item.id); // the repair's snapshot carries the value
			unit.ops.push_back(item_row_update(
				item.id, {{"current_durability", static_cast<std::int64_t>(item.max_durability)},
				            {"last_updated", now}}));
		};
		// the shared client/server cost of repairing one owned item (0 = whole/indestructible/worthless)
		const auto cost_of = [&](const hb::shared::net::inventory_item& item) -> int
		{
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def == nullptr || item.location == static_cast<std::uint8_t>(game::item_location::storage))
			{
				return 0;
			}
			return game::shop_repair_cost(static_cast<int>(item.current_durability),
			                              static_cast<int>(item.max_durability),
			                              taxed_copy_value(*def, item.affix.affix_id), m_shop_rates); // HB-0840 (D11)
		};

		if (request.repair_all != 0)
		{
			// repair-all: the summed cost over every damaged equipped + carried item, all-or-nothing
			std::int64_t total = 0;
			int damaged = 0;
			for (const hb::shared::net::inventory_item& item : session.inventory)
			{
				const int cost = cost_of(item);
				if (cost > 0)
				{
					total += cost;
					++damaged;
				}
			}
			if (damaged == 0 || total <= 0)
			{
				return; // nothing to repair
			}
			// HB-0887: the ledger is asked before anything is restored
			if (spendable_gold(session) < total ||
			    !ledger_covers(bag_of(session.character_id), m_items.gold_item_id(), total, cause_of(ledger_sink::repair)))
			{
				send_action_notice(session, hb::shared::net::notice_code::cannot_afford);
				return;
			}
			for (hb::shared::net::inventory_item& item : session.inventory)
			{
				if (cost_of(item) > 0)
				{
					restore(item);
				}
			}
			// Charged after the restores: a debit can erase a spent gold stack, which moves the inventory.
			if (!spend_gold(session, total, unit, ledger_sink::repair))
			{
				return; // cannot happen after the check above
			}
			enqueue_player_unit(session.character_id, std::move(unit));
			send_inventory_snapshot(session);
			log::info("shop audit: '{}' (character {}) REPAIRED ALL ({} item(s)) for {} gold at shop {}",
			          session.name, session.character_id, damaged, total, shop->id);
			return;
		}

		const auto found = find_inventory_item(session, request.row_id);
		if (found == session.inventory.end())
		{
			return;
		}
		const int cost = cost_of(*found);
		if (cost <= 0)
		{
			return; // whole, indestructible, or worthless: nothing to repair for nothing
		}
		if (spendable_gold(session) < cost ||
		    !ledger_covers(bag_of(session.character_id), m_items.gold_item_id(), cost, cause_of(ledger_sink::repair)))
		{
			send_action_notice(session, hb::shared::net::notice_code::cannot_afford);
			return;
		}
		// Restored before the charge: a debit can erase a spent gold stack, which would invalidate `found`.
		restore(*found);
		if (!spend_gold(session, cost, unit, ledger_sink::repair))
		{
			return; // cannot happen after the check above
		}
		enqueue_player_unit(session.character_id, std::move(unit));
		send_inventory_snapshot(session);
		log::info("shop audit: '{}' (character {}) REPAIRED item row {} for {} gold at shop {}", session.name,
		          session.character_id, request.row_id, cost, shop->id);
	}

	// --- gold + inventory mutation helpers (shared by the shop handlers) ---

	std::int64_t world_runtime::player_gold(const client_session& session) const
	{
		return player_currency(session, m_items.gold_item_id());
	}

	std::int64_t world_runtime::spendable_gold(const client_session& session) const
	{
		return spendable_currency(session, m_items.gold_item_id());
	}

	std::int64_t world_runtime::spendable_currency(const client_session& session, int currency_item_id) const
	{
		const std::int64_t held = player_currency(session, currency_item_id);
		if (currency_item_id != m_items.gold_item_id())
		{
			return held;
		}
		return std::max<std::int64_t>(0, held - escrowed_gold(session.character_id));
	}

	std::int64_t world_runtime::escrowed_gold(std::int64_t character_id) const
	{
		const auto held = m_sale_escrow.find(character_id);
		return held != m_sale_escrow.end() ? held->second : 0;
	}

	bool world_runtime::release_sale_credit(std::uint64_t token)
	{
		const auto sale = m_shop_sales.find(token);
		if (sale == m_shop_sales.end())
		{
			return false;
		}
		const std::int64_t character_id = sale->second.character_id;
		const auto held = m_sale_escrow.find(character_id);
		if (held != m_sale_escrow.end())
		{
			held->second -= sale->second.gold;
			if (held->second <= 0)
			{
				m_sale_escrow.erase(held);
			}
		}
		m_shop_sales.erase(sale);
		return true;
	}

	void world_runtime::settle_shop_sale(std::uint64_t token)
	{
		const auto sale = m_shop_sales.find(token);
		if (sale == m_shop_sales.end())
		{
			return; // refused, and already put back
		}
		const std::int64_t character_id = sale->second.character_id;
		static_cast<void>(release_sale_credit(token));
		release_mail_parking(character_id); // a stack parked at a leave for this sale is no longer needed
	}

#ifdef DEF_CLAUDE_TESTING
	void world_runtime::self_test_land_shop_sales()
	{
		while (!m_shop_sales.empty())
		{
			settle_shop_sale(m_shop_sales.begin()->first);
		}
	}
#endif

	std::int64_t world_runtime::player_currency(const client_session& session, int currency_item_id) const
	{
		std::int64_t total = 0;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location == location_inventory && item.item_id == static_cast<std::uint32_t>(currency_item_id))
			{
				total += static_cast<std::int64_t>(item.quantity);
			}
		}
		return total;
	}

	bool world_runtime::spend_gold(client_session& session, std::int64_t amount, write_unit& unit, ledger_sink reason)
	{
		return spend_currency(session, m_items.gold_item_id(), amount, unit, reason);
	}

	bool world_runtime::spend_currency(client_session& session, int currency_item_id, std::int64_t amount,
	                                   write_unit& unit, ledger_sink reason)
	{
		if (amount <= 0)
		{
			return true; // nothing to charge (a free ware)
		}
		if (!ledger_covers(bag_of(session.character_id), currency_item_id, amount, cause_of(reason)))
		{
			return false; // HB-0887: more than the ledger holds
		}
		const std::optional<std::vector<gold_debit_step>> plan = plan_currency_debit(session, currency_item_id, amount);
		if (!plan.has_value())
		{
			return false;
		}
		// Into the caller's atomic unit, so the charge lands with what it pays for (db_off_tick 3d).
		queue_gold_debit(*plan, unix_time::now_unix_seconds(), unit);
		apply_gold_debit(session, *plan);
		statistics_note_gold_spent(session, currency_item_id, amount); // HB-0794
		ledger_burn(unit, bag_of(session.character_id), currency_item_id, amount, reason); // HB-0887
		return true;
	}

	std::optional<std::vector<world_runtime::gold_debit_step>> world_runtime::plan_currency_debit(
		const client_session& session, int currency_item_id, std::int64_t amount) const
	{
		std::vector<gold_debit_step> plan;
		if (amount <= 0)
		{
			return plan;
		}
		if (spendable_currency(session, currency_item_id) < amount)
		{
			return std::nullopt; // HB-0885: a sale's credit in escrow is not spent
		}
		std::int64_t remaining = amount;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (remaining <= 0)
			{
				break;
			}
			if (item.location != location_inventory || item.item_id != static_cast<std::uint32_t>(currency_item_id))
			{
				continue;
			}
			const std::int64_t take = std::min<std::int64_t>(remaining, static_cast<std::int64_t>(item.quantity));
			remaining -= take;
			plan.push_back(gold_debit_step{.row_id = item.id, .left = static_cast<std::int64_t>(item.quantity) - take});
		}
		return plan; // remaining is always 0 here, after the funds pre-check above
	}

	void world_runtime::queue_gold_debit(const std::vector<gold_debit_step>& plan, unix_time::unix_seconds now,
	                                     write_unit& unit)
	{
		for (const gold_debit_step& step : plan)
		{
			// What is LEFT, never a subtraction (risk R4): a replayed debit charges once.
			unit.ops.push_back(step.left > 0
			                       ? item_row_update(step.row_id, {{"quantity", step.left},
			                                                     {"last_updated", unix_time::to_db(now)}})
			                       : item_row_remove(step.row_id));
		}
	}

	void world_runtime::apply_gold_debit(client_session& session, const std::vector<gold_debit_step>& plan)
	{
		for (const gold_debit_step& step : plan)
		{
			if (step.left > 0)
			{
				const auto found = find_inventory_item(session, step.row_id);
				if (found != session.inventory.end())
				{
					found->quantity = static_cast<std::uint32_t>(step.left);
				}
				continue;
			}
			erase_inventory_item(session, step.row_id, item_departure::spent);
		}
	}

	void world_runtime::statistics_note_gold_spent(const client_session& session, int currency_item_id, std::int64_t amount)
	{
		if (currency_item_id == m_items.gold_item_id() && amount > 0)
		{
			m_statistics.add(session.character_id, statistic::gold_spent, static_cast<std::uint64_t>(amount));
		}
	}

	std::int64_t world_runtime::grant_gold(client_session& session, std::int64_t amount, gold_source source,
	                                       write_unit& unit)
	{
		namespace game = hb::shared::game;
		if (amount <= 0)
		{
			return 0;
		}
		const item_definition* def = m_items.definition_of(m_items.gold_item_id());
		if (def == nullptr)
		{
			log::error("gold: gold item definition (id {}) missing - {} gold not granted", m_items.gold_item_id(), amount);
			return 0;
		}
		// player_gold_gaining may change it, or refuse it (0).
		const std::int64_t gained = on_gold_gaining(session, amount, source);
		if (gained <= 0)
		{
			return 0;
		}
		// A new stack arrives as what paid it; currency never wears.
		item_origin origin = item_origin::sale_proceeds;
		if (source == gold_source::pickup)
		{
			origin = item_origin::picked_up;
		}
		else if (source == gold_source::granted)
		{
			origin = item_origin::granted;
		}
		const int granted = grant_item(session, *def, static_cast<int>(gained), 0, m_item_ids,
		                               unix_time::now_unix_seconds(), unit, origin);
		if (granted < gained)
		{
			log::error("gold: '{}' (character {}) was granted {} of {} gold - the purse cap was not asked first",
			           session.name, session.character_id, granted, gained);
		}
		return granted;
	}

	bool world_runtime::gold_fits(const client_session& session, std::int64_t amount) const
	{
		if (amount <= 0)
		{
			return true;
		}
		const item_definition* def = m_items.definition_of(m_items.gold_item_id());
		return def != nullptr && amount <= static_cast<std::int64_t>(unlimited_stack_cap) &&
		       bag_intake_of(session, *def, static_cast<int>(amount)).accepted >= amount;
	}
} // namespace hb::server
