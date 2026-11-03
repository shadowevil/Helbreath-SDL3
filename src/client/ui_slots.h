#pragma once

#include <array>
#include <cassert>
#include <cstddef>
#include <string_view>

// Slot indices into the UI sprite collections plus the frame-order conventions of each widget family sheet
// (HB-0546). Frame names live in the sheets' data/frames manifests; nothing here names a single art frame.

namespace hb::client
{
	// the one frame of a single-frame sheet (the inventory panel, the quit backdrop)
	inline constexpr std::size_t only_frame = 0;
}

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

	// the menu_backdrop sheet: one sprite shared by the main menu and the loading screen
	enum class menu_backdrop_layer : std::size_t
	{
		background, // the gate-menu backdrop (640x480)
		darkening,  // the bottom darkening overlay (640x104), flush to the screen bottom
	};
	[[nodiscard]] constexpr std::size_t menu_backdrop_frame(menu_backdrop_layer layer)
	{
		return static_cast<std::size_t>(layer);
	}
}

namespace hb::client::ui_widgets
{
	enum index : std::size_t
	{
		cursor = 0,    // the mouse cursor (its own texture, RGBA with soft alpha edges, drawn over every screen)
		inventory = 1, // the in-game inventory panel background (the wooden chest, its own texture)
		interaction_indicator = 2, // the speech bubble bobbing over an NPC with something for the player (HB-0636)
		alchemy_cauldron = 3,      // the alchemy dialog's cauldron: 0 the pot, 1 its star glow
		                           // (additive, same size and origin; an archive without it draws the pot alone)

		// the sprites/ui_widgets group fills the slots below this one; the loader checks it produced exactly this many
		legacy_sheet_count = alchemy_cauldron + 1,

		// widget FAMILY sheets (HB-0546): one sprites/ui/<family>/00 each, loaded into these slots by family_sheets,
		// contiguous from legacy_sheet_count in this order (static_assert below)
		buttons = legacy_sheet_count, // the kit buttons
		content_box,  // the panel chrome: borders, corners, headers, bottom ornament, close ornament, label plate
		close_button, // the round X in its states
		steppers,     // the character-creation arrow and plus/minus buttons
		tab,          // the bottom tab button
		scrollbar,    // the scrollbar thumb, active thumb and rail (the slider shares it)
		hud_bar,      // the in-game bar: wood, portrait ring, vital fills, level badge, exp layers, info trim
		hud_controls, // the in-game bar's controls: the stance toggle's faces and the action-button grid
		minimap,      // the minimap frame, player marker and coordinates tabs
		loading_bar,  // the loading-screen bar (shown only during the load transition)
		bigmap,       // the big-map dialog chrome: parchment panel, name banner, close button
		logo,         // the game logo (HB-0797): one frame, shown on the main menu and the loading screen
	};

	// the HD bake density: every UI sprite is baked this much denser than its logical footprint and drawn at
	// atlas / bake_density; matches the recipe's "bake_density", the one place the 640x480 mapping lives
	inline constexpr float bake_density = 2.0f;

	// frames within the interaction_indicator sprite: the bubble fills with dots, one frame each, then loops
	inline constexpr std::size_t interaction_indicator_frame_count = 4;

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
	inline constexpr std::size_t eight_slice_parts = static_cast<std::size_t>(eight_slice::count);
	inline constexpr std::size_t three_slice_parts = static_cast<std::size_t>(three_slice::count);

	// the frame run of an eight-slice that starts at `first`, the draw_eight_slice frame list
	[[nodiscard]] constexpr std::array<std::size_t, eight_slice_parts> eight_slice_run(std::size_t first)
	{
		std::array<std::size_t, eight_slice_parts> frames{};
		for (std::size_t i = 0; i < eight_slice_parts; ++i)
		{
			frames[i] = first + i;
		}
		return frames;
	}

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
	    family_sheet{"sprites/ui/tab", tab},
	    family_sheet{"sprites/ui/scrollbar", scrollbar},
	    family_sheet{"sprites/ui/hud_bar", hud_bar},
	    family_sheet{"sprites/ui/hud_controls", hud_controls},
	    family_sheet{"sprites/ui/minimap", minimap},
	    family_sheet{"sprites/ui/loading_bar", loading_bar},
	    family_sheet{"sprites/ui/bigmap", bigmap},
	    family_sheet{"sprites/ui/logo", logo},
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
	static_assert(logo == legacy_sheet_count + family_sheets.size() - 1,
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
	[[nodiscard]] constexpr std::array<std::size_t, eight_slice_parts> content_border_eight(border_weight weight)
	{
		return eight_slice_run(content_border_frame(weight, eight_slice::tl));
	}

	// hud_bar sheet (19 frames): the named parts below in this order, then the info panel's eight-slice trim; the
	// trim's centre is open, so the wood shows through
	enum class hud_bar_part : std::size_t
	{
		background,      // the wooden bar (640x82), drawn flush across the bottom
		portrait_frame,  // portrait + HP/MP slot frame (left)
		health_fill,     // HP fill, clipped left-to-right
		health_poisoned, // HP fill while poisoned (swaps in for health_fill)
		mana_fill,       // MP fill, clipped left-to-right
		stamina_fill,    // stamina (green) vertical fill, clipped bottom-to-top
		hunger_fill,     // hunger (yellow) vertical fill, clipped bottom-to-top
		level_holder,    // the round level-badge medallion seated at the portrait's bottom-right
		exp_back,        // the exp bar's black background (always full)
		exp_gloss,       // gloss highlight (always full)
		exp_fill,        // green fill (the only layer the source width adjusts for)
		count,           // not a part: where the info trim run starts
	};
	[[nodiscard]] constexpr std::size_t hud_bar_frame(hud_bar_part part)
	{
		return static_cast<std::size_t>(part);
	}
	// the info panel trim in draw_eight_slice order
	inline constexpr std::array<std::size_t, eight_slice_parts> hud_info_trim_frames =
	    eight_slice_run(static_cast<std::size_t>(hud_bar_part::count));
	// the panel the trim frames, HUD-local px: the retired scrollwork inset's footprint, so the map name keeps its seat
	inline constexpr int hud_info_panel_width = 213;
	inline constexpr int hud_info_panel_height = 49;

	// hud_controls sheet (23 frames): the stance toggle's faces and overlays, then the 3x2 action-button grid per
	// widget_state (normal / hover / pressed, cells row-major)
	// the stance faces are 160px HD art drawn scaled into the face rect (the bar-scaled exception,
	// coding_standards/ui-kit.md sect. 14); highlight and critical are SCREEN overlays stored PREMULTIPLIED: draw
	// them only with draw_tinted_scaled_screen
	enum class stance_art : std::size_t
	{
		peace,     // peace mode (grey steel)
		combat,    // combat mode (red)
		safe,      // combat with safe attack latched (gold)
		highlight, // over any face while hovered (and so while pressed)
		critical,  // over the combat face while Alt arms a critical strike
		count,     // not a piece: where the action cells start
	};
	[[nodiscard]] constexpr std::size_t hud_stance_frame(stance_art art)
	{
		return static_cast<std::size_t>(art);
	}
	inline constexpr std::size_t hud_action_first = static_cast<std::size_t>(stance_art::count);
	inline constexpr std::size_t hud_action_cell_count = 6; // the 3x2 grid
	// The action cell's frame in `state`; the sheet has no disabled frame (asserted: past the three runs it would
	// index a foreign frame)
	[[nodiscard]] constexpr std::size_t hud_action_frame(widget_state state, std::size_t cell)
	{
		assert(state != widget_state::disabled && "the action cells have no disabled frame");
		assert(cell < hud_action_cell_count && "the action grid has six cells");
		return hud_action_first + static_cast<std::size_t>(state) * hud_action_cell_count + cell;
	}

	// minimap sheet (15 frames): the frame's eight-slice (the centre is open, so the map shows through), the
	// rotating player marker, then the coordinates tab's three-slices: hanging DOWN under the minimap, or standing UP
	// over it
	enum class coords_tab : std::size_t
	{
		down,
		up,
	};
	inline constexpr std::size_t minimap_frame_first = 0;
	inline constexpr std::size_t minimap_marker_frame = minimap_frame_first + eight_slice_parts;
	inline constexpr std::size_t minimap_coords_first = minimap_marker_frame + 1;
	// the minimap frame in draw_eight_slice order
	inline constexpr std::array<std::size_t, eight_slice_parts> minimap_frame_frames =
	    eight_slice_run(minimap_frame_first);
	[[nodiscard]] constexpr std::size_t minimap_coords_frame(coords_tab tab_side, three_slice part)
	{
		return minimap_coords_first + static_cast<std::size_t>(tab_side) * three_slice_parts +
		       static_cast<std::size_t>(part);
	}

	// loading_bar sheet (3 frames, one layer each)
	enum class loading_bar_layer : std::size_t
	{
		empty, // the empty frame / background
		fill,  // the red fill, drawn width-clipped to progress
		gloss, // the gloss overlay drawn on top
	};
	[[nodiscard]] constexpr std::size_t loading_bar_frame(loading_bar_layer layer)
	{
		return static_cast<std::size_t>(layer);
	}

	// logo sheet (1 frame): the game logo, drawn through game_logo.h
	inline constexpr std::size_t logo_frame = 0;

	// bigmap sheet (7 frames): the wide parchment panel (its feathered open area fades the map drawn UNDER it), the
	// name banner's three-slice (left cap 1:1 | mid TILED | right cap 1:1), then the top-right close button per
	// widget_state
	inline constexpr std::size_t bigmap_panel_frame = 0;
	inline constexpr std::size_t bigmap_header_first = 1;
	inline constexpr std::size_t bigmap_close_first = bigmap_header_first + three_slice_parts;
	[[nodiscard]] constexpr std::size_t bigmap_header_frame(three_slice part)
	{
		return bigmap_header_first + static_cast<std::size_t>(part);
	}
	// The close button has NO disabled frame, so `disabled` is not a valid argument (asserted: past the three frames
	// it would index a foreign frame).
	[[nodiscard]] constexpr std::size_t bigmap_close_frame(widget_state state)
	{
		assert(state != widget_state::disabled && "the bigmap close button has no disabled frame");
		return bigmap_close_first + static_cast<std::size_t>(state);
	}
}
