#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "sprite.h"

#include "shared/game/entity_action.h" // post_action_move_hold_seconds, shared with the server
#include "shared/game/tile_geometry.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

// The in-game screen's movement: the movement gate (HB-0354), tile queries, click-to-move, paths, stance, facing.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;
	namespace units = hb::shared::units;

	//=============================================================================
	// Movement input rules (HB-0354): a swing or a cast holds movement until it ends, then for
	// game::post_action_move_hold_seconds (the server refuses steps inside it too); a hit holds the player on the
	// tile until the reaction has played.
	// The hold gates movement only - attacks and casts never wait for it.
	//=============================================================================

	bool in_game_screen::swing_playing() const
	{
		// the busy window is shared with the flinch and the pickup; only an attack pose is a swing
		const auto act = static_cast<game::entity_action>(m_player.action());
		return m_swing_busy_seconds > 0.0
		       && (act == game::entity_action::attack_peace || act == game::entity_action::attack_combat ||
		           act == game::entity_action::bow_attack);
	}

	in_game_screen::move_gate in_game_screen::movement_gate() const
	{
		if (cast_in_progress())
		{
			return move_gate::cast;
		}
		if (swing_playing())
		{
			return move_gate::swing;
		}
		if (m_server_stagger_seconds > 0.0 || m_player_flinch_seconds > 0.0)
		{
			return move_gate::hit_reaction;
		}
		if (m_move_hold_seconds > 0.0)
		{
			return move_gate::hold;
		}
		return move_gate::none;
	}

	void in_game_screen::note_local_stagger()
	{
		// the server's flinch_until: the hit animation's length from the hit itself, not from our visual impact
		m_server_stagger_seconds = std::max(
			m_server_stagger_seconds, m_player.action_duration(static_cast<std::uint8_t>(game::entity_action::hit)));
	}

	void in_game_screen::update_move_hold(double step_seconds)
	{
		m_server_stagger_seconds = std::max(0.0, m_server_stagger_seconds - step_seconds);
		m_move_hold_seconds = std::max(0.0, m_move_hold_seconds - step_seconds);
		const move_gate action = cast_in_progress() ? move_gate::cast
		                         : swing_playing()  ? move_gate::swing
		                                            : move_gate::none;
		// the falling edge catches every way a swing or a cast ends: resolved, refused, cancelled or interrupted
		if (m_last_action_gate != move_gate::none && action == move_gate::none)
		{
			m_move_hold_seconds = game::post_action_move_hold_seconds;
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::state_player, "move_hold_started", [&](journal_fields& fields)
			{
				const int hold_ms =
					static_cast<int>(game::post_action_move_hold_seconds * units::milliseconds_per_second);
				fields.add("after", move_gate_name(m_last_action_gate)).add("hold_ms", hold_ms);
			});
#endif
		}
		m_last_action_gate = action;
	}

#ifdef DEF_CLAUDE_TESTING
	std::string_view in_game_screen::move_gate_name(move_gate gate)
	{
		switch (gate)
		{
		case move_gate::cast:
			return "cast";
		case move_gate::swing:
			return "swing";
		case move_gate::hit_reaction:
			return "hit_reaction";
		case move_gate::hold:
			return "hold";
		case move_gate::none:
		default:
			return "none";
		}
	}

	double in_game_screen::move_gate_remaining_seconds(move_gate gate) const
	{
		switch (gate)
		{
		case move_gate::cast:
			return m_server_cast_seconds; // the wind-up; an aim in flight waits on the server
		case move_gate::swing:
			return m_swing_busy_seconds;
		case move_gate::hit_reaction:
			return std::max(m_server_stagger_seconds, m_player_flinch_seconds);
		case move_gate::hold:
			return m_move_hold_seconds;
		case move_gate::none:
		default:
			return 0.0;
		}
	}

	void in_game_screen::journal_move_gated(move_gate gate, std::string_view source) const
	{
		const int remaining_ms = static_cast<int>(move_gate_remaining_seconds(gate) * units::milliseconds_per_second);
		journal_record(journal_channel::state_player, "move_gated", [&](journal_fields& fields)
		{
			fields.add("reason", move_gate_name(gate)).add("remaining_ms", remaining_ms).add("source", source);
		});
	}
#endif

	bool in_game_screen::tile_walkable(int tile_x, int tile_y) const
	{
		// terrain rule (shared with the server) AND not occupied by another entity, so a per-step re-validate
		// never marches the player onto a tile the server would reject as occupied
		return m_map.is_passable(tile_x, tile_y) && !tile_entity_occupied(tile_x, tile_y);
	}

	bool in_game_screen::tile_entity_occupied(int tile_x, int tile_y) const
	{
		// Any other live entity on the tile, the occupancy the server's move validation uses.
		for (const auto& entry : m_remote_entities)
		{
			if (entry.second.sim == nullptr || entry.second.dead)
			{
				continue; // a corpse does not block the tile, matching the server (1999 behavior)
			}
			const game::entity& other = *entry.second.sim;
			if (other.tile_x() == tile_x && other.tile_y() == tile_y)
			{
				return true;
			}
		}
		return false;
	}

	world_point in_game_screen::world_at_screen(int screen_x, int screen_y) const
	{
		// UI-logical mouse -> the world's aspect -> zoomed world-view space; the picked pixel's centre, half a pixel in.
		constexpr double pixel_center = 0.5;
		m_context.target.map_ui_to_world(screen_x, screen_y, screen_x, screen_y);
		return world_point{
			m_camera.to_world_x(static_cast<int>(std::lround(screen_x * m_camera_zoom))) + pixel_center,
			m_camera.to_world_y(static_cast<int>(std::lround(screen_y * m_camera_zoom))) + pixel_center};
	}

	game::tile_coord in_game_screen::tile_at_screen(int screen_x, int screen_y) const
	{
		// the pixel's centre never crosses a tile edge, so flooring it gives the pixel's own tile
		const world_point at = world_at_screen(screen_x, screen_y);
		return game::tile_coord{static_cast<int>(std::floor(at.x / tile_pixels)),
		                        static_cast<int>(std::floor(at.y / tile_pixels))};
	}

	bool in_game_screen::walk_ordered_to(game::tile_coord goal) const
	{
		// issue_move_to's locks leave an older path in place, so they are checked here rather than inferred from it
		const bool locked = m_player_dead || m_warp_fade != warp_fade::none || m_cast_lock_seconds > 0.0;
		return !locked && m_has_move_goal && m_move_goal == goal && !m_path.empty();
	}

	void in_game_screen::spawn_tap_ring(int screen_x, int screen_y)
	{
		const world_point at = world_at_screen(screen_x, screen_y);
		if (!m_tap_marker.spawn(at))
		{
			return; // the Graphics toggle is off: no ring, so nothing to journal
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "tap_ring", [&](journal_fields& fields)
		{
			fields.add("world_x", at.x)
				.add("world_y", at.y)
				.add("tile_x", static_cast<int>(std::floor(at.x / tile_pixels)))
				.add("tile_y", static_cast<int>(std::floor(at.y / tile_pixels)))
				.add("live", static_cast<std::int64_t>(m_tap_marker.rings().size()));
		});
#endif
	}

	void in_game_screen::face_cursor(int screen_x, int screen_y)
	{
		if (m_player_dead)
		{
			return; // dead: the corpse holds its dying pose until revive, and the server refuses a turn too
		}
		// turn to face the tile under the cursor, but only when it differs from the player's own tile
		const game::tile_coord at = tile_at_screen(screen_x, screen_y);
		if (at.x == m_player.tile_x() && at.y == m_player.tile_y())
		{
			return;
		}
		const auto facing = static_cast<std::uint8_t>(
			game::direction_to(m_player.tile_x(), m_player.tile_y(), at.x, at.y));
		if (facing == m_player.facing())
		{
			return; // already facing that way; a held right button would otherwise re-send it ten times a second
		}
		// Turn locally now. A refused turn is silent (the server echoes turns to observers only), so our facing can
		// differ from the server's until the next step or action carries one.
		m_player.set_direction(facing);
		send_facing_change(facing);
	}

	game::tile_coord in_game_screen::illusion_mirror_goal(game::tile_coord goal) const
	{
		if (!illusion_inverts_movement())
		{
			return goal;
		}
		// Reflect the goal through the player; a held drag re-mirrors every repath, so the victim flees.
		const int player_x = m_player.tile_x();
		const int player_y = m_player.tile_y();
		return game::tile_coord{player_x + (player_x - goal.x), player_y + (player_y - goal.y)};
	}

	void in_game_screen::issue_move_to(int tile_x, int tile_y)
	{
		if (m_player_dead)
		{
			return; // dead: immovable until revive
		}
		if (m_warp_fade != warp_fade::none)
		{
			return; // locked during a teleport fade (covers click-to-move, which calls this directly)
		}
		// Moving cancels the cast (spells.md 4.35b), on the intent, exactly as the server does.
		if (has_cancellable_cast())
		{
			cancel_armed_cast();
		}
		if (m_cast_lock_seconds > 0.0)
		{
			return; // locked while a purely LOCAL cast (the dev Magic page) streams its visuals out
		}
		// A move onto our own tile is a stop: clear the goal so the walk pose cannot linger.
		if (tile_x == m_player.tile_x() && tile_y == m_player.tile_y())
		{
			m_has_move_goal = false;
			m_path.clear();
			m_path_index = 0;
			if (m_player.is_moving())
			{
				m_player.start_rest();
			}
#ifdef DEF_CLAUDE_TESTING
			m_agent_walk_outcome = agent_walk_outcome::here;
			agent_walk_end("new_order");
#endif
			return;
		}
		m_move_goal = game::tile_coord{tile_x, tile_y};
		m_has_move_goal = true;
		// Route around live occupants; corpses are skipped, as the server walks over them.
		std::unordered_set<std::uint32_t> occupied;
		occupied.reserve(m_remote_entities.size());
		for (const auto& entry : m_remote_entities)
		{
			if (entry.second.sim == nullptr || entry.second.dead)
			{
				continue;
			}
			occupied.insert(pack_tile(entry.second.sim->tile_x(), entry.second.sim->tile_y()));
		}
		const map_passability map(m_map, occupied);
		const game::tile_coord start{m_player.tile_x(), m_player.tile_y()};
		m_path_index = 0;
#ifdef DEF_CLAUDE_TESTING
		plan_move_with_candidates(map, start);
#else
		if (m_teleport_tiles.empty())
		{
			m_path = game::find_path(map, start, m_move_goal);
			return;
		}
		// HB-0348: stepping on a teleport always warps, so a route crosses none but the goal's own cluster
		const std::unordered_set<std::uint32_t> goal_cluster = teleport_cluster_at(m_move_goal);
		const teleport_avoiding_passability avoiding(map, m_teleport_tiles, goal_cluster);
		std::vector<game::tile_coord> path = game::find_path(avoiding, start, m_move_goal);
		if (!path.empty() && path.back() == m_move_goal)
		{
			m_path = std::move(path);
			return;
		}
		// Short of the goal: if the open map gets strictly nearer, only a teleport stood between, so refuse rather
		// than walk part-way or through it. Otherwise the goal is out of reach anyway: walk as near as is safe.
		const std::vector<game::tile_coord> open_path = game::find_path(map, start, m_move_goal);
		const game::tile_coord safe_end = path.empty() ? start : path.back();
		const game::tile_coord open_end = open_path.empty() ? start : open_path.back();
		if (game::octile_distance(open_end.x, open_end.y, m_move_goal.x, m_move_goal.y) <
		    game::octile_distance(safe_end.x, safe_end.y, m_move_goal.x, m_move_goal.y))
		{
			refuse_move(m_move_goal);
			return;
		}
		m_path = std::move(path);
#endif
	}

#ifdef DEF_CLAUDE_TESTING
	void in_game_screen::plan_move_with_candidates(const game::passability& map, game::tile_coord start)
	{
		static_assert(game::path_candidates[default_debug_pathfinder] == game::path_candidate::astar_hashed,
		              "the Debug tab's default pathfinder is the search release builds ship");
		const int last = static_cast<int>(game::path_candidates.size()) - 1;
		const int pick = std::clamp(m_context.game.debug_pathfinder, 0, last);
		m_path_planner.set_candidate(game::path_candidates[static_cast<std::size_t>(pick)]);
		m_path_planner.set_reach_check(m_context.game.debug_path_reach_check);
		if (m_path_planner.reach_check())
		{
			refresh_path_regions();
		}
		// HB-0348: stepping on a teleport always warps, so a route crosses none but the goal's own cluster
		const std::unordered_set<std::uint32_t> goal_cluster = teleport_cluster_at(m_move_goal);
		const teleport_avoiding_passability avoiding(map, m_teleport_tiles, goal_cluster);
		game::path_request request;
		request.open = &map;
		request.safe = m_teleport_tiles.empty() ? nullptr : &avoiding;
		request.open_regions = m_path_planner.reach_check() ? &m_path_open_regions : nullptr;
		request.safe_regions = m_path_planner.reach_check() ? &m_path_safe_regions : nullptr;
		request.start = start;
		request.goal = m_move_goal;
		request.width = m_map.width;
		request.height = m_map.height;
		game::path_plan plan = m_path_planner.plan(request);
		record_path_plan(start, plan);
		if (plan.refused)
		{
			refuse_move(m_move_goal);
			return;
		}
		m_path = std::move(plan.path);
		agent_walk_ordered();
	}

	void in_game_screen::refresh_path_regions()
	{
		if (!m_path_open_regions.stale() && !m_path_safe_regions.stale())
		{
			return;
		}
		const auto started = std::chrono::steady_clock::now();
		m_path_open_regions.refresh();
		m_path_safe_regions.refresh();
		m_path_region_update_ms =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
	}

	void in_game_screen::record_path_plan(game::tile_coord start, const game::path_plan& plan)
	{
		m_path_history.push_back(path_request_record{start, m_move_goal, plan.stats, plan.refused});
		while (m_path_history.size() > path_history_size)
		{
			m_path_history.pop_front();
		}
		journal_record(journal_channel::state_player, "path_planned", [&](journal_fields& fields)
		{
			fields.add("candidate", game::path_candidate_name(plan.stats.candidate))
				.add("reach_check", plan.stats.reach_check)
				.add("verdict", game::reach_verdict_name(plan.stats.verdict))
				.add("ms", plan.stats.milliseconds)
				.add("searches", plan.stats.searches)
				.add("nodes", plan.stats.expanded_nodes)
				.add("scanned", plan.stats.scanned_tiles)
				.add("budget_spent", plan.stats.budget_spent)
				.add("steps", plan.stats.steps)
				.add("cost", plan.stats.cost)
				.add("refused", plan.refused)
				.add("from_x", start.x)
				.add("from_y", start.y)
				.add("goal_x", m_move_goal.x)
				.add("goal_y", m_move_goal.y);
		});
	}
#endif

	void in_game_screen::build_path_regions()
	{
#ifdef DEF_CLAUDE_TESTING
		const auto started = std::chrono::steady_clock::now();
		// the static shape only: occupants move every tick, so the planner reads them live instead
		const std::unordered_set<std::uint32_t> nobody;
		const map_passability terrain(m_map, nobody);
		m_path_open_regions.build(terrain, m_map.width, m_map.height);
		const teleport_avoiding_passability no_teleports(terrain, m_teleport_tiles, nobody);
		m_path_safe_regions.build(no_teleports, m_map.width, m_map.height);
		m_path_regions_ms =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		m_path_region_update_ms = 0.0;
#endif
	}

	void in_game_screen::note_path_tile_changed([[maybe_unused]] int x, [[maybe_unused]] int y)
	{
#ifdef DEF_CLAUDE_TESTING
		if (!m_map.in_bounds(x, y))
		{
			return; // a footprint tile off the map changes nothing
		}
		const bool open = m_map.is_passable(x, y);
		m_path_open_regions.set_walkable(x, y, open);
		m_path_safe_regions.set_walkable(x, y, open && !m_teleport_tiles.contains(pack_tile(x, y)));
#endif
	}

	void in_game_screen::note_path_footprint_changed([[maybe_unused]] const map_object& object)
	{
#ifdef DEF_CLAUDE_TESTING
		for (const game::footprint_offset offset : object.footprint)
		{
			note_path_tile_changed(object.tile_x + offset.dx, object.tile_y + offset.dy);
		}
#endif
	}

	std::unordered_set<std::uint32_t> in_game_screen::teleport_cluster_at(game::tile_coord tile) const
	{
		std::unordered_set<std::uint32_t> cluster;
		const std::uint32_t first = pack_tile(tile.x, tile.y);
		if (!m_teleport_tiles.contains(first))
		{
			return cluster;
		}
		// a flood over the 8 neighbours; clusters are a handful of tiles (18 at most, measured 2026-10-05)
		std::vector<game::tile_coord> frontier{tile};
		cluster.insert(first);
		while (!frontier.empty())
		{
			const game::tile_coord current = frontier.back();
			frontier.pop_back();
			for (const game::tile_delta step : game::direction_deltas)
			{
				const game::tile_coord next{current.x + step.dx, current.y + step.dy};
				if (next.x < 0 || next.y < 0)
				{
					continue;
				}
				const std::uint32_t key = pack_tile(next.x, next.y);
				if (m_teleport_tiles.contains(key) && cluster.insert(key).second)
				{
					frontier.push_back(next);
				}
			}
		}
		return cluster;
	}

	void in_game_screen::refuse_move(game::tile_coord goal)
	{
		m_path.clear();
		m_path_index = 0;
		// a step in flight still lands: the arrival check settles it into the stand pose at the tile boundary
		m_has_move_goal = m_player.is_moving();
		hb::log::info("move to ({},{}) refused: only a teleport leads there", goal.x, goal.y);
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "move_refused", [&](journal_fields& fields)
		{
			fields.add("from_x", m_player.tile_x())
				.add("from_y", m_player.tile_y())
				.add("goal_x", goal.x)
				.add("goal_y", goal.y)
				.add("reason", "teleport_route");
		});
		// the refused order closes any walk in flight, then answers its own follower as a walk_stopped
		m_agent_walk_outcome = agent_walk_outcome::refused;
		if (m_agent_walk.active && !(m_agent_walk.goal == goal))
		{
			agent_walk_end("new_order");
		}
		m_agent_walk.active = true;
		m_agent_walk.goal = goal;
		m_agent_walk.map = m_map_name;
		agent_walk_end("refused");
#endif
	}

	void in_game_screen::advance_along_path()
	{
		// dead: no stepping until revive (the body holds its dying pose; the server also rejects moves)
		if (m_player_dead)
		{
			return;
		}
		// staggered by a hit: no stepping while the flinch plays (the queued path resumes once it ends; the
		// server also rejects moves during this window)
		if (m_player_flinch_seconds > 0.0)
		{
			return;
		}
		// casting: no stepping while a spell cast streams out - the caster stays put for its cast_length
		if (m_cast_lock_seconds > 0.0)
		{
			return;
		}
		// nor while a cast is winding up - the caster is committed until the charge completes
		if (is_charging_spell())
		{
			return;
		}
		// A step is ready once the render slide has finished (move_progress() is 1.0 when there is none).
		const bool slide_done = m_player.move_progress() >= 1.0;
		if (m_path_index >= m_path.size())
		{
			// arrived: stop walking once the final slide of a commanded move completes. Gated on an active
			// move goal so this never interferes with other drivers of the player (e.g. the autowalk test).
			if (m_has_move_goal && slide_done && m_player.is_moving())
			{
				m_player.start_rest(); // settle into the current stance's stand pose (combat keeps combat)
				m_has_move_goal = false;
			}
			return;
		}
		if (!slide_done)
		{
			return;
		}
		// HB-0354: no new step while a swing plays, the server's stagger runs, or the post-action hold counts down;
		// the path is kept, so the walk resumes on this tile once the gate clears
		if (movement_gate() != move_gate::none)
		{
			return;
		}
		// The original's right-click stop: halt at this tile boundary while the right button is held.
		if (m_right_held)
		{
			m_player.start_rest(); // settle into the current stance's stand pose (combat keeps combat)
			m_path.clear();
			m_path_index = 0;
			m_has_move_goal = false;
			return;
		}
		// A bow stops at the first tile its target is in reach from; the pending attack fires next update (HB-0377).
		if (pending_shot_in_reach())
		{
			m_player.start_rest();
			m_path.clear();
			m_path_index = 0;
			m_has_move_goal = false;
			return;
		}
		// networked: do not predict further ahead than the in-flight window allows
		if (m_networked && m_unconfirmed_moves >= max_in_flight_moves)
		{
			return;
		}

		const game::tile_coord next = m_path[m_path_index];
		if (!tile_walkable(next.x, next.y))
		{
			// proactive re-validate: the next tile is no longer walkable - re-path from here to the goal
			if (m_has_move_goal)
			{
				issue_move_to(m_move_goal.x, m_move_goal.y);
			}
			else
			{
				m_path.clear();
				m_path_index = 0;
			}
			return;
		}

		const int from_x = m_player.tile_x();
		const int from_y = m_player.tile_y();
		const game::direction dir = game::direction_from_delta(next.x - from_x, next.y - from_y);
		// Run is decided at the tile boundary (shift or Ctrl+R); out of stamina a networked player walks, as the server
		// does.
		const bool running = (m_context.shift_down || m_context.game.run_toggle) &&
		                     (!m_networked || m_vitals.sp > 0);
		m_player.start_move(dir, running); // predict immediately (optimistic)
		if (running)
		{
			// A run kicks dust off the tile being left, alternating feet (1999: Game.cpp:5787); never suppressed by a
			// status.
			m_run_dust_left_foot = !m_run_dust_left_foot;
			const double foot = m_run_dust_left_foot ? -run_dust_foot_offset : run_dust_foot_offset;
			const std::string_view kicked = m_weather.weather01() > run_wet_ground_threshold
			                                    ? run_splash_effect  // wet ground splashes instead
			                                    : run_dust_effect;
			m_effects.spawn_once(kicked, from_x * tile_pixels + tile_pixels / 2.0 + foot,
			                     from_y * tile_pixels + tile_pixels / 2.0, m_context.target,
			                     m_context.archives);
		}
		++m_path_index;
#ifdef DEF_CLAUDE_TESTING
		// a DELTA, at the tile boundary where the step is decided - not a per-frame position snapshot,
		// which would fill the ring in seconds and say nothing get_state cannot
		journal_record(journal_channel::state_player, "player_moved", [&](journal_fields& fields)
		{
			fields.add("from_x", from_x)
				.add("from_y", from_y)
				.add("to_x", next.x)
				.add("to_y", next.y)
				.add("direction", static_cast<int>(dir))
				.add("running", running)
				.add("predicted", true);
		});
#endif
		if (m_networked)
		{
			send_move_request(from_x, from_y, next.x, next.y, dir, running);
		}

		// Stepping onto a teleport tile is the last step: truncate the queued path so nothing is rejected after it.
		if (m_teleport_tiles.contains(pack_tile(next.x, next.y)))
		{
			m_path.clear();
			m_path_index = 0;
			m_has_move_goal = false;
		}
	}

	void in_game_screen::send_move_request(int from_x, int from_y, int to_x, int to_y,
	                                       game::direction step_dir, bool running)
	{
		hb::shared::net::move_request request;
		request.sequence = m_move_sequence++;
		request.from_x = static_cast<std::int16_t>(from_x);
		request.from_y = static_cast<std::int16_t>(from_y);
		request.to_x = static_cast<std::int16_t>(to_x);
		request.to_y = static_cast<std::int16_t>(to_y);
		request.direction = static_cast<std::uint8_t>(step_dir);
		request.running = running ? 1 : 0;
		m_connection.queue(request.serialize());
		++m_unconfirmed_moves;
	}

	void in_game_screen::reconcile_reject(int x, int y, std::uint8_t direction,
	                                      hb::shared::net::move_reject_reason reason)
	{
		// The server refused a predicted step: the tile is authoritative (a small correction glides), the pose
		// comes from start_rest(), and only an occupancy loss keeps the goal for a fresh path around the winner.
		using reject_reason = hb::shared::net::move_reject_reason;
		const bool occupancy_loss =
			reason == reject_reason::blocked_entity || reason == reject_reason::blocked_terrain;
		// HB-0354: a stagger or an action recovery expires on its own, so the walk is kept and resumes after it - a
		// bounded number of times, so a server that keeps refusing cannot loop the client
		const bool timed_reject = reason == reject_reason::staggered || reason == reject_reason::action_recovery;
		const bool timed_retry = timed_reject && m_has_move_goal && m_timed_reject_retries < max_timed_reject_retries;
		m_timed_reject_retries = timed_retry ? m_timed_reject_retries + 1 : 0;
#ifdef DEF_CLAUDE_TESTING
		const int rejected_from_x = m_player.tile_x();
		const int rejected_from_y = m_player.tile_y();
#endif
		// where the sprite is drawn RIGHT NOW, in fractional tiles - entity_render_center IS the expression the
		// draw places the sprite at, so this is exactly the pixel the correction starts from
		const world_point drawn = entity_render_center(m_player, 0.0, tile_pixels);
		const double drawn_tile_x = drawn.x / tile_pixels - 0.5;
		const double drawn_tile_y = drawn.y / tile_pixels - 0.5;
		const double correction_tiles =
			std::max(std::abs(drawn_tile_x - x), std::abs(drawn_tile_y - y));
		const bool glide = correction_tiles < move_correction_glide_max_tiles;

		m_player.set_direction(direction);
		m_player.start_rest(); // the stance-aware stand: a combat-stance player stays in combat stance
		if (glide)
		{
			// Glide the rubber-band; begin_slide still snaps past its own distance ceiling.
			m_player.glide_to(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
			                  move_correction_glide_seconds);
		}
		else
		{
			m_player.set_tile(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
		}
		m_unconfirmed_moves = 0;
		m_path.clear();
		m_path_index = 0;
		if (occupancy_loss && m_has_move_goal)
		{
			// keep the goal and re-path from the authoritative tile (issue_move_to re-reads occupancy, so the
			// winner of the tile is routed around). issue_move_to re-sets m_has_move_goal itself.
			const game::tile_coord goal = m_move_goal;
			issue_move_to(goal.x, goal.y);
		}
		else if (timed_retry)
		{
			// wait the server's timer out from now, so the next step cannot beat it: a stagger whose hit was not seen
			// yet holds one hit animation, a recovery the server still runs holds a full post-action hold; the
			// movement gate keeps the re-planned path waiting until then
			if (reason == reject_reason::action_recovery)
			{
				m_move_hold_seconds = std::max(m_move_hold_seconds, game::post_action_move_hold_seconds);
			}
			else if (m_server_stagger_seconds <= 0.0)
			{
				note_local_stagger();
			}
			const game::tile_coord goal = m_move_goal;
			issue_move_to(goal.x, goal.y);
		}
		else
		{
			m_has_move_goal = false;
#ifdef DEF_CLAUDE_TESTING
			agent_walk_hint("blocked");
#endif
		}
		hb::log::info("move rejected by server (reason {}) - authoritative tile ({},{}){}",
		              static_cast<int>(reason), x, y, (occupancy_loss || timed_retry) ? ", re-pathing" : "");
#ifdef DEF_CLAUDE_TESTING
		// the same event type as a predicted step, flagged so an agent can tell a snap from a walk
		journal_record(journal_channel::state_player, "player_moved", [&](journal_fields& fields)
		{
			fields.add("from_x", rejected_from_x)
				.add("from_y", rejected_from_y)
				.add("to_x", x)
				.add("to_y", y)
				.add("direction", static_cast<int>(direction))
				.add("running", false)
				.add("predicted", false)
				.add("reason", "move_reject")
				.add("reject_reason", static_cast<int>(reason))
				.add("repathed", (occupancy_loss || timed_retry) && m_has_move_goal)
				.add("glided", glide);
		});
#endif
	}

	void in_game_screen::request_stance_change(bool combat)
	{
		if (m_player_dead)
		{
			return; // a corpse holds its pose until revive - the server refuses a dead player's request too
		}
		if (!m_networked)
		{
			// No authority to ask (no world server in a local session), so the pose is ours to set. This is
			// the ONLY path left that moves our own stance locally.
			m_player.set_combat_stance(combat);
			hb::log::info("stance {} (local)", combat ? "combat" : "peace");
#ifdef DEF_CLAUDE_TESTING
			journal_stance_changed();
#endif
			return;
		}
		if (m_phase != phase::entered)
		{
			return; // not in the world yet: nothing to ask, and the spawn seeds the pose anyway
		}
		// Ask, do not adopt: the server broadcasts entity_status_changed; a refusal is silent.
		hb::shared::net::stance_change_request request;
		request.combat_stance = combat ? stance_combat : stance_peace;
		m_connection.queue(request.serialize());
		hb::log::info("stance change requested: {}", combat ? "combat" : "peace");
#ifdef DEF_CLAUDE_TESTING
		journal_stance_requested(combat);
#endif
	}

	void in_game_screen::send_facing_change(std::uint8_t direction)
	{
		if (!m_networked || m_phase != phase::entered)
		{
			return; // no authority to tell (a local session), or not in the world yet
		}
		// A turn that is not part of a step reaches the wire here; the caller only sends an actual change.
		hb::shared::net::facing_change_request request;
		request.direction = direction;
		m_connection.queue(request.serialize());
#ifdef DEF_CLAUDE_TESTING
		journal_facing_requested(direction);
#endif
	}
} // namespace hb::client
