#pragma once

#include "server/scripts/all_scripts.h"
#include "server/scripts/hooks.h"
#include "server/scripts/script.h"
#include "server/scripts/script_binding.h"
#include "server/scripts/script_entry.h"
#include "server/scripts/hook_table.h"

#include "shared/util/claude_testing.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// THE SELF-TEST'S PROBE SCRIPTS (HB-0395, plan creature_scripting sect. 8), Debug builds only: scripts whose filter,
// flags, weight, answer and edits a test sets at registration, each recording what it heard in a journal the test
// owns. Their ids sit in each kind's reserved probe range (probe_script_id_first); no world registry holds them.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server::scripts
{

	// Every hook a probe can subscribe, and what it subscribes when a test names nothing: the two hooks the
	// framework's own tests drive.
	inline constexpr hook_mask every_hook = (hook_mask{1} << hook_count) - 1;
	inline constexpr hook_mask default_probe_hooks =
		hook_bit(hook_id::creature_choose_target) | hook_bit(hook_id::player_experience_gaining);
	// What a probe records for a field its hook does not carry.
	inline constexpr std::int64_t probe_absent = -1;

	// One subscriber call as a probe heard it: which script, which hook, how many calls that one instance had heard
	// before it, and what the hook carried (probe_absent where it carries no such field).
	struct probe_call
	{
		std::string script;
		hook_id hook = hook_id::creature_spawned;
		std::uint64_t seen = 0; // the reference field as it arrived: a target, else the amount
		std::uint64_t instance_calls = 0;
		std::uint64_t subject = 0;          // the item guid, else the player, else the victim, else the creature
		std::int64_t cause = probe_absent;  // cause / reason / delivery / source / pool, as the enum's value
		std::int64_t other = probe_absent;  // attacker / killer / victim / lost target / creature / map
		std::int64_t base = probe_absent;   // the base_ value
		std::int64_t spell = probe_absent;  // a spell id, input or field
		std::int64_t kind = probe_absent;   // an item id or a creature id
		std::int64_t victim = probe_absent; // a victim_kind
		bool flag = false;                  // a bool reference field as it arrived (retaliate, consume)
		bool critical = false;              // a critical field as it arrived (choose_action, damage_outgoing)
		std::int64_t reach = probe_absent;  // a reach_tiles field as it arrived
	};

	struct probe_journal
	{
		std::vector<probe_call> calls;
		std::size_t built = 0;
		std::size_t destroyed = 0;
	};

	// What a probe does, set by the test at registration.
	struct probe_config
	{
		std::vector<int> creature_ids; // its filter step: entity, behavior, modifier
		std::vector<int> item_ids;
		std::vector<std::int64_t> map_ids;
		script_flags flags;
		int weight = 0;      // a modifier's share
		bool accepts = true; // a modifier's per-spawn answer
		hook_mask hooks = default_probe_hooks; // what it subscribes
		hook_flow flow = hook_flow::proceed;   // what every subscriber answers
		bool throws = false;                   // every subscriber throws instead
		std::uint32_t retarget_to = 0;         // a target_id field: written over it when not 0
		std::optional<std::int64_t> amount_to; // the numeric reference field (amount, damage, cost, ...): set to this
		std::int64_t amount_add = 0;           // then this added
		std::optional<bool> flag_to;           // a bool reference field (retaliate, consume)
		std::int32_t spell_to = 0;             // a spell reference field (choose_action, death): when not 0
		std::optional<cast_target_rule> rule_to;
		std::optional<bool> critical_to; // choose_action's critical
		std::optional<int> reach_to;     // choose_action's reach_tiles
		std::string subtitle_key; // creature_spawned: its subtitle line set to this raw text
		std::vector<named_reference> references;
		probe_journal* journal = nullptr;
	};

	// --- what a probe reads off a hook and writes into it, whichever fields the hook carries ---

	template <typename hook_type>
	[[nodiscard]] std::int64_t probe_amount(const hook_type& hook)
	{
		if constexpr (requires(hook_type& h) { h.amount = 0; })
		{
			return static_cast<std::int64_t>(hook.amount);
		}
		else if constexpr (requires(hook_type& h) { h.damage = 0; })
		{
			return hook.damage;
		}
		else if constexpr (requires(hook_type& h) { h.mana_cost = 0; })
		{
			return hook.mana_cost;
		}
		else if constexpr (requires(hook_type& h) { h.experience = 0; })
		{
			return static_cast<std::int64_t>(hook.experience);
		}
		else if constexpr (requires(hook_type& h) { h.cooldown_ms = 0; })
		{
			return hook.cooldown_ms;
		}
		else
		{
			return 0;
		}
	}

	template <typename field_type>
	void probe_set_number(field_type& field, const probe_config& config)
	{
		if (config.amount_to.has_value())
		{
			field = static_cast<field_type>(*config.amount_to);
		}
		field = static_cast<field_type>(static_cast<std::int64_t>(field) + config.amount_add);
	}

	template <typename hook_type>
	void probe_edit_amount(hook_type& hook, const probe_config& config)
	{
		if constexpr (requires(hook_type& h) { h.amount = 0; })
		{
			probe_set_number(hook.amount, config);
		}
		else if constexpr (requires(hook_type& h) { h.damage = 0; })
		{
			probe_set_number(hook.damage, config);
		}
		else if constexpr (requires(hook_type& h) { h.mana_cost = 0; })
		{
			probe_set_number(hook.mana_cost, config);
		}
		else if constexpr (requires(hook_type& h) { h.experience = 0; })
		{
			probe_set_number(hook.experience, config);
		}
		else if constexpr (requires(hook_type& h) { h.cooldown_ms = 0; })
		{
			probe_set_number(hook.cooldown_ms, config);
		}
	}

	template <typename hook_type>
	void probe_edit(hook_type& hook, const probe_config& config)
	{
		if constexpr (requires(hook_type& h) { h.target_id = std::uint32_t{}; })
		{
			if (config.retarget_to != 0)
			{
				hook.target_id = config.retarget_to;
			}
		}
		probe_edit_amount(hook, config);
		if constexpr (requires(hook_type& h) { h.spell_id = std::int32_t{}; })
		{
			if (config.spell_to != 0)
			{
				hook.spell_id = config.spell_to;
			}
		}
		if constexpr (requires(hook_type& h) { h.death_spell_id = std::int32_t{}; })
		{
			if (config.spell_to != 0)
			{
				hook.death_spell_id = config.spell_to;
			}
		}
		if constexpr (requires(hook_type& h) { h.target_rule = cast_target_rule{}; })
		{
			if (config.rule_to.has_value())
			{
				hook.target_rule = *config.rule_to;
			}
		}
		if constexpr (requires(hook_type& h) { h.retaliate = bool{}; })
		{
			if (config.flag_to.has_value())
			{
				hook.retaliate = *config.flag_to;
			}
		}
		if constexpr (requires(hook_type& h) { h.critical = bool{}; })
		{
			if (config.critical_to.has_value())
			{
				hook.critical = *config.critical_to;
			}
		}
		if constexpr (requires(hook_type& h) { h.reach_tiles = int{}; })
		{
			if (config.reach_to.has_value())
			{
				hook.reach_tiles = *config.reach_to;
			}
		}
		if constexpr (requires(hook_type& h) { h.consume = bool{}; })
		{
			if (config.flag_to.has_value())
			{
				hook.consume = *config.flag_to;
			}
		}
	}

	// Who a hook is about: the item, else the player, else a struck victim, else the creature of the context.
	template <typename hook_type>
	[[nodiscard]] std::uint64_t probe_subject(const hook_type& hook)
	{
		if constexpr (requires { hook.item_guid; })
		{
			return hook.item_guid;
		}
		else if constexpr (requires { hook.player_id; })
		{
			return hook.player_id;
		}
		else if constexpr (requires { hook.victim_id; hook.attacker_id; })
		{
			return hook.victim_id;
		}
		else
		{
			return hook.context.has_creature() ? hook.context.view().guid() : 0;
		}
	}

	// Why it fired: the hook's cause, reason, delivery, source or pool, as the enum's value.
	template <typename hook_type>
	[[nodiscard]] std::int64_t probe_cause(const hook_type& hook)
	{
		if constexpr (requires { hook.cause; })
		{
			return static_cast<std::int64_t>(hook.cause);
		}
		else if constexpr (requires { hook.reason; })
		{
			return static_cast<std::int64_t>(hook.reason);
		}
		else if constexpr (requires { hook.delivery; })
		{
			return static_cast<std::int64_t>(hook.delivery);
		}
		else if constexpr (requires { hook.source; })
		{
			return static_cast<std::int64_t>(hook.source);
		}
		else if constexpr (requires { hook.pool; })
		{
			return static_cast<std::int64_t>(hook.pool);
		}
		else
		{
			return probe_absent;
		}
	}

	// The other party: an attacker, killer, victim, lost target, killed creature, current target or map.
	template <typename hook_type>
	[[nodiscard]] std::int64_t probe_other(const hook_type& hook)
	{
		if constexpr (requires { hook.attacker_id; })
		{
			return hook.attacker_id;
		}
		else if constexpr (requires { hook.killer_id; })
		{
			return hook.killer_id;
		}
		else if constexpr (requires { hook.victim_id; })
		{
			return hook.victim_id;
		}
		else if constexpr (requires { hook.lost_target_id; })
		{
			return hook.lost_target_id;
		}
		else if constexpr (requires { hook.creature_guid; })
		{
			return hook.creature_guid;
		}
		else if constexpr (requires { hook.current_target_id; })
		{
			return hook.current_target_id;
		}
		else if constexpr (requires { hook.map_id; })
		{
			return hook.map_id;
		}
		else
		{
			return probe_absent;
		}
	}

	template <typename hook_type>
	[[nodiscard]] std::int64_t probe_base(const hook_type& hook)
	{
		if constexpr (requires { hook.base_amount; })
		{
			return static_cast<std::int64_t>(hook.base_amount);
		}
		else if constexpr (requires { hook.base_damage; })
		{
			return hook.base_damage;
		}
		else if constexpr (requires { hook.base_cost; })
		{
			return hook.base_cost;
		}
		else if constexpr (requires { hook.base_experience; })
		{
			return static_cast<std::int64_t>(hook.base_experience);
		}
		else
		{
			return probe_absent;
		}
	}

	// The hook's inputs as one journal line (its script and instance count are the probe's to add).
	template <typename hook_type>
	[[nodiscard]] probe_call probe_read(const hook_type& hook)
	{
		probe_call call;
		call.hook = hook_type::id;
		if constexpr (requires(hook_type& h) { h.target_id = std::uint32_t{}; })
		{
			call.seen = hook.target_id;
		}
		else
		{
			call.seen = static_cast<std::uint64_t>(probe_amount(hook));
		}
		call.subject = probe_subject(hook);
		call.cause = probe_cause(hook);
		call.other = probe_other(hook);
		call.base = probe_base(hook);
		if constexpr (requires { hook.spell_id; })
		{
			call.spell = hook.spell_id;
		}
		else if constexpr (requires { hook.death_spell_id; })
		{
			call.spell = hook.death_spell_id;
		}
		if constexpr (requires { hook.item_id; })
		{
			call.kind = hook.item_id;
		}
		else if constexpr (requires { hook.creature_id; })
		{
			call.kind = hook.creature_id;
		}
		if constexpr (requires { hook.victim; })
		{
			call.victim = static_cast<std::int64_t>(hook.victim);
		}
		if constexpr (requires { hook.critical; })
		{
			call.critical = hook.critical;
		}
		if constexpr (requires { hook.reach_tiles; })
		{
			call.reach = hook.reach_tiles;
		}
		if constexpr (requires { hook.retaliate; })
		{
			call.flag = hook.retaliate;
		}
		else if constexpr (requires { hook.consume; })
		{
			call.flag = hook.consume;
		}
		return call;
	}

	// One probe instance. It subscribes to the hooks its config names, records each call, applies its edits, then
	// answers its flow (or throws). Its state is how many calls it heard.
	template <typename kind_base>
	class probe_script final : public kind_base
	{
	public:
		probe_script(const probe_config& config, std::string_view name) : m_config(config), m_name(name)
		{
			++m_config.journal->built;
		}
		~probe_script() override
		{
			++m_config.journal->destroyed;
		}

		void subscribe(hook_subscriptions& hooks) override
		{
			subscribe_each<creature_spawned, creature_woke, creature_despawned, creature_template_reloaded,
			               creature_choose_target, creature_choose_action, creature_decide, creature_target_lost,
			               creature_hit, creature_death, damage_taking, creature_damage_outgoing, creature_mana_regen,
			               creature_spell_cost, creature_hp_regen, creature_cast_refused, item_use, item_equipping,
			               item_unequipped, item_durability_loss, item_broken, map_player_entered, map_player_left,
			               global_boot_done, global_shutdown, global_tick, player_experience_gaining,
			               player_damage_dealing, player_gold_gaining, player_killed_creature, player_died,
			               player_spell_cost, player_regen>(hooks);
		}

		[[nodiscard]] nlohmann::json save_state() const override
		{
			return {{"calls", m_calls}};
		}
		[[nodiscard]] bool load_state(const nlohmann::json& state) override
		{
			if (!state.is_object() || !state.contains("calls") || !state.at("calls").is_number_unsigned())
			{
				return false;
			}
			m_calls = state.at("calls").get<std::uint64_t>();
			return true;
		}

	private:
		template <typename... hook_types>
		void subscribe_each(hook_subscriptions& hooks)
		{
			static_assert(sizeof...(hook_types) == hook_count, "a probe can subscribe every hook");
			(subscribe_one<hook_types>(hooks), ...);
		}
		template <typename hook_type>
		void subscribe_one(hook_subscriptions& hooks)
		{
			if ((m_config.hooks & hook_bit(hook_type::id)) != 0)
			{
				hooks.subscribe<hook_type>(this, &probe_script::template on_hook<hook_type>);
			}
		}
		template <typename hook_type>
		hook_flow on_hook(hook_type& hook)
		{
			probe_call call = probe_read(hook);
			call.script = m_name;
			call.instance_calls = m_calls;
			m_config.journal->calls.push_back(std::move(call));
			++m_calls;
			probe_edit(hook, m_config);
			if constexpr (std::is_same_v<hook_type, creature_spawned>)
			{
				if (!m_config.subtitle_key.empty())
				{
					hook.context.set_subtitle(m_config.subtitle_key);
				}
			}
			if (m_config.throws)
			{
				throw std::runtime_error("probe fault");
			}
			return m_config.flow;
		}

		const probe_config& m_config;
		std::string m_name;
		std::uint64_t m_calls = 0;
	};

	// The entry side every probe kind shares: no settings beyond a document holding "refuse" (read as a bad file).
	template <typename entry_base, typename kind_base>
	class probe_entry_core : public entry_base
	{
	public:
		probe_entry_core(std::uint16_t id, std::string_view name, probe_config config)
			: entry_base(kind_base::kind, id, name, config.flags), m_config(std::move(config))
		{
		}

		[[nodiscard]] bool read_settings(const nlohmann::json& document, std::string& fault) override
		{
			if (document.contains("refuse"))
			{
				fault = "the probe was told to refuse";
				return false;
			}
			return true;
		}
		[[nodiscard]] nlohmann::json default_settings() const override
		{
			return nlohmann::json::object();
		}
		void reset_settings() override
		{
		}
		[[nodiscard]] std::vector<named_reference> references() const override
		{
			return m_config.references;
		}
		[[nodiscard]] std::unique_ptr<script> create() const override
		{
			return std::make_unique<probe_script<kind_base>>(m_config, this->name());
		}

	protected:
		probe_config m_config;
	};

	template <typename kind_base>
	class probe_creature_entry final : public probe_entry_core<creature_script_entry, kind_base>
	{
	public:
		using probe_entry_core<creature_script_entry, kind_base>::probe_entry_core;

		[[nodiscard]] bool targets(const creature_template& creature) const override
		{
			const std::vector<int>& ids = this->m_config.creature_ids;
			return std::find(ids.begin(), ids.end(), creature.id) != ids.end();
		}
	};

	class probe_modifier_entry final : public probe_entry_core<entity_modifier_entry, entity_modifier_script>
	{
	public:
		using probe_entry_core<entity_modifier_entry, entity_modifier_script>::probe_entry_core;

		[[nodiscard]] bool targets(const creature_template& creature) const override
		{
			const std::vector<int>& ids = m_config.creature_ids;
			return std::find(ids.begin(), ids.end(), creature.id) != ids.end();
		}
		[[nodiscard]] bool accepts([[maybe_unused]] const creature_view& creature) const override
		{
			return m_config.accepts;
		}
		[[nodiscard]] int weight() const override
		{
			return m_config.weight;
		}
	};

	class probe_item_entry final : public probe_entry_core<item_script_entry, item_script>
	{
	public:
		using probe_entry_core<item_script_entry, item_script>::probe_entry_core;

		[[nodiscard]] bool targets(const item_definition& item) const override
		{
			const std::vector<int>& ids = m_config.item_ids;
			return std::find(ids.begin(), ids.end(), item.id) != ids.end();
		}
	};

	class probe_map_entry final : public probe_entry_core<map_script_entry, map_script>
	{
	public:
		using probe_entry_core<map_script_entry, map_script>::probe_entry_core;

		[[nodiscard]] bool targets(const map_identity& map) const override
		{
			const std::vector<std::int64_t>& ids = m_config.map_ids;
			return std::find(ids.begin(), ids.end(), map.id) != ids.end();
		}
	};

	class probe_global_entry final : public probe_entry_core<global_event_entry, global_event_script>
	{
	public:
		using probe_entry_core<global_event_entry, global_event_script>::probe_entry_core;
	};

	// A probe entry of the kind its id names.
	template <typename id_type>
	[[nodiscard]] std::unique_ptr<script_entry> make_probe(id_type id, std::string_view name, probe_config config)
	{
		static_assert(is_script_id<id_type>, "a probe takes its kind's id enum");
		const auto raw = static_cast<std::uint16_t>(id);
		constexpr script_type kind = script_id_kind<id_type>;
		if constexpr (kind == script_type::entity)
		{
			return std::make_unique<probe_creature_entry<entity_script>>(raw, name, std::move(config));
		}
		else if constexpr (kind == script_type::behavior)
		{
			return std::make_unique<probe_creature_entry<behavior_script>>(raw, name, std::move(config));
		}
		else if constexpr (kind == script_type::entity_modifier)
		{
			return std::make_unique<probe_modifier_entry>(raw, name, std::move(config));
		}
		else if constexpr (kind == script_type::item)
		{
			return std::make_unique<probe_item_entry>(raw, name, std::move(config));
		}
		else if constexpr (kind == script_type::map)
		{
			return std::make_unique<probe_map_entry>(raw, name, std::move(config));
		}
		else
		{
			return std::make_unique<probe_global_entry>(raw, name, std::move(config));
		}
	}

	// A probe bound the ordinary way (registry.add<...>), so the binding's settings path is tested: its weight and
	// the one creature type its filter step reads from its settings.
	struct probe_tunable_settings
	{
		int weight = 0;
		int creature_id = 0;
	};

	class probe_tunable_modifier final : public entity_modifier_script
	{
	public:
		static constexpr std::string_view script_name = "probe_tunable";
		using settings_type = probe_tunable_settings;
		static constexpr int default_weight = 10;

		explicit probe_tunable_modifier([[maybe_unused]] const settings_type& settings) {}

		[[nodiscard]] static settings_type default_settings()
		{
			return {.weight = default_weight, .creature_id = 0};
		}
		[[nodiscard]] static bool read_settings(const nlohmann::json& document, settings_type& settings,
		                                        std::string& fault)
		{
			for (const auto& [key, field] : {std::pair{"weight", &settings.weight},
			                                 std::pair{"creature_id", &settings.creature_id}})
			{
				if (!document.contains(key))
				{
					continue;
				}
				if (!document.at(key).is_number_integer() || document.at(key).get<int>() < 0)
				{
					fault = std::string(key) + " must be a whole number, 0 or more";
					return false;
				}
				*field = document.at(key).get<int>();
			}
			return true;
		}
		[[nodiscard]] static nlohmann::json write_settings(const settings_type& settings)
		{
			return {{"weight", settings.weight}, {"creature_id", settings.creature_id}};
		}
		[[nodiscard]] static bool targets(const creature_template& creature, const settings_type& settings)
		{
			return creature.id == settings.creature_id;
		}

		void subscribe([[maybe_unused]] hook_subscriptions& hooks) override {}
	};

} // namespace hb::server::scripts

#endif // DEF_CLAUDE_TESTING
