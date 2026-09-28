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
		borderless_fullscreen, // borderless window filling the desktop AT THE DESKTOP'S OWN MODE
		// Real exclusive fullscreen: the ONLY mode in which the game takes ownership of the monitor and
		// sets its display mode (size + refresh rate). Everywhere else the desktop's mode is left alone
		// and the render rate is paced in software - see window::apply_display_mode.
		exclusive_fullscreen,
	};

	// How the 4:3 logical view fits a non-4:3 output (toggleable - some players prefer widescreen).
	enum class aspect_mode : std::uint8_t
	{
		letterbox, // preserve 4:3, bars on the unused dimension, square pixels - the default
		stretch,   // stretch to fill the whole output ("widescreen"); distorts pixels
	};

	// Object/entity shadow style. Every mode projects the 1999 silhouette at the original's angle (a
	// left-lean shear + 3:1 vertical squash, base anchored at the caster's feet); the modes differ in
	// how the shadow's edges are treated. They form a "contact-hardening" series: the BASE (the contact
	// point at the feet) is always sharp, and only the far TIP softens by increasing amounts - crisp keeps
	// hard edges throughout (the authentic look), soft fully feathers the tip, crisp_soft sits between.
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

	// Camera zoom: a LINEAR zoom-OUT factor in quarter steps. 1.0 = the close-up 640x480 view (20x15
	// tiles); 1.25 = the ~800x600 view (25x19); 2.0 = 4x the area (a 1280x960 view, 40x30 tiles). The
	// world view is the 640x480 view scaled by this factor - it stays 4:3, so it fills the window with no
	// extra bars, the player tile is centered, and mouse->world maps by a clean uniform scale. Partial
	// tiles at the edges are fine. Tiles always render at native 32px (seamless), composited
	// sharp-bilinear. This is the camera's view size only; the 640x480 logical render size and the
	// UI/HUD/minimap never zoom.
	constexpr float min_camera_zoom = 1.0f;     // close-up (640x480 view)
	constexpr float max_camera_zoom = 2.0f;     // 4x the area (1280x960 view); the maximum zoom-out
	constexpr float camera_zoom_step = 0.25f;   // quarter (linear) steps
	constexpr float default_camera_zoom = 1.25f; // locked default: the ~800x600 view (25x19 tiles)

	// TEXT DRAWN ON THE WORLD - overhead names, say bubbles, cast announcements, floating damage numbers,
	// ground-item labels - is a WORLD OBJECT in size and in position. When the camera zooms out it shrinks
	// and moves exactly like the sprite it belongs to; nothing compensates for the zoom to hold a constant
	// on-screen size, and nothing re-anchors (user directive, 2026-09-06).
	//
	// The factor is the world composite's own world-px -> UI-logical-px ratio. The world view is the 640x480
	// view times the zoom and is then magnified to the window, so one world pixel covers 1/zoom of a UI
	// logical pixel. Every size and every offset a world label uses multiplies by this.
	//
	// It is a SCALE, not a re-rasterization: world text is drawn AFTER the world composite, in the crisp UI
	// pass, and resolves its glyph atlas at the density this scale lands on - so it behaves like part of the
	// world while still being rasterized at the display's native resolution, rather than being baked into
	// the composite and magnified soft along with the tiles.
	//
	// THE REFERENCE POINT IS THE DEFAULT ZOOM, NOT 1.0 (user, 2026-09-06: "What we had before we moved it to
	// world zoom space was perfect. But what I did not like was that it stayed the same scale when I zoomed
	// out"). The ratio above is 1/zoom, which is 0.8 at the locked default of 1.25 - so the day world text
	// became world-scaled every label silently lost 20% of the size it had always drawn at, and each surface
	// has since been given its 20% back one constant at a time (1 / 0.8 = 1.25 exactly). Dividing the DEFAULT
	// zoom by the live one instead moves the 1.0x point onto the zoom the player actually plays at: the
	// default renders at the pre-world-scaling size, zooming in enlarges and zooming out shrinks, which is
	// the whole of what was asked for. It is still the same world-px -> UI-px ratio, just expressed relative
	// to the default view rather than to the 640x480 one nobody sits at.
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

	// Action-bar scale: a user-driven RUNTIME multiplier on the in-game action bar, scaled about its
	// bottom-centre so it always stays centred. This is the sanctioned exception to "resize art on the
	// asset" - it must be render-time because the user drives it live.
	// 100% applies NO scaling (the art at its native baked size); 50% is half, 150% is half again.
	//
	// THE CEILING IS 150%, not 200% (user's call, 2026-09-08). The bar is authored 640 logical px wide and
	// scales about the window's bottom-centre, so above ~133% it is WIDER THAN THE UI VIEW at 16:9
	// (853 / 640 = 1.333) and everything anchored to its outer edges walks off the screen - measured at
	// 200%, the status-icon row's first slot laid out at logical x=-180 and was drawn entirely outside the
	// window. 150% keeps the overflow to something the edges can absorb. It is also what sizes the status
	// icon sheet's bake (asset_ids.h): the largest the icons can ever be drawn is this ceiling times the
	// window's presentation scale, so moving this number invalidates that bake.
	// A stored 1.75 / 2.0 from an older client.json is clamped on load (graphics_settings.cpp) and lands
	// exactly on the 150% step, so a stale file never falls off the slider.
	constexpr float min_action_bar_scale = 0.5f;
	constexpr float max_action_bar_scale = 1.5f;
	constexpr float action_bar_scale_step = 0.05f; // 5% increments on the slider (50/55/.../150)
	constexpr float default_action_bar_scale = 1.0f;
	// The bar art is baked a touch larger than the size that plays best, so the slider's "100%" maps to 95% of
	// the native size on screen (the user keeps a 100% default that reads correctly) - applied at render only,
	// no rebake. See effective_action_bar_scale.
	constexpr float action_bar_scale_reference = 0.95f;

	// UI scale: a user-driven RUNTIME multiplier on the in-game DIALOG windows (the movable dialog_manager
	// windows - settings/notification/confirm and future ones), scaled about each window's centre so it
	// stays put. It scales the dialog windows ONLY - NOT the action bar (which keeps its own
	// action_bar_scale), the HUD/minimap, or the full-screen menu screens. Same sanctioned render-time
	// draw-scale exception as action_bar_scale (the user drives it live, so it cannot be baked on the asset).
	// 100% applies NO scaling (native size); 50% is half, 150% is half again.
	//
	// The CEILING IS 150%, not 200% (user's call, 2026-09-04). At 200% the chat block with the emoji picker
	// open ran ~16 logical px past the bottom of the 480-tall view, which falls straight out of chat's own
	// "scale about the anchor corner so it grows down and right" rule - flipping the picker above the input
	// to dodge it would contradict the pivot, so the ceiling moved instead. This is a GLOBAL setting, so it
	// caps every dialog window and not just chat: anything that only broke above 150% is now unreachable.
	// A stored 1.75 / 2.0 from an older client.json is clamped here on load (load_graphics_settings) and
	// lands exactly on the 150% preset, so a stale file never falls off the option list.
	constexpr float min_ui_scale = 0.5f;
	constexpr float max_ui_scale = 1.5f;
	constexpr float ui_scale_step = 0.25f;
	constexpr float default_ui_scale = 1.0f;

	// The dialog windows are baked larger than the size that fits the play area well (they overflow at 640x480),
	// so the slider's "100%" maps to 75% of the native size on screen - a clean uniform 25% reduction that keeps
	// a 100% default reading correctly, applied at render only (no rebake). See effective_ui_scale.
	constexpr float ui_scale_reference = 0.75f;

	// The CHAT overlay (the faction log, the input line and the emoji picker) rides the same ui_scale slider
	// but takes its own reference of 1.0, not the dialogs' 0.75. The 0.75 exists so baked dialog ART reads
	// right at a 100% default; chat has no baked art at all - every number in it is authored directly in
	// logical px (.claude/design/plans/completed/chat_system.md) - so borrowing that factor would render the whole block a
	// quarter smaller than the sizes the spec names. Same precedent as action_bar_scale_reference, which
	// carries its own 0.95 for the mirror-image reason. The SAY BUBBLES are outside this entirely: they
	// belong to a character in the world, like the HUD and the minimap.
	constexpr float chat_scale_reference = 1.0f;

	// The stored UI scale clamped to the supported range. This is the USER-FACING value (what the Settings
	// dropdown shows / persists); the value actually applied at render time is effective_ui_scale below.
	[[nodiscard]] inline float clamp_ui_scale(float ui_scale)
	{
		return std::clamp(ui_scale, min_ui_scale, max_ui_scale);
	}

	// The live UI scale ACTUALLY APPLIED to the in-game dialog windows: the clamped user value times the
	// reference factor. The dialog render, the cursor-to-window mapping, AND the floating drag icon all resolve
	// their scale through this one helper so they can never drift out of lockstep (a mismatch would offset the
	// dragged icon from the cursor, or misplace clicks).
	[[nodiscard]] inline float effective_ui_scale(float ui_scale)
	{
		return clamp_ui_scale(ui_scale) * ui_scale_reference;
	}

	// Cursor scale: a user-driven RUNTIME multiplier on the mouse cursor sprite. The cursor art is baked
	// compact and HD; this scales it at draw time (the same sanctioned draw-scale exception as
	// action_bar_scale / ui_scale - the user drives it live, so it cannot be baked on the asset). The slider
	// runs 70%-200% with a 100% default; "100%" maps to HALF the native baked size on screen (which is a good
	// 1080p pointer), via effective_cursor_scale - the native bake was twice as big as wanted.
	constexpr float min_cursor_scale = 0.7f;
	constexpr float max_cursor_scale = 2.0f;
	constexpr float cursor_scale_step = 0.05f; // 5% increments on the slider (70/75/.../200)
	constexpr float default_cursor_scale = 1.0f;
	// "100%" on the cursor slider renders at half the native bake (see the comment above) - applied at render
	// only, no rebake. See effective_cursor_scale.
	constexpr float cursor_scale_reference = 0.5f;

	// The live scale ACTUALLY APPLIED to the chat overlay: the same clamped user value the dialogs read,
	// times chat's own reference. Resolved through one helper for the same reason effective_ui_scale is -
	// the draw scope, the pointer hit-test that pulls a click back through it, and the font atlas the block
	// resolves all have to agree, and a mismatch there means clicks landing where nothing is drawn.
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

	// All graphically-tunable settings: the single source of truth the window and renderer read
	// from and a future video/options menu writes to (.claude/design/decisions.md). Persisted to client.json
	// in the working directory; a missing file is self-provisioned with these defaults. The 640x480
	// LOGICAL render size is a fixed engine constant (application.h), never a setting - these only
	// govern how that logical view reaches the physical display.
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
		// floating combat damage numbers: true = the decorative script face (black_chancery, the TrueType
		// original of the art the 1999 numbers were pre-rendered from), false = the default bold UI font.
		// Toggleable in-world (default = decorative, closest to 1999).
		// NOTE: the retired "damage_numbers_sprite_font" key is still READ from client.json as a one-way
		// fallback for this (load_graphics_settings); only the new key is ever written back.
		bool damage_numbers_decorative = true;
		// anti-aliasing for the magnified WORLD only: full bilinear filtering when the world render target is
		// scaled up to the window (a softened look) versus the crisp default. The UI is unaffected. Some
		// players prefer the softened look, so it is a real Graphics toggle.
		bool antialiasing = false;
		// the trees' gentle canopy sway. Purely cosmetic, but ambient motion can be annoying or
		// disorienting for some players, so it is a real Graphics toggle; off = trees draw static.
		bool tree_sway = true;
		// the RIPPLE an invisible body's rows move in (.claude/design/plans/spells.md 4.80) - the trees' sway put to a second
		// subject. Ambient motion again, so a real Graphics toggle beside tree_sway, on by default. It governs the
		// ripple and NOTHING ELSE: off, an invisible body is still drawn steady and translucent, because the
		// translucency belongs to the status and never to a setting.
		// (The "light_screen_blend" toggle that sat here was removed by spells.md 4.79: it was saved, loaded and
		// shown while nothing read it. A client.json still carrying the key loads cleanly - it is simply not read.)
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
