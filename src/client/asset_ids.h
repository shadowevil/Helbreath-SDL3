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
		ui_kit = 0,      // the merged front-end kit: content_box + steppers + select_glow + tab + scrollbar + label plate
		hud_set = 1,     // the merged in-game set: the HUD bar + minimap frame + player marker
		cursor = 2,      // the mouse cursor (its own texture, RGBA with soft alpha edges, drawn over every screen)
		loading_bar = 3, // the loading-screen bar (its own texture, shown only during the load transition)
		inventory = 4,   // the in-game inventory panel background (the wooden chest, its own texture)
		bigmap = 5,      // the big-map dialog chrome (the wide parchment panel + 3-slice banner + close button)
		interaction_indicator = 6, // the speech bubble bobbing over an NPC with something for the player (HB-0636)
		buttons = 7,     // the kit buttons, loaded from sprites/ui/buttons/00 into slot 7 (HB-0546)

		// former per-widget sprites, now frames of a merged sheet: the names resolve to that sheet
		content_box = ui_kit,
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
	// 33-44; see character_create_screen
	enum stepper_frame : std::size_t
	{
		step_arrow_left_n = 33,  // appearance cycler: previous
		step_arrow_left_h = 34,
		step_arrow_left_p = 35,
		step_arrow_right_n = 36, // appearance cycler: next
		step_arrow_right_h = 37,
		step_arrow_right_p = 38,
		step_minus_n = 39,       // stat stepper: decrement
		step_minus_h = 40,
		step_minus_p = 41,
		step_plus_n = 42,        // stat stepper: increment
		step_plus_h = 43,
		step_plus_p = 44,
	};

	// frames within ui_kit for the 8-slice select glow (transparent centre), at ui_kit indices 45-52; see
	// character_select_screen
	enum select_glow_frame : std::size_t
	{
		glow_tl = 45,
		glow_t = 46,
		glow_tr = 47,
		glow_l = 48,
		glow_r = 49,
		glow_bl = 50,
		glow_b = 51,
		glow_br = 52,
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

	// frames within ui_kit for the bottom tab button, at indices 53-61: a baked horizontal 3-slice per state
	// n/h/s (caps blit, the 1px middle tiles)
	enum tab_frame : std::size_t
	{
		tab_n_left = 53, tab_n_mid = 54, tab_n_right = 55,
		tab_h_left = 56, tab_h_mid = 57, tab_h_right = 58,
		tab_s_left = 59, tab_s_mid = 60, tab_s_right = 61,
	};

	// frames within ui_kit for the content scrollbar, at indices 62-88: baked 9-slices (tl,t,tr,l,c,r,bl,b,br)
	// for the thumb normal (62-70) and active (71-79), over the rail (80-88)
	enum scrollbar_frame : std::size_t
	{
		thumb_n_tl = 62, thumb_n_t = 63, thumb_n_tr = 64,
		thumb_n_l = 65, thumb_n_c = 66, thumb_n_r = 67,
		thumb_n_bl = 68, thumb_n_b = 69, thumb_n_br = 70,

		thumb_a_tl = 71, thumb_a_t = 72, thumb_a_tr = 73, // active = hover / pressed (dragging)
		thumb_a_l = 74, thumb_a_c = 75, thumb_a_r = 76,
		thumb_a_bl = 77, thumb_a_b = 78, thumb_a_br = 79,

		rail_tl = 80, rail_t = 81, rail_tr = 82,
		rail_l = 83, rail_c = 84, rail_r = 85,
		rail_bl = 86, rail_b = 87, rail_br = 88,
	};

	// frames within ui_kit for the HD 9-slice title-label plate, at indices 89-97 (tl,t,tr,l,c,r,bl,b,br);
	// lbl_c backs the plate, the border overlays it
	enum label_frame : std::size_t
	{
		lbl_tl = 89, lbl_t = 90, lbl_tr = 91,
		lbl_l = 92, lbl_c = 93, lbl_r = 94,
		lbl_bl = 95, lbl_b = 96, lbl_br = 97,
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

	// The frame order shared by every widget family that has states (HB-0546): a family sheet lays its states out
	// in this order, one run per variant.
	enum class widget_state : std::size_t
	{
		normal,
		hover,
		pressed,
		disabled,
		count, // not a state: the number of states, the stride between a family's variants
	};
	inline constexpr std::size_t widget_state_count = static_cast<std::size_t>(widget_state::count);

	// The kit button widths, widest first: the variant order of `sprites/ui/buttons/00` (20 frames, width by state)
	enum class button_width : std::size_t
	{
		xl, // 118x18
		l,  // 74x17
		m,  // 53x18
		s,  // 50x14
		xs, // 44x17
	};

	// The frame of a kit button of `width` in `state` within the buttons sheet
	[[nodiscard]] constexpr std::size_t button_frame(button_width width, widget_state state)
	{
		return static_cast<std::size_t>(width) * widget_state_count + static_cast<std::size_t>(state);
	}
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
