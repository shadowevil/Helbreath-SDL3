#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "angles.h"
#include "asset_archives.h" // the trees group is decoded once for its masks and sprites
#include "ui_slots.h"
#include "character_select_screen.h"
#include "item_text.h" // display_name: the feed names items as the tooltip does
#include "content_box.h" // draw_eight_slice_scaled - the info panel's trim
#include "tooltip_style.h" // scope - the HUD tooltips draw at the UI scale (HB-0872)
#include "content_cache.h"
#include "dialogs.h"
#include "entity_renderer.h"
#include "fireflies.h"
#include "item_art.h" // color_of_copy - the worn summary's tints (HB-0475), a fed item name's ink (HB-0840)
#include "frame_timing.h" // gated internally by DEF_CLAUDE_TESTING
#include "font_cache.h" // the glyph-atlas size cache: post-scaled text takes its atlas from here
#include "game_settings.h"
#include "lang.h"
#include "main_menu_screen.h"
#include "object_art.h"
#include "portrait.h"
#include "renderer.h"
#include "screen_manager.h"
#include "sound_manager.h" // the positional-audio listener rides the camera center
#include "sprite.h"
#include "tile_sheet_set.h"
#include "ui_colors.h"  // element_color - the palette a spell's damage number is tinted from
#include "ui_effects.h" // make_glow (the shared radial falloff every soft light draws with)
#include "ui_math.h"    // with_alpha_value (the Character button pulse)
#include "world_assets.h"

#include "shared/game/affix.h" // no_affix: a ground copy's colour arrives resolved
#include "shared/game/creature.h"
#include "shared/game/day_cycle.h" // the day-night clock contract the server paces its pushes against
#include "shared/game/dialogue.h"
#include "shared/game/entity_action.h" // post_action_move_hold_seconds, shared with the server
#include "shared/game/relationship.h"
#include "shared/game/tile_geometry.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <map>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

// The in-game screen's core: construction, world entry, warps, map load, death marks, the world clock, update and render.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;
	namespace units = hb::shared::units;

	constexpr double in_game_screen::clock_shortest_delta(double from, double to)
	{
		double delta = to - from;
		if (delta > clock_half_cycle)
		{
			delta -= clock_full_cycle;
		}
		else if (delta < -clock_half_cycle)
		{
			delta += clock_full_cycle;
		}
		return delta;
	}

	constexpr double in_game_screen::clock_wrapped(double time01)
	{
		if (time01 >= clock_full_cycle)
		{
			return time01 - clock_full_cycle;
		}
		if (time01 < 0.0)
		{
			return time01 + clock_full_cycle;
		}
		return time01;
	}

	in_game_screen::in_game_screen(screen_context& context, std::string world_host,
	                               std::uint16_t world_port, std::string ticket, std::string character)
		: screen(context), m_character(std::move(character)),
		  m_camera(native_width, native_height, character_anchor_x, character_anchor_y, tile_pixels),
		  m_portrait(context.world.portrait), m_status_overlays(context.world.statuses),
		  m_soft_glow(context.world.lights.soft_glow), m_channel_glow(context.world.lights.channel_glow),
		  m_cone_glows(context.world.lights.cone_glows), m_beam_ladder(context.world.lights.beam_ladder),
		  m_hitmask(context.world.hitmask), m_effects(context.effects)
	{
		m_context.audio.play_ambiance_bed(""); // entering the world ends the shared menu ambiance bed
		m_camera.follow(m_player); // the view tracks the local player by default
		reset_session_view_state(); // a clean dev view-state + run latch for this enter
		apply_camera_zoom(default_camera_zoom); // seat the hard-coded zoom (view size + radii); not a user setting
		register_dialogs();        // before any open() (load_world_map opens the minimap, capture hooks open more)
		m_teleport_smoke.load(m_context.archives); // the pads' mote tuning (HB-0348); defaults when the entry is absent
		m_destination_aim.load(m_context.archives); // the aim patch's own smoke, from the same file (HB-0411)
		m_critical_static.load(m_context.archives); // the critical strike's static (HB-0365); defaults the same way
		m_dialogs.open(dialog_id::entering); // the "entering the world" popup, shown until we spawn (or entry fails)
		m_networked = true;        // connected play: predicted steps are validated by the world server
		// Conversation bar buttons go to the wire senders; shop and spell-shop offerings open their window.
		m_npc_bar.m_on_offering = [this](std::uint32_t ucid, std::uint32_t id)
		{
			const game::offering_kind kind = offering_kind_of(ucid, id);
			if (kind == game::offering_kind::shop)
			{
				send_shop_open_request(ucid, id);
				return;
			}
			if (kind == game::offering_kind::spell_shop)
			{
				send_spell_shop_open_request(ucid, id);
				return;
			}
			if (kind == game::offering_kind::warehouse)
			{
				send_warehouse_open_request(ucid, id); // HB-0896: the window opens on the server's warehouse_open
				return;
			}
			if (kind == game::offering_kind::citizenship)
			{
				ask_citizenship(ucid, id);
				return;
			}
			if (kind == game::offering_kind::engagement)
			{
				ask_engagement(ucid, id);
				return;
			}
			if (kind == game::offering_kind::path_choice)
			{
				open_path_choice(ucid); // HB-0629: the window opens from the cache; the server sends nothing
				return;
			}
			if (kind == game::offering_kind::profession_trainer)
			{
				ask_profession_learn(ucid, id); // HB-0645: a confirm naming the cost, then profession_learn_request
				return;
			}
			send_npc_offering_request(ucid, id);
		};
		// HB-0515: the citizenship offering shows only to a Traveler at the level cap (the server re-checks)
		m_npc_bar.m_offering_shown = [this](const hb::shared::net::npc_offering_row& offering)
		{
			const auto kind = static_cast<game::offering_kind>(offering.kind);
			if (kind == game::offering_kind::profession_trainer)
			{
				// HB-0645: a trainer offers only a profession the character has not learned (the server re-checks)
				return !profession_learned(static_cast<std::uint16_t>(offering.ref_id));
			}
			if (kind == game::offering_kind::path_choice)
			{
				return optional_interest_waiting(kind); // HB-0629: a character who chose a path is not offered one again
			}
			if (kind == game::offering_kind::engagement)
			{
				// HB-0519: the civilian / combatant switch is a citizen's (the server re-checks the town)
				return m_context.wearer_faction != static_cast<int>(game::faction::traveler);
			}
			if (kind != game::offering_kind::citizenship)
			{
				return true;
			}
			return m_context.wearer_faction == static_cast<int>(game::faction::traveler) &&
			       m_vitals.level >= game::traveler_level_cap;
		};
		m_npc_bar.m_is_combatant = [this]() { return m_player.get_engagement() == game::engagement::combatant; };
		m_npc_bar.m_on_choice = [this](std::uint32_t ucid, std::uint32_t id)
		{ send_npc_choice_request(ucid, id); };
		m_npc_bar.m_on_leave = [this](std::uint32_t ucid) { send_npc_leave_request(ucid); };
		// HB-0618: a modal opening takes the pointer from the layers outside the manager too
		m_dialogs.set_on_modal_opened([this]()
		                              {
			                              cancel_layer_presses();
			                              release_all_keys(); // HB-0633: a modal takes the keyboard; nothing stays held
		                              });
		// the chat input line goes straight to the wire; nothing is echoed locally, so a sent line only
		// appears once the server broadcasts it back (.claude/design/plans/completed/chat_system.md)
		m_chat.m_on_send = [this](hb::shared::net::chat_channel channel, const std::string& text)
		{ send_chat_request(channel, text); };
		// HB-0562: whispers (the whisper channel and the Messages pane) and the Messages pane's presence ask; the line
		// renders when the server's echo arrives, never locally
		m_chat.m_on_whisper = [this](const std::string& target, const std::string& text)
		{
			if (!m_networked)
			{
				return; // whispers are server-routed; a local test has nobody to deliver to
			}
			hb::shared::net::whisper_send_request request;
			request.target_name = target;
			request.text = text;
			m_connection.queue(request.serialize());
		};
		m_chat.m_on_presence_query = [this](const std::vector<std::string>& names)
		{
			if (!m_networked)
			{
				return;
			}
			hb::shared::net::whisper_presence_query query;
			query.names = names;
			m_connection.queue(query.serialize());
		};
		// HB-0478: "/" lines resolve against the cached command list and go out as commands, never as chat
		m_chat.m_commands = [this]() { return &m_context.content.chat_commands(); };
		m_chat.m_resolve_text = [this](const std::string& key)
		{ return m_context.content.localization().resolve(key, key); };
		m_chat.m_resolve_argument = [this](hb::shared::game::loc_reference::argument_kind kind, const std::string& value)
		{ return item_text::typed_argument_name(m_context.content, kind, value); };
		// HB-0570: the palette's item / creature value lists, localized name shown, internal name inserted;
		// HB-0593: a held_item_ref lists what the named player holds, asked of the server
		m_chat.m_value_candidates = [this](hb::shared::game::chat_value_kind kind, std::uint16_t command_id,
		                                   std::span<const std::string> earlier_args)
		{
			using hb::shared::game::chat_value_kind;
			if (kind == chat_value_kind::held_item_ref)
			{
				return held_item_candidates(command_id, earlier_args);
			}
			if (kind == chat_value_kind::affix_ref)
			{
				return affix_ref_candidates(); // HB-0840
			}
			if (kind == chat_value_kind::player_name)
			{
				return player_name_candidates(); // HB-0735
			}
			return kind == chat_value_kind::item_ref ? item_ref_candidates() : creature_ref_candidates();
		};
		m_chat.m_on_command_closed = [this]() { m_held_items_cache.clear(); };
		m_chat.m_on_command = [this](std::uint16_t command_id, std::uint16_t request_id,
		                             const std::vector<std::string>& args)
		{ return send_chat_command_request(command_id, request_id, args); };
		// HB-0480: a command's ok reply is a status line; its errors stay in the chat log
		m_chat.m_on_status = [this](std::string text) { m_status_feed.push_plain(status_kind::info, std::move(text)); };
		wire_social(); // HB-0563: the Social tab's requests out
		wire_chat_links(); // HB-0844: the link lookup out, Shift+click insert
		wire_mail();   // HB-0605: the mailbox's requests out
#ifdef DEF_CLAUDE_TESTING
		chat_command_input::self_test();
		if (rich_text::self_test()) // HB-0481: the markup rules and the argument-injection guard
		{
			hb::log::debug("self-test ok: rich_text");
		}
		static_cast<void>(game::path_planner_self_test()); // HB-0765: each check logs its own ok / FAIL line
		// HB-0796: the cache ledger check, once per process, in its own folder beside the real cache
		static_cast<void>(content_cache::self_test(m_context.content.directory()));
		static_cast<void>(item_text::affix_self_test()); // HB-0840: each check logs its own ok / FAIL line
#endif
		// say never enters the log - it goes over the speaker's head instead, anchored to their entity
		m_chat.m_on_say = [this](const hb::shared::net::chat_message& line) { m_say.speak(line); };
		m_chat.m_gm_tag = &m_gm_tag; // HB-0479: the tag before a GM-mode speaker's line
		m_chat.m_bot_tag = &m_bot_tag; // HB-0723: and before a bot's
		// The dead speak on neither channel; a predicate, since death and revive are set in many places.
		m_chat.m_viewer_dead = [this]() { return m_player_dead; };
		m_world_host = std::move(world_host);
		m_world_port = world_port;
		m_ticket = std::move(ticket);
		if (!begin_world_entry())
		{
			mark_enter_failed("world.enter_failed_connect");
		}
	}

	bool in_game_screen::begin_world_entry()
	{
		if (!m_connection.begin(m_world_host, m_world_port))
		{
			return false;
		}
#ifdef DEF_CLAUDE_TESTING
		m_agent_flags_sent = 0; // HB-0723: a fresh link starts with no flags; sync_agent_flags re-sends once entered
#endif
		// Ask for the ledger first (HB-0796); the world-entry claim follows it from on_cache_ledger, behind the sync
		// for anything missing, so the item and creature caches still land before world_enter_response.
		hb::shared::net::cache_ledger_request ledger_request;
		ledger_request.locale = std::string(hb::shared::net::cache_default_locale);
		m_connection.queue(ledger_request.serialize());
		m_entry_claim_sent = false;
		m_ledger_requested_at = std::chrono::steady_clock::now();
		return true;
	}

	void in_game_screen::on_cache_ledger(const std::optional<hb::shared::net::cache_ledger>& ledger)
	{
		if (m_phase != phase::connecting || m_entry_claim_sent)
		{
			if (!m_late_ledger_logged)
			{
				hb::log::warning("cache ledger ignored: world entry is already past the cache phase");
				m_late_ledger_logged = true;
			}
			return;
		}
		// an unreadable ledger skips the sync but still claims entry, so the server's own refusal explains a mismatch
		if (ledger.has_value())
		{
			if (const auto wanted = m_context.content.reconcile(*ledger, content_cache::ledger_phase::world))
			{
				m_connection.queue(wanted->serialize());
			}
		}
		else
		{
			hb::log::warning("cache ledger unreadable: entering the world without a cache sync");
		}
		m_entry_claim_sent = true;
		// then the world-entry claim
		hb::shared::net::world_enter_request request;
		request.character = m_character;
		request.ticket = m_ticket;
		request.build = hb::shared::net::make_build_token(hb::shared::net::world_enter_request::id,
		                                                  m_context.session.build_window_offset);
		m_connection.queue(request.serialize());
	}

	in_game_screen::~in_game_screen()
	{
		// the hook captures this; windows closing below must never call back into a half-destroyed screen
		m_dialogs.set_on_modal_opened(nullptr);
		m_dialogs.set_placement_sink(nullptr); // closing the windows below is not the player closing them: the layout stays
		// a burning ground field's crackle is a LOOP the mixer holds by handle, and the spell layer is what
		// stops it - so clear that first, or the fire would play on under the menu
		m_spells.clear();
		// leaving the world: positional sounds lose their reference point, so they play flat again
		// (menus never trigger world audio; the next in-world screen re-seats the listener)
		m_context.audio.clear_listener();
		// fade the time-of-day ambiance bed out so it does not linger under the menu ambiance
		m_ambient.stop(m_context.audio);
		// HB-0783: the map's looping theme was started at map load and nothing ever stopped it; no menu screen plays music
		m_context.audio.stop_music();
		// HB-0612: the chat dialog's input is attached to m_chat, which dies before m_dialogs; close the dialog while
		// both are alive so its detach never reaches a destroyed overlay
		m_dialogs.close_by_id(dialog_id::chat);
	}

	void in_game_screen::apply_camera_zoom(float zoom)
	{
		// The world view is the 640x480 view scaled by the zoom: 4:3, native tiles, the UI never zooms.
		m_camera_zoom = zoom;
		const int view_w = static_cast<int>(std::lround(native_width * zoom));
		const int view_h = static_cast<int>(std::lround(native_height * zoom));
		const int anchor_x = static_cast<int>(std::lround(character_anchor_x * zoom));
		const int anchor_y = static_cast<int>(std::lround(character_anchor_y * zoom));
		m_camera.set_viewport(view_w, view_h, anchor_x, anchor_y);
		m_render_radius_tiles = static_cast<int>(std::ceil(base_render_radius_tiles * zoom));
	}

	void in_game_screen::reset_session_view_state()
	{
		// Session-only settings reset per enter; the perf overlay deliberately persists within a session.
		game_settings& g = m_context.game;
		g.debug_grid = false;
		g.debug_path = false;
		g.debug_tints = false;
		g.debug_overview = false;
		g.debug_free_cam = false;
		g.debug_teleport_editor = false;
		g.debug_camera_zoom = default_camera_zoom;
		g.debug_minimap_zoom = default_minimap_zoom;
		m_chat.links().clear(); // HB-0844: no answer or pending ask outlives a session
	}

	void in_game_screen::mark_enter_failed(std::string_view reason_id)
	{
		m_phase = phase::failed;
		// Swap the entering popup to the failure notice; its button and Escape return to character select.
		if (auto* entering = m_dialogs.find_as<entering_dialog>(dialog_id::entering))
		{
			entering->show_failure(std::string(lang::get(reason_id)));
		}
	}

	std::string_view in_game_screen::enter_refusal_reason_id(hb::shared::net::world_enter_result result)
	{
		using hb::shared::net::world_enter_result;
		switch (result)
		{
		case world_enter_result::bad_ticket:
			return "world.enter_failed_ticket";
		case world_enter_result::build_mismatch:
		case world_enter_result::clock_skew:
			return "login.error_build_mismatch";
		case world_enter_result::server_error:
			return "world.enter_failed_server";
		case world_enter_result::ok:
		default:
			return "world.enter_failed";
		}
	}

	void in_game_screen::mark_connection_lost()
	{
		m_dye_tool_row_id = 0; // HB-0597: the pick dies with the link; the lost-connection notice says enough
		m_bobbers.clear();   // HB-0715: and the line; cleared first, so disarming sends no cancel down a dead link
		end_fishing(false);
		m_fishing_interrupt_hold = 0.0; // a held notice dies with the link too
		reset_herb_gather();            // HB-0815: and a pick in hand
		stop_object_loops();            // update() stops here, so the held loops would play on
		hold_cooking_loop(false);
		m_phase = phase::disconnected;
		// update() stops here, so a teleport fade would stay black over the notice: show the last view instead
		m_warp_fade = warp_fade::none;
		m_dialogs.open(dialog_id::connection_lost);
		hb::log::warning("world connection dropped after entry (map '{}')", m_map_name);
	}

	std::string in_game_screen::localized_map_name() const
	{
		return m_context.content.localization().resolve(hb::shared::game::localization::ns_map, m_map_name,
		                                                hb::shared::game::localization::field_name, m_map_name);
	}

	void in_game_screen::apply_spawn(const hb::shared::net::world_enter_response& spawn)
	{
		m_player.look() = spawn.look;
		// publish the player's sex so the shared item tooltip can flag un-wearable (sex-locked) garments in red
		m_context.wearer_sex = m_player.look().sex;
		m_player.set_id(spawn.object_id);
		m_player.set_direction(spawn.direction);
		load_spell_slots(spawn.character_id, spawn.name); // HB-0633: this character's saved spell slots (0 = none kept)
		apply_profile_layout();                           // HB-0787: and where it left its windows
		m_archetype_id = spawn.archetype_id;  // HB-0629: the path chosen at the path NPC (0 = none yet)
		m_player.set_tile(static_cast<std::int16_t>(spawn.x), static_cast<std::int16_t>(spawn.y));
		m_player.start_action(game::entity_action::stand_peace);
		m_vitals = {spawn.hp,          spawn.max_hp,           spawn.mp,
		            spawn.max_mp,      spawn.sp,               spawn.max_sp,
		            spawn.hunger,      spawn.max_hunger,       spawn.experience,
		            spawn.experience_next, static_cast<int>(spawn.level)};
		// the seven primary attributes and the unspent point pool; the limits arrive next, in world_rules
		for (std::size_t i = 0; i < m_stats.attributes.size(); ++i)
		{
			m_stats.attributes[i] = static_cast<int>(spawn.stats[i]);
		}
		// the spell book's tooltips quote ranges computed from these stats (build_spell_book_rows), so a book built
		// before they arrived re-binds against the real ones
		m_spell_book_dirty = true;
		m_stats.unspent_points = static_cast<int>(spawn.unspent_stat_points);
		// Warm the wind-up clip so its first cast does not pay the decode.
		m_context.audio.preload(
			sound_bindings::character(sound_bindings::character_sound::cast, m_player.look().sex));
		// ...and the damage-number atlases, so the first number of a fight does not bake mid-frame (HB-0398)
		prewarm_damage_number_fonts();
		// our own identity, so relationship() against other entities (cursor + nameplate) reads correctly
		m_player.set_faction(static_cast<game::faction>(spawn.faction));
		m_context.wearer_faction = static_cast<int>(spawn.faction);
		m_player.set_engagement(static_cast<game::engagement>(spawn.engagement));
		m_player.set_criminal_count(spawn.criminal_count);
		// the chat log needs the same identity: the id/name decide which lines are OURS, and the side
		// decides whether a faction line carries the traveler's "[Aresden]" / "[Elvine]" tag at all
		m_chat.set_viewer(m_player.id(), m_character, m_player.get_faction());
		m_map_damage_allowed = spawn.damage_allowed != 0;
		m_critical_strike_count = static_cast<int>(spawn.critical_strikes);
#ifdef DEF_CLAUDE_TESTING
		const std::string previous_map = m_map_name;
#endif
		m_map_name = spawn.map_name;
		m_map_layout_name = spawn.layout_name;
		m_map_id = spawn.map_id;
		apply_pending_weather_for_current_map(); // the entry weather rides the same flush as this response
		m_phase = phase::entered;
		m_mail.forget_takes(); // HB-0605: a take from before this entry is never answered now
#ifdef DEF_CLAUDE_TESTING
		journal_map_changed(previous_map, spawn.x, spawn.y, "entry");
#endif
		m_dialogs.close_by_id(dialog_id::entering); // we are in the world now: dismiss the "entering" popup
		hb::log::info("entered world '{}' as '{}' (object {}) at ({},{})", spawn.map_name, spawn.name,
		              spawn.object_id, spawn.x, spawn.y);
		// Fresh entry: the streamed sets are owned by the spawn/warp reset.
		clear_map_objects();
		m_teleport_tiles.clear();
		m_teleport_hover = teleport_hover_cache{};
		m_teleport_smoke.set_hovered_tile(false, 0, 0);
#ifdef DEF_CLAUDE_TESTING
		reset_teleport_tiles();
#endif
		m_teleport_smoke.invalidate();
		m_destination_aim.reset();
		m_released_destination.reset();
		m_camera.end_slide();
		m_spell_cooldowns.clear(); // the server's cooldowns live on the session: a fresh entry starts with none
		m_remote_entities.clear();
		m_player_ability_aura = 0; // HB-0869: the server resends the own aura with the new map
		m_player_ability_aura_since = {};
		m_pets.clear(); // re-sent with their owners on the new map
		m_critical_static.clear(); // its strikes were between bodies on the map being left
		m_arrow_shots.clear();     // ...and so were the arrows still in the air
		m_tap_marker.clear();      // ...and the tap rings on its ground (HB-0400)
		m_bobbers.clear();         // ...and the bobbers on its water (HB-0715)
		m_fishing_seq = 0;         // a fresh session counts its fishing events from the start
		m_fishing_has_last = false;
		reset_herb_gather();       // HB-0815: a fresh session has no pick in hand
		m_predicted_shots.clear(); // and our draws awaiting their answers
		// The inventory is character-wide: cleared on entry, never on a warp.
		m_owned_items.clear();
		m_pending_use_gulps.clear(); // a use sent before the entry has no bag left to prove it
		m_ground_items.clear();
		// No queued intent crosses a map boundary; set explicitly here as on a warp.
		m_pending_interact_id = 0;
		set_pending_object_use(0, pending_use_map_left);
		m_strike_object_id = 0; // HB-0645: and any resource strike
		close_object_window_locally("map_left");
		m_pending_attack_id = 0;
		m_attack_target_id = 0;
		m_path.clear();
		m_path_index = 0;
		m_has_move_goal = false;
#ifdef DEF_CLAUDE_TESTING
		m_creature_spawns.clear();
#endif
		set_active_holiday(spawn.holiday); // before the first map load, so its atlas is built with the right ground
		load_world_map();
	}

	void in_game_screen::apply_world_rules(const hb::shared::net::world_rules& rules)
	{
		// the sheet, crit cursor and Level-Up window read these per frame, so a reload shows on the next one
		m_stats.cap = static_cast<int>(rules.stat_cap_per);
		m_stats.total_max = static_cast<int>(rules.stat_total_max);
		m_stats.hand_damage_floor = static_cast<int>(rules.hand_damage_floor);
		m_stats.hand_str_per_damage_side = static_cast<int>(rules.hand_str_per_damage_side);
		m_stats.str_damage_ppm_per_point = static_cast<int>(rules.str_damage_ppm_per_point);
		m_stats.attack_swing_ms = static_cast<int>(rules.attack_swing_ms);
		// time the player's swing animation + pacing to the server's authoritative swing speed, so the
		// animation lasts exactly one swing and the client never swings faster than a hit can land
		m_attack_swing_seconds = static_cast<double>(rules.attack_swing_ms) / units::milliseconds_per_second;
		// HB-0840: Agile's floor; the own swing re-predicts its haste at every swing, from the plain one until then
		m_attack_swing_floor_ms = static_cast<int>(rules.attack_swing_floor_ms);
		m_weapon_poison_tick_ms = static_cast<int>(rules.weapon_poison_tick_ms); // the poison tooltip's interval
		m_own_swing_seconds = m_attack_swing_seconds;
		m_player.set_attack_swing_seconds(m_attack_swing_seconds);
		// the swing is world-wide, so every other player on screen re-times with it (HB-0315); each re-hastes at its
		// next attack_event
		for (auto& entry : m_remote_entities)
		{
			entry.second.swing_seconds = 0.0;
			if (!entry.second.is_creature)
			{
				static_cast<game::player*>(entry.second.sim.get())->set_attack_swing_seconds(m_attack_swing_seconds);
			}
		}
		// mirror the server's critical reach (basic hand reach + dash distance are fixed constants)
		m_crit_attack_range = static_cast<int>(rules.crit_attack_range);
		// ...and the bow's straight-line reach; the shared attack circle caps it (attack_reach.h)
		m_ranged_max_range_tiles = static_cast<int>(rules.ranged_max_range_tiles);
		m_spell_int_requirement_ignored = rules.spell_int_requirement_ignored != 0;
		// HB-0775: the slowest a melee swing gets at its equip minimum; the own swing and the tooltip read it
		m_full_swing_slowest_pct = static_cast<int>(rules.full_swing_slowest_pct);
		// the shop prices with these exact per-mille integers, so the shown price is the debited one
		m_shop_rates.repair_rate_per_mille = rules.shop_repair_rate_per_mille;
		refresh_shop_wallet(); // the Repair-All total is priced with the repair rate
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "world_rules", [&](journal_fields& fields)
		{
			fields.add("stat_cap_per", rules.stat_cap_per)
				.add("stat_total_max", rules.stat_total_max)
				.add("attack_swing_ms", rules.attack_swing_ms)
				.add("crit_attack_range", rules.crit_attack_range)
				.add("hand_damage_floor", rules.hand_damage_floor)
				.add("hand_str_per_damage_side", rules.hand_str_per_damage_side)
				.add("str_damage_ppm_per_point", rules.str_damage_ppm_per_point)
				.add("shop_repair_rate_per_mille", rules.shop_repair_rate_per_mille)
				.add("ranged_max_range_tiles", rules.ranged_max_range_tiles)
				.add("spell_int_requirement_ignored", rules.spell_int_requirement_ignored)
				.add("agi_damage_bonus_per_mille", rules.agi_damage_bonus_per_mille)
				.add("full_swing_slowest_pct", rules.full_swing_slowest_pct)
				.add("attack_swing_floor_ms", rules.attack_swing_floor_ms) // HB-0840
				.add("weapon_poison_tick_ms", rules.weapon_poison_tick_ms);
		});
#endif
	}

	void in_game_screen::apply_warp(const hb::shared::net::world_warp& warp, bool reload_map)
	{
		cancel_dye_target(); // HB-0597: a map change or teleport ends an armed dye pick
		cancel_placing_object(true);   // HB-0660: and an armed placement
		end_fishing(false);            // HB-0715: and an armed rod; the server ends the line
		m_bobbers.clear();             // every bobber lay on the map just left
		reset_herb_gather();           // HB-0815: and the plant being picked; the server ends the pick
		close_object_window_dialogs(); // HB-0661: and an open station (the movement lock goes with it)
		// Snap to the destination behind full black, then drop the old map's AOI; the buffered new AOI is
		// flagged for replay, which drains in this same frame's pump before the draw.
		clear_map_objects();
		m_teleport_tiles.clear();
		m_teleport_hover = teleport_hover_cache{};
		m_teleport_smoke.set_hovered_tile(false, 0, 0);
		m_teleport_smoke.invalidate();
		m_remote_entities.clear();
		m_player_ability_aura = 0; // HB-0869: as the map-entry reset above
		m_player_ability_aura_since = {};
		m_pets.clear();
		m_ground_items.clear();
		m_tap_marker.clear(); // its rings lay on the map just left (HB-0400)
		// Queued intents are anchored to ucids on the map just left; abandon them (the "talk survives a warp" bug).
		m_pending_interact_id = 0;
		set_pending_object_use(0, pending_use_map_left);
		m_strike_object_id = 0; // HB-0645: and any resource strike
		close_object_window_locally("map_left"); // its object streamed out with the map
		m_pending_attack_id = 0;
		m_attack_target_id = 0;
		// The queued path was plotted over the old map's grid.
		m_path.clear();
		m_path_index = 0;
		m_has_move_goal = false;
		// Held-button flags mirror physical input and are left alone; overlays anchored to the old map are dropped.
		m_damage_numbers.clear();
		m_pending_impacts.clear();
		m_pending_swing_effects.clear();
		m_critical_static.clear(); // HB-0365: strikes are anchored to bodies on the map being left
		m_arrow_shots.clear();     // HB-0375: shots between bodies on the map being left
		m_predicted_shots.clear(); // and our draws awaiting their answers
		m_pending_hit_sounds.clear(); // the recoils they would sound belong to bodies on the map being left
		// ...and the beat schedules they were being anchored onto: the casts they describe happened on the map
		// being left, and a hit for one of them can no longer arrive.
		m_resolved_casts.clear();
		// Same reasoning for the overhead say lines: every one of them is anchored to an entity on the map
		// being left, and m_remote_entities has just been emptied out from under them.
		m_say.clear();
		// Live spells and effects sit at absolute pixels on the map being left; a same-map warp stays on that map,
		// so the cast's own art (Teleport's departure) plays out where it began.
		if (reload_map)
		{
			m_spells.clear();
			m_effects.clear();
		}
		m_puffs.clear(); // status puffs sit on tiles of the map being left (HB-0409)
		// The Teleport aim patch lies on the map being left; a same-map warp (the Teleport itself) keeps its fade.
		if (reload_map)
		{
			m_destination_aim.reset();
		}
		// The wind-up is interrupted by the warp; its circle handle is stale, and the voice is stopped.
		m_server_cast_seconds = 0.0;
		m_charge_effect = invalid_effect_handle;
		m_context.audio.stop(m_charge_voice);
		m_charge_voice = invalid_voice_handle;
		// ...and the ARM behind it. The server cancelled the cast on its side, so leaving the book's row lit
		// on the new map would offer a click that has nothing armed behind it any more.
		disarm_spell();
#ifdef DEF_CLAUDE_TESTING
		m_creature_spawns.clear();
#endif
		m_warp_replay_ready = true;

		m_player.set_tile(warp.x, warp.y);
		m_player.set_direction(warp.direction);
		// The stance-aware stand pose, so a warp keeps a held combat stance.
		m_player.start_rest();
		// A Teleport glides the view from where it stood; every other warp is behind black and snaps.
		if (reload_map)
		{
			m_camera.end_slide();
		}
		else
		{
			m_camera.begin_slide();
		}
		// a warp is the resurrection for a dead player: clear the dead state and close the "You have died" window
		// (the revive server-warps us home). A normal (non-death) teleport clears an already-false flag - harmless.
		if (m_player_dead)
		{
			m_player_dead = false;
			m_dialogs.close_by_id(dialog_id::revive);
			// A standing resurrection offer goes too: the server clears it silently when the player revives.
			m_dialogs.close_by_id(dialog_id::resurrect_offer);
		}
#ifdef DEF_CLAUDE_TESTING
		const std::string previous_map = m_map_name;
#endif
		m_map_name = warp.map_name;
		m_map_layout_name = warp.layout_name;
		m_map_id = warp.map_id;
#ifdef DEF_CLAUDE_TESTING
		reset_teleport_tiles(); // the new map's override-added pads (the streamed set was emptied above)
#endif
		apply_pending_weather_for_current_map(); // the destination's weather rides the same flush as this warp
		m_map_damage_allowed = warp.damage_allowed != 0;
#ifdef DEF_CLAUDE_TESTING
		// recorded at the fade MIDPOINT, where the swap actually happens - the same instant the
		// player's authoritative tile moves, so the event and the visible world agree
		journal_map_changed(previous_map, warp.x, warp.y, "warp");
#endif

		// A same-map warp keeps the map, its tiles and its art: only the bodies and the streamed sets restart.
		if (reload_map)
		{
			load_world_map(); // loads m_map + tile atlas + minimap + objects.pak art for the new map
		}
		hb::log::info("warped to '{}' at ({},{})", m_map_name, warp.x, warp.y);
	}

	bool in_game_screen::is_own_teleport(const hb::shared::net::world_warp& warp) const
	{
		return warp.map_name == m_map_name && m_released_destination.has_value()
		       && m_released_destination->x == warp.x && m_released_destination->y == warp.y;
	}

	void in_game_screen::begin_warp(const hb::shared::net::world_warp& warp)
	{
		// Teleport transition: fade out, swap maps at full black (apply_warp), fade in; input locked throughout.
		// Only our own Teleport (to a tile we just aimed at, on this map) skips the fade and the reload and slides the
		// camera; a Recall, a revive and a warp that finds a fade already running keep the full transition.
		const bool in_place = is_own_teleport(warp) && !m_player_dead && m_warp_fade == warp_fade::none;
		if (in_place && m_released_destination_is_gm)
		{
			// a GM click-teleport faces its tile only once the server grants it, so the art plays that way
			const game::direction dir = game::direction_to(m_player.tile_x(), m_player.tile_y(), warp.x, warp.y);
			m_player.set_direction(static_cast<std::uint8_t>(dir));
		}
		m_released_destination.reset(); // any warp ends the claim, so a later Recall to that tile cannot borrow it
		m_pending_warp = warp;
		if (!in_place)
		{
			m_warp_fade = warp_fade::out;
			m_warp_fade_seconds = 0.0;
		}
		// A revive is a warp: hold the dying pose through the fade-out and close the death window now.
		if (m_player_dead)
		{
			m_dialogs.close_by_id(dialog_id::revive);
			m_dialogs.close_by_id(dialog_id::resurrect_offer); // the offer dies with the death, at the fade's start
		}
		else
		{
			m_player.start_rest(); // idle on the tile while the screen fades out - stance-aware (combat keeps combat)
		}
		// start this warp's AOI buffer clean: a second (server-forced) warp arriving mid-fade restarts the fade
		// here, and any AOI buffered for the abandoned destination must not bleed into the new one's replay.
		m_warp_aoi_buffer.clear();
		m_warp_replay_ready = false;

		// The old map's AOI stays on screen until full black; the path goes now so nothing re-paths on landing.
#ifdef DEF_CLAUDE_TESTING
		agent_walk_hint("map_changed");
#endif
		m_path.clear();
		m_path_index = 0;
		m_has_move_goal = false;
		m_mouse_held = false;
		m_unconfirmed_moves = 0;
		if (in_place)
		{
			// the server restreams the whole AOI behind this warp, in order, so nothing needs buffering
			apply_warp(warp, false);
		}
	}

	void in_game_screen::build_ground_atlas(tile_sheet_cache& sheets)
	{
		// An active holiday re-skins building-interior ground; its overlay loads once and is reused across maps.
		// A failed overlay load is not retried until the holiday changes: the base floor shows meanwhile.
		if (m_active_holiday != hb::shared::game::holiday::none && m_loaded_holiday != m_active_holiday)
		{
			const std::string tag(hb::shared::game::holiday_tag(m_active_holiday));
			m_holiday_tiles.load(m_context.archives, tag);
			m_loaded_holiday = m_active_holiday;
		}
		tile_sheet_set* overlay_sheets = nullptr;
		const std::unordered_map<std::uint16_t, hb::shared::game::tile_sheet_cell>* overlay_cells = nullptr;
		if (m_active_holiday != hb::shared::game::holiday::none && m_holiday_tiles.is_loaded())
		{
			overlay_sheets = &m_holiday_tiles.sheets();
			overlay_cells = &m_holiday_tiles.cells();
		}
		m_map_ready = m_tiles.build(m_context.target, sheets, m_map.tile_id, overlay_sheets, overlay_cells);
	}

	void in_game_screen::set_active_holiday(std::uint8_t wire_value)
	{
		// a value this build does not know maps to none (holiday_tag answers "none" for it)
		const auto requested = static_cast<hb::shared::game::holiday>(wire_value);
		const bool known = requested == hb::shared::game::holiday::none
		                   || hb::shared::game::holiday_tag(requested) != hb::shared::game::holiday_tag(hb::shared::game::holiday::none);
		const hb::shared::game::holiday next = known ? requested : hb::shared::game::holiday::none;
		if (next == m_active_holiday)
		{
			return;
		}
		m_active_holiday = next;
		if (!m_map_ready)
		{
			return; // no map up yet (entry burst) or its tiles failed: the next map load picks it up
		}
		// The loaded map is kept; only its ground atlas is rebuilt, the same call a map load makes.
		try
		{
			const tile_sheet_load_scope load_scope;
			tile_sheet_cache& sheets = m_context.world.tiles;
			build_ground_atlas(sheets);
			sheets.trim();
		}
		catch (const std::exception& error)
		{
			hb::log::warning("holiday re-skin failed: {}", error.what());
			m_map_ready = false; // the atlas was reset before the throw: never draw a half-built one
		}
	}

	void in_game_screen::load_world_map()
	{
		// The tile layout is a local asset; a missing or broken map is non-fatal, so this never throws.
		try
		{
			// Tile sheets decode lazily, only inside this scope; a decode escaping it is reported as a fault.
			const tile_sheet_load_scope load_scope;

			// the .map file this map's tiles load from (its layout map when it borrows one)
			const std::string& map_file_name = m_map_layout_name.empty() ? m_map_name : m_map_layout_name;

			// HB-0752: file data uses the layout; HB-0758: found by the name in the file header
			const std::optional<std::filesystem::path> found_path =
				m_context.world.map_path(map_file_name);
			if (!found_path.has_value())
			{
				// logged by map_path; leave the map unready exactly as a failed load does
				abandon_world_map();
				load_map_objects();
				return;
			}
			const std::filesystem::path& map_path = *found_path;
#ifdef DEF_CLAUDE_TESTING
			const auto load_t0 = std::chrono::steady_clock::now();
#endif
			// the map the Start click's prefetch already read, else read it now
			tile_sheet_cache& sheets = m_context.world.tiles;
			if (std::optional<hb::shared::game::map_data> prefetched = sheets.take_prefetched_map(map_path))
			{
				m_map = std::move(*prefetched);
			}
			else
			{
				m_map = hb::shared::game::load_map(map_path);
			}
			apply_server_tile_flags(); // HB-0757: the no-damage plane of this map's own id
#ifdef DEF_CLAUDE_TESTING
			apply_blocked_overrides(true); // HB-0754: the client-side blocked edits, before the regions read the map
#endif
			build_path_regions();

#ifdef DEF_CLAUDE_TESTING
			const auto load_t1 = std::chrono::steady_clock::now();
#endif
			build_ground_atlas(sheets);
			// before the trim: the water reads its rocky tiles' art from the sheets the atlas just decoded. Off, it
			// keeps nothing; turned on later, the world draw reads the map then (draw_map's caller)
			if (m_context.graphics.animated_water)
			{
				m_context.world.ensure_water_table(m_context.archives); // read at loading; this is the fallback
				m_water.reset(m_map, sheets, m_context.world.water_table);
			}
			else
			{
				m_water.clear();
			}
			m_fish.clear(); // never the previous map's fish
			m_grass.clear(); // the next frame that wants grass reads this map's
			m_snow.clear();  // HB-0905: and the snow, after the water above (it reads the water's tile masks)
			m_snow_walkers.clear(); // and who walked where
			m_grass_presses.clear();
			if (m_context.graphics.grass)
			{
				m_context.world.ensure_grass_table(m_context.archives); // read at loading; this is the fallback
			}
			sheets.trim(); // the atlas holds its copy now, so the cache may drop what is over its budget
#ifdef DEF_CLAUDE_TESTING
			const auto load_t2 = std::chrono::steady_clock::now();
			const auto as_ms = [](auto from, auto to)
			{ return std::chrono::duration<double, std::milli>(to - from).count(); };
			// The two spans mean what they say now: sheet decode used to hide inside the first one (the
			// group loaded eagerly), and since it is per sheet it belongs to the atlas build that asks for it.
			hb::log::info("map load timing: map read + sheet directory {:.1f} ms, atlas build (incl. sheet "
			              "decode) {:.1f} ms",
			              as_ms(load_t0, load_t1), as_ms(load_t1, load_t2));
#endif
			if (!m_map_ready)
			{
				hb::log::warning("map '{}' tiles unavailable - drawing the player without ground", m_map_name);
			}
			// the world light's normalized parameters resolve against this map's pixel size
			m_light.set_map_size(m_map.width * tile_pixels, m_map.height * tile_pixels);
			// the map's lighting environment: interiors pin to noon, underground maps to full night;
			// update() applies the pin every frame, so warping between environments just works
			m_map_light = map_environment::light_of(m_map_name);
			// the wall lamps and map spots of this map, once (it needs the map's light environment, set just above)
			scan_tile_lights();
			// point the minimap at this map's pre-baked LOD pyramid group (missing -> empty, no-op draw)
			// the minimap belongs to the map FILE, never to a display or instance name
			m_minimap.load(m_context.target, m_context.world.minimaps, "sprites/minimaps/" + map_file_name, m_map);
			// The map's theme by internal-name prefix (the original's rule); an already-playing track does not restart.
			m_context.audio.play_music(sound_bindings::music_for_map(m_map_name));
		}
		catch (const std::exception& error)
		{
			hb::log::warning("could not load map '{}': {}", m_map_name, error.what());
			abandon_world_map();
		}

		load_map_objects();
		// update() reconciles the minimap dialog each frame against the setting and the map's minimap data.
	}

	void in_game_screen::abandon_world_map()
	{
		m_map_ready = false;
		m_tile_lights.clear(); // never the previous map's wall lamps either
		m_tile_lights_generation = light_emitters::generation();
		m_water.clear(); // never the previous map's water over this one
		m_fish.clear();
		m_grass.clear();
		m_grass_presses.clear();
		m_snow.clear();
		m_snow_walkers.clear();
	}

	void in_game_screen::load_map_objects()
	{
		// objects.pak is preloaded at the loading screen; this is the fallback for boot paths that skip it.
		if (m_context.object_shadows.is_loaded())
		{
			return;
		}
		static_cast<void>(m_context.object_sprites.load_group(m_context.target, m_context.archives, object_frames_group));
		static_cast<void>(m_context.object_shadows.load(m_context.archives, object_frames_group));
		// HB-0722: the dynamic objects' own sheets ride the same fallback; one that did not load draws from its cell
		if (m_context.dynamic_shadows.is_loaded())
		{
			return;
		}
		if (!object_art::load_art(m_context.target, m_context.archives, m_context.dynamic_sprites,
		                          m_context.dynamic_shadows))
		{
			hb::log::warning("dynamic object art did not load - those objects draw from '{}'", object_frames_group);
		}
	}

	bool in_game_screen::show_requirement_notice(hb::shared::net::notice_code code, std::uint32_t item_id,
	                                             std::uint16_t required_value)
	{
		using hb::shared::net::notice_code;
		// equip_requires_level .. _agi (60-64) then _vit/_int/_mag (66-68; 65 is the auto-unequip), "{0} requires ... {1}."
		const auto push_requirement = [&](std::string_view key)
		{
			m_status_feed.push(status_kind::warning, key, {cached_item_name(item_id), std::to_string(required_value)});
			return true;
		};
		constexpr std::size_t equip_requires_count = static_cast<std::size_t>(notice_code::equip_requires_agi) -
		                                             static_cast<std::size_t>(notice_code::equip_requires_level) + 1;
		static constexpr std::array<std::string_view, equip_requires_count> equip_requires_ids{
			"world.notice.equip_requires_level", "world.notice.equip_requires_str", "world.notice.equip_requires_dex",
			"world.notice.equip_requires_spi", "world.notice.equip_requires_agi"};
		const int offset = static_cast<int>(code) - static_cast<int>(notice_code::equip_requires_level);
		if (offset >= 0 && offset < static_cast<int>(equip_requires_ids.size()))
		{
			return push_requirement(equip_requires_ids[static_cast<std::size_t>(offset)]);
		}
		if (code == notice_code::equip_requires_vit)
		{
			return push_requirement("world.notice.equip_requires_vit");
		}
		if (code == notice_code::equip_requires_int)
		{
			return push_requirement("world.notice.equip_requires_int");
		}
		if (code == notice_code::equip_requires_mag)
		{
			return push_requirement("world.notice.equip_requires_mag");
		}
		if (code == notice_code::map_level_cap)
		{
			// HB-0781: required_value is the lowest level the map refuses
			m_status_feed.push(status_kind::warning, "world.notice.map_level_cap", {std::to_string(required_value)});
			return true;
		}
		if (code == notice_code::level_gold_paid || code == notice_code::level_gold_mailed)
		{
			// HB-0788: required_value is the gold; the pickup sound a gold stack on the ground makes (item_obtained)
			m_status_feed.push(status_kind::loot,
			                   code == notice_code::level_gold_paid ? "world.notice.level_gold_paid"
			                                                        : "world.notice.level_gold_mailed",
			                   {std::to_string(required_value)});
			m_context.audio.play(sound_bindings::event("item_obtained"));
			return true;
		}
		if (code == notice_code::traveler_level_cap)
		{
			// HB-0790: required_value is the first level a traveler cannot reach
			m_status_feed.push(status_kind::warning, "world.notice.traveler_level_cap", {std::to_string(required_value)});
			return true;
		}
		if (code == notice_code::item_unequipped_requirements)
		{
			m_status_feed.push(status_kind::warning, "world.notice.item_unequipped_requirements",
			                   {cached_item_name(item_id)});
			return true;
		}
		return false;
	}

	void in_game_screen::show_notice(hb::shared::net::notice_code code, std::uint32_t subject_item_id,
	                                 std::uint16_t required_value)
	{
		if (show_requirement_notice(code, subject_item_id, required_value) ||
		    show_special_ability_notice(code, subject_item_id, required_value))
		{
			return;
		}
		std::string_view id;
		switch (code)
		{
		case hb::shared::net::notice_code::ground_tile_full:
			id = "world.notice.ground_tile_full";
			break;
		case hb::shared::net::notice_code::inventory_full:
			id = "world.notice.inventory_full";
			break;
		case hb::shared::net::notice_code::not_owner_yet:
			id = "world.notice.not_owner_yet";
			break;
		case hb::shared::net::notice_code::too_far:
			id = "world.notice.too_far";
			break;
		case hb::shared::net::notice_code::item_gone:
			id = "world.notice.item_gone";
			break;
		case hb::shared::net::notice_code::on_cooldown:
			// an item use just sent names its item; any other cooldown (an object) keeps the general line
			if (const panel_item* used = m_last_use_seconds > 0.0 ? find_owned_item_by_row_id(m_last_use_row_id) : nullptr;
			    used != nullptr)
			{
				const std::string name = item_text::instance_name(m_context.content, used->name, used->affix_id);
				m_status_feed.push_inked(status_kind::warning, "feed.item_not_ready", {name}, feed_name_argument,
				                         item_text::copy_tint_name_ink(
						m_context.content, used->item_id, used->color_id, used->affix_id));
				m_last_use_seconds = 0.0;
				return;
			}
			id = "world.notice.on_cooldown";
			break;
		case hb::shared::net::notice_code::item_broken:
			id = "world.notice.item_broken";
			break;
		case hb::shared::net::notice_code::item_wrong_faction:
			id = "world.notice.item_wrong_faction";
			break;
		case hb::shared::net::notice_code::cannot_afford:
			id = "world.notice.cannot_afford";
			break;
		case hb::shared::net::notice_code::not_sellable:
			id = "world.notice.not_sellable";
			break;
		// Spell cast refusals; spell_not_known is authored though only the acquisition path raises it.
		case hb::shared::net::notice_code::spell_not_known:
			id = "world.notice.spell_not_known";
			break;
		case hb::shared::net::notice_code::not_enough_mana:
			id = "world.notice.not_enough_mana";
			break;
		case hb::shared::net::notice_code::spell_on_cooldown:
			id = "world.notice.spell_on_cooldown";
			break;
		case hb::shared::net::notice_code::out_of_range:
			id = "world.notice.out_of_range";
			break;
		case hb::shared::net::notice_code::no_valid_target:
			id = "world.notice.no_valid_target";
			break;
		case hb::shared::net::notice_code::cast_interrupted:
			id = "world.notice.cast_interrupted";
			break;
		case hb::shared::net::notice_code::cast_failed:
			id = "world.notice.cast_failed";
			break;
		case hb::shared::net::notice_code::magic_forbidden:
			id = "world.notice.magic_forbidden";
			break;
		// The stat backstop split into three codes (2026-09-09, protocol.h 18 / 22 / 23); exactly one prints.
		case hb::shared::net::notice_code::int_too_low:
			id = "world.notice.int_too_low";
			break;
		case hb::shared::net::notice_code::level_too_low:
			id = "world.notice.level_too_low";
			break;
		case hb::shared::net::notice_code::spirit_too_low:
			id = "world.notice.spirit_too_low";
			break;
		case hb::shared::net::notice_code::already_protected:
			id = "world.notice.already_protected";
			break;
		// Safe attack mode refused the cast (notice_code 20); no-damage zones answer magic_forbidden instead.
		case hb::shared::net::notice_code::safe_mode_forbids:
			id = "world.notice.safe_mode_forbids";
			break;
		// A status refused the action (notice_code 21), for all three gates, so the string names neither.
		case hb::shared::net::notice_code::status_forbids:
			id = "world.notice.status_forbids";
			break;
		// Object use refusals (HB-0326); range, level and cooldown reuse too_far, level_too_low and on_cooldown.
		case hb::shared::net::notice_code::wrong_faction:
			id = "world.notice.wrong_faction";
			break;
		case hb::shared::net::notice_code::item_required:
			id = "world.notice.item_required";
			break;
		// A requires_wand spell with a shield, two-hander or non-wand weapon held (HB-0388, notice_code 26).
		case hb::shared::net::notice_code::hands_not_free:
			id = "world.notice.hands_not_free";
			break;
		// HB-0502 binding and uniqueness refusals (notice_code 28 / 29 / 30)
		case hb::shared::net::notice_code::item_bound:
			id = "world.notice.item_bound";
			break;
		// 29 / 30 / 91 / 92 are read by show_unique_notice (through show_special_ability_notice)
		case hb::shared::net::notice_code::try_again_later:
			id = "world.notice.try_again_later"; // HB-0845: the server could not do it just now; nothing changed
			break;
		// HB-0515 citizenship: granted (31) names the new town once entity_status_changed brings it; 32-35 refuse
		case hb::shared::net::notice_code::citizenship_granted:
			m_citizenship_granted_pending = true;
			report_citizenship();
			return;
		case hb::shared::net::notice_code::not_traveler:
			id = "world.notice.not_traveler";
			break;
		case hb::shared::net::notice_code::below_level_cap:
			id = "world.notice.below_level_cap";
			break;
		case hb::shared::net::notice_code::officer_out_of_range:
			id = "world.notice.officer_out_of_range";
			break;
		case hb::shared::net::notice_code::no_hall_town:
			id = "world.notice.no_hall_town";
			break;
		// HB-0519 engagement switch at the city hall: 36 / 37 confirm, 38-40 refuse
		case hb::shared::net::notice_code::enlisted_combatant:
			m_status_feed.push(status_kind::progress, "world.notice.enlisted_combatant");
			return;
		case hb::shared::net::notice_code::returned_civilian:
			m_status_feed.push(status_kind::progress, "world.notice.returned_civilian");
			return;
		case hb::shared::net::notice_code::not_hall_citizen:
			id = "world.notice.not_hall_citizen";
			break;
		case hb::shared::net::notice_code::switch_cooldown:
			id = "world.notice.switch_cooldown";
			break;
		case hb::shared::net::notice_code::criminal_cannot_return:
			id = "world.notice.criminal_cannot_return";
			break;
		// HB-0506: a shop cost the bag cannot cover; the notice names the currency item
		// HB-0527: a faction shop refuses another faction's player or a Traveler
		case hb::shared::net::notice_code::shop_wrong_faction:
			id = "world.notice.shop_wrong_faction";
			break;
		case hb::shared::net::notice_code::not_enough_currency:
			m_status_feed.push(status_kind::warning, "world.notice.not_enough_currency",
			                   {cached_item_name(subject_item_id)});
			return;
		// HB-0597 dyes: 43 confirms, 44 / 45 / 46 refuse
		case hb::shared::net::notice_code::item_dyed:
			m_status_feed.push(status_kind::progress, "world.notice.item_dyed");
			return;
		case hb::shared::net::notice_code::item_not_dyable:
			id = "world.notice.item_not_dyable";
			break;
		case hb::shared::net::notice_code::dye_target_missing:
			id = "world.notice.dye_target_missing";
			break;
		case hb::shared::net::notice_code::item_already_that_colour:
			id = "world.notice.item_already_that_colour";
			break;
		// HB-0645 resource strikes (47 / 48 / 49): the profession is the one the last strike named
		case hb::shared::net::notice_code::profession_skill_too_low:
			m_status_feed.push(status_kind::warning, "world.notice.profession_skill_too_low",
			                   {m_context.content.profession_name(m_last_strike_profession_id),
			                    std::to_string(m_last_strike_required_skill)});
			return;
		case hb::shared::net::notice_code::profession_tool_required:
			id = "world.notice.profession_tool_required";
			break;
		case hb::shared::net::notice_code::profession_not_learned:
			m_status_feed.push(status_kind::warning, "world.notice.profession_not_learned",
			                   {m_context.content.profession_name(m_last_strike_profession_id)});
			return;
		// HB-0660 placing an object (50 / 51) and HB-0661 cooking (52 / 53 / 54)
		case hb::shared::net::notice_code::placement_blocked:
			id = "world.notice.placement_blocked";
			break;
		case hb::shared::net::notice_code::placement_not_adjacent:
			id = "world.notice.placement_not_adjacent";
			break;
		case hb::shared::net::notice_code::placement_requires_profession:
			m_status_feed.push(status_kind::warning, "world.notice.placement_requires_profession",
			                   {m_context.content.profession_name(static_cast<std::uint16_t>(subject_item_id))});
			return;
		case hb::shared::net::notice_code::cook_missing_ingredients:
			id = "world.notice.cook_missing_ingredients";
			break;
		case hb::shared::net::notice_code::cook_bag_full:
			id = "world.notice.cook_bag_full";
			break;
		case hb::shared::net::notice_code::cook_interrupted:
			id = "world.notice.cook_interrupted";
			break;
		// HB-0715 fishing (56 / 57 / 58): a refused cast
		case hb::shared::net::notice_code::fishing_not_water:
			id = "world.notice.fishing_not_water";
			break;
		case hb::shared::net::notice_code::fishing_out_of_range:
			id = "world.notice.fishing_out_of_range";
			break;
		case hb::shared::net::notice_code::fishing_bag_full:
			id = "world.notice.fishing_bag_full";
			break;
		// HB-0767: a pad or a teleport spell refused while the jail lock runs
		case hb::shared::net::notice_code::map_locked:
			id = "world.notice.map_locked";
			break;
		// HB-0815 herbalism (73 / 74 / 75): a refused pick
		case hb::shared::net::notice_code::herb_weapon_equipped:
			id = "world.notice.herb_weapon_equipped";
			break;
		case hb::shared::net::notice_code::herb_bag_full:
			id = "world.notice.herb_bag_full";
			break;
		case hb::shared::net::notice_code::herb_in_use:
			id = "world.notice.herb_in_use";
			break;
		// HB-0834 alchemy (76-79): a refused brew or note, and a brew that was interrupted
		case hb::shared::net::notice_code::brew_no_reaction:
			id = "world.notice.brew_no_reaction";
			break;
		case hb::shared::net::notice_code::brew_beyond_skill:
			id = "world.notice.brew_beyond_skill";
			break;
		case hb::shared::net::notice_code::recipe_already_known:
			id = "world.notice.recipe_already_known";
			break;
		case hb::shared::net::notice_code::brew_interrupted:
			id = "world.notice.brew_interrupted";
			break;
		// HB-0896 warehouse (85-89): a refused store, take or expansion
		case hb::shared::net::notice_code::warehouse_full:
			id = "world.notice.warehouse_full";
			break;
		case hb::shared::net::notice_code::warehouse_no_stage:
			id = "world.notice.warehouse_no_stage";
			break;
		case hb::shared::net::notice_code::warehouse_cannot_afford:
			id = "world.notice.warehouse_cannot_afford";
			break;
		case hb::shared::net::notice_code::warehouse_bag_full:
			id = "world.notice.warehouse_bag_full";
			break;
		case hb::shared::net::notice_code::warehouse_not_open:
			id = "world.notice.warehouse_not_open";
			break;
		case hb::shared::net::notice_code::none:
		default:
			return; // nothing to show
		}
		show_local_notice(id, status_kind::warning);
	}

	void in_game_screen::show_local_notice(std::string_view lang_id, status_kind kind)
	{
		m_status_feed.push(kind, lang_id);
	}

	void in_game_screen::show_notice_text(std::string text, status_kind kind)
	{
		m_status_feed.push_plain(kind, std::move(text)); // composed or server text: never read as markup
	}

	void in_game_screen::ease_bar_fill(double& fill, double target, double step_seconds)
	{
		if (fill < 0.0)
		{
			fill = target; // first frame: snap (no slide-in from empty)
			return;
		}
		fill += (target - fill) * std::min(1.0, step_seconds * vital_fill_ease_rate);
		if (std::abs(target - fill) < vital_fill_snap_epsilon)
		{
			fill = target; // the ease can never close the last ulp on its own
		}
	}

	void in_game_screen::update_exp_fill(double step_seconds)
	{
		// next == 0 is the cap, drawn full
		const double real = m_vitals.experience_next > 0
		    ? std::clamp(static_cast<double>(m_vitals.experience) / static_cast<double>(m_vitals.experience_next), 0.0, 1.0)
		    : 1.0;
		if (m_exp_fill < 0.0)
		{
			m_exp_pending_wraps = 0; // the first frame snaps; no level gained before it is animated
		}
		// a level gained fills the bar to the end first, then restarts from empty, never sliding backward
		if (m_exp_pending_wraps > 0)
		{
			ease_bar_fill(m_exp_fill, 1.0, step_seconds);
			if (m_exp_fill >= 1.0 - exp_wrap_full_epsilon)
			{
				--m_exp_pending_wraps;
				m_exp_fill = 0.0;
			}
			return;
		}
		ease_bar_fill(m_exp_fill, real, step_seconds);
	}

	std::int64_t in_game_screen::bag_count_of(const std::vector<panel_item>& bag, std::uint32_t item_id)
	{
		std::int64_t total = 0;
		for (const panel_item& item : bag)
		{
			if (item.item_id == static_cast<int>(item_id))
			{
				total += item.quantity;
			}
		}
		return total;
	}

	void in_game_screen::report_bag_gains(const std::vector<panel_item>& bag_before)
	{
		// one gain is claimed once: buys first, oldest first, then a pickup takes what is left
		std::map<std::uint32_t, std::int64_t> claimed;
		const auto unclaimed = [&](std::uint32_t item_id)
		{
			return bag_count_of(m_owned_items, item_id) - bag_count_of(bag_before, item_id) - claimed[item_id];
		};
		bool obtained = false;
		for (auto it = m_pending_purchases.begin(); it != m_pending_purchases.end();)
		{
			const std::int64_t gain = unclaimed(it->item_id);
			if (gain <= 0)
			{
				++it;
				continue;
			}
			claimed[it->item_id] += std::min(gain, it->quantity);
			it = m_pending_purchases.erase(it);
			obtained = true;
		}
		if (m_pending_pickup_item_id != 0)
		{
			const std::int64_t gained = unclaimed(m_pending_pickup_item_id);
			if (gained > 0)
			{
				const std::string name =
					item_text::instance_name(m_context.content, m_pending_pickup_name, m_pending_pickup_affix_id);
				// HB-0840: the name in its pale tint; affixed copies only; the ground's colour is already the copy's override
				m_status_feed.push_inked(status_kind::loot, "feed.pickup", {name, std::to_string(gained)},
				                         feed_name_argument,
				                         item_text::copy_tint_name_ink(
					                         m_context.content, static_cast<int>(m_pending_pickup_item_id),
					                         m_pending_pickup_color_id, m_pending_pickup_affix_id));
				m_pending_pickup_item_id = 0;
				m_pending_pickup_seconds = 0.0;
				obtained = true;
			}
		}
		// HB-0496 / HB-0558: the sound waits for the server's proof, once per snapshot
		if (obtained)
		{
			m_context.audio.play(sound_bindings::event("item_obtained"));
		}
	}

	void in_game_screen::queue_pending_purchase(std::uint32_t item_id, std::int64_t quantity)
	{
		if (m_pending_purchases.size() >= max_pending_purchases)
		{
			m_pending_purchases.erase(m_pending_purchases.begin());
		}
		m_pending_purchases.push_back({item_id, quantity, pickup_report_window_seconds});
	}

	void in_game_screen::drop_refused_purchase(hb::shared::net::notice_code code)
	{
		using hb::shared::net::notice_code;
		// the server answers shop requests in order, so a buy refusal belongs to the oldest pending buy
		const bool buy_refusal = code == notice_code::item_wrong_faction || code == notice_code::item_unique_held ||
		                         code == notice_code::inventory_full || code == notice_code::cannot_afford ||
		                         code == notice_code::not_enough_currency || code == notice_code::item_gone ||
		                         code == notice_code::shop_wrong_faction;
		if (buy_refusal && m_shop_npc_ucid != 0 && !m_pending_purchases.empty())
		{
			m_pending_purchases.erase(m_pending_purchases.begin());
		}
	}

	void in_game_screen::report_health()
	{
		if (m_vitals.max_hp <= 0 || m_player_dead)
		{
			return;
		}
		const int percent = m_vitals.hp * vital_percent_full / m_vitals.max_hp;
		if (percent < health_danger_percent && m_health_danger_armed)
		{
			m_health_danger_armed = false;
			m_status_feed.push(status_kind::alert, "feed.health_danger", {std::to_string(health_danger_percent)});
		}
		else if (percent >= health_danger_percent)
		{
			m_health_danger_armed = true;
		}
	}

	void in_game_screen::report_hunger()
	{
		if (m_vitals.max_hunger <= 0)
		{
			return;
		}
		const int percent = m_vitals.hunger * vital_percent_full / m_vitals.max_hunger;
		// each threshold fires once on the way down and re-arms once hunger climbs back above it
		if (percent < hunger_warn_starving && m_hunger_starving_armed)
		{
			m_hunger_starving_armed = false;
			m_hunger_low_armed = false; // starving says it all; the milder line does not follow it
			m_status_feed.push(status_kind::alert, "feed.hunger_starving");
		}
		else if (percent < hunger_warn_low && m_hunger_low_armed)
		{
			m_hunger_low_armed = false;
			m_status_feed.push(status_kind::warning, "feed.hunger_low");
		}
		if (percent >= hunger_warn_starving)
		{
			m_hunger_starving_armed = true;
		}
		if (percent >= hunger_warn_low)
		{
			m_hunger_low_armed = true;
		}
	}

	void in_game_screen::leave_to_menu()
	{
		close_connection_on_purpose();
		m_context.manager.set_screen<main_menu_screen>();
	}

	void in_game_screen::close_network()
	{
		close_connection_on_purpose();
	}

	void in_game_screen::switch_character()
	{
		// Drop the link and return to character select, still signed in.
		refresh_character_summary();
		close_connection_on_purpose();
		m_context.manager.set_screen<character_select_screen>();
	}

	void in_game_screen::refresh_character_summary()
	{
		// the map is set only by the spawn and a warp, so an empty one means the world never placed us: keep login's
		if (m_map_name.empty())
		{
			return;
		}
		for (hb::shared::net::character_summary& summary : m_context.session.characters)
		{
			if (summary.name != m_character)
			{
				continue;
			}
			summary.map_name = m_map_name;
			summary.level = static_cast<std::uint16_t>(m_vitals.level);
			if (m_inventory_received)
			{
				summary.worn.clear();
				for (const panel_item& piece : m_equipped_items)
				{
					summary.worn.push_back(hb::shared::net::worn_item{
						static_cast<std::uint16_t>(piece.display_id), static_cast<std::uint8_t>(piece.worn_slot),
						item_art::color_of_copy(m_context.content, piece.item_id, piece.color_id, piece.affix_id).id});
				}
			}
			return;
		}
	}

	void in_game_screen::close_connection_on_purpose()
	{
		// The screen keeps polling through its fade-out; this marks the closed link as ours, not a drop.
		m_connection_closed_on_purpose = true;
		m_dye_tool_row_id = 0; // HB-0597: leaving the world drops an armed dye pick
		cancel_placing_object(false);
		end_fishing(false); // HB-0715: and an armed rod
		m_connection.close();
		// the ping belonged to the world link we just dropped; leaving it would report a stale value after a
		// logout or a character switch until the next world's first probe lands
		m_context.session.has_server_ping = false;
	}

	void in_game_screen::mark_local_player_dead()
	{
		if (m_player_dead)
		{
			return; // idempotent: the killing attack_event and an hp<=0 update can both report the same death
		}
		m_player_dead = true;
		cancel_dye_target(); // HB-0597: a dead player picks nothing
		cancel_placing_object(true);
		end_fishing(false); // HB-0715: nor fishes (the server ends the line)
		quiet_next_fishing_cancel(); // and that cancel is no news beside the death
		m_fishing_interrupt_hold = 0.0; // nor one that arrived just before it (the server ends the line first)
		close_object_window_dialogs(); // a dead player has no station window; the server ends it too
		// play the death animation (one-shot: it runs then holds its final frame) and drop every in-flight intent
		// so the body holds still - no queued path, no queued/held attack, no held pickup, no lingering flinch.
		m_player.start_action(game::entity_action::dying);
		m_path.clear();
		m_path_index = 0;
		m_has_move_goal = false;
		m_mouse_held = false;
		m_right_held = false;
		m_pickup_held = false;
		m_pending_attack_id = 0;
		m_pending_interact_id = 0; // a dying click-to-talk intent dies with us
		set_pending_object_use(0, pending_use_dead); // ...and a walk-to-use one (the server ends an open object window itself)
		m_strike_object_id = 0; // HB-0645: and any resource strike
		m_attack_target_id = 0;
		m_swing_busy_seconds = 0.0;
		m_player_flinch_seconds = 0.0;
		m_server_stagger_seconds = 0.0; // ...and no movement hold outlives the body (HB-0354)
		m_move_hold_seconds = 0.0;
		m_last_action_gate = move_gate::none;
		m_timed_reject_retries = 0;
		// Dying breaks the wind-up (IS-0011); dropped inline so the dying pose is not overwritten.
		m_server_cast_seconds = 0.0;
		m_cast_lock_seconds = 0.0;
		end_charge_output();
		m_say.clear_cast(m_player.id()); // the announcement is wind-up chrome and goes with it
		disarm_spell();
		// the "You have died" window: its Revive button is the way back (or leaving the world, which auto-revives
		// at the next login).
		m_dialogs.open(dialog_id::revive);
		hb::log::info("local player died - awaiting revive");
	}

	void in_game_screen::mark_local_player_revived()
	{
		if (!m_player_dead)
		{
			return; // idempotent: a re-broadcast status and the warp path can both report the same revive
		}
		m_player_dead = false;
		// Stand the body back up; start_rest() lets the stance decide the pose.
		m_player.start_rest();
		// Close the death window and any standing resurrection offer (the server clears it silently).
		m_dialogs.close_by_id(dialog_id::revive);
		m_dialogs.close_by_id(dialog_id::resurrect_offer);
		hb::log::info("local player revived in place - dead state cleared by the server's status");
	}

	void in_game_screen::revive_character()
	{
		if (!m_player_dead)
		{
			return;
		}
		// ask the server to revive us at the home-town spawn. The authoritative warp home clears m_player_dead and
		// closes the window (apply_warp); nothing changes locally until it arrives.
		send_revive_request();
	}

	void in_game_screen::send_revive_request()
	{
		if (!m_networked)
		{
			return; // revive is a server action; a local test has no server to warp us home
		}
		hb::shared::net::revive_request request;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_resurrect_answer(bool accept)
	{
		if (!m_networked)
		{
			return; // the raise is a server action; a local test has nobody to answer
		}
		// The answer names no offer: the server holds one per dead player and drops an answer to none.
		hb::shared::net::resurrect_answer answer;
		answer.accept = accept ? 1 : 0;
		m_connection.queue(answer.serialize());
	}

	void in_game_screen::handle_resurrect_offer(const hb::shared::net::resurrect_offer& offer)
	{
		// A second offer replaces the first, as on the server; one path for first and replacement.
		m_dialogs.open(dialog_id::resurrect_offer);
		if (auto* prompt = m_dialogs.find_as<resurrect_offer_dialog>(dialog_id::resurrect_offer))
		{
			prompt->set_offer(offer.caster_name, offer.caster_id, offer.expires_ms, m_context);
		}
		hb::log::info("resurrection offered by {} ({}), {} ms to answer", offer.caster_name, offer.caster_id,
		              offer.expires_ms);
	}

	void in_game_screen::advance_world_clock(double step_seconds)
	{
		// Advance the sky phase by phase, since day and night run at their own rates; the night segment
		// 0.75 -> 1.0 -> 0.25 is walked unwrapped as 0.75 -> 1.25, as the server walks it.
		double remaining = step_seconds;
		int walk = clock_phase_walk_limit;
		while (remaining > 0.0 && walk-- > 0)
		{
			const bool in_day = game::is_day_phase(m_sky_time01);
			const double phase_seconds = in_day ? m_sky_day_seconds : m_sky_night_seconds;
			if (phase_seconds <= 0.0)
			{
				// No pace for this phase: hold rather than invent a rate; the next push corrects it.
				break;
			}
			const double rate = (in_day ? game::day_phase_span : game::night_phase_span) / phase_seconds;
			// Where this phase ends, unwrapped; each boundary belongs to the phase it opens.
			const double phase_end = in_day ? game::day_phase_end
			                                : (m_sky_time01 >= game::day_phase_end
			                                       ? clock_full_cycle + game::day_phase_start
			                                       : game::day_phase_start);
			const double distance = phase_end - m_sky_time01;
			const double step = remaining * rate;
			if (step < distance)
			{
				m_sky_time01 += step;
				remaining = 0.0;
			}
			else
			{
				// land exactly on the boundary and carry the leftover REAL time into the next phase, where
				// it is spent at that phase's own rate
				m_sky_time01 = phase_end;
				remaining -= distance / rate;
			}
			m_sky_time01 = clock_wrapped(m_sky_time01);
		}
		// The correction owed to the last push, handed over linearly across its window.
		if (m_sky_correction_seconds > 0.0)
		{
			const double slice = std::min(step_seconds, m_sky_correction_seconds);
			const double applied = m_sky_time_correction * (slice / m_sky_correction_seconds);
			m_sky_time_correction -= applied;
			m_sky_correction_seconds -= slice;
			m_sky_time01 = clock_wrapped(m_sky_time01 + applied);
			if (m_sky_correction_seconds <= 0.0)
			{
				m_sky_time_correction = 0.0;
				m_sky_correction_seconds = 0.0;
			}
		}
	}

	void in_game_screen::apply_world_clock(std::uint16_t time_scaled, std::uint16_t day_seconds,
	                                       std::uint16_t night_seconds)
	{
#ifdef DEF_CLAUDE_TESTING
		if (m_agent_sky_time_override)
		{
			return; // a frozen testing sky ignores the server's clock until set_time_of_day "off"
		}
#endif
		const double authoritative = time_scaled / game::clock_time_scale_max;
		// a pace we have never been told is a clock that has never run locally, so there is no drift to
		// ease - the first push simply says what time it is
		const bool had_pace = m_sky_day_seconds > 0.0 || m_sky_night_seconds > 0.0;
		m_sky_day_seconds = day_seconds;
		m_sky_night_seconds = night_seconds;
		// the disagreement, measured the only way two points on a circle can be
		const double delta = clock_shortest_delta(m_sky_time01, authoritative);
		// converted to REAL seconds through the rate of the phase the CLIENT believes it is in - that is
		// the phase whose pacing produced the disagreement, so it is the rate the disagreement is worth
		const bool in_day = game::is_day_phase(m_sky_time01);
		const double phase_seconds = in_day ? m_sky_day_seconds : m_sky_night_seconds;
		const double phase_span = in_day ? game::day_phase_span : game::night_phase_span;
		const double drift_seconds =
			phase_seconds > 0.0 ? std::abs(delta) * phase_seconds / phase_span : 0.0;
		// A phase disagreement always snaps: pacing against the wrong duration would grow the error.
		const bool phase_disagrees = game::is_day_phase(authoritative) != in_day;
		const bool resync = !had_pace || phase_disagrees || phase_seconds <= 0.0
		    || drift_seconds >= clock_resync_seconds;
		if (resync)
		{
			if (had_pace && drift_seconds >= clock_resync_seconds)
			{
				hb::log::debug("sky: clock resync, t {:.4f} -> {:.4f} ({:.1f}s of world time)", m_sky_time01,
				               authoritative, drift_seconds);
			}
			m_sky_time01 = authoritative;
			m_sky_time_correction = 0.0;
			m_sky_correction_seconds = 0.0;
			return;
		}
		// drift: ease onto the server's value over the window. Replaces any correction still in flight -
		// that one was aimed at an older truth, and this push is the newer one.
		m_sky_time_correction = delta;
		m_sky_correction_seconds = clock_correction_seconds;
	}

	void in_game_screen::apply_pending_weather_for_current_map()
	{
		// map_weather rides the warp's flush, so the destination is usually cached already.
		const auto it = m_pending_weather_by_map.find(m_map_name);
		if (it == m_pending_weather_by_map.end())
		{
			// nothing yet for this map: no snow until its first push, which snaps in
			m_snow_falls = false;
			set_snow_target(0.0, true);
			m_snow_depth_known = false;
			return;
		}
		m_sky_clouds01 = it->second.clouds / weather_level_max;
		m_sky_weather01 = it->second.weather / weather_level_max;
		m_snow_falls = it->second.snow_falls;
		set_snow_target(it->second.snow_depth / weather_level_max, true);
	}

	void in_game_screen::update(double step_seconds)
	{
		// The frame's cursor pick, resolved once here for everything downstream.
		update_cursor_pick();
		// HB-0642: the item tooltip judges a cast-on-attack spell's gate against these
		m_context.wearer_intelligence = m_stats.attributes[stat_intelligence_index];
		m_context.wearer_spirit = m_stats.attributes[attribute_spirit];
		m_context.wearer_level = m_vitals.level;
		m_context.wearer_int_gate_waived = m_spell_int_requirement_ignored;
		// HB-0775: and an item's Requires rows judge the full stats, the full-swing figure the slowest percent
		m_context.wearer_requirement_stats = own_full_stats();
		m_context.wearer_full_swing_slowest_pct = m_full_swing_slowest_pct;
		m_context.weapon_poison_tick_ms = m_weapon_poison_tick_ms;
		// The audio listener rides the camera centre; hearing range follows the view's larger half-extent.
		const double view_half_extent_tiles =
			std::max(m_camera.view_width(), m_camera.view_height()) / 2.0 / tile_pixels;
		m_context.audio.set_listener(m_camera.center_x(), m_camera.center_y(), view_half_extent_tiles);
		update_footstep_sounds(); // fires on animation-frame transitions, so it must run every frame
		// The action bar's top is the windows' drag floor; set per frame since the bar's height follows its scale.
		m_dialogs.set_drag_floor(hud_scale_rect(hud_bar_rect()).y);
		m_dialogs.update(step_seconds, m_context);
		m_npc_bar.update(step_seconds); // typewriter reveal + caret clock + live localization refresh
		// The status row's hover dwell and countdowns, aged here every frame rather than in the draw.
		m_status_icons.update(step_seconds, m_status_icon_hover);
		update_mail_pulse(step_seconds); // HB-0793: the minimap envelope's breath clock
		// HB-0423: the hovered action-bar cell's hint, shown once the cursor has rested on it
		// none under a modal, a window or item drag, or a held cell press: the empty candidate restarts the dwell, so
		// a window opened by the press never inherits a timed-out hint
		const bool hint_blocked = hud_hints_blocked();
		m_hud_action_hint.set_candidate(m_hud_action_hover >= 0 && !hint_blocked
		                                    ? hud_action_hint_ids[static_cast<std::size_t>(m_hud_action_hover)]
		                                    : std::string_view{});
		m_hud_action_hint.update(step_seconds);
		m_chat.set_casting(is_charging_spell()); // HB-0494: the scrim stands down during a wind-up
		m_chat.set_hidden_by_dialog(m_dialogs.is_open(dialog_id::chat)); // the top-left block yields to the chat dialog
		m_chat.update(step_seconds);    // line ages, the scrollbar's hover fade, the local send cooldown
		m_say.update(step_seconds);     // the overhead lines: ages the live one, then puts the next queued up
		// gentle brightness "breathe" for the action-bar Character button while stat points are unspent (mirrors
		// the Level-Up button pulse in the sheet); ~1.7s period, m_hud_pulse rides 0..1.
		constexpr double pulse_speed = 3.6; // rad/s
		m_hud_pulse_phase += step_seconds * pulse_speed;
		m_hud_pulse = 0.5 + 0.5 * std::sin(m_hud_pulse_phase);
		// Advance the altitude wobble and the world clock, which runs here and is only corrected by pushes.
		m_light.advance(step_seconds);
		m_light.set_light_tone(m_context.graphics.light_tone_choice); // Graphics > Light tone, live
		advance_world_clock(step_seconds);
#ifdef DEF_CLAUDE_TESTING
		debug_sky_watch(); // the Debug tab's time-of-day slider holds or releases the override below
		if (m_agent_sky_time_override)
		{
			m_sky_time01 = *m_agent_sky_time_override; // set_time_of_day: the lighting holds this t
		}
		object_editor_watch();
		teleport_editor_watch();
		grass_look_watch(step_seconds); // HB-0823
		snow_look_watch(step_seconds);  // HB-0905
#endif
		m_ambient_life_seconds += step_seconds;  // the tree wind / firefly clock
		note_tree_sway_setting();
		m_set_shadow_trail.prune(m_ambient_life_seconds);
		advance_bubble(step_seconds);            // HB-0342: the see-through bubble's fade and box
		m_status_aura_seconds += step_seconds;   // the ONE clock every status aura on screen takes its frame from
		m_puffs.update(m_status_aura_seconds);   // on the same clock, so puffs retire and draw by one reading
		if (m_map_light == map_environment::map_light::indoor)
		{
			m_light.set_time_of_day(light_default_time, 0.0);
		}
		else if (m_map_light == map_environment::map_light::dungeon)
		{
			m_light.set_time_of_day(light_night_time, 0.0);
		}
		else
		{
			const double time = m_sky_time01;
			const double wobble = light_default_wobble;
			m_light.set_time_of_day(time, wobble);
		}
		// the weather: the server's per-map levels (map_weather pushes), with the same shelter rule -
		// anywhere without a sky (indoor buildings, underground night maps) sees no clouds or rain
		if (m_map_light == map_environment::map_light::cycle)
		{
			const double clouds = m_sky_clouds01;
			double weather = m_sky_weather01;
#ifdef DEF_CLAUDE_TESTING
			// HB-0905: Settings > Debug's precipitation slider overrides the server's level while above 0
			if (m_context.game.debug_precipitation > 0.0f)
			{
				weather = m_context.game.debug_precipitation;
			}
#endif
			m_weather.set_levels(clouds, weather);
		}
		else
		{
			m_weather.set_levels(0.0, 0.0);
		}
		advance_snow_depth(step_seconds); // HB-0905: the server's depth, glided
		// HB-0905: the season's precipitation falls as snow; the flakes glint against the ground snow's light
		// Indoor and dungeon maps have no sky, so no snow falls there.
		const bool snow_falls_here = m_snow_falls && m_map_light == map_environment::map_light::cycle;
		m_weather.set_snowfall(snow_falls_here);
		if (m_weather.snowing())
		{
			m_weather.load_flake_art(m_context.target, m_context.archives);
			m_weather.set_snow_intensity(m_context.graphics.snow_intensity);
			double theta = 0.0;
			bool sun = true;
			snow_light(theta, sun);
			m_weather.set_snow_light(theta, sun);
		}
		m_weather.set_view(m_camera.view_width(), m_camera.view_height());
		m_weather.set_view_origin(m_camera.to_world_x(0), m_camera.to_world_y(0));
		m_weather.set_day_strength(m_light.time_strength()); // warm day shadows, blue night ones
		m_weather.update(step_seconds, rain_ground_probe());
		// The ambiance bed rides the server clock, the weather layers the current map's precipitation.
		const weather_system::flash_light ambient_flash = m_weather.current_flash_light();
		ambient_director::ambient_inputs ambient_in{};
		ambient_in.sky_time01 = m_sky_time01;
		// Outdoor uses the visual weather; indoor the raw server value, so indoor rain is heard, not shown.
		ambient_in.weather01 = (m_map_light == map_environment::map_light::cycle) ? m_weather.weather01()
		                                                                          : m_sky_weather01;
		ambient_in.snowing = snow_falls_here; // snow falls silently: no rain bed (PM, 2026-12-08)
		ambient_in.map_kind = m_map_light;
		ambient_in.flash_active = ambient_flash.strength > 0.0; // a lit flash; a rising edge schedules a strike
		ambient_in.flash_x = ambient_flash.world_x;
		ambient_in.flash_y = ambient_flash.world_y;
		ambient_in.listener_x = m_camera.center_x();
		ambient_in.listener_y = m_camera.center_y();
		m_ambient.update(step_seconds, ambient_in, m_context.audio);
		m_effects.update(step_seconds); // advance + retire any live effect-preview instances
		m_spells.update(step_seconds);  // advance + retire any in-flight spell projectiles
		// HB-0794: subscribe to the statistics pushes only while the Statistics tab shows (before the feed below)
		const auto* statistics_sheet = m_dialogs.find_as<character_sheet_dialog>(dialog_id::character_sheet);
		reconcile_statistics_subscription(statistics_sheet != nullptr && statistics_sheet->statistics_tab_open());
		// feed the open Character window the live appearance + equipped items each frame.
		if (auto* sheet = m_dialogs.find_as<character_sheet_dialog>(dialog_id::character_sheet))
		{
			sheet->set_look(m_player.look());
			sheet->set_items(m_equipped_items);
			// the live banner: our character name, the real faction label (e.g. "Traveler" - no faction state yet),
			// and the current map + tile coordinates.
			sheet->set_identity(m_character, faction_label(m_player.get_faction(), true, m_player.get_engagement(),
			                                               m_player.is_criminal()));
			sheet->set_location(localized_map_name(), m_player.tile_x(), m_player.tile_y());
			character_sheet_dialog::sheet_stats sheet_stats{};
			sheet_stats.level = m_vitals.level;
			sheet_stats.exp = m_vitals.experience;
			sheet_stats.exp_next = m_vitals.experience_next;
			sheet_stats.hp = m_vitals.hp;
			sheet_stats.max_hp = m_vitals.max_hp;
			sheet_stats.mp = m_vitals.mp;
			sheet_stats.max_mp = m_vitals.max_mp;
			sheet_stats.sp = m_vitals.sp;
			sheet_stats.max_sp = m_vitals.max_sp;
			sheet_stats.attributes = m_stats.attributes;
			// HB-0776: the Character rows show base + worn bonuses (the Attributes tab keeps the base it edits)
			const game::requirement_stats full = own_full_stats();
			sheet_stats.full_attributes = {full.strength, full.vitality, full.dexterity, full.intelligence,
			                               full.magic,    full.spirit,   full.agility};
			sheet_stats.unspent_points = m_stats.unspent_points;
			// combat-scaling inputs so the sheet can derive the potential Damage range (bare-hand/weapon roll scaled
			// by STR) and cap the STR ramp - the same formula the server rolls
			sheet_stats.stat_base = hb::shared::net::character_stat_base;
			sheet_stats.stat_cap = m_stats.cap;
			sheet_stats.stat_total_max = m_stats.total_max;
			sheet_stats.hand_damage_floor = m_stats.hand_damage_floor;
			sheet_stats.hand_str_per_damage_side = m_stats.hand_str_per_damage_side;
			sheet_stats.str_damage_ppm_per_point = m_stats.str_damage_ppm_per_point;
			// HB-0840: Agile's haste shortens the full swing first, as the own swing is predicted
			sheet_stats.attack_swing_ms =
				game::hasted_swing_ms(m_stats.attack_swing_ms, own_swing_haste_pct(), m_attack_swing_floor_ms);
			// the server's profile: every worn, unbroken copy's flat damage (only weapons admit it)
			sheet_stats.weapon_damage_bonus =
				worn_effect_total(m_context.content, m_equipped_items, game::item_effect::weapon_damage_bonus);
			sheet_stats.weapon_dice_sides =
				worn_effect_total(m_context.content, m_equipped_items, game::item_effect::weapon_damage_dice_sides);
			sheet_stats.swing_slow_pct = own_swing_slow_pct(); // recomputed each frame: weapon or STR changes show at once
			// HB-0770: the resolve numbers come from the server's combat_stats push
			sheet_stats.hit_ratio = m_combat_stats.hit_ratio;
			sheet_stats.dodge = m_combat_stats.dodge;
			for (std::size_t i = 0; i < sheet_stats.defense.size(); ++i)
			{
				sheet_stats.defense[i] = m_combat_stats.defense[i];
			}
			sheet_stats.defense_average = m_combat_stats.defense_average;
			sheet_stats.defense_roll_min_pct = m_combat_stats.defense_roll_min_pct;
			sheet_stats.defense_flat_cap_pct = m_combat_stats.defense_flat_cap_pct;
			sheet_stats.physical_absorb_pct = m_combat_stats.physical_absorb_pct;
			sheet_stats.block_chance_pct = m_combat_stats.block_chance_pct;
			sheet_stats.critical_flat = m_combat_stats.critical_flat;
			sheet_stats.critical_damage_pct = m_combat_stats.critical_damage_pct;
			sheet->set_stats(sheet_stats);
			// HB-0645: the Professions tab rebuilds only when the roster, its names or the learned skills moved
			const std::uint64_t professions_roster = m_context.content.generation_of(
				{hb::shared::net::cache_resource::professions, hb::shared::net::cache_resource::loc_profession});
			sheet->set_professions(m_context.content, m_profession_skills,
			                       professions_roster + m_profession_skills_revision);
			sheet->set_statistics(m_statistics_received ? &m_statistics : nullptr, m_statistics_revision);
			// Time played syncs server -> client once per login (display only; nothing goes back to the server)
			const std::uint64_t statistics_now_ms = server_now_ms();
			if (m_statistics_received && !m_statistics_clock.set && statistics_now_ms != 0)
			{
				m_statistics_clock = statistics_view::anchor_from(m_statistics, statistics_now_ms);
			}
			sheet->set_statistics_clock(m_statistics_clock, statistics_now_ms, m_statistics_received_ms, m_map_id);
		}
		// feed the open Skills window the roster + the character's masteries; it rebuilds only when either moved
		if (auto* skills = m_dialogs.find_as<skills_dialog>(dialog_id::skills))
		{
			const std::uint64_t roster = m_context.content.generation_of(
				{hb::shared::net::cache_resource::masteries, hb::shared::net::cache_resource::loc_mastery});
			skills->set_masteries(m_context.content, m_character_masteries, roster + m_character_masteries_revision);
		}
		// feed the open inventory window the live bag items + wearer sex each frame (it is a dialog now; its
		// double-click timer counts down in its own update via the manager).
		// a held item that left the bag (consumed, dropped, sold) is let go (HB-0834)
		if (bag_reservations& held = m_dialogs.broker().reservations(); !held.empty())
		{
			held.release_absent([this](std::uint64_t row_id) { return find_owned_item_by_row_id(row_id) != nullptr; });
		}
		if (auto* inv = m_dialogs.find_as<inventory_dialog>(dialog_id::inventory))
		{
			inv->set_items(m_owned_items);
			inv->set_wearer_sex(m_player.look().sex);
		}
		// feed the open Shop window the live wallet + read-outs each frame (the stock and buy-back lists are
		// event-fed by shop_open / shop_state; affordability tints and the Repair-All total track the wallet).
		if (auto* shop = m_dialogs.find_as<shop_dialog>(dialog_id::shop))
		{
			shop->set_wearer_sex(m_player.look().sex);
			shop->set_gold(m_player_gold);
			shop->set_repair_all_cost(m_repair_all_cost);
			shop->set_rates(m_shop_rates);
			shop->set_skip_sell_confirm(m_context.game.shop_skip_sell_confirm);
		}
		else if (m_shop_npc_ucid != 0)
		{
			// The user closed the shop window: leave the keeper. Server ends clear the ucid first.
			send_npc_leave_request(m_shop_npc_ucid);
			clear_shop_state();
		}
		// HB-0896: the warehouse follows the shop - the live sex for the icons; a window the user closed leaves the keeper
		if (auto* warehouse = m_dialogs.find_as<warehouse_dialog>(dialog_id::warehouse))
		{
			warehouse->set_wearer_sex(m_player.look().sex);
			// a bag opened over the warehouse goes beside it: the player stores by double-clicking bag items
			dialog* bag = m_dialogs.find(dialog_id::inventory);
			if (bag != nullptr && !m_bag_was_open_for_warehouse)
			{
				bag->place_clear_of(warehouse->drawn_bounds(m_context), m_context);
			}
			m_bag_was_open_for_warehouse = bag != nullptr;
		}
		else if (m_warehouse_npc_ucid != 0)
		{
			send_npc_leave_request(m_warehouse_npc_ucid);
			close_warehouse();
		}
		// HB-0629: the path window closed (the X, Escape, or a result): leave the NPC. Server ends clear the ucid first.
		if (m_path_npc_ucid != 0 && !m_dialogs.is_open(dialog_id::path_choice))
		{
			send_npc_leave_request(m_path_npc_ucid);
			m_path_npc_ucid = 0;
		}
		// The user closed a studying book: leave the teacher (magic-shop.md 5c.1).
		if (m_spell_shop_npc_ucid != 0 && !m_dialogs.is_open(dialog_id::spell_book))
		{
			send_npc_leave_request(m_spell_shop_npc_ucid);
			end_spell_study(true);
		}
		// Reconcile the minimap's open state with the setting; the single place the toggle takes effect.
		bool want_minimap = m_context.game.show_minimap && !m_minimap.is_empty();
#ifdef DEF_CLAUDE_TESTING
		want_minimap = want_minimap && !m_agent_minimap_closed;
#endif
		if (want_minimap != m_dialogs.is_open(dialog_id::minimap))
		{
			want_minimap ? m_dialogs.open(dialog_id::minimap) : m_dialogs.close_by_id(dialog_id::minimap);
		}
		// feed the minimap window the live facing each step; render() feeds the position (feed_map_windows_player)
		if (auto* mm = m_dialogs.find_as<minimap_dialog>(dialog_id::minimap))
		{
			mm->set_facing(static_cast<int>(m_player.facing()));
		}
		// feed the open big map the live facing / map name each step (it draws the same LOD pyramid)
		if (auto* bm = m_dialogs.find_as<bigmap_dialog>(dialog_id::big_map))
		{
			bm->set_facing(static_cast<int>(m_player.facing()));
			bm->set_map_name(localized_map_name());
		}
		// the spawned player is a live entity: advance its animation clock so it idles like
		// any other entity. (Movement/input and the camera arrive with the full game loop.)
		// HB-0775: a slow swing's longer wind-up, over its hasted full swing (HB-0840)
		advance_player(m_player, m_own_swing_slow_pct, m_own_swing_seconds, step_seconds);
		// The swing busy window: the swing plus a recovery hold, then the stance's stand pose.
		m_player_flinch_seconds = std::max(0.0, m_player_flinch_seconds - step_seconds); // stagger timer (move lock)
		m_cast_lock_seconds = std::max(0.0, m_cast_lock_seconds - step_seconds); // spell cast hold (stationary lock)
		// The local wind-up's backstop for a cast that never resolves (a refusal, a disconnect).
		if (m_server_cast_seconds > 0.0)
		{
			m_server_cast_seconds = std::max(0.0, m_server_cast_seconds - step_seconds);
			if (m_server_cast_seconds <= 0.0)
			{
				// Dropped, not stopped: the circle and the voice finish on their own (spells.md 4.82).
				m_charge_effect = invalid_effect_handle;
				m_charge_voice = invalid_voice_handle;
				if (!m_player_dead)
				{
					m_player.start_rest();
				}
				aim_held_press_at_ready(); // HB-0447: a press still held picks its tile now
			}
		}
		send_deferred_arm(); // HB-0447: a cast asked for mid-step starts once the step lands
		// Remote wind-ups run for their server-named cast_ms; this owns only the pose and the state.
		for (auto& [object_id, remote] : m_remote_entities)
		{
			if (remote.charge_seconds_left <= 0.0)
			{
				continue;
			}
			remote.charge_seconds_left = std::max(0.0, remote.charge_seconds_left - step_seconds);
			if (remote.charge_seconds_left <= 0.0 && remote.sim != nullptr && !remote.dead)
			{
				remote.sim->start_rest();
				remote.charge_effect = invalid_effect_handle; // paced to the window: it is finishing on its own
			}
		}
		// age the remembered beat schedules and retire the ones no hit can still refer to
		for (resolved_cast& cast : m_resolved_casts)
		{
			cast.age_seconds += step_seconds;
		}
		std::erase_if(m_resolved_casts, [](const resolved_cast& cast)
		{ return cast.age_seconds >= spell_cast_memory_seconds; });
		// the book's source changed - a spell was learned, or a resource its rows read was delivered/refreshed
		{
			using resource = hb::shared::net::cache_resource;
			const std::uint64_t book_sources = m_context.content.generation_of(
				{resource::spells, resource::items, resource::creatures, resource::status_effects, resource::loc_spell,
				 resource::loc_item, resource::loc_creature, resource::loc_status, resource::loc_effect});
			if (m_spell_book_dirty || book_sources != m_spell_cache_generation)
			{
				m_spell_cache_generation = book_sources;
				refresh_spell_book();
			}
		}
		// HB-0757: the tile-flag rows arrived or changed: refill the plane
		if (m_context.content.generation_of({hb::shared::net::cache_resource::map_tile_flags}) !=
		    m_tile_flag_cache_generation)
		{
			apply_server_tile_flags();
		}
		// the footprint cache arrived or changed under the streamed objects: re-block them from the fresh rows
		if (m_context.content.generation_of({hb::shared::net::cache_resource::object_footprints}) !=
		    m_footprint_cache_generation)
		{
			refresh_object_footprints();
#ifdef DEF_CLAUDE_TESTING
			push_footprint_view(); // the Object Editor's tile count follows the fresh rows
#endif
		}
		m_pickup_cooldown_seconds = std::max(0.0, m_pickup_cooldown_seconds - step_seconds); // pickup anti-spam
		m_status_feed.update(step_seconds); // the status lines' ages, slides and fades (HB-0480)
		m_pending_pickup_seconds = std::max(0.0, m_pending_pickup_seconds - step_seconds);
		if (m_pending_pickup_seconds <= 0.0)
		{
			m_pending_pickup_item_id = 0; // no snapshot proved it in time: the pickup was refused or lost
		}
		for (pending_purchase& purchase : m_pending_purchases)
		{
			purchase.seconds -= step_seconds;
		}
		std::erase_if(m_pending_purchases, [](const pending_purchase& purchase) { return purchase.seconds <= 0.0; });
		m_pending_drop_seconds = std::max(0.0, m_pending_drop_seconds - step_seconds);
		if (m_pending_drop_seconds <= 0.0)
		{
			m_pending_drop_sound_row_id = 0; // no snapshot proved it in time: the drop was refused or lost
		}
		m_last_use_seconds = std::max(0.0, m_last_use_seconds - step_seconds);
		for (pending_use_gulp& use : m_pending_use_gulps)
		{
			use.seconds -= step_seconds;
		}
		std::erase_if(m_pending_use_gulps, [](const pending_use_gulp& use) { return use.seconds <= 0.0; });
		// A held button's action follows the cursor; right takes priority when both are down.
		if (m_right_held)
		{
			update_held_right_action();
		}
		else if (m_left_held)
		{
			update_held_left_action();
		}
		if (m_pickup_held)
		{
			begin_pickup(); // self-gates on cooldown / busy; drains the tile's stack while the button is held
		}
		m_grab_anim_timer += step_seconds; // grab-hand cursor animation clock (wraps every two frame intervals)
		if (m_grab_anim_timer >= grab_anim_frame_interval * 2.0)
		{
			m_grab_anim_timer -= grab_anim_frame_interval * 2.0;
		}
		m_interaction_indicator_timer =
			std::fmod(m_interaction_indicator_timer + step_seconds, interaction_indicator_cycle_seconds);
		// Ground labels: toggle mode flips on a clean Alt tap only, never on an Alt+click.
		const bool alt_now = m_context.alt_down;
		if (alt_now && !m_prev_alt_down)
		{
			m_alt_click_since_press = false; // Alt just pressed: start watching for a click during the hold
		}
		if (m_context.game.ground_names != ground_names_mode::toggle)
		{
			m_ground_names_toggled = false; // hold mode (or any non-toggle): the latch is dormant / reset
		}
		else if (!alt_now && m_prev_alt_down && !m_alt_click_since_press)
		{
			m_ground_names_toggled = !m_ground_names_toggled; // a clean Alt tap flips the labels
		}
		m_prev_alt_down = alt_now;

		// ease the vital bars toward their true fill so HP/MP/SP/hunger slide rather than snap on a hit/heal
		{
			const std::array<int, vital_bar_count> cur{m_vitals.hp, m_vitals.mp, m_vitals.sp, m_vitals.hunger};
			const std::array<int, vital_bar_count> max{m_vitals.max_hp, m_vitals.max_mp, m_vitals.max_sp,
			                                           m_vitals.max_hunger};
			for (std::size_t i = 0; i < vital_bar_count; ++i)
			{
				const double target =
					max[i] > 0 ? std::clamp(static_cast<double>(cur[i]) / max[i], 0.0, 1.0) : 0.0;
				ease_bar_fill(m_vital_fill[i], target, step_seconds);
			}
			update_exp_fill(step_seconds);
		}
		report_health(); // every path that moves hp lands here once a frame
		if (m_swing_busy_seconds > 0.0)
		{
			m_swing_busy_seconds = std::max(0.0, m_swing_busy_seconds - step_seconds);
			if (m_swing_busy_seconds <= 0.0 && !m_player.is_moving())
			{
				const auto act = static_cast<game::entity_action>(m_player.action());
				// a finished swing, hit-flinch, OR pickup settles back into the stance's stand pose
				if (act == game::entity_action::attack_peace || act == game::entity_action::attack_combat ||
				    act == game::entity_action::bow_attack || act == game::entity_action::hit ||
				    act == game::entity_action::pickup)
				{
					m_player.start_rest(); // settle into the current stance's stand pose (stance-aware)
				}
			}
		}

		// Dash afterimage: capture while sliding in, collapse fast from the down-strike on.
		const auto collapse_oldest = [&]()
		{
			m_ghost_collapse_timer += step_seconds;
			if (m_ghost_collapse_timer >= ghost_collapse_interval_seconds && !m_ghost_trail.empty())
			{
				m_ghost_collapse_timer = 0.0;
				m_ghost_trail.erase(m_ghost_trail.begin());
			}
		};
		if (m_player.is_lunging() && m_player.animation_step() < dash_strike_frame)
		{
			// still sliding in (pre-strike): capture the moving pose
			m_ghost_capture_timer += step_seconds;
			m_ghost_collapse_timer = 0.0; // hold the collapse until the strike
			if (m_ghost_capture_timer >= ghost_capture_interval_seconds)
			{
				m_ghost_capture_timer = 0.0;
				const world_point p = entity_render_center(m_player, 0.0, tile_pixels);
				// only capture if the player actually moved since the last sample (so the trail spans the slide)
				const bool moved = m_ghost_trail.empty() ||
				                   std::abs(p.x - m_ghost_trail.back().world_x) > ghost_capture_min_move_pixels ||
				                   std::abs(p.y - m_ghost_trail.back().world_y) > ghost_capture_min_move_pixels;
				if (moved)
				{
					m_ghost_trail.push_back({p.x, p.y, m_player.action(), m_player.animation_frame()});
					if (m_ghost_trail.size() > ghost_max_samples)
					{
						m_ghost_trail.erase(m_ghost_trail.begin());
					}
				}
			}
		}
		else if (!m_ghost_trail.empty())
		{
			// reached the down-strike (or the lunge ended): collapse the trail fast into the player
			m_ghost_capture_timer = ghost_capture_interval_seconds; // next lunge captures immediately on start
			collapse_oldest();
		}
		// pets follow their owners' actions on their own clocks (HB-0437)
		update_pets(step_seconds);
		// remote entities run the same clock so their slides and animations stay smooth between updates
		for (auto& remote : m_remote_entities)
		{
			if (remote.second.is_creature)
			{
				remote.second.sim->advance(step_seconds);
			}
			else
			{
				advance_player(*remote.second.sim, remote.second.swing_slow_pct, swing_seconds_of(remote.second),
				               step_seconds); // HB-0775, over the hasted swing (HB-0840)
			}
			// a slain creature's corpse fades out once the server retired it (entity_vanished started the fade)
			if (remote.second.fade_elapsed >= 0.0)
			{
				remote.second.fade_elapsed += step_seconds;
				continue; // a corpse neither chases the swing-recovery below nor needs anything else
			}
			// A finished one-shot returns an entity to standing (players too); a corpse holds its last frame.
			if (!remote.second.sim->is_moving() && remote.second.sim->action_finished())
			{
				if (remote.second.is_creature)
				{
					const auto act = static_cast<game::creature_action>(remote.second.sim->action());
					if (act == game::creature_action::attack || act == game::creature_action::hit)
					{
						remote.second.sim->start_action(
							static_cast<std::uint8_t>(game::creature_action::stand));
					}
				}
				else
				{
					const auto act = static_cast<game::entity_action>(remote.second.sim->action());
					const bool one_shot_over = act == game::entity_action::attack_peace ||
					                           act == game::entity_action::attack_combat ||
					                           act == game::entity_action::bow_attack ||
					                           act == game::entity_action::hit ||
					                           act == game::entity_action::pickup;
					const bool revived = act == game::entity_action::dying && !remote.second.dead;
					if (one_shot_over || revived)
					{
						// start_rest(), not a forced peace stand: the remote's own combat stance decides the
						// pose it settles into (entity_status_changed keeps that stance current)
						remote.second.sim->start_rest();
					}
				}
			}
		}
		// retire corpses whose fade-out has completed (separate pass: cannot erase during the range-for above)
		std::erase_if(m_remote_entities, [](const auto& entry)
		{
			return entry.second.fade_elapsed >= corpse_fade_seconds;
		});

		// Fire a queued attack once settled, in reach and not mid-swing.
		if (m_pending_attack_id != 0)
		{
			const auto found = m_remote_entities.find(m_pending_attack_id);
			if (found == m_remote_entities.end() || !attackable_target(found->second))
			{
				// target gone, dead, or no longer attackable - a non-hostile one the moment Ctrl comes up (HB-0378),
				// the same frame the cursor stops offering the attack
				m_pending_attack_id = 0;
			}
			else
			{
				if (m_pending_attack_type == attack_type_critical && !critical_strike_held())
				{
					m_pending_attack_type = attack_type_basic; // HB-0424: the last critical went while walking in
				}
				if (!m_player.is_moving() && m_swing_busy_seconds <= 0.0)
				{
					// melee reach, or the bow's shared ranged rule (HB-0375)
					if (attack_in_reach(*found->second.sim, m_pending_attack_type))
					{
						// a bow comes into range mid-approach: stop where we stand and shoot
						m_path.clear();
						m_path_index = 0;
						m_has_move_goal = false;
						begin_attack(m_pending_attack_id, m_pending_attack_type);
						m_pending_attack_id = 0;
					}
					else if (m_path_index >= m_path.size() && !m_has_move_goal)
					{
						m_pending_attack_id = 0; // arrived as close as we could but still not in reach: give up
					}
				}
			}
		}

		// Fire a queued talk once in conversation range, and stop walking.
		if (m_pending_interact_id != 0)
		{
			const auto found = m_remote_entities.find(m_pending_interact_id);
			if (found == m_remote_entities.end() || !npc_interactable(found->second))
			{
				m_pending_interact_id = 0; // target gone or no longer talkable
			}
			else
			{
				const int reach = game::chebyshev_distance(m_player.tile_x(), m_player.tile_y(),
				                                           found->second.sim->tile_x(),
				                                           found->second.sim->tile_y());
				if (!m_player.is_moving())
				{
					if (reach <= game::npc_interaction_range_tiles)
					{
#ifdef DEF_CLAUDE_TESTING
						agent_walk_hint("in_range");
#endif
						m_path.clear();
						m_path_index = 0;
						m_has_move_goal = false;
						send_npc_interact_request(m_pending_interact_id);
						m_pending_interact_id = 0;
					}
					else if (m_path_index >= m_path.size() && !m_has_move_goal)
					{
						m_pending_interact_id = 0; // walked as close as possible but still out of range: give up
					}
				}
			}
		}
		update_pending_object_use();
		update_object_strike(); // HB-0645: walk to a struck node, then swing while the button is held
		update_object_depletion(step_seconds);
		tick_placed_objects(step_seconds); // HB-0660: the placed objects' clocks
		refresh_cooking_view(step_seconds); // HB-0661: the open station's bag counts, craft and despawn clock
		refresh_alchemy_view(step_seconds); // HB-0834: the open cauldron's bag counts, brew clock and probe debounce
		update_jail_timer(step_seconds);    // HB-0767: the own jail countdown
		update_fishing(step_seconds);       // HB-0715: the rod's disarm checks, the bobbers and their clocks
		update_herb_gathering(step_seconds); // HB-0815: the held "you stop gathering" line
		update_object_loops();              // HB-0715: the object_sounds.json loops in hearing range


		// Hold-to-attack: the next swing as soon as the player is ready.
		if (m_attack_target_id != 0 && m_pending_attack_id == 0)
		{
			const auto found = m_remote_entities.find(m_attack_target_id);
			if (found == m_remote_entities.end() || !attackable_target(found->second))
			{
				m_attack_target_id = 0; // target gone, dead, or no longer attackable
			}
			else
			{
				if (attack_in_reach(*found->second.sim, m_attack_target_type) && !m_player.is_moving() &&
				    m_swing_busy_seconds <= 0.0)
				{
					begin_attack(m_attack_target_id, m_attack_target_type);
				}
			}
		}

		// arrows release and land first, so a landing's impact joins the queue below this same frame (HB-0375)
		update_arrow_shots(step_seconds);
		// the recoil sounds already scheduled count down first, so a recoil the loop below starts begins next frame
		update_recoil_sounds(step_seconds);

		update_pending_swing_effects(step_seconds);
		// impact-synced damage numbers: count each scheduled number down and spawn it when the swing's strike
		// lands, anchored to the target's CURRENT head (it may have shifted a tile during the wind-up)
		for (auto it = m_pending_impacts.begin(); it != m_pending_impacts.end();)
		{
			it->remaining_seconds -= step_seconds;
			if (it->remaining_seconds > 0.0)
			{
				++it;
				continue;
			}
			game::entity* target = nullptr;
			bool target_is_creature = false;
			bool target_dead = false;
			if (it->target_id == m_player.id())
			{
				target = &m_player;
				target_dead = m_player_dead;
			}
			else
			{
				const auto found = m_remote_entities.find(it->target_id);
				if (found != m_remote_entities.end())
				{
					target = found->second.sim.get();
					target_is_creature = found->second.is_creature;
					target_dead = found->second.dead;
				}
			}
			if (target != nullptr)
			{
				const world_point foot = entity_render_center(*target, 0.0, tile_pixels);
				// the KIND picks the mask: a player anchored through the creature masks fell back to a fixed
				// -32 (or measured some other creature's art), so the number appeared at a guessed height
				const double head_y = foot.y + m_hitmask.silhouette_top(*target, !target_is_creature);
				// Two anchors (user, 2026-09-06): damage above the head, a heal at the pool position (render centre).
				const double readout_y = it->is_heal ? foot.y : head_y;
				// only a blow the local player dealt or took reads out a number (see the queue site); the
				// flinch below is deliberately NOT gated, so a bystander still sees the target recoil
				if (it->show_number)
				{
					// A spell impact takes the spell readout (from_spell, never the element: 0 is Magic, 4.73b);
					// a label or a splash forces it too, since the melee readout knows neither.
					if (it->evade != evade_source::none)
					{
						spawn_evade_word(*it, foot.x, readout_y);
					}
					else if (it->from_spell || it->splash || !it->label.empty())
					{
						spawn_spell_number(it->target_id, it->amount, foot.x, readout_y, it->from_spell,
						                   it->element, it->label, it->is_heal, it->splash);
					}
					else
					{
						spawn_damage_number(it->target_id, it->amount, foot.x, readout_y, it->is_heal);
					}
				}
				// Flinch at the impact, never a dead target; spells that did no damage cleared `flinch` at the
				// producer.
				if (!target_dead && it->flinch)
				{
					if (target_is_creature)
					{
						target->start_action(static_cast<std::uint8_t>(game::creature_action::hit));
					}
					else if (target->start_action(static_cast<std::uint8_t>(game::entity_action::hit)) &&
					         target == &m_player)
					{
						m_player_flinch_seconds = m_player.action_duration(m_player.action());
						m_swing_busy_seconds = m_player_flinch_seconds; // also blocks attacks during the flinch
					}
					// ...and its sounds restart with it: a spell's recoil schedules the thud and the voice, and any recoil
					// drops what the target's previous one had still to play (restart_recoil_sounds).
					restart_recoil_sounds(*target, target_is_creature, it->hit_sounds);
					if (it->voice_after_flinch)
					{
						// after the restart, which would drop it: only the voice is left to play
						const double gap = (recoil_voice_frame - recoil_thud_frame) *
						                   recoil_frame_seconds(*target, target_is_creature);
						m_pending_hit_sounds.push_back(pending_hit_sounds{it->target_id, 0.0, gap, true});
					}
				}
			}
			else if (it->on_object)
			{
				land_object_impact(*it);
			}
			it = m_pending_impacts.erase(it);
		}
		update_damage_numbers(step_seconds); // age + retire the floating combat numbers
		m_critical_static.advance(step_seconds); // HB-0365: strikes count down to their impact, crackle, retire
		// The status key audit runs when the status catalog arrives or changes, not at world entry.
		if (m_status_key_audit_generation !=
		    m_context.content.generation_of({hb::shared::net::cache_resource::status_effects}))
		{
			audit_status_key_bindings();
		}
		// Advance the status overlay fades (spells.md 4.47) once per frame for every entity.
		for (auto& remote : m_remote_entities)
		{
			// ONE CALL PER LAYER (status_body_layer, spells.md 4.76): the winning treatment, then the veil over it
			advance_status_overlay(remote.second.statuses, remote.second.statuses_revision,
			                       remote.second.statuses_received_at, status_body_layer::treatment, remote.second.dead,
			                       remote.second.status_fade, step_seconds);
			advance_status_overlay(remote.second.statuses, remote.second.statuses_revision,
			                       remote.second.statuses_received_at, status_body_layer::veil, remote.second.dead,
			                       remote.second.status_veil_fade, step_seconds);
		}
		// The agent preview replaces only the local body's resolution, on its own layer only.
		for (const status_body_layer layer : {status_body_layer::treatment, status_body_layer::veil})
		{
			status_overlay_fade& fade =
				layer == status_body_layer::veil ? m_player_status_veil_fade : m_player_status_fade;
#ifdef DEF_CLAUDE_TESTING
			if (m_agent_preview_overlay != nullptr && m_agent_preview_overlay->layer() == layer)
			{
				advance_status_preview(fade, step_seconds);
				continue;
			}
#endif
			advance_status_overlay(m_player_statuses, m_player_statuses_revision, m_player_statuses_received_at,
			                       layer, m_player_dead, fade, step_seconds);
		}
		// count down the brief "Shadows: <mode>" label shown after the 'o' toggle
		if (m_shadow_label_seconds > 0.0)
		{
			m_shadow_label_seconds = std::max(0.0, m_shadow_label_seconds - step_seconds);
		}
		if (m_released_destination.has_value())
		{
			m_released_destination_seconds -= step_seconds;
			if (m_released_destination_seconds <= 0.0)
			{
				m_released_destination.reset(); // its warp never came: the cast was lost to a refusal or a drop
			}
		}
#ifdef DEF_CLAUDE_TESTING
		// Apply the dev view-state (zoom, free cam, minimap LOD) from game_settings, once per change.
		if (std::abs(m_context.game.debug_camera_zoom - m_camera_zoom) > 0.001f)
		{
			apply_camera_zoom(m_context.game.debug_camera_zoom);
		}
		if (m_context.game.debug_free_cam != m_free_cam)
		{
			m_free_cam = m_context.game.debug_free_cam;
			if (m_free_cam)
			{
				m_camera.set_free_position(m_camera.center_x(), m_camera.center_y());
			}
			else
			{
				m_camera.follow(m_player);
			}
		}
		if (!m_minimap.is_empty() && m_context.game.debug_minimap_zoom != static_cast<int>(m_minimap.zoom()))
		{
			m_minimap.set_zoom(static_cast<minimap_zoom>(
				std::clamp(m_context.game.debug_minimap_zoom, 0, static_cast<int>(minimap_zoom::zoomed_in))));
			m_context.game.debug_minimap_zoom = static_cast<int>(m_minimap.zoom()); // reconcile to the applied mode
		}
#endif
		// Neither a pre-spawn failure nor a post-spawn drop has anything left to simulate: the world/warp/
		// click-to-move updates below all assume a live connection and an entered player.
		if (m_phase == phase::failed || m_phase == phase::disconnected)
		{
			return;
		}

		// The teleport fade: swap maps at the fade-out midpoint; movement is locked throughout.
		if (m_warp_fade == warp_fade::out)
		{
			m_warp_fade_seconds += step_seconds;
			if (m_warp_fade_seconds >= warp_fade_out_seconds)
			{
				apply_warp(m_pending_warp); // swap maps hidden behind full black
				m_warp_fade = warp_fade::in;
				m_warp_fade_seconds = 0.0;
			}
		}
		else if (m_warp_fade == warp_fade::in)
		{
			m_warp_fade_seconds += step_seconds;
			if (m_warp_fade_seconds >= warp_fade_in_seconds)
			{
				m_warp_fade = warp_fade::none;
			}
		}

		// Walk the path; a held button re-paths toward the cursor; right-hold faces it. Skipped while warping.
#ifdef DEF_CLAUDE_TESTING
		agent_walk_watch(); // before this frame's step, so it settles what the last one left (a warp fade included)
#endif
		const bool modal_up = m_dialogs.has_modal();
		if (modal_up && !m_modal_was_up)
		{
			end_held_move();
		}
		m_modal_was_up = modal_up;
		update_move_hold(step_seconds); // HB-0354: this frame's swing / cast edge, before any step is decided
		if (m_phase == phase::entered && m_warp_fade == warp_fade::none)
		{
			advance_along_path();

			// a held button waits out a gated stretch, then re-paths at once (no second click, HB-0354)
			if (m_mouse_held && !m_right_held && movement_gate() != move_gate::none)
			{
				m_repath_timer_seconds = repath_interval_seconds;
			}
			// continuous move while the LEFT button is held - but a held right button (a stop command) wins,
			// so we never re-issue movement while the player is being told to stop/turn.
			else if (m_mouse_held && !m_right_held)
			{
				m_repath_timer_seconds += step_seconds;
				if (m_repath_timer_seconds >= repath_interval_seconds)
				{
					m_repath_timer_seconds = 0.0;
					// Mirror first, then compare with the goal, which is already mirrored.
					const game::tile_coord cursor =
						illusion_mirror_goal(tile_at_screen(m_context.mouse_x, m_context.mouse_y));
					// reuse the current path when the goal tile is unchanged (cheap; the full prefix-splice
					// optimization is deferred - see decisions.md)
					if (!m_has_move_goal || cursor.x != m_move_goal.x || cursor.y != m_move_goal.y)
					{
						issue_move_to(cursor.x, cursor.y);
					}
					// HB-0400: a gated press's ring shows with its first walk; later re-paths while held show none
					if (m_tap_ring_owed && walk_ordered_to(cursor))
					{
						m_tap_ring_owed = false;
						spawn_tap_ring(m_context.mouse_x, m_context.mouse_y);
					}
				}
			}

			// Right-hold faces the cursor only while stopped and not engaging a target.
			if (m_right_held && !m_player.is_moving() && m_attack_target_id == 0 && m_strike_object_id == 0)
			{
				m_facing_timer_seconds += step_seconds;
				if (m_facing_timer_seconds >= facing_throttle_seconds)
				{
					m_facing_timer_seconds = 0.0;
					face_cursor(m_context.mouse_x, m_context.mouse_y);
				}
			}
		}
	}

	template <typename layer_player>
	void in_game_screen::draw_layer_lights(renderer& target, const layer_player& layer,
	                                       effect_player::light_tier tier, bool depth_lit_wanted,
	                                       int depth_view_tile_y, bool pools)
	{
		// HB-0884: with no pools, the core tier is all pool, and the spill tier keeps only the art
		if (!pools && tier == effect_player::light_tier::core)
		{
			return;
		}
		for (std::size_t index = 0; index < layer.world_sprite_count(); ++index)
		{
			// HB-0884: a spell layer still waiting out its start_delay draws nothing, so it opens no depth scope either
			if constexpr (requires { layer.world_sprite_started(index); })
			{
				if (!layer.world_sprite_started(index))
				{
					continue;
				}
			}
			if (pools)
			{
				double anchor_x = 0.0;
				double anchor_y = 0.0;
				layer.world_sprite_anchor(index, anchor_x, anchor_y);
				const bool depth_lit =
					depth_lit_wanted
					&& target.begin_depth_lit(
						static_cast<float>(depth_row_biased(anchor_y / tile_pixels, depth_view_tile_y)),
						pool_depth_softness);
				layer.draw_world_light(index, target, m_camera, tier);
				if (depth_lit)
				{
					target.end_depth_lit();
				}
			}
			if (tier == effect_player::light_tier::spill && layer.world_sprite_emits_light(index))
			{
				layer.draw_world_sprite(index, target, m_camera);
			}
		}
	}

	void in_game_screen::render(renderer& target)
	{
		// real time since the last render, for the camera's framerate-independent eased follow. Clamped so
		// a stall (debugger break, window drag) does not fling the view across the map in one frame.
		const auto render_time = std::chrono::steady_clock::now();
		double frame_seconds = m_has_render_time
		                           ? std::chrono::duration<double>(render_time - m_last_render_time).count()
		                           : 0.0;
		frame_seconds = std::min(frame_seconds, 0.1);
		m_last_render_time = render_time;
		m_has_render_time = true;
		update_fps_counter(frame_seconds);

		// a drop keeps the last in-world view on screen, frozen, under the connection-lost notice
		const bool world_shown = m_phase == phase::entered || m_phase == phase::disconnected;
		target.clear(world_shown ? world_void_color : ui_colors::status_screen_fill);
		font& body = m_context.font_regular;

		if (world_shown)
		{
#ifdef DEF_CLAUDE_TESTING
			m_agent_world_frame_drawn = m_agent_world_frame_drawn || (m_phase == phase::entered && m_map_ready);
#endif
			[[maybe_unused]] std::size_t tiles_drawn = 0;
			// The map windows scroll with the glide, sampled at the same instant as the camera below.
			feed_map_windows_player(m_context.interpolation_alpha * simulation_step_seconds);

#ifdef DEF_CLAUDE_TESTING
			if (m_context.game.debug_overview)
			{
				// the whole map zoomed to fit - a perf stress view; the entity and grid are skipped
				tiles_drawn = draw_map_overview(target);
			}
			else
#endif
			{
#ifdef DEF_CLAUDE_TESTING
				// HB-0349: the in-world render split into consecutive sections for the frame-time recorder
				frame_lap lap;
#endif
				// Advance the eased camera follow at the interpolated instant.
				const double extra_seconds = m_context.interpolation_alpha * simulation_step_seconds;
				m_camera.update(extra_seconds, frame_seconds);

				// The world draws into an off-screen layer, composited at the camera's sub-pixel shift; the UI never
				// does.
				target.begin_world_layer(m_camera.view_width(), m_camera.view_height());
				target.clear(world_void_color);

				// layer order: ground tiles -> [object shadows] -> objects + characters.
				if (m_map_ready)
				{
					tiles_drawn = draw_map(target);
					// HB-0714: the water ripples the ground alone; sprites, shadows and the light all land over it
					if (m_context.graphics.animated_water)
					{
						if (!m_water.is_loaded())
						{
							// turned on mid-map: the rocky tiles' art is read now, past the load's trim. The
							// decode is the player's own choice, so it is scoped as a load, not reported as a hitch
							const tile_sheet_load_scope load_scope;
							m_context.world.ensure_water_table(m_context.archives);
							m_water.reset(m_map, m_context.world.tiles, m_context.world.water_table);
							m_context.world.tiles.trim();
						}
						const bool water_shown = m_water.prepare(target, m_camera.origin_x(), m_camera.origin_y(),
						                                         m_camera.view_width(), m_camera.view_height(),
						                                         frame_seconds);
#ifdef DEF_CLAUDE_TESTING
						lap.split(frame_section::render_map);
#endif
						// HB-0721: the fish layer, drawn before the pass that adds it under the surface
						const float fish_gain = step_and_draw_fish(target, water_shown, frame_seconds);
#ifdef DEF_CLAUDE_TESTING
						lap.split(frame_section::render_fish);
#endif
						if (water_shown)
						{
							m_water.draw(target, fish_gain, m_weather.rain01()); // HB-0727: drops on the water
						}
					}
					else if (m_water.is_loaded())
					{
						m_water.clear(); // turned off: the chunk cache is freed
						m_fish.clear();
					}
					// HB-0715: the bobbers float on the rippled water, under every sprite and lit like the ground
					draw_fishing(target);
				}
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_map);
#endif
				// HB-0742: the grass under the view is swayed now, and its ground copied and tinted before anything
				// stands on it; the blades themselves draw after the sprites
				prepare_grass(target, frame_seconds);
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_grass);
#endif
				// HB-0905: the ground snow over the ground and its tint, under every object and sprite, lit with them
				draw_snow(target);
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_snow);
#endif
				// HB-0803: the ground-layer objects lie on the ground and its tint, under every mark, splash and sprite
				draw_ground_layer_objects(target, extra_seconds);
				// HB-0348: the teleport motes (and the aim patch's smoke) move on here; it draws once the occluder stamp exists
				if (m_map_ready)
				{
					update_teleport_smoke(target, frame_seconds);
				}
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_smoke);
				if (m_map_ready && m_context.game.debug_path)
				{
					draw_path_debug(target); // planned-path overlay sits on the ground, beneath objects
				}
				// HB-0755: with an object picked in the Object Editor the tints move in front of the objects (below)
				if (m_map_ready && m_context.game.debug_tints && !object_editor_selected())
				{
					draw_tile_tints(target); // teleport/object/non-walkable tints, on the ground beneath objects
				}
#endif
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_map);
#endif
				// HB-0747: with grass live, effect art waits for the blades so it draws over them; it needs the depth cut
				m_effects_after_grass = m_grass_live && target.walk_behind_available();
				// Rain splashes lie at tile level, under the sprites (after the grass when it waits); streaks sort into
				// the sprite pass.
				m_weather.set_view_origin(m_camera.to_world_x(0), m_camera.to_world_y(0));
				if (!m_effects_after_grass)
				{
					m_weather.draw_ground_splashes(target);
				}
				// Gate the depth stamp on the machine capability (depth_lit_available), not only the setting.
				const bool depth_lit_wanted = m_context.game.debug_depth_lit && target.depth_lit_available();
				// HB-0400: the walk clicks' tap rings glow the same by day and night, so they draw after the lighting
				// pass, masked by the depth stamp; with no depth compare they lie here, under every sprite, and dim
				// (after the grass, under every stamped sprite, when the effects wait for it)
				m_tap_marker.set_enabled(m_context.graphics.tap_marker);
				m_tap_marker.update(frame_seconds);
				const bool taps_on_ground = m_map_ready && !depth_lit_wanted;
				const bool taps_after_grass = taps_on_ground && m_effects_after_grass;
				if (taps_on_ground && !m_effects_after_grass)
				{
					m_tap_marker.draw(target, m_camera.origin_x(), m_camera.origin_y(), false);
				}
				// One depth-sorted pass for objects, entities and effects, over a shadow field laid first.
				// The light field is built here from values computed once and shared with the light layer.
				const double sky_keep = 1.0 - m_weather.ambient_gloom();
				const color sun_fill = m_light.sun_fill_color(sky_keep);
				const color moon_fill = m_light.moon_fill_color(sky_keep);
				const color focus_light = m_light.focus_light_color();
				const world_point focus_center = entity_render_center(m_player, extra_seconds, tile_pixels);
				// Every emitter is declared to the controller first; the field and the light layer both read that list.
				m_lights.begin_frame();
				m_lights.push({.shape = light_shape::fill, .tint = sun_fill});
				m_lights.push({.shape = light_shape::fill, .tint = moon_fill});
				// The player's focus light is artificial; its exemptions are declared by its flags.
				m_lights.push({.world_x = focus_center.x,
				               .world_y = focus_center.y,
				               .shape = light_shape::radial,
				               .radius = light_focus_radius,
				               .radius_y = light_focus_radius_y,
				               .tint = focus_light,
				               .produces_shadows = false,
				               .occludable = false,
				               .weather_dimmed = false,
				               .hard_edged = false});
				gather_fixture_lights(extra_seconds); // the authored lamps: objects, then tiles and map spots
				// The same interpolated instant the bugs are drawn at.
				gather_firefly_lights(extra_seconds);
				// HB-0348: each teleport mote's small pool on the ground beneath it
				if (m_map_ready)
				{
					m_teleport_smoke.gather_lights(m_lights, m_camera.origin_x(), m_camera.origin_y(),
					                               m_camera.view_width(), m_camera.view_height());
					m_destination_aim.smoke().gather_lights(m_lights, m_camera.origin_x(), m_camera.origin_y(),
					                                        m_camera.view_width(), m_camera.view_height());
				}
				// A TREATED BODY'S OWN LIGHT - berserk shining through the night. Declared here with every other
				// emitter so the light layer below draws it like a lamp (see gather_status_lights).
				gather_status_lights(extra_seconds);
				gather_worn_glow_lights(extra_seconds); // HB-0869: worn glows and the ability aura
				gather_pet_lights(extra_seconds); // a lit pet's pool under it (HB-0437)
				// HB-0365: a critical strike's crackle lights the ground under its path, at the bodies' live feet
				m_critical_static.begin_frame_counts();
				track_critical_statics(extra_seconds);
				m_critical_static.gather_lights(m_lights);
				// The weather's lightning strike authors its light (effects.md 10c, lighting-rework.md 1a). Snow shows no
				// lightning; the strike still runs unseen so its thunder is heard (user, 2026-12-08: "No lightning when
				// snowing, thunder is fine but no lightning").
				if (const auto flash = m_weather.current_flash_light(); flash.strength > 0.0 && !m_weather.snowing())
				{
					const int strike_row = static_cast<int>(std::floor(flash.world_y / tile_pixels));
					const int strike_column = static_cast<int>(std::floor(flash.world_x / tile_pixels));
					const std::span<const world_point> channel = m_weather.strike_path();
					const double strike_height = strike_height_of(channel);
					// The wash: everything lifts, with real height so the flash throws shadows.
					light_emitter wash;
					wash.world_x = flash.world_x;
					wash.world_y = flash.world_y;
					wash.height = strike_height;
					wash.depth_tile_y = strike_row;
					wash.depth_tile_x = strike_column;
					wash.shape = light_shape::radial;
					wash.radius = flash.radius_x;
					wash.radius_y = flash.radius_y; // the strike authors its own ellipse; do not re-derive it
					wash.tint = lightning_strike_tint;
					wash.intensity = static_cast<float>(flash.strength * lightning_wash_gain);
					m_lights.push(wash);
					// The bolt itself: the path declared twice, wide and soft then narrow and fierce; no art needed.
					if (channel.size() >= 2)
					{
						light_emitter glow;
						glow.world_x = flash.world_x;
						glow.world_y = flash.world_y;
						// No height: nothing reads it for a channel emitter.
						glow.depth_tile_y = strike_row;
						glow.depth_tile_x = strike_column;
						glow.shape = light_shape::path;
						glow.radius = lightning_channel_glow_half_width;
						glow.tint = lightning_strike_tint;
						glow.intensity = static_cast<float>(flash.strength * lightning_channel_glow_gain);
						m_lights.set_path(glow, channel);
						m_lights.push(glow);
						// the core rides the SAME points - it is the same bolt seen at its centre, not a second
						// one, so any drift between the two would show as a glow with its bolt beside it
						light_emitter core = glow;
						core.radius = lightning_channel_core_half_width;
						core.intensity = static_cast<float>(flash.strength * lightning_channel_core_gain);
						m_lights.set_path(core, channel);
						m_lights.push(core);
					}
				}
				// Effect lights through the same contract (lighting-rework.md 1a). The lit tally feeds the perf overlay
				// and compiles out with it.
#ifdef DEF_CLAUDE_TESTING
				m_last_lit_effects = 0;
#endif
				// HB-0884: "No Effect Light Pools" gathers none of the three; their art still lights itself below
				const bool effect_pools = !m_context.graphics.no_effect_light_pools;
				const std::size_t lit_effects = effect_pools ? m_effects.world_sprite_count() : 0;
				const std::size_t lit_auras = effect_pools ? m_ability_auras.world_sprite_count() : 0;
				const std::size_t lit_spells = effect_pools ? m_spells.world_sprite_count() : 0;
				for (std::size_t index = 0; index < lit_effects; ++index)
				{
					light_emitter emitter;
					if (m_effects.world_sprite_light(index, emitter))
					{
						m_lights.push(emitter);
#ifdef DEF_CLAUDE_TESTING
						++m_last_lit_effects;
#endif
					}
				}
				// HB-0869: the wearers' ability auras, lit by their effects.json blocks like any effect
				for (std::size_t index = 0; index < lit_auras; ++index)
				{
					light_emitter emitter;
					if (m_ability_auras.world_sprite_light(index, emitter))
					{
						m_lights.push(emitter);
					}
				}
				// the same for a live SPELL layer: spell_player owns its own instances, and its layers are
				// what a cast actually puts on screen
				for (std::size_t index = 0; index < lit_spells; ++index)
				{
					if (!m_spells.world_sprite_started(index))
					{
						continue; // HB-0884: still waiting out its start_delay, so it lights nothing yet
					}
					light_emitter emitter;
					if (m_spells.world_sprite_light(index, emitter))
					{
						// A bolt lights along its channel; set_path before push, since push copies.
						if (const std::span<const world_point> path = m_spells.world_sprite_path(index);
						    !path.empty())
						{
							m_lights.set_path(emitter, path);
						}
						m_lights.push(emitter);
#ifdef DEF_CLAUDE_TESTING
						++m_last_lit_effects;
#endif
					}
				}
				m_lights.finish();

				// The cloud deck's shadow offset: one projection at the view centre, computed once for both passes.
				const world_point deck_centre{m_camera.to_world_x(m_camera.view_width() / 2),
				                              m_camera.to_world_y(m_camera.view_height() / 2)};
				const shadow_projection deck = m_light.projection_at(deck_centre.x, deck_centre.y);
				const auto deck_offset_x =
					static_cast<float>(deck.x_per_height * weather_system::cloud_altitude_pixels());
				const auto deck_offset_y =
					static_cast<float>(deck.y_per_height * weather_system::cloud_altitude_pixels());

#ifdef DEF_CLAUDE_TESTING
				// The light field is a debug instrument only (its one reader is the "light at player" read-out).
				m_light_field.begin(m_camera.to_world_x(0), m_camera.to_world_y(0), m_camera.view_width(),
				                    m_camera.view_height());
				for (const light_emitter& emitter : m_lights.emitters())
				{
					// Intensity folds into the tint; both consumers read colour only.
					if (emitter.shape == light_shape::fill)
					{
						m_light_field.add_fill(scaled_tint(emitter.tint, pool_intensity(emitter)));
					}
					else if (emitter.shape == light_shape::path)
					{
						// A path has no centre; the vestigial field abstains (lighting-rework.md 1c).
						continue;
					}
					else
					{
						// The same two radial tiers the layer draws; it does not apply a cone's angular mask or the
						// overdrive passes, so the debug number is approximate for those.
						const ground_light lit = ground_light_for(emitter);
						m_light_field.add_radial(emitter.world_x, emitter.world_y, emitter.radius,
						                         emitter.radius_y, lit.field_lit, 0.0, pool_field_power);
						if (lit.has_beam)
						{
							m_light_field.add_radial(emitter.world_x, emitter.world_y,
							                         emitter.radius * pool_beam_fraction,
							                         emitter.radius_y * pool_beam_fraction, lit.beam_lit,
							                         beam_plateau_for_rung(lit.beam_rung), pool_beam_power);
						}
					}
				}
#endif
				// The depth-sorted list is built once and read by the sprites and the shadow field.
				build_draw_items(extra_seconds);
				collect_grass_pressers(extra_seconds, frame_seconds);
				collect_snow_walkers(extra_seconds, frame_seconds);
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_items);
#endif
				// HB-0341: the occluder stamp BEFORE anything reads it - the light stamp and the sprite pass both test
				// characters against it. Nothing large in view, or no backend support: characters draw as before.
				m_walk_behind_live = false;
				if (!m_walk_behind_occluders.empty() && target.walk_behind_available() && target.begin_occluder_stamp())
				{
					draw_world_occluders(target);
					target.end_occluder_stamp();
				}
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_occluders);
#endif
				// HB-0342: which art fades around the local player, and whether it is hidden at all, before any draw
				prepare_bubble(target, extra_seconds);
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_bubble);
				journal_walk_behind(extra_seconds);
#endif
				// (depth_lit_wanted is decided at the ground pass above, where the tap rings first need it)
				// the depth OVERLAY draws the buffer itself, so it needs the pass run even on a backend where
				// no light could ever consume it - that is the whole point of being able to look at it.
				// HB-0742: the grass reads the stamp too (its depth test and the art its roots stay off)
				if (depth_lit_wanted || m_context.game.debug_depth_overlay || m_grass_live)
				{
					// Depth first, gated on the begin: a failed begin leaves the world target bound, and stamping onto
					// it would bleed row colours around the sprites.
					if (target.begin_depth_stamp())
					{
						draw_world_depth(target, extra_seconds);
						target.end_depth_stamp();
					}
					// HB-0398: the light shader's states are built with the stamp they read (map entry, or a
					// resize that recreated it), never by the first lit light of a fight
					if (depth_lit_wanted)
					{
						target.prewarm_depth_lit();
					}
				}
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_depth);
#endif
				// HB-0348: the teleport mote blooms (and the aim patch's haze and glow) on the ground, beneath every object and character.
				// HB-0355: each large object then has the tiles on or in front of its anchor row drawn again over its
				// own art, straight after it in the sorted pass (draw_teleport_smoke_over).
				m_teleport_smoke_tested = m_walk_behind_live && target.ground_depth_available();
				// HB-0747: after the grass instead, against the depth stamp, where the smoke shader can read it
				m_smoke_after_grass = m_effects_after_grass && target.ground_depth_available();
				if (m_map_ready && !m_smoke_after_grass)
				{
					m_teleport_smoke.draw_ground(target, m_camera.origin_x(), m_camera.origin_y(),
					                             m_camera.view_width(), m_camera.view_height());
					m_destination_aim.smoke().draw_ground(target, m_camera.origin_x(), m_camera.origin_y(),
					                                      m_camera.view_width(), m_camera.view_height());
				}
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_smoke);
#endif
				draw_world_sprites(target, extra_seconds);
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_sprites);
#endif
				// HB-0742: the blades over every sprite, each dropped where nearer art holds the depth stamp
				if (m_grass_live)
				{
					draw_player_mask(target, extra_seconds);
					// HB-0743: the player's stamp row (draw_world_depth's), for the body rules over the player mask
					const int view_tile_y = depth_view_tile_y();
					const double player_row = entity_render_center(m_player, extra_seconds, tile_pixels).y / tile_pixels;
					m_grass.draw_blades(target, view_tile_y, depth_tile_bias,
					                    static_cast<float>(depth_row_biased(player_row, view_tile_y)),
					                    m_context.graphics.grass_quality_choice);
				}
				if (m_effects_after_grass)
				{
					draw_effects_after_grass(target, extra_seconds, taps_after_grass);
				}
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_grass);
#endif
				draw_placement_ghost(target, extra_seconds);
#ifdef DEF_CLAUDE_TESTING
				draw_withheld_ghosts(target, extra_seconds);     // HB-0802: removed server objects, editor on
				draw_dev_placement_ghost(target, extra_seconds); // HB-0802: the armed card, or the object being moved
				lap.split(frame_section::render_sprites);
				journal_bubble();
#endif
				// The light field starts black; the sun and moon fills ADD to the old ambient (exact at noon and
				// midnight) and stay two draws so occlusion can mask them apart.
				target.begin_light_layer();
#ifdef DEF_CLAUDE_TESTING
				if (m_context.game.debug_legacy_ambient)
				{
					// The pre-inversion model: one flat fill over black is exactly the old clear.
					target.add_light_fill(m_light.legacy_ambient_color(sky_keep));
				}
				else
#endif
				{
					// the SAME two values the field took above, passed rather than recomputed
					target.add_light_fill(sun_fill);
					target.add_light_fill(moon_fill);
				}
				if (m_beam_ladder.empty())
				{
					// one bake per rung on the first night frame - the beam's plateau is per emitter and
					// cannot ride as a uniform without a fragment shader, so the curve is quantised
					m_soft_glow = make_glow(target, night_glow_texture_size, 0.0, pool_field_power);
					// the channel strip a PATH emitter rides: falloff across the width, flat along the length
					m_channel_glow = make_beam_glow(target, night_glow_texture_size);
					m_beam_ladder.reserve(beam_ladder_steps);
					for (int rung = 0; rung < beam_ladder_steps; ++rung)
					{
						m_beam_ladder.push_back(make_glow(target, night_glow_texture_size,
						                                  beam_plateau_for_rung(rung), pool_beam_power));
					}
				}
				// Cloud shadows land on the celestial fills only, so local lights draw after them at full strength;
				// either operator attenuates the sun and the moon together.
				m_weather.set_view_origin(m_camera.to_world_x(0), m_camera.to_world_y(0));
				// The A/B compares the operator only: occlude multiplies, off blends a shade with a colour floor.
				// The Debug clouds switch hides the deck itself, either operator (the weather still runs).
				if (m_context.game.debug_clouds)
				{
					if (m_context.game.debug_cloud_occlusion)
					{
						target.begin_shadow_mask();
						m_weather.draw_cloud_shadows(target, weather_system::cloud_mode::occlude, deck_offset_x,
						                             deck_offset_y);
						target.end_shadow_mask();
					}
					else
					{
						m_weather.draw_cloud_shadows(target, weather_system::cloud_mode::tint, deck_offset_x,
						                             deck_offset_y);
					}
				}
				// The sky's shadows land after the celestial fills and before local pools, via the mask scratch
				// so a caster is never darkened by its own shadow.
				target.begin_shadow_mask();
				draw_world_shadows(target, extra_seconds, celestial_shadow_source);
				target.end_shadow_mask();
				// The focus light goes after the clouds and outside the merge scratch, so nothing in the sky dims it.
				// Every radial emitter draws in one loop; the depth origin matches draw_world_depth's.
				const int depth_view_tile_y = this->depth_view_tile_y();
				{
					const rect glow_source{0, 0, night_glow_texture_size, night_glow_texture_size};
					const std::span<const light_emitter> pool_emitters = m_lights.emitters();
					for (std::size_t index = 0; index < pool_emitters.size(); ++index)
					{
						const light_emitter& emitter = pool_emitters[index];
						// A path lights along its line: one quad per segment, brightest on the axis.
						if (emitter.shape == light_shape::path)
						{
							// The spill share only; the excess over 1.0 is the over-expose tier's.
							draw_channel_light(target, emitter, std::min(pool_intensity(emitter), 1.0f));
							continue;
						}
						if (emitter.shape != light_shape::radial)
						{
							continue; // the fills went down above, before the clouds
						}
						const ground_light lit = ground_light_for(emitter);
						if ((lit.field_lit.r | lit.field_lit.g | lit.field_lit.b | lit.beam_lit.r
						     | lit.beam_lit.g | lit.beam_lit.b) == 0)
						{
							continue; // fully faded out - daytime for a lamp, or the focus light by day
						}
						// the pool breathes with the flame, smoothly - see pool_reach_scale
						const float reach = pool_reach_scale(emitter);
						const auto radius_x = static_cast<float>(emitter.radius) * reach;
						const auto radius_y = static_cast<float>(emitter.radius_y) * reach;
						const float glow_x = static_cast<float>(m_camera.to_screen_x(emitter.world_x));
						const float glow_y = static_cast<float>(m_camera.to_screen_y(emitter.world_y));
						// a pool wholly off view draws nothing here, and its own shadows only cut its own pool
						if (!light_box_in_view(glow_x, glow_y, radius_x * cone_quad_box_bound,
						                       radius_y * cone_quad_box_bound))
						{
							continue;
						}
						// Both tiers draw on the pool's ellipse. A lamp that casts shadows draws through the merge
						// scratch so its shadows remove only its own light.
						const bool lamp_casts = has_shadow_casters(static_cast<int>(index));
						if (lamp_casts)
						{
							target.begin_light_merge();
						}
						// Depth-aware: a sprite in front of the light blocks it. Only occludable emitters, and
						// only where the backend can compare (depth_lit_wanted, asked once per frame).
						const bool depth_lit =
							depth_lit_wanted && emitter.occludable
							&& target.begin_depth_lit(depth_row_of(emitter, depth_view_tile_y),
							                          pool_depth_softness);
						// A coned fitting: the quad rotates in ground space before foreshortening; one mask per tier.
						const texture* field_cone = cone_glow_for(target, emitter, cone_field_bucket);
						// null for either reason a beam mask is not wanted: no beam tier, or no cone at all -
						// and in the second case field_cone is null too, so the disc path takes the emitter
						const texture* beam_cone =
							lit.has_beam ? cone_glow_for(target, emitter, lit.beam_rung) : nullptr;
						if (field_cone != nullptr)
						{
							const double facing = emitter.cone_facing_degrees * radians_per_degree;
							const double cos_f = std::cos(facing);
							const double sin_f = std::sin(facing);
							// The ground square takes the emitter's own radius_y / radius aspect, matching the disc
							// path.
							const double ground_aspect = emitter.radius > 0.0
							                                 ? emitter.radius_y / emitter.radius
							                                 : static_cast<double>(light_ground_iso_ratio);
							// One tier's quad: a ground-space square rotated to the facing, then flattened; the mask is
							// per tier.
							const auto draw_cone_tier = [&](const texture& mask, double half, int passes,
							                                const color& tint)
							{
								const std::array<double, quad_corner_count> corner_x{-half, half, half, -half};
								const std::array<double, quad_corner_count> corner_y{-half, -half, half, half};
								quad_corners xs{};
								quad_corners ys{};
								for (std::size_t c = 0; c < quad_corner_count; ++c)
								{
									const double rx = corner_x[c] * cos_f - corner_y[c] * sin_f;
									const double ry = corner_x[c] * sin_f + corner_y[c] * cos_f;
									xs[c] = static_cast<float>(glow_x + rx);
									ys[c] = static_cast<float>(glow_y + ry * ground_aspect);
								}
								for (int pass = 0; pass < passes; ++pass)
								{
									target.draw_quad_additive(mask, glow_source, xs, ys, tint);
								}
							};
							draw_cone_tier(*field_cone, radius_x, lit.field_passes, lit.field_lit);
							// the emitter is coned in here, so this pointer is null exactly when there is no
							// beam tier - the same question `lit.has_beam` asked before the mask was per tier
							if (beam_cone != nullptr)
							{
								// The beam tier takes the cone too, through its own rung's curve, so only the angle
								// changes.
								draw_cone_tier(*beam_cone, radius_x * pool_beam_fraction, lit.beam_passes,
								               lit.beam_lit);
							}
						}
						else
						{
							// Field first, then the beam over it; each tier spent as whole passes so bright light keeps
							// its colour.
							for (int pass = 0; pass < lit.field_passes; ++pass)
							{
								target.draw_tinted_scaled_additive(*m_soft_glow, glow_source, glow_x - radius_x,
								                                   glow_y - radius_y, radius_x * 2.0f,
								                                   radius_y * 2.0f, lit.field_lit);
							}
							if (lit.has_beam)
							{
								const auto beam_x = static_cast<float>(radius_x * pool_beam_fraction);
								const auto beam_y = static_cast<float>(radius_y * pool_beam_fraction);
								for (int pass = 0; pass < lit.beam_passes; ++pass)
								{
									target.draw_tinted_scaled_additive(*m_beam_ladder[lit.beam_rung], glow_source,
									                                   glow_x - beam_x, glow_y - beam_y,
									                                   beam_x * 2.0f, beam_y * 2.0f,
									                                   lit.beam_lit);
								}
							}
						}
						if (depth_lit)
						{
							// closed before the shadow mask: those draws are not this light's own pool and
							// must not be run through its depth compare
							target.end_depth_lit();
						}
						if (lamp_casts)
						{
							// the mask composites onto the SCRATCH (the target this scope opened over), so
							// what it removes is this pool and nothing else
							target.begin_shadow_mask();
							draw_world_shadows(target, extra_seconds, static_cast<int>(index));
							target.end_shadow_mask();
							target.end_light_merge();
						}
					}
				}
				// HB-0411: the aim patch's own soft, moving glow, added into the light layer for the night.
				// HB-0355: the open ground takes it all; a large object only the light of the tiles on or in front of
				// its anchor row, over its own art.
				if (m_map_ready)
				{
					ground_depth open;
					const bool masked = teleport_ground_depth(target, ground_cover::open, open);
					m_destination_aim.smoke().draw_light_glow(target, m_camera.origin_x(), m_camera.origin_y(),
					                                          m_camera.view_width(), m_camera.view_height(),
					                                          masked ? &open : nullptr);
					if (masked)
					{
						for (const walk_behind_occluder& occluder : m_walk_behind_occluders)
						{
							draw_teleport_smoke_over(target, occluder, true);
						}
					}
				}
				// Per-pixel effect light: each lit effect's lightmap, plus its art additively so night can't dim it.
				// Only the lightmap is depth-compared (the art's blend may not be additive): a known residual.
				draw_layer_lights(target, m_effects, effect_player::light_tier::spill, depth_lit_wanted,
				                  depth_view_tile_y, effect_pools);
				draw_layer_lights(target, m_spells, effect_player::light_tier::spill, depth_lit_wanted,
				                  depth_view_tile_y, effect_pools);
				draw_layer_lights(target, m_ability_auras, effect_player::light_tier::spill, depth_lit_wanted,
				                  depth_view_tile_y, effect_pools);
				// HB-0870: a worn glow lights as the piece itself - its footprint, one tint, pulsing as a whole
				const worn_glow_layer worn_glows{m_context.entities, m_camera};
				draw_layer_lights(target, worn_glows, effect_player::light_tier::spill, depth_lit_wanted,
				                  depth_view_tile_y, true);
				m_context.entities.clear_worn_glow_lights(); // drawn: a screen that skips the world draw cannot grow it
				// Every contributor above is an emitter in the one field (lighting-rework.md 1a), drawn additively.
				// The screen and max blends are dormant, kept for the field's possible merge (spells.md 4.79).
				target.end_light_layer();
				// Static electricity over the lit frame, before the over-expose layer, so it reads with the toggle off.
				draw_status_statics(target, extra_seconds, depth_lit_wanted, depth_view_tile_y);
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_lights);
#endif
				// HB-0365: the critical strikes' static, the same way: additive over the lit world, depth-compared
				draw_critical_statics(target, depth_lit_wanted, depth_view_tile_y);
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_strike_static);
#endif
				// HB-0400: the tap rings over the lit ground, every sprite pixel covering them through the depth stamp
				if (m_map_ready && depth_lit_wanted)
				{
					m_tap_marker.draw(target, m_camera.origin_x(), m_camera.origin_y(), true);
				}
				// The over-expose layer: anything exceeding a pixel's painted colour, added once at the end. Its toggle
				// also removes the sun/moon shafts, the channel cores and the effect cores, not just the buffer.
				const bool overexpose = m_context.game.debug_overexpose;
				if (overexpose)
				{
					target.begin_overexpose_layer();
					// Sun and moon shafts first on the layer: light scattered in the air, over whatever it crosses.
					{
						// The direction is the cloud deck offset itself; the strength comes from the day curve with the
						// moon's share, and is zero under no sky (only a `cycle` map has one).
						const bool map_has_sky = m_map_light == map_environment::map_light::cycle;
						const double day = m_light.time_strength();
						const auto sky_strength =
							map_has_sky
								? static_cast<float>(day + (1.0 - day) * weather_system::moon_shaft_share())
								: 0.0f;
						// the Debug switches: shafts alone, or with the clouds whose gaps they come through
						if (m_context.game.debug_light_shafts && m_context.game.debug_clouds)
						{
							m_weather.draw_light_shafts(target, deck_offset_x, deck_offset_y, sky_strength);
						}
					}
					// Every lit effect's core: only what level x gain puts past 1.0, depth-compared on the spill's row.
					draw_layer_lights(target, m_effects, effect_player::light_tier::core, depth_lit_wanted,
					                  depth_view_tile_y, effect_pools);
					draw_layer_lights(target, m_spells, effect_player::light_tier::core, depth_lit_wanted,
					                  depth_view_tile_y, effect_pools);
					draw_layer_lights(target, m_ability_auras, effect_player::light_tier::core, depth_lit_wanted,
					                  depth_view_tile_y, effect_pools);
					// Every channel's core: only what its intensity puts past 1.0.
					for (const light_emitter& emitter : m_lights.emitters())
					{
						if (emitter.shape == light_shape::path)
						{
							draw_channel_light(target, emitter, pool_intensity(emitter) - 1.0);
						}
					}
				}
				// The visible sources, over the composited world at the emitter's own height; soft glow for both tiers.
				if (m_soft_glow != nullptr)
				{
					const texture& core_glow = *m_soft_glow;
					const rect glow_source{0, 0, night_glow_texture_size, night_glow_texture_size};
					for (const light_emitter& emitter : m_lights.emitters())
					{
						if (!emitter.visible_source || emitter.intensity <= 0.0f)
						{
							continue;
						}
						// slide the tint toward white: a flame's centre reads hotter than its own colour,
						// and a purely tinted bloom looks like coloured paper rather than something burning
						const auto whiten = [](std::uint8_t channel)
						{
							return static_cast<std::uint8_t>(std::lround(
								channel + (channel_max_float - static_cast<float>(channel)) * source_core_whiten));
						};
						const float core_x =
							static_cast<float>(m_camera.to_screen_x(emitter.world_x + emitter.source_offset_x));
						const float core_y =
							static_cast<float>(m_camera.to_screen_y(emitter.world_y - emitter.height));
						// The halo radius is authored per fitting, falling back to the built-in.
						const float halo_radius = emitter.halo_radius > 0.0f ? emitter.halo_radius : source_halo_radius;
						const float bloom_reach = std::max(halo_radius, source_core_radius);
						if (!light_box_in_view(core_x, core_y, bloom_reach, bloom_reach))
						{
							continue; // the whole bloom is off view
						}
						// Decision 13: a sprite in front hides the flame, on every lamp - the pool's compare, at the
						// source's own row.
						const bool source_tested =
							depth_lit_wanted
							&& target.begin_depth_lit(source_depth_row_of(emitter, depth_view_tile_y),
							                          pool_depth_softness);
						const color core_tint{whiten(emitter.tint.r), whiten(emitter.tint.g),
						                      whiten(emitter.tint.b), opaque_alpha};
						// The halo first, under the core; circular, since it glows in the air.
						const auto halo_alpha = static_cast<std::uint8_t>(std::clamp<std::int32_t>(
							std::lround(source_halo_alpha * emitter.intensity * emitter.flicker_scale), 0,
							channel_max));
						if (halo_alpha > 0)
						{
							// The halo tint is authored per fitting, falling back to the flame's.
							const color halo_base =
								emitter.halo_tint.a > 0 ? emitter.halo_tint : emitter.tint;
							target.draw_tinted_scaled_additive(
								core_glow, glow_source, core_x - halo_radius, core_y - halo_radius,
								halo_radius * 2.0f, halo_radius * 2.0f,
								color{halo_base.r, halo_base.g, halo_base.b, halo_alpha});
						}
						// Whole additive passes plus the remainder: the centre blows white, the skirt stays tinted.
						// The core breathes with the flicker, as the pool does.
						double core_total =
							source_core_alpha * source_core_overdrive * emitter.intensity * emitter.flicker_scale;
						while (core_total > source_core_min_pass)
						{
							const auto pass = static_cast<std::uint8_t>(
								std::clamp<std::int32_t>(std::lround(core_total), 0, channel_max));
							target.draw_tinted_scaled_additive(
								core_glow, glow_source, core_x - source_core_radius,
								core_y - source_core_radius, source_core_radius * 2.0f,
								source_core_radius * 2.0f,
								color{core_tint.r, core_tint.g, core_tint.b, pass});
							core_total -= channel_max_double;
						}
						if (source_tested)
						{
							target.end_depth_lit();
						}
					}
				}
				// HB-0438: a pet's summon flash blooms over the lit scene, capped by day
				draw_pet_flash_blooms(target);
				// HB-0348: the teleport motes, additively over the lit world so the night cannot dim them
				if (m_map_ready)
				{
					m_teleport_smoke.draw_motes(target, m_camera.origin_x(), m_camera.origin_y(),
					                            m_camera.view_width(), m_camera.view_height());
					m_destination_aim.smoke().draw_motes(target, m_camera.origin_x(), m_camera.origin_y(),
					                                     m_camera.view_width(), m_camera.view_height());
				}
				if (overexpose)
				{
					target.end_overexpose_layer();
				}
#ifdef DEF_CLAUDE_TESTING
				if (m_map_ready && m_context.game.debug_grid)
				{
					draw_tile_grid(target);
				}
				// HB-0755: the same tint pass, moved (never doubled) in front of the objects and unlit while the Object
				// Editor has an object picked, so a footprint reads through the art; the editor never turns them on
				if (m_map_ready && object_editor_selected())
				{
					if (m_context.game.debug_tints)
					{
						draw_tile_tints(target);
					}
					draw_object_footprint_marks(target); // Footprint tab only: the type's tiles and its anchor
				}
				if (m_context.game.debug_light_overlay)
				{
					draw_light_overlay_world(target); // the ray toward the lamp + its ground marker, in-world
				}
				if (m_context.game.debug_depth_overlay)
				{
					target.debug_blit_depth(); // the stamp itself, over the world it describes
				}
				m_press_overlay.draw(target, m_grass, m_context.game.debug_press_overlay && m_grass_live);
#endif

#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_lights);
#endif
				draw_gm_tags(target, extra_seconds); // HB-0479: topmost in the world, under the say bubbles
				target.end_world_layer(static_cast<float>(m_camera.subpixel_x()),
				                       static_cast<float>(m_camera.subpixel_y()));
#ifdef DEF_CLAUDE_TESTING
				lap.split(frame_section::render_composite);
#endif

				// combat-feedback overlay (creature names + floating damage numbers) on top of the composited
				// world, drawn crisp in the UI layer (positioned from the world view via the camera)
				draw_interaction_indicators(target, extra_seconds);
				draw_entity_overlays(target, extra_seconds);
				// Alt-revealed ground-item name labels, in the same crisp UI overlay layer
				draw_ground_item_labels(target);
				draw_fishing_label(target); // HB-0715: the own bobber's hint, the same world label
				draw_jail_timer(target, extra_seconds); // HB-0767: the own jail countdown, the same world label

				// Say bubbles draw in the world pass, so the chrome clips them (chat_system.md, draw order).
				m_say.render(target, [this, extra_seconds](std::uint32_t speaker_id, float& center_x,
				                                           float& foot_y)
				{ return say_anchor(speaker_id, extra_seconds, center_x, foot_y); },
				             world_text_scale());
#ifdef DEF_CLAUDE_TESTING
				if (m_context.game.debug_object_ids || m_context.game.debug_object_editor)
				{
					draw_object_id_labels(target); // per-object display ids, same crisp UI overlay layer
				}
				draw_not_authored_labels(target); // HB-0802: every dev placement and override says so, editor on or not
				lap.split(frame_section::render_overlays);
#endif
			}
#ifdef DEF_CLAUDE_TESTING
			// the HUD's share: everything from here to the end of the in-world render
			frame_lap hud_lap;
#endif

#ifdef DEF_CLAUDE_TESTING
			m_last_tiles_drawn = tiles_drawn;
#endif

			// Only the transient shadow-mode label draws here, centred on the window.
			const int ui_w = m_context.target.ui_width();
			// brief shadow-mode label after the 'o' toggle (a shipping feature - the visual feedback for the
			// mode switch); it holds, then fades over the last shadow_label_fade_seconds
			if (m_shadow_label_seconds > 0.0)
			{
				const std::string_view shadow_text = shadow_mode_label(m_context.graphics.shadow);
				const double fade = std::clamp(m_shadow_label_seconds / shadow_label_fade_seconds, 0.0, 1.0);
				const auto alpha = static_cast<std::uint8_t>(std::lround(fade * channel_max_double));
				const color text = ui_colors::at_alpha(ui_colors::status_screen_title, alpha);
				const color shade = ui_colors::at_alpha(ui_colors::status_screen_label_shadow, alpha);
				const int label_x = (ui_w - body.measure_text(shadow_text)) / 2;
				body.draw_text_shadowed(target, shadow_text, label_x, location_y + body.get_line_height(), text,
				                        shade);
			}

			// the minimap is now a draggable dialog (minimap_dialog) drawn with the other windows below.

			// The chat overlay sits above the world and below the chrome (chat_system.md draw order).
			m_chat.render(target);

			// Normal-tier windows render under the HUD; modals render over it afterwards.
			m_dialogs.render_under_hud(target, m_context);
			// an item being dragged between windows floats above the dialog stack but below the HUD (where the
			// inventory's own floating icon used to sit) - the broker draws it at the live UI scale on the cursor.
			m_dialogs.broker().render_overlay(target, m_context);

			// The HUD bar: background, portrait, eased vital fills, stance toggle, action grid and exp bar.
			// The status hover is cleared before the bar's guard, so a frame without a bar has none.
			m_status_icon_hover = -1;
			m_hud_action_hover = -1; // the action-bar hint's cell likewise (HB-0423)
			m_hud_vital_hint.clear(); // and the stamina / hunger read-out (HB-0560)
			if (m_vitals.max_hp > 0)
			{
				sprite& hud = m_context.ui_widgets[ui_widgets::hud_bar];
				sprite& controls = m_context.ui_widgets[ui_widgets::hud_controls];
				// The HUD transform is frame-constant: computed once and threaded through every hud_scale_rect.
				const hud_transform t = hud_bg_transform();
				// The bar scales about its bottom-centre; blit() draws a HUD frame into its scaled rect.
				const auto blit = [&](std::size_t frame, int x, int y)
				{
					const auto piece = hud.get_frame(frame);
					hud.draw_scaled(target, frame,
					                hud_scale_rect(t, rect{x, y, piece.logical_width(), piece.logical_height()}));
				};
				blit(ui_widgets::hud_bar_frame(ui_widgets::hud_bar_part::background), hud_x, hud_y);
				blit(ui_widgets::hud_bar_frame(ui_widgets::hud_bar_part::portrait_frame), hud_x + hud_portrait_x,
				     hud_y + hud_portrait_y);
				// the character's head portrait inside the ring (over the frame's dark disc, under the level badge)
				m_portrait.draw(target, m_context,
				                hud_scale_rect(t, rect{hud_x + hud_portrait_disc_cx - hud_portrait_disc_r,
				                                       hud_y + hud_portrait_disc_cy - hud_portrait_disc_r,
				                                       2 * hud_portrait_disc_r, 2 * hud_portrait_disc_r}),
				                m_player.look(), m_equipped_items); // worn set -> portrait reflects equipment live
				// the info panel: the 8-slice gold trim over the wooden middle, its open centre showing the wood
				const rect info_panel{
					hud_x + hud_status_x + hud_info_gap_after_bars, hud_y + hud_status_y + hud_info_margin_top,
					ui_widgets::hud_info_panel_width - hud_info_gap_after_bars - hud_info_gap_before_stance,
					ui_widgets::hud_info_panel_height - hud_info_margin_top - hud_info_margin_bottom};
				const rect info_on_screen = hud_scale_rect(t, info_panel);
				draw_eight_slice_scaled(target, hud, ui_widgets::hud_info_trim_frames,
				                        rect{info_on_screen.x, info_on_screen.y, info_panel.width, info_panel.height},
				                        t.scale_y);

				// HP / MP horizontal fills, clipped left-to-right to the eased fraction
				// `overlay`, when set, is laid ADDITIVELY over the fill (the burning bar's orange)
				const auto draw_hbar = [&](std::size_t frame, int local_y, double frac, const color* overlay,
				                           std::size_t overlay_frame)
				{
					// Round up so a sliver of health shows; safe because the ease snaps to its target.
					const int fw = static_cast<int>(std::ceil(std::clamp(frac, 0.0, 1.0) * hud_bar_h_w));
					if (fw <= 0)
					{
						return;
					}
					const rect full{hud_x + hud_hp_x, hud_y + local_y, hud_bar_h_w, hud_bar_h_h};
					target.push_clip(hud_scale_rect(t, rect{full.x, full.y, fw, hud_bar_h_h}));
					blit(frame, full.x, full.y);
					if (overlay != nullptr)
					{
						hud.draw_tinted_scaled_additive(target, overlay_frame, hud_scale_rect(t, full), *overlay);
					}
					target.pop_clip();
				};
				// a running poison swaps in the green fill, a burn tints the red one orange; the label names it
				const hp_bar_look& hp_look = refreshed_hp_bar_look();
				const bool hp_tinted = hp_look.tint_frame.has_value();
				draw_hbar(hp_look.fill_frame, hud_hp_y, m_vital_fill[0], hp_tinted ? &hp_look.tint : nullptr,
				          hp_look.tint_frame.value_or(0));
				draw_hbar(ui_widgets::hud_bar_frame(ui_widgets::hud_bar_part::mana_fill), hud_mp_y, m_vital_fill[1],
				          nullptr, 0);
				if (hp_look.row != nullptr)
				{
					// the driving status's own cached name, shown raw while un-localized
					namespace loc = hb::shared::game::localization;
					const std::string label = m_context.content.localization().resolve(
						loc::ns_status_effect, hp_look.row->internal_name, loc::field_name, hp_look.row->internal_name);
					const rect label_anchor{hud_x + hud_hp_x + bar_label_left_margin, hud_y + hud_hp_y,
					                        hud_bar_h_w - bar_label_left_margin, hud_bar_h_h};
					draw_hud_number(target, t, label_anchor, hud_number_align::left, label, font_face::general_bold, bar_number_px,
					                hp_tinted ? ui_colors::hp_label_burning : ui_colors::hp_label_poisoned, true);
				}

				// HP / MP value text: the true value, additive and right-aligned at the bar's far right.
				if (m_context.game.show_stat_values)
				{
					const auto draw_bar_value = [&](int local_y, int current, int maximum, lang::fraction_text& fraction)
					{
						if (maximum <= 0)
						{
							return;
						}
						const std::string text = format_stat_value(current, maximum, m_context.game.stat_format, fraction);
						const rect anchor{hud_x + hud_hp_x, hud_y + local_y, hud_bar_h_w - bar_number_right_margin,
						                  hud_bar_h_h};
						draw_hud_number(target, t, anchor, hud_number_align::right, text, font_face::general_bold,
						                bar_number_px, ui_colors::hud_bar_number, true);
					};
					draw_bar_value(hud_hp_y, m_vitals.hp, m_vitals.max_hp, m_hp_fraction);
					draw_bar_value(hud_mp_y, m_vitals.mp, m_vitals.max_mp, m_mp_fraction);
				}

				// stamina / hunger vertical fills, clipped bottom-to-top
				const auto draw_vbar = [&](std::size_t frame, int local_x, double frac)
				{
					const int fh = static_cast<int>(std::ceil(std::clamp(frac, 0.0, 1.0) * hud_bar_v_h));
					if (fh <= 0)
					{
						return;
					}
					target.push_clip(hud_scale_rect(
						t, rect{hud_x + local_x, hud_y + hud_bar_v_y + (hud_bar_v_h - fh), hud_bar_v_w, fh}));
					blit(frame, hud_x + local_x, hud_y + hud_bar_v_y);
					target.pop_clip();
				};
				draw_vbar(ui_widgets::hud_bar_frame(ui_widgets::hud_bar_part::stamina_fill), hud_stamina_x,
				          m_vital_fill[2]);
				draw_vbar(ui_widgets::hud_bar_frame(ui_widgets::hud_bar_part::hunger_fill), hud_hunger_x,
				          m_vital_fill[3]);

				// Hover is the cursor mapped back into unscaled HUD space (the stance toggle and the action grid).
				int hover_x = 0;
				int hover_y = 0;
				hud_local_point(m_context.mouse_x, m_context.mouse_y, hover_x, hover_y);

				// The stance toggle's three faces (user found the amber one, 2026-09-08): grey peace, gold combat +
				// safe attack, red combat unprotected. Peace hides the latch, which a cast still reads. The HD faces
				// scale into their square; the overlays SCREEN over it: the critical while Alt arms a critical
				// strike, in either stance as the attack code arms it (user ruling 2026-10-05, HB-0366), the
				// highlight on hover.
				const std::size_t stance_frame = ui_widgets::hud_stance_frame(
					!m_player.is_combat_stance() ? ui_widgets::stance_art::peace
					: m_context.game.safe_attack ? ui_widgets::stance_art::safe
					                             : ui_widgets::stance_art::combat);
				const rect stance_face = hud_scale_rect(
					t, rect{hud_x + hud_stance_face_x, hud_y + hud_stance_y, hud_stance_face_size, hud_stance_face_size});
				controls.draw_scaled(target, stance_frame, stance_face);
				if (action_held(input_action::critical_strike) && critical_strike_held())
				{
					controls.draw_tinted_scaled_screen(target, ui_widgets::hud_stance_frame(ui_widgets::stance_art::critical),
					                                   stance_face, untinted_color);
				}
				if (m_critical_strike_count.has_value() && *m_critical_strike_count > 0)
				{
					draw_critical_count(target, hud_scale_rect(t, hud_stance_rect()), *m_critical_strike_count,
					                    !weapon_mastery_full());
				}
				if (hud_stance_rect().contains(hover_x, hover_y))
				{
					controls.draw_tinted_scaled_screen(
						target, ui_widgets::hud_stance_frame(ui_widgets::stance_art::highlight), stance_face,
						ui_colors::stance_hover_screen_tint);
				}

				// action-button grid: each cell drawn from its own sliced frame; the hovered or pressed cell
				// swaps in its lit frame.
				const int hover_cell = hud_action_cell_at(hover_x, hover_y);
				m_hud_action_hover = hover_cell; // read by update for the cell's hint dwell (HB-0423)
				const int lit_cell = m_hud_pressed_action >= 0 ? m_hud_pressed_action : hover_cell;
				for (int i = 0; i < hud_grid_cols * hud_grid_rows; ++i)
				{
					const auto cell = static_cast<std::size_t>(i);
					std::size_t frame = ui_widgets::hud_action_frame(ui_widgets::widget_state::normal, cell);
					if (i == lit_cell)
					{
						frame = ui_widgets::hud_action_frame(m_hud_pressed_action >= 0 ? ui_widgets::widget_state::pressed
						                                                               : ui_widgets::widget_state::hover,
						                                     cell);
					}
					// the slot maps to the screen first, so the fitted art is centred on whole on-screen pixels
					const rect slot = hud_scale_rect(t, hud_action_cell_rect(i));
					controls.draw_scaled(target, frame, fit_action_cell_art(slot, controls.get_frame(frame)));
				}
				// pulse the Character button while stat points are unspent (mirrors the Attributes tab's pulse), so
				// the player is nudged to spend them without a separate badge.
				if (m_stats.unspent_points > 0)
				{
					const rect cchar = hud_scale_rect(t, hud_action_cell_rect(hud_character_cell));
					constexpr double pulse_peak_alpha = 130.0;
					const std::size_t char_frame = ui_widgets::hud_action_frame(
						ui_widgets::widget_state::normal, static_cast<std::size_t>(hud_character_cell));
					const auto glow = static_cast<std::uint8_t>(std::lround(pulse_peak_alpha * m_hud_pulse));
					// re-draw the button's OWN icon additively (not a flat rect) so the glow is exactly the button
					// shape + size at any HUD scale.
					controls.draw_tinted_scaled_additive(target, char_frame,
					                                     fit_action_cell_art(cchar, controls.get_frame(char_frame)),
					                                     with_alpha_value(ui_colors::level_up_glow, glow));
				}

				// Exp bar: only the fill clips to experience / experience_next; next == 0 is the cap, drawn full.
				const double exp_fraction = std::max(m_exp_fill, 0.0); // eased in update_exp_fill
				const int exp_left = hud_x + hud_exp_x;
				const int layer_y = hud_y + hud_exp_y + hud_exp_layer_dy;
				const std::size_t exp_fill_frame = ui_widgets::hud_bar_frame(ui_widgets::hud_bar_part::exp_fill);
				blit(ui_widgets::hud_bar_frame(ui_widgets::hud_bar_part::exp_back), exp_left, hud_y + hud_exp_y);
				// rounds UP like the vital bars: the first point of experience earned toward a level should
				// show, rather than sitting invisible until it crosses a whole pixel of a 600px bar
				const int green_w = static_cast<int>(std::ceil(std::clamp(exp_fraction, 0.0, 1.0) * hud_exp_w));
				if (green_w > 0)
				{
					const int gh = static_cast<int>(hud.get_frame(exp_fill_frame).logical_height());
					target.push_clip(hud_scale_rect(t, rect{exp_left, layer_y, green_w, gh}));
					blit(exp_fill_frame, exp_left, layer_y);
					target.pop_clip();
				}
				blit(ui_widgets::hud_bar_frame(ui_widgets::hud_bar_part::exp_gloss), exp_left, layer_y);

				// Exp value text, centred and additive, per the chosen format.
				if (m_context.game.show_exp_value)
				{
					const std::string text = format_exp_value(m_vitals.experience, m_vitals.experience_next,
					                                          m_context.game.exp_format, m_exp_fraction);
					const int gh = static_cast<int>(hud.get_frame(exp_fill_frame).logical_height());
					const rect anchor{exp_left, layer_y, hud_exp_w, gh}; // centre on the bar's midline
					draw_hud_number(target, t, anchor, hud_number_align::centred, text, font_face::general_bold,
					                bar_number_px, ui_colors::hud_bar_number, true);
				}

				// The level badge over the portrait disc, drawn last; its number is additive.
				{
					const std::size_t holder_frame = ui_widgets::hud_bar_frame(ui_widgets::hud_bar_part::level_holder);
					blit(holder_frame, hud_x + hud_level_x, hud_y + hud_level_y);
					const auto badge = hud.get_frame(holder_frame);
					const std::string text = std::format("{}", m_vitals.level);
					const rect anchor{hud_x + hud_level_x, hud_y + hud_level_y, badge.logical_width(),
					                  badge.logical_height()};
					draw_hud_number(target, t, anchor, hud_number_align::badge_centred, text, font_face::general_bold,
					                hud_level_number_px, ui_colors::hud_level_number, true);
				}

				// The map name, centred in the info panel (the coordinates hang under the minimap, minimap_dialog).
				{
					// non-additive: draw_hud_number lays its own 1px drop shadow under the flat label
					draw_hud_number(target, t, info_panel, hud_number_align::centred, localized_map_name(),
					                font_face::overlay_small, hud_map_line_px, ui_colors::hud_map_name, false);
				}

				// The status icon row above the bar: positive left, negative right, laid out in HUD-local space.
				// Relaid out on change, and retried while a status's cache row is missing.
				{
					const bool cache_gap = m_status_icons.slots().empty() && !m_player_statuses.empty();
					if (m_status_icons_revision != m_player_statuses_revision || cache_gap)
					{
						// The receipt time, not now, so render lag is not baked into every countdown.
						m_status_icons.layout(hud_bar_rect(), m_player_statuses, m_player_statuses_received_at);
						m_status_icons_revision = m_player_statuses_revision;
					}
					m_status_icons.render(target, [this, &t](const rect& r) { return hud_scale_rect(t, r); });
					int sx = 0;
					int sy = 0;
					hud_local_point(m_context.mouse_x, m_context.mouse_y, sx, sy);
					m_status_icon_hover = m_status_icons.slot_at(sx, sy);
				}

				// HB-0857: the worn ability item's timer, centred above the bar
				m_special_ability.render(target, m_context, hud_scale_rect(t, hud_bar_rect()).y, m_player.look().sex);

				// Stamina / hunger hover tooltips, hit-tested in unscaled HUD space; drawn after the modals, below
				m_hud_vital_hint = hud_vital_hint();
			}

			// the NPC conversation bar rides just ABOVE the HUD action bar (non-modal: the world stays
			// visible behind it). Anchored to the SCALED bar top so it holds at any HUD scale and width.
			if (m_npc_bar.active())
			{
				constexpr int npc_bar_hud_gap = 6; // breathing room between the panel and the action bar
				const int hud_top = hud_scale_rect(hud_bar_rect()).y;
				m_npc_bar.render(target, hud_top - npc_bar_hud_gap);
			}

			// a window too tall for the space above the bar lifts the normal windows over it (HB-0286); an item
			// dragged between them floats above them again
			if (m_dialogs.windows_cover_bar(m_context))
			{
				m_dialogs.render_over_bar(target, m_context);
				m_dialogs.broker().render_overlay(target, m_context);
			}

			// the status feed (HB-0480) over every window, the HUD and the bar; modals, tooltips and the cursor
			// still draw over it
			m_status_feed.render(target);

			// modal dialogs (a confirm-revert) dim the screen and sit ON TOP of the HUD; the normal dialogs
			// and the inventory already rendered UNDER the HUD above
			m_dialogs.render_over_hud(target, m_context);
			// item tooltips draw LAST - after the HUD and modals - so a tooltip near the bottom of the screen sits
			// ABOVE the action bar instead of being painted over by it.
			m_dialogs.render_tooltip_overlay(target, m_context);
			// the status icon row's own tooltip, for the same reason and after the same modals: the row sits
			// against the bottom of the view, which is precisely where the bar would paint over it.
			// HB-0872: the HUD's tooltips sit in the same tooltip scope as the windows' (the UI scale about the
			// cursor), so their hints take the dialog-density face that scale bakes at
			{
				const tooltip_style::scope tip(target, m_context);
				m_status_icons.render_tooltip(target, tip, m_status_icon_hover);
				render_chat_link_tooltip(target, tip); // HB-0844: a hovered chat link, drawn as a bag copy's
				// HB-0869: the worn copy carrying the ability colours the name like its item tooltip
				const auto worn_ability = std::find_if(m_equipped_items.begin(), m_equipped_items.end(),
				                                       [&](const panel_item& worn)
				                                       {
					                                       return worn.item_id == m_special_ability.item_id();
				                                       });
				m_special_ability.render_tooltip(target, m_context, tip,
				                                 worn_ability != m_equipped_items.end() ? &*worn_ability : nullptr);
				// the stamina / hunger read-out (HB-0560: it drew beneath the modals), last for the same reason
				draw_hint_tooltip(target, tip, m_context.dialog_font_regular, m_hud_vital_hint, m_context.mouse_x,
				                  m_context.mouse_y, m_context.target.ui_width(), native_height);
				// the action-bar cell's name (HB-0423), last for the same reason
				if (m_hud_action_hint.ready())
				{
					draw_hint_tooltip(target, tip, m_context.dialog_font_regular,
					                  lang::get(m_hud_action_hint.candidate()), m_context.mouse_x, m_context.mouse_y,
					                  m_context.target.ui_width(), native_height);
				}
			}

			// teleport fade: a black overlay over EVERYTHING (world, UI, minimap), drawn last. Alpha ramps
			// 0->1 fading out and 1->0 fading in, so the map switch at full black is hidden.
			if (m_warp_fade != warp_fade::none)
			{
				const double progress = (m_warp_fade == warp_fade::out)
				                            ? m_warp_fade_seconds / warp_fade_out_seconds
				                            : 1.0 - m_warp_fade_seconds / warp_fade_in_seconds;
				const auto alpha = static_cast<std::uint8_t>(std::clamp(progress, 0.0, 1.0) * channel_max_double);
				// the whole window, including any letterbox bars - not just the 640x480 logical view
				target.fill_output(ui_colors::at_alpha(ui_colors::fade_black, alpha));
			}
			// The read-outs are the very last UI pass, above every dialog, popup, tooltip and the warp fade, so no
			// window can cut a line off. Order: the perf panel, the light block, then the FPS counter.
#ifdef DEF_CLAUDE_TESTING
			hud_lap.split(frame_section::render_hud);
			if (m_context.game.debug_perf) // toggled from the Settings Debug tab (off by default)
			{
				// the panel's own draw is its own section, carved out of the HUD's share above
				draw_perf_overlay(target);
				hud_lap.split(frame_section::render_perf_overlay);
			}
			else
			{
				m_perf_panel.release();
			}
			if (m_context.game.debug_light_overlay)
			{
				draw_light_overlay_readout(target); // the fixed light-state text block
			}
#endif
			draw_fps_counter(target); // user-facing FPS read-out (game_settings), independent of the debug overlay
#ifdef DEF_CLAUDE_TESTING
			hud_lap.split(frame_section::render_hud);
			// the one-off ready marker: the end of the frame that first drew the entered world (HB-0159)
			if (m_agent_world_frame_drawn && !m_agent_world_ready_recorded)
			{
				m_agent_world_ready_recorded = true;
				journal_record(journal_channel::ui_screen, "world_ready", [&](journal_fields& fields)
				{
					fields.add("map", m_map_name).add("tile_x", m_player.tile_x()).add("tile_y", m_player.tile_y());
				});
			}
#endif
			return;
		}

		// Connecting / failed: the entering popup over the dusk backdrop.
		m_dialogs.render_under_hud(target, m_context);
	}
	bool in_game_screen::hud_hints_blocked()
	{
		return m_dialogs.has_modal() || m_dialogs.any_capturing() || m_dialogs.broker().active() ||
		       m_hud_pressed_action >= 0;
	}

	std::string in_game_screen::hud_vital_hint()
	{
		if (hud_hints_blocked())
		{
			return {};
		}
		int lx = 0;
		int ly = 0;
		hud_local_point(m_context.mouse_x, m_context.mouse_y, lx, ly);
		const rect stamina_bar{hud_x + hud_stamina_x, hud_y + hud_bar_v_y, hud_bar_v_w, hud_bar_v_h};
		const rect hunger_bar{hud_x + hud_hunger_x, hud_y + hud_bar_v_y, hud_bar_v_w, hud_bar_v_h};
		if (stamina_bar.contains(lx, ly))
		{
			return lang::format("world.tooltip.stamina",
			                    {std::to_string(m_vitals.sp), std::to_string(m_vitals.max_sp)});
		}
		if (hunger_bar.contains(lx, ly))
		{
			const int pct = m_vitals.max_hunger > 0 ? m_vitals.hunger * percent_full / m_vitals.max_hunger : 0;
			return lang::format("world.tooltip.hunger", {std::to_string(pct)});
		}
		return {};
	}

	void in_game_screen::draw_critical_count(renderer& target, const rect& frame, int count, bool dimmed)
	{
		font& body = m_context.font_combat;
		const std::string text = std::to_string(count);
		// sized to the frame, so it reads plainly at any bar scale; right-aligned so more digits grow leftward
		const float glyph_scale = static_cast<float>(frame.height) * hud_critical_count_height_share /
		                          static_cast<float>(std::max(1, body.get_line_height()));
		const float frame_scale = static_cast<float>(frame.height) / hud_stance_size;
		// one bold run (rich_text's synthetic embolden), measured and drawn in the same face set
		const rich_text::faces face_set{body, nullptr, nullptr, nullptr, glyph_scale};
		rich_text::span digits{text, rich_text::weight::bold};
		const float width = static_cast<float>(rich_text::measure_span(digits, digits.text, face_set));
		const float x = static_cast<float>(frame.x + frame.width) - hud_critical_count_inset * frame_scale - width;
		// the glyphs' baseline, not the line box, floors on the frame's bottom edge
		const float y = static_cast<float>(frame.y + frame.height) - hud_critical_count_bottom_inset * frame_scale -
		                body.get_ascent() * glyph_scale;
		rich_text::draw_span(target, digits, digits.text, face_set, x, y,
		                     dimmed ? ui_colors::critical_count_text_dim : ui_colors::critical_count_text,
		                     dimmed ? ui_colors::critical_count_shadow_dim : ui_colors::text_shadow);
	}

	bool in_game_screen::critical_strike_held() const
	{
		return weapon_mastery_full() && (!m_critical_strike_count.has_value() || *m_critical_strike_count > 0);
	}

	bool in_game_screen::weapon_mastery_full() const
	{
		// read live from the mastery snapshot (the skills dialog's source); an absent entry is 0
		const int skill = game::swing_mastery_id(wielded_swing_item(), m_player.is_combat_stance());
		for (const hb::shared::net::character_mastery_entry& held : m_character_masteries)
		{
			if (static_cast<int>(held.mastery_id) == skill)
			{
				return game::special_attack_mastery_full(held.mastery);
			}
		}
		return game::special_attack_mastery_full(0);
	}

	std::vector<chat_value_candidate> in_game_screen::item_ref_candidates() const
	{
		const content_cache& content = m_context.content;
		// a name several ids share inserts the id, so the server's name-uniqueness rule never fails a pick
		std::unordered_map<std::string, int> name_uses;
		for (const auto& [id, row] : content.items())
		{
			++name_uses[row.item_name];
		}
		std::vector<chat_value_candidate> out;
		for (const auto& [id, row] : content.items())
		{
			if (!row.item_name.empty())
			{
				out.push_back(chat_value_candidate{item_text::display_name(content, row.item_name),
				                                   name_uses[row.item_name] > 1 ? std::to_string(id) : row.item_name});
			}
		}
		std::sort(out.begin(), out.end(),
		          [](const chat_value_candidate& a, const chat_value_candidate& b) { return a.label < b.label; });
		return out;
	}

	std::vector<chat_value_candidate> in_game_screen::creature_ref_candidates() const
	{
		namespace loc = hb::shared::game::localization;
		const content_cache& content = m_context.content;
		std::vector<chat_value_candidate> out;
		for (const auto& [id, row] : content.creatures())
		{
			if (!row.internal_name.empty())
			{
				out.push_back(chat_value_candidate{
					content.localization().resolve(loc::ns_creature, row.internal_name, loc::field_name, row.internal_name),
					row.internal_name});
			}
		}
		std::sort(out.begin(), out.end(),
		          [](const chat_value_candidate& a, const chat_value_candidate& b) { return a.label < b.label; });
		return out;
	}

	// HB-0735: the players the client already knows - the ones streamed in near you, and yourself - by character name.
	std::vector<chat_value_candidate> in_game_screen::player_name_candidates() const
	{
		std::vector<chat_value_candidate> out;
		for (const auto& [object_id, entity] : m_remote_entities)
		{
			if (!entity.is_creature && !entity.display_name.empty())
			{
				out.push_back(chat_value_candidate{entity.display_name, entity.display_name});
			}
		}
		if (!m_character.empty())
		{
			out.push_back(chat_value_candidate{m_character, m_character});
		}
		std::sort(out.begin(), out.end(),
		          [](const chat_value_candidate& a, const chat_value_candidate& b) { return a.label < b.label; });
		out.erase(std::unique(out.begin(), out.end(),
		                      [](const chat_value_candidate& a, const chat_value_candidate& b) { return a.value == b.value; }),
		          out.end());
		return out;
	}

	std::vector<chat_value_candidate> in_game_screen::affix_ref_candidates() const
	{
		// G.10 / decision #2: every version of an attribute shares its name, so each label adds the version
		// ("Sharp (v3)"); the attribute's own name is listed too (the server takes it as its lowest version)
		const content_cache& content = m_context.content;
		constexpr int attribute_entry = 0; // sorts before v1 within its name
		struct listed_affix
		{
			std::string name;
			int version = 0;
			chat_value_candidate candidate;
		};
		std::vector<listed_affix> listed;
		std::unordered_map<std::uint16_t, listed_affix> attributes; // one bare-name entry per attribute
		for (const auto& [id, row] : content.affixes())
		{
			if (row.internal_name.empty())
			{
				continue;
			}
			std::string name = item_text::affix_name(content, row);
			const hb::shared::net::affix_attribute_cache_row* attribute = content.affix_attribute_of(row);
			if (attribute != nullptr && !attribute->internal_name.empty())
			{
				attributes.try_emplace(
					attribute->id,
					listed_affix{name, attribute_entry, chat_value_candidate{name, attribute->internal_name}});
			}
			std::string label = lang::format("item.affix.versioned", {name, std::to_string(row.version)});
			listed.push_back(listed_affix{std::move(name), static_cast<int>(row.version),
			                              chat_value_candidate{std::move(label), row.internal_name}});
		}
		for (auto& [attribute_id, entry] : attributes)
		{
			listed.push_back(std::move(entry));
		}
		// by name, then version as a number (v2 before v10)
		std::sort(listed.begin(), listed.end(), [](const listed_affix& a, const listed_affix& b)
		          { return std::tie(a.name, a.version) < std::tie(b.name, b.version); });
		std::vector<chat_value_candidate> out;
		out.reserve(listed.size());
		for (listed_affix& entry : listed)
		{
			out.push_back(std::move(entry.candidate));
		}
		return out;
	}

	std::vector<chat_value_candidate> in_game_screen::held_item_candidates(std::uint16_t command_id,
	                                                                       std::span<const std::string> earlier_args)
	{
		using hb::shared::game::chat_value_kind;
		std::vector<chat_value_candidate> out;
		const hb::shared::game::chat_command_def* entry = nullptr;
		for (const auto& command : m_context.content.chat_commands())
		{
			if (command.id == command_id)
			{
				entry = &command;
				break;
			}
		}
		if (entry == nullptr)
		{
			return out;
		}
		// the nearest earlier player_name argument names whose items are listed
		std::optional<std::string> player;
		const std::size_t limit = std::min(earlier_args.size(), entry->parameters.size());
		for (std::size_t i = limit; i-- > 0;)
		{
			if (entry->parameters[i].value_kind == chat_value_kind::player_name)
			{
				player = earlier_args[i];
				break;
			}
		}
		if (!player.has_value() || player->empty() || !m_networked)
		{
			return out; // offline there is no server to ask, so no "loading" row either
		}
		std::string key = *player;
		std::transform(key.begin(), key.end(), key.begin(),
		               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		held_items_entry& held = m_held_items_cache[key];
		const auto now = std::chrono::steady_clock::now();
		const bool stale = !held.status.has_value() ||
		                   std::chrono::duration<double>(now - held.received_at).count() >= held_items_max_age_seconds;
		const bool reply_lost = held.query_id != 0 &&
		                        std::chrono::duration<double>(now - held.sent_at).count() >= held_items_reply_timeout_seconds;
		if (stale && (held.query_id == 0 || reply_lost))
		{
			held.sent_at = now;
			held.query_id = m_next_value_query_id++;
			if (m_next_value_query_id == 0)
			{
				m_next_value_query_id = 1; // 0 means "none in flight"
			}
			hb::shared::net::chat_value_query query;
			query.command_id = command_id;
			// the held-item parameter's own position: earlier_args is padded per parameter, so its size is no position
			const auto held_param = std::find_if(entry->parameters.begin(), entry->parameters.end(), [](const auto& parameter)
			                                     { return parameter.value_kind == chat_value_kind::held_item_ref; });
			query.position = static_cast<std::uint8_t>(held_param - entry->parameters.begin());
			query.query_id = held.query_id;
			query.player_name = *player;
			m_connection.queue(query.serialize());
		}
		using hb::shared::net::chat_value_status;
		if (!held.status.has_value())
		{
			out.push_back(chat_value_candidate{std::string(lang::get("chat.value.loading")), {}, true});
			return out;
		}
		if (*held.status == chat_value_status::player_not_found)
		{
			out.push_back(chat_value_candidate{std::string(lang::get("chat.value.not_online")), {}, true});
			return out;
		}
		if (*held.status != chat_value_status::ok)
		{
			out.push_back(chat_value_candidate{std::string(lang::get("chat.value.denied")), {}, true});
			return out;
		}
		const content_cache& content = m_context.content;
		for (const auto& item : held.entries)
		{
			std::string name = std::to_string(item.item_id);
			if (const auto row = content.items().find(static_cast<std::uint16_t>(item.item_id));
			    row != content.items().end())
			{
				// HB-0840 W.9b: an affixed copy lists apart, under its composed name
				name = item_text::instance_name(content, row->second.item_name, item.affix_id);
			}
			const bool worn = (item.flags & hb::shared::net::chat_value_flag_worn) != 0;
			out.push_back(chat_value_candidate{
				lang::format(worn ? "chat.value.held_worn" : "chat.value.held", {name, std::to_string(item.quantity)}),
				std::to_string(item.item_id)});
		}
		if (out.empty())
		{
			out.push_back(chat_value_candidate{std::string(lang::get("chat.value.holds_nothing")), {}, true});
		}
		return out;
	}

} // namespace hb::client
