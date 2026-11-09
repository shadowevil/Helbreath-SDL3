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

// HB-0885: whole items keep one identity (item_provenance), every hand-off moves its holder by compare-and-swap, and
// two live copies of one identity are pulled out of play silently into item_quarantine with every holder flagged.
// HB-0898: that identity is the uiid, apart from the row id: every row holding the item links to its provenance row.

namespace hb::server
{

	namespace unix_time = hb::shared::util;

	namespace
	{
		[[nodiscard]] std::uint32_t uiid_value(item_uiid uiid)
		{
			return static_cast<std::uint32_t>(uiid);
		}

		[[nodiscard]] hb::shared::db::value cell_of(const std::optional<std::int64_t>& held)
		{
			return held.has_value() ? hb::shared::db::value{*held} : hb::shared::db::value{nullptr};
		}

		// a template: the session type is private to world_runtime
		template <typename Session>
		[[nodiscard]] std::optional<std::int64_t> connection_of(const Session* holder)
		{
			return holder != nullptr && holder->connection_id > 0 ? std::optional<std::int64_t>(holder->connection_id)
			                                                      : std::nullopt;
		}
	} // namespace

	bool world_runtime::is_whole_held(const client_session& session, const hb::shared::net::inventory_item& item) const
	{
		const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
		return def != nullptr && is_whole(*def, session.item_affixes.contains(item.id));
	}

	std::optional<item_uiid> world_runtime::mint_whole_identity(write_unit& unit, std::int64_t item_id,
	                                                            const item_creation& creation, item_holder holder,
	                                                            std::int64_t now)
	{
		return mint_whole_identity(m_item_ids, unit, item_id, creation, holder, now);
	}

	std::optional<item_uiid> world_runtime::mint_whole_identity(item_id_sequences& ids, write_unit& unit,
	                                                            std::int64_t item_id, const item_creation& creation,
	                                                            item_holder holder, std::int64_t now)
	{
		const std::optional<item_uiid> uiid = ids.take_uiid();
		if (uiid.has_value())
		{
			unit.ops.push_back(provenance_row_insert(*uiid, item_id, creation, holder, now));
		}
		return uiid;
	}

	bool world_runtime::check_link_rule(const item_definition& def, bool affixed, item_uiid link, std::int64_t row_id)
	{
		const bool whole = is_whole(def, affixed);
		const bool linked = link != item_uiid::none;
		if (whole == linked)
		{
			return true;
		}
		log::error("item rows: row {} of item {} {} (uiid {}) - refused", row_id, def.id,
		           whole ? "is whole and has no provenance" : "is a stack and links to provenance", uiid_value(link));
		return false;
	}

	bool world_runtime::queue_item_row_insert(write_unit& unit, const item_definition& def, bool affixed,
	                                          std::int64_t row_id, item_uiid link, hb::shared::db::fields values)
	{
		if (!check_link_rule(def, affixed, link, row_id))
		{
			return false;
		}
		unit.ops.push_back(item_row_insert(row_id, link, std::move(values)));
		return true;
	}

	bool world_runtime::queue_item_row_link(write_unit& unit, const item_definition& def, bool affixed,
	                                        std::uint64_t row_id, item_uiid link)
	{
		if (!check_link_rule(def, affixed, link, static_cast<std::int64_t>(row_id)))
		{
			return false;
		}
		unit.ops.push_back(item_row_link(row_id, link));
		return true;
	}

	void world_runtime::queue_whole_item_destroyed(write_unit& unit, item_uiid uiid, const item_definition& def,
	                                               bool affixed, item_holder expected)
	{
		if (!is_whole(def, affixed) || uiid == item_uiid::none)
		{
			return;
		}
		const bool equipment = def.equip_position != static_cast<int>(hb::shared::game::equip_position::none);
		unit.ops.push_back(equipment ? provenance_destroyed(uiid, expected) : provenance_row_remove(uiid, expected));
		// HB-0898: an undetected copy still linking it makes the key refuse the removal, and with it the whole unit,
		// after memory spent the item: the refusal sends the uiid to the verdict, which quarantines every copy the
		// database still holds (the spent one included) and drops the ghosts from memory.
		unit.atomic = true;
		watch_handoff(unit, uiid);
	}

	bool world_runtime::item_frozen(item_uiid uiid) const
	{
		return uiid != item_uiid::none && m_frozen_item_uiids.contains(uiid);
	}

	void world_runtime::watch_handoff(write_unit& unit, item_uiid uiid)
	{
		world_runtime* const runtime = this;
		persistence_completion earlier = std::move(unit.on_refused);
		unit.on_refused = [runtime, uiid, earlier]()
		{
			if (earlier)
			{
				earlier();
			}
			runtime->begin_item_verdict(uiid, "a refused hand-off");
		};
	}

	void world_runtime::begin_item_verdict(item_uiid uiid, std::string_view cause, bool reread)
	{
		if (uiid == item_uiid::none || !m_frozen_item_uiids.insert(uiid).second)
		{
			return; // a stack has no verdict; or one is already on its way
		}
		if (reread)
		{
			// Only a refused quarantine reads again, and only so often: a row that keeps changing waits for a restart.
			int& rereads = m_item_verdict_rereads[uiid];
			if (rereads >= item_verdict_rereads_max)
			{
				log::error("item verdict: item uiid {} needs another verdict ({}) after {} re-read(s) - held frozen until "
				           "restart",
				           uiid_value(uiid), cause, rereads);
				return;
			}
			++rereads;
		}
		log::warning("item verdict: item uiid {} frozen ({}); reading every copy", uiid_value(uiid), cause);
		world_runtime* const runtime = this;
		// On the writer in queue order: it sees every unit queued before the freeze, and none of the uiid after it.
		m_persistence.enqueue(read_job{
			std::string(job_item_verdict),
			[runtime, uiid](hb::shared::db::connection& connection) -> persistence_completion
			{
				connection_row_source source(connection);
				item_copies found = load_item_copies(source, uiid);
				return [runtime, uiid, found = std::move(found)]() { runtime->apply_item_verdict(uiid, found); };
			}});
	}

	void world_runtime::apply_item_verdict(item_uiid uiid, const item_copies& found)
	{
		if (found.read_failed)
		{
			log::error("item verdict: the read of item uiid {} failed - held frozen until restart", uiid_value(uiid));
			return;
		}
		if (found.copies.size() >= 2)
		{
			quarantine_item_copies(uiid, found);
			return;
		}
		if (found.copies.empty())
		{
			log::error("item verdict: item uiid {} has no live copy in the database (provenance {}); every in-memory "
			           "copy is dropped",
			           uiid_value(uiid),
			           found.provenance_holder.has_value() ? static_cast<int>(*found.provenance_holder) : 0);
			drop_item_from_memory(uiid, nullptr);
			m_frozen_item_uiids.erase(uiid);
			m_item_verdict_rereads.erase(uiid);
			return;
		}
		// HB-0892: every path that makes a whole item writes its provenance in the same unit, so one copy with none is
		// forged: quarantined and its holder flagged, as a second copy would be. (HB-0898: a link's key makes a copy
		// with no provenance row unreachable; the branch stays for a database that lost its keys.)
		if (!found.provenance_holder.has_value() && !whole_adoptable(static_cast<int>(found.item_id)))
		{
			log::warning("item verdict: item uiid {} has one copy and no provenance - no path made it; quarantined",
			             uiid_value(uiid));
			quarantine_item_copies(uiid, found);
			return;
		}
		// D6: one copy is not a dupe. Provenance is pointed at it (or made, origin unknown) and memory ghosts go.
		const item_copy& one = found.copies.front();
		write_unit unit = atomic_unit(unit_item_repair);
		if (!found.provenance_holder.has_value())
		{
			unit.ops.push_back(
				provenance_row_insert(uiid, found.item_id, {}, one.source, unix_time::to_db(unix_time::now_unix_seconds())));
		}
		else if (*found.provenance_holder != one.source)
		{
			unit.ops.push_back(provenance_set_holder(uiid, one.source));
		}
		std::vector<std::int64_t> characters;
		if (one.character_id.has_value())
		{
			characters.push_back(*one.character_id);
		}
		enqueue_characters_unit(std::move(unit), characters);
		log::error("item verdict: item uiid {} was refused a hand-off but holds one copy ({} row {}) - repaired, not "
		           "flagged",
		           uiid_value(uiid), static_cast<int>(one.source), one.row_id);
		drop_item_from_memory(uiid, &one);
		m_frozen_item_uiids.erase(uiid);
		m_item_verdict_rereads.erase(uiid);
	}

	void world_runtime::quarantine_item_copies(item_uiid uiid, const item_copies& found)
	{
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		write_unit unit = atomic_unit(unit_item_quarantine);
		// The copies point at provenance: a missing row (an unadopted copy) is made first, of unknown origin.
		if (!found.provenance_holder.has_value())
		{
			unit.ops.push_back(provenance_row_insert(uiid, found.item_id, {}, item_holder::quarantined, now));
		}
		else
		{
			unit.ops.push_back(provenance_set_holder(uiid, item_holder::quarantined));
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
				unit.ops.push_back(flag_event_insert(m_flag_event_ids.take(), *copy.account_id, copy.character_id,
				                                     flag_kind::dupe_quarantine, uiid, quarantine_id,
				                                     connection_of(holder), now));
			}
		}
		world_runtime* const runtime = this;
		unit.on_refused = [runtime, uiid]()
		{
			// A row changed under it (a holder deleted): read again, once.
			runtime->m_frozen_item_uiids.erase(uiid);
			runtime->begin_item_verdict(uiid, "a refused quarantine", true);
		};
		enqueue_characters_unit(std::move(unit), characters);
		drop_item_from_memory(uiid, nullptr);
		log::warning("item verdict: item uiid {} held by {} live copies - every copy quarantined, {} holder(s) flagged",
		             uiid_value(uiid), found.copies.size(), flagged.size());
	}

	void world_runtime::drop_item_from_memory(item_uiid uiid, const item_copy* kept)
	{
		// The database's one copy, by its source and row: every other in-memory copy of the uiid goes.
		const auto keeps = [kept](item_holder source, std::int64_t row_id)
		{
			return kept != nullptr && kept->source == source && kept->row_id == row_id;
		};
		for (client_session& session : m_clients)
		{
			std::vector<std::uint64_t> held_rows;
			for (const hb::shared::net::inventory_item& owned : session.inventory)
			{
				if (uiid_of(owned) == uiid && !keeps(item_holder::player_items, static_cast<std::int64_t>(owned.id)))
				{
					held_rows.push_back(owned.id);
				}
			}
			bool any_worn = false;
			for (const std::uint64_t row_id : held_rows)
			{
				const auto held = find_inventory_item(session, row_id);
				const bool worn = held->location == location_equipped;
				if (worn)
				{
					unequip_item(session, *held, unequip_cause::removed);
					any_worn = true;
				}
				session.item_affixes.erase(row_id);
				session.item_usage_counts.erase(row_id);
				session.worn_item_row_ids.erase(row_id);
				session.durability_unsent.erase(row_id);
				erase_inventory_item(session, row_id, item_departure::removed);
			}
			if (!held_rows.empty() && session.entered)
			{
				send_inventory_snapshot(session);
				if (any_worn)
				{
					broadcast_equipment_change(session);
				}
			}
			std::erase_if(session.buyback_pool, [&keeps, uiid](const buyback_pool_row& pooled)
			              { return pooled.uiid == uiid && !keeps(item_holder::buyback_history, pooled.id); });
			for (mail_letter_record& letter : session.mail)
			{
				std::erase_if(letter.attachments, [&keeps, uiid](const mail_attachment& attached)
				              {
					              return uiid_of(attached.item) == uiid &&
					                     !keeps(item_holder::player_items, static_cast<std::int64_t>(attached.item.id));
				              });
			}
		}
		// HB-0896: every warehouse copy, but the one the database holds
		for (auto& [account_id, held] : m_warehouses)
		{
			held.for_each_list([&](std::vector<warehouse_row>& rows, std::optional<std::int64_t>)
			{
				std::erase_if(rows, [&keeps, uiid](const warehouse_row& row)
				              {
					              return uiid_of(row.item) == uiid &&
					                     !keeps(item_holder::player_items, static_cast<std::int64_t>(row.item.id));
				              });
			});
		}
		// Every ground copy, not only the one the uiid index names: the kept one is the database's row.
		std::vector<std::uint32_t> ground_copies;
		for (const ground_item& item : m_ground_items)
		{
			if (item.uiid == uiid && !keeps(item_holder::ground_items, static_cast<std::int64_t>(item.instance_id)))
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
			m_ground_item_uiids[uiid] = kept_instance;
		}
	}

	void world_runtime::check_entry_items(client_session& session, const item_presence& presence, write_unit& fixups)
	{
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		const auto count_of = [](const std::map<item_uiid, int>& counts, item_uiid uiid)
		{
			const auto found = counts.find(uiid);
			return found == counts.end() ? 0 : found->second;
		};
		const auto live_of = [&presence, &count_of](item_uiid uiid)
		{
			return count_of(presence.bag_rows, uiid) + count_of(presence.ground_rows, uiid) +
			       count_of(presence.buyback_rows, uiid);
		};
		std::vector<item_uiid> contested;
		std::vector<std::uint64_t> forged_rows;
		for (hb::shared::net::inventory_item& item : session.inventory)
		{
			if (!is_whole_held(session, item))
			{
				continue;
			}
			const item_uiid uiid = uiid_of(item);
			if (uiid == item_uiid::none)
			{
				if (whole_adoptable(static_cast<int>(item.item_id)))
				{
					// D5, only while a refused boot left a type made whole unrecorded: origin unknown, linked now
					const std::optional<item_uiid> minted =
						mint_whole_identity(fixups, item.item_id, {}, item_holder::player_items, now);
					if (minted.has_value())
					{
						const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
						const bool affixed = session.item_affixes.contains(item.id);
						if (def == nullptr || !queue_item_row_link(fixups, *def, affixed, item.id, *minted))
						{
							continue; // refused (logged): the row stays as it was
						}
						// its script instance was built under the stack key at the enlist: built again under the uiid
						const std::uint64_t enlisted_key = script_key_of(item);
						item.uiid = uiid_value(*minted);
						if (session.item_scripts != nullptr)
						{
							session.item_scripts->destroy_item(enlisted_key);
							session.item_scripts->build_item(script_key_of(item), static_cast<int>(item.item_id));
						}
						log::warning("item provenance: character {} item row {} had none - adopted as uiid {}, origin "
						             "unknown",
						             session.character_id, item.id, uiid_value(*minted));
					}
				}
				else
				{
					forged_rows.push_back(item.id); // HB-0892: a whole row no path recorded is a forged copy
				}
				continue;
			}
			const auto provenance = presence.provenance.find(uiid);
			if (live_of(uiid) >= 2 || m_ground_item_uiids.contains(uiid) || provenance == presence.provenance.end() ||
			    provenance->second != item_holder::player_items)
			{
				contested.push_back(uiid);
			}
		}
		for (const std::uint64_t row_id : forged_rows)
		{
			quarantine_unlinked_bag_row(session, row_id, fixups);
		}
		std::set<item_uiid> adopted_pool_uiids;
		std::vector<std::int64_t> forged_pool_rows;
		for (buyback_pool_row& pooled : session.buyback_pool)
		{
			const item_definition* def = m_items.definition_of(pooled.item_id);
			if (def == nullptr || !is_whole(*def, pooled.affix.has_value()))
			{
				continue;
			}
			if (pooled.uiid == item_uiid::none && m_buyback_legacy_dropped && !whole_adoptable(pooled.item_id))
			{
				forged_pool_rows.push_back(pooled.id); // HB-0894: every legacy row is gone now, so this one is forged
				continue;
			}
			if (pooled.uiid == item_uiid::none)
			{
				// A row sold before ids were kept: its uiid now, provenance first (the buy-back row's key points at it).
				// HB-0894: only until the migration has deleted every legacy row (m_buyback_legacy_dropped).
				const std::optional<item_uiid> minted =
					mint_whole_identity(fixups, pooled.item_id, {}, item_holder::buyback_history, now);
				if (minted.has_value())
				{
					pooled.uiid = *minted;
					adopted_pool_uiids.insert(*minted);
					fixups.ops.push_back(
						buyback_row_update(pooled.id, {{std::string(item_provenance_link), link_cell(*minted)}}));
				}
				continue;
			}
			const auto provenance = presence.provenance.find(pooled.uiid);
			if (live_of(pooled.uiid) >= 2 || m_ground_item_uiids.contains(pooled.uiid) ||
			    provenance == presence.provenance.end() || provenance->second != item_holder::buyback_history)
			{
				contested.push_back(pooled.uiid);
			}
		}
		for (const std::int64_t row_id : forged_pool_rows)
		{
			quarantine_unlinked_pool_row(session, row_id, fixups);
		}
		for (const item_uiid uiid : contested)
		{
			begin_item_verdict(uiid, "a world entry");
		}
		// After the checks (the rows they mint already carry provenance), and never a contested id
		split_whole_bag_rows(session, fixups);
		split_whole_pool_rows(session, fixups, adopted_pool_uiids);
	}

	void world_runtime::quarantine_unlinked_bag_row(client_session& session, std::uint64_t row_id, write_unit& fixups)
	{
		const auto held = find_inventory_item(session, row_id);
		if (held == session.inventory.end())
		{
			return;
		}
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		const std::optional<hb::shared::game::item_affix_roll> affix = item_affix_of(session, row_id);
		hb::shared::db::fields copy{{"source_kind", static_cast<std::int64_t>(item_holder::player_items)},
		                            {"source_row_id", static_cast<std::int64_t>(row_id)},
		                            {"color_id", static_cast<std::int64_t>(held->color_id)},
		                            {"quantity", static_cast<std::int64_t>(held->quantity)},
		                            {"current_durability", static_cast<std::int64_t>(held->current_durability)},
		                            {"is_soulbound", static_cast<std::int64_t>(held->is_soulbound)},
		                            {"location", static_cast<std::int64_t>(held->location)},
		                            {"worn_slot", static_cast<std::int64_t>(held->worn_slot)},
		                            {"obtained_when", now}}; // the row's own time is not held in memory
		add_affix_fields(copy, affix);
		if (!quarantine_extra_units(fixups, std::move(copy), held->item_id, session.account_id, session.character_id))
		{
			return; // no uiid left to hold it under: the row stays where it is
		}
		write_op removal = item_row_remove(row_id);
		removal.must_match = true;
		fixups.ops.push_back(std::move(removal));
		log::warning("item provenance: character {} whole row {} (item {}) has no provenance - no path made it; "
		             "quarantined, the holder flagged",
		             session.character_id, row_id, held->item_id);
		if (held->location == location_equipped)
		{
			unequip_item(session, *held, unequip_cause::removed);
		}
		session.item_affixes.erase(row_id);
		session.item_usage_counts.erase(row_id);
		session.worn_item_row_ids.erase(row_id);
		session.durability_unsent.erase(row_id);
		erase_inventory_item(session, row_id, item_departure::removed);
	}

	void world_runtime::note_buyback_legacy_drop(const hb::shared::db::database& gamedata)
	{
		const std::vector<std::string> applied = gamedata.applied_data_migrations();
		m_buyback_legacy_dropped = std::ranges::any_of(applied, [](const std::string& migration_id)
		                                                 { return migration_id >= buyback_legacy_drop_migration; });
		if (!m_buyback_legacy_dropped)
		{
			log::info("item provenance: gamedata data migration {} is not applied - a whole buy-back row with no "
			          "provenance is adopted at entry (HB-0894)",
			          buyback_legacy_drop_migration);
		}
	}

	void world_runtime::quarantine_unlinked_pool_row(client_session& session, std::int64_t row_id, write_unit& fixups)
	{
		const auto held = std::ranges::find(session.buyback_pool, row_id, &buyback_pool_row::id);
		if (held == session.buyback_pool.end())
		{
			return;
		}
		hb::shared::db::fields copy{{"source_kind", static_cast<std::int64_t>(item_holder::buyback_history)},
		                            {"source_row_id", held->id},
		                            {"color_id", static_cast<std::int64_t>(held->color_id)},
		                            {"quantity", static_cast<std::int64_t>(held->quantity)},
		                            {"current_durability", held->current_durability.has_value()
		                                                       ? hb::shared::db::value{static_cast<std::int64_t>(
		                                                             *held->current_durability)}
		                                                       : hb::shared::db::value{nullptr}},
		                            {"is_soulbound", std::int64_t{held->is_soulbound ? 1 : 0}},
		                            {"shop_id", static_cast<std::int64_t>(held->shop_id)},
		                            {"sale_value", static_cast<std::int64_t>(held->sale_value)}};
		add_affix_fields(copy, held->affix);
		if (!quarantine_extra_units(fixups, std::move(copy), held->item_id, session.account_id, session.character_id))
		{
			return; // no uiid left to hold it under: the row stays where it is
		}
		write_op removal = buyback_row_remove(held->id);
		removal.must_match = true;
		fixups.ops.push_back(std::move(removal));
		log::warning("item provenance: character {} whole buy-back row {} (item {}) has no provenance - no path made it; "
		             "quarantined, the holder flagged",
		             session.character_id, held->id, held->item_id);
		session.buyback_pool.erase(held);
	}

	bool world_runtime::quarantine_extra_units(write_unit& unit, hb::shared::db::fields copy, std::int64_t item_id,
	                                           std::optional<std::int64_t> account_id,
	                                           std::optional<std::int64_t> character_id)
	{
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		const std::optional<item_uiid> uiid = mint_whole_identity(unit, item_id, {}, item_holder::quarantined, now);
		if (!uiid.has_value())
		{
			log::error("item provenance: {} unit(s) of item {} could not be quarantined - no uiid left",
			           std::get<std::int64_t>(copy["quantity"]), item_id);
			return false;
		}
		const std::int64_t quarantine_id = m_quarantine_ids.take();
		copy["item_id"] = item_id;
		copy[std::string(item_provenance_link)] = link_cell(*uiid);
		copy["account_id"] = cell_of(account_id);
		copy["character_id"] = cell_of(character_id);
		unit.ops.push_back(quarantine_row_insert(quarantine_id, std::move(copy), now));
		if (account_id.has_value())
		{
			const client_session* holder = character_id.has_value() ? find_session_by_character(*character_id) : nullptr;
			unit.ops.push_back(flag_event_insert(m_flag_event_ids.take(), *account_id, character_id,
			                                     flag_kind::dupe_quarantine, *uiid, quarantine_id, connection_of(holder),
			                                     now));
		}
		return true;
	}

	void world_runtime::quarantine_unrecorded_ground_row(write_unit& unit, const ground_item& item)
	{
		hb::shared::db::fields copy = ground_quarantine_fields(item, item.quantity);
		if (!quarantine_extra_units(unit, std::move(copy), item.item_id, std::nullopt, std::nullopt))
		{
			return;
		}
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
			if (!legacy && original.uiid == item_uiid::none)
			{
				continue; // no id and no path made it: the adoption below quarantines the whole row
			}
			write_unit unit = atomic_unit(unit_ground_adoption);
			m_ground_items[index].quantity = 1;
			unit.ops.push_back(ground_row_update(static_cast<std::int64_t>(original.instance_id), {{"quantity", std::int64_t{1}}}));
			if (!legacy)
			{
				// HB-0892: the id keeps its one unit; the rest no path made
				static_cast<void>(quarantine_extra_units(unit, ground_quarantine_fields(original, original.quantity - 1),
				                                         original.item_id, std::nullopt, std::nullopt));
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
			// A stack of a type made whole at this boot: each other unit its own row on the same tile with a fresh uiid
			// (its provenance first). The tile may stand over its cap until they are picked up: no unit is dropped.
			int placed = 1;
			for (int extra = 1; extra < original.quantity; ++extra)
			{
				const std::optional<item_uiid> uiid =
					mint_whole_identity(unit, original.item_id, {}, item_holder::ground_items, now);
				if (!uiid.has_value())
				{
					break; // no uiid left: the rest stay on the kept row
				}
				ground_item copy = original;
				copy.instance_id = m_next_ground_item_id++;
				copy.z = ++top_z;
				copy.quantity = 1;
				copy.uiid = *uiid;
				unit.ops.push_back(ground_row_insert(static_cast<std::int64_t>(copy.instance_id), ground_row_fields(copy)));
				m_ground_item_uiids[copy.uiid] = copy.instance_id;
				m_ground_items.push_back(std::move(copy));
				++placed;
			}
			if (placed < original.quantity)
			{
				m_ground_items[index].quantity = 1 + original.quantity - placed;
				unit.ops.push_back(ground_row_update(static_cast<std::int64_t>(original.instance_id),
				                                     {{"quantity", static_cast<std::int64_t>(m_ground_items[index].quantity)}}));
			}
			m_persistence.enqueue(std::move(unit));
			++split;
		}
		if (split > 0)
		{
			log::warning("item provenance: {} ground stack(s) of a type made whole held more than one unit - split, one "
			             "row and uiid each", split);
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
			if (item.quantity > 1 && is_whole_held(session, item) && !item_frozen(uiid_of(item)))
			{
				stacked.push_back(item.id);
			}
		}
		for (const std::uint64_t row_id : stacked)
		{
			const hb::shared::net::inventory_item held = *find_inventory_item(session, row_id);
			const item_definition& def = *m_items.definition_of(static_cast<int>(held.item_id));
			const int extra = static_cast<int>(held.quantity) - 1;
			const bool affixed = session.item_affixes.contains(row_id);
			if (affixed || !whole_adoptable(def.id))
			{
				// HB-0892: the row's uiid keeps one unit; the rest no path made (the boot split every type it made whole)
				hb::shared::db::fields copy{{"source_kind", static_cast<std::int64_t>(item_holder::player_items)},
				                            {"source_row_id", static_cast<std::int64_t>(row_id)},
				                            {"color_id", static_cast<std::int64_t>(held.color_id)},
				                            {"quantity", static_cast<std::int64_t>(extra)},
				                            {"current_durability", static_cast<std::int64_t>(held.current_durability)},
				                            {"is_soulbound", static_cast<std::int64_t>(held.is_soulbound)},
				                            {"location", static_cast<std::int64_t>(held.location)},
				                            {"worn_slot", static_cast<std::int64_t>(held.worn_slot)},
				                            {"obtained_when", now}}; // the row's own time is not held in memory
				add_affix_fields(copy, affixed ? std::optional<hb::shared::game::item_affix_roll>(session.item_affixes.at(row_id))
				                               : std::nullopt);
				if (!quarantine_extra_units(fixups, std::move(copy), def.id, session.account_id, session.character_id))
				{
					continue;
				}
				find_inventory_item(session, row_id)->quantity = 1;
				fixups.ops.push_back(item_row_update(row_id, {{"quantity", std::int64_t{1}}, {"last_updated", now}}));
				log::warning("item provenance: character {} whole row {} held {} unit(s) - {} quarantined, the holder "
				             "flagged", session.character_id, row_id, held.quantity, extra);
				continue;
			}
			// each other unit its own row and uiid (a mint writes its provenance), up to the rows the snapshot carries
			const int minted = mint_item_rows(session, def, extra, extra, held.current_durability, m_item_ids,
			                                  unix_time::now_unix_seconds(), fixups, item_origin::loaded,
			                                  held.is_soulbound != 0, held.color_id, std::nullopt, {});
			const int kept = 1 + (extra - minted);
			find_inventory_item(session, row_id)->quantity = static_cast<std::uint32_t>(kept);
			fixups.ops.push_back(item_row_update(row_id, {{"quantity", static_cast<std::int64_t>(kept)}, {"last_updated", now}}));
			if (kept > 1)
			{
				log::error("item provenance: character {} whole row {} keeps {} unit(s) under one uiid - the bag has no "
				           "room to split it (split again at the next entry)",
				           session.character_id, row_id, kept);
			}
		}
	}

	void world_runtime::split_whole_pool_rows(client_session& session, write_unit& fixups,
	                                          const std::set<item_uiid>& adopted_now)
	{
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		const std::size_t loaded = session.buyback_pool.size();
		for (std::size_t index = 0; index < loaded; ++index)
		{
			const buyback_pool_row original = session.buyback_pool[index];
			const item_definition* def = m_items.definition_of(original.item_id);
			if (def == nullptr || !is_whole(*def, original.affix.has_value()) || original.quantity <= 1 ||
			    original.uiid == item_uiid::none || item_frozen(original.uiid))
			{
				continue;
			}
			// the sale's value shared per unit, the rounding left on the row that keeps the uiid
			const int unit_value = original.sale_value / original.quantity;
			int extra = original.quantity - 1;
			// HB-0892: a pool row with an id was sold as one unit. A legacy row given its id at this entry (adopted_now)
			// or a type a refused boot left unrecorded splits as before; any other row's extra units are forged
			const bool legacy = !original.affix.has_value() && whole_adoptable(original.item_id);
			if (!legacy && !adopted_now.contains(original.uiid))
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
				if (!quarantine_extra_units(fixups, std::move(copy), original.item_id, session.account_id,
				                            session.character_id))
				{
					continue;
				}
				log::warning("item provenance: character {} buy-back row {} held {} whole units - {} quarantined, the "
				             "holder flagged", session.character_id, original.id, original.quantity, extra);
			}
			else
			{
				int placed = 0;
				for (int unit = 1; unit < original.quantity; ++unit)
				{
					const std::optional<item_uiid> uiid =
						mint_whole_identity(fixups, original.item_id, {}, item_holder::buyback_history, now);
					if (!uiid.has_value())
					{
						break; // no uiid left: the rest stay on the kept row
					}
					buyback_pool_row copy = original;
					copy.id = m_buyback_ids.take();
					copy.quantity = 1;
					copy.sale_value = unit_value;
					copy.uiid = *uiid;
					fixups.ops.push_back(buyback_row_insert(copy.id, buyback_row_fields(session, copy)));
					session.buyback_pool.push_back(std::move(copy));
					++placed;
				}
				extra = placed;
				log::warning("item provenance: character {} buy-back row {} held {} whole units - split, one row and uiid "
				             "each",
				             session.character_id, original.id, original.quantity);
			}
			buyback_pool_row& kept = session.buyback_pool[index];
			kept.quantity = original.quantity - extra;
			kept.sale_value = original.sale_value - unit_value * extra;
			fixups.ops.push_back(buyback_row_update(kept.id, {{"quantity", static_cast<std::int64_t>(kept.quantity)},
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
			if (item.uiid != item_uiid::none || def == nullptr || !is_whole(*def, item.affix.has_value()))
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
			const std::optional<item_uiid> uiid = mint_whole_identity(unit, item.item_id, {}, item_holder::ground_items, now);
			if (!uiid.has_value())
			{
				continue;
			}
			item.uiid = *uiid;
			unit.ops.push_back(ground_row_update(static_cast<std::int64_t>(item.instance_id),
			                                     {{std::string(item_provenance_link), link_cell(item.uiid)}}));
			m_persistence.enqueue(std::move(unit));
			m_ground_item_uiids[item.uiid] = item.instance_id;
			++adopted;
		}
		for (const std::uint32_t instance_id : forged)
		{
			forget_ground_item(instance_id);
		}
		if (adopted > 0)
		{
			log::warning("item provenance: {} ground item(s) of a type made whole had no uiid - adopted, origin unknown",
			             adopted);
		}
		if (!forged.empty())
		{
			log::warning("item provenance: {} whole ground item(s) had no uiid and no path made them - quarantined",
			             forged.size());
		}
	}

	bool world_runtime::sweep_item_links(row_source& source)
	{
		// S6's own unit (queued, not yet landed) links the types made whole and unlinks the types joining the ledger:
		// their rows are its to settle, never a breach here.
		std::set<std::int64_t> whole_types;
		std::set<std::int64_t> stack_types;
		std::size_t skipped = 0;
		for (const auto& [item_id, def] : m_items.definitions())
		{
			const auto id = static_cast<std::int64_t>(item_id);
			if (m_whole_since_boot.contains(id) || m_ledger_joined.contains(id) || whole_adoptable(item_id))
			{
				++skipped;
				continue;
			}
			(stack_cap(def) == 1 ? whole_types : stack_types).insert(id);
		}
		const std::optional<std::vector<link_breach>> breaches = read_link_breaches(source, whole_types, stack_types);
		if (!breaches.has_value())
		{
			log::error("item provenance: the stack-rule sweep could not read player_items - the world will not serve");
			return false;
		}
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		std::size_t quarantined = 0;
		for (const link_breach& breach : *breaches)
		{
			write_unit unit = atomic_unit(unit_item_quarantine);
			const std::optional<std::int64_t> character = breach.character_id;
			if (breach.link == item_uiid::none)
			{
				// a whole row with no provenance: held under a fresh uiid, as a forged copy
				if (!quarantine_extra_units(unit, breach.quarantine_values, breach.item_id, breach.account_id, character))
				{
					continue;
				}
			}
			else
			{
				// a stack row naming provenance: held under the uiid it names
				const std::int64_t quarantine_id = m_quarantine_ids.take();
				unit.ops.push_back(provenance_set_holder(breach.link, item_holder::quarantined));
				unit.ops.push_back(quarantine_row_insert(quarantine_id, breach.quarantine_values, now));
				unit.ops.push_back(flag_event_insert(m_flag_event_ids.take(), breach.account_id, character,
				                                     flag_kind::dupe_quarantine, breach.link, quarantine_id, std::nullopt,
				                                     now));
			}
			write_op removal = item_row_remove(static_cast<std::uint64_t>(breach.row_id));
			removal.must_match = true;
			unit.ops.push_back(std::move(removal));
			m_persistence.enqueue(std::move(unit));
			log::error("item provenance: row {} of item {} breaks the stack rule ({}, uiid {}) - quarantined, the holder "
			           "flagged",
			           breach.row_id, breach.item_id, breach.link == item_uiid::none ? "whole, no link" : "stack, linked",
			           uiid_value(breach.link));
			++quarantined;
		}
		if (skipped > 0)
		{
			log::info("item provenance: the stack-rule sweep left {} type(s) to this boot's S6 change", skipped);
		}
		if (quarantined > 0)
		{
			log::error("item provenance: the stack-rule sweep quarantined {} row(s)", quarantined);
		}
		return true;
	}

	world_runtime::bag_copy world_runtime::bag_copy_of(const client_session& session,
	                                                   const hb::shared::net::inventory_item& item) const
	{
		bag_copy copy;
		copy.item = item;
		copy.affix = item_affix_of(session, item.id);
		const auto used = session.item_usage_counts.find(item.id);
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
		const auto held = find_inventory_item(*session, copy.item.id);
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
				fix.ops.push_back(item_row_update(item.id, {{"location", static_cast<std::int64_t>(location_inventory)},
				                                            {"worn_slot", std::int64_t{0}},
				                                            {"last_updated", unix_time::to_db(unix_time::now_unix_seconds())}}));
			}
			if (copy.affix.has_value())
			{
				session->item_affixes[item.id] = *copy.affix;
			}
			if (copy.usage_count != 0)
			{
				session->item_usage_counts[item.id] = copy.usage_count;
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
		for (const auto& [row_id, quantity] : row_quantities(session->inventory, item_id))
		{
			const auto was = before.find(row_id);
			if (was == before.end())
			{
				// minted by the refused unit: its insert never landed
				session->item_affixes.erase(row_id);
				session->item_usage_counts.erase(row_id);
				erase_inventory_item(*session, row_id, item_departure::removed);
			}
			else if (quantity > was->second)
			{
				find_inventory_item(*session, row_id)->quantity = static_cast<std::uint32_t>(was->second);
				fix.ops.push_back(item_row_update(row_id, {{"quantity", was->second}, {"last_updated", now}}));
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
			const bag_mark corrected_from = runtime->mark_bag_of(dropper);
			write_unit fix = atomic_unit(unit_drop);
			runtime->forget_ground_item(placed);
			runtime->broadcast_ground_item_vanished(placed);
			runtime->restore_bag_copy(dropper, kept, fix);
			runtime->guard_correction(fix, corrected_from); // HB-0845
			runtime->enqueue_player_unit(dropper, std::move(fix));
		};
	}

	void world_runtime::restore_ground_copy(const ground_item& original)
	{
		const auto found = std::ranges::find_if(m_ground_items, [&original](const ground_item& item)
		                                        { return item.instance_id == original.instance_id; });
		if (found != m_ground_items.end())
		{
			// a remainder re-numbered by the refused unit: that uiid never landed
			if (found->uiid != item_uiid::none && found->uiid != original.uiid)
			{
				const auto indexed = m_ground_item_uiids.find(found->uiid);
				if (indexed != m_ground_item_uiids.end() && indexed->second == original.instance_id)
				{
					m_ground_item_uiids.erase(indexed);
				}
			}
			*found = original;
		}
		else
		{
			m_ground_items.push_back(original);
		}
		if (original.uiid != item_uiid::none)
		{
			m_ground_item_uiids[original.uiid] = original.instance_id;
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
		unit.characters.insert(unit.characters.end(), characters.begin(), characters.end()); // HB-0845
		const bool holds = unit.holds_items;
		m_persistence.enqueue(std::move(unit));
		if (holds)
		{
			hold_unit_characters(characters); // HB-0845: behind the unit
		}
	}

} // namespace hb::server
