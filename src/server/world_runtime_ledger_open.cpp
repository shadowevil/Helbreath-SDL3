#include "world_runtime.h"

#include "persistence_character.h"
#include "persistence_ledger.h"
#include "persistence_mail.h"
#include "persistence_player.h"
#include "persistence_provenance.h"

#include "shared/util/log.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// HB-0887 S6: hb_player stack_ledger_types, the record of which types the ledger covers and since when. This file and
// the S6 block of persistence_ledger are the only code that knows the table: a change to S6 lands here.
// HB-0892 / HB-0893: a type's coverage changes only at a boot, and that boot settles every holder of it itself, in the
// same unit as the S6 change, so no later load trusts a value a row carries about its own past.

namespace hb::server
{

	namespace
	{
		// The letter a boot sends when a stack it splits has no room left where it was (HB-0892). Server-authored, as
		// the level-gold letter's text is; its subject is world_runtime::items_returned_subject.
		constexpr std::string_view split_overflow_body =
			"These came from a stack that no longer stacks. Each is now an item of its own.";
	} // namespace

	bool world_runtime::sync_ledger_types(row_source& source, write_unit& boot)
	{
		const auto stored = read_ledger_types(source);
		if (!stored.has_value())
		{
			log::error("ledger: stack_ledger_types could not be read - the world will not serve");
			return false;
		}
		const std::int64_t now = ledger_now_db();
		m_ledger_boot_seconds = now;
		m_ledger_types.clear();
		m_ledger_joined.clear();
		m_whole_since_boot.clear();
		for (const auto& [item_id, def] : m_items.definitions())
		{
			if (stack_cap(def) == 1)
			{
				continue; // whole: provenance (HB-0885) tracks it
			}
			const auto found = stored->find(item_id);
			if (found != stored->end() && found->second.has_value())
			{
				m_ledger_types[item_id] = *found->second;
				continue;
			}
			// new to the ledger (a type nobody held at 0009, or a max_stack change), or 0009's row not yet stamped:
			// this boot opens every holder of it
			m_ledger_types[item_id] = now;
			m_ledger_joined.insert(item_id);
			boot.ops.push_back(ledger_type_write(item_id, now));
		}
		for (const auto& [item_id, opened_at] : *stored)
		{
			if (m_ledger_types.contains(item_id))
			{
				continue;
			}
			// whole now, or gone: its balances retire to the sink as each holder loads
			boot.ops.push_back(ledger_type_remove(item_id));
			if (m_items.definition_of(static_cast<int>(item_id)) != nullptr)
			{
				m_whole_since_boot.insert(item_id); // whole now: this boot records its rows
			}
		}
		if (!m_ledger_joined.empty() || !m_whole_since_boot.empty())
		{
			log::info("ledger: {} type(s) joined the ledger at this boot, {} were made whole", m_ledger_joined.size(),
			          m_whole_since_boot.size());
		}
		return true;
	}

	bool world_runtime::load_stack_ledger(hb::shared::db::database& player, hb::shared::db::database& gamedata)
	{
		database_row_source source(player, gamedata);
		return boot_stack_ledger(source);
	}

	bool world_runtime::boot_stack_ledger(row_source& source)
	{
		// The S6 change and everything it settles land as one unit, so no holder of a changed type is left for a later
		// load to judge by what its own rows say.
		write_unit unit = atomic_unit(unit_ledger_open);
		if (!sync_ledger_types(source, unit))
		{
			return false;
		}
		std::vector<stored_balance> stored;
		for (const ledger_holder kind :
		     {ledger_holder::ground_pile, ledger_holder::treasury, ledger_holder::world_source, ledger_holder::world_sink})
		{
			if (!read_all_balances(source, kind, stored))
			{
				log::error("ledger: the kind {} balances could not be read - the world will not serve",
				           static_cast<std::int64_t>(kind));
				return false;
			}
		}
		for (const stored_balance& balance : stored)
		{
			m_ledger.set_balance(balance.key, balance.quantity);
		}
		m_ledger.mark_globals_loaded();
		raise_ground_ids_past_balances(); // HB-0889
		const std::optional<joining_holdings> holdings =
			read_joining_holdings(source, m_ledger_joined, m_items.gold_item_id());
		const std::optional<turned_whole_read> turned = read_turned_whole_rows(source, m_whole_since_boot);
		const std::optional<joining_links> links = read_joining_links(source, m_ledger_joined);
		if (!holdings.has_value() || !turned.has_value() || !links.has_value())
		{
			log::error("ledger: the holders the boot settles could not be read - the world will not serve");
			return false;
		}
		open_joining_holders(unit, *holdings, "a type joining at this boot");
		record_turned_whole_rows(unit, *turned);
		fold_joining_rows(unit, *links); // HB-0898: before the piles below are opened as stacks
		// Piles and treasuries are in memory: one of a type joining now opens with it, and is checked at every boot after.
		for (const ground_item& pile : m_ground_items)
		{
			std::map<std::int64_t, std::int64_t> actual;
			if (!pile.affix.has_value() && pile.uiid == item_uiid::none)
			{
				actual[pile.item_id] = pile.quantity;
			}
			open_ledger_holder(unit, ground_of(pile.instance_id), actual);
		}
		const auto gold = static_cast<std::int64_t>(m_items.gold_item_id());
		for (const auto& [town, held] : m_town_treasuries)
		{
			std::map<std::int64_t, std::int64_t> actual;
			if (held.gold > 0)
			{
				actual[gold] = held.gold;
			}
			open_ledger_holder(unit, treasury_of(town), actual);
		}
		arm_boot_fallback(unit);
		log::info("ledger: {} balance(s) resumed, {} type(s) covered{}", stored.size(), m_ledger_types.size(),
		          m_ledger_enforce ? "" : " - grace mode: a mismatch is adopted and recorded, never corrected");
		if (!unit.ops.empty())
		{
			m_persistence.enqueue(std::move(unit));
		}
		return true;
	}

	void world_runtime::open_joining_holders(write_unit& unit, const joining_holdings& holdings, std::string_view why)
	{
		std::map<ledger_key, std::int64_t> targets = holdings.held;
		std::map<ledger_key, std::int64_t> stored;
		for (const stored_balance& balance : holdings.balances)
		{
			stored[balance.key] = balance.quantity;
			targets.try_emplace(balance.key, 0); // a balance whose holder holds none of it now
		}
		std::size_t opened = 0;
		for (const auto& [key, target] : targets)
		{
			const auto was = stored.find(key);
			const std::int64_t balance = was != stored.end() ? was->second : 0;
			if (target == balance || !is_ledgered_type(static_cast<int>(key.item_id)))
			{
				continue; // 0009's opening already says so
			}
			// The holder is not loaded: the mirror takes the stored balance for the posting, then forgets it again.
			const bool loaded = m_ledger.is_loaded(key.account);
			m_ledger.set_balance(key, balance);
			settle_opening(unit, key, balance, target);
			if (!loaded)
			{
				m_ledger.forget_holder(key.account);
			}
			++opened;
		}
		if (opened > 0)
		{
			log::warning("ledger: {} holder balance(s) opened at this boot for {}", opened, why);
		}
	}

	void world_runtime::settle_opening(write_unit& unit, const ledger_key& key, std::int64_t balance, std::int64_t held)
	{
		// Set to what it holds: the units beyond a stale balance (a type that left and came back) open, the rest retire.
		const int item_id = static_cast<int>(key.item_id);
		if (held > balance)
		{
			ledger_apply(unit, source_account(ledger_source::opening), key.account, item_id, held - balance);
		}
		else if (balance > held)
		{
			ledger_apply(unit, key.account, sink_account(ledger_sink::retired_type), item_id, balance - held);
		}
	}

	void world_runtime::record_turned_whole_rows(write_unit& unit, const turned_whole_read& read)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		const std::int64_t now = ledger_now_db();
		const auto mail = static_cast<std::int64_t>(game::item_location::mail);
		const auto storage = static_cast<std::int64_t>(game::item_location::storage);
		const auto bag_bound = static_cast<std::int64_t>(net::max_inventory_items);
		const auto letter_bound = static_cast<std::int64_t>(net::max_mail_attachments);
		std::map<std::int64_t, std::int64_t> character_rows = read.character_rows;
		std::map<std::int64_t, std::int64_t> letter_rows = read.letter_rows;
		std::size_t recorded = 0;
		std::size_t split = 0;
		std::size_t letters_sent = 0;
		// One unit a row with its own row id, uiid and provenance (ahead of the row), `where` it goes. False: nothing
		// minted (no definition, or no uiid left - logged), so the unit stays on the row it came from.
		const auto mint = [&](const turned_whole_row& row, std::int64_t location, std::int64_t worn_slot,
		                      std::optional<std::int64_t> letter, std::optional<std::int64_t> character, bool same_slot)
		{
			const item_definition* def = m_items.definition_of(static_cast<int>(row.item_id));
			if (def == nullptr)
			{
				return false;
			}
			const std::optional<item_uiid> uiid = mint_whole_identity(unit, row.item_id, {}, item_holder::player_items, now);
			if (!uiid.has_value())
			{
				return false;
			}
			const std::int64_t row_id = m_item_ids.row_ids.take();
			const auto cell = [](const std::optional<std::int64_t>& held)
			{ return held.has_value() ? hb::shared::db::value{*held} : hb::shared::db::value{nullptr}; };
			hb::shared::db::fields cells{{"account_id", row.account_id},
			                                          {"character_id", cell(character)},
			                                          {"item_id", row.item_id},
			                                          {"quantity", std::int64_t{1}},
			                                          {"location", location},
			                                          {"worn_slot", worn_slot},
			                                          {std::string(mail_letter_id_column), cell(letter)},
			                                          {"pos_x", same_slot ? row.pos_x : std::int64_t{0}},
			                                          {"pos_y", same_slot ? row.pos_y : std::int64_t{0}},
			                                          {"pos_z", same_slot ? row.pos_z : std::int64_t{0}},
			                                          {"current_durability", cell(row.current_durability)},
			                                          {"usage_count", row.usage_count},
			                                          {"is_soulbound", row.is_soulbound},
			                                          {"color_id", row.color_id},
			                                          {"obtained_when", row.obtained_when},
			                                          {"last_updated", now}};
			if (location == storage)
			{
				cells[std::string(stored_at_column)] = now; // HB-0897: a warehouse row says when it was stored
			}
			return queue_item_row_insert(unit, *def, false, row_id, *uiid, std::move(cells));
		};
		for (const turned_whole_row& row : read.rows)
		{
			if (row.uiid == item_uiid::none)
			{
				// HB-0898: recorded and linked in this unit, the provenance row first
				const item_definition* def = m_items.definition_of(static_cast<int>(row.item_id));
				const std::optional<item_uiid> uiid =
					def != nullptr ? mint_whole_identity(unit, row.item_id, {}, item_holder::player_items, now) : std::nullopt;
				if (!uiid.has_value() ||
				    !queue_item_row_link(unit, *def, false, static_cast<std::uint64_t>(row.row_id), *uiid))
				{
					continue; // no definition or no uiid left (logged): the boot sweep skips this type, the row waits
				}
				++recorded;
			}
			if (row.quantity <= 1)
			{
				continue;
			}
			++split;
			const std::int64_t extra = row.quantity - 1;
			std::int64_t moved = 0; // units given rows of their own; the rest stay on this row
			// Where it stands takes what it has room for: a letter up to its attachments, a character's rows up to the
			// bag snapshot's bound (a worn stack's units go to the bag); account storage with no character has no bound.
			std::int64_t placed = extra;
			std::optional<std::int64_t> recipient = row.character_id;
			const bool in_letter = row.location == mail && row.mail_letter_id.has_value();
			if (in_letter)
			{
				std::int64_t& held = letter_rows[*row.mail_letter_id];
				placed = std::clamp<std::int64_t>(letter_bound - held, 0, extra);
				held += placed;
				const auto holder = read.letter_holders.find(*row.mail_letter_id);
				recipient = holder != read.letter_holders.end() ? std::optional<std::int64_t>(holder->second) : recipient;
			}
			else if (row.character_id.has_value())
			{
				std::int64_t& held = character_rows[*row.character_id];
				placed = std::clamp<std::int64_t>(bag_bound - held, 0, extra);
				held += placed;
			}
			const bool worn = row.location == static_cast<std::int64_t>(game::item_location::equipped);
			const std::int64_t location = worn ? static_cast<std::int64_t>(game::item_location::inventory) : row.location;
			bool minting = true;
			for (std::int64_t unit_index = 0; minting && unit_index < placed; ++unit_index)
			{
				minting = mint(row, location, worn ? std::int64_t{0} : row.worn_slot,
				               in_letter ? row.mail_letter_id : std::nullopt, row.character_id, true);
				moved += minting ? 1 : 0;
			}
			// The rest, in system letters to the holder: never a row of more than one unit.
			std::int64_t left = minting ? extra - placed : 0;
			if (left > 0 && !recipient.has_value())
			{
				log::error("item provenance: row {} has {} unit(s) with no room and no holder to mail - kept on it",
				           row.row_id, left);
				left = 0;
			}
			while (minting && left > 0)
			{
				mail_letter_record letter;
				letter.id = m_mail_letter_ids.take();
				letter.holder_character_id = *recipient;
				letter.sender_kind = net::mail_sender_kind::system;
				letter.subject = std::string(items_returned_subject);
				letter.body = std::string(split_overflow_body);
				letter.sent_at = now;
				unit.ops.push_back(mail_letter_insert(letter));
				const std::int64_t batch = std::min(left, letter_bound);
				for (std::int64_t unit_index = 0; minting && unit_index < batch; ++unit_index)
				{
					minting = mint(row, mail, 0, letter.id, recipient, false);
					moved += minting ? 1 : 0;
				}
				left -= batch;
				++letters_sent;
			}
			// What found no row of its own stays here (the ledger never covered it: it is whole)
			unit.ops.push_back(item_row_update(static_cast<std::uint64_t>(row.row_id),
			                                   {{"quantity", row.quantity - moved}, {"last_updated", now}}));
			if (!minting)
			{
				log::error("item provenance: row {} keeps {} unit(s) it could not split (no definition, or no uiid left)", row.row_id,
				           extra - moved);
			}
		}
		if (recorded > 0 || split > 0)
		{
			log::warning("item provenance: {} row(s) of the types made whole at this boot recorded, {} split one unit a "
			             "row ({} letter(s) for the units with no room)",
			             recorded, split, letters_sent);
		}
	}

	void world_runtime::fold_joining_rows(write_unit& unit, const joining_links& links)
	{
		// Each row unlinked first, then its provenance marked folded (6): kept for the record, the uiid never re-issued.
		std::set<item_uiid> folded;
		for (const joining_link& row : links.bag_rows)
		{
			// the read named unaffixed rows of a type now a stack only: the rule holds them unlinked
			unit.ops.push_back(item_row_link(static_cast<std::uint64_t>(row.row_id), item_uiid::none));
			folded.insert(row.uiid);
		}
		for (const joining_link& row : links.pool_rows)
		{
			unit.ops.push_back(buyback_row_update(row.row_id, {{std::string(item_provenance_link), nullptr}}));
			folded.insert(row.uiid);
		}
		std::size_t piles = 0;
		for (ground_item& pile : m_ground_items)
		{
			if (pile.uiid == item_uiid::none || pile.affix.has_value() || !m_ledger_joined.contains(pile.item_id))
			{
				continue;
			}
			unit.ops.push_back(ground_row_update(static_cast<std::int64_t>(pile.instance_id),
			                                     {{std::string(item_provenance_link), nullptr}}));
			folded.insert(pile.uiid);
			m_ground_item_uiids.erase(pile.uiid);
			pile.uiid = item_uiid::none;
			++piles;
		}
		for (const item_uiid uiid : folded)
		{
			unit.ops.push_back(provenance_set_holder(uiid, item_holder::folded));
		}
		if (!folded.empty())
		{
			log::warning("item provenance: {} whole cop(ies) of the types joining the ledger folded into stacks ({} bag, "
			             "{} buy-back, {} ground row(s)); their uiids are retired",
			             folded.size(), links.bag_rows.size(), links.pool_rows.size(), piles);
		}
	}

	void world_runtime::arm_boot_fallback(write_unit& boot)
	{
		world_runtime* const owner = this;
		const std::set<std::int64_t> joined = m_ledger_joined;
		const std::set<std::int64_t> whole = m_whole_since_boot;
		persistence_completion earlier = std::move(boot.on_refused);
		boot.on_refused = [owner, joined, whole, earlier]()
		{
			if (earlier)
			{
				earlier();
			}
			// What the boot did not record is opened and adopted as each holder loads, for this run only.
			owner->m_ledger_open_fallback.insert(joined.begin(), joined.end());
			owner->m_whole_adopt_fallback.insert(whole.begin(), whole.end());
			log::warning("ledger: the boot's opening was refused - this run opens {} joining type(s) and adopts {} "
			             "type(s) made whole lazily, as each holder loads",
			             joined.size(), whole.size());
		};
		distrust_on_refusal(boot); // HB-0890: a pile or treasury it opened is adopted, never enforced, if it is refused
	}

	bool world_runtime::ledger_opens_silently(ledger_account account, int item_id) const
	{
		const bool boot_holder = account.kind == ledger_holder::ground_pile || account.kind == ledger_holder::treasury;
		return (boot_holder && m_ledger_joined.contains(item_id)) || m_ledger_open_fallback.contains(item_id);
	}

	bool world_runtime::whole_adoptable(int item_id) const
	{
		return m_whole_adopt_fallback.contains(item_id);
	}

} // namespace hb::server
