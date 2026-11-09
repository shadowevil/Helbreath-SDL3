#pragma once

#include "ui_slots.h" // the kit button widths and states
#include "events.h"
#include "renderer.h"
#include "ui_press_state.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace hb::client
{

	class font;
	class font_cache;
	struct screen_context;
	class sound_manager;
	class sprite;
	namespace tooltip_style
	{
		class scope;
	}

	// content_box_style::header values
	inline constexpr int content_box_header_none = 0;
	inline constexpr int content_box_header_ornate = 1; // header type 1: the ornate banner
	inline constexpr int content_box_header_bar = 2;    // header type 2: the bar, with an optional label plate

	// content_box_style::close_state values
	inline constexpr int content_box_close_normal = 0;
	inline constexpr int content_box_close_hover = 1;
	inline constexpr int content_box_close_pressed = 2;

	// layout choices, not slice geometry (that comes from the frame sizes); hand-tuned for the 75% chrome bake
	inline constexpr int header1_drop = 3;       // px header type 1 drops onto the box to close the gap
	inline constexpr int header2_drop = 6;       // px header type 2 drops onto the box to close the gap
	inline constexpr int label_plate_height = 32; // on-screen height of the 9-slice title plate
	inline constexpr int label_text_margin = 6;  // air between a title and the plate's decorative border, per side

	// a tiled band extends one px under each piece that covers it, so a sub-pixel join never shows a hairline
	inline constexpr int slice_underlap = 1;
	inline constexpr int slice_underlap_both = slice_underlap * 2; // one px at each end of a tiled band

	// gap between a label and its hint marker: tight, so the marker reads as attached to the word
	inline constexpr int hint_marker_gap = 2;

	// The nine slice frames of a 9-slice, in tl,t,tr,l,c,r,bl,b,br order.
	inline constexpr std::size_t nine_slice_count = 9;
	using nine_slice_frames = std::array<std::size_t, nine_slice_count>;

	// The eight border frames of an 8-slice (a 9-slice with an open centre), in tl,t,tr,l,r,bl,b,br order.
	inline constexpr std::size_t eight_slice_count = 8;
	using eight_slice_frames = std::array<std::size_t, eight_slice_count>;

	// How a content box is composed: border, header, label plate and bottom ornament.
	struct content_box_style
	{
		bool thick_frame = false; // false = thin border, true = thick border
		int header = content_box_header_none;
		bool show_label = false;  // header type 2's optional label plate
		// the narrowest header-2 label plate, logical px (0 = the default share); pass
		// content_box_title_plate().plate_w so the plate stretches to its title
		int label_min_width = 0;
		// extra plate height for a wrapped title (content_box_title_plate().extra_h); the plate grows DOWN from its
		// one-line top, so the panel's content must start that much lower
		int label_extra_height = 0;
		bool bottom_ornament = true;
		bool close_button = false;   // replace the top-right corner ornament with an actionable close button
		bool close_disabled = false; // draw the close button greyed out and treat it as non-actionable
		int close_state = content_box_close_normal; // ignored when close_disabled
		float fill_opacity = 1.0f;   // interior fill opacity (1 = opaque; < 1 lets the background show through)
		float fill_darken = 0.0f;    // darken the interior fill by this fraction (0 = unchanged, 0.25 = 25% darker)
	};

	// Composes a content-box panel from the pre-sliced `content_box` sprite into `area` (the frame rect,
	// logical coords); every measurement comes from the slice frames' own sizes.
	void draw_content_box(renderer& target, sprite& box, const rect& area, const content_box_style& style);

	// how far a header's art (and the title plate riding it) reaches above the top edge of the panel it is drawn on; 0
	// for no header. The drawn box is this much taller than `area`, so centring it counts the rise.
	[[nodiscard]] int content_box_header_rise(sprite& box, int header);

	// the close button's hit rect for a box drawn at `area` (close_button = true); `close` is the close_button sheet
	[[nodiscard]] rect content_box_close_rect(sprite& box, sprite& close, const rect& area);

	// the close ornament (from `box`) + the round X (from the close_button sheet `close`); the dialog draws it after
	// its contents so a scrollbar passes behind it. Pass the box's own style.
	void draw_content_box_close_button(renderer& target, sprite& box, sprite& close, const rect& area,
	                                   const content_box_style& style);

	// the header-2 label plate's rect, for centring a title; `label_min_width` is the floor the box was drawn with
	[[nodiscard]] rect content_box_label_rect(sprite& box, const rect& area, int label_min_width = 0,
	                                          int label_extra_height = 0);

	// The most lines a dialog title wraps onto before its lines shrink
	inline constexpr int max_title_lines = 2;

	// A title laid out for a width: one native line if it fits; else wrapped onto two native lines; only if those are
	// still too wide (or too tall for max_height) are they scaled down. One unbreakable word shrinks on one line.
	// Lines view `title`, which must outlive the fit.
	struct title_fit
	{
		std::array<std::string_view, max_title_lines> lines{};
		int line_count = 1;
		float scale = 1.0f;  // 1 = native size
		int widest = 0;      // the widest line at the native size, px
		int line_height = 0; // one native line, px
	};
	[[nodiscard]] title_fit fit_title_lines(font& title_font, std::string_view title, int max_width, int max_height = 0);

	// The header-2 plate a title needs on a panel `panel_width` wide: the fit, the plate width, and the height the plate
	// gains over a one-line plate (0 for one line). Dialog sizing and the title draw both read this.
	struct title_plate
	{
		title_fit fit;
		int plate_w = 0;
		int extra_h = 0;
	};
	[[nodiscard]] title_plate content_box_title_plate(sprite& box, font& title_font, std::string_view title,
	                                                  int panel_width);

	// the panel width that plate needs, header end caps included (dialog::title_content_width); 0 for no title
	[[nodiscard]] int content_box_title_panel_width(sprite& box, font& title_font, std::string_view title);

	// just the label plate into `plate`, with no header bar; content_box_label_height() is its art height
	void draw_content_box_label(renderer& target, sprite& box, const rect& plate);
	[[nodiscard]] int content_box_label_height();

	// `title` centred on the header-2 label plate, laid out as `plate` (the one the box was drawn with)
	void draw_content_box_title(renderer& target, sprite& box, const rect& area, font& title_font,
	                            const title_plate& plate);

	// `title` centred on the ornate header's parchment band, wrapped then shrunk to fit; takes the font cache because the
	// draw density is only known after measuring
	void draw_content_box_header1_title(renderer& target, sprite& box, const rect& area, font_cache& fonts,
	                                    float title_height, std::string_view title);

	// a standalone label plate centred at `center_x`, `gap` px above `panel_top`, carrying `title`; returns its rect
	rect draw_standalone_title_plate(renderer& target, sprite& box, font& title_font, std::string_view title,
	                                 int center_x, int panel_top, int gap);

	// a kit button: the normal/hover/pressed nine-slice built to `area` (any size at or above button_min_size) and
	// drawn in one call, with a centred label
	void draw_kit_button(renderer& target, sprite& buttons, font& label_font, const rect& area,
	                     std::string_view label, bool hovered, bool pressed);

	// the same kit button in the disabled frame with a greyed label (it takes no hover or press)
	void draw_kit_button_disabled(renderer& target, sprite& buttons, font& label_font, const rect& area,
	                              std::string_view label);

	// A popup's button label faces at one density: the regular face and its bold twin (screen_context hands them out).
	struct kit_button_faces
	{
		font& regular;
		font& bold;
	};

	// What a popup button does (ui-kit.md sect. 14, "Every popup has a button").
	enum class kit_button_role : std::uint8_t
	{
		secondary, // Cancel, No, Close, Revert: the regular label
		primary,   // the action the popup asks the user to take (OK, Yes, Keep, ...): the bold label
	};

	// HB-0772: a window's footer band - the one air round what it holds (buttons, a read-out), on every side
	inline constexpr int footer_band_pad = 4;
	// the band's height for a row of content `content_height` tall
	[[nodiscard]] constexpr int footer_band_height(int content_height)
	{
		return content_height + 2 * footer_band_pad;
	}
	// which end of a footer band a pinned control sits at
	enum class footer_edge : std::uint8_t
	{
		left,
		right,
	};
	// a one-line read-out pinned to `edge` of a footer band, footer_band_pad in from it, centred top to bottom; a
	// right-pinned run passes its `text_width`, measured once
	void draw_footer_text(renderer& target, font& face, std::string_view text, const rect& footer, footer_edge edge,
	                      const color& ink, int text_width = 0);

	// HB-0772: a label that changes at runtime takes the smallest kit preset (m -> l -> xl) that holds it with
	// button_label_air either side; one wider than xl takes xl. `label_width` is measured once by the owner.
	inline constexpr int button_label_air = 8;
	[[nodiscard]] ui_widgets::button_width fit_button_width(int label_width);

	// a popup's kit button; the role picks the label face, so the bold choice lives here alone
	void draw_kit_button(renderer& target, sprite& buttons, const kit_button_faces& faces, const rect& area,
	                     std::string_view label, bool hovered, bool pressed, kit_button_role role);

	// HB-0896: a price a kit_button carries inside its frame (Expand, a shop's Buy, a repair): the currency item's icon
	// and the amount, in the kit gold ink (red when the bag cannot cover it), right-aligned with the label at the left.
	struct kit_button_cost
	{
		std::uint32_t currency_item_id = 0;
		std::string_view amount; // the formatted amount; the caller keeps it alive across the call
		bool affordable = true;
	};

	// HB-0618: the kit's text button - one control for every kit text button, its differences properties (the frame
	// width, the role, enabled). Its rect is always its frame's own size (a re-bake never
	// strands a literal), its pointer state is press_state, and it fires on the kit's one activation
	// rule: a left RELEASE inside a press that began inside (ui-kit.md sect. 14). It plays the click itself and shows
	// the pressed frame while held.
	class kit_button
	{
	public:
		// a preset size (the named sizes the layouts were built on) ...
		explicit kit_button(ui_widgets::button_width width, kit_button_role role = kit_button_role::secondary)
			: m_size(ui_widgets::button_preset_size(width)), m_role(role)
		{
		}
		// ... or any size, clamped up to button_min_size
		explicit kit_button(ui_widgets::button_size size, kit_button_role role = kit_button_role::secondary)
			: m_size(clamp_size(size)), m_role(role)
		{
		}

		void set_width(ui_widgets::button_width width) { m_size = ui_widgets::button_preset_size(width); }
		void set_size(ui_widgets::button_size size) { m_size = clamp_size(size); }
		void set_role(kit_button_role role) { m_role = role; }
		// a disabled button draws greyed and never fires; a press on it is still the button's
		void set_enabled(bool enabled);
		[[nodiscard]] bool enabled() const { return m_enabled; }
		// the latched property: a button that stands for a chosen state (one of a set) keeps its pressed frame
		void set_latched(bool latched) { m_latched = latched; }
		// the focused property: the keyboard's current button (a front-end menu's sticky focus) shows the hover frame
		void set_focused(bool focused) { m_focused = focused; }

		// the button's size: a preset's, or the one set
		[[nodiscard]] static rect frame_size(ui_widgets::button_width width);
		[[nodiscard]] rect frame_size() const;
		// seats the button with its top-left at (x, y), at its size
		void place(int x, int y);
		// takes a hidden button off the screen: it neither draws a rect nor takes a press
		void unplace();
		// the gap between a pair's two buttons
		static constexpr int pair_gap = 12;
		// a modal's answer row: `first` then `second`, centred as a pair in `area` with their tops at `y`
		static void place_centred_pair(kit_button& first, kit_button& second, const rect& area, int y,
		                               int gap = pair_gap);
		// the pair's width (the answer row is a modal's widest fixed element, so it sizes the panel)
		[[nodiscard]] static int pair_width(const kit_button& first, const kit_button& second,
		                                    int gap = pair_gap);
		// an action row of any length: `row` left to right, `gap` apart, centred as a group in `area` with their tops at `y`
		static void place_centred_row(std::span<kit_button* const> row, const rect& area, int y, int gap);
		// the row's width (a window's footer sizes to its widest fixed element)
		[[nodiscard]] static int row_width(std::span<kit_button* const> row, int gap);
		// HB-0772: pinned to `edge` of a footer band, footer_band_pad in from it plus `offset` further along (a second
		// button beside the first), centred top to bottom in the band
		void place_in_footer(const rect& footer, footer_edge edge, int offset = 0);
		[[nodiscard]] const rect& bounds() const { return m_bounds; }
		[[nodiscard]] bool hot() const { return m_press.hot(); }

		// Hover, the press that arms it and the release that fires it. true = consumed (a press inside, or the release
		// of its own press); `activated` is set on the firing release (the click has played).
		bool handle_event(const event& incoming, sound_manager& audio, bool& activated);
		void clear_hover() { m_press.clear(); }
		// hover from a known pointer, for a button minted under a resting cursor (a re-laid row)
		void track_pointer(int x, int y) { m_press.track(m_bounds.width > 0 && m_bounds.contains(x, y)); }
		// lets go of an armed press without firing (a modal took the pointer)
		void cancel_press() { m_press.disarm(); }

		// a popup button: the role picks the regular or bold face
		void render(renderer& target, sprite& buttons, const kit_button_faces& faces, std::string_view label) const;
		// a button with one label face
		void render(renderer& target, sprite& buttons, font& label_font, std::string_view label) const;
		// HB-0896, the cost property: the label at the left, the price at the right inside one frame. Disabled, the
		// button draws its greyed label alone, with no price (the offer is gone).
		void render_with_cost(renderer& target, screen_context& ctx, sprite& buttons, font& label_font,
		                      std::string_view label, const kit_button_cost& cost) const;
		// the smallest kit preset that holds the label, the gap and the price (set it with set_width when the price changes)
		[[nodiscard]] static ui_widgets::button_width costed_width(screen_context& ctx, font& label_font,
		                                                           std::string_view label, const kit_button_cost& cost);

	private:
		[[nodiscard]] static ui_widgets::button_size clamp_size(ui_widgets::button_size size);
		// the frame in its current state and the label (centred, or at the left for a costed button); records the
		// widget for the agent bridge - the one draw render and render_with_cost share
		void draw_frame_and_label(renderer& target, sprite& buttons, font& label_font, std::string_view label,
		                          bool label_centred) const;

		ui_widgets::button_size m_size = ui_widgets::button_preset_size(ui_widgets::button_width::l);
		kit_button_role m_role = kit_button_role::secondary;
		bool m_enabled = true;
		bool m_latched = false;
		bool m_focused = false;
		rect m_bounds{};
		press_state m_press;
	};

	// HB-0823 (lifted from the Object Editor): one kit button's event, its owner's action run on activation; true when
	// the button took the event. The owner type comes from the action alone, so a base-class action (request_close)
	// binds the derived window.
	template <typename owner_type>
	bool press_kit_button(kit_button& button, const event& incoming, sound_manager& audio,
	                      std::type_identity_t<owner_type>& owner, void (owner_type::*action)())
	{
		bool activated = false;
		if (!button.handle_event(incoming, audio, activated))
		{
			return false;
		}
		if (activated)
		{
			(owner.*action)();
		}
		return true;
	}

	// a horizontal 3-slice from pre-baked frames: caps at native size, the middle tiled (never stretched);
	// dest.height should match the cap height
	void draw_three_slice_h(renderer& target, sprite& kit, std::size_t left, std::size_t mid,
	                        std::size_t right, const rect& dest);

	// a 9-slice from pre-baked frames: corners at native size, edges tiled along their axis, the centre both ways
	void draw_nine_slice(renderer& target, sprite& kit, const nine_slice_frames& frames, const rect& dest);

	// the same border with no centre: whatever is under `dest` shows through the middle. `tint` modulates every piece;
	// a translucent tint drops the tiled bands' underlap, since a doubled px would show as a brighter seam.
	void draw_eight_slice(renderer& target, sprite& kit, const eight_slice_frames& frames, const rect& dest,
	                      const color& tint = untinted_color);

	// draw_eight_slice scaled by `scale` about dest's top-left, for chrome in a scaled space (the action bar). Opens a
	// UI scale scope, so never call it inside one.
	void draw_eight_slice_scaled(renderer& target, sprite& kit, const eight_slice_frames& frames, const rect& dest,
	                             float scale);

	// The three shared corner radii of every rounded UI object, by role, in logical px (user rule, 2026-10-13); no
	// widget keeps its own. The helpers clamp a radius to half the shorter side, so a thin bar is still a pill.
	inline constexpr int ui_corner_radius_tooltip = 4; // tooltips, popups and say bubbles
	inline constexpr int ui_corner_radius_tight = ui_corner_radius_tooltip / 2; // small elements: chips, pills, bars
	inline constexpr int ui_corner_radius_wide = ui_corner_radius_tooltip * 2; // reserved for large panels
	// not a fourth size but a shape: as round as the box allows (the clamp makes it a disc or a pill), for the unread
	// badge and the presence dot
	inline constexpr int ui_corner_radius_round = 1 << 16;

	// A filled rectangle with `radius`-px rounded corners (alpha-blended, like fill_rect). Every rounded shape below is
	// rasterised anti-aliased at the real output pixels, never drawn logical-size and scaled up (HB-0493).
	// which corners a rounded shape rounds; the rest stay square (a panel hanging from an edge squares that side)
	enum class rounded_corners : std::uint8_t
	{
		top_left = 1,
		top_right = 2,
		bottom_left = 4,
		bottom_right = 8,
		bottom = bottom_left | bottom_right,
		all = top_left | top_right | bottom_left | bottom_right,
	};

	void fill_rounded_rect(renderer& target, const rect& area, int radius, const color& fill,
	                       rounded_corners corners = rounded_corners::all);

	// the same shape shaded from `top` to `bottom` down its height (a progress bar's fill)
	void fill_rounded_rect_shaded(renderer& target, const rect& area, int radius, const color& top, const color& bottom);

	// a 1px (logical) rounded outline drawn over a fill, so the interior keeps its own opacity
	void stroke_rounded_rect(renderer& target, const rect& area, int radius, const color& line,
	                         rounded_corners corners = rounded_corners::all);

	// The kit's border rule, in OUTPUT pixels: a kit outline is 1 px on every side, never thinner, and no outline is
	// ever thicker than kit_max_border_px (a pill that wants more weight asks for 2).
	inline constexpr int kit_border_px = 1;
	inline constexpr int kit_max_border_px = 2;

	// A rounded outline `border_px` WHOLE output pixels thick (clamped to kit_border_px..kit_max_border_px) on a rect
	// snapped to whole output pixels: every side gets the same thickness, with no anti-aliased partial row on any straight edge, and the
	// corner arcs keep the kit radius with a smooth coverage ramp (chips, pills). Nine-sliced from a white stand-in
	// and tinted at draw.
	void stroke_rounded_rect_crisp(renderer& target, const rect& area, int radius, const color& line,
	                               int border_px = kit_border_px, rounded_corners corners = rounded_corners::all);

	// A soft glow just INSIDE `area`: the tint's colour at the tint's alpha on the edge, easing to nothing `reach`
	// logical px in, following a `radius` rounded corner. It never leaves `area`, so neighbouring boxes cannot overlap.
	// One white bake nine-sliced to any size, tinted at draw (the pulse costs no bake).
	void draw_inner_glow(renderer& target, const rect& area, int radius, int reach, const color& glow);

	// The kit's pill frame (chips, return pills): a tight-radius `fill` (skipped when its alpha is 0) under a crisp
	// outline of `border_px` output pixels.
	void draw_pill_frame(renderer& target, const rect& box, const color& fill, const color& line,
	                     int border_px = kit_border_px);

	// A speech callout: the rounded `plate` and a pointer dropping `tail_height` below it at tail_x, `tail_half`
	// wide each side, filled and outlined as ONE shape with filleted joins. False when the pixel path is off.
	bool draw_callout(renderer& target, const rect& plate, int radius, int tail_x, int tail_half, int tail_height,
	                  const color& fill, const color& line);

	// Drops every cached rounded-shape bitmap; called once at shutdown, while the renderer still exists.
	void release_rounded_shapes();

	// the same outline with a gap (a callout tail's mouth) in its bottom edge between mouth_x0 and mouth_x1;
	// an empty, inverted or out-of-range mouth leaves the edge whole
	void stroke_rounded_rect_open_bottom(renderer& target, const rect& area, int radius, int mouth_x0,
	                                     int mouth_x1, const color& line);

	// the way a pie sweep turns away from 12 o'clock
	enum class pie_direction : std::uint8_t
	{
		clockwise,
		counter_clockwise,
	};

	// a countdown veil: the wedge swept from 12 o'clock by `swept_fraction` (clockwise unless told otherwise),
	// clipped to the rect rounded by `radius` (0 = square)
	void fill_pie_sweep(renderer& target, const rect& area, double swept_fraction, int radius,
	                    const color& fill, pie_direction direction = pie_direction::clockwise);

	// the inclusive range a cursor-anchored overlay's top-left may take on one axis; `high` is never below `low`
	struct overlay_bounds
	{
		int low = 0;
		int high = 0;
	};

	// Where a tooltip may sit so it stays inside the view after the active scale-about-the-cursor scope maps
	// it; `overlay_scale` is renderer::active_ui_scale() (1.0 = the plain clamp).
	[[nodiscard]] overlay_bounds cursor_overlay_bounds(float overlay_scale, int cursor, int box_extent,
	                                                   int view_extent);

	// The shared hover-hint tooltip near the cursor, drawn inside a tooltip_style::scope (HB-0872: at the UI scale)
	// and clamped inside the UI view. Mouse coordinates are UI-logical; pass a `text_font` baked at the scope's
	// density (a dialog_font_* face in game, a screen face under scope::front_end_screen).
	void draw_hint_tooltip(renderer& target, const tooltip_style::scope& tip, font& text_font, std::string_view text,
	                       int mouse_x, int mouse_y, int ui_width, int ui_height);

	// the width the hint marker takes after a label, gap included, so a row can reserve it before drawing
	[[nodiscard]] int hint_marker_width(font& icon_font);

	// the small info glyph flagging a hover hint, top-aligned after `label_end_x`; pass the small icon face
	void draw_hint_marker(renderer& target, font& icon_font, int label_end_x, int y, const color& ink);

	// The kit checkbox (HB-0295): the whole box is one Material Icons glyph (check_box / check_box_outline_blank),
	// drawn in one ink per look - no art frame and no primitive square.
	enum class checkbox_look : std::uint8_t
	{
		normal,
		hover,
		disabled,
	};
	// the drawn box, logical px: the glyph's square spans 3/4 of its em, so the em is size * 4 / 3
	inline constexpr int checkbox_size = 12;
	inline constexpr float checkbox_em = 16.0f;
	inline constexpr int checkbox_glyph_inset = 2; // the em's blank margin around the square (64 of 512 units, 1/8 em)

	inline constexpr float checkbox_screen_scale = 1.0f; // a screen draws its checkbox unscaled

	// the icon face at the checkbox's em; a dialog passes its window scale, a screen takes the default
	[[nodiscard]] font& checkbox_font(font_cache& fonts, float draw_scale = checkbox_screen_scale);
	// the box with its top-left at (x, y), checkbox_size square
	void draw_checkbox(renderer& target, font& box_font, int x, int y, bool checked, checkbox_look look);

} // namespace hb::client
