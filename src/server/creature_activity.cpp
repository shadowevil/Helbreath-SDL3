#include "creature_activity.h"

#include <algorithm>
#include <unordered_set>

namespace hb::server
{

	bool creature_activity::needs_sweep(const active_status& live)
	{
		// An indefinite status that never ticks (an aura) has nothing to run: expiry and ticks are the only work.
		return live.expires_at > indefinite_expiry || live.tick_interval > 0.0;
	}

	bool creature_activity::is_settled(const npc& subject, double now)
	{
		const bool idle = subject.target_id == 0 && subject.state == npc::ai_state::wander;
		const bool standing = subject.path_index >= subject.path.size() && !subject.moving_streamed &&
		                      now >= subject.flinch_until;
		return !subject.dead && idle && standing && !std::ranges::any_of(subject.statuses, needs_sweep) &&
		       !subject.regen_pending;
	}

	bool creature_activity::may_sleep(const npc& subject, double now, double sleep_grace_seconds)
	{
		return subject.awake && !subject.is_summon() && !subject.boss_mode && is_settled(subject, now) &&
		       now >= subject.active_until_seconds && now - subject.last_player_near_seconds >= sleep_grace_seconds;
	}

	double creature_activity::step_interval_seconds(std::size_t map_count)
	{
		// No maps: one step per cycle, which finds nothing to do.
		return save_cycle_seconds / static_cast<double>(std::max<std::size_t>(1, map_count));
	}

	void creature_activity::add_map(std::int64_t map_id)
	{
		if (m_map_slots.contains(map_id))
		{
			return;
		}
		m_map_slots.emplace(map_id, m_maps.size());
		map_state state;
		state.map_id = map_id;
		m_maps.push_back(std::move(state));
	}

	creature_activity::map_state* creature_activity::state_of(std::int64_t map_id)
	{
		const auto found = m_map_slots.find(map_id);
		return found != m_map_slots.end() ? &m_maps[found->second] : nullptr;
	}

	const creature_activity::map_state* creature_activity::state_of(std::int64_t map_id) const
	{
		const auto found = m_map_slots.find(map_id);
		return found != m_map_slots.end() ? &m_maps[found->second] : nullptr;
	}

	const std::vector<std::uint32_t>& creature_activity::roster_of(std::int64_t map_id) const
	{
		static const std::vector<std::uint32_t> nobody;
		const map_state* state = state_of(map_id);
		return state != nullptr ? state->roster : nobody;
	}

	double creature_activity::map_last_synced_seconds(std::int64_t map_id) const
	{
		const map_state* state = state_of(map_id);
		return state != nullptr ? state->last_synced_seconds : 0.0;
	}

	void creature_activity::list_changed(npc& subject)
	{
		// A summon or a random spawn has no row, so nothing of it is ever due a save.
		if (subject.save_listed || !subject.is_persisted())
		{
			return;
		}
		if (map_state* state = state_of(subject.map_id))
		{
			state->changed.push_back(subject.entity.id());
			subject.save_listed = true;
		}
	}

	void creature_activity::enlist(npc& subject, double now)
	{
		add_map(subject.map_id);
		state_of(subject.map_id)->roster.push_back(subject.entity.id());
		subject.roster_order = ++m_roster_joins;
		subject.awake = false;
		subject.save_listed = false;
		if (subject.dead)
		{
			m_corpses.push_back(subject.entity.id());
			return;
		}
		if (subject.is_summon())
		{
			m_summons.push_back(subject.entity.id());
			wake(subject, now);
		}
	}

	void creature_activity::retire(const npc& subject)
	{
		const std::uint32_t id = subject.entity.id();
		if (map_state* state = state_of(subject.map_id))
		{
			std::erase(state->roster, id);
			if (subject.save_listed)
			{
				std::erase(state->changed, id);
			}
		}
		if (subject.awake)
		{
			std::erase(m_awake, id);
		}
		if (subject.dead)
		{
			std::erase(m_corpses, id);
		}
		if (subject.is_summon())
		{
			std::erase(m_summons, id);
		}
	}

	void creature_activity::mark_dead(npc& subject)
	{
		if (subject.awake)
		{
			std::erase(m_awake, subject.entity.id());
			subject.awake = false;
		}
		m_corpses.push_back(subject.entity.id());
	}

	void creature_activity::change_map(npc& subject, std::int64_t map_id)
	{
		const std::uint32_t id = subject.entity.id();
		const bool was_listed = subject.save_listed;
		if (map_state* from = state_of(subject.map_id))
		{
			std::erase(from->roster, id);
			if (was_listed)
			{
				std::erase(from->changed, id);
			}
		}
		subject.save_listed = false;
		subject.map_id = map_id;
		add_map(map_id);
		state_of(map_id)->roster.push_back(id);
		subject.roster_order = ++m_roster_joins;
		if (was_listed)
		{
			list_changed(subject);
		}
	}

	bool creature_activity::wake(npc& subject, double now)
	{
		if (subject.dead)
		{
			return false;
		}
		subject.last_player_near_seconds = now;
		return join_awake(subject);
	}

	bool creature_activity::activate(npc& subject, double until)
	{
		if (subject.dead)
		{
			return false;
		}
		subject.active_until_seconds = std::max(subject.active_until_seconds, until);
		return join_awake(subject);
	}

	bool creature_activity::join_awake(npc& subject)
	{
		if (subject.awake)
		{
			return false;
		}
		subject.awake = true;
		m_awake.push_back(subject.entity.id());
		list_changed(subject);
		return true;
	}

	void creature_activity::put_to_sleep(npc& subject)
	{
		if (!subject.awake)
		{
			return;
		}
		std::erase(m_awake, subject.entity.id());
		subject.awake = false;
	}

	void creature_activity::put_to_sleep(const std::vector<npc*>& subjects)
	{
		std::unordered_set<std::uint32_t> leaving;
		for (npc* subject : subjects)
		{
			if (subject->awake)
			{
				subject->awake = false;
				leaving.insert(subject->entity.id());
			}
		}
		if (!leaving.empty())
		{
			std::erase_if(m_awake, [&leaving](std::uint32_t id) { return leaving.contains(id); });
		}
	}

	void creature_activity::start_cycle(double now)
	{
		m_cycle_next = 0;
		m_next_step_seconds = now + step_interval_seconds(m_maps.size());
	}

	std::optional<std::int64_t> creature_activity::take_due_map(double now)
	{
		if (m_maps.empty() || now < m_next_step_seconds)
		{
			return std::nullopt;
		}
		const double interval = step_interval_seconds(m_maps.size());
		// A stall never queues a burst of steps: the cycle resumes from now.
		const bool stalled = now - m_next_step_seconds > interval;
		m_next_step_seconds = stalled ? now + interval : m_next_step_seconds + interval;
		const std::int64_t map_id = m_maps[m_cycle_next].map_id;
		m_cycle_next = (m_cycle_next + 1) % m_maps.size();
		return map_id;
	}

	bool creature_activity::has_changed(std::int64_t map_id) const
	{
		const map_state* state = state_of(map_id);
		return state != nullptr && !state->changed.empty();
	}

	std::vector<std::uint32_t> creature_activity::take_changed(std::int64_t map_id, double now)
	{
		map_state* state = state_of(map_id);
		if (state == nullptr)
		{
			return {};
		}
		state->last_synced_seconds = now;
		std::vector<std::uint32_t> taken;
		taken.swap(state->changed);
		return taken;
	}

	void creature_activity::relist(npc& subject)
	{
		subject.save_listed = false;
		list_changed(subject);
	}

} // namespace hb::server
