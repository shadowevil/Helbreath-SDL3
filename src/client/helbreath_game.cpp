#include "helbreath_game.h"

#include "account_create_screen.h"
#include "asset_ids.h"
#include "character_create_screen.h"
#include "character_select_screen.h"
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
#include "sound_catalog.h"
#include "splash_screen.h"
#include "sprite_font_tables.h"

#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#ifdef DEF_CLAUDE_TESTING
#include <nlohmann/json.hpp>
#endif

#include <cstdint>
#include <cstdlib>
#include <utility>
#include <vector>

namespace hb::client
{
namespace
{

// The original renders its text in Tahoma 16px (DXC_ddraw.cpp CreateFont).
constexpr float body_text_height = 14.0f;
constexpr float label_text_height = 11.0f; // the small kit button label font, shared via screen_context

// bank order inside sprite_fonts.pak (recipes/sprite_fonts.json)
constexpr std::size_t sprite_font_bank_medieval = 0;

} // namespace

helbreath_game::helbreath_game()
	: m_ui_screens("ui_screens"), m_ui_widgets("ui_widgets"), m_item_atlases("item_atlases")
{
}

bool helbreath_game::initialize(renderer& target, const std::filesystem::path& asset_root,
                                std::string_view debug_start_screen, graphics_settings& settings,
                                std::function<void()> persist_settings, game_settings& game_cfg,
                                std::function<void()> persist_game, std::function<void()> apply_display,
                                sound_settings& sound_cfg, std::function<void()> persist_sound,
                                bool disable_audio)
{
	// Mount the shipping .hba asset set (data/*.hba) - the drop-in replacement for the loose .pak
	// tree. File-backed and lazy, so mounting every archive (incl. the split minimaps) is cheap.
	// Mounted first: every shipped asset (fonts, data JSON, sprites, audio) now reads from here.
	m_assets.emplace(asset_root / "data");

	// Bootstrap preload: fonts, the loading/splash screens and their widgets load
	// first, synchronously, so something is on screen from the very first frame.
	try
	{
		// bake the TrueType fonts crisp at the current display scale (the world is magnified from
		// 640x480, but text renders at the output resolution - see design/decisions.md). The faces come
		// from the archive VFS (general.hba: fonts/tahoma.ttf, fonts/tahoma_bold.ttf).
		const float device_scale = target.logical_scale();
		const std::vector<std::uint8_t> tahoma = m_assets->read_data("fonts/tahoma.ttf");
		const std::vector<std::uint8_t> tahoma_bold = m_assets->read_data("fonts/tahoma_bold.ttf");
		m_font_regular = std::make_unique<font>(target, tahoma, "tahoma.ttf", body_text_height, device_scale);
		m_font_bold = std::make_unique<font>(target, tahoma_bold, "tahoma_bold.ttf", body_text_height, device_scale);
		m_font_label = std::make_unique<font>(target, tahoma, "tahoma.ttf", label_text_height, device_scale);
		// dialog-scale variants: same faces + logical sizes, baked at the UI scale's density so dialog text
		// renders crisp when the dialog windows scale (re-baked on ui_scale / display changes - see below)
		const float dialog_scale = device_scale * settings.ui_scale;
		m_dialog_font_regular = std::make_unique<font>(target, tahoma, "tahoma.ttf", body_text_height, dialog_scale);
		m_dialog_font_bold = std::make_unique<font>(target, tahoma_bold, "tahoma_bold.ttf", body_text_height, dialog_scale);
		m_dialog_font_label = std::make_unique<font>(target, tahoma, "tahoma.ttf", label_text_height, dialog_scale);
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

	try
	{
		m_font_medieval = std::make_unique<font>(target, *m_assets, "sprites/sprite_fonts",
		                                         sprite_font_bank_medieval,
		                                         sprite_font::medieval_first_char,
		                                         sprite_font::medieval_advances,
		                                         sprite_font::default_advance);
	}
	catch (const std::exception& error)
	{
		log::error("sprite font load failed: {}", error.what());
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
	// the sound-engine device init is NON-FATAL (a device-less machine runs silent, the 1999 behavior); its
	// manifests + catalog verify load later on the loading screen. Volumes apply now (catalog-independent).
	m_sound_manager.emplace(*m_assets, disable_audio);
	m_sound_manager->apply_settings(sound_cfg);
	m_screen_context.emplace(screen_context{m_ui_screens, m_ui_widgets, m_item_atlases, m_object_sprites,
	                                        m_object_shadows, m_effect_player, *m_font_regular,
	                                        *m_font_bold, *m_font_medieval, *m_font_label, m_screen_manager,
	                                        target, asset_root, *m_assets, m_session, *m_content_cache,
	                                        [this]() { m_quit_requested = true; }, *m_entities,
	                                        *m_creatures, m_entity_registry,
	                                        settings, std::move(persist_settings),
	                                        game_cfg, std::move(persist_game), std::move(apply_display),
		                                        *m_dialog_font_regular, *m_dialog_font_bold,
		                                        *m_dialog_font_label, [this]() { rebake_dialog_fonts(); },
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
		// bespoke emitters (design/plans/lighting-rework.md 1a) and will come back as field contributors.
		static_cast<void>(item_catalog::load(m_assets->read_data("data/items.json")));
		static_cast<void>(light_emitters::load(m_assets->read_data("data/light_emitters.json")));
		static_cast<void>(map_environment::load(m_assets->read_data("data/map_environments.json")));
		static_cast<void>(m_entity_registry.load_from_bytes(m_assets->read_data("data/entity_registry.json")));
		static_cast<void>(sound_catalog::load(m_assets->read_data("data/sounds.json"), m_assets->read_data("data/music.json")));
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
		// (user; design/effects.md 10c, lighting plan 10a).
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
	if (m_screen_context.has_value())
	{
		m_screen_context->shift_down = mods.shift;
		m_screen_context->ctrl_down = mods.ctrl;
		m_screen_context->alt_down = mods.alt;
	}
}

void helbreath_game::on_display_changed(float logical_scale)
{
	// re-bake the TrueType fonts in place so text stays crisp at the new scale (a fullscreen toggle
	// or resolution change); the references in screen_context keep pointing at the same font objects.
	// The medieval sprite font is fixed-resolution pixel art - rebake() is a no-op for it.
	if (!m_screen_context.has_value())
	{
		return;
	}
	// a failed re-bake (e.g. atlas overflow at an extreme scale) is recoverable: bake_truetype is
	// atomic so the old atlas survives, and we keep playing with the previous-scale fonts rather than
	// crashing the session (this runs from the main loop, outside the entry-point try/catch).
	try
	{
		m_font_regular->rebake(m_screen_context->target, logical_scale);
		m_font_bold->rebake(m_screen_context->target, logical_scale);
		m_font_label->rebake(m_screen_context->target, logical_scale);
	}
	catch (const std::exception& error)
	{
		log::warning("font re-bake at scale {} failed, keeping current fonts: {}", logical_scale,
		             error.what());
	}
	rebake_dialog_fonts(); // keep the dialog-scale fonts crisp at the new display scale too
}

void helbreath_game::rebake_dialog_fonts()
{
	if (!m_screen_context.has_value())
	{
		return;
	}
	// the dialog fonts bake at display_scale * ui_scale, so dialog text scaled down by the UI-scale scope
	// lands at its true on-screen pixel size (crisp) instead of a downscaled copy of the full-size atlas.
	const float dialog_scale = m_screen_context->target.logical_scale() * m_screen_context->graphics.ui_scale;
	try
	{
		m_dialog_font_regular->rebake(m_screen_context->target, dialog_scale);
		m_dialog_font_bold->rebake(m_screen_context->target, dialog_scale);
		m_dialog_font_label->rebake(m_screen_context->target, dialog_scale);
	}
	catch (const std::exception& error)
	{
		log::warning("dialog font re-bake at scale {} failed, keeping current: {}", dialog_scale, error.what());
	}
}

void helbreath_game::update(double step_seconds)
{
	m_screen_manager.update(step_seconds);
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
	if (m_screen_context.has_value())
	{
		state["mouse_x"] = m_screen_context->mouse_x;
		state["mouse_y"] = m_screen_context->mouse_y;
	}
	return state.dump();
}

std::string helbreath_game::agent_probe(int logical_x, int logical_y)
{
	return m_screen_manager.current_screen_probe(logical_x, logical_y);
}
#endif

} // namespace hb::client
