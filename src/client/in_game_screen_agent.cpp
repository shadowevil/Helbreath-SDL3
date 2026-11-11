#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "appearance_colors.h" // model_bench's dummy colours
#include "content_cache.h"
#include "grass_bake.h" // press_bench (HB-0748)
#include "grass_look_dialog.h" // gated internally by DEF_CLAUDE_TESTING
#include "object_editor_dialog.h" // gated internally by DEF_CLAUDE_TESTING
#include "object_shadows.h"
#include "sprite.h"

#include "shared/game/animation_table.h" // creature_action::dying, press_bench's pose
#include "shared/game/entity_action.h" // post_action_move_hold_seconds, shared with the server
#include "shared/game/entity_registry.h"
#include "shared/game/relationship.h"
#include "shared/game/tile_geometry.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#ifdef DEF_CLAUDE_TESTING
#include <nlohmann/json.hpp>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <chrono>
#include <charconv>
#include <cstdint>
#include <system_error>
#include <format>
#include <iterator> // make_move_iterator: composing the agent widget report out of two ordered halves
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

// The in-game screen's agent bridge (DEF_CLAUDE_TESTING): the event journal, probes, widgets and world commands.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;
	namespace units = hb::shared::units;

#ifdef DEF_CLAUDE_TESTING
	namespace
	{
		// direction.h's eight facings by index, for the bridge's facing readouts
		constexpr std::array<std::string_view, hb::shared::game::direction_count> facing_names{
			"north", "north_east", "east", "south_east", "south", "south_west", "west", "north_west"};

		// A swing_resolution's outcome as the journal names it.
		std::string_view swing_outcome_name(hb::shared::net::swing_outcome outcome)
		{
			switch (outcome)
			{
			case hb::shared::net::swing_outcome::landed:
				return "landed";
			case hb::shared::net::swing_outcome::evaded:
				return "evaded";
			case hb::shared::net::swing_outcome::missed:
				return "missed";
			case hb::shared::net::swing_outcome::cancelled:
				return "cancelled";
			case hb::shared::net::swing_outcome::dodged:
				return "dodged";
			case hb::shared::net::swing_outcome::blocked:
				return "blocked";
			}
			return "unknown";
		}
	}

	// Streamed-entity journal records, so a two-client test can assert what each client saw.
	void in_game_screen::journal_entity_moved(std::uint32_t object_id, int x, int y, bool running)
	{
		journal_record(journal_channel::state_entity_motion, "entity_moved", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("x", x).add("y", y).add("running", running);
		});
	}

	void in_game_screen::journal_entity_stopped(std::uint32_t object_id, int x, int y)
	{
		journal_record(journal_channel::state_entity_motion, "entity_stopped", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("x", x).add("y", y);
		});
	}

	void in_game_screen::journal_entity_facing(std::uint32_t object_id, std::uint8_t direction, bool is_self)
	{
		journal_record(journal_channel::state_entity, "entity_facing_changed", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("direction", direction).add("self", is_self);
		});
	}

	void in_game_screen::journal_entity_hp(std::uint32_t object_id, int hp, int max_hp)
	{
		// remotes only - the local player's HP already reports through player_stat_changed on the state.player
		// channel, and emitting both would double a channel that regen alone keeps busy
		journal_record(journal_channel::state_entity, "entity_hp", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("hp", hp).add("max_hp", max_hp);
		});
	}

	void in_game_screen::journal_entity_left(std::uint32_t object_id, std::string_view reason)
	{
		journal_record(journal_channel::state_entity, "entity_left", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("reason", reason);
		});
	}

	void in_game_screen::journal_map_changed(std::string_view from, int x, int y, std::string_view reason)
	{
		journal_record(journal_channel::state_map, "map_changed", [&](journal_fields& fields)
		{
			fields.add("from", from).add("to", m_map_name).add("x", x).add("y", y).add("reason", reason);
		});
	}

	void in_game_screen::journal_spell_cast_begin(const hb::shared::net::spell_cast_begin& begin)
	{
		journal_record(journal_channel::visual_effect, "spell_cast_begin", [&](journal_fields& fields)
		{
			fields.add("caster", begin.caster_id).add("spell", begin.spell_id).add("cast_ms", begin.cast_ms);
		});
	}

	void in_game_screen::journal_entity_equipment(std::uint32_t object_id, std::size_t worn_count)
	{
		journal_record(journal_channel::state_entity, "entity_equipment", [&](journal_fields& fields)
		{
			fields.add("object_id", object_id).add("worn", static_cast<int>(worn_count));
		});
	}

	void in_game_screen::journal_entity_status(const hb::shared::net::entity_status_changed& status, bool is_self)
	{
		journal_record(journal_channel::state_entity, "entity_status", [&](journal_fields& fields)
		{
			fields.add("object_id", status.object_id)
				.add("self", is_self)
				.add("faction", static_cast<int>(status.faction))
				.add("engagement", static_cast<int>(status.engagement))
				.add("criminal_count", status.criminal_count)
				.add("combat_stance", status.combat_stance != 0)
				.add("dead", status.dead != 0);
		});
	}

	void in_game_screen::journal_attack_event(const hb::shared::net::attack_event& event)
	{
		using hb::shared::net::attack_delivery;
		const auto delivery = static_cast<attack_delivery>(event.delivery);
		const std::string_view delivery_name = delivery == attack_delivery::arrow   ? "arrow"
		                                       : delivery == attack_delivery::spell ? "spell"
		                                                                            : "melee";
		journal_record(journal_channel::state_entity, "attack_event", [&](journal_fields& fields)
		{
			fields.add("attacker_id", event.attacker_id)
				.add("target_id", event.target_id)
				.add("attack_type", static_cast<int>(event.attack_type))
				.add("stance", static_cast<int>(event.stance))
				.add("hit", event.hit == hb::shared::net::attack_hit_landed)
				.add("evaded", event.hit == hb::shared::net::attack_hit_evaded)
				.add("pending", event.hit == hb::shared::net::attack_hit_pending)
				.add("killed", event.killed != 0)
				.add("damage", static_cast<int>(event.damage))
				.add("delivery", delivery_name)
				.add("no_ammo", event.no_ammo)
				.add("swing_slow_pct", static_cast<int>(event.swing_slow_pct)) // HB-0775
				.add("swing_haste_pct", static_cast<int>(event.swing_haste_pct)); // HB-0840
		});
	}

	void in_game_screen::journal_swing_resolution(const hb::shared::net::swing_resolution& resolution)
	{
		const std::string_view outcome_name = swing_outcome_name(resolution.outcome);
		journal_record(journal_channel::state_entity, "swing_resolution", [&](journal_fields& fields)
		{
			fields.add("attacker_id", resolution.attacker_id)
				.add("target_id", resolution.target_id)
				.add("outcome", outcome_name)
				.add("attack_type", static_cast<int>(resolution.attack_type))
				.add("killed", resolution.killed != 0)
				.add("damage", static_cast<int>(resolution.damage));
		});
	}

	void in_game_screen::journal_arrow(const arrow_shot& shot, std::string_view event_name)
	{
		// release: the flight it was given; landing: whether the server's hit was already waiting for it
		journal_record(journal_channel::state_entity, event_name, [&](journal_fields& fields)
		{
			fields.add("attacker_id", shot.attacker_id)
				.add("target_id", shot.target_id)
				.add("critical", shot.attack_type == attack_type_critical)
				.add("flight_ms", shot.flight_seconds * units::milliseconds_per_second)
				.add("angle_degrees", shot.angle_degrees)
				.add("impact_held", shot.impact_received);
		});
	}

	void in_game_screen::journal_attack_request(std::uint32_t target_id, std::uint8_t attack_type,
	                                            std::uint8_t attack_modes)
	{
		// The attack_modes bits this swing put on the wire (HB-0378), split into its two halves.
		journal_record(journal_channel::state_player, "attack_request_sent", [&](journal_fields& fields)
		{
			fields.add("target_id", static_cast<std::int64_t>(target_id))
				.add("attack_type", static_cast<int>(attack_type))
				.add("safe_mode", hb::shared::net::attack_modes_safe(attack_modes))
				.add("force_held", hb::shared::net::attack_modes_force(attack_modes));
		});
	}

	void in_game_screen::journal_stance_changed()
	{
		journal_record(journal_channel::state_player, "stance_changed", [this](journal_fields& fields)
		{
			const bool combat = m_player.is_combat_stance();
			fields.add("stance", combat ? "combat" : "peace").add("combat", combat);
		});
	}

	void in_game_screen::journal_stance_requested(bool combat)
	{
		journal_record(journal_channel::state_player, "stance_requested", [&](journal_fields& fields)
		{
			fields.add("stance", combat ? "combat" : "peace").add("combat", combat);
		});
	}

	void in_game_screen::journal_facing_requested(std::uint8_t direction)
	{
		journal_record(journal_channel::state_player, "facing_requested", [&](journal_fields& fields)
		{
			fields.add("direction", direction);
		});
	}

	void in_game_screen::journal_stat_deltas()
	{
		agent_journal& journal = agent_journal::get();
		if (!journal.enabled(journal_channel::state_player))
		{
			// the mirror deliberately stays where it was: switching the channel back on then reports every
			// stat that moved while it was off, as one delta each, rather than losing them
			return;
		}
		// the seven primary attributes, in the wire order the server streams them
		static constexpr std::array<std::string_view, hb::shared::net::character_stat_count> attribute_names{
			"str", "vit", "dex", "int", "mag", "spi", "agi"};
		const auto report = [](std::string_view stat, std::int64_t value, std::int64_t previous)
		{
			journal_record(journal_channel::state_player, "player_stat_changed", [&](journal_fields& fields)
			{
				fields.add("stat", stat).add("value", value).add("previous", previous);
			});
		};
		const auto compare_int = [&](std::string_view stat, int live, int& mirrored)
		{
			if (live != mirrored)
			{
				report(stat, live, mirrored);
				mirrored = live;
			}
		};
		compare_int("hp", m_vitals.hp, m_journal_vitals.hp);
		compare_int("max_hp", m_vitals.max_hp, m_journal_vitals.max_hp);
		compare_int("mp", m_vitals.mp, m_journal_vitals.mp);
		compare_int("max_mp", m_vitals.max_mp, m_journal_vitals.max_mp);
		compare_int("sp", m_vitals.sp, m_journal_vitals.sp);
		compare_int("max_sp", m_vitals.max_sp, m_journal_vitals.max_sp);
		compare_int("hunger", m_vitals.hunger, m_journal_vitals.hunger);
		compare_int("max_hunger", m_vitals.max_hunger, m_journal_vitals.max_hunger);
		compare_int("level", m_vitals.level, m_journal_vitals.level);
		compare_int("unspent_points", m_stats.unspent_points, m_journal_stats.unspent_points);
		if (m_vitals.experience != m_journal_vitals.experience)
		{
			report("experience", static_cast<std::int64_t>(m_vitals.experience),
			       static_cast<std::int64_t>(m_journal_vitals.experience));
			m_journal_vitals.experience = m_vitals.experience;
		}
		if (m_vitals.experience_next != m_journal_vitals.experience_next)
		{
			report("experience_next", static_cast<std::int64_t>(m_vitals.experience_next),
			       static_cast<std::int64_t>(m_journal_vitals.experience_next));
			m_journal_vitals.experience_next = m_vitals.experience_next;
		}
		for (std::size_t i = 0; i < attribute_names.size(); ++i)
		{
			compare_int(attribute_names[i], m_stats.attributes[i], m_journal_stats.attributes[i]);
		}
	}

	void in_game_screen::journal_cast_click_ignored(int screen_x, int screen_y, std::string_view reason)
	{
		// Self-explaining: spell, remaining and total wind-up, and the clicked point, in one row.
		const game::tile_coord tile = tile_at_screen(screen_x, screen_y);
		journal_record(journal_channel::client_warnings, "cast_click_ignored", [&](journal_fields& fields)
		{
			fields.add("spell", m_cast_spell_id)
				.add("reason", reason)
				.add("remaining_ms", static_cast<std::int64_t>(m_server_cast_seconds * units::milliseconds_per_second + 0.5))
				.add("x", screen_x)
				.add("y", screen_y)
				.add("tile_x", static_cast<int>(tile.x))
				.add("tile_y", static_cast<int>(tile.y));
		});
	}

	void in_game_screen::journal_aim_patch(std::string_view what, std::string_view detail)
	{
		// One row per event with the whole patch state, so a test reads the row and not the screenshot.
		journal_record(journal_channel::visual_effect, "aim_patch", [&](journal_fields& fields)
		{
			fields.add("event", what)
				.add("detail", detail)
				.add("spell", m_cast_spell_id)
				.add("tile_x", m_destination_aim.tile().x)
				.add("tile_y", m_destination_aim.tile().y)
				.add("red", m_destination_aim.red())
				.add("locked", m_destination_aim.locked())
				.add("fade_remaining_ms", static_cast<std::int64_t>(
				     m_destination_aim.fade_remaining_seconds() * units::milliseconds_per_second + 0.5));
		});
	}

	void in_game_screen::journal_cast_aim(std::uint32_t target_id, game::tile_coord aim,
	                                      game::tile_coord cursor_tile, bool on_self)
	{
		// Both tiles, since the body tile vs cursor tile fault is invisible from one; the attack_modes
		// halves as sent (HB-0378).
		journal_record(journal_channel::visual_effect, "spell_release_sent", [&](journal_fields& fields)
		{
			fields.add("spell", m_cast_spell_id)
				.add("spell_row_id", static_cast<std::int64_t>(m_cast_spell_row_id))
				.add("target_id", static_cast<std::int64_t>(target_id))
				.add("on_self", on_self)
				.add("safe_mode", spell_safe_attack_armed())
				.add("force_held", action_held(input_action::attack_friendly))
				.add("tile_x", aim.x)
				.add("tile_y", aim.y)
				.add("cursor_tile_x", cursor_tile.x)
				.add("cursor_tile_y", cursor_tile.y);
		});
	}

	std::string in_game_screen::agent_probe(int logical_x, int logical_y)
	{
		nlohmann::json probe;
		probe["logical"] = {logical_x, logical_y};
		probe["player_tile"] = {static_cast<int>(m_player.tile_x()), static_cast<int>(m_player.tile_y())};
		// HB-0820: the own body's motion, so a pose stuck in a step reads without a screenshot
		probe["player_motion"] = {{"action", m_player.action()}, // hb::shared::game::entity_action (4 = run)
		                          {"moving", m_player.is_moving()},
		                          {"slide_done", m_player.move_progress() >= 1.0},
		                          {"move_goal", m_has_move_goal},
		                          {"path_left", m_path.size() - std::min(m_path_index, m_path.size())}};
		if (!m_minimap.is_empty())
		{
			// The corner minimap's last drawn view, unrounded: it moves every frame of a step, not once per tile.
			const minimap::view_probe& view = m_minimap.corner_view_probe();
			probe["minimap_view"] = {{"origin_tile", {view.origin_tile_x, view.origin_tile_y}},
			                         {"origin_px", {view.origin_px_x, view.origin_px_y}},
			                         {"player_tile", {view.player_tile_x, view.player_tile_y}},
			                         {"level", view.level}};
		}
		probe["combat_stance"] = m_player.is_combat_stance();
		probe["player_dead"] = m_player_dead;
		probe["player_facing"] = m_player.facing();
		probe["player_facing_name"] = facing_names[m_player.facing() % facing_names.size()];
		// HB-0348: the live and drawn motes of the teleport pads
		probe["teleport_smoke"] = {{"enabled", m_teleport_smoke.enabled()},
		                           {"teleport_tiles", m_teleport_tiles.size()},
		                           {"motes", m_teleport_smoke.mote_count()},
		                           {"motes_drawn", m_teleport_smoke.motes_drawn()},
		                           {"blooms_drawn", m_teleport_smoke.blooms_drawn()},
		                           {"mote_lights", m_teleport_smoke.lights_declared()},
		                           {"depth_tested", m_teleport_smoke_tested},
		                           {"repaints", m_teleport_smoke.repaints()}};
		// HB-0411: the teleport glide (progress 0..1 of its eased clock, 0 when none) and the camera it moves
		probe["camera_slide"] = {{"active", m_camera.is_sliding()},
		                         {"progress", m_camera.slide_progress()},
		                         {"total_ms", static_cast<std::int64_t>(
		                              m_camera.slide_total_seconds() * units::milliseconds_per_second + 0.5)},
		                         {"center", {m_camera.center_x(), m_camera.center_y()}},
		                         {"released_destination", m_released_destination.has_value()}};
		// HB-0411: every spell cooldown still running - what is left of it, in ms and as the book's shroud fraction
		nlohmann::json cooldowns = nlohmann::json::array();
		const auto cooldown_now = std::chrono::steady_clock::now();
		for (const auto& [spell_id, cooldown] : m_spell_cooldowns)
		{
			const double left = std::chrono::duration<double>(cooldown.ready_at - cooldown_now).count();
			if (left > 0.0)
			{
				cooldowns.push_back({{"spell", spell_id},
				                     {"remaining_ms", static_cast<std::int64_t>(left * units::milliseconds_per_second + 0.5)},
				                     {"fraction", spell_cooldown_fraction(spell_id)}});
			}
		}
		probe["spell_cooldowns"] = std::move(cooldowns);
		// HB-0411: the destination spell's aim patch - where it is, whether it reads red, and the click-lock fade
		probe["aim_patch"] = {{"shown", m_destination_aim.shown()},
		                      {"tile", {m_destination_aim.tile().x, m_destination_aim.tile().y}},
		                      {"valid", m_destination_aim.shown() && !m_destination_aim.red()},
		                      {"red", m_destination_aim.red()},
		                      {"verdict", destination_aim::verdict_name(m_destination_aim.last_verdict())},
		                      {"locked", m_destination_aim.locked()},
		                      {"fade_remaining_ms", static_cast<std::int64_t>(
		                           m_destination_aim.fade_remaining_seconds() * units::milliseconds_per_second + 0.5)},
		                      {"opacity", m_destination_aim.smoke().opacity()},
		                      {"snaps", m_destination_aim.snaps()},
		                      {"rebuild_us", m_destination_aim.smoke().last_rebuild_microseconds()},
		                      {"armed_destination", armed_destination_row() != nullptr},
		                      {"wind_up_begun", m_cast_begun},
		                      {"motes", m_destination_aim.smoke().mote_count()},
		                      {"motes_drawn", m_destination_aim.smoke().motes_drawn()},
		                      {"fields_drawn", m_destination_aim.smoke().groups_drawn()}};
		// HB-0365: the critical strikes in flight, and what the last frame drew and lit of them
		probe["critical_static"] = {{"enabled", m_critical_static.enabled()},
		                            {"strikes", m_critical_static.strike_count()},
		                            {"arcs_drawn", m_critical_static.arcs_drawn()},
		                            {"specks_drawn", m_critical_static.specks_drawn()},
		                            {"lights", m_critical_static.lights_declared()}};
		// and where their draws spent their time since the client started, in microseconds
		constexpr std::uint64_t nanoseconds_per_microsecond = 1000;
		const static_electricity::cost_split& strike_cost = m_critical_static.cost();
		probe["critical_static"]["cost_us"] = {{"rolls", strike_cost.rolls_ns / nanoseconds_per_microsecond},
		                                       {"build", strike_cost.build_ns / nanoseconds_per_microsecond},
		                                       {"depth", strike_cost.depth_ns / nanoseconds_per_microsecond},
		                                       {"quads", strike_cost.quads_ns / nanoseconds_per_microsecond},
		                                       {"draws", strike_cost.draws},
		                                       {"arcs", strike_cost.arcs}};
		// The two attack_modes halves a request would carry now (HB-0378); a cast's targeting reads the latch alone.
		probe["safe_mode"] = m_context.game.safe_attack; // the sticky Home-key latch
		probe["force_held"] = action_held(input_action::attack_friendly);       // hardware Ctrl or the bridge's modifier latch

		// The two Illusion states, neither answerable from a screenshot.
		probe["illusion_disguises_factions"] = illusion_disguises_factions();
		probe["illusion_inverts_movement"] = illusion_inverts_movement();
		// masks_identity: a disguised crowd looks like an ordinary one in a screenshot.
		probe["illusion_masks_identity"] = illusion_masks_identity();

		// HUD hit-test first: a click on the bottom bar is consumed before any world command (see handle_event),
		// so report whether this point lands on the bar and specifically on the stance toggle.
		int hud_px = 0;
		int hud_py = 0;
		hud_local_point(logical_x, logical_y, hud_px, hud_py);
		const bool on_hud = hud_bar_rect().contains(hud_px, hud_py);
		probe["on_hud"] = on_hud;
		// what a click here reaches first - a window, a modal, the bar, the minimap, the big map - else the world
		const agent_front front = agent_front_at(logical_x, logical_y);
		probe["front"] = {{"kind", front.kind}, {"owner", front.owner}};
		if (front.kind != front_kind::world)
		{
			probe["covered_by"] = front.owner;
		}
		if (on_hud)
		{
			probe["on_stance_button"] = hud_stance_rect().contains(hud_px, hud_py);
		}
		else
		{
			// the world tile the point resolves to (the same tile_at_screen a real click uses), plus any
			// attackable creature whose silhouette it lands on - so the harness can aim a move/attack exactly.
			const game::tile_coord tile = tile_at_screen(logical_x, logical_y);
			probe["world_tile"] = {static_cast<int>(tile.x), static_cast<int>(tile.y)};
			probe["world_tile_teleport"] = m_teleport_tiles.contains(pack_tile(tile.x, tile.y));
			// Where a ground click would send the player (mirrored under Illusion Movement).
			const game::tile_coord walk_to = illusion_mirror_goal(tile);
			probe["walk_goal_tile"] = {static_cast<int>(walk_to.x), static_cast<int>(walk_to.y)};
			// HB-0321: why the tile blocks - the map file's own bit versus a streamed object's footprint
			nlohmann::json blocking_objects = nlohmann::json::array();
			for (const auto& [object_id, object] : m_map_objects)
			{
				const bool covers = std::any_of(object.footprint.begin(), object.footprint.end(),
				                                [&](const game::footprint_offset& offset)
				                                {
					                                return object.tile_x + offset.dx == tile.x
					                                       && object.tile_y + offset.dy == tile.y;
				                                });
				if (covers)
				{
					blocking_objects.push_back(object_id);
				}
			}
			probe["tile_blocking"] = {
				{"map_blocked", m_map.in_bounds(tile.x, tile.y)
				                    && (m_map.attributes[m_map.index(tile.x, tile.y)] & game::map_flags::blocked) != 0},
				{"object_blocked", m_map.is_object_blocked(tile.x, tile.y)},
				{"object_count", game::object_block_count(m_map, tile.x, tile.y)},
				{"water", m_map.is_water(tile.x, tile.y)},
				{"passable", m_map.is_passable(tile.x, tile.y)},
				{"objects", std::move(blocking_objects)}};
			probe["walk_behind"] = nlohmann::json::parse(walk_behind_probe(logical_x, logical_y));
			probe["bubble"] = nlohmann::json::parse(bubble_probe());
			// The click-to-use object a click here would use (live entities still take the click first).
			if (const std::uint32_t object_id = object_at(logical_x, logical_y, object_pick_filter::interactive);
			    object_id != 0)
			{
				const map_object& object = m_map_objects.at(object_id);
				const hb::shared::net::gameobject_interaction_cache_row& row = *object_interaction(object_id);
				probe["object"] = {{"object_id", object_id},
				                   {"gameobject_id", object.gameobject_id},
				                   {"display_id", object.display_id},
				                   {"tile", {object.tile_x, object.tile_y}},
				                   {"use_range", row.use_range},
				                   {"action", row.action},
				                   {"action_kind", row.action_kind},
				                   {"cursor_frame", object_cursor_frame(row)}};
			}
			probe["object_window"] = m_object_window_id;
			probe["pending_object_use"] = m_pending_object_use_id;
			// The pick a real click resolves, with both verdicts reported separately.
			cursor_pick hit = pick_at(logical_x, logical_y);
			// Our own sprite whether or not anything else is under the point: self_hides_pick means a click
			// here picks up instead of reaching the pick.
			self_pick self = self_pick_at(logical_x, logical_y, hit);
			reveal_under_self(logical_x, logical_y, hit, self);
			probe["on_self_sprite"] = self.on_sprite;
			probe["self_hides_pick"] = self.hides_pick;
			// the generous click-on-self test a left click makes after the pick (pointer_on_self: the sprite box,
			// one tile wide by 52 px up, or the foot tile); true here means a ground click would pick up instead
			probe["on_self_box"] = pointer_on_self(logical_x, logical_y);
			if (hit.identifiable)
			{
				// entity_id always; creature_id (the older key) only when the pick is a creature.
				probe["entity_id"] = hit.id;
				if (!hit.is_player)
				{
					probe["creature_id"] = hit.id;
				}
				probe["is_player"] = hit.is_player;
				probe["dead"] = hit.dead;
				probe["identifiable"] = true;
				probe["attackable"] = hit.attackable;
				probe["interactable"] = hit.interactable;
				if (const remote_entity* remote = remote_of(hit.id); remote != nullptr)
				{
					probe["name"] = remote->display_name;
					if (remote->sim != nullptr)
					{
						// What the nameplate would say, beside true_faction; faction values are entity.h's enum.
						const game::entity& subject = *remote->sim;
						const game::combatant_identity shown = viewed_identity_of(subject, hit.is_player);
						game::combatant_identity plate = shown;
						plate.invulnerable = false; // the plate's own rule: a keeper reads by faction, not green
						const game::relationship rel =
							game::compute_relationship(identity_of(m_player, true), plate);
						probe["true_faction"] = static_cast<int>(subject.get_faction());
						probe["plate_faction"] = static_cast<int>(shown.team);
						probe["plate_criminal"] = hit.is_player && shown.criminal_count > 0;
						probe["plate_relationship"] = rel == game::relationship::enemy      ? "enemy"
						                              : rel == game::relationship::friendly ? "friendly"
						                                                                    : "neutral";
						// The plate's two lines as text, so a harness can assert the identity mask.
						const plate_heading heading = plate_heading_of(*remote);
						probe["plate_name"] = heading.name;
						probe["plate_role"] = heading.role; // HB-0638 title line, empty when untitled
						probe["plate_summon_countdown"] = plate_summon_countdown_of(*remote);
						probe["plate_allegiance"] = plate_allegiance_of(subject, hit.is_player);
						// the script subtitle lines between them, top to bottom, as drawn (HB-0395)
						nlohmann::json subtitles = nlohmann::json::array();
						for (const subtitle_plate_line& line : subtitle_plate_of(*remote).lines)
						{
							subtitles.push_back(line.text);
						}
						probe["plate_subtitles"] = std::move(subtitles);
						// what one swing of this entity lasts and what it is doing now: a remote player's swing
						// is re-timed by world_rules, invisible to a screenshot (HB-0315)
						probe["action"] = subject.action();
						if (hit.is_player)
						{
							probe["swing_seconds"] =
								subject.action_duration(static_cast<std::uint8_t>(game::entity_action::attack_combat));
							// HB-0775: the last swing's slow percent; its real length is swing_seconds plus it
							probe["swing_slow_pct"] = remote->swing_slow_pct;
						}
					}
				}
			}
		}
		// Every live ground-field cell, since a field's stage and frame are invisible to a screenshot.
		nlohmann::json fields = nlohmann::json::array();
		for (const spell_player::field_cell_report& cell : m_spells.field_cells())
		{
			nlohmann::json row;
			row["cell"] = cell.cell_id;
			row["field"] = cell.field_id;
			row["effect"] = cell.effect;
			row["tile"] = {cell.tile_x, cell.tile_y};
			row["frame"] = cell.frame;
			row["stage"] = cell.stage_index;
			row["repeating"] = cell.repeating;
			row["life"] = cell.life_seconds;
			row["hold"] = cell.hold_seconds;
			fields.push_back(std::move(row));
		}
		probe["ground_fields"] = std::move(fields);
		probe["self_box"] = nlohmann::json::parse(agent_self_box_json());
		return probe.dump();
	}

	agent_front in_game_screen::agent_front_of_window(const dialog& window)
	{
		// the minimap and the big map name themselves; a modal swallows everything; any other window is a window
		agent_front front;
		front.owner = window.agent_owner();
		if (window.id() == dialog_id::minimap)
		{
			front.kind = std::string(front_kind::minimap);
		}
		else if (window.id() == dialog_id::big_map)
		{
			front.kind = std::string(front_kind::big_map);
		}
		else
		{
			front.kind = std::string(window.tier() == dialog_tier::modal ? front_kind::modal : front_kind::window);
		}
		return front;
	}

	agent_front in_game_screen::agent_front_at(int logical_x, int logical_y)
	{
		// handle_event's order: the bar (unless a window sits over it), then the windows, then the world locks
		constexpr std::string_view screen_owner = "screen:in_game";
		const dialog* window = m_dialogs.front_dialog_at(m_context, logical_x, logical_y);
		const bool windows_first = m_dialogs.has_modal() || m_dialogs.windows_cover_bar(m_context);
		int hud_px = 0;
		int hud_py = 0;
		hud_local_point(logical_x, logical_y, hud_px, hud_py);
		const bool on_bar = m_phase == phase::entered && hud_bar_rect().contains(hud_px, hud_py);
		agent_front front;
		front.owner = std::string(screen_owner);
		if (on_bar && !(windows_first && window != nullptr))
		{
			front.kind = std::string(front_kind::action_bar);
			return front;
		}
		if (window != nullptr)
		{
			return agent_front_of_window(*window);
		}
		if (const dialog* blocker = m_dialogs.agent_world_blocker(); blocker != nullptr)
		{
			return agent_front_of_window(*blocker); // a window that blocks world input (none does today, HB-0362)
		}
		if (m_npc_bar.active())
		{
			front.kind = std::string(front_kind::npc_bar);
		}
		else if (m_shop_npc_ucid != 0)
		{
			front.kind = std::string(front_kind::shop_lock);
		}
		else if (m_player_dead)
		{
			front.kind = std::string(front_kind::dead);
		}
		return front;
	}

	std::string in_game_screen::agent_state()
	{
		nlohmann::json state;
		// the first world frame has run: the camera, the map and the player are all real, so a probe is meaningful
		state["spawned"] = m_phase == phase::entered && m_agent_world_frame_drawn;
		if (!m_map_name.empty())
		{
			// `id` is the map's internal name (the only id the client holds); `name` is the localized one
			nlohmann::json map;
			map["id"] = m_map_name;
			map["name"] = localized_map_name();
			map["light"] = std::string(map_environment::map_light_name(m_map_light));
			// the server's pushed levels beside what the sky is actually drawing (sheltered maps draw none)
			map["weather"] = {{"server_clouds01", m_sky_clouds01},
			                  {"server_weather01", m_sky_weather01},
			                  {"clouds01", m_weather.clouds01()},
			                  {"weather01", m_weather.weather01()}};
			state["map"] = std::move(map);
			state["map_id"] = m_map_name; // flat too, since a wait_for condition reads only top-level keys
		}
		// the own body's facing (0-7, direction.h), flat for wait_for; the name beside it reads without the table
		state["player_facing"] = m_player.facing();
		state["player_facing_name"] = facing_names[m_player.facing() % facing_names.size()];
		state["sky_time01"] = m_sky_time01;
		// set_time_of_day's freeze (lighting only), null while the sky follows the server; flat for wait_for
		state["sky_time_override"] =
			m_agent_sky_time_override ? nlohmann::json(*m_agent_sky_time_override) : nlohmann::json(nullptr);
		state["agent_god"] = m_agent_god; // HB-0724: god mode wanted by the attached agent (flat for wait_for)
		// HB-0755: the Object Editor's mode, the picked object (null when none), the unsaved shadow edits, and the picked
		// type's footprint as this client now blocks it
		{
			const auto picked = m_map_objects.find(m_debug_target_object);
			const bool has_pick = picked != m_map_objects.end();
			auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
			nlohmann::json footprint = nlohmann::json::array();
			if (has_pick)
			{
				for (const hb::shared::game::footprint_offset& tile : object_footprint(picked->second))
				{
					footprint.push_back(nlohmann::json::array({static_cast<int>(tile.dx), static_cast<int>(tile.dy)}));
				}
			}
			// HB-0802: the Place and Pivot tabs - the catalog, how many cards the grid drew, the dev placements
			nlohmann::json placements = nlohmann::json::array();
			const std::vector<dev_placement>& dev = m_dev_placements.entries();
			for (std::size_t index = 0; index < dev.size(); ++index)
			{
				const std::uint32_t dev_id = dev_object_id_base + static_cast<std::uint32_t>(index);
				const bool injected = std::ranges::find(m_dev_object_ids, dev_id) != m_dev_object_ids.end();
				placements.push_back(
					{{"map_id", dev[index].map_id},
					 {"display_id", dev[index].display_id},
					 {"tile", nlohmann::json::array({dev[index].x, dev[index].y})},
					 {"gameobject_id_hint", dev[index].gameobject_id_hint.has_value()
					                            ? nlohmann::json(*dev[index].gameobject_id_hint)
					                            : nlohmann::json(nullptr)},
					 {"authored", dev[index].authored},
					 {"object_id", injected ? nlohmann::json(dev_id) : nlohmann::json(nullptr)},
					 {"footprint_tiles", injected ? m_map_objects.at(dev_id).footprint.size() : std::size_t{0}}});
			}
			const std::uint16_t pivot_display = pivot_target();
			nlohmann::json pivot_now = nullptr; // the live first frame's pivot of the Pivot tab's target
			if (pivot_display != 0)
			{
				const object_art_ref pivot_art = object_art_of(pivot_display);
				const hb::shared::sprite_sheet::sprite_frame frame = pivot_art.art->get_frame(pivot_art.frame);
				pivot_now = nlohmann::json::array({frame.pivot_x, frame.pivot_y});
			}
			// HB-0802: the pick as Move / Remove / Revert see it (a removed server object is withheld, still pickable), the
			// move in progress, and every spawn override with the object it matched on this client
			nlohmann::json pick = nullptr;
			const auto withheld_pick = m_dev_withheld_objects.find(m_debug_target_object);
			const bool pick_withheld = withheld_pick != m_dev_withheld_objects.end();
			if (has_pick || pick_withheld)
			{
				const map_object& object = pick_withheld ? withheld_pick->second : picked->second;
				const hb::shared::game::tile_coord streamed = streamed_tile_of(m_debug_target_object, object);
				pick = {{"object_id", m_debug_target_object},
				        {"kind", is_dev_object(m_debug_target_object) ? "placement" : "server"},
				        {"display_id", object.display_id},
				        {"tile", nlohmann::json::array({object.tile_x, object.tile_y})},
				        {"streamed_tile", nlohmann::json::array({streamed.x, streamed.y})},
				        {"moved", m_dev_moved_origins.contains(m_debug_target_object)},
				        {"removed", pick_withheld}};
			}
			nlohmann::json overrides = nlohmann::json::array();
			for (const spawn_override& entry : m_spawn_overrides.entries())
			{
				nlohmann::json matched = nullptr; // the streamed object it applies to now
				for (const auto& [object_id, origin] : m_dev_moved_origins)
				{
					const auto standing = m_map_objects.find(object_id);
					if (entry.map_id == m_map_id && !entry.removed && standing != m_map_objects.end() &&
					    standing->second.display_id == entry.display_id && origin.x == entry.x && origin.y == entry.y)
					{
						matched = object_id;
					}
				}
				for (const auto& [object_id, object] : m_dev_withheld_objects)
				{
					if (entry.map_id == m_map_id && entry.removed && object.display_id == entry.display_id &&
					    object.tile_x == entry.x && object.tile_y == entry.y)
					{
						matched = object_id;
					}
				}
				overrides.push_back({{"map_id", entry.map_id},
				                     {"display_id", entry.display_id},
				                     {"tile", nlohmann::json::array({entry.x, entry.y})},
				                     {"removed", entry.removed},
				                     {"to", entry.removed ? nlohmann::json(nullptr)
				                                          : nlohmann::json::array({entry.to_x, entry.to_y})},
				                     {"object_id", std::move(matched)}});
			}
			state["object_editor"] = {
				{"on", m_context.game.debug_object_editor},
				{"pick", std::move(pick)},
				{"moving_object", m_dev_moving_object == 0 ? nlohmann::json(nullptr) : nlohmann::json(m_dev_moving_object)},
				{"overrides", std::move(overrides)},
				{"overrides_file", m_spawn_overrides.file().string()},
				{"dialog_open", editor != nullptr},
				{"page", editor == nullptr ? nlohmann::json(nullptr) : nlohmann::json(editor->page_name())},
				{"has_target", editor != nullptr && editor->has_target()},
				{"catalog_size", editor == nullptr ? std::size_t{0} : editor->catalog_size()},
				{"cards_drawn", editor == nullptr ? std::size_t{0} : editor->cards_drawn()},
				{"armed_display_id", m_dev_armed_display_id},
				{"placements", std::move(placements)},
				{"placements_file", m_dev_placements.file().string()},
				// the Pivot tab's own target, and where it came from: the last card armed or the picked object
				{"pivot", {{"display_id", pivot_display},
				           {"source", pivot_display == 0                 ? "none"
				                      : m_pivot_card_display_id != 0 ? "card"
				                                                     : "pick"},
				           {"live", std::move(pivot_now)},
				           {"edited", m_pivot_overrides.find(pivot_display) != nullptr},
				           {"unsaved", m_unsaved_pivots.contains(pivot_display)}}},
				{"pivot_override_count", m_pivot_overrides.count()},
				{"pivots_file", m_pivot_overrides.file().string()},
				{"selected", object_editor_selected()},
				{"target_display_id", has_pick ? nlohmann::json(picked->second.display_id) : nlohmann::json(nullptr)},
				{"target_gameobject_id", has_pick ? nlohmann::json(picked->second.gameobject_id) : nlohmann::json(nullptr)},
				{"target_tile", has_pick ? nlohmann::json::array({picked->second.tile_x, picked->second.tile_y})
				                         : nlohmann::json(nullptr)},
				{"footprint", std::move(footprint)},
				// HB-0806: every object's footprint is keyed by its art
				{"footprint_edited", has_pick && m_display_footprints.find(picked->second.display_id) != nullptr},
				{"display_footprint_count", m_display_footprints.count()},
				{"unsaved_ids", object_shadows::session_edited_ids()}};
		}
		// HB-0753 / HB-0754: the tile editor's mode, whether the server's table arrived, and the saved override count
		state["tile_editor"] = {{"on", m_context.game.debug_teleport_editor},
		                        {"dialog_open", m_dialogs.is_open(dialog_id::tile_editor)},
		                        {"table_received", m_teleport_table.received},
		                        {"override_count", m_tile_overrides.count()}};
		// HB-0823: the grass look menu, its presets file and the look version the bakes are on
		{
			const auto* grass_menu = m_dialogs.find_as<grass_look_dialog>(dialog_id::grass_look);
			nlohmann::json preset_names = nlohmann::json::array();
			for (const grass_look_presets::preset& entry : m_grass_look.presets())
			{
				preset_names.push_back(entry.name);
			}
			const std::optional<std::size_t> active_preset = m_grass_look.active();
			state["grass_look"] = {
				{"on", m_context.game.debug_grass_look},
				{"dialog_open", grass_menu != nullptr},
				{"page", grass_menu == nullptr ? nlohmann::json(nullptr) : nlohmann::json(grass_menu->page_name())},
				{"status", grass_menu == nullptr ? nlohmann::json(nullptr) : nlohmann::json(grass_menu->status_text())},
				{"loaded", m_grass_look.is_loaded()},
				{"file", m_grass_look.file().string()},
				{"presets", std::move(preset_names)},
				{"active", active_preset.has_value() ? nlohmann::json(*active_preset) : nlohmann::json(nullptr)},
				{"revision", m_grass_look.revision()},
				{"unsaved", m_grass_look.unsaved()},
				{"drifted", m_grass_look.drifted()},
				{"unreadable", m_grass_look.unreadable()},
				{"look_version", m_grass.look_version()},
				{"pending_bakes", m_grass.pending_bakes()},
				{"stale_chunks", m_grass.stale_chunks()}};
		}
		if (m_phase == phase::entered)
		{
			state["self_box"] = nlohmann::json::parse(agent_self_box_json());
			// the player's pools, flat so a wait_for state condition can read them (HB-0361)
			// HB-0480: the status feed, oldest first; notice_text stays the newest line, flat for wait_for (null when none)
			nlohmann::json feed = nlohmann::json::array();
			for (const status_feed::line_snapshot& line : m_status_feed.snapshot())
			{
				feed.push_back({{"kind", status_feed::kind_name(line.kind)}, {"text", line.text}, {"bold", line.bold}, {"rows", line.rows},
				                {"top", line.top}, {"alpha", line.alpha}});
			}
			state["notice_text"] = feed.empty() ? nlohmann::json(nullptr) : feed.back()["text"];
			state["status_feed"] = std::move(feed);
			state["hp"] = m_vitals.hp;
			state["hp_max"] = m_vitals.max_hp;
			state["mp"] = m_vitals.mp;
			state["mp_max"] = m_vitals.max_mp;
			state["armed_spell"] = nlohmann::json::parse(agent_armed_spell_json());
			state["path"] = nlohmann::json::parse(agent_path_json());
			// HB-0400: the live tap rings in world px and their life in [0,1]; the count flat for wait_for
			nlohmann::json rings = nlohmann::json::array();
			for (const tap_marker::ring& r : m_tap_marker.rings())
			{
				rings.push_back({{"world_x", r.at.x}, {"world_y", r.at.y}, {"progress", tap_marker::progress_of(r)}});
			}
			state["tap_ring_count"] = rings.size();
			state["tap_rings"] = std::move(rings);
			// HB-0715: the line, the bobber's click point, a castable spot in reach and the last result; the line's
			// state flat too, for wait_for
			nlohmann::json fishing = nlohmann::json::parse(agent_fishing_json());
			state["fishing_line"] = fishing["line"];
			state["fishing"] = std::move(fishing);
			// HB-0742: what the last frame's grass did; the blade count flat too, for wait_for
			const grass_field::frame_stats& grass = m_grass.stats();
			state["grass_blades"] = grass.blades;
			const renderer::grass_gpu_stats gpu = m_context.target.last_grass_gpu_stats();
			state["grass"] = {{"live", m_grass_live},
			                  {"quality", m_context.graphics.grass_quality_choice == grass_quality::high ? "high" : "standard"},
			                  {"blades", grass.blades},
			                  {"runs", grass.runs},
			                  {"chunks", grass.chunks},
			                  {"cached", grass.cached},
			                  {"pending", grass.pending},
			                  {"uploads", grass.uploads},
			                  {"prepare_ms", grass.prepare_ms},
			                  {"pressing_tiles", grass.pressing_tiles},
			                  {"press_pages", grass.press_pages},
			                  {"press_jobs", grass.press_jobs},
			                  {"record_ms", gpu.record_ms},
			                  {"upload_bytes", gpu.upload_bytes},
			                  {"resident_chunks", gpu.resident_chunks},
			                  {"pool_blades", gpu.pool_blades},
			                  {"pool_used", gpu.pool_used},
			                  {"layer", {gpu.layer_width, gpu.layer_height}},
			                  {"keep_share", m_grass.keep_share()}};
			// what presses the grass, as the next fill takes it: how many, and the strongest few (anchor in world px,
			// eased strength, press field size) - a slime field holds a hundred
			constexpr std::size_t pressers_listed = 8;
			const std::span<const grass_bake::presser> pressing = m_grass_presses.pressers();
			nlohmann::json pressers = nlohmann::json::array();
			for (const grass_bake::presser& entity : pressing.first(std::min(pressing.size(), pressers_listed)))
			{
				pressers.push_back({entity.x, entity.y, entity.strength, entity.shape->width, entity.shape->height});
			}
			state["grass"]["presser_count"] = pressing.size();
			state["grass"]["pressers"] = std::move(pressers);
			// the fading presses on their own (after the bodies, strongest first): a spring-back reads as a curve here
			constexpr std::size_t fading_listed = 16;
			const std::span<const grass_bake::presser> fading_pressers =
				pressing.subspan(std::min(pressing.size(), m_grass_presses.body_count()));
			nlohmann::json fading = nlohmann::json::array();
			for (const grass_bake::presser& entity : fading_pressers.first(std::min(fading_pressers.size(), fading_listed)))
			{
				fading.push_back({entity.x, entity.y, entity.strength});
			}
			state["grass"]["fading_count"] = fading_pressers.size();
			state["grass"]["fading"] = std::move(fading);
		}
		nlohmann::json windows = nlohmann::json::array();
		bool modal_open = false;
		for (const dialog_manager::agent_window& window : m_dialogs.agent_open_windows(m_context))
		{
			modal_open = modal_open || window.modal;
			windows.push_back({{"name", window.name},
			                   {"modal", window.modal},
			                   {"x", window.bounds.x},
			                   {"y", window.bounds.y},
			                   {"w", window.bounds.width},
			                   {"h", window.bounds.height}});
		}
		state["windows"] = std::move(windows);
		state["modal_open"] = modal_open;
		return state.dump();
	}

	screen::agent_identity in_game_screen::agent_local_identity() const
	{
		// The character we entered as, plus the object id (0 until apply_spawn).
		agent_identity identity;
		identity.character = m_character;
		identity.object_id = m_phase == phase::entered ? m_player.id() : 0;
		return identity;
	}

	void in_game_screen::agent_attached(bool attached, bool god)
	{
		// The game owns the god wish (it outlives this screen); this is the copy sync_agent_flags reads.
		m_agent_attached = attached;
		m_agent_god = attached && god;
		sync_agent_flags();
	}

	bool in_game_screen::agent_flags_in_sync(std::uint8_t wanted) const
	{
		return m_networked && m_phase == phase::entered && m_connection.is_established() && wanted == m_agent_flags_sent;
	}

	void in_game_screen::sync_agent_flags()
	{
		// Level-triggered: the flags the server should hold on THIS link vs. what we last sent on it. A new link
		// (apply_spawn) starts at none, so a world enter or reconnect re-sends; a disconnect sends 0 to clear.
		const std::uint8_t wanted = agent_flags_for(m_agent_attached, m_agent_god);
		if (!m_networked || m_phase != phase::entered || !m_connection.is_established() || wanted == m_agent_flags_sent)
		{
			return;
		}
		hb::shared::net::agent_flags flags;
		flags.flags = wanted;
		m_connection.queue(flags.serialize());
		m_agent_flags_sent = wanted;
	}

	bool in_game_screen::agent_debug_kill()
	{
		if (!m_networked || m_phase != phase::entered)
		{
			return false; // nobody to ask: a local test has no server, and a pre-entry session has no character yet
		}
		// Deliberately the whole implementation: the server's ordinary death messages drive the rest.
		const hb::shared::net::debug_kill_request request;
		m_connection.queue(request.serialize());
		hb::log::info("testing kill requested - asking the server to kill the local player");
		return true;
	}

	bool in_game_screen::agent_debug_status(std::string_view status, std::uint32_t duration_ms,
	                                        std::uint32_t target_object_id, std::string& detail)
	{
		if (!m_networked || m_phase != phase::entered)
		{
			detail = "needs an entered world with a live server connection";
			return false;
		}
		// A numeric argument is an id, anything else an internal name; either must be in the status cache, so a typo
		// is refused here and never reaches the server as a guess.
		const hb::shared::net::status_effect_cache_row* row = nullptr;
		std::uint16_t numeric_id = 0;
		const auto digits_end = status.data() + status.size();
		const auto parsed = std::from_chars(status.data(), digits_end, numeric_id);
		if (!status.empty() && parsed.ec == std::errc{} && parsed.ptr == digits_end)
		{
			row = m_context.content.status_effect_of(numeric_id);
		}
		else
		{
			row = m_context.content.status_effect_named(status);
		}
		if (row == nullptr)
		{
			detail = std::format("unknown status '{}' - not in the status cache", status);
			return false;
		}
		hb::shared::net::debug_status_request request;
		request.status_effect_id = row->id;
		request.duration_ms = duration_ms;
		request.target_object_id = target_object_id;
		m_connection.queue(request.serialize());
		detail = std::format("{} (id {})", row->internal_name, row->id);
		hb::log::info("testing status requested - '{}' id {} for {} ms on {}", row->internal_name, row->id,
		              duration_ms,
		              target_object_id == hb::shared::net::debug_status_request::target_self
		                  ? std::string("self")
		                  : std::to_string(target_object_id));
		return true;
	}

	std::vector<agent_widget> in_game_screen::agent_widgets()
	{
		// A modal window swallows every event, and the bar does nothing at all before the world is entered:
		// both are "drawn but dead", which is what enabled is for.
		const bool modal = m_dialogs.has_modal();
		const bool live = m_phase == phase::entered && !modal;

		// The HUD bar is reported before the windows, in handle_event's order; rects go through hud_scale_rect.
		const hud_transform transform = hud_bg_transform();
		std::vector<agent_widget> screen_widgets;

		add_widget_value(screen_widgets, "hud.stance", widget_kind::button, {},
		                 hud_scale_rect(transform, hud_stance_rect()),
		                 std::string(m_player.is_combat_stance() ? "combat" : "peace"),
		                 live && !m_player_dead); // a dead player cannot change stance until revive

		// The action grid, named by what each cell DOES rather than by its position, because the position is
		// the thing most likely to move. The two cells with no bound action yet keep an index-based id.
		const std::array<std::string_view, hud_grid_cols * hud_grid_rows> cell_ids{
			"hud.character", "hud.inventory", "hud.spellbook", "hud.action3", "hud.action4", "hud.settings"};
		for (int cell = 0; cell < hud_grid_cols * hud_grid_rows; ++cell)
		{
			// the icon cells carry no text of their own - the id is the handle here, which is exactly why the
			// widget record allows an empty label
			add_widget(screen_widgets, std::string(cell_ids[cell]), widget_kind::button, {},
			           hud_scale_rect(transform, hud_action_cell_rect(cell)), live);
		}

		// The status icon row through the same transform; display-only slots.
		m_status_icons.agent_widgets(screen_widgets,
		                             [this, &transform](const rect& r) { return hud_scale_rect(transform, r); });
		// The NPC bar after the HUD, as handle_event reaches it; its rects are already logical.
		m_npc_bar.agent_widgets(screen_widgets, live);
		m_chat.agent_widgets(screen_widgets); // HB-0529: the chat input and its command palette
		constexpr std::string_view screen_owner = "screen:in_game";
		set_widget_owner(screen_widgets, 0, screen_owner); // the dialog entries already name themselves

		std::vector<agent_widget> windows = m_dialogs.agent_widgets(m_context);
		std::vector<agent_widget> out;
		out.reserve(screen_widgets.size() + windows.size());
		// windows drawn over the bar are hit first, as a modal is
		const bool windows_first = modal || m_dialogs.windows_cover_bar(m_context);
		// what a click at each centre reaches first, when it is not the widget's own surface (HB-0122)
		if (windows_first)
		{
			for (agent_widget& widget : screen_widgets)
			{
				widget.covered_by = m_dialogs.agent_front_owner_at(m_context, widget.bounds.x + widget.bounds.width / 2,
				                                                   widget.bounds.y + widget.bounds.height / 2);
			}
		}
		else
		{
			for (agent_widget& widget : windows)
			{
				int hud_px = 0;
				int hud_py = 0;
				hud_local_point(widget.bounds.x + widget.bounds.width / 2, widget.bounds.y + widget.bounds.height / 2,
				                hud_px, hud_py);
				if (widget.covered_by.empty() && hud_bar_rect().contains(hud_px, hud_py))
				{
					widget.covered_by = screen_owner; // the action bar is drawn, and hit, over the windows
				}
			}
		}
		std::vector<agent_widget>& first = windows_first ? windows : screen_widgets;
		std::vector<agent_widget>& second = windows_first ? screen_widgets : windows;
		out.insert(out.end(), std::make_move_iterator(first.begin()), std::make_move_iterator(first.end()));
		out.insert(out.end(), std::make_move_iterator(second.begin()), std::make_move_iterator(second.end()));
		return out;
	}

	//-----------------------------------------------------------------------------
	// agent bridge: the world commands (HB-0103, HB-0121, HB-0127, HB-0319)
	//-----------------------------------------------------------------------------

	bool in_game_screen::agent_world(const agent_world_request& request, std::string& reply_json, std::string& error)
	{
		if (m_phase != phase::entered)
		{
			error = "this command needs the entered world";
			return false;
		}
		switch (request.command)
		{
		case agent_world_command::entities:
			reply_json = agent_entities(request);
			return true;
		case agent_world_command::tile_to_screen:
			reply_json = agent_tile_to_screen(request.tile_x, request.tile_y);
			return true;
		case agent_world_command::walk_to:
			return agent_walk_to(request.tile_x, request.tile_y, reply_json, error);
		case agent_world_command::set_time_of_day:
			reply_json = agent_set_time_of_day(request.time01);
			return true;
		case agent_world_command::inject_message:
			reply_json = agent_inject_messages(request);
			return true;
		case agent_world_command::path_bench:
			return agent_path_bench(request, reply_json, error);
		case agent_world_command::press_bench:
			return agent_press_bench(request, reply_json, error);
		case agent_world_command::fishing_auto_strike:
			return agent_fishing_auto_strike(request, reply_json, error);
		case agent_world_command::feed_push:
			if (!m_status_feed.push_markup_for_test(request.feed_kind, request.feed_text, request.feed_font))
			{
				error = "feed_push kind must be info, loot, warning, alert, progress or world; font body or title";
				return false;
			}
			reply_json = "{}";
			return true;
		case agent_world_command::light_clock:
			reply_json = agent_light_clock(request.light_clock_seconds);
			return true;
		case agent_world_command::close_window:
		{
			// the minimap is reconciled from its setting each update: a bridge-only override closes it, and the
			// saved setting is never touched
			const bool minimap_too = request.window_name == close_target::minimap || request.window_name == close_target::all;
			std::vector<std::string> closed = m_dialogs.agent_close_windows(request.window_name);
			if (minimap_too && !m_agent_minimap_closed && m_dialogs.is_open(dialog_id::minimap))
			{
				m_agent_minimap_closed = true;
				closed.emplace_back(dialog_id_name(dialog_id::minimap));
			}
			reply_json = nlohmann::json{{"closed", closed}}.dump();
			return true;
		}
		case agent_world_command::model_bench_spawn:
			return agent_bench_spawn(request.bench_count, request.bench_lineup, reply_json);
		case agent_world_command::model_bench_clear:
			agent_bench_clear();
			reply_json = "{}";
			return true;
		case agent_world_command::model_bench_status:
			reply_json = nlohmann::json{{"alive", m_bench_bodies.size()}}.dump();
			return true;
		case agent_world_command::set_staff_tags:
			m_staff_tags_hidden = !request.staff_tags_visible;
			m_chat.m_staff_tags_hidden = m_staff_tags_hidden;
			reply_json = nlohmann::json{{"visible", request.staff_tags_visible}}.dump();
			return true;
		default:
			error = "unknown world command";
			return false;
		}
	}

	in_game_screen::agent_click_point in_game_screen::agent_point_from_view(int view_x, int view_y) const
	{
		// pick_at runs logical -> world aspect -> * zoom; this runs it backwards, then on to the output pixel
		agent_click_point point;
		const int world_x = static_cast<int>(std::lround(view_x / m_camera_zoom));
		const int world_y = static_cast<int>(std::lround(view_y / m_camera_zoom));
		m_context.target.map_world_to_ui(world_x, world_y, point.logical_x, point.logical_y);
		m_context.target.logical_to_output(point.logical_x, point.logical_y, point.window_x, point.window_y);
		return point;
	}

	bool in_game_screen::agent_view_on_screen(int view_x, int view_y) const
	{
		return view_x >= 0 && view_y >= 0 && view_x < m_camera.view_width() && view_y < m_camera.view_height();
	}

	std::string_view in_game_screen::agent_entity_kind(const remote_entity& remote) const
	{
		if (!remote.is_creature)
		{
			return entity_kind::player;
		}
		// an npc is a creature with authored dialogue, hostile or not (npc_interactable adds the live verdict)
		return remote.creature_id != 0 && !m_context.content.offerings_of(remote.creature_id).empty()
		           ? entity_kind::npc
		           : entity_kind::creature;
	}

	std::string_view in_game_screen::agent_click_action(const cursor_pick& hit, int logical_x, int logical_y)
	{
		// handle_event's left-click order once the pick is ours: attack, talk, else the ground click's fall-through
		if (hit.attackable)
		{
			return "attack";
		}
		if (hit.interactable)
		{
			return "talk";
		}
		if (object_at(logical_x, logical_y, object_pick_filter::interactive) != 0)
		{
			return "use_object";
		}
		return pointer_on_self(logical_x, logical_y) ? "pickup" : "move";
	}

	in_game_screen::agent_entity_aim in_game_screen::agent_aim_at(std::uint32_t object_id, const remote_entity& remote)
	{
		agent_entity_aim aim;
		const game::entity& subject = *remote.sim;
		const std::vector<entity_hitmask::solid_point> candidates =
			m_hitmask.aim_points(subject, !remote.is_creature, std::numeric_limits<std::size_t>::max());
		if (candidates.empty())
		{
			aim.blocked_by = "no_art";
			return aim;
		}
		const world_point foot = entity_render_center(subject, 0.0, tile_pixels);
		const int foot_x = m_camera.to_screen_x(foot.x);
		const int foot_y = m_camera.to_screen_y(foot.y);
		// spread the tries from the silhouette's middle outward, so a window over the head still finds the legs
		const std::size_t tries = std::min(agent_aim_tries, candidates.size());
		for (std::size_t attempt = 0; attempt < tries; ++attempt)
		{
			const entity_hitmask::solid_point& candidate = candidates[attempt * candidates.size() / tries];
			const int view_x = foot_x + candidate.rel_x;
			const int view_y = foot_y + candidate.rel_y;
			agent_click_point point = agent_point_from_view(view_x, view_y);
			const bool first = attempt == 0;
			if (first)
			{
				aim.point = point;
			}
			std::string blocked;
			if (!agent_view_on_screen(view_x, view_y))
			{
				blocked = "off_screen";
			}
			else
			{
				// the bridge's own route for a space:"window" click: the OUTPUT pixel back through output_to_logical
				m_context.target.output_to_logical(point.window_x, point.window_y, point.logical_x, point.logical_y);
				const agent_front front = agent_front_at(point.logical_x, point.logical_y);
				if (front.kind != front_kind::world)
				{
					blocked = front.kind == front_kind::window || front.kind == front_kind::modal ? front.owner
					                                                                           : front.kind;
				}
				else
				{
					cursor_pick hit = pick_at(point.logical_x, point.logical_y);
					self_pick self = self_pick_at(point.logical_x, point.logical_y, hit);
					reveal_under_self(point.logical_x, point.logical_y, hit, self);
					if (hit.id != object_id)
					{
						blocked = hit.id == 0 ? std::string("missed") : std::format("entity:{}", hit.id);
					}
					else if (self.hides_pick)
					{
						blocked = "self";
					}
				}
			}
			if (blocked.empty())
			{
				aim.found = true;
				aim.point = point;
				aim.blocked_by.clear();
				return aim;
			}
			if (first)
			{
				aim.blocked_by = std::move(blocked);
			}
		}
		return aim;
	}

	void in_game_screen::agent_self_box(agent_click_point& top_left, agent_click_point& bottom_right) const
	{
		// pointer_on_self's box, in the view space it tests in
		const world_point foot = entity_render_center(m_player, 0.0, tile_pixels);
		const int foot_x = m_camera.to_screen_x(foot.x);
		const int foot_y = m_camera.to_screen_y(foot.y);
		top_left = agent_point_from_view(foot_x - self_pick_half_width, foot_y - self_pick_height_up);
		bottom_right = agent_point_from_view(foot_x + self_pick_half_width, foot_y + self_pick_height_down);
	}

	std::string in_game_screen::agent_self_box_json() const
	{
		agent_click_point top_left;
		agent_click_point bottom_right;
		agent_self_box(top_left, bottom_right);
		const nlohmann::json box = {
			{"logical",
			 {{"x", top_left.logical_x},
			  {"y", top_left.logical_y},
			  {"w", bottom_right.logical_x - top_left.logical_x},
			  {"h", bottom_right.logical_y - top_left.logical_y}}},
			{"window",
			 {{"x", top_left.window_x},
			  {"y", top_left.window_y},
			  {"w", bottom_right.window_x - top_left.window_x},
			  {"h", bottom_right.window_y - top_left.window_y}}},
			// a click on the foot tile is a click on yourself too, wherever the box ends
			{"foot_tile", {static_cast<int>(m_player.tile_x()), static_cast<int>(m_player.tile_y())}}};
		return box.dump();
	}

	std::string in_game_screen::agent_armed_spell_json() const
	{
		if (m_cast_spell_id.empty())
		{
			return nlohmann::json(nullptr).dump();
		}
		// the internal name from the content cache; a local-only arm (no server spell) is known by its display id
		const hb::shared::net::spell_cache_row* row =
			m_cast_spell_row_id != 0 ? m_context.content.spell_of(m_cast_spell_row_id) : nullptr;
		const nlohmann::json armed = {
			{"id", m_cast_spell_row_id},
			{"name", row != nullptr ? row->spell_name : m_cast_spell_id},
			{"display_id", m_cast_spell_id},
			{"state", m_cast_arm == spell_arm_state::released ? "released" : "armed"},
			{"aim_open", cast_aim_open()},
			{"deferred", m_cast_arm_deferred}};
		return armed.dump();
	}

	std::string in_game_screen::agent_entities(const agent_world_request& request)
	{
		const int player_x = m_player.tile_x();
		const int player_y = m_player.tile_y();
		const auto wanted = [&request](std::string_view kind)
		{
			return request.kinds.empty() || std::ranges::find(request.kinds, kind) != request.kinds.end();
		};
		const auto in_radius = [&request](int distance)
		{
			return !request.radius_tiles || distance <= *request.radius_tiles;
		};
		const auto point_json = [](const agent_click_point& point)
		{
			return nlohmann::json{{"logical", {point.logical_x, point.logical_y}},
			                      {"window", {point.window_x, point.window_y}}};
		};
		// (distance, object id) orders the rows nearest first, ties by id so a reply is stable
		std::vector<std::pair<std::pair<int, std::uint32_t>, nlohmann::json>> rows;
		for (const auto& [object_id, remote] : m_remote_entities)
		{
			if (remote.sim == nullptr)
			{
				continue;
			}
			const std::string_view kind = agent_entity_kind(remote);
			const game::entity& subject = *remote.sim;
			const int distance = game::chebyshev_distance(player_x, player_y, subject.tile_x(), subject.tile_y());
			if (!wanted(kind) || !in_radius(distance))
			{
				continue;
			}
			const world_point foot = entity_render_center(subject, 0.0, tile_pixels);
			const bool on_screen =
				agent_view_on_screen(m_camera.to_screen_x(foot.x), m_camera.to_screen_y(foot.y));
			if (request.on_screen_only && !on_screen)
			{
				continue;
			}
			nlohmann::json row;
			row["object_id"] = object_id;
			row["kind"] = kind;
			// RAW, never localized: a player's streamed name, a creature's template internal name
			std::string name = remote.display_name;
			if (remote.is_creature)
			{
				if (const hb::shared::net::creature_cache_row* tmpl = m_context.content.creature_of(remote.creature_id))
				{
					name = tmpl->internal_name;
				}
				else if (const game::entity_entry* registered = m_context.entity_registry.entry_of(subject.display_id()))
				{
					name = registered->internal_name;
				}
				row["creature_id"] = remote.creature_id;
			}
			row["name"] = std::move(name);
			row["display_id"] = subject.display_id();
			row["tile"] = {static_cast<int>(subject.tile_x()), static_cast<int>(subject.tile_y())};
			row["facing"] = subject.facing();
			row["distance"] = distance;
			// hp / max_hp: only what the server has streamed (a player's); a creature's hp is never sent
			if (remote.hp >= 0)
			{
				row["hp"] = remote.hp;
			}
			if (remote.max_hp >= 0)
			{
				row["max_hp"] = remote.max_hp;
			}
			row["alive"] = !remote.dead;
			row["dead"] = remote.dead;
			row["attackable"] = attackable_target(remote);
			row["interactable"] = npc_interactable(remote);
			if (remote.is_creature)
			{
				// The script subtitle lines (HB-0395): every set slot, with what the plate draws for it - `text` is
				// null and `drawn` false when the script_strings cache lacks the id; `colour` is the drawn colour.
				nlohmann::json subtitles = nlohmann::json::array();
				const subtitle_plate& plate = subtitle_plate_of(remote);
				for (std::size_t slot = 0; slot < remote.subtitles.size(); ++slot)
				{
					const hb::shared::net::subtitle_line& line = remote.subtitles[slot];
					if (line.subtitle_id == 0)
					{
						continue;
					}
					const auto drawn = std::ranges::find(plate.lines, static_cast<std::uint8_t>(slot),
					                                     &subtitle_plate_line::slot);
					const bool is_drawn = drawn != plate.lines.end();
					nlohmann::json entry;
					entry["slot"] = slot;
					entry["subtitle_id"] = line.subtitle_id;
					entry["has_colour"] = line.has_colour != 0;
					entry["drawn"] = is_drawn;
					entry["text"] = is_drawn ? nlohmann::json(drawn->text) : nlohmann::json(nullptr);
					const color tint = is_drawn ? drawn->tint : subtitle_tint_of(line);
					entry["colour"] = {tint.r, tint.g, tint.b};
					subtitles.push_back(std::move(entry));
				}
				row["subtitles"] = std::move(subtitles);
			}
			row["on_screen"] = on_screen;
			const agent_entity_aim aim = agent_aim_at(object_id, remote);
			row["clickable"] = aim.found;
			row["point"] = point_json(aim.point);
			if (aim.found)
			{
				row["click_action"] = agent_click_action(pick_at(aim.point.logical_x, aim.point.logical_y),
				                                         aim.point.logical_x, aim.point.logical_y);
			}
			else
			{
				row["blocked_by"] = aim.blocked_by;
			}
			rows.emplace_back(std::pair{distance, object_id}, std::move(row));
		}
		if (wanted(entity_kind::item))
		{
			for (const auto& [instance_id, item] : m_ground_items)
			{
				const int distance = game::chebyshev_distance(player_x, player_y, item.tile_x, item.tile_y);
				const int view_x = m_camera.to_screen_x(item.tile_x * tile_pixels + tile_pixels / 2.0);
				const int view_y = m_camera.to_screen_y(item.tile_y * tile_pixels + tile_pixels / 2.0);
				const bool on_screen = agent_view_on_screen(view_x, view_y);
				if (!in_radius(distance) || (request.on_screen_only && !on_screen))
				{
					continue;
				}
				nlohmann::json row;
				row["object_id"] = instance_id;
				row["kind"] = entity_kind::item;
				row["name"] = item.item_name; // the internal name, raw
				row["item_id"] = item.item_id;
				row["affix_id"] = item.affix_id; // HB-0840: 0 = none
				row["quantity"] = item.quantity;
				row["z"] = item.z;
				row["tile"] = {item.tile_x, item.tile_y};
				row["distance"] = distance;
				row["on_screen"] = on_screen;
				// an item is picked up by standing on it and clicking yourself: the point is its TILE centre
				row["clickable"] = false;
				row["point"] = point_json(agent_point_from_view(view_x, view_y));
				row["point_kind"] = "tile";
				rows.emplace_back(std::pair{distance, instance_id}, std::move(row));
			}
		}
		// HB-0718: the ambient fish in view, so a look check can aim at one; listed only when kinds names "fish"
		if (!request.kinds.empty() && wanted(entity_kind::fish))
		{
			std::uint32_t fish_index = 0;
			for (const water_fish::agent_fish& fish : m_fish.agent_visible())
			{
				const int fish_tile_x = static_cast<int>(fish.x / tile_pixels);
				const int fish_tile_y = static_cast<int>(fish.y / tile_pixels);
				const int distance = game::chebyshev_distance(player_x, player_y, fish_tile_x, fish_tile_y);
				const int view_x = m_camera.to_screen_x(fish.x);
				const int view_y = m_camera.to_screen_y(fish.y);
				const bool on_screen = agent_view_on_screen(view_x, view_y);
				++fish_index;
				if (!in_radius(distance) || (request.on_screen_only && !on_screen))
				{
					continue;
				}
				nlohmann::json row{{"fish_index", fish_index}, // its own id space: never an object_id
				                   {"kind", entity_kind::fish},
				                   {"name", "fish"},
				                   {"size", fish.size},
				                   {"glow", fish.glow},
				                   {"tile", {fish_tile_x, fish_tile_y}},
				                   {"distance", distance},
				                   {"on_screen", on_screen},
				                   {"clickable", false},
				                   {"point", point_json(agent_point_from_view(view_x, view_y))},
				                   {"point_kind", "world"}};
				rows.emplace_back(std::pair{distance, fish_index}, std::move(row));
			}
		}
		// HB-0820: the usable map objects (a plant, a station), so a test can find one without a pixel hunt; the point
		// is the centre of the art rect the picker tests, not a proven click
		nlohmann::json usable_objects = nlohmann::json::array();
		for (const auto& [object_id, object] : m_map_objects)
		{
			const hb::shared::net::gameobject_interaction_cache_row* use = object_interaction(object_id);
			const int distance = game::chebyshev_distance(player_x, player_y, object.tile_x, object.tile_y);
			// plain objects (trees, rocks) are listed only when kinds names "object"; usable ones always
			const bool list_as_row = !request.kinds.empty() && wanted(entity_kind::object);
			if ((use == nullptr && !list_as_row) || !in_radius(distance))
			{
				continue;
			}
			const object_art_ref art_ref = object_art_of(object.display_id, object.is_stump());
			const hb::shared::sprite_sheet::sprite_frame frame = art_ref.art->get_frame(art_ref.frame);
			const double art_mid_x =
				object.tile_x * tile_pixels - object_anchor_offset + frame.pivot_x + frame.width / 2.0;
			const double art_mid_y =
				object.tile_y * tile_pixels - object_anchor_offset + frame.pivot_y + frame.height / 2.0;
			const int view_x = m_camera.to_screen_x(art_mid_x);
			const int view_y = m_camera.to_screen_y(art_mid_y);
			const bool on_screen = agent_view_on_screen(view_x, view_y);
			if (request.on_screen_only && !on_screen)
			{
				continue;
			}
			if (list_as_row)
			{
				// the art-centre point is the picker's rect centre, not a proven click
				nlohmann::json row{{"object_id", object_id},
				                   {"kind", entity_kind::object},
				                   {"gameobject_id", object.gameobject_id},
				                   {"display_id", object.display_id},
				                   {"tile", {object.tile_x, object.tile_y}},
				                   {"distance", distance},
				                   {"depleted", object.depleted},
				                   {"felled", object.felled},
				                   {"usable", use != nullptr},
				                   {"on_screen", on_screen},
				                   {"clickable", false},
				                   {"point", point_json(agent_point_from_view(view_x, view_y))},
				                   {"point_kind", "art"}};
				rows.emplace_back(std::pair{distance, object_id}, std::move(row));
			}
			if (use == nullptr)
			{
				continue;
			}
			usable_objects.push_back({{"object_id", object_id},
			                          {"gameobject_id", object.gameobject_id},
			                          {"tile", {object.tile_x, object.tile_y}},
			                          {"distance", distance},
			                          {"use_range", use->use_range},
			                          {"action", use->action},
			                          {"action_kind", use->action_kind},
			                          {"on_screen", on_screen},
			                          {"point", point_json(agent_point_from_view(view_x, view_y))}});
		}
		std::ranges::sort(rows, {}, [](const auto& row) { return row.first; });
		const std::size_t total = rows.size();
		const std::size_t kept = std::min(total, request.max_count.value_or(total));
		nlohmann::json entities = nlohmann::json::array();
		for (std::size_t index = 0; index < kept; ++index)
		{
			entities.push_back(std::move(rows[index].second));
		}
		nlohmann::json reply;
		reply["player_tile"] = {player_x, player_y};
		reply["total"] = total;
		reply["count"] = kept;
		reply["truncated"] = kept < total;
		reply["entities"] = std::move(entities);
		reply["usable_objects"] = std::move(usable_objects);
		return reply.dump();
	}

	std::string in_game_screen::agent_tile_to_screen(int tile_x, int tile_y)
	{
		// the tile's centre through the camera the renderer draws with, then into the click spaces
		const int view_x = m_camera.to_screen_x(tile_x * tile_pixels + tile_pixels / 2.0);
		const int view_y = m_camera.to_screen_y(tile_y * tile_pixels + tile_pixels / 2.0);
		const agent_click_point point = agent_point_from_view(view_x, view_y);
		const bool on_screen = agent_view_on_screen(view_x, view_y);
		nlohmann::json reply;
		reply["tile"] = {tile_x, tile_y};
		reply["in_bounds"] = m_map.in_bounds(tile_x, tile_y);
		reply["on_screen"] = on_screen;
		reply["logical"] = {point.logical_x, point.logical_y};
		reply["window"] = {point.window_x, point.window_y};
		reply["player_tile"] = {static_cast<int>(m_player.tile_x()), static_cast<int>(m_player.tile_y())};
		if (on_screen)
		{
			// what a space:"window" click at that pixel reaches, by the bridge's own route
			int logical_x = 0;
			int logical_y = 0;
			m_context.target.output_to_logical(point.window_x, point.window_y, logical_x, logical_y);
			const game::tile_coord resolved = tile_at_screen(logical_x, logical_y);
			reply["resolves_to"] = {resolved.x, resolved.y};
			reply["round_trip"] = resolved.x == tile_x && resolved.y == tile_y;
			const agent_front front = agent_front_at(logical_x, logical_y);
			reply["front"] = {{"kind", front.kind}, {"owner", front.owner}};
			cursor_pick hit = pick_at(logical_x, logical_y);
			self_pick self = self_pick_at(logical_x, logical_y, hit);
			reveal_under_self(logical_x, logical_y, hit, self);
			reply["on_self"] = self.on_sprite || pointer_on_self(logical_x, logical_y);
			if (hit.identifiable && !self.hides_pick)
			{
				reply["entity_id"] = hit.id;
			}
		}
		return reply.dump();
	}

	bool in_game_screen::agent_walk_to(int tile_x, int tile_y, std::string& reply_json, std::string& error)
	{
		// the locks a ground click meets, as errors: walk_to never silently does nothing
		if (m_player_dead)
		{
			error = "walk_to refused: the player is dead";
			return false;
		}
		if (m_warp_fade != warp_fade::none)
		{
			error = "walk_to refused: a teleport is in progress";
			return false;
		}
		if (!m_map.in_bounds(tile_x, tile_y))
		{
			error = std::format("walk_to refused: ({},{}) is outside the map", tile_x, tile_y);
			return false;
		}
		if (m_shop_npc_ucid != 0 || m_npc_bar.active())
		{
			error = "walk_to refused: an open shop or conversation pins the player";
			return false;
		}
		if (is_charging_spell() || m_cast_lock_seconds > 0.0)
		{
			error = "walk_to refused: the player is casting";
			return false;
		}
		const int from_x = m_player.tile_x();
		const int from_y = m_player.tile_y();
		// a plain ground click's intent reset: no queued swing, talk or object use rides along
		m_pending_attack_id = 0;
		m_attack_target_id = 0;
		m_pending_interact_id = 0;
		set_pending_object_use(0, pending_use_walk_to);
		m_strike_object_id = 0; // HB-0645: and any resource strike
		m_mouse_held = false;
		m_agent_walk_outcome = agent_walk_outcome::none;
		m_agent_walk_source = agent_walk_source_bridge;
		issue_move_to(tile_x, tile_y);
		m_agent_walk_source = agent_walk_source_order;
		const game::tile_coord goal{tile_x, tile_y};
		nlohmann::json reply;
		reply["goal"] = {tile_x, tile_y};
		reply["from"] = {from_x, from_y};
		reply["map"] = m_map_name;
		switch (m_agent_walk_outcome)
		{
		case agent_walk_outcome::started:
			reply["status"] = "walking";
			reply["path_len"] = m_path.size();
			reply["reachable"] = !m_path.empty() && m_path.back() == goal;
			break;
		case agent_walk_outcome::here:
			reply["status"] = "arrived";
			reply["path_len"] = 0;
			reply["reachable"] = true;
			// the follower still gets its end event, as for any arrival
			m_agent_walk.active = true;
			m_agent_walk.goal = goal;
			m_agent_walk.map = m_map_name;
			agent_walk_end("arrived");
			break;
		case agent_walk_outcome::no_path:
			error = std::format("walk_to: no step leads nearer to ({},{})", tile_x, tile_y);
			return false;
		case agent_walk_outcome::none:
		default:
			error = "walk_to: the move was not taken (dead, teleporting or casting)";
			return false;
		}
		reply_json = reply.dump();
		return true;
	}

	std::string in_game_screen::agent_set_time_of_day(std::optional<double> time01)
	{
		m_agent_sky_time_override = time01;
		if (time01)
		{
			m_sky_time01 = *time01;
			m_sky_time_correction = 0.0;
			m_sky_correction_seconds = 0.0;
		}
		else
		{
			// forget the pace, so the next world_clock push SNAPS to the server instead of easing from the freeze
			m_sky_day_seconds = 0.0;
			m_sky_night_seconds = 0.0;
		}
		nlohmann::json reply;
		reply["sky_time_override"] = time01 ? nlohmann::json(*time01) : nlohmann::json(nullptr);
		reply["sky_time01"] = m_sky_time01;
		// only a cycle map's light follows the clock; indoor and night maps hold their own
		reply["map_light"] = std::string(map_environment::map_light_name(m_map_light));
		return reply.dump();
	}

	void in_game_screen::debug_sky_watch()
	{
		game_settings& game = m_context.game;
		if (!m_debug_sky_mirror)
		{
			// a new world always starts on the server's clock, whatever an earlier session left in the slider
			game.debug_sky_held = false;
		}
		else if (game.debug_sky_held != m_debug_sky_mirror->held || game.debug_sky_time != m_debug_sky_mirror->time01)
		{
			// the window wrote since the last mirror: a slider move holds the sky there, the button releases it
			static_cast<void>(agent_set_time_of_day(game.debug_sky_held ? std::optional<double>(game.debug_sky_time)
			                                                            : std::nullopt));
			// the newest writer wins: closing the Object Editor no longer gives back the sky it remembered
			m_object_editor_sky_touched = false;
		}
		// mirror the live sky back: held by ANY override (the bridge and the Object Editor too), and the time it shows
		game.debug_sky_held = m_agent_sky_time_override.has_value();
		game.debug_sky_time = static_cast<float>(m_agent_sky_time_override.value_or(m_sky_time01));
		m_debug_sky_mirror = debug_sky_mirror{game.debug_sky_time, game.debug_sky_held};
	}

	std::string in_game_screen::agent_light_clock(std::optional<double> seconds)
	{
		m_light_clock_pin = seconds;
		nlohmann::json reply;
		reply["pinned"] = seconds.has_value();
		reply["seconds"] = seconds ? nlohmann::json(*seconds) : nlohmann::json(nullptr);
		// the clock it follows when unpinned, so a caller can pin "now" and compare against it
		reply["ambient_seconds"] = m_ambient_life_seconds;
		return reply.dump();
	}

	std::string in_game_screen::agent_inject_messages(const agent_world_request& request)
	{
		// dispatched on the next pump, behind whatever the socket read in the same frame
		m_agent_injected.insert(m_agent_injected.end(), request.messages.begin(), request.messages.end());
		nlohmann::json reply;
		reply["type"] = request.message_type;
		reply["queued"] = request.messages.size();
		return reply.dump();
	}

	void in_game_screen::agent_walk_ordered()
	{
		m_agent_walk_outcome = m_path.empty() ? agent_walk_outcome::no_path : agent_walk_outcome::started;
		if (m_agent_walk.active && m_agent_walk.goal == m_move_goal && m_agent_walk.map == m_map_name)
		{
			// a re-path to the same goal is the same walk - unless no step leads on from here
			m_agent_walk.stop_hint = {};
			if (m_path.empty() && !(m_player.tile_x() == m_move_goal.x && m_player.tile_y() == m_move_goal.y))
			{
				agent_walk_end("blocked");
			}
			return;
		}
		agent_walk_end("new_order");
		m_agent_walk.active = true;
		m_agent_walk.goal = m_move_goal;
		m_agent_walk.map = m_map_name;
		m_agent_walk.stop_hint = {};
		journal_record(journal_channel::state_player, "walk_started", [&](journal_fields& fields)
		{
			fields.add("from_x", m_player.tile_x())
				.add("from_y", m_player.tile_y())
				.add("goal_x", m_move_goal.x)
				.add("goal_y", m_move_goal.y)
				.add("path_len", m_path.size())
				.add("reachable", !m_path.empty() && m_path.back() == m_path_aim)
				.add("source", m_agent_walk_source);
		});
		if (m_path.empty())
		{
			agent_walk_end("blocked");
		}
	}

	void in_game_screen::agent_walk_hint(std::string_view reason)
	{
		if (m_agent_walk.active)
		{
			m_agent_walk.stop_hint = reason;
		}
	}

	void in_game_screen::agent_walk_end(std::string_view reason)
	{
		if (!m_agent_walk.active)
		{
			return;
		}
		constexpr std::string_view arrived_reason = "arrived";
		const bool arrived = reason == arrived_reason;
		journal_record(journal_channel::state_player, arrived ? "walk_arrived" : "walk_stopped",
		               [&](journal_fields& fields)
		{
			fields.add("tile_x", m_player.tile_x())
				.add("tile_y", m_player.tile_y())
				.add("goal_x", m_agent_walk.goal.x)
				.add("goal_y", m_agent_walk.goal.y)
				.add("arrived", arrived);
			if (!arrived)
			{
				fields.add("reason", reason);
			}
		});
		m_agent_walk.active = false;
		m_agent_walk.stop_hint = {};
	}

	void in_game_screen::agent_walk_watch()
	{
		if (!m_agent_walk.active)
		{
			return;
		}
		if (m_map_name != m_agent_walk.map)
		{
			agent_walk_end("map_changed");
			return;
		}
		if (m_player_dead)
		{
			agent_walk_end("dead");
			return;
		}
		if (m_path_index < m_path.size() || m_player.is_moving())
		{
			return; // still stepping (a flinch or a wind-up pauses the path without spending it)
		}
		// a teleport goal is reached on ANY tile of its cluster: one cluster is one warp (HB-0348)
		if ((m_player.tile_x() == m_agent_walk.goal.x && m_player.tile_y() == m_agent_walk.goal.y)
		    || teleport_cluster_at(m_agent_walk.goal).contains(pack_tile(m_player.tile_x(), m_player.tile_y())))
		{
			agent_walk_end("arrived");
			return;
		}
		// a path walked to its end short of the goal found no way on; a path CLEARED was taken over by an action
		const std::string_view inferred = m_path.empty() ? std::string_view("interrupted") : std::string_view("blocked");
		agent_walk_end(m_agent_walk.stop_hint.empty() ? inferred : m_agent_walk.stop_hint);
	}

	game::path_fixture in_game_screen::agent_path_fixture()
	{
		game::path_fixture fixture;
		fixture.map_name = m_map_name;
		fixture.width = m_map.width;
		fixture.height = m_map.height;
		fixture.passable.resize(static_cast<std::size_t>(std::max(0, m_map.width)) *
		                        static_cast<std::size_t>(std::max(0, m_map.height)));
		for (int y = 0; y < m_map.height; ++y)
		{
			for (int x = 0; x < m_map.width; ++x)
			{
				fixture.passable[m_map.index(x, y)] = m_map.is_passable(x, y) ? 1 : 0;
			}
		}
		for (const std::uint32_t key : m_teleport_tiles)
		{
			fixture.teleports.push_back(game::tile_coord{static_cast<int>(key >> tile_key_y_bits),
			                                             static_cast<int>(key & tile_key_y_mask)});
		}
		for (const auto& entry : m_remote_entities)
		{
			if (entry.second.sim != nullptr && !entry.second.dead && !entry.second.client_only)
			{
				fixture.occupants.push_back(game::tile_coord{entry.second.sim->tile_x(), entry.second.sim->tile_y()});
			}
		}
		// the requests are picked on the static shape, from where the player stands
		refresh_path_regions();
		const std::unordered_set<std::uint32_t> nobody;
		const map_passability terrain(m_map, nobody);
		fixture.cases = game::make_path_bench_cases(terrain, m_path_open_regions,
		                                            game::tile_coord{m_player.tile_x(), m_player.tile_y()},
		                                            fixture.occupants, m_map.width, m_map.height);
		return fixture;
	}

	bool in_game_screen::agent_path_bench(const agent_world_request& request, std::string& reply_json,
	                                      std::string& error)
	{
		const game::path_fixture fixture = agent_path_fixture();
		if (fixture.cases.empty())
		{
			error = "the player stands on no walkable region: no requests to time";
			return false;
		}
		if (!request.fixture_path.empty() && !game::save_path_fixture(fixture, request.fixture_path))
		{
			error = "could not write the fixture to " + request.fixture_path;
			return false;
		}
		const std::vector<game::path_bench_row> rows = game::run_path_bench(fixture, request.bench_repeats);
		nlohmann::json reply;
		reply["map"] = fixture.map_name;
		reply["size"] = {fixture.width, fixture.height};
		reply["teleports"] = fixture.teleports.size();
		reply["occupants"] = fixture.occupants.size();
		reply["repeats"] = request.bench_repeats;
		reply["fixture"] = request.fixture_path.empty() ? nlohmann::json(nullptr) : nlohmann::json(request.fixture_path);
		nlohmann::json cases = nlohmann::json::array();
		for (const game::path_bench_case& entry : fixture.cases)
		{
			cases.push_back({{"label", entry.label},
			                 {"start", {entry.start.x, entry.start.y}},
			                 {"goal", {entry.goal.x, entry.goal.y}},
			                 {"goal_occupied", entry.goal_occupied}});
		}
		reply["cases"] = std::move(cases);
		nlohmann::json table = nlohmann::json::array();
		for (const game::path_bench_row& row : rows)
		{
			table.push_back({{"label", row.label},
			                 {"candidate", game::path_candidate_name(row.candidate)},
			                 {"reach_check", row.reach_check},
			                 {"verdict", game::reach_verdict_name(row.stats.verdict)},
			                 {"first_ms", row.first_ms},
			                 {"median_ms", row.median_ms},
			                 {"searches", row.stats.searches},
			                 {"nodes", row.stats.expanded_nodes},
			                 {"scanned", row.stats.scanned_tiles},
			                 {"budget_spent", row.stats.budget_spent},
			                 {"steps", row.stats.steps},
			                 {"cost", row.stats.cost},
			                 {"end", {row.end.x, row.end.y}}});
		}
		reply["rows"] = std::move(table);
		reply["mismatches"] = game::path_bench_mismatches(rows);
		reply_json = reply.dump();
		return true;
	}

	std::string in_game_screen::agent_path_json() const
	{
		nlohmann::json path;
		const int last = static_cast<int>(game::path_candidates.size()) - 1;
		const int pick = std::clamp(m_context.game.debug_pathfinder, 0, last);
		path["pathfinder"] = game::path_candidate_name(game::path_candidates[static_cast<std::size_t>(pick)]);
		path["regions_ms"] = m_path_regions_ms;             // both region maps built at map load
		path["region_update_ms"] = m_path_region_update_ms; // the last click's take-in of changed tiles
		nlohmann::json recent = nlohmann::json::array();
		for (const path_request_record& record : m_path_history)
		{
			recent.push_back({{"candidate", game::path_candidate_name(record.candidate)},
			                  {"verdict", game::reach_verdict_name(record.stats.verdict)},
			                  {"ms", record.stats.milliseconds},
			                  {"searches", record.stats.searches},
			                  {"nodes", record.stats.expanded_nodes},
			                  {"scanned", record.stats.scanned_tiles},
			                  {"budget_spent", record.stats.budget_spent},
			                  {"steps", record.stats.steps},
			                  {"cost", record.stats.cost},
			                  {"from", {record.start.x, record.start.y}},
			                  {"goal", {record.goal.x, record.goal.y}}});
		}
		path["recent"] = std::move(recent);
		return path.dump();
	}

	//-----------------------------------------------------------------------------
	// agent bridge: fishing (HB-0715)
	//-----------------------------------------------------------------------------

	namespace
	{
		[[nodiscard]] std::string_view fishing_line_name(hb::shared::net::fishing_line_state state)
		{
			switch (state)
			{
			case hb::shared::net::fishing_line_state::accepted:
				return "accepted";
			case hb::shared::net::fishing_line_state::nibble:
				return "nibble";
			case hb::shared::net::fishing_line_state::pull:
				return "pull";
			case hb::shared::net::fishing_line_state::caught:
				return "caught";
			case hb::shared::net::fishing_line_state::lost:
				return "lost";
			case hb::shared::net::fishing_line_state::cancelled:
				return "cancelled";
			default:
				return "unknown";
			}
		}

		[[nodiscard]] std::string_view fishing_reason_name(hb::shared::net::fishing_end_reason reason)
		{
			switch (reason)
			{
			case hb::shared::net::fishing_end_reason::none:
				return "none";
			case hb::shared::net::fishing_end_reason::spooked:
				return "spooked";
			case hb::shared::net::fishing_end_reason::missed:
				return "missed";
			case hb::shared::net::fishing_end_reason::bag_full:
				return "bag_full";
			case hb::shared::net::fishing_end_reason::interrupted:
				return "interrupted";
			default:
				return "unknown";
			}
		}
	}

	void in_game_screen::journal_fishing_state(const hb::shared::net::fishing_state& state)
	{
		journal_record(journal_channel::state_player, "fishing_state", [&state](journal_fields& fields)
		               {
			               fields.add("state", fishing_line_name(state.state))
				               .add("reason", fishing_reason_name(state.reason))
				               .add("seq", state.event_seq)
				               .add("x", state.x)
				               .add("y", state.y)
				               .add("window_ms", state.window_ms)
				               .add("item_id", state.item_id);
		               });
	}

	std::string in_game_screen::agent_fishing_json()
	{
		nlohmann::json fishing;
		fishing["armed"] = m_item_use_state == item_use_state::fishing;
		fishing["rod_row_id"] = m_fishing_rod_row_id;
		fishing["seq"] = m_fishing_seq;
		fishing["struck"] = m_fishing_struck;
		// the line as the bobber shows it: none, floating (a nibble included) or under (the pull window)
		fishing["line"] = !m_bobbers.own_out() ? "none" : m_bobbers.own_under() ? "under" : "floating";
		fishing["window_ms_left"] =
			static_cast<int>(std::lround(m_bobbers.own_window_left() * units::milliseconds_per_second));
		fishing["viewer_bobbers"] = m_bobbers.viewer_count();
		// other players' bobbers as drawn: under = the owner's pull (fishing_bobber_state::under)
		nlohmann::json viewers = nlohmann::json::array();
		for (const fishing_bobber::viewer_snapshot& viewer : m_bobbers.viewer_snapshots())
		{
			viewers.push_back({{"owner_id", viewer.owner_id}, {"world", {viewer.x, viewer.y}}, {"under", viewer.under}});
		}
		fishing["viewers"] = std::move(viewers);
		fishing["auto_strike"] = m_fishing_auto == fishing_auto::pull     ? "pull"
		                         : m_fishing_auto == fishing_auto::nibble ? "nibble"
		                                                                  : "off";
		fishing["auto_strike_pending"] = m_fishing_auto_left >= 0.0;
		// a world pixel's click point, the way tile_to_screen gives a tile's
		const auto click_point = [this](double world_x, double world_y)
		{
			const int view_x = m_camera.to_screen_x(world_x);
			const int view_y = m_camera.to_screen_y(world_y);
			const agent_click_point point = agent_point_from_view(view_x, view_y);
			return nlohmann::json{{"world", {world_x, world_y}},
			                      {"tile", {static_cast<int>(std::floor(world_x / tile_pixels)),
			                                static_cast<int>(std::floor(world_y / tile_pixels))}},
			                      {"logical", {point.logical_x, point.logical_y}},
			                      {"window", {point.window_x, point.window_y}},
			                      {"on_screen", agent_view_on_screen(view_x, view_y)}};
		};
		fishing["bobber"] = m_bobbers.own_out() ? click_point(m_bobbers.own_x(), m_bobbers.own_y()) : nlohmann::json(nullptr);
		// the nearest tile centre in reach that would cast, so a test need not hunt for water
		nlohmann::json target = nullptr;
		int best = std::numeric_limits<int>::max();
		const int reach = hb::shared::game::attack_reach_tiles;
		for (int dy = -reach; dy <= reach; ++dy)
		{
			for (int dx = -reach; dx <= reach; ++dx)
			{
				const int distance = dx * dx + dy * dy;
				if (distance >= best)
				{
					continue;
				}
				const double world_x = (m_player.tile_x() + dx) * tile_pixels + tile_pixels / 2.0;
				const double world_y = (m_player.tile_y() + dy) * tile_pixels + tile_pixels / 2.0;
				if (fishing_check(world_x, world_y).refusal == hb::shared::net::notice_code::none)
				{
					best = distance;
					target = click_point(world_x, world_y);
				}
			}
		}
		fishing["cast_target"] = std::move(target);
		fishing["last"] = m_fishing_has_last
		                      ? nlohmann::json{{"state", fishing_line_name(m_fishing_last.state)},
		                                       {"reason", fishing_reason_name(m_fishing_last.reason)},
		                                       {"seq", m_fishing_last.event_seq},
		                                       {"item_id", m_fishing_last.item_id}}
		                      : nlohmann::json(nullptr);
		return fishing.dump();
	}

	bool in_game_screen::agent_fishing_auto_strike(const agent_world_request& request, std::string& reply_json,
	                                               std::string& error)
	{
		m_fishing_auto_left = -1.0; // any countdown in flight is dropped
		m_fishing_auto = request.fishing_on == "pull"     ? fishing_auto::pull
		                 : request.fishing_on == "nibble" ? fishing_auto::nibble
		                                                  : fishing_auto::off;
		m_fishing_auto_delay = static_cast<double>(request.fishing_delay_ms) / units::milliseconds_per_second;
		if (m_fishing_auto != fishing_auto::off && m_item_use_state != item_use_state::fishing)
		{
			error = "no rod is armed: use the rod first";
			m_fishing_auto = fishing_auto::off;
			return false;
		}
		reply_json = nlohmann::json{{"on", request.fishing_on}, {"delay_ms", request.fishing_delay_ms}}.dump();
		return true;
	}

	namespace
	{
		// a field cell counts as differing past these
		constexpr double press_strength_tolerance = 1e-4;
		constexpr double press_push_tolerance = 1e-3;
		// a hair past the dying one-shot's length, so its last frame has fully elapsed
		constexpr double press_finish_margin_seconds = 0.001;
		constexpr double microseconds_per_second = 1000000.0;

		// the median microseconds of `repeats` runs of `build`
		template <typename Build>
		[[nodiscard]] double median_build_us(int repeats, Build&& build)
		{
			std::vector<double> runs;
			runs.reserve(static_cast<std::size_t>(repeats));
			for (int run = 0; run < repeats; ++run)
			{
				const auto started = std::chrono::steady_clock::now();
				const grass_bake::press_shape shape = build();
				const std::chrono::duration<double> spent = std::chrono::steady_clock::now() - started;
				static_cast<void>(shape);
				runs.push_back(spent.count() * microseconds_per_second);
			}
			std::ranges::sort(runs);
			return runs[runs.size() / 2];
		}
	}

	bool in_game_screen::agent_press_bench(const agent_world_request& request, std::string& reply_json,
	                                       std::string& error)
	{
		if (!request.press_live_path.empty())
		{
			m_press_legacy = request.press_live_path == press_live_path::old_path;
			m_grass_presses.use_reference_shapes(m_press_legacy);
			reply_json = nlohmann::json{{"live_path", request.press_live_path}}.dump();
			return true;
		}
		const game::entity_registry& registry = m_context.entity_registry;
		if (!request.press_display_id.has_value())
		{
			nlohmann::json creatures = nlohmann::json::array();
			for (const game::entity_entry& entry : registry.entries())
			{
				if (!entry.internal_name.empty())
				{
					creatures.push_back({{"display_id", entry.display_id}, {"name", entry.internal_name}});
				}
			}
			reply_json = nlohmann::json{{"creatures", std::move(creatures)}}.dump();
			return true;
		}
		const auto display_id = static_cast<std::uint16_t>(*request.press_display_id);
		const game::entity_entry* entry = registry.entry_of(display_id);
		if (entry == nullptr)
		{
			error = std::format("no registered creature has display_id {}", display_id);
			return false;
		}
		std::unique_ptr<game::entity> body = game::make_entity(registry, display_id);
		m_context.creatures.configure_entity(*body);
		constexpr auto dying = static_cast<std::uint8_t>(game::creature_action::dying);
		nlohmann::json rows = nlohmann::json::array();
		std::size_t death_frames = 0;
		for (std::uint8_t direction = 0; direction < game::direction_count; ++direction)
		{
			body->set_direction(direction);
			nlohmann::json row{{"direction", direction}};
			if (!body->start_action(dying))
			{
				row["skipped"] = "no dying action";
				rows.push_back(std::move(row));
				continue;
			}
			body->advance(body->action_duration(dying) + press_finish_margin_seconds);
			death_frames = body->animation_step() + 1;
			// contact_us times the contact shape's build only the first time this pose is asked for: the shadow caster
			// caches it, so a pose the world (or an earlier bench) already met reports the cache lookup
			const auto contact_started = std::chrono::steady_clock::now();
			const shadow_caster::contact_shape* contact = m_context.creatures.ground_contact(*body, true);
			const std::chrono::duration<double> contact_spent = std::chrono::steady_clock::now() - contact_started;
			if (contact == nullptr)
			{
				row["skipped"] = "no contact shape";
				rows.push_back(std::move(row));
				continue;
			}
			const auto build_new = [contact]()
			{
				return grass_bake::press_shape_of(contact->mask, contact->left, contact->top, contact->width,
				                                  contact->height, contact->centre_x);
			};
			std::size_t edges = 0;
			const auto build_old = [contact, &edges]()
			{
				return grass_bake::press_shape_of_reference(contact->mask, contact->left, contact->top, contact->width,
				                                            contact->height, contact->centre_x, &edges);
			};
			const double new_us = median_build_us(request.press_repeats, build_new);
			const double old_us = median_build_us(request.press_repeats, build_old);
			const grass_bake::press_shape made = build_new();
			const grass_bake::press_shape reference = build_old();
			const bool same_size = made.left == reference.left && made.top == reference.top &&
			                       made.width == reference.width && made.height == reference.height;
			double strength_diff = 0.0;
			double push_diff = 0.0;
			std::size_t differing = 0;
			if (same_size)
			{
				for (std::size_t at = 0; at < made.strength.size(); ++at)
				{
					const double strength_gap = std::abs(static_cast<double>(made.strength[at]) - reference.strength[at]);
					const double push_gap = std::abs(static_cast<double>(made.push[at]) - reference.push[at]);
					strength_diff = std::max(strength_diff, strength_gap);
					push_diff = std::max(push_diff, push_gap);
					if (strength_gap > press_strength_tolerance || push_gap > press_push_tolerance)
					{
						++differing;
					}
				}
			}
			row["mask"] = {contact->width, contact->height};
			row["cells"] = made.strength.size();
			row["edges"] = edges;
			row["contact_us"] = contact_spent.count() * microseconds_per_second;
			row["new_us"] = new_us;
			row["old_us"] = old_us;
			row["same_size"] = same_size;
			row["max_strength_diff"] = strength_diff;
			row["max_push_diff"] = push_diff;
			row["cells_differing"] = differing;
			rows.push_back(std::move(row));
		}
		reply_json = nlohmann::json{{"display_id", display_id},
		                            {"name", entry->internal_name},
		                            {"death_frames", death_frames},
		                            {"repeats", request.press_repeats},
		                            {"rows", std::move(rows)}}
		                 .dump();
		return true;
	}

	bool in_game_screen::agent_bench_spawn(int count, bool lineup, std::string& reply_json)
	{
		agent_bench_clear();
		const int wanted = std::clamp(count, 0, max_bench_bodies);
		// every colour the cache offers, stepped through so neighbours differ (none yet: the lowest-id fallback)
		const std::vector<std::uint16_t> skins = appearance::ids_of(game::appearance_usage::skin);
		const std::vector<std::uint16_t> underwear = appearance::ids_of(game::appearance_usage::underwear);
		const std::vector<std::uint16_t> hair = appearance::ids_of(game::appearance_usage::hair);
		const auto pick = [](const std::vector<std::uint16_t>& ids, std::size_t index) -> std::uint8_t
		{
			constexpr std::uint8_t first_colour_id = 1; // 0 is never a colour (appearance::is_valid)
			return ids.empty() ? first_colour_id : static_cast<std::uint8_t>(ids[index % ids.size()]);
		};
		// a checkerboard spiral out from the player: every body on its own tile, its odd neighbour free for a step
		constexpr int checker = 2;
		constexpr int facing_stride = 3; // co-prime with the eight facings, so neighbours face apart
		// a lineup's first block faces the viewer
		constexpr std::size_t lineup_south = static_cast<std::size_t>(game::direction::south);
		const std::int16_t centre_x = m_player.tile_x();
		const std::int16_t centre_y = m_player.tile_y();
		for (int ring = 1; static_cast<int>(m_bench_bodies.size()) < wanted && ring <= max_bench_bodies; ++ring)
		{
			for (int dy = -ring; dy <= ring && static_cast<int>(m_bench_bodies.size()) < wanted; ++dy)
			{
				for (int dx = -ring; dx <= ring && static_cast<int>(m_bench_bodies.size()) < wanted; ++dx)
				{
					const int tile_x = centre_x + dx;
					const int tile_y = centre_y + dy;
					// a ring tile, on the board's colour, that is on the map, passable and no real body's
					if (std::max(std::abs(dx), std::abs(dy)) != ring || (dx + dy) % checker != 0 ||
					    !bench_tile_free(tile_x, tile_y))
					{
						continue;
					}
					const std::size_t index = m_bench_bodies.size();
					bench_body body{};
					body.id = bench_body_id_base + static_cast<std::uint32_t>(index);
					body.home_x = static_cast<std::int16_t>(tile_x);
					body.home_y = static_cast<std::int16_t>(tile_y);
					body.role = lineup ? bench_role::stand_peace
					                   : static_cast<bench_role>(index % static_cast<std::size_t>(bench_role::count));
					// a walker or runner needs its east tile too; without it the body stands
					const bool mover = body.role == bench_role::walk || body.role == bench_role::run;
					if (mover && !bench_tile_free(tile_x + 1, tile_y))
					{
						body.role = bench_role::stand_peace;
					}
					auto player = std::make_unique<game::player>();
					game::appearance& look = player->look();
					look.sex = static_cast<std::uint8_t>(index % game::appearance_sex_count);
					look.skin = pick(skins, index);
					look.underwear_color = pick(underwear, index / game::appearance_sex_count);
					look.hair_color = pick(hair, index / checker);
					const std::size_t hair_styles = std::max<std::size_t>(1, game::animations().hair_style_count);
					const std::size_t style_step = lineup ? index / game::appearance_sex_count : index;
					look.hair_style = static_cast<std::uint8_t>(style_step % hair_styles);
					player->set_attack_swing_seconds(m_attack_swing_seconds);
					player->set_id(body.id);
					player->set_tile(body.home_x, body.home_y);
					const std::size_t lineup_block = index / (hair_styles * game::appearance_sex_count);
					const std::size_t facing = lineup ? lineup_south + lineup_block * facing_stride : index * facing_stride;
					player->set_direction(static_cast<std::uint8_t>(facing % game::direction_count));
					player->start_action(body.role == bench_role::stand_combat ? game::entity_action::stand_combat
					                                                           : game::entity_action::stand_peace);
					remote_entity& remote = m_remote_entities[body.id];
					remote = remote_entity{};
					remote.client_only = true;
					remote.sim = std::move(player);
					m_bench_bodies.push_back(body);
				}
			}
		}
		reply_json = nlohmann::json{{"spawned", m_bench_bodies.size()}, {"first_id", bench_body_id_base}}.dump();
		return true;
	}

	bool in_game_screen::bench_tile_free(int tile_x, int tile_y) const
	{
		return m_map.in_bounds(tile_x, tile_y) && m_map.is_passable(tile_x, tile_y) &&
		       !tile_entity_occupied(tile_x, tile_y);
	}

	void in_game_screen::agent_bench_clear()
	{
		for (const bench_body& body : m_bench_bodies)
		{
			m_remote_entities.erase(body.id);
		}
		m_bench_bodies.clear();
	}

	void in_game_screen::drive_bench_bodies()
	{
		for (bench_body& body : m_bench_bodies)
		{
			const auto found = m_remote_entities.find(body.id);
			if (found == m_remote_entities.end() || found->second.sim == nullptr)
			{
				continue;
			}
			game::entity& sim = *found->second.sim;
			switch (body.role)
			{
			case bench_role::walk:
			case bench_role::run:
				// back and forth between home and the tile east of it, a new step the moment the last one lands
				if (!sim.is_sliding())
				{
					body.away = !body.away;
					const std::int16_t to_x = body.away ? static_cast<std::int16_t>(body.home_x + 1) : body.home_x;
					sim.slide_to(to_x, body.home_y, body.away ? game::direction::east : game::direction::west,
					             body.role == bench_role::run);
				}
				break;
			case bench_role::attack:
			case bench_role::cast:
			{
				const auto wanted = static_cast<std::uint8_t>(body.role == bench_role::attack
				                                                  ? game::entity_action::attack_combat
				                                                  : game::entity_action::spell_charge);
				if (sim.action() != wanted || sim.action_finished())
				{
					static_cast<void>(sim.start_action(wanted));
				}
				break;
			}
			case bench_role::stand_peace:
			case bench_role::stand_combat:
			case bench_role::count:
			default:
				break; // a stance holds by itself
			}
		}
	}
#endif
} // namespace hb::client
