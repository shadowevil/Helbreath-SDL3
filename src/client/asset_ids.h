#pragma once

#include <cstddef>

// Slot indices into the new-generation sprite paks. Order mirrors the assetc recipes
// (reference/historical/src/assetc/recipes/) - if a recipe changes, this header changes with it.
// TODO: have assetc generate this header from the recipes so they can never drift.

namespace hb::client::ui_screens
{
enum index : std::size_t
{
	menu_backdrop = 0, // the gate backdrop shared by the main menu and the loading screen
	login = 1,
	splash = 2,
	account = 3,
	character_select = 4,
	quit = 5,
	character_create = 6,
	settings = 7, // 16:9 backdrop baked for a future settings screen; not yet wired to any screen
};

// frames within ui_screens::quit (a single full-screen backdrop; the farewell panel is drawn over it)
enum quit_frame : std::size_t
{
	quit_page = 0,
};

// frames within ui_screens::menu_backdrop (one sprite shared by the main menu and loading screen)
enum menu_backdrop_frame : std::size_t
{
	menu_backdrop_background = 0, // the gate-menu backdrop (640x480)
	menu_backdrop_darkening = 1,  // the bottom darkening overlay (640x104), flush to the screen bottom
};
}

namespace hb::client::ui_widgets
{
enum index : std::size_t
{
	ui_kit = 0,      // the merged front-end kit: content_box + kit buttons + steppers + select_glow + checkbox
	hud_set = 1,     // the merged in-game set: the HUD bar + minimap frame + player marker
	cursor = 2,      // the mouse cursor (its own texture: colorkey-keyed, drawn over every screen)
	loading_bar = 3, // the loading-screen bar (its own texture, shown only during the load transition)
	inventory = 4,   // the in-game inventory panel background (the wooden chest, its own texture)
	bigmap = 5,      // the big-map dialog chrome (parchment panel + blend overlay + 3-slice banner + close button)

	// After the sheet consolidation each former per-widget sprite lives inside a merged sheet; these names
	// resolve to that sheet so existing ui_widgets[NAME] lookups keep working (the frame enums below carry
	// the new contiguous frame indices within the merged sheet).
	content_box = ui_kit,
	buttons = ui_kit,
	steppers = ui_kit,
	select_glow = ui_kit,
	checkbox = ui_kit,
	hud = hud_set,
	minimap_frame = hud_set,
	player_marker = hud_set,
};

// The HD bake density for ui_widgets: every UI sprite is baked this many times denser than its on-screen
// (logical) footprint, and the client draws each frame at atlas / bake_density. The pak stays
// resolution-agnostic (original byte layout) - this constant, matching the recipe's top-level
// "bake_density", is the client's half of that contract and the one place the 640x480 mapping lives. Art
// whose source isn't this dense bakes upscaled (soft) - a deliberate flag for what to redraw at higher res.
inline constexpr float bake_density = 2.0f;

// the inventory panel sprite holds a single frame: the wooden chest-panel background
enum inventory_frame : std::size_t
{
	inventory_background = 0,
};

// frames within the bigmap sprite (the big-map dialog chrome); see bigmap_dialog
enum bigmap_frame : std::size_t
{
	bigmap_panel = 0,        // full feathered parchment frame with a transparent open area (the map renders inside)
	bigmap_overlay = 1,      // feather overlay drawn OVER the map content to blend it into the frame's open area
	bigmap_header_left = 2,  // name banner: horizontal 3-slice (left cap 1:1 | mid TILED | right cap 1:1)
	bigmap_header_mid = 3,
	bigmap_header_right = 4,
	bigmap_close_normal = 5, // top-right close button: one frame per state (normal/hover/pressed), like cb_close_*
	bigmap_close_hover = 6,
	bigmap_close_pressed = 7,
};

// frames within ui_kit for the character-creation steppers (arrow + plus/minus buttons), at ui_kit indices
// 53-64; see character_create_screen
enum stepper_frame : std::size_t
{
	step_arrow_left_n = 53,  // appearance cycler: previous
	step_arrow_left_h = 54,
	step_arrow_left_p = 55,
	step_arrow_right_n = 56, // appearance cycler: next
	step_arrow_right_h = 57,
	step_arrow_right_p = 58,
	step_minus_n = 59,       // stat stepper: decrement
	step_minus_h = 60,
	step_minus_p = 61,
	step_plus_n = 62,        // stat stepper: increment
	step_plus_h = 63,
	step_plus_p = 64,
};

// frames within ui_kit for the 8-slice select glow (transparent centre), at ui_kit indices 65-72; see
// character_select_screen
enum select_glow_frame : std::size_t
{
	glow_tl = 65,
	glow_t = 66,
	glow_tr = 67,
	glow_l = 68,
	glow_r = 69,
	glow_bl = 70,
	glow_b = 71,
	glow_br = 72,
};

// frames within the hud sprite (the in-game bottom bar; see in_game_screen HUD rendering)
enum hud_frame : std::size_t
{
	hud_background = 0,      // the wooden bar (640x82), drawn flush across the bottom
	hud_portrait_frame = 1, // portrait + HP/MP slot frame (left)
	hud_health_fill = 2,    // HP fill, clipped left-to-right
	hud_health_poisoned = 3, // HP fill while poisoned (swaps in for hud_health_fill)
	hud_mana_fill = 4,      // MP fill, clipped left-to-right
	hud_stamina_fill = 5,   // stamina (green) vertical fill, clipped bottom-to-top
	hud_hunger_fill = 6,    // hunger (yellow) vertical fill, clipped bottom-to-top
	hud_stance_peace = 7,   // stance toggle: peace mode
	hud_stance_combat = 8,  // stance toggle: combat mode
	hud_stance_safe = 9,    // stance toggle: safe combat mode (unused until safe-combat exists)
	hud_status_area = 10,   // the decorative scrollwork inset over the wooden middle
	// the exp bar, sliced into three layers: the background and gloss are always drawn full, only the
	// green fill width-clips to progress (like the loading bar). NOTE: in the baked sheet frame 12 is the
	// (near-transparent white) gloss strip and frame 13 is the opaque green fill - the reverse of the
	// obvious reading - so the indices below are deliberately gloss=12, fill=13 to match the actual art.
	hud_exp_back = 11,  // black background bar (always full)
	hud_exp_gloss = 12, // gloss highlight (always full)
	hud_exp_fill = 13,  // green fill (the only layer the source width adjusts for)
	// the 3x2 action-button grid sliced into its six individual cells (row-major), one frame per cell per
	// state; the game draws cell frames at their grid positions (no hard-coded sheet slicing)
	hud_action_first = 14,         // normal cells 14..19
	hud_action_hover_first = 20,   // hover cells 20..25
	hud_action_pressed_first = 26, // pressed cells 26..31
	// the minimap pieces now share the hud_set sheet (their own former sprites were merged in)
	hud_minimap_frame = 32, // the decorative frame drawn over the minimap
	hud_player_marker = 33, // the rotating player position/facing marker
	hud_level_holder = 34,  // the round level-badge medallion seated at the portrait's bottom-right
};

// frames within ui_kit for the remember-username checkbox, at ui_kit indices 73-74
enum checkbox_frame : std::size_t
{
	checkbox_box = 73,   // the empty box
	checkbox_check = 74, // the check mark, drawn over the box when checked
};

// frames within ui_kit for the bottom tab button (reference/tab_<state>.png), at ui_kit indices 75-83: a
// horizontal 3-slice per state n/h/s, sliced from the art's 9-patch guides (assetc "slice":"horizontal" -
// the 1px transparent guide columns are dropped). Composited like draw_content_box: blit the caps, TILE the
// 1px middle - never sliced in client code.
enum tab_frame : std::size_t
{
	tab_n_left = 75, tab_n_mid = 76, tab_n_right = 77,
	tab_h_left = 78, tab_h_mid = 79, tab_h_right = 80,
	tab_s_left = 81, tab_s_mid = 82, tab_s_right = 83,
};

// frames within ui_kit for the content scrollbar (reference/scrollbar_*.png), at ui_kit indices 84-110: a
// 9-slice thumb normal (84-92) + active/hover-down (93-101), over a 9-slice rail (102-110), tl,t,tr,l,c,r,bl,b,br
// order, sliced from the art's 9-patch guides (assetc "slice":"grid"). Composited like draw_content_box: blit
// corners, TILE the edges + centre - never sliced in client code.
enum scrollbar_frame : std::size_t
{
	thumb_n_tl = 84, thumb_n_t = 85, thumb_n_tr = 86,
	thumb_n_l = 87, thumb_n_c = 88, thumb_n_r = 89,
	thumb_n_bl = 90, thumb_n_b = 91, thumb_n_br = 92,

	thumb_a_tl = 93, thumb_a_t = 94, thumb_a_tr = 95, // active = hover / pressed (dragging)
	thumb_a_l = 96, thumb_a_c = 97, thumb_a_r = 98,
	thumb_a_bl = 99, thumb_a_b = 100, thumb_a_br = 101,

	rail_tl = 102, rail_t = 103, rail_tr = 104,
	rail_l = 105, rail_c = 106, rail_r = 107,
	rail_bl = 108, rail_b = 109, rail_br = 110,
};

// frames within ui_kit for the HD 9-slice title-label plate (working/HD Assets/label.png "slice":"grid"),
// at ui_kit indices 111-119 in tl,t,tr,l,c,r,bl,b,br order. The 1px centre (lbl_c) backs the plate (inset
// 1px so it stays behind the border's body, not its anti-aliased rim), then the decorative corners/edges
// overlay on top. This 9-slice REPLACED the legacy 3-slice label (formerly cb_label_*, removed from the kit).
enum label_frame : std::size_t
{
	lbl_tl = 111, lbl_t = 112, lbl_tr = 113,
	lbl_l = 114, lbl_c = 115, lbl_r = 116,
	lbl_bl = 117, lbl_b = 118, lbl_br = 119,
};

// frames within content_box (Citadel panel slices; see content_box.h / draw_content_box). The pak
// stores only the slices; the renderer derives all geometry from these frames' sizes.
enum content_box_frame : std::size_t
{
	cb_base = 0, // dark fill, stretched into the interior

	// thin 8-slice border: corners blit 1:1, edges stretch between them
	cb_thin_tl = 1,
	cb_thin_t = 2,
	cb_thin_tr = 3,
	cb_thin_l = 4,
	cb_thin_r = 5,
	cb_thin_bl = 6,
	cb_thin_b = 7,
	cb_thin_br = 8,

	// thick 8-slice border (same order)
	cb_thick_tl = 9,
	cb_thick_t = 10,
	cb_thick_tr = 11,
	cb_thick_l = 12,
	cb_thick_r = 13,
	cb_thick_bl = 14,
	cb_thick_b = 15,
	cb_thick_br = 16,

	// corner ornaments, blit 1:1 flush on the frame corners
	cb_corner_tl = 17,
	cb_corner_tr = 18,
	cb_corner_bl = 19,
	cb_corner_br = 20,

	// header type 1 (ornate): the 132px ends blit 1:1, the thin parchment mid strip stretches between
	// them - contracts down to a ~264px-wide panel
	cb_header1_left = 21,
	cb_header1_mid = 22,
	cb_header1_right = 23,

	// header type 2 (bar, freely stretchable)
	cb_header2_left = 24,
	cb_header2_mid = 25,
	cb_header2_right = 26,

	cb_bottom = 27, // bottom-center ornament, blit 1:1

	// optional close button (replaces the top-right corner ornament): a decorated bracket plus the round X
	// button in three states. (The legacy 3-slice label plate that was at 28-30 was removed - the HD 9-slice
	// title-label plate lbl_* supersedes it - so the close frames moved down by 3.)
	cb_close_ornament = 28,
	cb_close_normal = 29,
	cb_close_hover = 30,
	cb_close_pressed = 31,
	cb_close_disabled = 32,
};

// frames within loading_bar (one sprite, three layers)
enum loading_bar_frame : std::size_t
{
	loading_bar_empty = 0, // the empty frame / background
	loading_bar_fill = 1,  // the red fill, drawn width-clipped to progress
	loading_bar_gloss = 2, // the gloss overlay drawn on top
};

// frames within ui_kit for the Citadel UI-kit buttons (reference/buttons_<state>.png), at ui_kit indices
// 33-52: 5 widths (widest -> narrowest), each in four states (normal / hover / pressed / disabled). Baked
// alpha. Only the L width (n/h/p) and the XL width (n/h) are drawn today; the rest are staged variants.
enum button_frame : std::size_t
{
	kit_btn_xl_normal = 33, kit_btn_xl_hover = 34, kit_btn_xl_pressed = 35, kit_btn_xl_disabled = 36, // 118x18
	kit_btn_l_normal = 37, kit_btn_l_hover = 38, kit_btn_l_pressed = 39, kit_btn_l_disabled = 40,     // 74x17
	kit_btn_m_normal = 41, kit_btn_m_hover = 42, kit_btn_m_pressed = 43, kit_btn_m_disabled = 44,     // 53x18
	kit_btn_s_normal = 45, kit_btn_s_hover = 46, kit_btn_s_pressed = 47, kit_btn_s_disabled = 48,     // 50x14
	kit_btn_xs_normal = 49, kit_btn_xs_hover = 50, kit_btn_xs_pressed = 51, kit_btn_xs_disabled = 52, // 44x17
};
}
