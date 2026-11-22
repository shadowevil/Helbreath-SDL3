#include "helbreath_game.h"

#include "account_create_screen.h"
#include "ui_slots.h"
#include "character_create_screen.h"
#include "character_select_screen.h"
#include "client_logistics.h"
#include "doll_layout.h"
#include "item_glows.h"
#include "emoji_store.h"
#include "exit_screen.h"
#include "in_game_screen.h"
#include "content_cache.h"
#include "item_text.h"
#include "player_model.h"
#include "item_catalog.h"
#include "lang.h"
#include "dev_directory.h"
#include "light_emitters.h"
#include "object_animations.h"
#include "object_art.h"
#include "object_draw_layers.h"
#include "object_shadows.h"
#include "loading_screen.h"
#include "login_screen.h"
#include "main_menu_screen.h"
#include "map_environment.h"
#include "process_memory.h"
#include "rich_text.h" // the markup's named colours, loaded at boot
#include "settings_screen.h"
#include "sound_bindings.h"
#include "sound_catalog.h"
#include "sound_settings.h"
#include "splash_screen.h"

#include "shared/util/claude_testing.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#ifdef DEF_CLAUDE_TESTING
#include <nlohmann/json.hpp>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <format>
#include <optional>
#include <utility>
#include <vector>

namespace hb::client
{

	helbreath_game::helbreath_game()
		: m_ui_screens("ui_screens"), m_ui_widgets("ui_widgets"), m_item_atlases("item_atlases")
	{
	}

	bool helbreath_game::initialize(renderer& target, const std::filesystem::path& asset_root,
	                                std::string_view debug_start_screen, graphics_settings& settings,
	                                std::function<void()> persist_settings, game_settings& game_cfg,
	                                std::function<void()> persist_game, std::function<void()> apply_display,
	                                sound_settings& sound_cfg, std::function<void()> persist_sound)
	{
		// mounted first (file-backed and lazy, so cheap): every shipped asset reads from here
		m_assets.emplace(asset_root / data_directory);
#ifdef DEF_CLAUDE_TESTING
		object_shadows::set_local_overlay_path(asset_root / dev_directory / object_shadows_local_file);
		object_draw_layers::set_local_overlay_path(asset_root / dev_directory / object_draw_layers::local_file);
#endif

		// the emoji set is DATA the colour atlas bakes from, so it loads before the fonts; a failure costs the
		// emoji, not the client
		if (!emoji_store::load(*m_assets))
		{
			log::error("emoji set unavailable - the client will render no emoji");
		}
		client_logistics::load(asset_root / data_directory); // the emoji usage the bare ':' pins
		// the markup's named colours (HB-0481); without them [name] tags render as text
		static_cast<void>(rich_text::load_colours(*m_assets));

		// Bootstrap: fonts and the splash/loading essentials load synchronously for the first frame. The dialog
		// bindings pin at the EFFECTIVE ui scale, the density the dialogs draw at (faces: stage/client/licenses).
		m_fonts.emplace(target, target.logical_scale(), effective_ui_scale(settings.ui_scale));
		if (!m_fonts->load_faces(*m_assets))
		{
			return false;
		}
		// the bindings screen_context hands out, pinned so their references survive an in-place re-bake
		std::optional<bound_fonts> screen_faces;
		std::optional<bound_fonts> dialog_faces;
		try
		{
			screen_faces.emplace(pin_fonts(font_density::screen));
			dialog_faces.emplace(pin_fonts(font_density::dialog));
		}
		catch (const std::exception& error)
		{
			log::error("font load failed: {}", error.what());
			return false;
		}

		// the backdrops are resampled sharp to the window's exact pixels too, never filtered LINEAR (HB-0295)
		if (!m_ui_screens.load_sharp_group(target, *m_assets, ui_screens_group, first_group_slot, backdrop_density,
		                                   m_sharp_resampler, nullptr))
		{
			return false;
		}
		// ui_widgets art is baked at ui_widgets::bake_density x its on-screen size (or the size ui_frame_sizes.json
		// declares) and drawn pre-resampled to its exact pixel size, never filtered by the GPU (HB-0295)
		static_cast<void>(m_ui_frame_sizes.load(m_assets->read_data(ui_frame_sizes::data_entry)));
		static_cast<void>(m_backdrop_flames.load(m_assets->read_data(backdrop_flames::data_entry)));
		if (!m_ui_widgets.load_sharp_group(target, *m_assets, ui_widgets_group, first_group_slot,
		                                   ui_widgets::bake_density, m_sharp_resampler, &m_ui_frame_sizes))
		{
			return false;
		}
		// the family slots start where the group ends: a sheet added to or dropped from sprites/ui_widgets would
		// otherwise shift every named slot silently
		if (m_ui_widgets.slot_count() != ui_widgets::legacy_sheet_count)
		{
			log::error("sprites/ui_widgets produced {} sheets, ui_slots.h expects {}", m_ui_widgets.slot_count(),
			           static_cast<std::size_t>(ui_widgets::legacy_sheet_count));
			return false;
		}
		// each widget family is its own sheet (sprites/ui/<family>/00), loaded into the slot ui_slots.h names (HB-0546)
		for (const ui_widgets::family_sheet& family : ui_widgets::family_sheets)
		{
			if (!m_ui_widgets.load_sharp_group(target, *m_assets, family.group, family.slot, ui_widgets::bake_density,
			                                   m_sharp_resampler, &m_ui_frame_sizes))
			{
				return false;
			}
			const sprite* loaded = m_ui_widgets.find(family.slot);
			if (loaded == nullptr || loaded->is_empty())
			{
				log::error("widget family sheet '{}' is missing or empty", family.group);
				return false;
			}
		}

		// the world-text and emoji faces at SCREEN density: world text sits on the display's pixel grid, and
		// the emoji face is pinned so the LRU cannot evict it from under chat
		try
		{
			m_font_combat = &m_fonts->pin(font_face::combat, combat_text_height, font_density::screen);
			m_font_overlay_small =
				&m_fonts->pin(font_face::overlay_small, overlay_small_text_height, font_density::screen);
			m_font_general = &m_fonts->pin(font_face::general, general_text_height, font_density::screen);
			m_font_general_bold =
				&m_fonts->pin(font_face::general_bold, general_text_height, font_density::screen);
			m_font_general_label = &m_fonts->pin(font_face::general, general_label_height, font_density::screen);
			// a popup's primary action label is bold (ui-kit.md sect. 14): one twin per kit label density
			m_font_general_label_bold =
				&m_fonts->pin(font_face::general_bold, general_label_height, font_density::screen);
			m_dialog_font_label_bold = &m_fonts->pin(font_face::general_bold, label_text_height, font_density::dialog);
			m_font_emoji = &m_fonts->pin(font_face::emoji, emoji_store::emoji_face_height, font_density::screen);
		}
		catch (const std::exception& error)
		{
			log::error("world text font load failed: {}", error.what());
			return false;
		}
		const std::vector<std::uint8_t> lang_bytes = m_assets->read_data(lang_path);
		if (!lang::load(lang_bytes))
		{
			return false;
		}

		// The shared asset holders are CONSTRUCTED here but loaded on the loading screen, under the bar; the
		// compositors load their art lazily on first draw.
		m_entities.emplace(target, *m_assets);
		m_model_entities.emplace(target, *m_assets, *m_entities);
		m_content_cache.emplace(asset_root / cache_directory);
		m_world_assets.emplace(*m_assets, m_entity_registry);
		m_world_assets->scan_maps(asset_root); // every map file, by its header name
		m_creatures.emplace(target, *m_assets, m_entity_registry, m_world_assets->hitmask); // shares the hitmask
#ifdef DEF_CLAUDE_TESTING
		// the live pivot reload derives its default watch directory from the runtime root (pivot_reload.h)
		m_pivot_reload.configure(asset_root);
#endif
		// a device-less machine runs silent (the 1999 behavior); the volumes apply now, the manifests load later
		m_sound_manager.emplace(*m_assets);
		m_sound_manager->apply_settings(sound_cfg);
		m_screen_context.emplace(screen_context{m_ui_screens, m_ui_widgets, m_item_atlases, m_object_sprites,
		                                        m_object_shadows, m_dynamic_sprites, m_dynamic_shadows, m_effect_player,
		                                        screen_faces->regular,
		                                        screen_faces->bold, screen_faces->title, *m_font_combat,
		                                        *m_font_overlay_small, *m_font_general, *m_font_general_bold,
		                                        *m_font_general_label, *m_font_general_label_bold,
		                                        screen_faces->label, screen_faces->icon, *m_font_emoji, *m_fonts,
		                                        m_screen_manager,
		                                        target, asset_root, *m_assets, m_session, *m_content_cache,
		                                        [this]() { m_quit_requested = true; }, *m_model_entities,
		                                        *m_creatures, m_entity_registry,
		                                        settings, std::move(persist_settings),
		                                        game_cfg, std::move(persist_game), std::move(apply_display),
			                                        dialog_faces->regular, dialog_faces->bold,
			                                        dialog_faces->label, *m_dialog_font_label_bold, dialog_faces->icon,
			                                        dialog_faces->title,
			                                        [this]() { retarget_dialog_fonts(); },
			                                        *m_sound_manager, sound_cfg, std::move(persist_sound),
			                                        [this, &sound_cfg]() { m_sound_manager->apply_settings(sound_cfg); }, m_loading_stages,
			                                        *m_world_assets, m_sharp_resampler, m_backdrop_flames});
#ifdef DEF_CLAUDE_TESTING
		m_screen_context->apply_item_upscaler = [this]() { apply_item_upscaler(); };
#endif
		m_screen_manager.set_context(*m_screen_context);

		build_loading_stages(target);
		start_first_screen(debug_start_screen);
		return true;
	}

	void helbreath_game::build_loading_stages(renderer& target)
	{
		m_loading_stages.clear();
		m_loading_stages.push_back(loading_stage{"loading.step_data", [this]()
		{
			// the data JSON: all non-fatal except the item catalog. light_emitters.json is still read though
			// placed lamps were deleted (plans/partial/lighting-rework.md 1a); they return as field contributors.
			static_cast<void>(item_catalog::load(m_assets->read_data(items_path)));
			static_cast<void>(doll_layout::load(m_assets->read_data(doll_layout::layout_path)));
			static_cast<void>(item_glows::load(m_assets->read_data(item_glows::glows_path))); // HB-0869
			static_cast<void>(light_emitters::load(m_assets->read_data(light_emitters_path),
			                                      light_emitters::archive_source_label));
#ifdef DEF_CLAUDE_TESTING
			// armed only now, so a dev override present at boot is applied over the archive's copy, never under it
			m_light_reload.configure(m_screen_context->asset_root, [this]()
			{
				return m_assets->read_data(light_emitters_path);
			});
#endif
			static_cast<void>(object_animations::load(m_assets->read_data(object_animations_path)));
			static_cast<void>(object_art::load(m_assets->read_data(object_art::table_path)));
			static_cast<void>(object_shadows::load(m_assets->read_data(object_shadows_path)));
			static_cast<void>(object_draw_layers::load(m_assets->read_data(object_draw_layers_path)));
			static_cast<void>(map_environment::load(m_assets->read_data(map_environments_path)));
			static_cast<void>(m_entity_registry.load_from_bytes(m_assets->read_data(entity_registry_path)));
			static_cast<void>(sound_catalog::load(m_assets->read_data(sounds_path), m_assets->read_data(music_path)));
			// what PLAYS each sound, kept apart from the catalog so a binding edit never touches the registry
			static_cast<void>(sound_bindings::load(*m_assets));
		}});
		m_loading_stages.push_back(loading_stage{"loading.step_maps", [this, &target]()
		{
			// the global static-map object art and its shadows, decoded once so a map change never re-pays it
			static_cast<void>(m_object_sprites.load_group(target, *m_assets, objects_group));
			static_cast<void>(m_object_shadows.load(*m_assets, objects_group));
			// HB-0722: the dynamic objects' own sheets; one that did not load draws from its object sheet cell
			if (!object_art::load_art(target, *m_assets, m_dynamic_sprites, m_dynamic_shadows))
			{
				log::warning("dynamic object art did not load - those objects draw from '{}'", objects_group);
			}
#ifdef DEF_CLAUDE_TESTING
			in_game_screen::check_object_animations(m_object_sprites, m_dynamic_sprites);
#endif
		}});
		m_loading_stages.push_back(loading_stage{"loading.step_world_tables", [this]()
		{
			// the water and grass tile tables, once a session: a map entry never parses them (HB-0768). Only what the
			// graphics settings want; a setting turned on later reads its table then.
			if (m_screen_context->graphics.animated_water)
			{
				m_world_assets->ensure_water_table(*m_assets);
			}
			if (m_screen_context->graphics.grass)
			{
				m_world_assets->ensure_grass_table(*m_assets);
			}
		}});
		m_loading_stages.push_back(loading_stage{"loading.step_effects", [this, &target]()
		{
			// the effect catalogue and its per-pixel lightmap bake: under the bar, never on map entry or a first
			// cast (user; effects.md 10c, lighting plan 10a)
			if (!m_effect_player.load(*m_assets))
			{
				log::error("effect catalogue failed to load - magic will not draw");
			}
			m_effect_player.preload_lights(target, *m_assets);
		}});
		m_loading_stages.push_back(loading_stage{"loading.step_sprites", [this, &target]()
		{
			// the named item icon sheets (ground / inventory / equip, then their tint masks) the catalog frame indices
			// index into. The inventory icons are 1x pixel art every dialog enlarges by a window- and UI-scale factor,
			// so they draw pre-resampled through item_icon_filter (HB-0396); the ground icons are world art and the
			// equip sheet layers on the NEAREST doll
			static_cast<void>(m_item_atlases.load_pixel_art_group(target, *m_assets, item_catalog::item_atlas_group,
			                                                      item_catalog::atlas_sheet_names, first_group_slot,
			                                                      m_sharp_resampler,
			                                                      item_icon_filter, sharp_item_atlases,
			                                                      smoothed_item_atlases));
		}});
		m_loading_stages.push_back(loading_stage{"loading.step_ready", [this]()
		{
			// final readiness: the catalog frames and model paks resolve, and the declared sound ids exist
			const bool assets_ready = item_catalog::verify(*m_assets);
			static_cast<void>(sound_catalog::verify(*m_assets));
			log::info("loading: assets_ready={}", assets_ready);
		}});
	}

	void helbreath_game::start_first_screen(std::string_view debug_start_screen)
	{
#ifdef DEF_CLAUDE_TESTING
		// A direct boot skips the splash -> loading flow, so the load runs here first (unless the target is the
		// loading screen, which runs it itself, or this is a normal boot).
		if (!debug_start_screen.empty() && debug_start_screen != loading_start_screen)
		{
			for (loading_stage& stage : m_loading_stages)
			{
				stage.run();
			}
		}
		if (debug_start_screen == "menu")
		{
			m_screen_manager.set_screen<main_menu_screen>();
		}
		else if (debug_start_screen == loading_start_screen)
		{
			m_screen_manager.set_screen<loading_screen>();
		}
		else if (debug_start_screen == "account")
		{
			m_screen_manager.set_screen<account_create_screen>();
		}
		else if (debug_start_screen == "settings")
		{
			m_screen_manager.set_screen<settings_screen>();
		}
		else if (debug_start_screen == "exit")
		{
			m_screen_manager.set_screen<exit_screen>();
		}
		else if (debug_start_screen == "login")
		{
			m_screen_manager.set_screen<login_screen>();
		}
		else if (debug_start_screen == "charselect")
		{
			m_screen_manager.set_screen<character_select_screen>();
		}
		else if (debug_start_screen == "charcreate")
		{
			m_screen_manager.set_screen<character_create_screen>();
		}
		else
		{
			if (!debug_start_screen.empty())
			{
				log::warning("unknown --start-screen '{}' - booting normally", debug_start_screen);
			}
			m_screen_manager.set_screen<splash_screen>();
		}
#else
		static_cast<void>(debug_start_screen);
		m_screen_manager.set_screen<splash_screen>();
#endif
	}

	void helbreath_game::handle_event(const event& incoming)
	{
		// the cursor position lives in the context: the cursor draw and every screen's hover read it
		if (incoming.type == event_type::mouse_move && m_screen_context.has_value())
		{
			m_screen_context->mouse_x = incoming.x;
			m_screen_context->mouse_y = incoming.y;
		}
		m_screen_manager.handle_event(incoming);
	}

	void helbreath_game::set_input_modifiers(input_modifiers mods)
	{
		// refresh the shared modifier state each frame so screens can react to held keys (run-on-shift)
		if (!m_screen_context.has_value())
		{
			return;
		}
#ifdef DEF_CLAUDE_TESTING
		// OR the bridge's latch over the hardware state this call overwrites every frame, so a REAL held key
		// keeps working while a bridge session is latched
		mods.shift = mods.shift || m_agent_modifier_latch.shift;
		mods.ctrl = mods.ctrl || m_agent_modifier_latch.ctrl;
		mods.alt = mods.alt || m_agent_modifier_latch.alt;
#endif
		m_screen_context->shift_down = mods.shift;
		m_screen_context->ctrl_down = mods.ctrl;
		m_screen_context->alt_down = mods.alt;
	}

	helbreath_game::bound_fonts helbreath_game::pin_fonts(font_density density)
	{
		// The label face is the body face at a smaller size - a size is an argument, not a font. The emoji face
		// is pinned once in initialize(): it has no dialog-density consumer.
		return bound_fonts{m_fonts->pin(font_face::general, body_text_height, density),
		                   m_fonts->pin(font_face::general_bold, body_text_height, density),
		                   m_fonts->pin(font_face::general, label_text_height, density),
		                   m_fonts->pin(font_face::icons, icon_height, density),
		                   m_fonts->pin(font_face::title, title_text_height, density)};
	}

	void helbreath_game::on_display_changed(float logical_scale)
	{
		// The display magnification moved, so every NEAREST-sampled atlas is at the wrong density. The cache
		// re-bakes its pinned bindings in place (the references stay valid); a failed re-bake keeps the old atlas.
		if (!m_screen_context.has_value())
		{
			return;
		}
		m_fonts->set_device_scale(logical_scale);
		retarget_dialog_fonts(); // the dialog density is display scale x UI scale, so it moved too
	}

#ifdef DEF_CLAUDE_TESTING
	void helbreath_game::apply_item_upscaler()
	{
		static_assert(item_upscaler_choices[default_debug_item_upscaler] == item_icon_filter,
		              "the Debug tab must open on the filter release builds ship");
		const int pick = std::clamp(m_screen_context->game.debug_item_upscaler, 0,
		                            static_cast<int>(item_upscaler_choices.size()) - 1);
		if (sprite* icons = m_item_atlases.find(first_group_slot + item_catalog::inventory_atlas_sprite))
		{
			icons->set_enlarge_filter(item_upscaler_choices[static_cast<std::size_t>(pick)]);
		}
	}
#endif

	void helbreath_game::retarget_dialog_fonts()
	{
		if (!m_screen_context.has_value())
		{
			return;
		}
		// the display scale is read LIVE: a presentation change can move it without changing the output size
		m_fonts->set_dialog_scale(m_screen_context->target.logical_scale(),
		                          effective_ui_scale(m_screen_context->graphics.ui_scale));
	}

	void helbreath_game::update(double step_seconds)
	{
		m_screen_manager.update(step_seconds);
#ifdef DEF_CLAUDE_TESTING
		// the live pivot reload's rate-limited mtime poll, running the same reload as the bridge command
		m_pivot_reload.poll([this]()
		{
			return pivot_groups();
		});
		// the live light reload's override poll (light_reload.h); the in-world screen rescans on the new generation
		m_light_reload.poll();
#endif
	}

	void helbreath_game::poll_network()
	{
		m_screen_manager.poll_network();
	}

	void helbreath_game::close_network()
	{
		m_screen_manager.close_network();
		// SDL_Quit frees the window's cursors, so ours go while SDL is still up
		m_hardware_cursor.release();
	}

	void helbreath_game::render(renderer& target, double interpolation_alpha)
	{
		// pump the audio engine once per rendered frame on real elapsed time (fades, positional mix, reaping)
		if (m_sound_manager.has_value())
		{
			const auto now = std::chrono::steady_clock::now();
			m_sound_manager->update(std::chrono::duration<double>(now - m_last_audio_pump).count());
			m_last_audio_pump = now;
		}
		// publish the frame's interpolation factor so screens can interpolate sub-tile motion between sim steps
		if (m_screen_context.has_value())
		{
			m_screen_context->interpolation_alpha = interpolation_alpha;
		}
		// the Graphics "Player models" choice, applied live (the bridge's set_player_models writes the same field)
		if (m_model_entities.has_value() && m_screen_context.has_value())
		{
			bool wanted = m_screen_context->graphics.player_models == player_model_style::model;
#ifdef DEF_CLAUDE_TESTING
			if (m_model_bench.running)
			{
				wanted = m_model_bench.models; // the bench's mode overrides the setting, which it never writes
			}
#endif
			if (m_model_entities->models_enabled() != wanted)
			{
				m_model_entities->set_models_enabled(wanted);
			}
		}
		m_screen_manager.render(target);
#ifdef DEF_CLAUDE_TESTING
		model_bench_frame(target);
#endif

		// the game cursor above interactive screens (the OS cursor is hidden; passive screens opt out)
		const bool draw_cursor = m_screen_manager.cursor_visible() && m_screen_context.has_value();
		const bool hardware_enabled = m_screen_context.has_value() && m_screen_context->graphics.hardware_cursor;
		const bool want_hardware = draw_cursor && hardware_enabled && !m_hardware_cursor.failed();
		if (!hardware_enabled)
		{
			// switched off: the OS cursor is hidden and the built cursors are freed (a failure is forgotten)
			m_hardware_cursor.release();
		}
		else if (!draw_cursor)
		{
			// a passive screen only hides it; the built cursors stay for the return
			m_hardware_cursor.hide();
		}
		if (draw_cursor)
		{
			// the active screen picks the frame; the HD-baked art draws at the user's cursor_scale (a sanctioned
			// runtime draw-scale)
			auto& cursor_sprite = m_ui_widgets[ui_widgets::cursor];
			const std::size_t cursor_frame = m_screen_manager.cursor_frame();
			const auto cursor_piece = cursor_sprite.get_frame(cursor_frame);
			const float cursor_scale = effective_cursor_scale(m_screen_context->graphics.cursor_scale);
			m_screen_context->cursor_art_width =
				static_cast<int>(cursor_piece.logical_width() * cursor_scale + round_to_nearest);
			m_screen_context->cursor_art_height =
				static_cast<int>(cursor_piece.logical_height() * cursor_scale + round_to_nearest);
			// OUTPUT space, so the cursor crosses the whole widescreen window rather than pinning at the 4:3
			// edge; the grab hand centre-anchors so its differently sized frames do not jump
			const bool center_cursor = m_screen_manager.cursor_centered();
			rect cursor_box{};
			if (target.cursor_overlay_rect(cursor_piece.logical_width(), cursor_piece.logical_height(),
			                               cursor_scale, cursor_box))
			{
				// the software box's corner sits at the pointer; a centred frame shifts it back by its hotspot
				int hotspot_x = 0;
				int hotspot_y = 0;
				if (center_cursor)
				{
					hotspot_x = cursor_hotspot(cursor_piece.pivot_x, cursor_piece.width, cursor_box.width);
					hotspot_y = cursor_hotspot(cursor_piece.pivot_y, cursor_piece.height, cursor_box.height);
					cursor_box.x -= hotspot_x;
					cursor_box.y -= hotspot_y;
				}
				// the OS draws it at the monitor's rate (HB-0835); a failed build falls through to the software draw
				if (!want_hardware || !m_hardware_cursor.show(cursor_sprite, cursor_frame, cursor_box.width,
				                                              cursor_box.height, hotspot_x, hotspot_y))
				{
					target.begin_overlay();
					cursor_sprite.draw_scaled(target, cursor_frame, cursor_box);
					target.end_overlay();
				}
			}
			else
			{
				// the output cannot be queried: fall back to the clamped logical position, and hide an OS cursor shown
				// on an earlier frame so the two never show at once
				m_hardware_cursor.hide();
				const int cursor_w = static_cast<int>(cursor_piece.logical_width() * cursor_scale + round_to_nearest);
				const int cursor_h = static_cast<int>(cursor_piece.logical_height() * cursor_scale + round_to_nearest);
				const int cx = center_cursor
				                   ? m_screen_context->mouse_x
				                         - cursor_hotspot(cursor_piece.pivot_x, cursor_piece.width, cursor_w)
				                   : m_screen_context->mouse_x;
				const int cy = center_cursor
				                   ? m_screen_context->mouse_y
				                         - cursor_hotspot(cursor_piece.pivot_y, cursor_piece.height, cursor_h)
				                   : m_screen_context->mouse_y;
				cursor_sprite.draw_scaled(target, cursor_frame, rect{cx, cy, cursor_w, cursor_h});
			}
		}
		// one cost line per burst of UI resamples (a resize, a scale change), never per frame
		m_sharp_resampler.end_frame();
	}

#ifdef DEF_CLAUDE_TESTING
	// The mixer as the bridge reports it (get_state `audio` and the set_audio reply): the names set_audio takes.
	static nlohmann::json agent_audio_json(const sound_settings& mixer)
	{
		return nlohmann::json{{"master_muted", mixer.master_muted},
		                      {"master", mixer.master_volume},
		                      {"music", mixer.volume(sound_channel::music)},
		                      {"effects", mixer.volume(sound_channel::effect)}};
	}

	// get_state `memory`: the process's own counters and the sizes of the client's caches, in kilobytes
	// except the byte-exact clip cache the 32 MiB bound is verified against.
	static nlohmann::json agent_memory_json(const screen_context& context)
	{
		constexpr std::size_t bytes_per_kilobyte = 1024;
		nlohmann::json memory = nlohmann::json::object();
		const process_memory_usage process = query_process_memory();
		if (process.available)
		{
			memory["working_set_kb"] = process.working_set_bytes / bytes_per_kilobyte;
			memory["commit_kb"] = process.commit_bytes / bytes_per_kilobyte;
			memory["peak_working_set_kb"] = process.peak_working_set_bytes / bytes_per_kilobyte;
		}
		const sound_manager::clip_cache_usage clips = context.audio.clip_cache_stats();
		memory["clip_cache_bytes"] = clips.bytes;
		memory["clip_cache_entries"] = clips.entries;
		memory["clip_cache_budget_bytes"] = clips.budget_bytes;
		memory["tile_sheet_cache_bytes"] = context.world.tiles.resident_bytes();
		memory["minimap_cache_bytes"] = context.world.minimaps.resident_bytes();
		return memory;
	}

	std::string helbreath_game::agent_state_json()
	{
		// the get_state snapshot: the screen, a transition in flight, the cursor, the tracked mouse
		nlohmann::json state;
		state["screen"] = m_screen_manager.current_screen_id();
		state["transitioning"] = m_screen_manager.is_transitioning();
		state["cursor_visible"] = m_screen_manager.cursor_visible();
		// WHICH character this client plays, so a multi-client run can attribute its evidence; absent on menus
		const screen::agent_identity identity = m_screen_manager.current_screen_identity();
		if (!identity.character.empty())
		{
			state["character"] = identity.character;
		}
		if (identity.object_id != 0)
		{
			state["object_id"] = identity.object_id;
		}
		// the round trip the Settings System tab shows, flat so a wait_for condition can read it
		if (m_session.has_server_ping)
		{
			state["server_ping_ms"] = m_session.server_ping_ms;
		}
		if (m_screen_context.has_value())
		{
			state["mouse_x"] = m_screen_context->mouse_x;
			state["mouse_y"] = m_screen_context->mouse_y;
			state["audio"] = agent_audio_json(m_screen_context->sound);
			state["memory"] = agent_memory_json(*m_screen_context);
			// flat, so a wait_for can read them (HB-0838)
			state["reduce_input_lag"] = m_screen_context->graphics.reduce_input_lag;
			state["frames_in_flight"] = m_screen_context->target.agent_frames_in_flight();
		}
		// the modifier latch as FLAT keys, since a wait_for condition reads only top-level keys
		state["latch_shift"] = m_agent_modifier_latch.shift;
		state["latch_ctrl"] = m_agent_modifier_latch.ctrl;
		state["latch_alt"] = m_agent_modifier_latch.alt;
		// the world's own keys (map, sky_time01, spawned, windows); a menu adds none
		state["spawned"] = false;
		const nlohmann::json screen_state = nlohmann::json::parse(m_screen_manager.current_screen_state(), nullptr, false);
		if (screen_state.is_object())
		{
			state.update(screen_state);
		}
		return state.dump();
	}

	agent_front helbreath_game::agent_front_at(int logical_x, int logical_y)
	{
		return m_screen_manager.current_screen_front_at(logical_x, logical_y);
	}

	std::string helbreath_game::agent_probe(int logical_x, int logical_y)
	{
		return m_screen_manager.current_screen_probe(logical_x, logical_y);
	}

	std::vector<pivot_reload_group> helbreath_game::pivot_groups()
	{
		// the map object art (with its shadow bakes, in the same anchor space), the two UI groups, the item icons
		std::vector<pivot_reload_group> groups{
			pivot_reload_group{std::string(objects_group), &m_object_sprites, &m_object_shadows},
			pivot_reload_group{std::string(ui_widgets_group), &m_ui_widgets, nullptr},
			pivot_reload_group{std::string(ui_screens_group), &m_ui_screens, nullptr},
			pivot_reload_group{std::string(item_catalog::item_atlas_group), &m_item_atlases, nullptr,
			                   {item_catalog::atlas_sheet_names.begin(), item_catalog::atlas_sheet_names.end()}},
		};
		// each dynamic object's own sheet with its stump and mask, at their slots of the dynamic sprite collection
		for (const object_art::sheet& own : object_art::sheets())
		{
			groups.push_back(pivot_reload_group{own.folder, &m_dynamic_sprites, &m_dynamic_shadows,
			                                    {own.names.begin(), own.names.end()}, own.slot});
		}
		// each widget family sheet lives in its own slot of the ui_widgets collection (HB-0546)
		for (const ui_widgets::family_sheet& family : ui_widgets::family_sheets)
		{
			groups.push_back(pivot_reload_group{std::string(family.group), &m_ui_widgets, nullptr, {}, family.slot});
		}
		return groups;
	}

	std::string helbreath_game::agent_reload_pivots(std::string_view archive, std::string_view entry,
	                                                std::string_view dir)
	{
		const std::string report = pivot_reload_json(m_pivot_reload.reload(pivot_groups(), archive, entry, dir));
		// the in-world screen measures object art rects from these pivots (HB-0340)
		m_screen_manager.current_screen_pivots_reloaded();
		return report;
	}

	std::string helbreath_game::agent_reload_lights()
	{
		return m_light_reload.reload_json();
	}

	void helbreath_game::agent_attached(bool attached)
	{
		m_agent_attached = attached;
		if (!attached)
		{
			m_agent_god = false; // god belongs to one attachment; a re-attach starts without it
		}
		m_screen_manager.current_screen_agent_attached(attached, m_agent_god);
	}

	bool helbreath_game::agent_set_god(bool on, std::string& reply_json, std::string& error)
	{
		// The request itself proves an agent is connected: the per-frame attach runs after the bridge poll that
		// accepted it, so a first call on a fresh connection would otherwise arrive "not attached yet".
		m_agent_attached = true;
		m_agent_god = on;
		m_screen_manager.current_screen_agent_attached(true, m_agent_god); // hand it over now: the reply reports the send
		const std::uint8_t wanted = agent_flags_for(true, m_agent_god);
		nlohmann::json reply;
		reply["god"] = m_agent_god;
		reply["flags_wanted"] = wanted;
		reply["sent"] = m_screen_manager.current_screen_agent_flags_in_sync(wanted);
		reply_json = reply.dump();
		return true;
	}

	bool helbreath_game::agent_debug_kill()
	{
		return m_screen_manager.current_screen_debug_kill();
	}

	bool helbreath_game::agent_debug_status(std::string_view status, std::uint32_t duration_ms,
	                                        std::uint32_t target_object_id, std::string& detail)
	{
		return m_screen_manager.current_screen_debug_status(status, duration_ms, target_object_id, detail);
	}

	bool helbreath_game::agent_preview_status(std::string_view internal_name)
	{
		return m_screen_manager.current_screen_preview_status(internal_name);
	}

	std::vector<agent_widget> helbreath_game::agent_widgets()
	{
		return m_screen_manager.current_screen_widgets();
	}

	bool helbreath_game::agent_model_bench_start(int count, bool models, double seconds, bool lineup,
	                                             std::string& error)
	{
		if (m_model_bench.running)
		{
			error = "a model_bench is already running";
			return false;
		}
		if (!m_screen_context.has_value() || !m_model_entities.has_value())
		{
			error = "the game is not up yet";
			return false;
		}
		agent_world_request spawn{};
		spawn.command = agent_world_command::model_bench_spawn;
		spawn.bench_count = count;
		spawn.bench_lineup = lineup;
		std::string spawned_json;
		if (!m_screen_manager.current_screen_world(spawn, spawned_json, error))
		{
			return false; // not in the world
		}
		const nlohmann::json spawned = nlohmann::json::parse(spawned_json, nullptr, false);
		const std::size_t placed = spawned.is_object() ? spawned.value("spawned", std::size_t{0}) : 0;
		if (placed == 0)
		{
			error = "model_bench found no free tile around the player for a dummy";
			return false;
		}
		m_model_bench = model_bench_run{};
		m_model_bench_reply.reset();
		m_model_bench.spawned = placed;
		m_model_bench.running = true;
		m_model_bench.models = models; // an override on the player-models sync; the setting is never written
		m_model_bench.count = count;
		m_model_bench.seconds = seconds;
		const auto reserved = static_cast<std::size_t>(std::ceil(seconds * model_bench_reserved_fps));
		for (std::vector<double>* series : {&m_model_bench.frame_ms, &m_model_bench.prepare_ms,
		                                    &m_model_bench.atlas_render_ms, &m_model_bench.composite_ms})
		{
			series->reserve(reserved);
		}
		const auto now = std::chrono::steady_clock::now();
		m_model_bench.measure_from = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
			                                   std::chrono::duration<double>(model_bench_warmup_seconds));
		m_model_bench.measure_until = m_model_bench.measure_from +
		                              std::chrono::duration_cast<std::chrono::steady_clock::duration>(
			                              std::chrono::duration<double>(seconds));
		return true;
	}

	bool helbreath_game::agent_model_bench_result(std::string& reply_json)
	{
		if (!m_model_bench_reply.has_value())
		{
			return false;
		}
		reply_json = std::move(*m_model_bench_reply);
		m_model_bench_reply.reset();
		return true;
	}

	void helbreath_game::model_bench_frame(const renderer& target)
	{
		if (!m_model_bench.running)
		{
			return;
		}
		const auto now = std::chrono::steady_clock::now();
		model_bench_run& bench = m_model_bench;
		// a map change or a logout drops the dummies with the world's entities: the run ends there, as a failure
		agent_world_request status{};
		status.command = agent_world_command::model_bench_status;
		std::string status_json;
		std::string status_error;
		const bool in_world = m_screen_manager.current_screen_world(status, status_json, status_error);
		const nlohmann::json alive = nlohmann::json::parse(status_json, nullptr, false);
		if (!in_world || !alive.is_object() || alive.value("alive", std::size_t{0}) == 0)
		{
			finish_model_bench("model_bench ended early: the world was left (a map change or a logout)");
			return;
		}
		// a frame is the time from the last render to this one: the whole loop (update, draw, present)
		if (bench.has_last_frame && bench.last_frame >= bench.measure_from)
		{
			bench.frame_ms.push_back(std::chrono::duration<double, std::milli>(now - bench.last_frame).count());
			const player_model_renderer::frame_stats& stats = m_model_entities->last_stats();
			const renderer::model_output_stats output = target.last_model_output_stats();
			bench.prepare_ms.push_back(stats.prepare_ms);
			bench.atlas_render_ms.push_back(stats.atlas_render_ms);
			bench.composite_ms.push_back(bench.models ? output.composite_ms : 0.0);
			bench.bodies_total += stats.bodies;
			bench.modelled_total += stats.modelled;
			bench.fallbacks_total += stats.sprite_fallbacks;
			// sprite bodies use no atlas: its stats stay zero rather than show a page left from an earlier run
			if (bench.models)
			{
				bench.pages_max = std::max(bench.pages_max, output.pages);
				bench.cells_max = std::max(bench.cells_max, stats.cells);
				bench.cells_per_page = output.cells_per_page;
				bench.cell_side = output.cell_side;
			}
		}
		bench.last_frame = now;
		bench.has_last_frame = true;
		if (now >= bench.measure_until)
		{
			finish_model_bench({});
		}
	}

	void helbreath_game::finish_model_bench(std::string_view failure)
	{
		model_bench_run& bench = m_model_bench;
		bench.running = false; // the next frame's sync puts the bodies back as the setting says
		agent_world_request clear{};
		clear.command = agent_world_command::model_bench_clear;
		std::string ignored_reply;
		std::string ignored_error;
		static_cast<void>(m_screen_manager.current_screen_world(clear, ignored_reply, ignored_error)); // a left world took them already
		if (!failure.empty())
		{
			m_model_bench_reply = nlohmann::json{{"error", failure}, {"frames", bench.frame_ms.size()}}.dump();
			return;
		}
		// mean and nearest-rank percentiles of one series
		const auto summary = [](std::vector<double> values)
		{
			nlohmann::json out = nlohmann::json::object();
			if (values.empty())
			{
				return out;
			}
			std::ranges::sort(values);
			// the nearest rank: the ceil(share x n)-th smallest, one-based
			const auto rank = [&values](double share)
			{
				const double ordinal = std::ceil(share * static_cast<double>(values.size()));
				const std::size_t index = ordinal < 1.0 ? 0 : static_cast<std::size_t>(ordinal) - 1;
				return values[std::min(index, values.size() - 1)];
			};
			constexpr double median = 0.5;
			constexpr double p95 = 0.95;
			constexpr double p99 = 0.99;
			out["mean"] = std::accumulate(values.begin(), values.end(), 0.0) / static_cast<double>(values.size());
			out["p50"] = rank(median);
			out["p95"] = rank(p95);
			out["p99"] = rank(p99);
			out["max"] = values.back();
			return out;
		};
		const double frames = static_cast<double>(std::max<std::size_t>(bench.frame_ms.size(), 1));
		nlohmann::json reply;
		reply["mode"] = bench.models ? "model" : "sprite";
		reply["count"] = bench.count;
		reply["spawned"] = bench.spawned;
		reply["seconds"] = bench.seconds;
		reply["warmup_seconds"] = model_bench_warmup_seconds;
		reply["frames"] = bench.frame_ms.size();
		reply["frame_ms"] = summary(bench.frame_ms);
		reply["prepass_ms"] = summary(bench.prepare_ms);
		reply["atlas_render_ms"] = summary(bench.atlas_render_ms);
		reply["composite_ms"] = summary(bench.composite_ms);
		reply["atlas"] = {{"pages_max", bench.pages_max}, {"cells_max", bench.cells_max},
		                  {"cells_per_page", bench.cells_per_page}, {"cell_side", bench.cell_side}};
		reply["bodies_per_frame"] = {{"offered", static_cast<double>(bench.bodies_total) / frames},
		                             {"modelled", static_cast<double>(bench.modelled_total) / frames},
		                             {"sprite_fallbacks", static_cast<double>(bench.fallbacks_total) / frames}};
		// the setting the bodies return to (the bench never wrote it)
		const bool setting_models = m_screen_context.has_value() &&
		                            m_screen_context->graphics.player_models == player_model_style::model;
		reply["setting_mode"] = setting_models ? "model" : "sprite";
		m_model_bench_reply = reply.dump();
	}

	void helbreath_game::agent_frame_presented()
	{
		m_screen_manager.note_frame_presented();
	}

	bool helbreath_game::agent_set_audio(const agent_audio_request& request, std::string& reply_json,
	                                     std::string& error)
	{
		if (!m_screen_context.has_value())
		{
			error = "set_audio needs a running client";
			return false;
		}
		sound_settings& mixer = m_screen_context->sound;
		const auto in_range = [](int percent) { return percent >= min_sound_volume && percent <= max_sound_volume; };
		if ((request.master && !in_range(*request.master)) || (request.music && !in_range(*request.music)) ||
		    (request.effects && !in_range(*request.effects)))
		{
			error = std::format("set_audio volumes are percentages, {}..{}", min_sound_volume, max_sound_volume);
			return false;
		}
		const bool changes = request.master_muted || request.master || request.music || request.effects;
		if (request.master_muted)
		{
			mixer.master_muted = *request.master_muted;
		}
		if (request.master)
		{
			mixer.master_volume = *request.master;
		}
		if (request.music)
		{
			mixer.channel_volume[static_cast<std::size_t>(sound_channel::music)] = *request.music;
		}
		if (request.effects)
		{
			mixer.channel_volume[static_cast<std::size_t>(sound_channel::effect)] = *request.effects;
		}
		// the same two callbacks the Settings sliders run: playing voices adopt the mix now, the file only on request
		if (changes && m_screen_context->apply_audio_settings)
		{
			m_screen_context->apply_audio_settings();
		}
		const bool persisted = request.persist && changes && m_screen_context->persist_sound_settings;
		if (persisted)
		{
			m_screen_context->persist_sound_settings();
		}
		nlohmann::json reply = agent_audio_json(mixer);
		reply["persisted"] = persisted;
		reply_json = reply.dump();
		return true;
	}

	bool helbreath_game::agent_world(const agent_world_request& request, std::string& reply_json, std::string& error)
	{
		if (request.command == agent_world_command::set_god)
		{
			return agent_set_god(request.god, reply_json, error); // game-level: works before the world is entered
		}
		return m_screen_manager.current_screen_world(request, reply_json, error);
	}

	input_modifiers helbreath_game::agent_set_modifier_latch(std::optional<bool> shift, std::optional<bool> ctrl,
	                                                         std::optional<bool> alt)
	{
		// a key GIVEN sets its latch, a key OMITTED keeps it; applied once per frame in set_input_modifiers
		if (shift.has_value())
		{
			m_agent_modifier_latch.shift = *shift;
		}
		if (ctrl.has_value())
		{
			m_agent_modifier_latch.ctrl = *ctrl;
		}
		if (alt.has_value())
		{
			m_agent_modifier_latch.alt = *alt;
		}
		return m_agent_modifier_latch;
	}

	bool helbreath_game::agent_model_atlas(renderer& target, const std::filesystem::path& output_path,
	                                       std::string& reply_json, std::string& error)
	{
		// the showcase: each sex in its bind pose facing south, then sampled clip frames at other facings, so one dump
		// shows the skinning, the camera's turn and the underwear's tint
		constexpr color showcase_skin = untinted_color; // skin id 1, the identity row: the model's base tone alone
		constexpr color showcase_underwear{70, 96, 160, 255};
		constexpr float south = 180.0f;
		constexpr float south_east = 135.0f;
		constexpr float east = 90.0f;
		constexpr float south_west = 225.0f;
		constexpr float west = 270.0f;
		constexpr float stand_time_seconds = 0.5f;
		constexpr float attack_time_seconds = 0.6f;
		constexpr float walk_time_seconds = 0.3f;
		constexpr float cast_time_seconds = 1.0f;
		if (!m_assets.has_value())
		{
			error = "the archive set is not mounted";
			return false;
		}
		player_model_library* const library = m_model_entities.has_value() ? m_model_entities->library() : nullptr;
		if (library == nullptr)
		{
			error = "the player models did not load, or this backend has no model path (Vulkan only; the log says which)";
			return false;
		}
		const appearance::appearance_tints tints{showcase_skin, showcase_underwear, untinted_color};
		const auto showcase = [&tints](model_sex sex, std::string_view clip, float time, float facing)
		{
			model_instance instance{};
			instance.sex = sex;
			instance.pose = model_clip_sample{clip, time, true};
			instance.facing_degrees = facing;
			instance.tints = tints;
			return instance;
		};
		const std::array<model_instance, 6> instances{
			showcase(model_sex::male, std::string_view(), 0.0f, south),
			showcase(model_sex::male, "stand_combat", stand_time_seconds, south_east),
			showcase(model_sex::male, "attack_combat", attack_time_seconds, east),
			showcase(model_sex::female, std::string_view(), 0.0f, south),
			showcase(model_sex::female, "walk_peace", walk_time_seconds, south_west),
			showcase(model_sex::female, "spell_charge", cast_time_seconds, west),
		};
		std::vector<model_draw> draws;
		std::vector<std::size_t> sources;
		library->resolve(instances, draws, sources);
		std::vector<model_cell> cells(draws.size());
		// into the renderer's own showcase target: the live atlas, which this frame's body draws sample, is untouched
		std::size_t drawn = 0;
		if (!target.save_model_showcase(draws, cells, output_path, drawn))
		{
			error = "the atlas read-back or the PNG write failed";
			return false;
		}
		nlohmann::json reply;
		reply["path"] = output_path.string();
		reply["drawn"] = drawn;
		nlohmann::json listed = nlohmann::json::array();
		for (std::size_t index = 0; index < drawn; ++index)
		{
			const model_instance& instance = instances[sources[index]];
			const rect& source = cells[index].source;
			listed.push_back({{"sex", instance.sex == model_sex::male ? "male" : "female"},
			                  {"page", cells[index].page},
			                  {"texels_per_pixel", cells[index].texels_per_pixel},
			                  {"clip", instance.pose.clip.empty() ? std::string_view("bind") : instance.pose.clip},
			                  {"time", instance.pose.time_seconds},
			                  {"facing", instance.facing_degrees},
			                  {"cell", {source.x, source.y, source.width, source.height}},
			                  {"anchor", {cells[index].anchor_x, cells[index].anchor_y}}});
		}
		reply["cells"] = listed;
		reply_json = reply.dump();
		return true;
	}

	bool helbreath_game::agent_set_player_models(bool on, const renderer& target, std::string& reply_json,
	                                             std::string& error)
	{
		if (!m_model_entities.has_value())
		{
			error = "the player compositor is not built yet";
			return false;
		}
		// through the Graphics setting itself, so the Settings row shows it and the per-frame sync keeps it; unsaved
		// (a test switch, never written to client.json unless the row is changed and saved)
		if (m_screen_context.has_value())
		{
			m_screen_context->graphics.player_models = on ? player_model_style::model : player_model_style::sprite;
		}
		m_model_entities->set_models_enabled(on);
		// asked now, so the reply says whether bodies will really draw in 3D or fall back to the sprites
		const bool available = !on || m_model_entities->library() != nullptr;
		nlohmann::json reply;
		reply["mode"] = on ? "model" : "sprite";
		reply["available"] = available;
		const player_model_renderer::frame_stats& stats = m_model_entities->last_stats();
		reply["last_frame"] = {{"bodies", stats.bodies}, {"poses", stats.poses}, {"modelled", stats.modelled},
		                       {"sprite_fallbacks", stats.sprite_fallbacks}, {"morphed_poses", stats.morphed}};
		// the atlas pages and the output-space composite: cells at cell_side texels, texels_per_pixel per world px
		const renderer::model_output_stats output = target.last_model_output_stats();
		reply["atlas"] = {{"pages", output.pages}, {"cells_per_page", output.cells_per_page},
		                  {"cell_side", output.cell_side}, {"texels_per_pixel", output.texels_per_pixel}};
		reply["composite"] = {{"draws", output.composited_draws}, {"scopes", output.capture_scopes}};
		reply_json = reply.dump();
		return true;
	}

	bool helbreath_game::agent_self_tests(std::string& reply_json, std::string& error)
	{
		if (!m_assets.has_value() || !m_content_cache.has_value())
		{
			error = "the archives and the content cache are not loaded yet";
			return false;
		}
		using checks = hb::shared::util::self_test_checks;
		static_cast<void>(checks::take_failures()); // drop the failures an earlier caller left
		nlohmann::json suites = nlohmann::json::array();
		bool all_ok = true;
		const auto run_suite = [&](std::string_view name, const auto& suite)
		{
			const std::uint32_t passed_before = checks::passed();
			const std::uint32_t total_before = checks::total();
			const bool ok = suite();
			const std::uint32_t total = checks::total() - total_before;
			const std::uint32_t passed = checks::passed() - passed_before;
			const bool suite_ok = ok && passed == total;
			all_ok = all_ok && suite_ok;
			suites.push_back({{"name", name}, {"passed", passed}, {"total", total}, {"ok", suite_ok},
			                  {"fails", checks::take_failures()}});
		};
		run_suite("content_cache", [&]() { return content_cache::self_test(m_content_cache->directory()); });
		run_suite("item_affix", []() { return item_text::affix_self_test(); });
		run_suite("player_model", [&]() { return player_model_self_test(*m_assets); });
		nlohmann::json reply;
		reply["suites"] = suites;
		reply["ok"] = all_ok;
		reply_json = reply.dump();
		return true;
	}

	bool helbreath_game::agent_model_items_probe(std::string& reply_json, std::string& error)
	{
		if (!m_model_entities.has_value())
		{
			error = "the player compositor is not built yet";
			return false;
		}
		nlohmann::json bodies = nlohmann::json::array();
		for (const player_model_renderer::items_probe& probe : m_model_entities->last_items_probes())
		{
			nlohmann::json meshes = nlohmann::json::array();
			for (const player_model_renderer::item_piece_probe& piece : probe.meshes)
			{
				meshes.push_back({{"key", piece.key}, {"display_id", piece.display_id}});
			}
			bodies.push_back({{"id", probe.id}, {"meshes", meshes}, {"fallback", probe.fallback},
			                  {"hidden_zones", probe.hidden_zones}, {"overlays", probe.overlays},
			                  {"action", probe.action}, {"clip", probe.clip}, {"from_clip", probe.from_clip},
			                  {"blend_weight", probe.blend_weight}, {"cover_group", probe.group},
			                  {"from_cover_group", probe.from_group}});
		}
		nlohmann::json reply;
		reply["bodies"] = bodies;
		reply_json = reply.dump();
		return true;
	}

	bool helbreath_game::agent_doll_probe(std::optional<int> time_ms, std::optional<bool> morph,
	                                      std::optional<bool> underwear, std::string& reply_json, std::string& error)
	{
		if (!m_model_entities.has_value())
		{
			error = "the player compositor is not built yet";
			return false;
		}
		constexpr float milliseconds_per_second = 1000.0f;
		player_model_doll& doll = m_model_entities->doll();
		doll.set_fixed_time(time_ms.has_value()
		                        ? std::optional<float>(static_cast<float>(*time_ms) / milliseconds_per_second)
		                        : std::nullopt);
		if (morph.has_value())
		{
			doll.set_morph_enabled(*morph);
		}
		if (underwear.has_value())
		{
			doll.set_underwear_shown(*underwear);
		}
		// the last draw's (the hold applies from the next frame)
		const player_model_doll::probe& probe = doll.last_probe();
		const auto grip = [](const player_model_doll::grip_probe& g)
		{ return nlohmann::json{{"x", g.x}, {"y", g.y}, {"degrees", g.degrees}}; };
		nlohmann::json reply;
		reply["drawn"] = probe.drawn;
		reply["sex"] = probe.sex;
		reply["cell_side"] = probe.cell_side;
		reply["pixels"] = {probe.pixels.x, probe.pixels.y, probe.pixels.width, probe.pixels.height};
		reply["art_px_per_metre"] = probe.art_px_per_metre;
		reply["feet"] = {probe.feet_x, probe.feet_y};
		reply["time_seconds"] = probe.time_seconds;
		reply["morph_weights"] = probe.morph_weights;
		reply["right_grip"] = grip(probe.right);
		reply["left_grip"] = grip(probe.left);
		reply_json = reply.dump();
		return true;
	}
#endif

} // namespace hb::client
