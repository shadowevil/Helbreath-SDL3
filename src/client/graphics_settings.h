#pragma once

#include <algorithm>
#include <cstdint>
#include <filesystem>

namespace hb::client
{

	// How the window is presented. The window is never freely resizable - its size is the
	// configured resolution and changes only through the resolution setting (user directive).
	enum class window_mode : std::uint8_t
	{
		windowed,              // fixed-size window = the configured resolution
		borderless_fullscreen, // borderless window filling the desktop at the desktop's own mode
		exclusive_fullscreen,  // the only mode that takes ownership of the monitor's display mode (window::apply_display_mode)
	};

	// How the 4:3 logical view fits a non-4:3 output (toggleable - some players prefer widescreen).
	enum class aspect_mode : std::uint8_t
	{
		letterbox, // preserve 4:3, bars on the unused dimension, square pixels - the default
		stretch,   // stretch to fill the whole output ("widescreen"); distorts pixels
	};

	// Object/entity shadow style: every mode projects the 1999 silhouette (left-lean shear + 3:1 vertical
	// squash, base anchored at the feet); the modes are a contact-hardening series where the base always
	// stays sharp and only the far tip softens by increasing amounts.
	enum class shadow_mode : std::uint8_t
	{
		off,        // no shadows
		crisp,      // hard-edged projected silhouette throughout - the authentic 1999 look (the default)
		crisp_soft, // sharp base, the tip softens a little
		soft,       // sharp base, the tip fully feathers out
	};

	// Default output resolution = 2x the 640x480 native logical view (exactly 4:3, a clean
	// integer scale). Kept as named constants rather than bare literals (no-magic-numbers rule).
	constexpr int default_output_scale = 2;
	constexpr int default_output_width = 640 * default_output_scale;  // 1280
	constexpr int default_output_height = 480 * default_output_scale; // 960

	// Camera zoom: a linear zoom-out factor in quarter steps on the 640x480 world view (stays 4:3, so it
	// fills the window with no bars and mouse->world maps by a clean uniform scale). This is the camera's
	// view size only; the 640x480 logical render size and the UI/HUD/minimap never zoom.
	constexpr float min_camera_zoom = 1.0f;     // close-up (640x480 view)
	constexpr float max_camera_zoom = 2.0f;     // 4x the area (1280x960 view); the maximum zoom-out
	constexpr float camera_zoom_step = 0.25f;   // quarter (linear) steps
	constexpr float default_camera_zoom = 1.25f; // locked default: the ~800x600 view (25x19 tiles)

	// Text drawn on the world (overhead names, say bubbles, cast announcements, floating damage, ground-item
	// labels) scales and moves like the sprite it belongs to as the camera zooms (user directive, 2026-09-06).
	// The factor is relative to the DEFAULT zoom, not to 1.0 (see decisions/display-scaling.md for why, and
	// the derivation of the three reference points below).
	//
	//   zoom 1.00 (in)        -> 1.25   bigger when zoomed in
	//   zoom 1.25 (default)   -> 1.00   what world text drew at before it was world-scaled
	//   zoom 2.00 (out)       -> 0.625  smaller when zoomed out
	constexpr float min_world_text_scale =
		default_camera_zoom / max_camera_zoom; // 0.625 - the far zoom, five eighths of default size

	[[nodiscard]] inline float world_text_scale(float camera_zoom)
	{
		return default_camera_zoom / std::clamp(camera_zoom, min_camera_zoom, max_camera_zoom);
	}

	// Action-bar scale: a user-driven runtime multiplier on the in-game action bar, scaled about its
	// bottom-centre (the sanctioned render-time exception to "resize art on the asset" - the user drives it
	// live). 100% = native baked size. Ceiling is 150%, not 200% (user's call, 2026-09-08; see decisions/
	// display-scaling.md for the off-screen measurement behind it); it also bounds the status icon sheet's
	// bake (asset_ids.h), so moving this number invalidates that bake.
	constexpr float min_action_bar_scale = 0.5f;
	constexpr float max_action_bar_scale = 1.5f;
	constexpr float action_bar_scale_step = 0.05f; // 5% increments on the slider (50/55/.../150)
	constexpr float default_action_bar_scale = 1.0f;
	// The bar art is baked a touch larger than the size that plays best, so "100%" maps to 95% of native size
	// on screen, applied at render only (no rebake). See effective_action_bar_scale.
	constexpr float action_bar_scale_reference = 0.95f;

	// UI scale: a user-driven runtime multiplier on the in-game dialog windows only (not the action bar, the
	// HUD/minimap, or the menu screens), scaled about each window's centre. Same render-time exception as
	// action_bar_scale. Ceiling is 150%, not 200% (user's call, 2026-09-04;
	// .claude/design/plans/completed/chat_system.md) - the chat block with the picker open ran past the
	// view at 200%, and this is a global setting so the cap applies everywhere.
	constexpr float min_ui_scale = 0.5f;
	constexpr float max_ui_scale = 1.5f;
	constexpr float ui_scale_step = 0.25f;
	constexpr float default_ui_scale = 1.0f;

	// The dialog windows are baked larger than the size that fits the play area well (they overflow at 640x480),
	// so the slider's "100%" maps to 75% of the native size on screen - a clean uniform 25% reduction that keeps
	// a 100% default reading correctly, applied at render only (no rebake). See effective_ui_scale.
	constexpr float ui_scale_reference = 0.75f;

	// The chat overlay rides the same ui_scale slider but takes its own reference of 1.0, not the dialogs'
	// 0.75: chat has no baked art, every number is authored directly in logical px
	// (.claude/design/plans/completed/chat_system.md). Say bubbles are outside this - they belong to a
	// character in the world, like the HUD and minimap.
	constexpr float chat_scale_reference = 1.0f;

	// The stored UI scale clamped to the supported range. This is the USER-FACING value (what the Settings
	// dropdown shows / persists); the value actually applied at render time is effective_ui_scale below.
	[[nodiscard]] inline float clamp_ui_scale(float ui_scale)
	{
		return std::clamp(ui_scale, min_ui_scale, max_ui_scale);
	}

	// The live UI scale actually applied to dialog windows: clamped user value times the reference factor.
	// The dialog render, cursor-to-window mapping, and floating drag icon all resolve through this one
	// helper so they cannot drift out of lockstep.
	[[nodiscard]] inline float effective_ui_scale(float ui_scale)
	{
		return clamp_ui_scale(ui_scale) * ui_scale_reference;
	}

	// Cursor scale: a user-driven runtime multiplier on the mouse cursor sprite (same render-time exception
	// as action_bar_scale/ui_scale). Slider runs 70%-200%; "100%" maps to half the native bake (the bake
	// was twice as big as wanted) via effective_cursor_scale.
	constexpr float min_cursor_scale = 0.7f;
	constexpr float max_cursor_scale = 2.0f;
	constexpr float cursor_scale_step = 0.05f; // 5% increments on the slider (70/75/.../200)
	constexpr float default_cursor_scale = 1.0f;
	constexpr float cursor_scale_reference = 0.5f; // "100%" renders at half the native bake; render only, no rebake

	// The live scale actually applied to the chat overlay: the same clamped user value the dialogs read,
	// times chat's own reference, resolved through one helper for the same reason effective_ui_scale is.
	[[nodiscard]] inline float effective_chat_scale(float ui_scale)
	{
		return clamp_ui_scale(ui_scale) * chat_scale_reference;
	}

	[[nodiscard]] inline float effective_action_bar_scale(float action_bar_scale)
	{
		return std::clamp(action_bar_scale, min_action_bar_scale, max_action_bar_scale) * action_bar_scale_reference;
	}

	[[nodiscard]] inline float effective_cursor_scale(float cursor_scale)
	{
		return std::clamp(cursor_scale, min_cursor_scale, max_cursor_scale) * cursor_scale_reference;
	}

	// All graphically-tunable settings, persisted to client.json (.claude/design/decisions.md). The 640x480
	// logical render size is a fixed engine constant (application.h), never a setting here.
	struct graphics_settings
	{
		window_mode mode = window_mode::windowed;
		int output_width = default_output_width;
		int output_height = default_output_height;
		// The display refresh rate to request, in whole Hz. 0 = let the display keep its current rate, which
		// is both the default and the fallback when the adapter enumerates nothing for the chosen size. Only
		// meaningful in a fullscreen mode; a windowed client always runs at the desktop's rate.
		int refresh_rate = 0;
		bool vsync = true;
		// NOTE: the retired "fps_cap" key is still READ from client.json as a one-way fallback for
		// refresh_rate (load_graphics_settings); it is deliberately not a member, so it is never re-saved.
		aspect_mode aspect = aspect_mode::letterbox;
		shadow_mode shadow = shadow_mode::crisp; // object/entity shadow style (default = the authentic crisp look)
		// floating combat damage numbers: true = the decorative script face (black_chancery, the 1999 numbers'
		// TrueType original), false = the default bold UI font. The retired "damage_numbers_sprite_font" key
		// still reads as a one-way fallback for this (load_graphics_settings); only the new key is written back.
		bool damage_numbers_decorative = true;
		// anti-aliasing for the magnified world only (bilinear vs. crisp); the UI is unaffected
		bool antialiasing = false;
		// the trees' gentle canopy sway; off = trees draw static
		bool tree_sway = true;
		// the ripple an invisible body's rows move in (.claude/design/plans/spells.md 4.80); governs the
		// ripple only, never the translucency, which belongs to the status
		// NOTE: "light_screen_blend" (removed by 4.79) still loads cleanly from an old client.json; unread.
		bool invisibility_ripple = true;
		// user scale of the in-game action bar, applied at render time (the sanctioned draw-scale exception).
		float action_bar_scale = default_action_bar_scale;
		// user scale of the in-game dialog windows, applied at render time (the same draw-scale exception);
		// separate from action_bar_scale and does not touch the action bar, HUD, or menus.
		float ui_scale = default_ui_scale;
		// user scale of the mouse cursor sprite, applied at render time (the same draw-scale exception).
		float cursor_scale = default_cursor_scale;
	};

	// Loads graphics settings from config_path (client.json), self-provisioning the file with
	// defaults when it is missing. Never throws: a parse failure logs and falls back to defaults.
	[[nodiscard]] graphics_settings load_graphics_settings(const std::filesystem::path& config_path);

	// Writes the settings to config_path as pretty-printed JSON. Returns false on failure (logged).
	bool save_graphics_settings(const graphics_settings& settings, const std::filesystem::path& config_path);

	// Clamps an output resolution into the supported range (never below the 640x480 logical view, never
	// absurdly large), so a hand-edited config OR a test override can never produce a broken window.
	void clamp_output_resolution(int& width, int& height);

} // namespace hb::client
