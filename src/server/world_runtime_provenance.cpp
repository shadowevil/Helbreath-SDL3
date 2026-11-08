#include "world_runtime.h"

#include "item_affix.h"
#include "persistence_provenance.h"

#include "shared/util/log.h"

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// HB-0885: whole items keep one stable id (item_provenance), every hand-off moves its holder by compare-and-swap, and
// two live copies of one id are pulled out of play silently into item_quarantine with every holder flagged.

namespace hb::server
{

	namespace unix_time = hb::shared::util;

	bool world_runtime::is_whole_held(const client_session& session, const hb::shared::net::inventory_item& item) const
	{
		const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
		return def != nullptr && is_whole(*def, session.item_affixes.contains(item.guid));
	}

	void world_runtime::queue_whole_item_destroyed(write_unit& unit, std::int64_t uid, const item_definition& def,
	                                               bool affixed, item_holder expected)
	{
		if (!is_whole(def, affixed))
		{
			return;
		}
		const bool equipment = def.equip_position != static_cast<int>(hb::shared::game::equip_position::none);
		unit.ops.push_back(equipment ? provenance_destroyed(uid, expected) : provenance_row_remove(uid, expected));
	}

	bool world_runtime::item_frozen(std::int64_t uid) const
	{
		return m_frozen_item_uids.contains(uid);
	}

	void world_runtime::watch_handoff(write_unit& unit, std::int64_t uid)
	{
		world_runtime* const runtime = this;
		persistence_completion earlier = std::move(unit.on_refused);
		unit.on_refused = [runtime, uid, earlier]()
		{
			if (earlier)
			{
				earlier();
			}
			runtime->begin_item_verdict(uid, "a refused hand-off");
		};
	}

	void world_runtime::begin_item_verdict(std::int64_t uid, std::string_view cause, bool reread)
	{
		if (!m_frozen_item_uids.insert(uid).second)
		{
			return; // a verdict is already on its way
		}
		if (reread)
		{
			// Only a refused quarantine reads again, and only so often: a row that keeps changing waits for a restart.
			int& rereads = m_item_verdict_rereads[uid];
			if (rereads >= item_verdict_rereads_max)
			{
				log::error("item verdict: item uid {} needs another verdict ({}) after {} re-read(s) - held frozen until "
				           "restart",
				           uid, cause, rereads);
				return;
			}
			++rereads;
		}
		log::warning("item verdict: item uid {} frozen ({}); reading every copy", uid, cause);
		world_runtime* const runtime = this;
		// On the writer in queue order: it sees every unit queued before the freeze, and none of the uid after it.
		m_persistence.enqueue(read_job{
			std::string(job_item_verdict),
			[runtime, uid](hb::shared::db::connection& connection) -> persistence_completion
			{
				connection_row_source source(connection);
				item_copies found = load_item_copies(source, uid);
				return [runtime, uid, found = std::move(found)]() { runtime->apply_item_verdict(uid, found); };
			}});
	}

	void world_runtime::apply_item_verdict(std::int64_t uid, const item_copies& found)
	{
		if (found.read_failed)
		{
			log::error("item verdict: the read of item uid {} failed - held frozen until restart", uid);
			return;
		}
		if (found.copies.size() >= 2)
		{
			quarantine_item_copies(uid, found);
			return;
		}
		if (found.copies.empty())
		{
			log::error("item verdict: item uid {} has no live copy in the database (provenance {}); every in-memory "
			           "copy is dropped",
			           uid, found.provenance_holder.has_value() ? static_cast<int>(*found.provenance_holder) : 0);
			drop_item_from_memory(uid, nullptr);
			m_frozen_item_uids.erase(uid);
			m_item_verdict_rereads.erase(uid);
			return;
		}
		// HB-0892: every path that makes a whole item writes its provenance in the same unit, so one copy with none is
		// forged (a row copied under a new id): quarantined and its holder flagged, as a second copy would be.
		if (!found.provenance_holder.has_value() && !whole_adoptable(static_cast<int>(found.item_id)))
		{
			log::warning("item verdict: item uid {} has one copy and no provenance - no path made it; quarantined", uid);
			quarantine_item_copies(uid, found);
			return;
		}
		// D6: one copy is not a dupe. Provenance is pointed at it (or made, origin unknown) and memory ghosts go.
		const item_copy& one = found.copies.front();
		write_unit unit = atomic_unit(unit_item_repair);
		if (!found.provenance_holder.has_value())
		{
			unit.ops.push_back(provenance_row_insert(uid, found.item_id, {}, one.source, unix_time::to_db(unix_time::now_unix_seconds())));
		}
		else if (*found.provenance_holder != one.source)
		{
			unit.ops.push_back(provenance_set_holder(uid, one.source));
		}
		std::vector<std::int64_t> characters;
		if (one.character_id.has_value())
		{
			characters.push_back(*one.character_id);
		}
		enqueue_characters_unit(std::move(unit), characters);
		log::error("item verdict: item uid {} was refused a hand-off but holds one copy ({} row {}) - repaired, not "
		           "flagged",
		           uid, static_cast<int>(one.source), one.row_id);
		drop_item_from_memory(uid, &one);
		m_frozen_item_uids.erase(uid);
		m_item_verdict_rereads.erase(uid);
	}

	void world_runtime::quarantine_item_copies(std::int64_t uid, const item_copies& found)
	{
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		write_unit unit = atomic_unit(unit_item_quarantine);
		// The copies point at provenance: a missing row (an unadopted copy) is made first, of unknown origin.
		if (!found.provenance_holder.has_value())
		{
			unit.ops.push_back(provenance_row_insert(uid, found.item_id, {}, item_holder::quarantined, now));
		}
		else
		{
			unit.ops.push_back(provenance_set_holder(uid, item_holder::quarantined));
		}
		std::vector<std::int64_t> characters;
		std::set<std::pair<std::int64_t, std::optional<std::int64_t>>> flagged;
		for (const item_copy& copy : found.copies)
		{
			const std::int64_t quarantine_id = m_quarantine_ids.take();
			unit.ops.push_back(quarantine_row_insert(quarantine_id, copy.quarantine_values, now));
			write_op removal = copy.source == item_holder::player_items ? item_row_remove(static_cast<std::uint64_t>(copy.row_id))
			                   : copy.source == item_holder::ground_items ? ground_row_remove(copy.row_id)
			                                                              : buyback_row_remove(copy.row_id);
			removal.must_match = true;
			unit.ops.push_back(std::move(removal));
			if (copy.character_id.has_value())
			{
				characters.push_back(*copy.character_id);
			}
			// Every resolved holder once (an account with no character: account storage).
			if (copy.account_id.has_value() && flagged.insert({*copy.account_id, copy.character_id}).second)
			{
				// HB-0886: the holder's session, when one holds it, for "I didn't do this" disputes
				const client_session* holder =
					copy.character_id.has_value() ? find_session_by_character(*copy.character_id) : nullptr;
				const std::optional<std::int64_t> connection_id =
					holder != nullptr && holder->connection_id > 0 ? std::optional<std::int64_t>(holder->connection_id)
					                                               : std::nullopt;
				unit.ops.push_back(flag_event_insert(m_flag_event_ids.take(), *copy.account_id, copy.character_id,
				                                     flag_kind::dupe_quarantine, uid, quarantine_id, connection_id, now));
			}
		}
		world_runtime* const runtime = this;
		unit.on_refused = [runtime, uid]()
		{
			// A row changed under it (a holder deleted): read again, once.
			runtime->m_frozen_item_uids.erase(uid);
			runtime->begin_item_verdict(uid, "a refused quarantine", true);
		};
		enqueue_characters_unit(std::move(unit), characters);
		drop_item_from_memory(uid, nullptr);
		log::warning("item verdict: item uid {} held by {} live copies - every copy quarantined, {} holder(s) flagged",
		             uid, found.copies.size(), flagged.size());
	}

	void world_runtime::drop_item_from_memory(std::int64_t uid, const item_copy* kept)
	{
		const auto guid = static_cast<std::uint64_t>(uid);
		const auto keeps = [kept](item_holder source, std::optional<std::int64_t> character)
		{
			return kept != nullptr && kept->source == source && kept->character_id == character;
		};
		for (client_session& session : m_clients)
		{
			const auto held = find_inventory_item(session, guid);
			if (held != session.inventory.end() && !keeps(item_holder::player_items, session.character_id))
			{
				const bool worn = held->location == location_equipped;
				if (worn)
				{
					unequip_item(session, *held, unequip_cause::removed);
				}
				session.item_affixes.erase(guid);
				session.item_usage_counts.erase(guid);
				session.worn_item_guids.erase(guid);
				session.durability_unsent.erase(guid);
				erase_inventory_item(session, guid, item_departure::removed);
				if (session.entered)
				{
					send_inventory_snapshot(session);
					if (worn)
					{
						broadcast_equipment_change(session);
					}
				}
			}
			if (!keeps(item_holder::buyback_history, session.character_id))
			{
				std::erase_if(session.buyback_pool,
				              [uid](const buyback_pool_row& pooled) { return pooled.item_uid == uid; });
			}
			if (!keeps(item_holder::player_items, session.character_id))
			{
				for (mail_letter_record& letter : session.mail)
				{
					std::erase_if(letter.attachments,
					              [guid](const mail_attachment& attached) { return attached.item.guid == guid; });
				}
			}
		}
		// HB-0896: every warehouse copy, but the one the database holds (a Shared tab row has no character)
		for (auto& [account_id, held] : m_warehouses)
		{
			held.for_each_list([&](std::vector<warehouse_row>& rows, std::optional<std::int64_t> character)
			{
				if (!keeps(item_holder::player_items, character))
				{
					std::erase_if(rows, [guid](const warehouse_row& row) { return row.item.guid == guid; });
				}
			});
		}
		// Every ground copy, not only the one the uid index names: the kept one is the database's row.
		std::vector<std::uint32_t> ground_copies;
		for (const ground_item& item : m_ground_items)
		{
			const bool kept_row = kept != nullptr && kept->source == item_holder::ground_items &&
			                      kept->row_id == static_cast<std::int64_t>(item.instance_id);
			if (item.item_uid == uid && !kept_row)
			{
				ground_copies.push_back(item.instance_id);
			}
		}
		for (const std::uint32_t instance_id : ground_copies)
		{
			forget_ground_item(instance_id);
			broadcast_ground_item_vanished(instance_id);
		}
		const auto kept_instance = kept != nullptr && kept->source == item_holder::ground_items
		                               ? static_cast<std::uint32_t>(kept->row_id)
		                               : std::uint32_t{0};
		if (kept_instance != 0 && std::ranges::any_of(m_ground_items, [kept_instance](const ground_item& item)
		                                              { return item.instance_id == kept_instance; }))
		{
			m_ground_item_uids[uid] = kept_instance;
		}
	}

	void world_runtime::check_entry_items(client_session& session, const item_presence& presence, write_unit& fixups)
	{
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		const auto count_of = [](const std::map<std::int64_t, int>& counts, std::int64_t uid)
		{
			const auto found = counts.find(uid);
			return found == counts.end() ? 0 : found->second;
		};
		std::vector<std::int64_t> contested;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (!is_whole_held(session, item))
			{
				continue;
			}
			const auto uid = static_cast<std::int64_t>(item.guid);
			const auto provenance = presence.provenance.find(uid);
			const int live = 1 + count_of(presence.ground_rows, uid) + count_of(presence.buyback_rows, uid);
			const bool unrecorded = provenance == presence.provenance.end();
			if (live >= 2 || m_ground_item_uids.contains(uid) ||
			    (!unrecorded && provenance->second != item_holder::player_items))
			{
				contested.push_back(uid);
			}
			else if (unrecorded && whole_adoptable(static_cast<int>(item.item_id)))
			{
				// D5, only while a refused boot left a type made whole unrecorded: origin unknown
				fixups.ops.push_back(provenance_row_insert(uid, item.item_id, {}, item_holder::player_items, now));
				log::warning("item provenance: character {} item guid {} had none - adopted, origin unknown",
				             session.character_id, uid);
			}
			else if (unrecorded)
			{
				// HB-0892: a whole row no path recorded is a forged copy; the verdict quarantines it
				contested.push_back(uid);
			}
		}
		std::set<std::int64_t> adopted_pool_uids;
		for (buyback_pool_row& pooled : session.buyback_pool)
		{
			const item_definition* def = m_items.definition_of(pooled.item_id);
			if (def == nullptr || !is_whole(*def, pooled.affix.has_value()))
			{
				continue;
			}
			if (!pooled.item_uid.has_value())
			{
				// A row sold before ids were kept: its id now, provenance first (the buy-back row's key points at it).
				// Left open (HB-0892): legacy rows still exist, so a forged row with no id is adopted here too.
				pooled.item_uid = m_item_guids.take();
				adopted_pool_uids.insert(*pooled.item_uid);
				fixups.ops.push_back(provenance_row_insert(*pooled.item_uid, pooled.item_id, {}, item_holder::buyback_history, now));
				fixups.ops.push_back(buyback_row_update(pooled.id, {{std::string(item_uid_column), *pooled.item_uid}}));
				continue;
			}
			const std::int64_t uid = *pooled.item_uid;
			const auto provenance = presence.provenance.find(uid);
			const int live = count_of(presence.buyback_rows, uid) + count_of(presence.ground_rows, uid) +
			                 (presence.bag_rows.contains(uid) ? 1 : 0);
			if (live >= 2 || m_ground_item_uids.contains(uid) || provenance == presence.provenance.end() ||
			    provenance->second != item_holder::buyback_history)
			{
				contested.push_back(uid);
			}
		}
		for (const std::int64_t uid : contested)
		{
			begin_item_verdict(uid, "a world entry");
		}
		// After the checks (the rows they mint already carry provenance), and never a contested id
		split_whole_bag_rows(session, fixups);
		split_whole_pool_rows(session, fixups, adopted_pool_uids);
	}

	void world_runtime::quarantine_extra_units(write_unit& unit, hb::shared::db::fields copy, std::int64_t item_id,
	                                           std::optional<std::int64_t> account_id,
	                                           std::optional<std::int64_t> character_id)
	{
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		const std::int64_t uid = m_item_guids.take();
		const std::int64_t quarantine_id = m_quarantine_ids.take();
		const auto cell = [](const std::optional<std::int64_t>& held)
		{ return held.has_value() ? hb::shared::db::value{*held} : hb::shared::db::value{nullptr}; };
		copy["item_id"] = item_id;
		copy[std::string(item_uid_column)] = uid;
		copy["account_id"] = cell(account_id);
		copy["character_id"] = cell(character_id);
		unit.ops.push_back(provenance_row_insert(uid, item_id, {}, item_holder::quarantined, now));
		unit.ops.push_back(quarantine_row_insert(quarantine_id, std::move(copy), now));
		if (account_id.has_value())
		{
			const client_session* holder = character_id.has_value() ? find_session_by_character(*character_id) : nullptr;
			const std::optional<std::int64_t> connection_id =
				holder != nullptr && holder->connection_id > 0 ? std::optional<std::int64_t>(holder->connection_id)
				                                               : std::nullopt;
			unit.ops.push_back(flag_event_insert(m_flag_event_ids.take(), *account_id, character_id,
			                                     flag_kind::dupe_quarantine, uid, quarantine_id, connection_id, now));
		}
	}

	void world_runtime::quarantine_unrecorded_ground_row(write_unit& unit, const ground_item& item)
	{
		hb::shared::db::fields copy = ground_quarantine_fields(item, item.quantity);
		quarantine_extra_units(unit, std::move(copy), item.item_id, std::nullopt, std::nullopt);
		write_op removal = ground_row_remove(static_cast<std::int64_t>(item.instance_id));
		removal.must_match = true;
		unit.ops.push_back(std::move(removal));
	}

	hb::shared::db::fields world_runtime::ground_quarantine_fields(const ground_item& item, int quantity)
	{
		hb::shared::db::fields copy{
			{"source_kind", static_cast<std::int64_t>(item_holder::ground_items)},
			{"source_row_id", static_cast<std::int64_t>(item.instance_id)},
			{"color_id", static_cast<std::int64_t>(item.color_id)},
			{"quantity", static_cast<std::int64_t>(quantity)},
			{"current_durability", item.current_durability.has_value()
			                           ? hb::shared::db::value{static_cast<std::int64_t>(*item.current_durability)}
			                           : hb::shared::db::value{nullptr}},
			{"map_id", item.map_id},
			{"x", static_cast<std::int64_t>(item.x)},
			{"y", static_cast<std::int64_t>(item.y)}};
		add_affix_fields(copy, item.affix);
		return copy;
	}

	bool world_runtime::ground_row_legacy(const ground_item& item) const
	{
		return !item.affix.has_value() && (m_whole_since_boot.contains(item.item_id) || whole_adoptable(item.item_id));
	}

	void world_runtime::split_whole_ground_rows()
	{
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		std::size_t split = 0;
		std::size_t forged = 0;
		const std::size_t loaded = m_ground_items.size(); // the copies appended below are one unit each already
		for (std::size_t index = 0; index < loaded; ++index)
		{
			const item_definition* def = m_items.definition_of(m_ground_items[index].item_id);
			if (def == nullptr || !is_whole(*def, m_ground_items[index].affix.has_value()) ||
			    m_ground_items[index].quantity <= 1)
			{
				continue;
			}
			const ground_item original = m_ground_items[index];
			const bool legacy = ground_row_legacy(original);
			if (!legacy && !original.item_uid.has_value())
			{
				continue; // no id and no path made it: the adoption below quarantines the whole row
			}
			write_unit unit = atomic_unit(unit_ground_adoption);
			m_ground_items[index].quantity = 1;
			unit.ops.push_back(ground_row_update(static_cast<std::int64_t>(original.instance_id), {{"quantity", std::int64_t{1}}}));
			if (!legacy)
			{
				// HB-0892: the id keeps its one unit; the rest no path made
				quarantine_extra_units(unit, ground_quarantine_fields(original, original.quantity - 1), original.item_id,
				                       std::nullopt, std::nullopt);
				m_persistence.enqueue(std::move(unit));
				++forged;
				continue;
			}
			int top_z = original.z;
			for (const ground_item& existing : m_ground_items)
			{
				if (existing.map_id == original.map_id && existing.x == original.x && existing.y == original.y)
				{
					top_z = std::max(top_z, existing.z);
				}
			}
			// A stack of a type made whole at this boot: each other unit its own row on the same tile with a fresh id
			// (its provenance first). The tile may stand over its cap until they are picked up: no unit is dropped.
			for (int extra = 1; extra < original.quantity; ++extra)
			{
				ground_item copy = original;
				copy.instance_id = m_next_ground_item_id++;
				copy.z = ++top_z;
				copy.quantity = 1;
				copy.item_uid = m_item_guids.take();
				unit.ops.push_back(provenance_row_insert(*copy.item_uid, copy.item_id, {}, item_holder::ground_items, now));
				hb::shared::db::fields values = ground_row_fields(copy);
				values[std::string(item_uid_column)] = *copy.item_uid;
				unit.ops.push_back(ground_row_insert(static_cast<std::int64_t>(copy.instance_id), std::move(values)));
				m_ground_item_uids[*copy.item_uid] = copy.instance_id;
				m_ground_items.push_back(std::move(copy));
			}
			m_persistence.enqueue(std::move(unit));
			++split;
		}
		if (split > 0)
		{
			log::warning("item provenance: {} ground stack(s) of a type made whole held more than one unit - split, one "
			             "row and id each", split);
		}
		if (forged > 0)
		{
			log::warning("item provenance: {} whole ground row(s) held more than one unit - the extra units quarantined",
			             forged);
		}
	}

	void world_runtime::split_whole_bag_rows(client_session& session, write_unit& fixups)
	{
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		std::vector<std::uint64_t> stacked;
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.quantity > 1 && is_whole_held(session, item) && !item_frozen(static_cast<std::int64_t>(item.guid)))
			{
				stacked.push_back(item.guid);
			}
		}
		for (const std::uint64_t guid : stacked)
		{
			const hb::shared::net::inventory_item held = *find_inventory_item(session, guid);
			const item_definition& def = *m_items.definition_of(static_cast<int>(held.item_id));
			const int extra = static_cast<int>(held.quantity) - 1;
			const bool affixed = session.item_affixes.contains(guid);
			if (affixed || !whole_adoptable(def.id))
			{
				// HB-0892: the row's id keeps one unit; the rest no path made (the boot split every type it made whole)
				hb::shared::db::fields copy{{"source_kind", static_cast<std::int64_t>(item_holder::player_items)},
				                            {"source_row_id", static_cast<std::int64_t>(guid)},
				                            {"color_id", static_cast<std::int64_t>(held.color_id)},
				                            {"quantity", static_cast<std::int64_t>(extra)},
				                            {"current_durability", static_cast<std::int64_t>(held.current_durability)},
				                            {"is_soulbound", static_cast<std::int64_t>(held.is_soulbound)},
				                            {"location", static_cast<std::int64_t>(held.location)},
				                            {"worn_slot", static_cast<std::int64_t>(held.worn_slot)},
				                            {"obtained_when", now}}; // the row's own time is not held in memory
				add_affix_fields(copy, affixed ? std::optional<hb::shared::game::item_affix_roll>(session.item_affixes.at(guid))
				                               : std::nullopt);
				quarantine_extra_units(fixups, std::move(copy), def.id, session.account_id, session.character_id);
				find_inventory_item(session, guid)->quantity = 1;
				fixups.ops.push_back(item_row_update(guid, {{"quantity", std::int64_t{1}}, {"last_updated", now}}));
				log::warning("item provenance: character {} whole row guid {} held {} unit(s) - {} quarantined, the holder "
				             "flagged", session.character_id, guid, held.quantity, extra);
				continue;
			}
			// each other unit its own row and id (a mint writes its provenance), up to the rows the snapshot carries
			const int minted = mint_item_rows(session, def, extra, extra, held.current_durability, m_item_guids,
			                                  unix_time::now_unix_seconds(), fixups, item_origin::loaded,
			                                  held.is_soulbound != 0, held.color_id, std::nullopt, {});
			const int kept = 1 + (extra - minted);
			find_inventory_item(session, guid)->quantity = static_cast<std::uint32_t>(kept);
			fixups.ops.push_back(item_row_update(guid, {{"quantity", static_cast<std::int64_t>(kept)}, {"last_updated", now}}));
			if (kept > 1)
			{
				log::error("item provenance: character {} whole row guid {} keeps {} unit(s) under one id - the bag has no "
				           "room to split it (split again at the next entry)",
				           session.character_id, guid, kept);
			}
		}
	}

	void world_runtime::split_whole_pool_rows(client_session& session, write_unit& fixups,
	                                          const std::set<std::int64_t>& adopted_now)
	{
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		const std::size_t loaded = session.buyback_pool.size();
		for (std::size_t index = 0; index < loaded; ++index)
		{
			const buyback_pool_row original = session.buyback_pool[index];
			const item_definition* def = m_items.definition_of(original.item_id);
			if (def == nullptr || !is_whole(*def, original.affix.has_value()) || original.quantity <= 1 ||
			    !original.item_uid.has_value() || item_frozen(*original.item_uid))
			{
				continue;
			}
			// the sale's value shared per unit, the rounding left on the row that keeps the id
			const int unit_value = original.sale_value / original.quantity;
			const int extra = original.quantity - 1;
			// HB-0892: a pool row with an id was sold as one unit. A legacy row given its id at this entry (adopted_now)
			// or a type a refused boot left unrecorded splits as before; any other row's extra units are forged
			const bool legacy = !original.affix.has_value() && whole_adoptable(original.item_id);
			if (!legacy && !adopted_now.contains(*original.item_uid))
			{
				hb::shared::db::fields copy{{"source_kind", static_cast<std::int64_t>(item_holder::buyback_history)},
				                            {"source_row_id", original.id},
				                            {"color_id", static_cast<std::int64_t>(original.color_id)},
				                            {"quantity", static_cast<std::int64_t>(extra)},
				                            {"current_durability", original.current_durability.has_value()
				                                                       ? hb::shared::db::value{static_cast<std::int64_t>(
				                                                             *original.current_durability)}
				                                                       : hb::shared::db::value{nullptr}},
				                            {"is_soulbound", std::int64_t{original.is_soulbound ? 1 : 0}},
				                            {"shop_id", static_cast<std::int64_t>(original.shop_id)},
				                            {"sale_value", static_cast<std::int64_t>(unit_value * extra)}};
				add_affix_fields(copy, original.affix);
				quarantine_extra_units(fixups, std::move(copy), original.item_id, session.account_id, session.character_id);
				log::warning("item provenance: character {} buy-back row {} held {} whole units - {} quarantined, the "
				             "holder flagged", session.character_id, original.id, original.quantity, extra);
			}
			else
			{
				for (int unit = 1; unit < original.quantity; ++unit)
				{
					buyback_pool_row copy = original;
					copy.id = m_buyback_ids.take();
					copy.quantity = 1;
					copy.sale_value = unit_value;
					copy.item_uid = m_item_guids.take();
					fixups.ops.push_back(provenance_row_insert(*copy.item_uid, copy.item_id, {}, item_holder::buyback_history, now));
					hb::shared::db::fields values = buyback_row_fields(session, copy);
					values[std::string(item_uid_column)] = *copy.item_uid;
					fixups.ops.push_back(buyback_row_insert(copy.id, std::move(values)));
					session.buyback_pool.push_back(std::move(copy));
				}
				log::warning("item provenance: character {} buy-back row {} held {} whole units - split, one row and id each",
				             session.character_id, original.id, original.quantity);
			}
			buyback_pool_row& kept = session.buyback_pool[index];
			kept.quantity = 1;
			kept.sale_value = original.sale_value - unit_value * extra;
			fixups.ops.push_back(buyback_row_update(kept.id, {{"quantity", std::int64_t{1}},
			                                                   {"sale_value", static_cast<std::int64_t>(kept.sale_value)}}));
		}
	}

	void world_runtime::adopt_ground_items()
	{
		split_whole_ground_rows();
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		std::size_t adopted = 0;
		std::vector<std::uint32_t> forged;
		for (ground_item& item : m_ground_items)
		{
			const item_definition* def = m_items.definition_of(item.item_id);
			if (item.item_uid.has_value() || def == nullptr || !is_whole(*def, item.affix.has_value()))
			{
				continue;
			}
			write_unit unit = atomic_unit(unit_ground_adoption);
			if (!ground_row_legacy(item))
			{
				// HB-0892: whole before this boot and no id - no path made it
				quarantine_unrecorded_ground_row(unit, item);
				m_persistence.enqueue(std::move(unit));
				forged.push_back(item.instance_id);
				continue;
			}
			item.item_uid = m_item_guids.take();
			unit.ops.push_back(provenance_row_insert(*item.item_uid, item.item_id, {}, item_holder::ground_items, now));
			unit.ops.push_back(ground_row_update(static_cast<std::int64_t>(item.instance_id),
			                                     {{std::string(item_uid_column), *item.item_uid}}));
			m_persistence.enqueue(std::move(unit));
			m_ground_item_uids[*item.item_uid] = item.instance_id;
			++adopted;
		}
		for (const std::uint32_t instance_id : forged)
		{
			forget_ground_item(instance_id);
		}
		if (adopted > 0)
		{
			log::warning("item provenance: {} ground item(s) of a type made whole had no id - adopted, origin unknown",
			             adopted);
		}
		if (!forged.empty())
		{
			log::warning("item provenance: {} whole ground item(s) had no id and no path made them - quarantined",
			             forged.size());
		}
	}

	world_runtime::bag_copy world_runtime::bag_copy_of(const client_session& session,
	                                                   const hb::shared::net::inventory_item& item) const
	{
		bag_copy copy;
		copy.item = item;
		copy.affix = item_affix_of(session, item.guid);
		const auto used = session.item_usage_counts.find(item.guid);
		copy.usage_count = used != session.item_usage_counts.end() ? used->second : 0;
		return copy;
	}

	void world_runtime::restore_bag_copy(std::int64_t character_id, const bag_copy& copy, write_unit& fix)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return; // offline: the next load reads the row the database kept
		}
		const auto held = find_inventory_item(*session, copy.item.guid);
		if (held != session->inventory.end())
		{
			held->quantity = copy.item.quantity; // a split took part of it: the row never lost that part
		}
		else
		{
			hb::shared::net::inventory_item item = copy.item;
			if (item.location == location_equipped)
			{
				// back into the bag, not onto the body: the row is told so (the database still holds it worn)
				item.location = location_inventory;
				item.worn_slot = 0;
				fix.ops.push_back(item_row_update(item.guid, {{"location", static_cast<std::int64_t>(location_inventory)},
				                                              {"worn_slot", std::int64_t{0}},
				                                              {"last_updated", unix_time::to_db(unix_time::now_unix_seconds())}}));
			}
			if (copy.affix.has_value())
			{
				session->item_affixes[item.guid] = *copy.affix;
			}
			if (copy.usage_count != 0)
			{
				session->item_usage_counts[item.guid] = copy.usage_count;
			}
			enlist_inventory_item(*session, item, item_origin::loaded);
		}
		if (session->entered)
		{
			send_inventory_snapshot(*session);
		}
	}

	void world_runtime::withdraw_granted_rows(std::int64_t character_id, int item_id,
	                                          const std::unordered_map<std::uint64_t, std::int64_t>& before, write_unit& fix)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return; // offline: the rows never landed, and the leave wrote none of them
		}
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		for (const auto& [guid, quantity] : row_quantities(session->inventory, item_id))
		{
			const auto was = before.find(guid);
			if (was == before.end())
			{
				// minted by the refused unit: its insert never landed
				session->item_affixes.erase(guid);
				session->item_usage_counts.erase(guid);
				erase_inventory_item(*session, guid, item_departure::removed);
			}
			else if (quantity > was->second)
			{
				find_inventory_item(*session, guid)->quantity = static_cast<std::uint32_t>(was->second);
				fix.ops.push_back(item_row_update(guid, {{"quantity", was->second}, {"last_updated", now}}));
			}
		}
		if (session->entered)
		{
			send_inventory_snapshot(*session);
		}
	}

	persistence_completion world_runtime::drop_undo(std::int64_t dropper, std::uint32_t placed, bag_copy kept)
	{
		world_runtime* const runtime = this;
		return [runtime, dropper, placed, kept = std::move(kept)]()
		{
			write_unit fix = atomic_unit(unit_drop);
			runtime->forget_ground_item(placed);
			runtime->broadcast_ground_item_vanished(placed);
			runtime->restore_bag_copy(dropper, kept, fix);
			runtime->enqueue_player_unit(dropper, std::move(fix));
		};
	}

	void world_runtime::restore_ground_copy(const ground_item& original)
	{
		const auto found = std::ranges::find_if(m_ground_items, [&original](const ground_item& item)
		                                        { return item.instance_id == original.instance_id; });
		if (found != m_ground_items.end())
		{
			// a remainder re-numbered by the refused unit: that id never landed
			if (found->item_uid.has_value() && found->item_uid != original.item_uid)
			{
				const auto indexed = m_ground_item_uids.find(*found->item_uid);
				if (indexed != m_ground_item_uids.end() && indexed->second == original.instance_id)
				{
					m_ground_item_uids.erase(indexed);
				}
			}
			*found = original;
		}
		else
		{
			m_ground_items.push_back(original);
		}
		if (original.item_uid.has_value())
		{
			m_ground_item_uids[*original.item_uid] = original.instance_id;
		}
		// observers forget the id, then the reconcile shows it again as it stands
		broadcast_ground_item_vanished(original.instance_id);
		for (client_session& observer : m_clients)
		{
			if (observer.entered && observer.map_id == original.map_id)
			{
				stream_ground_items(observer, 0);
			}
		}
	}

	void world_runtime::enqueue_characters_unit(write_unit unit, const std::vector<std::int64_t>& characters)
	{
		if (unit.ops.empty())
		{
			return;
		}
		const std::uint64_t serial = ++m_write_serial;
		for (const std::int64_t character : characters)
		{
			m_character_last_write[character] = serial;
		}
		m_persistence.enqueue(std::move(unit));
	}

} // namespace hb::server
