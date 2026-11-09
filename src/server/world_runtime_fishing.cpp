#include "world_runtime.h"

#include "fishing_rules.h"
#include "persistence_player.h"

#include "shared/game/attack_reach.h"
#include "shared/game/profession.h"
#include "shared/game/tile_geometry.h"
#include "shared/util/log.h"
#include "shared/util/unix_time.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

// The world runtime's fishing (HB-0715): a rod cast on any water tile in the attack reach circle, a hidden catch chance
// that climbs on the 1999 cadence, dips that are each the real pull with that chance, and a strike the server judges
// by the event_seq the client echoes. The client never decides a catch. Members declared in world_runtime.h.

namespace hb::server
{

	const hb::shared::net::inventory_item* world_runtime::fishing_rod_of(const client_session& session,
	                                                                     std::uint64_t row_id) const
	{
		const auto held = std::ranges::find_if(session.inventory, [row_id](const hb::shared::net::inventory_item& item)
		                                       { return item.id == row_id && item.location == location_inventory; });
		if (held == session.inventory.end())
		{
			return nullptr;
		}
		const item_definition* def = m_items.definition_of(static_cast<int>(held->item_id));
		if (def == nullptr || def->profession_id != hb::shared::game::profession_fishing_id)
		{
			return nullptr;
		}
		return &*held;
	}

	std::optional<hb::shared::net::notice_code> world_runtime::fishing_cast_refusal(
		const client_session& session, const hb::shared::net::inventory_item* rod, int tile_x, int tile_y) const
	{
		using hb::shared::net::notice_code;
		const bool learned = std::ranges::any_of(session.professions,
		                                         [](const hb::shared::net::profession_skill_entry& entry)
		                                         { return entry.profession_id == hb::shared::game::profession_fishing_id; });
		if (!learned)
		{
			return notice_code::profession_not_learned;
		}
		if (rod == nullptr)
		{
			return notice_code::profession_tool_required;
		}
		if (rod->max_durability != 0 && rod->current_durability == 0)
		{
			return notice_code::item_broken;
		}
		const hb::shared::game::map_data* map = m_maps.map_of(session.map_id);
		if (map == nullptr || !map->is_water(tile_x, tile_y))
		{
			return notice_code::fishing_not_water;
		}
		if (!hb::shared::game::within_attack_reach(tile_x - session.entity.tile_x(), tile_y - session.entity.tile_y()))
		{
			return notice_code::fishing_out_of_range;
		}
		return std::nullopt;
	}

	bool world_runtime::fish_fits_bag(const client_session& session, std::int64_t fish_item_id) const
	{
		const item_definition* def = m_items.definition_of(static_cast<int>(fish_item_id));
		if (def == nullptr)
		{
			return false;
		}
		const bag_intake intake = bag_intake_of(session, *def, 1);
		return intake.accepted >= 1 && intake.slots <= std::max(0, m_ground.inventory_max - bag_slots_used(session)) &&
		       !owned_limit_breach(session, *def, 0, 1).has_value(); // HB-0843
	}

	bool world_runtime::fishing_busy(const client_session& session)
	{
		return session.station_locked || session.dialog_object_id != 0 || session.talk_npc_guid != 0;
	}

	bool world_runtime::fishing_seq_issued(const client_session& session, std::uint16_t seq)
	{
		// Wrap-aware: the distance behind the newest, mod 2^16, so a seq issued just before 65535 -> 1 still counts.
		const auto behind = static_cast<std::uint16_t>(session.fishing_event_seq - seq);
		return seq != 0 && behind < fishing::issued_seq_window;
	}

	bool world_runtime::catch_table_fits_bag(const client_session& session) const
	{
		const drop_table* table = m_maps.gameobjects().drop_tables().table_of(fishing::catch_table_id);
		return table != nullptr &&
		       std::ranges::any_of(table->entries,
		                           [this, &session](const drop_list_entry& entry) { return fish_fits_bag(session, entry.item_id); });
	}

	int world_runtime::fishing_difficulty_of(std::int64_t fish_item_id) const
	{
		const drop_table* table = m_maps.gameobjects().drop_tables().table_of(fishing::catch_table_id);
		if (table == nullptr)
		{
			return 0;
		}
		// Read at every cast: ten entries, and a content reload of the values or the table is seen at once.
		int value_min = std::numeric_limits<int>::max();
		int value_max = 0;
		int value = 0;
		for (const drop_list_entry& entry : table->entries)
		{
			const item_definition* def = m_items.definition_of(static_cast<int>(entry.item_id));
			if (def == nullptr)
			{
				continue;
			}
			value_min = std::min(value_min, def->value);
			value_max = std::max(value_max, def->value);
			if (entry.item_id == fish_item_id)
			{
				value = def->value;
			}
		}
		return fishing::difficulty_of(value, value_min, value_max);
	}

	std::optional<std::int64_t> world_runtime::roll_fishing_catch()
	{
		for (const drop_grant& grant : m_maps.gameobjects().drop_tables().roll(fishing::catch_table_id, m_roll))
		{
			if (m_items.definition_of(static_cast<int>(grant.item_id)) != nullptr)
			{
				return grant.item_id;
			}
		}
		return std::nullopt;
	}

	std::uint16_t world_runtime::next_fishing_seq(client_session& session)
	{
		// 0 is never issued, so a wrap goes to 1.
		session.fishing_event_seq = session.fishing_event_seq == std::numeric_limits<std::uint16_t>::max()
		                                ? std::uint16_t{1}
		                                : static_cast<std::uint16_t>(session.fishing_event_seq + 1);
		return session.fishing_event_seq;
	}

	void world_runtime::send_fishing_state(client_session& session, hb::shared::net::fishing_line_state state,
	                                       hb::shared::net::fishing_end_reason reason, std::uint16_t event_seq,
	                                       std::uint16_t window_ms, std::uint32_t item_id)
	{
		hb::shared::net::fishing_state message;
		message.state = state;
		message.reason = reason;
		message.event_seq = event_seq;
		if (session.fishing.has_value())
		{
			message.x = session.fishing->x;
			message.y = session.fishing->y;
		}
		message.window_ms = window_ms;
		message.item_id = item_id;
		session.conn.queue_message(message.serialize());
	}

	void world_runtime::note_bobber(const client_session& owner, hb::shared::net::fishing_bobber_state state)
	{
		if (!owner.fishing.has_value())
		{
			return;
		}
		const std::uint32_t owner_id = owner.entity.id();
		const hb::shared::net::fishing_bobber_entry entry{.owner_id = owner_id,
		                                                  .x = owner.fishing->x,
		                                                  .y = owner.fishing->y,
		                                                  .state = state};
		for (client_session& viewer : m_clients)
		{
			// a session never appears in its own known_ids, so the owner is skipped by the same test
			if (viewer.entered && known_contains(viewer.known_ids, owner_id))
			{
				viewer.pending_bobbers.push_back(entry);
			}
		}
	}

	void world_runtime::note_bobber_on_appear(client_session& observer, std::uint32_t subject_id)
	{
		const client_session* owner = find_session(subject_id);
		if (owner == nullptr || !owner->fishing.has_value())
		{
			return;
		}
		const auto state = owner->fishing->pull_seq != 0 ? hb::shared::net::fishing_bobber_state::under
		                                                 : hb::shared::net::fishing_bobber_state::floating;
		observer.pending_bobbers.push_back(hb::shared::net::fishing_bobber_entry{
			.owner_id = subject_id, .x = owner->fishing->x, .y = owner->fishing->y, .state = state});
	}

	void world_runtime::flush_fishing_bobbers()
	{
		for (client_session& viewer : m_clients)
		{
			if (viewer.pending_bobbers.empty())
			{
				continue;
			}
			// An owner the viewer no longer knows (gone from view, or disconnected, since the note) would leave a ghost:
			// only its gone entry may still travel.
			std::erase_if(viewer.pending_bobbers, [&viewer](const hb::shared::net::fishing_bobber_entry& entry)
			              {
				              return entry.state != hb::shared::net::fishing_bobber_state::gone &&
				                     !known_contains(viewer.known_ids, entry.owner_id);
			              });
			if (viewer.entered)
			{
				for (std::size_t from = 0; from < viewer.pending_bobbers.size(); from += hb::shared::net::max_fishing_bobbers)
				{
					const std::size_t to =
						std::min(viewer.pending_bobbers.size(), from + hb::shared::net::max_fishing_bobbers);
					hb::shared::net::fishing_bobbers bundle;
					bundle.entries.assign(viewer.pending_bobbers.begin() + static_cast<std::ptrdiff_t>(from),
					                      viewer.pending_bobbers.begin() + static_cast<std::ptrdiff_t>(to));
					viewer.conn.queue_message(bundle.serialize());
				}
			}
			viewer.pending_bobbers.clear();
		}
	}

	void world_runtime::end_fishing(client_session& session, hb::shared::net::fishing_line_state state,
	                                hb::shared::net::fishing_end_reason reason, std::uint32_t item_id)
	{
		if (!session.fishing.has_value())
		{
			return;
		}
		send_fishing_state(session, state, reason, next_fishing_seq(session), 0, item_id);
		note_bobber(session, hb::shared::net::fishing_bobber_state::gone);
		session.fishing.reset();
		// The flood guard is for replace spam: a recast after a catch or a loss is never held (user, 2026-10-22).
		if (state == hb::shared::net::fishing_line_state::caught || state == hb::shared::net::fishing_line_state::lost)
		{
			session.last_fishing_cast_seconds.reset();
		}
	}

	void world_runtime::interrupt_fishing(client_session& session)
	{
		end_fishing(session, hb::shared::net::fishing_line_state::cancelled,
		            hb::shared::net::fishing_end_reason::interrupted);
	}

	void world_runtime::handle_fishing_cast(client_session& session, const hb::shared::net::fishing_cast_request& request,
	                                        double now)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		if (session.dead)
		{
			return;
		}
		if (session.last_fishing_cast_seconds.has_value() &&
		    now - *session.last_fishing_cast_seconds < fishing::cast_flood_guard_seconds)
		{
			log::debug("fishing: '{}' cast again inside the flood guard (dropped)", session.name);
			return;
		}
		// Every attempt starts the guard, a refused one too, so refusals cannot be spammed either.
		session.last_fishing_cast_seconds = now;
		// A normal client never arms the rod with a station, object window, conversation or shop open.
		if (fishing_busy(session))
		{
			log::debug("fishing: '{}' cast with a window open (dropped)", session.name);
			return;
		}
		// A negative pixel is off the map: no tile of it is water.
		const int tile_x = request.x < 0 ? -1 : request.x / game::tile_pixels;
		const int tile_y = request.y < 0 ? -1 : request.y / game::tile_pixels;
		const net::inventory_item* rod = fishing_rod_of(session, request.rod_row_id);
		if (const std::optional<net::notice_code> refusal = fishing_cast_refusal(session, rod, tile_x, tile_y))
		{
			send_action_notice(session, *refusal); // the notice alone, never a fishing_state (user, 2026-10-22)
			return;
		}
		// The bag gate names no fish: it refuses only when no fish of the table could land, so a refusal never tells
		// which fish was rolled (a free reroll toward the one stack that tops up). The roll stays at the cast, hidden,
		// since its difficulty drives the chance; the landing checks the bag again (lost/bag_full).
		if (!catch_table_fits_bag(session))
		{
			send_action_notice(session, net::notice_code::fishing_bag_full);
			return;
		}
		const std::optional<std::int64_t> fish = roll_fishing_catch();
		if (!fish.has_value())
		{
			log::warning("fishing: drop table {} is missing or names no known item; '{}' cannot fish",
			             fishing::catch_table_id, session.name);
			return;
		}
		// A recast replaces the line in the water, and a cast ends a herb pick, as a pick start reels a line in (HB-0815).
		interrupt_fishing(session);
		interrupt_gathering(session);

		const net::profession_skill_entry* learned = learned_profession(session, game::profession_fishing_id);
		const profession_definition* profession = profession_of(game::profession_fishing_id);
		const int skill = learned != nullptr ? learned->skill : 0;
		const int skill_max = profession != nullptr ? profession->skill_max : fishing::scale_max;
		const int mastery = fishing::mastery_percent(skill, skill_max);
		const int difficulty = fishing_difficulty_of(*fish);
		session.fishing = client_session::fishing_job{
			.rod_row_id = request.rod_row_id,
			.x = request.x,
			.y = request.y,
			.fish_item_id = *fish,
			.difficulty = difficulty,
			.mastery = mastery,
			.chance_percent = 0.0,
			.next_chance_tick_seconds = now + fishing::chance_tick_seconds,
			.next_dip_seconds =
				now + m_roll.range_real(fishing::first_bite_min_seconds, fishing::first_bite_max_seconds),
			.forced_pull_seconds = now + fishing::forced_pull_seconds,
			.pull_seq = 0,
			.window_ms = fishing::window_ms(mastery, difficulty),
			.pull_sent_seconds = 0.0,
			.strike_deadline_seconds = 0.0};
		send_fishing_state(session, net::fishing_line_state::accepted, net::fishing_end_reason::none,
		                   next_fishing_seq(session), 0, 0);
		note_bobber(session, net::fishing_bobber_state::floating);
		m_statistics.add(session.character_id, statistic::fishing_casts); // HB-0794: a line in the water
	}

	void world_runtime::handle_fishing_strike(client_session& session,
	                                          const hb::shared::net::fishing_strike_request& request, double now)
	{
		namespace net = hb::shared::net;
		if (!session.fishing.has_value())
		{
			log::debug("fishing: '{}' struck with no line out (dropped)", session.name);
			return;
		}
		if (!fishing_seq_issued(session, request.event_seq))
		{
			// Once per line at warning, so a forging client cannot flood the log.
			if (!session.fishing->forged_strike_logged)
			{
				session.fishing->forged_strike_logged = true;
				log::warning("fishing: '{}' struck at event {}, never issued (newest {}; dropped)", session.name,
				             request.event_seq, session.fishing_event_seq);
				return;
			}
			log::debug("fishing: '{}' struck at event {}, never issued (dropped)", session.name, request.event_seq);
			return;
		}
		// The rod may have left the bag, or a window opened, since the last tick.
		const net::inventory_item* rod = fishing_rod_of(session, session.fishing->rod_row_id);
		if (rod == nullptr || (rod->max_durability != 0 && rod->current_durability == 0) || fishing_busy(session))
		{
			interrupt_fishing(session);
			return;
		}
		const client_session::fishing_job& job = *session.fishing;
		if (job.pull_seq == 0 || request.event_seq != job.pull_seq)
		{
			// On a nibble, or before any pull (the first nibble included): the fish is gone.
			end_fishing(session, net::fishing_line_state::lost, net::fishing_end_reason::spooked);
			return;
		}
		// The gap, for tuning the latency allowance on dev (the round trip is not measurable today).
		log::debug("fishing: '{}' struck {:.0f} ms after the pull (window {} ms)", session.name,
		           (now - job.pull_sent_seconds) * fishing::milliseconds_per_second, job.window_ms);
		if (now > job.strike_deadline_seconds)
		{
			end_fishing(session, net::fishing_line_state::lost, net::fishing_end_reason::missed);
			return;
		}
		land_fishing_catch(session);
	}

	void world_runtime::handle_fishing_cancel(client_session& session, const hb::shared::net::fishing_cancel_request&)
	{
		end_fishing(session, hb::shared::net::fishing_line_state::cancelled, hb::shared::net::fishing_end_reason::none);
	}

	void world_runtime::land_fishing_catch(client_session& session)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		const client_session::fishing_job job = *session.fishing;
		const item_definition* def = m_items.definition_of(static_cast<int>(job.fish_item_id));
		if (def == nullptr || !fish_fits_bag(session, job.fish_item_id))
		{
			// The bag filled during the wait: no fish, no wear, no gain.
			end_fishing(session, net::fishing_line_state::lost, net::fishing_end_reason::bag_full);
			return;
		}
		write_unit unit = atomic_unit(unit_fishing_catch);
		item_identity identity; // HB-0885: caught by this angler
		identity.creation = {.kind = item_origin_kind::fishing, .maker = session.character_id};
		const bag_mark before = mark_bag(session); // HB-0845: a refused catch leaves the bag
		const int caught = grant_item(session, *def, 1, def->max_durability, m_item_ids,
		                              hb::shared::util::now_unix_seconds(), unit, item_origin::granted, false, 0,
		                              std::nullopt, identity);
		ledger_mint(unit, bag_of(session.character_id), def->id, caught, ledger_source::fishing); // HB-0887
		undo_bag_on_refusal(unit, session, before);
		enqueue_player_unit(session.character_id, std::move(unit));
		// HB-0794: the fish as a catch and as a gathered item.
		m_statistics.add(session.character_id, statistic::fishing_catches);
		m_statistics.add(session.character_id, statistic_table::gathered, job.fish_item_id,
		             static_cast<std::uint64_t>(std::max(0, caught)));

		// The rod wears per catch only (user, 2026-10-22); it stays in the bag, broken, at 0.
		const auto rod = find_inventory_item(session, job.rod_row_id);
		if (rod != session.inventory.end())
		{
			wear_item(session, *rod, game::profession_tool_wear);
		}

		// Mastery rises on a fish not far below it; one at or above it earns the full unit.
		const net::profession_skill_entry* learned = learned_profession(session, game::profession_fishing_id);
		const profession_definition* profession = profession_of(game::profession_fishing_id);
		if (learned != nullptr && profession != nullptr && fishing::catch_raises_mastery(job.mastery, job.difficulty))
		{
			const int skill = learned->skill;
			const int required = job.difficulty * profession->skill_max / fishing::scale_max;
			static_cast<void>(raise_profession(session, game::profession_fishing_id,
			                                   game::profession_gain_hundredths(skill, std::min(skill, required))));
		}

		end_fishing(session, net::fishing_line_state::caught, net::fishing_end_reason::none,
		            static_cast<std::uint32_t>(job.fish_item_id));
		send_inventory_snapshot(session); // after the caught state, as cook_progress precedes its inventory_update
	}

	void world_runtime::step_fishing(double now)
	{
		namespace net = hb::shared::net;
		for (client_session& session : m_clients)
		{
			if (!session.fishing.has_value())
			{
				continue;
			}
			if (!session.entered || session.dead)
			{
				interrupt_fishing(session);
				continue;
			}
			// The rod leaving the bag (dropped, sold, mailed, stored), or a station, object window, conversation or shop
			// opening, reels the line in: one check per tick covers every path.
			const net::inventory_item* rod = fishing_rod_of(session, session.fishing->rod_row_id);
			if (rod == nullptr || (rod->max_durability != 0 && rod->current_durability == 0) || fishing_busy(session))
			{
				interrupt_fishing(session);
				continue;
			}
			client_session::fishing_job& job = *session.fishing;
			if (job.pull_seq != 0)
			{
				if (now > job.strike_deadline_seconds)
				{
					end_fishing(session, net::fishing_line_state::lost, net::fishing_end_reason::missed);
				}
				continue;
			}
			while (now >= job.next_chance_tick_seconds)
			{
				job.chance_percent =
					std::min(fishing::chance_cap_percent,
					         job.chance_percent +
					             fishing::chance_gain(job.mastery, job.difficulty,
					                                  m_roll.range_real(fishing::unit_draw_min, fishing::unit_draw_max)));
				job.next_chance_tick_seconds += fishing::chance_tick_seconds;
			}
			if (now < job.next_dip_seconds)
			{
				continue;
			}
			if (now >= job.forced_pull_seconds &&
			    m_roll.range_real(fishing::pull_roll_min, static_cast<double>(fishing::scale_max)) >=
			        fishing::cap_bite_chance_percent)
			{
				// The cap's other half: the fish is gone, the same loss as a missed window.
				end_fishing(session, net::fishing_line_state::lost, net::fishing_end_reason::missed);
				continue;
			}
			const std::uint16_t seq = next_fishing_seq(session);
			if (now >= job.forced_pull_seconds ||
				m_roll.range_real(fishing::pull_roll_min, static_cast<double>(fishing::scale_max)) < job.chance_percent)
			{
				job.pull_seq = seq;
				job.pull_sent_seconds = now;
				job.strike_deadline_seconds = now + static_cast<double>(job.window_ms) / fishing::milliseconds_per_second +
				                              fishing::latency_allowance_seconds;
				send_fishing_state(session, net::fishing_line_state::pull, net::fishing_end_reason::none, seq,
				                   job.window_ms, 0);
				note_bobber(session, net::fishing_bobber_state::under);
				continue;
			}
			send_fishing_state(session, net::fishing_line_state::nibble, net::fishing_end_reason::none, seq, 0, 0);
			// A gap never runs past the cap: the dip due then is the forced pull.
			job.next_dip_seconds =
				std::min(now + m_roll.range_real(fishing::nibble_gap_min_seconds, fishing::nibble_gap_max_seconds),
				         job.forced_pull_seconds);
		}
	}

} // namespace hb::server
