#pragma once

#include "asset_archives.h"
#include "creature_renderer.h"
#include "player_renderer.h"
#include "content_cache.h"
#include "font.h"
#include "font_cache.h"
#include "game.h"
#include "screen.h"
#include "client_session.h"
#include "screen_manager.h"
#include "effect_player.h"
#include "pivot_reload.h"
#include "shadow.h"
#include "sound_manager.h"
#include "sprite_collection.h"

#include "shared/game/entity_registry.h"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace hb::client
{

	// The Helbreath game: owns the shared assets and the screen manager; all gameplay
	// and presentation logic lives in the individual screen classes (one .h/.cpp each).
	class helbreath_game final : public game
	{
	public:
		helbreath_game();

		[[nodiscard]] bool initialize(renderer& target, const std::filesystem::path& asset_root,
		                              std::string_view debug_start_screen, graphics_settings& settings,
		                              std::function<void()> persist_settings, game_settings& game,
		                              std::function<void()> persist_game,
		                              std::function<void()> apply_display, sound_settings& sound,
		                              std::function<void()> persist_sound) override;

		void handle_event(const event& incoming) override;
		void update(double step_seconds) override;
		void poll_network() override;
		void render(renderer& target, double interpolation_alpha) override;
		void set_input_modifiers(input_modifiers mods) override;
		void on_display_changed(float logical_scale) override;
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] std::string agent_state_json() override;
		[[nodiscard]] std::string agent_probe(int logical_x, int logical_y) override;
		[[nodiscard]] std::string agent_reload_pivots(std::string_view archive, std::string_view entry,
		                                              std::string_view dir) override;
		[[nodiscard]] bool agent_debug_kill() override;
		[[nodiscard]] bool agent_preview_status(std::string_view internal_name) override;
		[[nodiscard]] std::vector<agent_widget> agent_widgets() override;
		input_modifiers agent_set_modifier_latch(std::optional<bool> shift, std::optional<bool> ctrl,
		                                         std::optional<bool> alt) override;
#endif

		[[nodiscard]] bool wants_quit() const override
		{
			return m_quit_requested;
		}

	private:
		// The five TrueType bindings screen_context hands out at ONE density. Just a way to name them
		// together - the fonts themselves live in m_fonts, and these are references into it.
		struct bound_fonts
		{
			font& regular;
			font& bold;
			font& label;
			font& icon;
			font& title;
		};

		// Pins the five bindings at `density` (see font_cache::pin) and returns them. Idempotent: the same
		// density always resolves to the same five entries, baking only on the first call.
		[[nodiscard]] bound_fonts pin_fonts(font_density density);

		// Re-targets the dialog-density font bindings to the current display scale * UI scale, so dialog text
		// stays crisp when the dialog windows scale. Called on UI-scale changes and on display-scale changes.
		void retarget_dialog_fonts();

#ifdef DEF_CLAUDE_TESTING
		// The sprite groups the live pivot reload may write into (pivot_reload.h). Only groups THIS object
		// owns for the whole process are listed, so the raw pointers are valid for exactly as long as the
		// call they are handed to. Per-model art (player / creature / equipment paks) is deliberately absent:
		// those collections come and go with what is on screen.
		[[nodiscard]] std::vector<pivot_reload_group> pivot_groups();
#endif

		// Every TrueType size the client draws with. The faces are registered once and each size bakes on
		// demand; the eight bindings screen_context hands out are PINNED entries in here, so their references
		// stay valid while the cache re-bakes them in place on a resolution or UI-scale change. Constructed
		// in initialize() once the renderer is known.
		std::optional<font_cache> m_fonts;
		// The floating combat numbers' decorative face, pinned at SCREEN density so the numbers rasterize at
		// the display's own resolution. The sprite-font bank this replaced was fixed pixel art that magnified
		// with the world, so it could only ever be crisp at one zoom.
		font* m_font_damage = nullptr;
		// The COLOUR emoji face, pinned at SCREEN density (emoji_store::emoji_face_height). Pinned rather
		// than minted lazily because the chat surfaces now draw it every frame and a lazy full-colour atlas
		// is one an LRU eviction can pull out from under a live reference. See the cost note in pin_fonts.
		font* m_font_emoji = nullptr;
		// the mounted .hba asset set (data/*.hba), the drop-in replacement for the loose .pak tree.
		// Constructed in initialize() once asset_root is known; shared via screen_context so every
		// screen/renderer loads its sprites from the archives. File-backed and lazy (see asset_archives).
		std::optional<asset_archives> m_assets;
		sprite_collection m_ui_screens;
		sprite_collection m_ui_widgets;
		// the item icon sheets (item_atlases.pak: ground / pack / equip), shared via screen_context so the
		// inventory panel (and later the paper doll / ground items) draw item icons from one loaded collection.
		sprite_collection m_item_atlases;
		// the static-map object art (objects.pak sprites + their projected shadows), shared via screen_context and
		// PRELOADED at the loading screen. objects.pak is one global, map-independent file, so owning it here (not
		// per in_game_screen) means entering a map / teleporting never re-decodes it.
		sprite_collection m_object_sprites{"objects"};
		shadow_caster m_object_shadows{shadow_anchor::tile_left}; // objects anchor at their tile's left edge
		// the effect catalogue + its baked per-pixel lightmaps: loaded once on the LOADING SCREEN and shared
		// across screen transitions, so the bake never lands on map entry or a first cast
		effect_player m_effect_player;
		// shared PLAYER compositor: its body/hair/underwear paks load once per process and survive
		// screen transitions (exposed via screen_context as the abstract entity_renderer&)
		std::optional<player_renderer> m_entities;
		// the entity registry (display_id -> art handle) + the shared CREATURE/NPC compositor that uses it.
		// Both owned here so they load once and outlive screen transitions, mirroring m_entities.
		hb::shared::game::entity_registry m_entity_registry;
		std::optional<creature_renderer> m_creatures;
		screen_manager m_screen_manager;
		client_session m_session;
		// the client cache of server-authored static content (localization + archetype presets). Constructed in
		// initialize() once asset_root is known (its files live under asset_root/"cache") and shared via
		// screen_context; a std::optional because it needs that runtime path, like m_screen_context.
		std::optional<content_cache> m_content_cache;
		// the sound engine (channel mixer + OGG playback): constructed in initialize() once asset_root is
		// known (like m_content_cache) and shared via screen_context.audio. Its device init is non-fatal.
		std::optional<sound_manager> m_sound_manager;
		// the last audio pump instant: render() feeds the engine real elapsed time (fades and positional
		// tracking are wall-clock, independent of the fixed sim step and any capture-time stepping).
		std::chrono::steady_clock::time_point m_last_audio_pump = std::chrono::steady_clock::now();
		// the ordered bulk-load phases (label + blocking load) the loading screen runs under its progress
		// bar; built in initialize() after the asset holders exist. Handed to screens via screen_context.
		std::vector<loading_stage> m_loading_stages;
		std::optional<screen_context> m_screen_context;
		bool m_quit_requested = false;
#ifdef DEF_CLAUDE_TESTING
		// live pivot reload + its mtime watcher (pivot_reload.h). Debug builds only, and the watcher is on
		// its own half-second timer inside update(), not per-frame work.
		pivot_reload m_pivot_reload;
		// The agent bridge's HELD-MODIFIER LATCH (game::agent_set_modifier_latch). OR-ed over the hardware
		// state in set_input_modifiers rather than replacing it, so a key physically held on the real
		// keyboard keeps working while a bridge session is latched. All false = the client behaves exactly
		// as it always has, which is the state every run starts in.
		input_modifiers m_agent_modifier_latch;
#endif
	};

} // namespace hb::client
