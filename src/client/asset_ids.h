#pragma once

#include <array>
#include <cstddef>
#include <string_view>

// Slot indices into the sprite paks, in the order the (retired) assetc recipes baked them; a re-bake that
// reorders a sheet changes this header with it.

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
		ui_kit = 0,      // the merged front-end kit: content_box + kit buttons + steppers + select_glow
		hud_set = 1,     // the merged in-game set: the HUD bar + minimap frame + player marker
		cursor = 2,      // the mouse cursor (its own texture, RGBA with soft alpha edges, drawn over every screen)
		loading_bar = 3, // the loading-screen bar (its own texture, shown only during the load transition)
		inventory = 4,   // the in-game inventory panel background (the wooden chest, its own texture)
		bigmap = 5,      // the big-map dialog chrome (the wide parchment panel + 3-slice banner + close button)
		interaction_indicator = 6, // the speech bubble bobbing over an NPC with something for the player (HB-0636)

		// former per-widget sprites, now frames of a merged sheet: the names resolve to that sheet
		content_box = ui_kit,
		buttons = ui_kit,
		steppers = ui_kit,
		select_glow = ui_kit,
		hud = hud_set,
		minimap_frame = hud_set,
		player_marker = hud_set,
	};

	// the HD bake density: every UI sprite is baked this much denser than its logical footprint and drawn at
	// atlas / bake_density; matches the recipe's "bake_density", the one place the 640x480 mapping lives
	inline constexpr float bake_density = 2.0f;

	// frames within the interaction_indicator sprite: the bubble fills with dots, one frame each, then loops
	enum interaction_indicator_frame : std::size_t
	{
		interaction_indicator_empty = 0,
		interaction_indicator_frame_count = 4,
	};

	// the inventory panel sprite holds a single frame: the wooden chest-panel background
	enum inventory_frame : std::size_t
	{
		inventory_background = 0,
	};

	// frames within the bigmap sprite (the big-map dialog chrome); see bigmap_dialog
	enum bigmap_frame : std::size_t
	{
		bigmap_panel = 0,        // the wide parchment frame; its feathered open area fades the map drawn UNDER it
		bigmap_header_left = 1,  // name banner: horizontal 3-slice (left cap 1:1 | mid TILED | right cap 1:1)
		bigmap_header_mid = 2,
		bigmap_header_right = 3,
		bigmap_close_normal = 4, // top-right close button: one frame per state (normal/hover/pressed), like cb_close_*
		bigmap_close_hover = 5,
		bigmap_close_pressed = 6,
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
		// the stance toggle's faces: 160px HD art, one size and pivot with the two screen overlays (35, 36), drawn
		// scaled into the face rect (the bar-scaled exception, coding_standards/ui-kit.md sect. 14)
		hud_stance_peace = 7,   // peace mode (grey steel)
		hud_stance_combat = 8,  // combat mode (red)
		hud_stance_safe = 9,    // combat with safe attack latched (gold)
		hud_info_trim_tl = 10,  // the info panel's 8-slice trim: top-left corner (the rest are 37-43)
		// the exp bar's three layers; only the fill width-clips. Gloss=12, fill=13 match the baked art on purpose.
		hud_exp_back = 11,  // black background bar (always full)
		hud_exp_gloss = 12, // gloss highlight (always full)
		hud_exp_fill = 13,  // green fill (the only layer the source width adjusts for)
		// the 3x2 action-button grid, one frame per cell (row-major) per state
		hud_action_first = 14,         // normal cells 14..19
		hud_action_hover_first = 20,   // hover cells 20..25
		hud_action_pressed_first = 26, // pressed cells 26..31
		// the minimap pieces now share the hud_set sheet (their own former sprites were merged in)
		hud_minimap_frame = 32, // the minimap frame's 8-slice: top-left corner (the rest are 44-50)
		hud_player_marker = 33, // the rotating player position/facing marker
		hud_level_holder = 34,  // the round level-badge medallion seated at the portrait's bottom-right
		// the stance toggle's SCREEN overlays, stored PREMULTIPLIED: draw only with draw_tinted_scaled_screen
		hud_stance_highlight = 35, // over any face while hovered (and so while pressed)
		hud_stance_critical = 36,  // over the combat face while Alt arms a critical strike
		// the info panel's 8-slice trim, the rest of it (tl is 10); the centre is open, so the wood shows through
		hud_info_trim_t = 37,
		hud_info_trim_tr = 38,
		hud_info_trim_l = 39,
		hud_info_trim_r = 40,
		hud_info_trim_bl = 41,
		hud_info_trim_b = 42,
		hud_info_trim_br = 43,
		// the minimap frame's 8-slice, the rest of it (tl is 32); the centre is open, so the map shows through
		hud_minimap_frame_t = 44,
		hud_minimap_frame_tr = 45,
		hud_minimap_frame_l = 46,
		hud_minimap_frame_r = 47,
		hud_minimap_frame_bl = 48,
		hud_minimap_frame_b = 49,
		hud_minimap_frame_br = 50,
		// the coordinates tab's horizontal 3-slices: hanging DOWN under the minimap, or standing UP over it
		hud_coords_down_left = 51,
		hud_coords_down_mid = 52,
		hud_coords_down_right = 53,
		hud_coords_up_left = 54,
		hud_coords_up_mid = 55,
		hud_coords_up_right = 56,
	};

	// the select glow in draw_eight_slice order (tl,t,tr,l,r,bl,b,br)
	inline constexpr std::array<std::size_t, 8> select_glow_frames{glow_tl, glow_t,  glow_tr, glow_l,
	                                                               glow_r,  glow_bl, glow_b,  glow_br};

	// the minimap frame in draw_eight_slice order (tl,t,tr,l,r,bl,b,br)
	inline constexpr std::array<std::size_t, 8> hud_minimap_frame_frames{
	    hud_minimap_frame,    hud_minimap_frame_t,  hud_minimap_frame_tr, hud_minimap_frame_l,
	    hud_minimap_frame_r,  hud_minimap_frame_bl, hud_minimap_frame_b,  hud_minimap_frame_br};

	// the info panel trim in draw_eight_slice order (tl,t,tr,l,r,bl,b,br)
	inline constexpr std::array<std::size_t, 8> hud_info_trim_frames{
	    hud_info_trim_tl, hud_info_trim_t,  hud_info_trim_tr, hud_info_trim_l,
	    hud_info_trim_r,  hud_info_trim_bl, hud_info_trim_b,  hud_info_trim_br};
	// the panel the trim frames, HUD-local px: the retired scrollwork inset's footprint, so the map name keeps its seat
	inline constexpr int hud_info_panel_width = 213;
	inline constexpr int hud_info_panel_height = 49;

	// ui_kit indices 73-74 are retired (HB-0295): the checkbox is an icon glyph now (content_box.h draw_checkbox);
	// the slots stay as blank 1x1 frames so every later index keeps its number

	// frames within ui_kit for the bottom tab button, at indices 75-83: a baked horizontal 3-slice per state
	// n/h/s (caps blit, the 1px middle tiles)
	enum tab_frame : std::size_t
	{
		tab_n_left = 75, tab_n_mid = 76, tab_n_right = 77,
		tab_h_left = 78, tab_h_mid = 79, tab_h_right = 80,
		tab_s_left = 81, tab_s_mid = 82, tab_s_right = 83,
	};

	// frames within ui_kit for the content scrollbar, at indices 84-110: baked 9-slices (tl,t,tr,l,c,r,bl,b,br)
	// for the thumb normal (84-92) and active (93-101), over the rail (102-110)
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

	// frames within ui_kit for the HD 9-slice title-label plate, at indices 111-119 (tl,t,tr,l,c,r,bl,b,br);
	// lbl_c backs the plate, the border overlays it
	enum label_frame : std::size_t
	{
		lbl_tl = 111, lbl_t = 112, lbl_tr = 113,
		lbl_l = 114, lbl_c = 115, lbl_r = 116,
		lbl_bl = 117, lbl_b = 118, lbl_br = 119,
	};

	// frames within content_box: only the slices; draw_content_box derives all geometry from their sizes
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

		// header type 1 (ornate): the 132px ends blit 1:1 and the mid strip fills between (a ~264px-wide minimum)
		cb_header1_left = 21,
		cb_header1_mid = 22,
		cb_header1_right = 23,

		// header type 2 (bar, freely stretchable)
		cb_header2_left = 24,
		cb_header2_mid = 25,
		cb_header2_right = 26,

		cb_bottom = 27, // bottom-center ornament, blit 1:1

		// optional close button (replaces the top-right corner ornament): the bracket plus the round X per state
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

	// frames within ui_kit for the kit buttons, at indices 33-52: five widths, widest first, each in four
	// states (normal / hover / pressed / disabled)
	enum button_frame : std::size_t
	{
		kit_btn_xl_normal = 33, kit_btn_xl_hover = 34, kit_btn_xl_pressed = 35, kit_btn_xl_disabled = 36, // 118x18
		kit_btn_l_normal = 37, kit_btn_l_hover = 38, kit_btn_l_pressed = 39, kit_btn_l_disabled = 40,     // 74x17
		kit_btn_m_normal = 41, kit_btn_m_hover = 42, kit_btn_m_pressed = 43, kit_btn_m_disabled = 44,     // 53x18
		kit_btn_s_normal = 45, kit_btn_s_hover = 46, kit_btn_s_pressed = 47, kit_btn_s_disabled = 48,     // 50x14
		kit_btn_xs_normal = 49, kit_btn_xs_hover = 50, kit_btn_xs_pressed = 51, kit_btn_xs_disabled = 52, // 44x17
	};
}

// The mastery and skill icon sheet (`sprites/mastery_icons/00`, HB-0487): one 192x192 frame per icon on a 5-wide
// grid, in file-name order. Members are named for the art file; only mastery_display maps them to rows. The skill icons
// (dash, cleave, ...) are the user's art, reserved for real skills (the Skills tab's placeholder rows draw none).
namespace hb::client::mastery_icons
{
	enum frame : std::size_t
	{
		axe = 0,
		bow = 1,
		cleave = 2,
		dash = 3,
		defense_category = 4,
		earth_resist = 5,
		fencing = 6,
		fire_arrow = 7,
		fire_resist = 8,
		hammer = 9,
		hand_to_hand = 10,
		ice_resist = 11,
		lightning_resist = 12,
		magic = 13,
		magic_category = 14,
		magic_resist = 15,
		melee_category = 16,
		one_handed_sword = 17,
		poison_arrow = 18,
		poison_resist = 19,
		ranged_category = 20,
		shield = 21,
		staff = 22,
		two_handed_sword = 23,
		none = 24, // no art: the slot draws empty
	};

	inline constexpr std::string_view sheet_group = "sprites/mastery_icons";
	// One dense bake (the user's 2026-10-12 decision) resampled sharp to every slot; 192 baked over the largest
	// 64-logical slot, so the frames' logical size is that slot's.
	inline constexpr int baked_size = 192;
	inline constexpr int largest_slot = 64;
	inline constexpr float bake_density = static_cast<float>(baked_size) / static_cast<float>(largest_slot);
}

// The status icon sheet (`sprites/status_icons/00`): a backing plate plus a centred symbol per status. Members are
// named for the art file, never the status; only status_icon_bar's table maps them (see decisions/status-display.md).
namespace hb::client::status_icons
{
	enum frame : std::size_t
	{
		backing = 0, // the metal plate every occupied slot draws first; the symbol goes over it
		// symbols in file-name order: inserted, not appended, since every consumer names its frame here
		absolute_protection_from_magic = 1,
		berserk = 2,
		burning = 3, // hb_world row `burn` - one status, see the binding table
		chilled = 4, // hb_world row was `freeze` until legacy world 0077 - see the binding table
		confuse_language = 5, // the status is `babbling` (see the header's naming rule)
		confusion = 6,        // the status is `confused`
		defense_shield = 7,
		electrocuted = 8,
		greater_defense_shield = 9,
		illusion = 10,
		illusion_movement = 11,
		immobile = 12, // shared with `paralyzed`; the binding table says why that is correct
		inhibition_casting = 13, // the status is `inhibited`
		invisibility = 14,
		poisoned = 15,
		protection_from_arrow = 16,
		protection_from_magic = 17,
	};

	// the sheet's frame count, for reference only: a 4-wide grid, eighteen frames in five rows
	inline constexpr std::size_t frame_count = 18;

	// The icon's logical height and the bake density that recovers it (each frame reports 21x28), so the row's
	// geometry is derived from the frames. 91x120 is the measured max draw size to 1440p (see decisions/art-derivations.md).
	inline constexpr int icon_base_logical_height = 24; // the height the row shipped at
	inline constexpr int icon_growth_percent = 115;     // the user's +15% (2026-09-07)
	inline constexpr int percent_whole = 100; // the divisor icon_growth_percent is a percentage OF
	inline constexpr int icon_logical_height =
		(icon_base_logical_height * icon_growth_percent + percent_whole / 2) / percent_whole; // 27.6 -> 28
	inline constexpr int icon_cell_height = 120; // the baked cell, 9% of the 1012x1332 source art
	inline constexpr int icon_cell_width = 91;   // the same cell's width, holding the authored 253:333 shape
	inline constexpr float bake_density =
		static_cast<float>(icon_cell_height) / static_cast<float>(icon_logical_height);
	// the plate's corner arc, alpha-scanned off the baked art, so the countdown pie never paints its corners
	inline constexpr float plate_corner_radius_px = 25.4f;
	inline constexpr float plate_corner_radius_fraction =
		plate_corner_radius_px / static_cast<float>(icon_cell_width);
}
