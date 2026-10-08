#pragma once

#include "server/scripts/script_types.h"

#include <nlohmann/json.hpp>

// THE SCRIPT CLASSES (HB-0395, plan creature_scripting sect. 2). A script's class is its logic; each spawned entity
// gets its own INSTANCE, whose initialize() subscribes into that entity's own hook table, and whose members are that
// entity's state. A concrete script derives from one of the six kinds below, never from `script` directly. The shared
// side (name, filter step, settings) is the registry entry's (script_entry.h).

namespace hb::server::scripts
{

	class hook_subscriptions;

	class script
	{
	public:
		virtual ~script() = default;
		script(const script&) = delete;
		script& operator=(const script&) = delete;
		script(script&&) = delete;
		script& operator=(script&&) = delete;

		// Runs once as the instance is built for its entity, after the constructor: where it subscribes its hook
		// handlers, at most one per hook. A throw here (or in the constructor) disables the script with one message.
		virtual void initialize(hook_subscriptions& hooks) = 0;

		// State through reboots (plan sect. 5a), opt-in. save_state's null saves nothing (the default); load_state is
		// handed what an earlier save_state returned for this entity and answers false to refuse it (the instance
		// then starts fresh). Both run on the sim thread and never touch a file.
		[[nodiscard]] virtual nlohmann::json save_state() const
		{
			return nullptr;
		}
		[[nodiscard]] virtual bool load_state([[maybe_unused]] const nlohmann::json& state)
		{
			return true;
		}

	protected:
		script() = default;
	};

	// The kinds. Each names its type so the registry can check a script is registered under the right id enum.
	class entity_script : public script
	{
	public:
		static constexpr script_type kind = script_type::entity;
	};

	class behavior_script : public script
	{
	public:
		static constexpr script_type kind = script_type::behavior;
	};

	class entity_modifier_script : public script
	{
	public:
		static constexpr script_type kind = script_type::entity_modifier;
	};

	class item_script : public script
	{
	public:
		static constexpr script_type kind = script_type::item;
	};

	class map_script : public script
	{
	public:
		static constexpr script_type kind = script_type::map;
	};

	class global_event_script : public script
	{
	public:
		static constexpr script_type kind = script_type::global_event;
	};

} // namespace hb::server::scripts
