#pragma once

#include "server/scripts/hook_context.h"
#include "server/scripts/script.h"
#include "server/scripts/script_entry.h"
#include "server/scripts/script_setting_fields.h"
#include "server/scripts/script_strings.h"
#include "server/scripts/script_types.h"

#include <nlohmann/json.hpp>

#include <concepts>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

// BINDING A SCRIPT CLASS TO A REGISTRY ENTRY (HB-0395): registry.add<my_script>(id) wraps the class's static
// shared side in the entry interface, so a script is one class and one line in its kind's register list.
//
// What a script class declares (static members are the shared side, plan script_examples.md):
//   static constexpr std::string_view script_name;           required, unique within its kind
//   static constexpr script_flags flags;                     optional, default {}
//   using settings_type = <struct>;                          optional; the struct is the whole settings contract
//     (script_setting_fields.h): its member initializers are the defaults, its static `fields` table names each
//     key and its bounds, an optional check(fault) judges the fields together. The framework reads, writes and
//     defaults from that table; the script writes no settings code.
//   a constructor taking const settings_type& (or none, with no settings_type)
//   static bool applies_to(const creature_template&)         entity, behavior, modifier (or (target, settings))
//   static bool applies_to(const item_definition&)           item
//   static bool applies_to(const map_identity&)              map
//   static bool accepts_spawn(const creature_view&)          modifier, optional (default: every spawn)
//   settings_type::weight (an int)                           modifier, required
//   attack_list attacks() const                              entity, behavior, optional (attack_options.h)
//   static <range of creature_ref / item_ref / map_ref / spell_ref> references()   optional, checked at link
// A script whose entries differ only in data (one class, many configs) writes its own entry class instead.

namespace hb::server::scripts
{

	// The settings of a script with nothing to tune: an empty document either way.
	struct no_settings
	{
		static constexpr std::tuple<> fields{};
	};

	// The kind each id enum names, specialised beside each enum (entity_scripts.h, behavior_scripts.h, ...).
	template <typename id_type>
	inline constexpr bool is_script_id = false;
	template <typename id_type>
	inline constexpr script_type script_id_kind = script_type::entity;

	template <typename script_class>
	concept declares_settings = requires { typename script_class::settings_type; };
	template <typename settings_type>
	concept declares_setting_fields = requires { settings_type::fields; };
	// An optional static default_localization() on the settings struct: the texts its default file ships with.
	template <typename settings_type>
	concept declares_default_localization = requires {
		{ settings_type::default_localization() } -> std::convertible_to<localization_block>;
	};
	template <typename script_class>
	concept declares_flags = requires {
		{ script_class::flags } -> std::convertible_to<script_flags>;
	};
	template <typename script_class>
	concept declares_references = requires { script_class::references(); };
	template <typename script_class>
	concept declares_accepts_spawn = requires(const creature_view& creature) {
		{ script_class::accepts_spawn(creature) } -> std::convertible_to<bool>;
	};
	template <typename script_class>
	concept declares_attacks = requires(const script_class& instance) {
		{ instance.attacks() } -> std::convertible_to<attack_list>;
	};

	template <typename script_class>
	struct settings_of
	{
		using type = no_settings;
	};
	template <declares_settings script_class>
	struct settings_of<script_class>
	{
		using type = typename script_class::settings_type;
	};

	// The settings, defaults, references and factory every bound kind shares.
	template <typename script_class, typename base_entry>
	class bound_entry : public base_entry
	{
	public:
		using settings_type = typename settings_of<script_class>::type;
		static_assert(declares_setting_fields<settings_type>,
		              "a settings struct declares its fields table (script_setting_fields.h)");

		explicit bound_entry(std::uint16_t id)
			: base_entry(script_class::kind, id, script_class::script_name, flags_of())
		{
		}

		// All or nothing: a fresh default struct takes the file's keys, and only a clean read replaces the live one.
		[[nodiscard]] bool read_settings(const nlohmann::json& document, std::string& fault) override
		{
			settings_type parsed{};
			if (!read_setting_fields(document, parsed, fault))
			{
				return false;
			}
			m_settings = std::move(parsed);
			return true;
		}

		[[nodiscard]] nlohmann::ordered_json default_settings() const override
		{
			return write_setting_fields(settings_type{});
		}

		[[nodiscard]] localization_block default_localization() const override
		{
			if constexpr (declares_default_localization<settings_type>)
			{
				return settings_type::default_localization();
			}
			else
			{
				return {};
			}
		}

		[[nodiscard]] bool knows_settings_key(std::string_view key) const override
		{
			return has_setting_field<settings_type>(key);
		}

		void reset_settings() override
		{
			m_settings = settings_type{};
		}

		[[nodiscard]] std::vector<named_reference> references() const override
		{
			std::vector<named_reference> named;
			if constexpr (declares_references<script_class>)
			{
				for (const auto& reference : script_class::references())
				{
					named.emplace_back(reference);
				}
			}
			return named;
		}

		[[nodiscard]] std::unique_ptr<script> create() const override
		{
			if constexpr (declares_settings<script_class>)
			{
				return std::make_unique<script_class>(m_settings);
			}
			else
			{
				return std::make_unique<script_class>();
			}
		}

	protected:
		[[nodiscard]] const settings_type& settings() const { return m_settings; }

		// The filter step, with the settings when the script's filter reads them.
		template <typename target_type>
		[[nodiscard]] bool ask_applies_to(const target_type& target) const
		{
			if constexpr (requires { script_class::applies_to(target, m_settings); })
			{
				return script_class::applies_to(target, m_settings);
			}
			else
			{
				return script_class::applies_to(target);
			}
		}

	private:
		[[nodiscard]] static script_flags flags_of()
		{
			if constexpr (declares_flags<script_class>)
			{
				return script_class::flags;
			}
			else
			{
				return script_flags{};
			}
		}

		settings_type m_settings{};
	};

	template <typename script_class>
	class bound_creature_entry final : public bound_entry<script_class, creature_script_entry>
	{
	public:
		using bound_entry<script_class, creature_script_entry>::bound_entry;

		[[nodiscard]] bool applies_to(const creature_template& creature) const override
		{
			return this->ask_applies_to(creature);
		}

		[[nodiscard]] bool declares_attacks() const override
		{
			return scripts::declares_attacks<script_class>;
		}

		[[nodiscard]] attack_list attacks_of(const script& instance) const override
		{
			if constexpr (scripts::declares_attacks<script_class>)
			{
				return static_cast<const script_class&>(instance).attacks();
			}
			else
			{
				return {};
			}
		}
	};

	template <typename script_class>
	class bound_modifier_entry final : public bound_entry<script_class, entity_modifier_entry>
	{
	public:
		using bound_entry<script_class, entity_modifier_entry>::bound_entry;
		static_assert(!scripts::declares_attacks<script_class>,
		              "a modifier declares no attacks: it changes the pick in creature_before_attack");

		[[nodiscard]] bool applies_to(const creature_template& creature) const override
		{
			return this->ask_applies_to(creature);
		}

		[[nodiscard]] bool accepts_spawn(const creature_view& creature) const override
		{
			if constexpr (declares_accepts_spawn<script_class>)
			{
				return script_class::accepts_spawn(creature);
			}
			else
			{
				return true;
			}
		}

		[[nodiscard]] int weight() const override
		{
			return this->settings().weight;
		}
	};

	template <typename script_class>
	class bound_item_entry final : public bound_entry<script_class, item_script_entry>
	{
	public:
		using bound_entry<script_class, item_script_entry>::bound_entry;

		[[nodiscard]] bool applies_to(const item_definition& item) const override
		{
			return this->ask_applies_to(item);
		}
	};

	template <typename script_class>
	class bound_map_entry final : public bound_entry<script_class, map_script_entry>
	{
	public:
		using bound_entry<script_class, map_script_entry>::bound_entry;

		[[nodiscard]] bool applies_to(const map_identity& map) const override
		{
			return this->ask_applies_to(map);
		}
	};

	template <typename script_class>
	class bound_world_entry final : public bound_entry<script_class, world_script_entry>
	{
	public:
		using bound_entry<script_class, world_script_entry>::bound_entry;
	};

	// The entry for a script class under its kind's id: the right bound kind, checked against the id enum.
	template <typename script_class, typename id_type>
	[[nodiscard]] std::unique_ptr<script_entry> bind_script(id_type id)
	{
		static_assert(is_script_id<id_type>, "register a script under its kind's id enum");
		static_assert(script_id_kind<id_type> == script_class::kind, "the id enum names another kind of script");
		static_assert(std::is_base_of_v<script, script_class>, "a script class derives from a script kind");
		const auto raw = static_cast<std::uint16_t>(id);
		if constexpr (script_class::kind == script_type::entity || script_class::kind == script_type::behavior)
		{
			return std::make_unique<bound_creature_entry<script_class>>(raw);
		}
		else if constexpr (script_class::kind == script_type::entity_modifier)
		{
			return std::make_unique<bound_modifier_entry<script_class>>(raw);
		}
		else if constexpr (script_class::kind == script_type::item)
		{
			return std::make_unique<bound_item_entry<script_class>>(raw);
		}
		else if constexpr (script_class::kind == script_type::map)
		{
			return std::make_unique<bound_map_entry<script_class>>(raw);
		}
		else
		{
			return std::make_unique<bound_world_entry<script_class>>(raw);
		}
	}

} // namespace hb::server::scripts
