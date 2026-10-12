#pragma once

#include "server/scripts/hook_context.h"
#include "server/scripts/hook_id.h"
#include "server/scripts/script.h"
#include "server/scripts/script_entry.h"
#include "server/scripts/script_layers.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

// ONE ENTITY'S HOOK TABLE (HB-0395, plan creature_scripting sect. 2): the script instances built for one creature,
// item, map or the world, and the hooks they subscribed. Per entity, per action: a hook fired here reaches only
// this entity's instances. Fire order is build order; for a creature the host builds entity script, then
// modifier, then behavior script. end_chain skips the later subscribers; the reference fields as they stand are final.
//
// Cost: a hook nobody here subscribed is one bit test; firing allocates nothing. Each subscriber runs inside a
// try/catch - a throw disables its script (every instance falls through) with one message - and is timed, a call
// past subscriber_budget_seconds warning once per script. A subscriber cannot reach code that destroys the entity
// it is firing for (scripts change the game only through reference fields), so a table never dies mid-fire.

namespace hb::server::scripts
{

	class hook_table;

	// What every table adds into, kept by the host: the scripts' running cost (a bench reads it).
	struct script_cost
	{
		std::size_t calls = 0;
		double seconds = 0.0;
		std::size_t over_budget = 0; // calls past subscriber_budget_seconds, every script counted
	};

	// One built instance and the entry it was built from.
	struct script_instance
	{
		script_entry* entry = nullptr;
		std::unique_ptr<script> instance;
		instance_key key;
	};

	// WHAT AN INSTANCE'S initialize() SUBSCRIBES INTO: its own entity's table, under its own entry. One subscription
	// per hook; an instance subscribes only itself.
	class hook_subscriptions
	{
	public:
		hook_subscriptions(const hook_subscriptions&) = delete;
		hook_subscriptions& operator=(const hook_subscriptions&) = delete;
		hook_subscriptions(hook_subscriptions&&) = delete;
		hook_subscriptions& operator=(hook_subscriptions&&) = delete;
		~hook_subscriptions() = default;

		// hooks.subscribe<hook_creature_after_hit>(this, &my_script::handle_after_hit). Throws std::logic_error on a second subscription
		// to one hook, or for an owner that is not the instance being built.
		template <typename hook_type, typename owner_type>
		void subscribe(owner_type* owner, hook_flow (owner_type::*handler)(hook_type&));
		// A subscriber is never noexcept: its throw must reach the framework's catch, where noexcept ends the server.
		template <typename hook_type, typename owner_type>
		void subscribe(owner_type* owner, hook_flow (owner_type::*handler)(hook_type&) noexcept) = delete;

	private:
		friend class hook_table;
		hook_subscriptions(hook_table& table, script_entry& entry, const script& instance)
			: m_table(table), m_entry(entry), m_instance(instance)
		{
		}

		hook_table& m_table;
		script_entry& m_entry;
		const script& m_instance;
		hook_mask m_subscribed = 0;
	};

	class hook_table
	{
	public:
		// A subscriber running longer than this is reported, once per script (plan sect. 2: an endless loop is an
		// accepted gap; a slow one is named).
		static constexpr double subscriber_budget_seconds = 0.002;

		explicit hook_table(script_cost& cost) : m_cost(&cost) {}
		hook_table(const hook_table&) = delete;
		hook_table& operator=(const hook_table&) = delete;
		hook_table(hook_table&&) = default;
		hook_table& operator=(hook_table&&) = default;
		~hook_table() = default;

		// Builds one instance of `entry` after those already here: constructed, handed `saved_state` (nullptr: none),
		// then initialized. A disabled script is built all the same (it falls through until enabled again). False
		// when the script is faulted, or the build threw - it is then faulted with one message and nothing of the
		// instance stays.
		bool add_instance(script_entry& entry, instance_key key, const nlohmann::json* saved_state);

		[[nodiscard]] bool empty() const { return m_instances.empty(); }
		[[nodiscard]] hook_mask subscribed() const { return m_subscribed; }
		[[nodiscard]] const std::vector<script_instance>& instances() const { return m_instances; }
		// The instance built from `entry`, or nullptr.
		[[nodiscard]] script* instance_of(const script_entry& entry) const;

		// Runs this table's active subscribers of the hook in build order, until one answers end_chain.
		template <typename hook_type>
		hook_flow fire(hook_type& hook);
		template <typename hook_type>
		hook_flow fire(hook_type&& hook)
		{
			return fire(hook);
		}

	private:
		friend class hook_subscriptions;

		struct subscriber
		{
			hook_id hook = hook_id::creature_after_spawn;
			script_entry* entry = nullptr;
			std::function<hook_flow(void*)> handler; // casts the void* back to its hook type
		};

		void add_subscriber(hook_id hook, script_entry& entry, std::function<hook_flow(void*)> handler);
		// One guarded, timed call: a throw disables the script and answers continue_chain.
		hook_flow call(const subscriber& target, const hook_context& context, void* hook);

		std::vector<script_instance> m_instances;
		std::vector<subscriber> m_subscribers; // build order
		hook_mask m_subscribed = 0;
		script_cost* m_cost = nullptr;
	};

	template <typename hook_type, typename owner_type>
	void hook_subscriptions::subscribe(owner_type* owner, hook_flow (owner_type::*handler)(hook_type&))
	{
		static_assert(std::is_base_of_v<script, owner_type>, "a subscriber is a member of a script");
		constexpr hook_mask bit = hook_bit(hook_type::id);
		if (static_cast<const script*>(owner) != &m_instance)
		{
			throw std::logic_error(std::string("subscribed another object to ") + std::string(hook_name(hook_type::id)));
		}
		if ((m_subscribed & bit) != 0)
		{
			throw std::logic_error(std::string("subscribed twice to ") + std::string(hook_name(hook_type::id)));
		}
		m_subscribed |= bit;
		m_table.add_subscriber(hook_type::id, m_entry,
		                       [owner, handler](void* hook) { return (owner->*handler)(*static_cast<hook_type*>(hook)); });
	}

	template <typename hook_type>
	hook_flow hook_table::fire(hook_type& hook)
	{
		constexpr hook_id id = std::remove_cvref_t<hook_type>::id;
		if ((m_subscribed & hook_bit(id)) == 0)
		{
			return hook_flow::continue_chain;
		}
		for (const subscriber& target : m_subscribers)
		{
			if (target.hook != id || !target.entry->active())
			{
				continue;
			}
			if (call(target, hook.context, &hook) == hook_flow::end_chain)
			{
				return hook_flow::end_chain;
			}
		}
		return hook_flow::continue_chain;
	}

	// A hook fired across several tables in turn (a player hook: world, then map, then worn items): a null
	// table is skipped, and an end_chain in one ends the whole chain.
	template <typename hook_type>
	hook_flow fire_across(hook_type& hook, std::initializer_list<hook_table*> tables)
	{
		for (hook_table* table : tables)
		{
			if (table != nullptr && table->fire(hook) == hook_flow::end_chain)
			{
				return hook_flow::end_chain;
			}
		}
		return hook_flow::continue_chain;
	}

} // namespace hb::server::scripts
