#pragma once

#include <cstdint>
#include <filesystem>

namespace hb::client
{

// How the window is presented. The window is never freely resizable - its size is the
// configured resolution and changes only through the resolution setting (user directive).
enum class window_mode : std::uint8_t
{
	windowed,              // fixed-size window = the configured resolution
	borderless_fullscreen, // borderless window filling the desktop at the desktop resolution
};

// The pixel filter used when the 640x480 world is magnified to the output resolution.
enum class scaling_filter : std::uint8_t
{
	sharp_bilinear,  // crisp pixels at any scale (SDL pixel-art sampling) - the default
	integer_perfect, // whole-number scaling only, zero filtering (nearest), letterbox bars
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

// Action-bar scale: a user-driven RUNTIME multiplier on the in-game action bar, scaled about its
// bottom-centre so it always stays centred. This is the sanctioned exception to "resize art on the
// asset" - it must be render-time because the user drives it live.
// 100% applies NO scaling (the art at its native baked size); 50% is half, 200% is double.
constexpr float min_action_bar_scale = 0.5f;
constexpr float max_action_bar_scale = 2.0f;
constexpr float action_bar_scale_step = 0.05f; // 5% increments on the slider (50/55/.../200)
constexpr float default_action_bar_scale = 1.0f;

// UI scale: a user-driven RUNTIME multiplier on the in-game DIALOG windows (the movable dialog_manager
// windows - settings/notification/confirm and future ones), scaled about each window's centre so it
// stays put. It scales the dialog windows ONLY - NOT the action bar (which keeps its own
// action_bar_scale), the HUD/minimap, or the full-screen menu screens. Same sanctioned render-time
// draw-scale exception as action_bar_scale (the user drives it live, so it cannot be baked on the asset).
// 100% applies NO scaling (native size); 50% is half, 200% is double.
constexpr float min_ui_scale = 0.5f;
constexpr float max_ui_scale = 2.0f;
constexpr float ui_scale_step = 0.25f;
constexpr float default_ui_scale = 1.0f;

// Cursor scale: a user-driven RUNTIME multiplier on the mouse cursor sprite. The cursor art is baked
// compact and HD; this scales it at draw time (the same sanctioned draw-scale exception as
// action_bar_scale / ui_scale - the user drives it live, so it cannot be baked on the asset). 100%
// applies NO scaling (the native baked size); the range runs 30%-200% (small for a subtle pointer, large
// for high-DPI / 4K) and the default is 100%.
constexpr float min_cursor_scale = 0.3f;
constexpr float max_cursor_scale = 2.0f;
constexpr float cursor_scale_step = 0.05f; // 5% increments on the slider (30/35/.../200)
constexpr float default_cursor_scale = 1.0f;

// All graphically-tunable settings: the single source of truth the window and renderer read
// from and a future video/options menu writes to (docs/decisions.md). Persisted to client.json
// in the working directory; a missing file is self-provisioned with these defaults. The 640x480
// LOGICAL render size is a fixed engine constant (application.h), never a setting - these only
// govern how that logical view reaches the physical display.
struct graphics_settings
{
	window_mode mode = window_mode::windowed;
	int output_width = default_output_width;
	int output_height = default_output_height;
	bool vsync = true;
	int fps_cap = 0; // frames-per-second cap when vsync is off; 0 = uncapped
	scaling_filter filter = scaling_filter::sharp_bilinear;
	aspect_mode aspect = aspect_mode::letterbox;
	shadow_mode shadow = shadow_mode::crisp; // object/entity shadow style (default = the authentic crisp look)
	// floating combat damage numbers: true = the original-style sprite font (sprite_fonts.pak), false =
	// the default TrueType UI font. Toggleable in-world (default = the sprite font, closest to 1999).
	bool damage_numbers_sprite_font = true;
	// anti-aliasing for the magnified WORLD only: full bilinear filtering when the world render target is
	// scaled up to the window (a softened look) versus the crisp default. The UI is unaffected. Some
	// players prefer the softened look, so it is a real Graphics toggle.
	bool antialiasing = false;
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
