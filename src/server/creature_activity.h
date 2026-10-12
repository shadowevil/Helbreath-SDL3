#pragma once

#include "npc.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// WHICH CREATURES SIMULATE, AND WHICH ARE DUE A SAVE (HB-0248, HB-0249). It holds ids only, keyed by the
	// integer map id; the creatures themselves stay in the world runtime, which calls in on every change.
	class creature_activity
	{
	public:
		// Every map gets one save step per cycle, so a crash costs an active creature at most this much.
		static constexpr double save_cycle_seconds = 300.0;
		// active_status::expires_at's sentinel for indefinite (world_runtime::status_indefinite_expiry).
		static constexpr double indefinite_expiry = 0.0;

		// --- rules ---
		// Whether a live status still has work to do: a deadline to expire at or a tick to pay. An indefinite quiet
		// one (an aura) has none.
		[[nodiscard]] static bool needs_sweep(const active_status& live);
		// No target, home, not walking or staggered, no status with work left and no regeneration owed.
		[[nodiscard]] static bool is_settled(const npc& subject, double now);
		// Settled, past its fresh-spawn window (npc::active_until_seconds) and out of every player's range for the
		// whole grace (creatures.sleep_grace_seconds); a summon never sleeps, nor a woken boss_mode creature.
		[[nodiscard]] static bool may_sleep(const npc& subject, double now, double sleep_grace_seconds);
		// The wait between two map steps: the cycle shared out over the live maps.
		[[nodiscard]] static double step_interval_seconds(std::size_t map_count);

		// --- maps ---
		// Joins the save cycle, in call order; a map already known is left where it is.
		void add_map(std::int64_t map_id);
		[[nodiscard]] std::size_t map_count() const
		{
			return m_maps.size();
		}
		// Every creature on the map, asleep, awake or a corpse; empty for a map never added.
		[[nodiscard]] const std::vector<std::uint32_t>& roster_of(std::int64_t map_id) const;
		// When the map's last save step ran, 0 before its first.
		[[nodiscard]] double map_last_synced_seconds(std::int64_t map_id) const;

		// --- membership: spawn, death, reaping, map change ---
		// A creature joins its map asleep; a summon is awake from the start.
		void enlist(npc& subject, double now);
		// A reaped creature leaves every list.
		void retire(const npc& subject);
		// A corpse stops simulating and waits for its reaping.
		void mark_dead(npc& subject);
		// Moves it between rosters, and its pending save with it.
		void change_map(npc& subject, std::int64_t map_id);

		// --- wake and sleep ---
		// Marks a player in range now; true when this woke it. A corpse is left alone.
		bool wake(npc& subject, double now);
		// A fresh spawn (HB-0390): awake until `until`, a player near or not; true when this woke it. A corpse is
		// left alone.
		bool activate(npc& subject, double until);
		// Takes it off the awake list; the caller saved it first.
		void put_to_sleep(npc& subject);
		// The same for a batch, in one pass over the awake list: a closing boot window sleeps thousands on one tick.
		void put_to_sleep(const std::vector<npc*>& subjects);

		[[nodiscard]] const std::vector<std::uint32_t>& awake() const
		{
			return m_awake;
		}
		[[nodiscard]] const std::vector<std::uint32_t>& corpses() const
		{
			return m_corpses;
		}
		[[nodiscard]] const std::vector<std::uint32_t>& summons() const
		{
			return m_summons;
		}

		// --- the save cycle ---
		// The first step falls one interval after `now`.
		void start_cycle(double now);
		// The map whose step is due, moving the cycle on; nullopt when none is. A late step is not caught up.
		[[nodiscard]] std::optional<std::int64_t> take_due_map(double now);
		// Whether any creature on the map was awake since its last step.
		[[nodiscard]] bool has_changed(std::int64_t map_id) const;
		// The creatures awake since the map's last step, handed over and cleared; stamps the map as synced.
		[[nodiscard]] std::vector<std::uint32_t> take_changed(std::int64_t map_id, double now);
		// A creature still awake after its map's step stays listed for the next one.
		void relist(npc& subject);
		// Joins its map's next step, once; a summon never does. Also how a creature whose row went stale while it
		// slept (the boot placement, HB-0268) is listed.
		void list_changed(npc& subject);

	private:
		struct map_state
		{
			std::int64_t map_id = 0;
			std::vector<std::uint32_t> roster;
			// Creatures awake since the last step: the only ones a step looks at.
			std::vector<std::uint32_t> changed;
			double last_synced_seconds = 0.0;
		};

		[[nodiscard]] map_state* state_of(std::int64_t map_id);
		// Onto the awake list and its map's next save; true when it was asleep.
		bool join_awake(npc& subject);
		[[nodiscard]] const map_state* state_of(std::int64_t map_id) const;

		std::vector<map_state> m_maps; // in cycle order
		std::unordered_map<std::int64_t, std::size_t> m_map_slots;
		std::vector<std::uint32_t> m_awake;
		std::vector<std::uint32_t> m_corpses;
		std::vector<std::uint32_t> m_summons;
		std::uint64_t m_roster_joins = 0; // stamps npc::roster_order: rosters are in join order
		std::size_t m_cycle_next = 0;
		double m_next_step_seconds = 0.0;
	};

} // namespace hb::server
