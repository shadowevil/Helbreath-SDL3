#include "world_runtime.h"

#include "persistence_player.h"

#include "shared/game/affix.h"
#include "shared/game/appearance.h"
#include "shared/game/shop.h"
#include "shared/util/log.h"

#include <algorithm>
#include <format>
#include <string>

namespace hb::server
{

	// HB-0840 item affixes on the world (.claude/design/plans/item_affixes_contracts.md E): what a copy's stored roll
	// resolves to, and the price, tint and durability it carries.

	world_runtime::item_affix_copy world_runtime::affix_copy_of(const item_definition& def,
	                                                            const hb::shared::game::item_affix_roll& roll) const
	{
		item_affix_copy copy;
		copy.roll = roll;
		copy.max_durability = def.max_durability;
		const affix_definition* affix = admitted_affix_of(def, roll.affix_id);
		if (affix == nullptr)
		{
			return copy; // a faulted or no longer admitted affix reads plain; the stored roll is kept
		}
		copy.block.affix_id = static_cast<std::uint16_t>(affix->id);
		copy.unit_value = taxed_copy_value(def, affix->id);
		copy.max_durability = m_items.copy_max_durability(def, affix->id); // the plain copy's rule, with the affix
		return copy;
	}

	const affix_definition* world_runtime::admitted_affix_of(const item_definition& def, int affix_id) const
	{
		const affix_definition* affix = m_items.affix_of(affix_id);
		if (affix == nullptr || !item_service::affix_admits_item(*affix, def))
		{
			return nullptr; // e.g. a reload made a Poisonous weapon ranged: the copy reads plain (PM ruling)
		}
		return affix;
	}

	bool world_runtime::resolve_item_affix(client_session& session, hb::shared::net::inventory_item& item)
	{
		const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
		if (def == nullptr)
		{
			return false;
		}
		const hb::shared::net::item_affix_block block_before = item.affix;
		const std::int32_t value_before = item.unit_value;
		item.affix = {};
		item.unit_value = 0;
		int max_durability = def->max_durability;
		if (const auto found = session.item_affixes.find(item.id); found != session.item_affixes.end())
		{
			const item_affix_copy copy = affix_copy_of(*def, found->second);
			item.affix = copy.block;
			item.unit_value = copy.block.affix_id != 0 ? copy.unit_value : 0;
			max_durability = copy.max_durability;
		}
		const bool durability_moved = refresh_item_durability(item, max_durability);
		return durability_moved || item.affix != block_before || item.unit_value != value_before;
	}

	std::optional<hb::shared::game::item_affix_roll> world_runtime::item_affix_of(const client_session& session,
	                                                                              std::uint64_t row_id)
	{
		const auto found = session.item_affixes.find(row_id);
		if (found == session.item_affixes.end())
		{
			return std::nullopt;
		}
		return found->second;
	}

	int world_runtime::copy_value(const item_definition& def, int affix_id) const
	{
		const affix_definition* affix = m_items.affix_of(affix_id);
		if (affix == nullptr)
		{
			return def.value;
		}
		return hb::shared::game::affix_copy_value(def.value, affix->price_multiplier_pct, affix->price_flat);
	}

	int world_runtime::taxed_copy_value(const item_definition& def, int affix_id) const
	{
		return hb::shared::game::after_city_tax(copy_value(def, affix_id), m_city_tax_percent);
	}

	int world_runtime::copy_tint(const item_definition& def, int dye, int affix_id, bool with_type) const
	{
		const affix_definition* affix = m_items.affix_of(affix_id);
		return hb::shared::game::affix_color_of(dye, affix != nullptr ? affix->color_id : 0,
		                                        with_type ? def.color_id : 0, item_service::affix_class_of(def));
	}

	std::optional<hb::shared::game::item_affix_roll> world_runtime::roll_affix_from(const affix_store_definition& store,
	                                                                                const item_definition& def)
	{
		std::vector<affix_store_entry> admitted;
		for (const affix_store_entry& entry : store.entries)
		{
			const affix_definition* affix = m_items.affix_of(entry.affix_id);
			if (affix != nullptr && item_service::affix_admits_item(*affix, def))
			{
				admitted.push_back(entry);
			}
		}
		const affix_draw draw = [this](int low, int high) { return m_roll.range(low, high); };
		const std::optional<int> rolled = roll_store_affix(admitted, draw);
		if (!rolled.has_value() || m_items.affix_of(*rolled) == nullptr)
		{
			return std::nullopt;
		}
		return hb::shared::game::item_affix_roll{.affix_id = *rolled}; // F.2: the affix, and nothing else
	}

	std::optional<hb::shared::game::item_affix_roll> world_runtime::live_affix(
		const std::optional<hb::shared::game::item_affix_roll>& roll) const
	{
		if (!roll.has_value() || !m_items.affix_row_exists(roll->affix_id))
		{
			return std::nullopt;
		}
		return roll;
	}

	void world_runtime::apply_affix_rows(const content_build& content)
	{
		if (!content.affix_rows.has_value() || m_items.sync_affix_rows(*content.affix_rows) == 0)
		{
			return;
		}
		if (drop_removed_affixes() > 0)
		{
			m_inventory_refresh_owed = true; // resent after the cache push (apply_cache_sweep)
		}
		null_dead_affix_ids();
	}

	void world_runtime::null_dead_affix_ids()
	{
		if (!m_items.affix_ids_read())
		{
			// an empty set from a failed read would clear every affixed copy for good
			log::error("content: the affixes read failed - the dead affix id cleanup is skipped, every affix_id kept");
			return;
		}
		const std::unordered_set<int>& rows = m_items.affix_row_ids();
		std::vector<std::int64_t> live(rows.begin(), rows.end());
		std::ranges::sort(live); // a stable statement for the log and the replay
		write_unit unit;
		unit.label = std::string(unit_affix_cleanup);
		unit.ops = dead_affix_cleanup_ops(live);
		m_persistence.enqueue(std::move(unit));
	}

	std::size_t world_runtime::drop_removed_affixes()
	{
		const auto gone = [this](const std::optional<hb::shared::game::item_affix_roll>& roll)
		{ return roll.has_value() && !live_affix(roll).has_value(); };
		std::size_t reverted = 0;
		for (client_session& session : m_clients)
		{
			// bags, worn and storage; resolve_item_affix clears each row's block on the resend
			reverted += std::erase_if(session.item_affixes,
			                          [this](const auto& held) { return !m_items.affix_row_exists(held.second.affix_id); });
			for (mail_letter_record& letter : session.mail)
			{
				for (mail_attachment& attached : letter.attachments)
				{
					if (gone(attached.affix))
					{
						attached.affix.reset();
						attached.item.affix = {};
						attached.item.unit_value = 0;
						// a Strong copy's own maximum goes with its affix: the type's, wear clamped under it
						if (const item_definition* def = m_items.definition_of(static_cast<int>(attached.item.item_id)))
						{
							attached.item.max_durability = static_cast<std::uint16_t>(def->max_durability);
							attached.item.current_durability =
								std::min(attached.item.current_durability, attached.item.max_durability);
						}
						++reverted;
					}
				}
			}
			for (buyback_pool_row& row : session.buyback_pool)
			{
				if (gone(row.affix))
				{
					row.affix.reset();
					++reverted;
				}
			}
		}
		for (ground_item& item : m_ground_items)
		{
			if (gone(item.affix))
			{
				item.affix.reset();
				++reverted;
			}
		}
		// HB-0896: warehouse rows carry their roll beside the row; the snapshot resolves the block when it is sent
		for (auto& [account_id, held] : m_warehouses)
		{
			held.for_each_list([&](std::vector<warehouse_row>& rows, std::optional<std::int64_t>)
			{
				for (warehouse_row& row : rows)
				{
					if (gone(row.affix))
					{
						row.affix.reset();
						// as a letter's copy above: the affix's raised maximum goes with it, wear clamped under it
						if (const item_definition* def = m_items.definition_of(static_cast<int>(row.item.item_id)))
						{
							row.item.max_durability = static_cast<std::uint16_t>(def->max_durability);
							row.item.current_durability = std::min(row.item.current_durability, row.item.max_durability);
						}
						++reverted;
					}
				}
			});
		}
		if (reverted > 0)
		{
			log::info("content: {} copy(ies) reverted to their base item - their affix left hb_world", reverted);
		}
		return reverted;
	}

	int world_runtime::fresh_durability(const item_definition& def,
	                                    const std::optional<hb::shared::game::item_affix_roll>& roll) const
	{
		return roll.has_value() ? affix_copy_of(def, *roll).max_durability : def.max_durability;
	}

	bool world_runtime::affixes_resolve(std::string& fault) const
	{
		fault = affix_refs_fault(m_items, m_spells, serving_palette());
		return fault.empty();
	}

	std::vector<hb::shared::net::appearance_color_cache_row> world_runtime::serving_palette() const
	{
		namespace net = hb::shared::net;
		return net::parse_appearance_colors_blob(m_cache.structure_bytes(net::cache_resource::appearance_colors));
	}

	std::string world_runtime::affix_refs_fault(const item_service& items, const spell_service& spells,
	                                            const std::vector<hb::shared::net::appearance_color_cache_row>& palette)
	{
		namespace net = hb::shared::net;
		const std::uint8_t item_usage = static_cast<std::uint8_t>(hb::shared::game::appearance_usage::item);
		for (const auto& [affix_id, affix] : items.affixes())
		{
			if (affix.color_id != 0)
			{
				const bool held =
					std::ranges::any_of(palette, [&affix, item_usage](const net::appearance_color_cache_row& row)
				                        { return row.usage == item_usage && static_cast<int>(row.id) == affix.color_id; });
				if (!held)
				{
					return std::format("affixes: '{}' (id {}) names color_id {}, which appearance_colors has no item "
					                   "row for",
					                   affix.internal_name, affix_id, affix.color_id);
				}
			}
			for (const int effect_id : affix.effect_ids) // G.8: each of the affix's own rows
			{
				const effect_definition* effect = items.effect_of(effect_id);
				const int status_id = effect != nullptr ? effect->status_effect_id : 0;
				if (status_id != 0 && spells.status_of(status_id) == nullptr)
				{
					return std::format("affixes: '{}' (id {}) names status_effect_id {}, which status_effects has no "
					                   "row for",
					                   affix.internal_name, affix_id, status_id);
				}
			}
		}
		return {};
	}

	std::string world_runtime::affix_attribute_moved_fault(const item_service& fresh, const item_service& serving)
	{
		const std::unordered_map<int, int>& held = serving.affix_row_attributes();
		for (const auto& [affix_id, attribute_id] : fresh.affix_row_attributes())
		{
			const auto was = held.find(affix_id);
			if (was != held.end() && was->second != attribute_id)
			{
				return std::format("affixes: id {} was attribute {} and is now attribute {}, which would change every "
				                   "copy carrying it - give the new row a new id",
				                   affix_id, was->second, attribute_id);
			}
		}
		return {};
	}

	std::string world_runtime::affix_reload_fault(content_group group, const content_build& fresh,
	                                              const serving_content& serving,
	                                              const std::vector<hb::shared::net::appearance_color_cache_row>& palette)
	{
		if (group == content_group::items && fresh.items.has_value())
		{
			if (std::string moved = affix_attribute_moved_fault(*fresh.items, serving.items); !moved.empty())
			{
				return moved;
			}
			const bool fresh_spells_serve =
				fresh.spells.has_value() && content_reload::refusal_of(content_group::spells, fresh, serving).empty();
			return affix_refs_fault(*fresh.items, fresh_spells_serve ? *fresh.spells : serving.spells, palette);
		}
		if (group == content_group::spells && fresh.spells.has_value())
		{
			return affix_refs_fault(serving.items, *fresh.spells, palette);
		}
		return {};
	}

} // namespace hb::server
