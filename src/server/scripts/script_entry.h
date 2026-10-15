#pragma once

#include "server/scripts/attack_options.h"
#include "server/scripts/script.h"
#include "server/scripts/script_strings.h"
#include "server/scripts/script_types.h"

#include "server/creature_service.h"
#include "server/item_service.h"
#include "server/map_service.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// THE REGISTRY ENTRY: the shared side of one registered script (HB-0395, plan creature_scripting sect. 3-5) - its
// identity, its settings, its filter step and the factory that builds one instance per entity. Every instance of
// a script reads its entry's settings by reference, so a settings change reaches them all at their next hook.
//
// The settings and state layer (the script files, plan sect. 5 and 5a) plugs in here: it reads a script's file and
// hands the parsed document to read_settings, writes default_settings when the file is missing, calls
// reset_settings for a bad file at boot, and flips set_enabled for a file that goes bad (and good again) while
// running. Per-instance state is script::save_state / load_state (script.h).

namespace hb::server::scripts
{

	class creature_view;

	class script_entry
	{
	public:
		virtual ~script_entry() = default;
		script_entry(const script_entry&) = delete;
		script_entry& operator=(const script_entry&) = delete;
		script_entry(script_entry&&) = delete;
		script_entry& operator=(script_entry&&) = delete;

		// --- identity ---
		[[nodiscard]] script_type type() const { return m_type; }
		// The value of its kind's id enum (entity_script_id, behavior_script_id, ...): never reused, used in logs.
		[[nodiscard]] std::uint16_t id() const { return m_id; }
		// Unique within its kind.
		[[nodiscard]] std::string_view name() const { return m_name; }
		// <script_type>_<name> (plan sect. 5): the settings file is <stem>.json, the state file <stem>.state.json.
		[[nodiscard]] const std::string& file_stem() const { return m_file_stem; }
		[[nodiscard]] script_flags flags() const { return m_flags; }

		// --- settings binding (the settings layer drives these; the entry owns the values) ---
		// Reads a parsed settings document into the script's settings, starting from the code defaults, all or
		// nothing: on false `fault` says why and the settings in force are unchanged. The document is the whole
		// file (its `localization` block included, which the script ignores).
		[[nodiscard]] virtual bool read_settings(const nlohmann::json& document, std::string& fault) = 0;
		// The code defaults as a document, keys in the settings table's order: what a missing file is written from.
		[[nodiscard]] virtual nlohmann::ordered_json default_settings() const = 0;
		// The `localization` block a missing file is written with (the script's own texts, locale -> key -> text);
		// empty for a script with none.
		[[nodiscard]] virtual localization_block default_localization() const { return {}; }
		// Whether a top-level settings key is one this script reads; a file's other keys are warned about and
		// ignored. An entry that reads its document itself knows every key.
		[[nodiscard]] virtual bool knows_settings_key([[maybe_unused]] std::string_view key) const { return true; }
		// Back to the code defaults: a bad file at boot runs on them.
		virtual void reset_settings() = 0;
		// The settings layer's switch (plan sect. 5): off while its file is bad. A disabled script keeps its
		// instances, and they fall through to the next script down or the default code.
		[[nodiscard]] bool enabled() const { return m_enabled; }
		void set_enabled(bool enabled) { m_enabled = enabled; }

		// --- faults (the framework's) ---
		// A subscriber threw, an instance failed to build, or a named id failed the link check: off until restart.
		[[nodiscard]] bool faulted() const { return m_faulted; }
		[[nodiscard]] const std::string& fault() const { return m_fault; }
		// Disables the script, with one error line naming it and `what` - the first time only.
		void record_fault(std::string_view what);
		// Disables it as record_fault does, with a debug line only: its target is absent from a trimmed catalog.
		void record_absent(std::string_view what);
		// Whether its subscribers run: enabled and not faulted.
		[[nodiscard]] bool active() const { return m_enabled && !m_faulted; }
		// A subscriber ran past the time budget: true the first time only, so the warning is logged once per script.
		[[nodiscard]] bool take_slow_report();

		// --- the shared side's other calls ---
		// The named ids the script uses (creature_ref / item_ref / map_ref / spell_ref), checked against the catalogs.
		[[nodiscard]] virtual std::vector<named_reference> references() const { return {}; }
		// The factory: a new instance for one entity, reading this entry's settings by reference.
		[[nodiscard]] virtual std::unique_ptr<script> create() const = 0;

	protected:
		script_entry(script_type type, std::uint16_t id, std::string_view name, script_flags flags);

	private:
		// The shared half of record_fault and record_absent: false when it was already disabled.
		bool mark_faulted(std::string_view what);
		script_type m_type = script_type::entity;
		std::uint16_t m_id = 0;
		std::string m_name;
		std::string m_file_stem;
		script_flags m_flags;
		bool m_enabled = true;
		bool m_faulted = false;
		bool m_slow_reported = false;
		std::string m_fault;
	};

	// Entity, behavior and modifier scripts: the filter step over creature templates (plan sect. 2c), run once per
	// template at boot and after a creatures reload.
	class creature_script_entry : public script_entry
	{
	public:
		[[nodiscard]] virtual bool applies_to(const creature_template& creature) const = 0;
		// Declared attacks (attack_options.h; entity and behavior scripts): whether the script declares them, and the
		// list one of its instances declares now. A throw is a script fault, which the host catches.
		[[nodiscard]] virtual bool declares_attacks() const { return false; }
		[[nodiscard]] virtual attack_list attacks_of([[maybe_unused]] const script& instance) const { return {}; }

	protected:
		using script_entry::script_entry;
	};

	// A modifier also answers per spawn (accepts_spawn: this map, this spawn) and carries its weight in the pick.
	class entity_modifier_entry : public creature_script_entry
	{
	public:
		[[nodiscard]] virtual bool accepts_spawn(const creature_view& creature) const = 0;
		// Its relative share of the modifiers a creature can take, from its settings as they stand.
		[[nodiscard]] virtual int weight() const = 0;

	protected:
		using creature_script_entry::creature_script_entry;
	};

	class item_script_entry : public script_entry
	{
	public:
		[[nodiscard]] virtual bool applies_to(const item_definition& item) const = 0;

	protected:
		using script_entry::script_entry;
	};

	class map_script_entry : public script_entry
	{
	public:
		[[nodiscard]] virtual bool applies_to(const map_identity& map) const = 0;

	protected:
		using script_entry::script_entry;
	};

	// No filter: one instance for the world, in the world table.
	class world_script_entry : public script_entry
	{
	protected:
		using script_entry::script_entry;
	};

} // namespace hb::server::scripts
