#include "server/scripts/hook_table.h"

#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <chrono>
#include <exception>
#include <format>
#include <utility>

namespace hb::server::scripts
{

	bool hook_table::add_instance(script_entry& entry, instance_key key, const nlohmann::json* saved_state)
	{
		if (entry.faulted())
		{
			return false;
		}
		const std::size_t subscribers_before = m_subscribers.size();
		const hook_mask subscribed_before = m_subscribed;
		try
		{
			std::unique_ptr<script> instance = entry.create();
			if (saved_state != nullptr && !instance->load_state(*saved_state))
			{
				log::warning("scripts: '{}' refused its saved state for {} - that instance starts fresh",
				             entry.file_stem(), key.durable_id);
				instance = entry.create();
			}
			hook_subscriptions hooks(*this, entry, *instance);
			instance->initialize(hooks);
			m_instances.push_back(script_instance{.entry = &entry, .instance = std::move(instance), .key = key});
			return true;
		}
		catch (const std::exception& error)
		{
			m_subscribers.resize(subscribers_before);
			m_subscribed = subscribed_before;
			entry.record_fault(std::format("building an instance threw: {}", error.what()));
		}
		catch (...)
		{
			m_subscribers.resize(subscribers_before);
			m_subscribed = subscribed_before;
			entry.record_fault("building an instance threw a non-standard exception");
		}
		return false;
	}

	script* hook_table::instance_of(const script_entry& entry) const
	{
		const auto found = std::find_if(m_instances.begin(), m_instances.end(),
		                                [&entry](const script_instance& built) { return built.entry == &entry; });
		return found != m_instances.end() ? found->instance.get() : nullptr;
	}

	void hook_table::add_subscriber(hook_id hook, script_entry& entry, std::function<hook_flow(void*)> handler)
	{
		m_subscribers.push_back(subscriber{.hook = hook, .entry = &entry, .handler = std::move(handler)});
		m_subscribed |= hook_bit(hook);
	}

	hook_flow hook_table::call(const subscriber& target, const hook_context& context, void* hook)
	{
		const script_entry* outer_caller = context.m_caller;
		context.m_caller = target.entry;
		const auto started = std::chrono::steady_clock::now();
		hook_flow flow = hook_flow::continue_chain;
		try
		{
			flow = target.handler(hook);
		}
		catch (const std::exception& error)
		{
			target.entry->record_fault(std::format("its {} subscriber threw: {}", hook_name(target.hook), error.what()));
			flow = hook_flow::continue_chain;
		}
		catch (...)
		{
			target.entry->record_fault(
				std::format("its {} subscriber threw a non-standard exception", hook_name(target.hook)));
			flow = hook_flow::continue_chain;
		}
		const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
		context.m_caller = outer_caller;
		++m_cost->calls;
		m_cost->seconds += seconds;
		if (seconds > subscriber_budget_seconds)
		{
			++m_cost->over_budget;
			if (target.entry->take_slow_report())
			{
				log::warning("scripts: '{}' spent {:.2f} ms in its {} subscriber, over the {:.1f} ms budget (said once "
				             "per script)",
				             target.entry->file_stem(), seconds * hb::shared::units::milliseconds_per_second,
				             hook_name(target.hook),
				             subscriber_budget_seconds * hb::shared::units::milliseconds_per_second);
			}
		}
		return flow;
	}

} // namespace hb::server::scripts
