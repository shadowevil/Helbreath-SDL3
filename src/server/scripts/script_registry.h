#pragma once

#include "server/scripts/script_binding.h"
#include "server/scripts/script_entry.h"
#include "server/scripts/script_types.h"

#include "server/creature_service.h"
#include "server/item_service.h"
#include "server/map_service.h"
#include "server/spell_service.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

// THE SCRIPT REGISTRY (HB-0395, plan creature_scripting sect. 3): one entry per id, filled once at boot from the
// per-kind register lists (all_scripts.h), then LINKED - every filter step run over its catalog once, building a
// lookup by creature id, item id and map id - at boot, and the creature lookup again after a creatures reload.
//
// How many each kind may match (user, 2026-10-07):
//   entity script    exactly one creature type, at most one per type
//   behavior script  one or many creature types, at most one per type
//   entity modifier  many creature types, many per type (one picked per spawn)
//   item / map       exactly one item type / map, at most one per item type / map
// A conflict is a link fault naming the scripts, logged once per link: the contested type runs without them, and a
// script matching the wrong count runs nowhere. A named id (creature_ref / item_ref / map_ref / spell_ref) that the
// catalog does not hold under that internal name faults the script itself (off until restart).

namespace hb::server::scripts
{

	// What one creature type runs, as the filter steps resolved it.
	struct creature_links
	{
		creature_script_entry* entity = nullptr;
		creature_script_entry* behavior = nullptr;
		std::vector<entity_modifier_entry*> modifiers; // registration order
	};

	// What a script naming a creature, item, map or spell the catalog does not hold gets (HB-0568). A RENAMED
	// reference always faults loudly; this only covers an absent one.
	enum class absent_reference_policy : std::uint8_t
	{
		fault,         // the game: one error line, the script disabled until restart
		skip_quietly,  // a trimmed catalog (the offline demo): disabled with a debug line only
	};

	class script_registry
	{
	public:
		script_registry() = default;
		script_registry(const script_registry&) = delete;
		script_registry& operator=(const script_registry&) = delete;
		script_registry(script_registry&&) = default;
		script_registry& operator=(script_registry&&) = default;
		~script_registry() = default;

		// Takes one entry. A duplicate id or name within its kind throws std::runtime_error: a boot fault.
		void add(std::unique_ptr<script_entry> entry);
		// Binds a script class (script_binding.h) under its kind's id enum: registry.add<entity_abaddon>(id).
		template <typename script_class, typename id_type>
		void add(id_type id)
		{
			add(bind_script<script_class>(id));
		}

		[[nodiscard]] const std::vector<std::unique_ptr<script_entry>>& entries() const { return m_entries; }
		[[nodiscard]] script_entry* find(script_type type, std::uint16_t id) const;
		// The entry under a kind's id enum value: registry.find(entity_script_id::abaddon).
		template <typename id_type>
		[[nodiscard]] script_entry* find(id_type id) const
		{
			static_assert(is_script_id<id_type>, "find takes a kind's id enum");
			return find(script_id_kind<id_type>, static_cast<std::uint16_t>(id));
		}
		[[nodiscard]] bool empty() const { return m_entries.empty(); }
		// Set before the first link; the game keeps fault.
		void set_absent_reference_policy(absent_reference_policy policy)
		{
			m_absent_policy = policy;
		}

		// --- the filter steps: each rebuilds its lookup whole and replaces its kind's faults ---
		void link_creatures(const creature_service& creatures);
		void link_items(const item_service& items);
		void link_maps(const std::vector<map_identity>& maps);
		// The spells scripts name (spell_ref): no lookup, only the check - a spell the catalog does not hold under
		// that name faults the script. At boot, before the other links, so a faulted script links nowhere.
		void link_spells(const spell_service& spells);
		// Every fault the last link of each kind found, creatures first.
		[[nodiscard]] std::vector<std::string> link_faults() const;

		// --- the lookups ---
		// nullptr: no script names this creature type.
		[[nodiscard]] const creature_links* links_of(int creature_id) const;
		// The modifiers a creature type may take; empty when none.
		[[nodiscard]] std::span<entity_modifier_entry* const> modifiers_for(int creature_id) const;
		[[nodiscard]] item_script_entry* item_script_of(int item_id) const;
		[[nodiscard]] map_script_entry* map_script_of(std::int64_t map_id) const;
		[[nodiscard]] const std::vector<world_script_entry*>& world_scripts() const { return m_world_scripts; }
		[[nodiscard]] bool has_item_scripts() const { return !m_item_links.empty(); }

		// --list-script-targets: per script what its filter matched, per creature type, item and map what applies,
		// then the link faults. Plain lines, for the caller to print.
		[[nodiscard]] std::vector<std::string> target_report(const creature_service& creatures,
		                                                     const item_service& items,
		                                                     const std::vector<map_identity>& maps) const;

	private:
		// Asks a script's filter step, guarded: a throw faults the script and answers false.
		template <typename entry_type, typename target_type>
		[[nodiscard]] static bool ask_applies_to(entry_type& entry, const target_type& target);
		// The named ids of `kind` every entry carries, against one catalog's answer of id -> internal name.
		template <typename lookup>
		void check_references(reference_kind kind, const lookup& internal_name_of);
		// Logs one link fault and keeps it in `faults`.
		static void link_fault(std::vector<std::string>& faults, std::string fault);
		// "a, b, c": the file stems of entries, for a fault line.
		template <typename entry_type>
		[[nodiscard]] static std::string stems_of(const std::vector<entry_type*>& entries);
		// The scripts naming one creature type, gathered before a conflict can be judged.
		struct creature_candidates
		{
			std::vector<creature_script_entry*> entity;
			std::vector<creature_script_entry*> behavior;
		};
		// The report's line for one entry: its stem, id, state and what it runs on.
		[[nodiscard]] std::string report_line(const script_entry& entry, const creature_service& creatures,
		                                      const item_service& items) const;

		std::vector<std::unique_ptr<script_entry>> m_entries; // registration order
		absent_reference_policy m_absent_policy = absent_reference_policy::fault;
		// The same entries by kind, typed.
		std::vector<creature_script_entry*> m_creature_scripts; // entity, behavior and modifier
		std::vector<item_script_entry*> m_item_scripts;
		std::vector<map_script_entry*> m_map_scripts;
		std::vector<world_script_entry*> m_world_scripts;
		std::unordered_map<int, creature_links> m_creature_links;
		std::unordered_map<int, item_script_entry*> m_item_links;
		std::unordered_map<std::int64_t, map_script_entry*> m_map_links;
		std::vector<std::string> m_creature_faults;
		std::vector<std::string> m_item_faults;
		std::vector<std::string> m_map_faults;
	};

} // namespace hb::server::scripts
