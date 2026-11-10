#pragma once

#include "server/scripts/hook_context.h"
#include "server/scripts/hook_table.h"
#include "server/scripts/script_layers.h"
#include "server/scripts/script_registry.h"

#include "server/creature_service.h"
#include "server/item_service.h"
#include "server/map_service.h"
#include "server/npc.h"
#include "server/spell_service.h"

#include "shared/util/claude_testing.h"
#include "shared/util/rng.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

// THE SCRIPT HOST (HB-0395, plan creature_scripting sect. 2-3): owned by the world runtime, it holds the registry
// and every entity's hook table - one per creature (by ucid, built at add_npc and gone at remove_npc), per item
// instance (by script key), per map (by id) and the one world table - and picks each new creature's modifier.
//
// A creature with no scripts has no table: firing for it is one test of npc::scripted. Tables sit beside the npc,
// never in it, since self-tests copy an npc by value.

namespace hb::server::scripts
{

	class script_host
	{
	public:
		// Registers every script (all_scripts.h; a duplicate id or name throws), links them against the catalogs
		// (the spells a script names first) and builds the map and world instances. The catalogs outlive the
		// host; a reload swaps their contents in place, so the references stay good.
		script_host(const creature_service& creatures, const item_service& items, const map_service& maps,
		            const spell_service& spells, absent_reference_policy absent = absent_reference_policy::fault);
		~script_host() = default;
		script_host(const script_host&) = delete;
		script_host& operator=(const script_host&) = delete;
		script_host(script_host&&) = delete;
		script_host& operator=(script_host&&) = delete;

		// --- the registry, and the layers the settings / state / text side installs (script_layers.h) ---
		[[nodiscard]] script_registry& registry() { return m_registry; }
		[[nodiscard]] const script_registry& registry() const { return m_registry; }
		// Installing the state source rebuilds the map and world instances, so they too are handed their saved
		// state; creatures and items are built later (spawn, login) and ask it as they are.
		void set_state_source(script_state_source* source);
		void set_text_sink(script_text_sink* sink) { m_text = sink; }
		[[nodiscard]] script_text_sink* text_sink() const { return m_text; }
		// The world a context is made over, for the fire points that hold only the host (the static item points).
		void set_world(script_world* world) { m_world = world; }
		[[nodiscard]] script_world* world() const { return m_world; }
		// The world loop's clock, as the installed world tells it (0 with none).
		[[nodiscard]] double clock_seconds() const { return m_world != nullptr ? m_world->now_seconds() : 0.0; }
		// What every subscriber call has cost so far.
		[[nodiscard]] const script_cost& cost() const { return m_cost; }
		// The framework's own rolls (modifier picks, script_world's roll_percent / roll_between).
		[[nodiscard]] hb::shared::util::rng& roll() { return m_roll; }

		// --- creatures ---
		// The chance (0-100) a spawn rolls for a modifier: worldserver.json scripts.modifier_chance_percent, set by the
		// world at boot and on every reload (user, 2026-10-07: half of all spawns are plain).
		void set_modifier_chance_percent(int percent) { m_modifier_chance_percent = percent; }
		// Modifier selection as a creature is rolled (plan sect. 2c): the world's modifier chance, then the
		// modifiers whose filter matched it and whose accepts_spawn() takes this spawn, one by relative weight; a summon
		// considers only summon_use modifiers. none when it spawns plain.
		[[nodiscard]] entity_modifier_id pick_modifier(const npc& rolled, const creature_template& tmpl, bool summon);
		// Builds a creature's instances as it enters the world: entity script, then its modifier (npc::modifier;
		// a resumed creature takes the one the state layer saved), then behavior script - a summon
		// the same as a wild one of its type. Sets npc::scripted and npc::boss_mode; no table when nothing applies.
		void build_creature(npc& placed, bool resumed);
		// Tears its instances down as it leaves the world (remove_npc); the text layer drops its lines.
		void destroy_creature(const npc& leaving);
		// Its table, or nullptr: one test of npc::scripted before any lookup.
		[[nodiscard]] hook_table* creature_table(const npc& creature);
		// After a creatures reload (or a settings change a filter reads): the filter steps again, then every live
		// creature whose scripts changed is rebuilt, each kept script carrying its instance's state across. Returns
		// how many were rebuilt.
		std::size_t relink_creatures(std::vector<npc>& population);
		// The spells scripts name, checked again after a spells reload: a script naming one that is gone faults.
		void recheck_spells() { m_registry.link_spells(m_spells_catalog); }

		// --- items, maps and the world ---
		// An item instance entering a player's possession, and leaving it.
		void build_item(std::uint64_t item_key, int item_id);
		void destroy_item(std::uint64_t item_key);
		[[nodiscard]] hook_table* item_table(std::uint64_t item_key);
		[[nodiscard]] bool has_item_tables() const { return !m_items.empty(); }
		// One item instance a player holds, as an items reload hands them over.
		struct live_item
		{
			std::uint64_t item_key = 0;
			int item_id = 0;
		};
		// After an items reload: the item filter steps again, then every held instance whose script changed is
		// rebuilt (a new one built, a dropped one torn down). Returns how many changed.
		std::size_t relink_items(std::span<const live_item> held);
		[[nodiscard]] hook_table* map_table(std::int64_t map_id);
		[[nodiscard]] hook_table& world_table() { return m_world_table; }

		// --- firing (the game code's side) ---
		// Whether any script would hear this hook: a creature's own table, an item instance's, or (map, world and
		// player hooks) any table the hook reaches. The game asks before it works out anything only a hook needs.
		template <typename hook_type>
		[[nodiscard]] bool has_listener(const npc& creature)
		{
			static_assert(hook_type::family == hook_family::creature, "a creature hook is asked of a creature");
			return creature_hooks(creature, hook_type::id) != nullptr;
		}
		template <typename hook_type>
		[[nodiscard]] bool has_listener(std::uint64_t item_key)
		{
			static_assert(hook_type::family == hook_family::item, "an item hook is asked of an item instance");
			return item_hooks(item_key, hook_type::id) != nullptr;
		}
		template <typename hook_type>
		[[nodiscard]] bool has_listener() const
		{
			static_assert(hook_type::family == hook_family::map || hook_type::family == hook_family::world ||
			                  hook_type::family == hook_family::player,
			              "a creature or item hook is asked of its subject");
			constexpr hook_mask bit = hook_bit(hook_type::id);
			hook_mask heard = m_world_table.subscribed();
			if constexpr (hook_type::family != hook_family::world)
			{
				heard |= m_map_hooks;
			}
			if constexpr (hook_type::family == hook_family::player)
			{
				heard |= m_item_hooks;
			}
			return (heard & bit) != 0;
		}
		// THE FAST PATH behind fire_hook: the table a hook would fire into, or nullptr - for a creature one test of
		// npc::scripted and one bit test; a fire point builds no hook struct unless it got a table.
		[[nodiscard]] hook_table* creature_hooks(const npc& creature, hook_id id);
		[[nodiscard]] hook_table* item_hooks(std::uint64_t item_key, hook_id id);
		// A value a subscriber handed back that the game refused (a target that is not prey, a reach past the sight,
		// a gain the purse cannot hold): counted per hook, never logged per tick.
		void count_refused_answer(hook_id id) { ++m_refused_answers[static_cast<std::size_t>(id)]; }
		[[nodiscard]] std::size_t refused_answers(hook_id id) const
		{
			return m_refused_answers[static_cast<std::size_t>(id)];
		}
		// The attacks a creature declares (attack_options.h): its entity script's, else its behavior script's, an
		// active one either way; nullopt when neither declares. A throw faults that script and asks the next.
		[[nodiscard]] std::optional<attack_list> declared_attacks(const npc& creature);

		// A creature hook: that creature's own table.
		template <typename hook_type>
		hook_flow fire_creature(const npc& creature, hook_type& hook)
		{
			hook_table* table = creature_table(creature);
			return table != nullptr ? table->fire(hook) : hook_flow::continue_chain;
		}
		// A map hook: the world table, then the map's.
		template <typename hook_type>
		hook_flow fire_map(hook_type& hook, std::int64_t map_id)
		{
			return fire_across(hook, {&m_world_table, map_table(map_id)});
		}
		// A player hook (hook_catalogue sect. 8): the world table, then the player's map, then the item tables of
		// what the player has equipped (skipped whole while no item instance has a table).
		template <typename hook_type>
		hook_flow fire_player(hook_type& hook, std::int64_t map_id, std::span<const std::uint64_t> equipped_keys)
		{
			if (fire_map(hook, map_id) == hook_flow::end_chain)
			{
				return hook_flow::end_chain;
			}
			if (m_items.empty())
			{
				return hook_flow::continue_chain;
			}
			for (const std::uint64_t item_key : equipped_keys)
			{
				hook_table* table = item_table(item_key);
				if (table != nullptr && table->fire(hook) == hook_flow::end_chain)
				{
					return hook_flow::end_chain;
				}
			}
			return hook_flow::continue_chain;
		}

		// --- state: every built instance, for the state layer's periodic and shutdown writes ---
		using instance_visitor = std::function<void(const script_entry&, const instance_key&, const script&)>;
		void for_each_instance(const instance_visitor& visit) const;
		// The same walk with each instance's save_state already taken inside the framework's guard (a throw
		// disables the script with one message): only persisted instances, and only a state that is not null.
		using state_visitor = std::function<void(const script_entry&, const instance_key&, const nlohmann::json&)>;
		void for_each_saved_state(const state_visitor& visit);

#ifdef DEF_CLAUDE_TESTING
		// Self-test seams: a registry of probe scripts in place of the real one (every table torn down first, the
		// map and world tables rebuilt from it), and a fixed seed for the framework's rolls.
		void self_test_replace_registry(script_registry registry);
		void self_test_seed(std::uint64_t seed) { m_roll.seed(seed); }
		[[nodiscard]] std::size_t self_test_creature_tables() const { return m_creatures.size(); }
#endif

	private:
		// The modifier chance is rolled as dice(1, 100).
		static constexpr int percent_whole = 100;

		// One modifier a spawn may take, with its weight as it stood at the pick.
		struct weighted_modifier
		{
			entity_modifier_entry* entry = nullptr;
			int weight = 0;
		};
		// Its weight when this spawn may take it, else 0; a throw from its accepts_spawn() or weight() faults it.
		[[nodiscard]] static int eligible_weight(entity_modifier_entry& modifier, const creature_view& rolled,
		                                         bool summon);
		// A script's save_state inside the guard: null when it throws (the script is then faulted).
		[[nodiscard]] static nlohmann::json guarded_save_state(script_entry& entry, const script& instance);
		// Visits every table: the world's, the maps', the creatures', the items'.
		template <typename visitor_type>
		void for_each_table(const visitor_type& visit) const;

		// Which scripts a creature runs: the entries a build or a relink resolves for it.
		struct creature_set
		{
			script_entry* entity = nullptr;
			script_entry* modifier = nullptr;
			script_entry* behavior = nullptr;

			[[nodiscard]] bool operator==(const creature_set&) const = default;
		};
		[[nodiscard]] creature_set resolve_creature(const npc& creature) const;
		// Builds the table for a resolved set (none when nothing built), each instance handed `carried` state when
		// it holds one for its entry, else the state layer's saved state; sets npc::scripted and npc::boss_mode.
		void build_creature_table(npc& creature, const creature_set& set,
		                          const std::unordered_map<const script_entry*, nlohmann::json>& carried);
		// The state the state layer saved for this entity, when it is persisted and a layer is installed.
		[[nodiscard]] const nlohmann::json* saved_state_of(const script_entry& entry, const instance_key& key) const;
		// The map and world tables, from the registry as linked.
		void build_world_tables();
		// The registry linked against every catalog.
		void link_all();

		const creature_service& m_creatures_catalog;
		const item_service& m_items_catalog;
		const map_service& m_maps_catalog;
		const spell_service& m_spells_catalog;
		script_registry m_registry;
		script_cost m_cost;
		script_state_source* m_state = nullptr;
		script_text_sink* m_text = nullptr;
		script_world* m_world = nullptr;
		// Every hook some map table / some item table subscribed: what has_listener tests.
		// The item union only grows while instances come and go (a stale bit costs one walk of a player's gear).
		hook_mask m_map_hooks = 0;
		hook_mask m_item_hooks = 0;
		std::array<std::size_t, hook_count> m_refused_answers{};
		hb::shared::util::rng m_roll;
		int m_modifier_chance_percent = 0; // the world sets it; 0 = no spawn takes a modifier
		// Declared after the registry, so every instance dies before the entry whose settings it reads.
		std::unordered_map<std::uint32_t, hook_table> m_creatures;
		std::unordered_map<std::uint64_t, hook_table> m_items;
		std::unordered_map<std::int64_t, hook_table> m_maps;
		hook_table m_world_table{m_cost};
		// The modifier picks' working list, kept so a spawn allocates nothing once warm.
		std::vector<weighted_modifier> m_pick_scratch;
	};

} // namespace hb::server::scripts
