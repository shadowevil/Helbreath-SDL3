#pragma once

#include <array>
#include <cassert>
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
		hud_set = 0,     // the merged in-game set: the HUD bar + minimap frame + player marker
		cursor = 1,      // the mouse cursor (its own texture, RGBA with soft alpha edges, drawn over every screen)
		loading_bar = 2, // the loading-screen bar (its own texture, shown only during the load transition)
		inventory = 3,   // the in-game inventory panel background (the wooden chest, its own texture)
		bigmap = 4,      // the big-map dialog chrome (the wide parchment panel + 3-slice banner + close button)
		interaction_indicator = 5, // the speech bubble bobbing over an NPC with something for the player (HB-0636)

		// the sprites/ui_widgets group fills the slots below this one; the loader checks it produced exactly this many
		legacy_sheet_count = interaction_indicator + 1,

		// widget FAMILY sheets (HB-0546): one sprites/ui/<family>/00 each, loaded into these slots by family_sheets,
		// contiguous from legacy_sheet_count in this order (static_assert below)
		buttons = legacy_sheet_count, // the kit buttons
		content_box,  // the panel chrome: borders, corners, headers, bottom ornament, close ornament, label plate
		close_button, // the round X in its states
		steppers,     // the character-creation arrow and plus/minus buttons
		select_glow,  // the 8-slice select glow
		tab,          // the bottom tab button
		scrollbar,    // the scrollbar thumb, active thumb and rail (the slider shares it)

		// former per-widget sprites, now frames of a merged sheet: the names resolve to that sheet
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
		bigmap_close_first = 4, // top-right close button: normal / hover / pressed, in widget_state order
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

	// The kit button size presets, widest first. A button is a nine-slice that draws at ANY size at or above
	// button_min_size (sprites/ui/buttons/00: widget_state x nine_slice, 36 frames); these are the named sizes the
	// layouts were built on, so adopting the nine-slice moved nothing.
	enum class button_width : std::size_t
	{
		xl,
		l,
		m,
		s,
		xs,
	};

	struct button_size
	{
		int width = 0;
		int height = 0;
	};

	// logical px: the old fixed frames' atlas sizes over bake_density (234x35, 146x37, 106x37, 99x31, 88x35)
	inline constexpr std::array<button_size, 5> button_preset_sizes{{
	    {117, 18}, // xl
	    {73, 19},  // l
	    {53, 19},  // m
	    {50, 16},  // s
	    {44, 18},  // xs
	}};

	[[nodiscard]] constexpr button_size button_preset_size(button_width width)
	{
		return button_preset_sizes[static_cast<std::size_t>(width)];
	}

	// the smallest a nine-slice button draws, logical px: two 31x15 atlas corners side by side (62x30 atlas px, plus the
	// 1 px middle row) at bake_density 2 are 31 wide and 16 high
	inline constexpr button_size button_min_size{31, 16};

	// The bigmap sheet's close button: normal / hover / pressed frames in widget_state order. It has NO disabled
	// frame, so `disabled` is not a valid argument (asserted: past the three frames it would index a foreign frame).
	[[nodiscard]] constexpr std::size_t bigmap_close_frame(widget_state state)
	{
		assert(state != widget_state::disabled && "the bigmap close button has no disabled frame");
		return bigmap_close_first + static_cast<std::size_t>(state);
	}

	// --- family sheets (HB-0546): one sprites/ui/<family>/00 each, frames in the shared conventions below ---

	// nine-slice order: the corners, the edges and the centre
	enum class nine_slice : std::size_t
	{
		tl, t, tr,
		l, c, r,
		bl, b, br,
		count,
	};
	// eight-slice order: nine_slice without the open centre
	enum class eight_slice : std::size_t
	{
		tl, t, tr,
		l, r,
		bl, b, br,
		count,
	};
	// three-slice order: the left cap, the middle strip, the right cap
	enum class three_slice : std::size_t
	{
		left,
		mid,
		right,
		count,
	};
	inline constexpr std::size_t nine_slice_parts = static_cast<std::size_t>(nine_slice::count);

	// The frame of a kit button's `part` in `state` within the buttons sheet: state-major, nine_slice order inside
	[[nodiscard]] constexpr std::size_t button_frame(widget_state state, nine_slice part)
	{
		return static_cast<std::size_t>(state) * nine_slice_parts + static_cast<std::size_t>(part);
	}

	// a state's whole run, the draw_nine_slice frame list
	[[nodiscard]] constexpr std::array<std::size_t, nine_slice_parts> button_nine(widget_state state)
	{
		std::array<std::size_t, nine_slice_parts> frames{};
		for (std::size_t i = 0; i < nine_slice_parts; ++i)
		{
			frames[i] = button_frame(state, static_cast<nine_slice>(i));
		}
		return frames;
	}
	inline constexpr std::size_t eight_slice_parts = static_cast<std::size_t>(eight_slice::count);
	inline constexpr std::size_t three_slice_parts = static_cast<std::size_t>(three_slice::count);

	// the group a family sheet loads from and the ui_widgets slot it lands in; the loader walks this table
	struct family_sheet
	{
		std::string_view group;
		std::size_t slot = 0;
	};
	inline constexpr std::array family_sheets{
	    family_sheet{"sprites/ui/buttons", buttons},
	    family_sheet{"sprites/ui/content_box", content_box},
	    family_sheet{"sprites/ui/close_button", close_button},
	    family_sheet{"sprites/ui/steppers", steppers},
	    family_sheet{"sprites/ui/select_glow", select_glow},
	    family_sheet{"sprites/ui/tab", tab},
	    family_sheet{"sprites/ui/scrollbar", scrollbar},
	};

	// the slots are unique and run contiguously from legacy_sheet_count, in table order
	[[nodiscard]] constexpr bool family_slots_contiguous()
	{
		for (std::size_t i = 0; i < family_sheets.size(); ++i)
		{
			if (family_sheets[i].slot != legacy_sheet_count + i)
			{
				return false;
			}
		}
		return true;
	}
	static_assert(family_slots_contiguous(), "family_sheets slots must be unique and contiguous from legacy_sheet_count");
	static_assert(scrollbar == legacy_sheet_count + family_sheets.size() - 1,
	              "the index enum and family_sheets must list the same families");

	// content_box sheet (38 frames): base, thin and thick eight-slice borders, the four corner ornaments, the two
	// header three-slices, the bottom ornament, the close ornament, then the label plate nine-slice
	enum class border_weight : std::size_t
	{
		thin,
		thick,
	};
	enum class box_corner : std::size_t
	{
		tl,
		tr,
		bl,
		br,
	};
	enum class header_type : std::size_t
	{
		ornate, // header type 1: 132px ends and a tiled mid
		bar,    // header type 2: a freely stretchable bar
	};
	inline constexpr std::size_t content_base_frame = 0;            // dark fill, stretched into the interior
	inline constexpr std::size_t content_border_first = 1;          // thin run; the thick run follows it
	inline constexpr std::size_t content_corner_first = 17;
	inline constexpr std::size_t content_header_first = 21;         // ornate run; the bar run follows it
	inline constexpr std::size_t content_bottom_frame = 27;         // bottom-centre ornament, blit 1:1
	inline constexpr std::size_t content_close_ornament_frame = 28; // the bracket the round X sits in
	inline constexpr std::size_t label_plate_first = 29;

	[[nodiscard]] constexpr std::size_t content_border_frame(border_weight weight, eight_slice part)
	{
		return content_border_first + static_cast<std::size_t>(weight) * eight_slice_parts +
		       static_cast<std::size_t>(part);
	}
	[[nodiscard]] constexpr std::size_t content_corner_frame(box_corner corner)
	{
		return content_corner_first + static_cast<std::size_t>(corner);
	}
	[[nodiscard]] constexpr std::size_t content_header_frame(header_type type, three_slice part)
	{
		return content_header_first + static_cast<std::size_t>(type) * three_slice_parts +
		       static_cast<std::size_t>(part);
	}
	[[nodiscard]] constexpr std::size_t label_plate_frame(nine_slice part)
	{
		return label_plate_first + static_cast<std::size_t>(part);
	}

	// close_button sheet (4 frames): the round X per widget_state
	[[nodiscard]] constexpr std::size_t close_frame(widget_state state)
	{
		return static_cast<std::size_t>(state);
	}

	// steppers sheet (12 frames): four kinds, each normal / hover / pressed (no disabled frame, so a stride of 3)
	enum class stepper_kind : std::size_t
	{
		arrow_left,  // appearance cycler: previous
		arrow_right, // appearance cycler: next
		minus,       // stat stepper: decrement
		plus,        // stat stepper: increment
	};
	inline constexpr std::size_t stepper_state_count = 3;
	[[nodiscard]] constexpr std::size_t stepper_frame(stepper_kind kind, widget_state state)
	{
		return static_cast<std::size_t>(kind) * stepper_state_count + static_cast<std::size_t>(state);
	}

	// select_glow sheet (8 frames): an eight-slice with a transparent centre
	[[nodiscard]] constexpr std::size_t select_glow_frame(eight_slice part)
	{
		return static_cast<std::size_t>(part);
	}

	// tab sheet (9 frames): a baked three-slice per state (caps blit, the 1px middle tiles)
	enum class tab_state : std::size_t
	{
		normal,
		hover,
		selected,
	};
	[[nodiscard]] constexpr std::size_t tab_frame(tab_state state, three_slice part)
	{
		return static_cast<std::size_t>(state) * three_slice_parts + static_cast<std::size_t>(part);
	}

	// scrollbar sheet (27 frames): three nine-slices; the slider shares the rail and thumbs
	enum class scrollbar_part : std::size_t
	{
		thumb,
		thumb_active, // hover / pressed (dragging)
		rail,
	};
	[[nodiscard]] constexpr std::size_t scrollbar_frame(scrollbar_part part, nine_slice slice)
	{
		return static_cast<std::size_t>(part) * nine_slice_parts + static_cast<std::size_t>(slice);
	}

	// whole runs as the draw_nine_slice / draw_eight_slice frame lists, in the conventions above
	[[nodiscard]] constexpr std::array<std::size_t, nine_slice_parts> scrollbar_nine(scrollbar_part part)
	{
		std::array<std::size_t, nine_slice_parts> frames{};
		for (std::size_t i = 0; i < nine_slice_parts; ++i)
		{
			frames[i] = scrollbar_frame(part, static_cast<nine_slice>(i));
		}
		return frames;
	}
	[[nodiscard]] constexpr std::array<std::size_t, nine_slice_parts> label_plate_nine()
	{
		std::array<std::size_t, nine_slice_parts> frames{};
		for (std::size_t i = 0; i < nine_slice_parts; ++i)
		{
			frames[i] = label_plate_frame(static_cast<nine_slice>(i));
		}
		return frames;
	}
	[[nodiscard]] constexpr std::array<std::size_t, eight_slice_parts> select_glow_eight()
	{
		std::array<std::size_t, eight_slice_parts> frames{};
		for (std::size_t i = 0; i < eight_slice_parts; ++i)
		{
			frames[i] = select_glow_frame(static_cast<eight_slice>(i));
		}
		return frames;
	}
	[[nodiscard]] constexpr std::array<std::size_t, eight_slice_parts> content_border_eight(border_weight weight)
	{
		std::array<std::size_t, eight_slice_parts> frames{};
		for (std::size_t i = 0; i < eight_slice_parts; ++i)
		{
			frames[i] = content_border_frame(weight, static_cast<eight_slice>(i));
		}
		return frames;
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
