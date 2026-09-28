#include "helbreath_game.h"

#include "account_create_screen.h"
#include "asset_ids.h"
#include "character_create_screen.h"
#include "character_select_screen.h"
#include "emoji_store.h"
#include "exit_screen.h"
#include "in_game_screen.h"
#include "item_catalog.h"
#include "light_emitters.h"
#include "lang.h"
#include "loading_screen.h"
#include "map_environment.h"
#include "login_screen.h"
#include "main_menu_screen.h"
#include "settings_screen.h"
#include "sound_bindings.h"
#include "sound_catalog.h"
#include "splash_screen.h"

#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#ifdef DEF_CLAUDE_TESTING
#include <nlohmann/json.hpp>
#endif

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace hb::client
{
	namespace
	{

		// The original renders its text in Tahoma 16px (DXC_ddraw.cpp CreateFont).
		constexpr float body_text_height = 14.0f;
		constexpr float label_text_height = 11.0f; // the small kit button label font, shared via screen_context
		// The UI icon face's bake height. Icon glyphs are an em square, so this IS the icon's on-screen size.
		// Deliberately smaller than the 14px body text: the icons are inline MARKERS beside a label, so they
		// read as an annotation on the words rather than as another word.
		constexpr float icon_height = 9.0f;

		// The two decorative script faces. Both sit at 20 logical px because that is the glyph box the
		// sprite-font banks they replaced were pre-rendered at (bank 00 was a uniform 20px), so titles and
		// damage numbers keep the on-screen size they have always had - only their crispness changes.
		constexpr float title_text_height = 20.0f;
		constexpr float damage_text_height = 20.0f;

	} // namespace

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
		// Mount the shipping .hba asset set (data/*.hba) - the drop-in replacement for the loose .pak
		// tree. File-backed and lazy, so mounting every archive (incl. the split minimaps) is cheap.
		// Mounted first: every shipped asset (fonts, data JSON, sprites, audio) now reads from here.
		m_assets.emplace(asset_root / "data");

		// The shipped emoji set is DATA (general.hba: data/emoji.json), and it has to be read before the
		// fonts below because the colour emoji atlas bakes exactly the codepoints it lists. A failure here
		// is deliberately NOT fatal - the store is left empty and the emoji faces fall back to a face that
		// carries no emoji, so a broken data file costs the emoji rather than the whole client.
		if (!emoji_store::load(*m_assets))
		{
			log::error("emoji set unavailable - the client will render no emoji");
		}

		// Bootstrap preload: fonts, the loading/splash screens and their widgets load
		// first, synchronously, so something is on screen from the very first frame.
		//
		// Every TrueType size the client draws with now comes out of one size cache. The faces are
		// registered from the archive VFS (general.hba: fonts/*.ttf) and each SIZE bakes on demand, so a
		// surface asks for the size it wants instead of resampling whichever fixed size happened to exist.
		//
		// Every face here is redistributable, and no proprietary font is loaded or shipped: the body face is
		// Open Sans (SIL OFL 1.1), the icon face Material Icons Outlined (Apache 2.0), the emoji face Noto
		// Color Emoji COLRv1 (OFL 1.1). Their licences travel in stage/client/licenses, which the client
		// deploy copies next to the exe. (Open Sans took over from Tahoma, which is Microsoft's and carries
		// no redistribution grant - shipping that inside the archive had been a licence violation.)
		//
		// The dialog bindings pin at the EFFECTIVE ui scale, not the raw setting: the dialogs render through
		// effective_ui_scale (the raw value times ui_scale_reference), so pinning at the raw value would leave
		// every dialog glyph baked at one density and drawn at 0.75x of it - a resample rather than a 1:1
		// blit, and it would break the exact cancellation in draw_glyph_run that keeps a line's glyphs on one
		// baseline.
		m_fonts.emplace(target, target.logical_scale(), effective_ui_scale(settings.ui_scale));
		if (!m_fonts->load_faces(*m_assets))
		{
			return false;
		}
		// The eight bindings screen_context hands out, pinned so their references stay valid while the cache
		// re-bakes them in place on a resolution or UI-scale change. Same faces, same logical sizes and the
		// same two densities the client drew with before - the cache is only what mints them now.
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

		// ui_screens are full-screen backdrops: load them LINEAR so a higher-res source scales to fill smoothly
		// (chrome in ui_widgets stays NEAREST/crisp).
		if (!m_ui_screens.load_group(target, *m_assets, "sprites/ui_screens", 0, true))
		{
			return false;
		}
		// ui_widgets art is baked ui_widgets::bake_density x its on-screen size; the client draws at
		// atlas / bake_density (the archive is resolution-agnostic, like the original pak byte layout)
		if (!m_ui_widgets.load_group(target, *m_assets, "sprites/ui_widgets", 0, false, ui_widgets::bake_density))
		{
			return false;
		}

		// The damage face is pinned at SCREEN density: the numbers are drawn in the UI overlay pass, so this
		// puts them on the display's own pixel grid instead of magnifying with the world the way the
		// fixed-resolution sprite bank did.
		try
		{
			m_font_damage = &m_fonts->pin(font_face::damage, damage_text_height, font_density::screen);
			// The COLOUR emoji face, also at SCREEN density. Chat is its per-frame consumer (the log, the
			// input line, the picker and the say bubbles), and a lazily minted full-colour atlas is one the
			// cache's LRU may evict while a caller still holds the reference - so it is pinned, which also
			// mints it under the loading screen instead of on the first line somebody types.
			m_font_emoji = &m_fonts->pin(font_face::emoji, emoji_store::emoji_face_height, font_density::screen);
		}
		catch (const std::exception& error)
		{
			log::error("damage font load failed: {}", error.what());
			return false;
		}
		const std::vector<std::uint8_t> lang_bytes = m_assets->read_data("data/lang.json");
		if (!lang::load(lang_bytes))
		{
			return false;
		}
		// The shared asset holders that screen_context hands out by reference are CONSTRUCTED here but not
		// loaded: their data (item catalog + atlases, static-map object art, data JSON, content cache, sound)
		// loads on the loading screen under the progress bar (see m_loading_stages below), not here against a
		// blank window before the splash. The player/creature compositors load their art lazily on first draw;
		// the entity registry stays empty until the loading screen fills it.

		m_entities.emplace(target, *m_assets);
		m_creatures.emplace(target, *m_assets, m_entity_registry);
		m_content_cache.emplace(asset_root / "cache");
#ifdef DEF_CLAUDE_TESTING
		// the live pivot reload derives its default watch directory from the runtime root (pivot_reload.h)
		m_pivot_reload.configure(asset_root);
#endif
		// the sound-engine device init is NON-FATAL (a device-less machine runs silent, the 1999 behavior); its
		// manifests + catalog verify load later on the loading screen. Volumes apply now (catalog-independent).
		m_sound_manager.emplace(*m_assets);
		m_sound_manager->apply_settings(sound_cfg);
		m_screen_context.emplace(screen_context{m_ui_screens, m_ui_widgets, m_item_atlases, m_object_sprites,
		                                        m_object_shadows, m_effect_player, screen_faces->regular,
		                                        screen_faces->bold, screen_faces->title, *m_font_damage,
		                                        screen_faces->label, screen_faces->icon, *m_font_emoji, *m_fonts,
		                                        m_screen_manager,
		                                        target, asset_root, *m_assets, m_session, *m_content_cache,
		                                        [this]() { m_quit_requested = true; }, *m_entities,
		                                        *m_creatures, m_entity_registry,
		                                        settings, std::move(persist_settings),
		                                        game_cfg, std::move(persist_game), std::move(apply_display),
			                                        dialog_faces->regular, dialog_faces->bold,
			                                        dialog_faces->label, dialog_faces->icon,
			                                        dialog_faces->title,
			                                        [this]() { retarget_dialog_fonts(); },
			                                        *m_sound_manager, sound_cfg, std::move(persist_sound),
			                                        [this, &sound_cfg]() { m_sound_manager->apply_settings(sound_cfg); }, m_loading_stages});
		m_screen_manager.set_context(*m_screen_context);

		// The bulk asset load, split into labelled phases the loading screen runs one at a time under its
		// progress bar (see loading_screen). Each phase is a lang.json category label + a blocking load that
		// fills the (still-empty) asset holders constructed above. Splash/loading essentials already loaded
		// in initialize() above; everything else waits until the loading screen so it runs under the bar.
		m_loading_stages.clear();
		m_loading_stages.push_back(loading_stage{"loading.step_data", [this]()
		{
			// data-driven JSON: item display catalog, per-map lighting environments, the creature/npc
			// display_id->pak registry, the sound/music manifests, and the persisted content cache (the prior
			// session localization + archetype presets). All non-fatal except the item catalog itself.
			// data/light_emitters.json is no longer read: placed lamps were deleted with the rest of the
			// bespoke emitters (.claude/design/plans/partial/lighting-rework.md 1a) and will come back as field contributors.
			static_cast<void>(item_catalog::load(m_assets->read_data("data/items.json")));
			static_cast<void>(light_emitters::load(m_assets->read_data("data/light_emitters.json")));
			static_cast<void>(map_environment::load(m_assets->read_data("data/map_environments.json")));
			static_cast<void>(m_entity_registry.load_from_bytes(m_assets->read_data("data/entity_registry.json")));
			static_cast<void>(sound_catalog::load(m_assets->read_data("data/sounds.json"), m_assets->read_data("data/music.json")));
			// what PLAYS each sound (creature/action, weapon class, named events, per-map music). Kept
			// apart from the catalog so a binding edit never touches the registry - and small enough that
			// the whole set loads here rather than being staged per screen.
			static_cast<void>(sound_bindings::load(*m_assets));
			m_content_cache->load(cache_resources::all);
		}});
		m_loading_stages.push_back(loading_stage{"loading.step_maps", [this, &target]()
		{
			// the GLOBAL static-map object art (objects.pak sprites + their projected shadows): one
			// map-independent file, decoded once here so entering a map or teleporting never re-pays for it.
			static_cast<void>(m_object_sprites.load_group(target, *m_assets, "sprites/objects"));
			static_cast<void>(m_object_shadows.load(*m_assets, "sprites/objects"));
		}});
		m_loading_stages.push_back(loading_stage{"loading.step_effects", [this, &target]()
		{
			// The effect catalogue and its PER-PIXEL LIGHTMAPS. This belongs here and nowhere else: the bake
			// walks every frame of every lit sheet, thresholds each pixel and blurs the result eight times, so
			// it has to run under the progress bar rather than on map entry or on the first cast of a fight
			// (user; .claude/design/effects.md 10c, lighting plan 10a).
			if (!m_effect_player.load(*m_assets))
			{
				log::error("effect catalogue failed to load - magic will not draw");
			}
			m_effect_player.preload_lights(target, *m_assets);
		}});
		m_loading_stages.push_back(loading_stage{"loading.step_sprites", [this, &target]()
		{
			// the item icon sheets (ground / pack / equip) the catalog frame indices index into.
			static_cast<void>(m_item_atlases.load_group(target, *m_assets, "sprites/item_atlases", 0, false));
		}});
		m_loading_stages.push_back(loading_stage{"loading.step_ready", [this]()
		{
			// final readiness: the catalog frames + model paks resolve against the atlas, and the sound manifest
			// declared ids exist in the archives.
			const bool assets_ready = item_catalog::verify(*m_assets);
			static_cast<void>(sound_catalog::verify(*m_assets));
			log::info("loading: assets_ready={}", assets_ready);
		}});

#ifdef DEF_CLAUDE_TESTING
		// Boot straight into a named screen so the MCP bridge can drive from there. A direct boot bypasses the
		// splash -> loading flow that normally runs the bulk asset load, so run every phase synchronously here
		// first (except when headed to the loading screen itself, which runs them, or booting normally).
		if (!debug_start_screen.empty() && debug_start_screen != "loading")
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
		else if (debug_start_screen == "loading")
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
		return true;
	}

	void helbreath_game::handle_event(const event& incoming)
	{
		// cursor position lives in the context: the cursor draw and every screen's
		// hover logic read the same value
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
		// OR the agent bridge's latch over the hardware state (game::agent_set_modifier_latch). This
		// function overwrites all three flags from SDL_GetModState every frame, which is precisely why no
		// held modifier was injectable before: an event's shift/ctrl reached only the few key CHORDS that
		// read it and was erased everywhere else. OR-ing rather than replacing keeps a REAL held key
		// working while a bridge session is latched - the person watching the window is a second input
		// source, not a competitor.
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
		// The four faces every screen draws with, at one density. The label face is the same body face at a
		// smaller logical size - which is the point of a size cache: a size is an argument, not a font.
		//
		// The COLOUR emoji face is NOT on this list, but it is no longer unpinned either: chat emoji shipped,
		// so it is pinned once at SCREEN density in initialize() beside the damage face. It is not here
		// because this function is called for BOTH densities and the emoji face has no dialog-density
		// consumer - the say bubbles draw at screen density and the scaled chat block resolves its own size
		// through the cache. MEASURED at the 1920x1080 default (x2.25 device scale, 60 authored codepoints):
		// 12.79 ms and a 256x256 colour atlas at 256 KiB, once at boot and again on a resolution change.
		// That is well under the ~25 ms / half a mebibyte the old note quoted for pinning it at BOTH
		// densities, and it now buys a face something draws every frame.
		return bound_fonts{m_fonts->pin(font_face::body, body_text_height, density),
		                   m_fonts->pin(font_face::body_bold, body_text_height, density),
		                   m_fonts->pin(font_face::body, label_text_height, density),
		                   m_fonts->pin(font_face::icons, icon_height, density),
		                   m_fonts->pin(font_face::title, title_text_height, density)};
	}

	void helbreath_game::on_display_changed(float logical_scale)
	{
		// The display magnification moved (a fullscreen toggle or resolution change), so every atlas is now
		// baked at the wrong density - and these atlases are NEAREST-sampled, so a stale density is a
		// visible resample rather than a rounding error. The cache re-bakes its pinned bindings IN PLACE, so
		// the references screen_context holds keep pointing at the same font objects, and drops the lazily
		// baked sizes for whoever asks again. A failed re-bake is recoverable and stays inside the cache:
		// font::rebake commits atomically, so the old atlas survives and the session keeps playing with the
		// previous-scale text (this runs from the main loop, outside the entry-point try/catch).
		//
		// Every face is now in the cache, including the two decorative ones, so a display change re-bakes all
		// of them - there is no longer a fixed-resolution font sitting outside it.
		if (!m_screen_context.has_value())
		{
			return;
		}
		m_fonts->set_device_scale(logical_scale);
		retarget_dialog_fonts(); // the dialog density is display scale x UI scale, so it moved too
	}

	void helbreath_game::retarget_dialog_fonts()
	{
		if (!m_screen_context.has_value())
		{
			return;
		}
		// the dialog bindings bake at display_scale * ui_scale, so dialog text scaled down by the UI-scale
		// scope lands at its true on-screen pixel size (crisp) instead of a downscaled copy of the full-size
		// atlas. The display scale is read LIVE here, not taken from the last display-changed notification:
		// a presentation change can recompute it without changing the output size, and this path has always
		// used whatever it was at the moment it ran. Only the dialog-density bindings move.
		m_fonts->set_dialog_scale(m_screen_context->target.logical_scale(),
		                          effective_ui_scale(m_screen_context->graphics.ui_scale));
	}

	void helbreath_game::update(double step_seconds)
	{
		m_screen_manager.update(step_seconds);
#ifdef DEF_CLAUDE_TESTING
		// live pivot reload: an mtime poll that rate-limits itself to pivot_watch_interval and then runs the
		// SAME reload the bridge's reload_pivots command runs. A convenience trigger, not a second mechanism.
		m_pivot_reload.poll(pivot_groups());
#endif
	}

	void helbreath_game::poll_network()
	{
		m_screen_manager.poll_network();
	}

	void helbreath_game::render(renderer& target, double interpolation_alpha)
	{
		// pump the audio engine once per rendered frame on real elapsed time: music crossfades, stop
		// fades, positional pan/attenuation against the listener, and finished-voice reaping
		if (m_sound_manager.has_value())
		{
			const auto now = std::chrono::steady_clock::now();
			m_sound_manager->update(std::chrono::duration<double>(now - m_last_audio_pump).count());
			m_last_audio_pump = now;
		}
		// publish the render-frame interpolation factor so screens can interpolate sub-tile motion
		// smoothly between fixed sim steps (consumed by the in-world screen from Phase 2 on)
		if (m_screen_context.has_value())
		{
			m_screen_context->interpolation_alpha = interpolation_alpha;
		}
		m_screen_manager.render(target);

		// the game cursor draws above interactive screens (the OS cursor is hidden;
		// passive screens like splash/loading opt out via shows_cursor)
		const bool draw_cursor = m_screen_manager.cursor_visible() && m_screen_context.has_value();
		if (draw_cursor)
		{
			// the active screen picks the frame (default pointer elsewhere; sword/friendly/actionable/hourglass
			// in-world per the hovered target's relationship + input-lock state). The cursor art is HD-baked and
			// drawn at the user's cursor_scale (a sanctioned runtime draw-scale); its top-left tracks the mouse,
			// matching the original anchor, and draw_scaled samples the dense atlas so it stays crisp at any scale.
			auto& cursor_sprite = m_ui_widgets[ui_widgets::cursor];
			const std::size_t cursor_frame = m_screen_manager.cursor_frame();
			const auto cursor_piece = cursor_sprite.get_frame(cursor_frame);
			const float cursor_scale = effective_cursor_scale(m_screen_context->graphics.cursor_scale);
			// draw in output space so the cursor follows the mouse across the WHOLE window: in widescreen the
			// world fills past the 4:3 view, and the UI mouse position is clamped to that view, so a 4:3 draw
			// would pin the cursor at the edge. cursor_overlay_rect re-derives the true position from the live
			// mouse; it falls back to the clamped logical position only if the output cannot be queried.
			// most cursors anchor their top-left tip on the mouse; the grab hand (whose frames differ in size)
			// centre-anchors so it does not jump between animation frames - the fingers close about a fixed point.
			const bool center_cursor = m_screen_manager.cursor_centered();
			rect cursor_box{};
			if (target.cursor_overlay_rect(cursor_piece.logical_width(), cursor_piece.logical_height(),
			                               cursor_scale, cursor_box))
			{
				if (center_cursor)
				{
					cursor_box.x -= cursor_box.width / 2;
					cursor_box.y -= cursor_box.height / 2;
				}
				target.begin_overlay();
				cursor_sprite.draw_scaled(target, cursor_frame, cursor_box);
				target.end_overlay();
			}
			else
			{
				const int cursor_w = static_cast<int>(cursor_piece.logical_width() * cursor_scale + 0.5f);
				const int cursor_h = static_cast<int>(cursor_piece.logical_height() * cursor_scale + 0.5f);
				const int cx = center_cursor ? m_screen_context->mouse_x - cursor_w / 2 : m_screen_context->mouse_x;
				const int cy = center_cursor ? m_screen_context->mouse_y - cursor_h / 2 : m_screen_context->mouse_y;
				cursor_sprite.draw_scaled(target, cursor_frame, rect{cx, cy, cursor_w, cursor_h});
			}
		}
	}

#ifdef DEF_CLAUDE_TESTING
	std::string helbreath_game::agent_state_json()
	{
		// a compact snapshot the external MCP bridge reads via get_state: which screen is up, whether a
		// fade transition is in flight, whether the cursor is shown, and the tracked logical mouse position
		nlohmann::json state;
		state["screen"] = m_screen_manager.current_screen_id();
		state["transitioning"] = m_screen_manager.is_transitioning();
		state["cursor_visible"] = m_screen_manager.cursor_visible();
		// WHICH character this client is playing. The screen id alone could not say, so a multi-client run
		// (eight identically-bodied characters on one tile) had no way to attribute a state read, a journal
		// trail or a screenshot to a character. Present only when a screen is actually playing one, so a menu
		// client is still visibly a menu client rather than one with an empty name.
		const screen::agent_identity identity = m_screen_manager.current_screen_identity();
		if (!identity.character.empty())
		{
			state["character"] = identity.character;
		}
		if (identity.object_id != 0)
		{
			state["object_id"] = identity.object_id;
		}
		if (m_screen_context.has_value())
		{
			state["mouse_x"] = m_screen_context->mouse_x;
			state["mouse_y"] = m_screen_context->mouse_y;
		}
		// The agent bridge's HELD-MODIFIER LATCH, so "why is every attack critical" is one get_state away
		// from its answer. Reported as three FLAT keys rather than a nested object because a wait_for state
		// condition reads a TOP-LEVEL key (agent_bridge::settle_waits) and could not reach into one. These
		// are the latch, not the effective state: what the bridge is holding, not what SDL also sees.
		state["latch_shift"] = m_agent_modifier_latch.shift;
		state["latch_ctrl"] = m_agent_modifier_latch.ctrl;
		state["latch_alt"] = m_agent_modifier_latch.alt;
		// What the font size cache is actually holding. A size cache can only be checked by LOOKING at what
		// is in it: that every surface still resolves to the size it drew at before, and that a request for
		// a size already resident reused that atlas instead of minting a second one.
		if (m_fonts.has_value())
		{
			state["font_cache"] = m_fonts->debug_summary();
			state["font_cache_entries"] = m_fonts->entry_count();
			state["font_cache_bytes"] = m_fonts->atlas_bytes();
		}
		return state.dump();
	}

	std::string helbreath_game::agent_probe(int logical_x, int logical_y)
	{
		return m_screen_manager.current_screen_probe(logical_x, logical_y);
	}

	std::vector<pivot_reload_group> helbreath_game::pivot_groups()
	{
		// The static, process-lifetime sheet groups: the map object art (and the shadow bakes derived from
		// it, which are measured in the same anchor space), the two UI groups, and the item icon sheets.
		return {
			pivot_reload_group{"sprites/objects", &m_object_sprites, &m_object_shadows},
			pivot_reload_group{"sprites/ui_widgets", &m_ui_widgets, nullptr},
			pivot_reload_group{"sprites/ui_screens", &m_ui_screens, nullptr},
			pivot_reload_group{"sprites/item_atlases", &m_item_atlases, nullptr},
		};
	}

	std::string helbreath_game::agent_reload_pivots(std::string_view archive, std::string_view entry,
	                                                std::string_view dir)
	{
		return pivot_reload_json(m_pivot_reload.reload(pivot_groups(), archive, entry, dir));
	}

	bool helbreath_game::agent_debug_kill()
	{
		return m_screen_manager.current_screen_debug_kill();
	}

	bool helbreath_game::agent_preview_status(std::string_view internal_name)
	{
		return m_screen_manager.current_screen_preview_status(internal_name);
	}

	std::vector<agent_widget> helbreath_game::agent_widgets()
	{
		return m_screen_manager.current_screen_widgets();
	}

	input_modifiers helbreath_game::agent_set_modifier_latch(std::optional<bool> shift, std::optional<bool> ctrl,
	                                                         std::optional<bool> alt)
	{
		// Each key GIVEN is set to that latch value; a key OMITTED keeps the latch it had, so latching Alt
		// cannot silently release a shift the caller is already holding. The latch is applied (OR-ed over
		// the hardware) in set_input_modifiers, once per frame - nothing is pushed into screen_context here,
		// because the next frame's poll would overwrite it anyway.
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
#endif

} // namespace hb::client
