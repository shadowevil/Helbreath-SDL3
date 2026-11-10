#pragma once

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING (agent_widgets below)
#include "content_box.h"  // kit_button (the confirm-revert modal's Keep / Revert)
#include "dialog_id.h"  // the closed enum of dialog identities (registry keys)
#include "drag_broker.h" // drag_payload + drag_broker (owned by the manager; sources forward through it)
#include "events.h"
#include "renderer.h"
#include "rich_text.h" // dialog bodies are rich text, laid out once (HB-0481)
#include "ui_controls.h"
#include "ui_resize_grip.h"
#include "ui_colors.h"

#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	class font;
	class item_drop_target;
	class sprite;
	struct screen_context;

	// The logical view dialogs lay out in: always 480 tall; its width is the live ui_width(), and the 4:3
	// width is only the placeholder a dialog centres in before on_open reads the real one.
	inline constexpr int dialog_view_height = 480;
	inline constexpr int dialog_classic_view_width = 640;

	// Normal dialogs sit below the HUD action bar, modal ones above everything (they dim + block); the action
	// bar is the implicit tier between the manager's two render passes.
	enum class dialog_tier : std::uint8_t
	{
		normal,
		modal,
	};

	// Base movable window: owns the chrome (content-box panel, title plate, close button, bottom tabs, one scroll
	// per page) and the drag / close / tab / scroll handling; the derived class lays out, draws and hit-tests its page.
	class dialog
	{
	public:
		dialog(dialog_id id, std::string title, dialog_tier tier);
		virtual ~dialog() = default;

		dialog(const dialog&) = delete;
		dialog& operator=(const dialog&) = delete;

		void render(renderer& target, screen_context& ctx);
		// Cursor-anchored overlays (a tooltip), drawn after the HUD inside `tip`, the UI scale about the cursor
		// (HB-0872). Lay out in logical units; hand `tip` to the kit's tooltip calls. Default no-op.
		virtual void render_cursor_overlay(renderer& /*target*/, screen_context& /*ctx*/,
		                                   const tooltip_style::scope& /*tip*/)
		{
		}
		// Drop live hover state; the manager calls it on a window a window in front covers at the cursor, so an
		// occluded window never shows a hover through the one on top. Default no-op.
		virtual void clear_hover() {}
		// a left press landed outside this window (the world, the HUD, another window): drop any text focus
		virtual void on_press_outside() {}
		// Returns true when the dialog consumed the event. The manager raises the dialog on a consumed press.
		bool handle_event(const event& incoming, screen_context& ctx);
		virtual void update(double step_seconds);
		// Called once on install, BEFORE the first render, so a dialog can size + place itself up front (no
		// top-left flash). Default no-op.
		virtual void on_open(screen_context& /*ctx*/) {}
		// Run by the manager before every draw, ahead of the popup re-centre: a dialog whose content size depends on
		// data set after on_open (a message) refits here, so the panel grows and stays centred. Default: nothing.
		virtual void fit_content(screen_context& /*ctx*/) {}

		// Child dialogs queued via spawn(), handed to the manager so a dialog can open another (e.g. the
		// Settings Apply opening a confirm-revert modal). The manager drains this each frame.
		[[nodiscard]] std::vector<std::unique_ptr<dialog>> take_pending_children();

		void set_size(int width, int height);
		// Size the PANEL so its CONTENT AREA is (content_w x content_h) - the inverse of compute_layout's chrome
		// overhead, so a dialog fits itself to its content. Needs ctx for the baked chrome slice sizes.
		void set_content_size(int content_w, int content_h, screen_context& ctx);
		// A modal took the pointer: every armed press lets go without firing, and a move or resize ends where it is
		// now, unsaved. The page's own controls let go in cancel_page_press().
		void cancel_press();
		// true while this window's handle_event runs (a modal it opens must not cancel its own press)
		[[nodiscard]] bool handling() const { return m_handling; }

	private:
		// handle_event's body: the drags, the popups, then the press, move, release and key routing
		bool route_event(const event& incoming_raw, screen_context& ctx);

	public:
		// the content width a panel `panel_w` wide leaves, set_content_size's width inverted
		[[nodiscard]] int content_width_for(int panel_w, screen_context& ctx) const;
		void set_position(int x, int y);
		void center_in(int view_width, int view_height);
		// Seats the whole drawn box (header art above the panel, tabs below it) on the exact centre of the WINDOW
		// (the full UI view, never the 4:3 sub-view), allowing for the UI scale it draws about its panel centre.
		void center_in_window(screen_context& ctx);
		// Everything the window draws, in logical screen space (frame_extent at the UI scale).
		[[nodiscard]] rect drawn_bounds(const screen_context& ctx) const;
		// Slides the window sideways off `other` (a drawn rect: the open bag) to the side with more room, flush to
		// it and kept inside the UI width; a window already clear of it stays put. Height is left alone.
		void place_clear_of(const rect& other, const screen_context& ctx);
		// Whether this is a popup / alert: the manager keeps it on the window centre, on open and on every change of
		// window size, UI scale or panel size. Modal notifications are; a window the player moves or docks is not.
		[[nodiscard]] virtual bool is_popup() const { return m_tier == dialog_tier::modal; }
		void select_tab(int index); // open straight to a given page (e.g. Settings -> Graphics)
		// A page's scroll: follow the newest line of a log (jump to the bottom), and whether the page sits there.
		void scroll_page_to_end(int page);
		[[nodiscard]] int page_scroll_target(int page) const;
		void shift_page_scroll(int page, int delta);
		// The size to remember across opens: what the user chose, never one the window-above-the-floor correction cut.
		[[nodiscard]] size_px remembered_size() const
		{
			return m_uncorrected_size.value_or(size_px{m_panel.width, m_panel.height});
		}
		[[nodiscard]] bool page_at_end(int page) const;

		// Resizable windows (HB-0560), opt-in: a window that returns its minimum panel size gets the kit resize grip in
		// the panel's bottom-right corner, its size remembered with its position (and written to client.json). The
		// default (none) leaves a window fixed. The panel may grow until its corner meets the UI view's edge.
		[[nodiscard]] virtual std::optional<size_px> min_size() const { return std::nullopt; }
		[[nodiscard]] bool resizable() const { return min_size().has_value(); }
		// the grip's hit rect in the window's own unscaled space (empty when fixed or not yet laid out)
		[[nodiscard]] const rect& resize_grip() const { return m_grip; }
		[[nodiscard]] bool resizing() const { return m_resize.active(); }
		// HB-0626: the shortest panel the window still works at, its pages or lists scrolling the rest. The manager
		// shrinks the panel toward it when the window drawn at the UI scale is taller than the view above the action
		// bar, and grows it back once there is room. Resizable windows: their minimum; fixed ones: opt-in, else none.
		[[nodiscard]] std::optional<int> min_fit_height() const;

		[[nodiscard]] const rect& panel() const { return m_panel; }
		// the window's transform: scaled about its panel centre by the user's UI scale (1.0 when it opts out); a
		// face the window draws at its own size (the checkbox glyph) is baked at this scale
		[[nodiscard]] float window_scale(const screen_context& ctx) const;
		// The draggable header band, in the window's own UNSCALED space (it hangs above the panel). Public
		// because the manager has to keep it reachable - see dialog_manager::set_drag_floor.
		[[nodiscard]] const rect& title_band() const { return m_title_band; }
		// Everything the window draws, in its own UNSCALED space: the panel plus the title and tab bands.
		[[nodiscard]] rect frame_extent() const;
		[[nodiscard]] dialog_tier tier() const { return m_tier; }
		[[nodiscard]] dialog_id id() const { return m_id; }
		[[nodiscard]] bool wants_close() const { return m_wants_close; }
		[[nodiscard]] bool is_capturing() const; // mid-drag or with an open popup - gets mouse events first
		[[nodiscard]] bool hit(int x, int y) const;
		[[nodiscard]] bool over_ornament(int x, int y) const; // inside ornament_hit_rect, which may be empty
		[[nodiscard]] bool over_inert_piece(int x, int y) const; // inside inert_hit_rect, which may be empty
		// Whether a whitespace right-click or Escape may close it. A persistent HUD widget (the minimap) or a
		// forced-choice modal overrides to no, so Escape skips it.
		[[nodiscard]] virtual bool dismissable() const { return true; }
		// A user dismissal: the X, a whitespace right-click or Escape. Default: close now. A window the server owns
		// (the Mailbox) overrides it to ask the server, and closes when the server says so.
		virtual void dismiss() { request_close(); }
		// Whether this window covers the play field so the world behind it should be dimmed and NOT receive
		// clicks (the action bar still works). Default no; the near-full-screen big map overrides to yes.
		[[nodiscard]] virtual bool blocks_world_input() const { return false; }
		// Whether a world-blocking window also dims the world behind it. A window that must show the world
		// undimmed (the shadow editor) answers no. Default yes.
		[[nodiscard]] virtual bool dims_world() const { return true; }
		// Whether this window is scaled by the user's small-dialog UI scale. Default yes; a full-screen window
		// (the big map) overrides to no so it renders at its baked size regardless of the UI scale.
		[[nodiscard]] virtual bool scales_with_ui_scale() const { return true; }
		// A piece drawn outside the panel that still takes clicks (the minimap's coordinates tab), window-local and
		// unscaled; an empty rect adds nothing to hit().
		[[nodiscard]] virtual rect ornament_hit_rect() const { return rect{}; }
		// A piece drawn outside the panel that only informs (the minimap's mail envelope), window-local and unscaled:
		// hit() counts it, and a press on it is consumed without dragging the window. An empty rect adds nothing.
		[[nodiscard]] virtual rect inert_hit_rect() const { return rect{}; }
		// The action bar's top (screen logical y), handed over by the manager every update; a window that docks to
		// the bottom edge rests on it instead of sliding under the bar. Default ignores it.
		virtual void set_dock_floor(int logical_y) { m_resize_floor_y = logical_y; }

		// A dialog that RECEIVES item drops returns itself here (and inherits item_drop_target); the broker finds
		// targets through this rather than dynamic_cast. Default: not a drop target.
		[[nodiscard]] virtual item_drop_target* as_drop_target() { return nullptr; }
		// Called by the broker when a live drag THIS dialog started is hard-cancelled (a modal stole focus, or
		// this dialog closed mid-drag). The source clears its own drag bookkeeping. Default no-op.
		virtual void cancel_drag() {}
		// the page's press-and-release controls let go of an armed press (cancel_press)
		virtual void cancel_page_press() {}

#ifdef DEF_CLAUDE_TESTING
		// Agent-bridge widget discovery in LOGICAL screen space: the base chrome plus agent_page_widgets, mapped
		// through the window's UI scale here. NOT virtual, so no window can skip the mapping.
		[[nodiscard]] std::vector<agent_widget> agent_widgets(screen_context& ctx);
		// the owner name its widgets carry ("dialog:<id>")
		[[nodiscard]] std::string agent_owner() const;
#endif
		// whether a LOGICAL screen point lands on the window (its UI scale applied)
		[[nodiscard]] bool hits_screen_point(const screen_context& ctx, int x, int y) const;

	protected:
		// The two content-box header kinds header_kind() picks between.
		static constexpr int header_banner = 1; // the ornate banner (no title plate)
		static constexpr int header_bar = 2;    // the standard bar + title plate

		// Close policy: the close button ACTS only while this returns true. Closable -> always;
		// notification -> never (dismissed another way); conditional -> a caller-owned predicate.
		[[nodiscard]] virtual bool can_close() const { return true; }

		// Whether the close-button chrome is drawn at all; a non-closable window still shows a disabled socket
		// unless it overrides this to false (the "You have died" prompt).
		[[nodiscard]] virtual bool shows_close_button() const { return true; }

		// Opts a fixed window into the fit to the view (min_fit_height): call once its panel is sized.
		void allow_fit_down_to(int panel_height) { m_min_fit_height = panel_height; }

		// A modal's own backdrop over everything behind it; empty = the manager's standard modal veil.
		[[nodiscard]] virtual std::optional<color> modal_backdrop() const { return std::nullopt; }

		// Which content-box header straddles the top of the panel. It sits ABOVE the panel either way, so it never
		// moves where the content seats.
		[[nodiscard]] virtual int header_kind() const { return header_bar; }

		// Empty -> a single untabbed page. Otherwise one bottom tab per label, each its own scroll page.
		[[nodiscard]] virtual std::vector<std::string> tab_labels() const { return {}; }

		// The total content height of `page` (drives the scrollbar range).
		[[nodiscard]] virtual int page_content_height(int page) const = 0;
		// Position the page's controls. `area` is the visible content rect, `top_y` is where the page content
		// starts (already scrolled). Render and event passes both call this first so hit rects match the art.
		virtual void layout_page(int page, const rect& area, int top_y, screen_context& ctx) = 0;
		// The two drawing phases: the panel (the default draws the content-box chrome; a window with its own art
		// overrides it), then the body inside `area`, the visible content rect.
		virtual void render_background(renderer& target, screen_context& ctx);
		virtual void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) = 0;
		virtual bool handle_page_event(const event& incoming, int page, screen_context& ctx) = 0;
		// Unclipped overlay drawn after the contents (dropdown popups that escape the scroll viewport).
		virtual void render_page_overlay(renderer& target, int page, screen_context& ctx);
		[[nodiscard]] virtual bool page_has_open_popup(int /*page*/) const { return false; }
		// HB-0612: an open list inside the window (the chat input's palette) gets the window's events first, like a
		// popup, but never captures the mouse outside the window, so the HUD bar keeps its clicks.
		[[nodiscard]] virtual bool page_has_open_list_popup(int /*page*/) const { return false; }
		// Whether the page is mid-interaction (e.g. an item drag) and must keep the event stream even when the
		// cursor leaves the panel - ORed into is_capturing() so the manager routes move/release here first.
		[[nodiscard]] virtual bool page_is_capturing() const { return false; }
		// Whether the base draws the content-box close button (deferred, after the contents, so the scrollbar
		// passes behind it). A window that draws its OWN background and has no X overrides this to false.
		[[nodiscard]] virtual bool draws_content_box_chrome() const { return true; }
		// Whether the body is scissored to the scroll viewport. A never-scrolling window whose art may overflow its
		// panel (the bag's free-floating items) overrides this to false.
		[[nodiscard]] virtual bool clips_page_contents() const { return true; }
		// Called after a window-drag (moving the panel) releases. Default no-op; the minimap overrides it to
		// snap to the nearest corner. m_panel already holds the dropped position.
		virtual void on_window_drag_end() {}
		// Called after a resize-grip drag releases, and (HB-0560) on every pass of the drag with the panel already at its
		// new size, so a window can re-measure what it laid out once. Default no-op.
		virtual void on_resized(screen_context& /*ctx*/) {}

#ifdef DEF_CLAUDE_TESTING
		// The active page's fixed footer / header band, recomputed exactly as render does, so a window can report
		// the controls it lays out there on demand.
		[[nodiscard]] rect agent_footer_rect(screen_context& ctx);
		[[nodiscard]] rect agent_header_rect(screen_context& ctx);
		// The visible scroll viewport of the active page, as the last layout pass left it: a scrolled row whose centre
		// is outside it takes no press (press_reaches_page), so a report marks it not visible.
		[[nodiscard]] rect agent_scroll_viewport(screen_context& ctx);

		// The derived window's own controls in its UNSCALED LOCAL space, with bare ids ("confirm");
		// agent_widgets() prefixes the dialog_id name and maps them to screen space. Default: none.
		virtual void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
		{
			static_cast<void>(out);
			static_cast<void>(ctx);
		}
#endif

		// Runs before the header and footer heights are read for a layout, so a window whose bands derive from live
		// settings (the chat dialog's font size) answers them with this frame's values. Default: nothing.
		virtual void before_page_bands(screen_context& /*ctx*/) {}

		// A fixed, NON-scrolling toolbar band at the top of the content, opaque to clicks (0 = none). Unlike the
		// footer it also gets keyboard events, and popup events first while page_has_open_popup() is set.
		[[nodiscard]] virtual int page_header_height(int /*page*/) const { return 0; }
		// How far the header band reaches UP past the content top into the empty strip under the frame border (the
		// close button's housing clearance), so a header can fill the whole top area. The band keeps its own hit rect.
		[[nodiscard]] virtual int page_header_rise(int /*page*/) const { return 0; }
		// the most a header may rise: the strip between the border slice and the content top that the close housing leaves
		[[nodiscard]] static constexpr int max_header_rise()
		{
			return header_to_content_gap + close_housing_clearance;
		}
		virtual void render_page_header(renderer& /*target*/, int /*page*/, const rect& /*header*/,
		                                screen_context& /*ctx*/) {}
		virtual bool handle_page_header_event(const event& /*incoming*/, int /*page*/, const rect& /*header*/,
		                                      screen_context& /*ctx*/) { return false; }

		// A fixed, NON-scrolling footer band at the bottom of the content (above the tabs) for controls that
		// must stay reachable while the settings scroll - e.g. the Settings Apply button. 0 = no footer.
		[[nodiscard]] virtual int page_footer_height(int /*page*/) const { return 0; }
		virtual void render_page_footer(renderer& /*target*/, int /*page*/, const rect& /*footer*/,
		                                screen_context& /*ctx*/) {}
		virtual bool handle_page_footer_event(const event& /*incoming*/, int /*page*/, const rect& /*footer*/,
		                                      screen_context& /*ctx*/) { return false; }

		// The CONTENT width the header-2 title plate needs (0 when none draws), so a window fitting itself to its
		// content can let a long title WIDEN the panel instead of clipping on the plate.
		[[nodiscard]] int title_content_width(screen_context& ctx) const;
		// How much taller the header-2 plate gets when the title wraps onto two lines on a `panel_w`-wide panel (0 for one
		// line). The content starts that much lower; set_content_size and compute_layout both add it.
		[[nodiscard]] int title_extra_height(int panel_w, screen_context& ctx) const;
		// the title plate for `panel_w`, measured once per (title, panel width, font) and reused by layout and draw
		[[nodiscard]] const title_plate& cached_title_plate(int panel_w, screen_context& ctx) const;

		[[nodiscard]] int active_page() const;
		// an unread count shown as a badge after a tab's label (HB-0562); 0 or less shows none. Call it on a change only.
		void set_tab_badge(int page, int count);
		// a breathing glow on a tab's label, 0..1 (HB-0771: the Character window's Attributes tab while points are unspent)
		void set_tab_pulse(int page, double amount);
		void request_close() { m_wants_close = true; }
		void spawn(std::unique_ptr<dialog> child); // queue a child dialog for the manager to open

		// Item drag FROM this dialog, through the manager's broker (which owns the floating icon and the drop).
		// The grab offset is the cursor's native-pixel offset within the icon; the source keeps its own bookkeeping.
		void begin_item_drag(const drag_payload& payload, int grab_offset_x, int grab_offset_y);
		// Resolve the drop at the current cursor (read from ctx). Returns accepted (a target/world took it) or
		// rejected (snap back / leave put). Inert if no broker / no active drag.
		[[nodiscard]] drag_broker::drop_result end_item_drag(screen_context& ctx);
		// Abort a live drag WITHOUT delivering it (e.g. the source is closing): clears the broker and resets the
		// source via cancel_drag(). Use this, not end_item_drag, when closing a window mid-drag.
		void cancel_item_drag();
		[[nodiscard]] bool item_drag_active() const; // the broker has a live drag (any source)
		// the live drag's item, or nullptr; a drop target lights what the held item could land on (HB-0834)
		[[nodiscard]] const drag_payload* item_drag_payload() const;
		// HB-0834: the bag units this window holds (bag_reservations, per unit): a stack with every unit held fades and
		// takes no input; a partly held one acts on its free units. Replaces this window's set; closing releases it.
		void hold_bag_items(std::span<const bag_hold> holds);
		void release_bag_items();
		[[nodiscard]] bool bag_item_disabled(std::uint64_t row_id, int stack) const; // every unit held
		[[nodiscard]] int bag_item_free_units(std::uint64_t row_id, int stack) const; // no window holds them
		[[nodiscard]] int bag_item_free_units_for_me(std::uint64_t row_id, int stack) const; // none of the OTHER windows hold them
		[[nodiscard]] bool bag_item_held_elsewhere(std::uint64_t row_id) const; // a window other than this one holds a unit
		// The kit's drop-onto-a-holder path: a single free unit calls `on_units(1)` at once; a stack of `free_units` > 1
		// asks "how many?" first (the quantity picker, default 1, Max = all) and calls `on_units(n)` on confirm only.
		// `on_units` receives this window found again by id when the picker confirms (never run if it closed).
		void pick_hold_units(int free_units, std::function<void(dialog&, int)> on_units);
		// Whether the cursor sits over this window's panel, through the UI scale - a drop target lights its cue
		// with this, since the broker does not notify a target while an item merely hovers.
		[[nodiscard]] bool cursor_over_panel(screen_context& ctx) const;
		// The cursor in this window's OWN unscaled space (ctx's mouse is raw), for render-time hit tests against
		// the rects layout produced.
		void cursor_local_point(screen_context& ctx, int& local_x, int& local_y) const;
		// the same for any LOGICAL screen point (an event's, when the cursor in ctx may lag it)
		void screen_point_local(const screen_context& ctx, int screen_x, int screen_y, int& local_x, int& local_y) const;

		dialog_id m_id{};
		std::string m_title;
		// cached_title_plate's memo and the key it was measured under (the lines view m_title_plate_title)
		mutable title_plate m_title_plate;
		mutable std::string m_title_plate_title; // the plate's lines view this copy, never m_title's buffer
		mutable int m_title_plate_width = -1;
		mutable const font* m_title_plate_font = nullptr;
		mutable float m_title_plate_font_height = 0.0f;
		dialog_tier m_tier = dialog_tier::normal;
		rect m_panel{};
		bool m_wants_close = false;

	private:
		// the content inset inside the chrome's border slices
		static constexpr int content_side_pad = 4;      // left inset inside the border, before the content
		static constexpr int content_right_pad = 3;     // right inset: small, so the scrollbar hugs the border
		static constexpr int header_to_content_gap = 2;
		// with a close button, the content starts below its housing: the HB-0295 housing art (content_box 28) reaches
		// 11.5 px under the content top inside the content column (over the scrollbar and right-aligned values)
		static constexpr int close_housing_clearance = 13;
		static constexpr int content_bottom_gap = 4;    // content keeps clear of the bottom border
		static constexpr int tab_overhang_tuck = 2;     // px the tabs tuck under the bottom edge; the rest hangs below
		static constexpr int tab_left_inset = 8;        // tabs hang from the LEFT (not centered), inset past the corner
		// a point no control is ever under: a release there only lets go of a press
		static constexpr int nowhere_coordinate = -(1 << 20); // far off any window, and safe under the window scale
		[[nodiscard]] static event released_nowhere(const event& incoming);

		// Where the active page's three bands ended up, plus the scroll view that owns the middle one.
		struct page_bands
		{
			rect content_area{}; // the whole content rect inside the chrome
			rect header_area{};  // the fixed band at the top (height 0 when the page has no header)
			rect footer_area{};  // the fixed band at the bottom (height 0 when the page has no footer)
			rect scroll_viewport{}; // the scrolling middle band (content minus header and footer)
			int tabs_top = 0;    // y the bottom tab strip hangs from
			scroll_view* scroll = nullptr; // the active page's scroll view, viewport + content height applied
		};

		void ensure_pages();
		// Lays the tab strip out under the panel, hung from its left corner.
		void layout_tabs(int tabs_top, font& label_font, sprite& tab_sheet);
		// Chrome geometry derived from the content-box slice sizes (so it tracks the baked chrome scale). Fills
		// the full content rect + the bottom-tab anchor, and updates the title/tab hit bands.
		void compute_layout(screen_context& ctx, rect& content_area, int& tabs_top);
		// The page's layout pass - chrome, header/scroll/footer split, scroll view, then layout_page - shared by
		// render() and handle_event() so both see the same rects.
		page_bands layout_active_page(screen_context& ctx);

		// handle_event's per-event-type routing, after the cursor is mapped into this window's space
		bool route_wheel(const event& incoming, int page, const page_bands& bands, screen_context& ctx);
		bool route_move(const event& incoming, int page, const page_bands& bands, screen_context& ctx);
		bool route_press(const event& incoming, const event& incoming_raw, int page, const page_bands& bands,
		                 screen_context& ctx);
		bool route_release(const event& incoming, int page, const page_bands& bands, screen_context& ctx);
		bool route_key(const event& incoming, int page, const page_bands& bands, screen_context& ctx);
		// A press reaches the page's controls only inside the visible scroll viewport, so a control scrolled
		// out of view never fires and the press falls through to the window drag.
		bool press_reaches_page(const event& press, int page, const page_bands& bands, screen_context& ctx);

		// Re-seats a popup on the window centre when the window, UI scale or panel size changed since the last time.
		void keep_centred(screen_context& ctx);

		// the grip drag: start it from a press on the grip, move the panel's size with the cursor
		void begin_resize(const event& press_raw, screen_context& ctx);
		void apply_resize(int raw_x, int raw_y, screen_context& ctx);

		void panel_pivot(int& pivot_x, int& pivot_y) const;
		// a raw logical screen point -> this window's unscaled local space (the inverse of the render scale)
		void screen_to_local(float scale, int screen_x, int screen_y, int& local_x, int& local_y) const;
		// a local rect -> the logical screen rect it draws at; gameplay needs it too (keep_grip_reachable), so it
		// must never move inside DEF_CLAUDE_TESTING - that broke the release build once (C3861)
		[[nodiscard]] rect local_to_screen(float scale, const rect& local) const;

		tab_strip m_tabs;
		std::vector<scroll_view> m_page_scroll; // one per page: independent scroll positions
		bool m_pages_built = false;
		bool m_dragging = false;
		resize_drag m_resize; // the grip's drag, in raw screen px
		rect m_grip{};        // the resize grip, window-local (empty unless resizable)
		int m_resize_left = 0; // the panel's on-screen top-left when the grip was grabbed: a scaled window grows
		int m_resize_top = 0;  // about its centre, so the position is solved to keep this corner still
		int m_resize_floor_y = dialog_view_height; // the action bar top: a resize never grows the panel past it
		bool m_geometry_dirty = false; // a drag or resize ended: the manager writes the geometry out
		std::optional<size_px> m_uncorrected_size; // set while the floor correction holds the window smaller than chosen
		std::optional<int> m_min_fit_height; // a fixed window's allow_fit_down_to floor (none = it never shrinks)
		bool m_fit_covers_bar = false; // fit_frame_to_view fell back to the whole view: the window draws over the bar
		int m_drag_dx = 0;
		int m_drag_dy = 0;
		bool m_handling = false;
		press_state m_close; // the close X: hover, and a press that closes on its release inside (ui-kit.md sect. 14)
		// the content_box_style::close_state the X draws with: pressed while held over it, hover, or normal
		[[nodiscard]] int close_look() const;
		rect m_title_band{};    // draggable header band (the title plate hangs above the panel)
		rect m_tab_band{};      // the bottom tabs' hit band (they hang below the panel like ornaments)
		std::vector<std::unique_ptr<dialog>> m_pending_children;

		// What a popup was last centred for: a change of any field re-centres it, a drag leaves it where it is.
		struct centred_for
		{
			int view_width = 0;
			int view_height = 0;
			int panel_width = 0;
			int panel_height = 0;
			float scale = 0.0f;
			bool operator==(const centred_for&) const = default;
		};
		std::optional<centred_for> m_centred_for;

		drag_broker* m_broker = nullptr; // non-owning; the manager wires it in when this dialog is installed
		bool m_opened = false;           // the manager has run on_open() (+ position restore) once - see prime()
#ifdef DEF_CLAUDE_TESTING
		bool m_closed_by_escape = false; // Escape was routed here and it closed: window_closed says via "esc"
		// the kit controls the last draw recorded (HB-0625); agent_widgets adds any the window did not list itself
		agent_kit_capture m_agent_drawn;
		static constexpr std::string_view agent_drawn_prefix = "auto.";   // an id no window lists by hand
		static constexpr std::string_view agent_drawn_unnamed = "button"; // a drawn control with no label
		// appends the drawn kit controls whose rect no listed widget already has, as `auto.<label>`
		void agent_add_drawn(std::vector<agent_widget>& out, std::size_t page_first) const;
#endif
		friend class dialog_manager;     // so install()/prime() reach m_broker / m_opened without public mutators
	};

	// Always closable (the System menu and most windows).
	class closable_dialog : public dialog
	{
	public:
		using dialog::dialog;

	protected:
		[[nodiscard]] bool can_close() const override { return true; }
	};

	// Server-pushed notification: modal, never closes by the X. A derived dialog dismisses itself (a button,
	// a countdown). Construct it on the modal tier.
	class notification_dialog : public dialog
	{
	public:
		notification_dialog(dialog_id id, std::string title);

		[[nodiscard]] bool dismissable() const override { return false; } // dismissed by its own controls / countdown

	protected:
		[[nodiscard]] bool can_close() const override { return false; }
	};

	// Closes only when its predicate allows (e.g. "all required fields filled"). The dialog owns the
	// condition via a std::function so the close gate lives with the dialog.
	class conditional_close_dialog : public dialog
	{
	public:
		conditional_close_dialog(dialog_id id, std::string title, dialog_tier tier,
		                         std::function<bool()> can_close_when);

	protected:
		[[nodiscard]] bool can_close() const override;

	private:
		std::function<bool()> m_can_close_when;
	};

	// A blocking Keep / Revert modal for a risky display change already applied: a countdown auto-fires the
	// revert. The callbacks take no arguments; the spawner captures what they need.
	class confirm_dialog : public notification_dialog
	{
	public:
		confirm_dialog(dialog_id id, std::string title, std::string message, double revert_seconds,
		               std::function<void()> on_keep, std::function<void()> on_revert);

		void update(double step_seconds) override;
		// fits the panel's height to the message, the countdown and the Keep / Revert row, at the panel's width
		void on_open(screen_context& ctx) override;

	protected:
		[[nodiscard]] bool shows_close_button() const override { return false; } // Keep / Revert are the only way out
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void cancel_page_press() override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		// one answer, by button or Escape (= Revert): the callback, then close
		void answer(bool keep);

		static constexpr int panel_width = 300;
		static constexpr int panel_height = 150; // the size minted with, before on_open fits the height
		static constexpr int placeholder_content_h = 100;

		static constexpr int btn_bottom_margin = 4;

		static constexpr int content_top_margin = 4;
		static constexpr int line_row_gap = 2;      // extra spacing between wrapped message lines
		static constexpr int countdown_top_gap = 4; // gap between the message block and the countdown line
		static constexpr int countdown_to_button_gap = 6; // the countdown line keeps clear of the button row

		std::string m_message;
		rich_text::paragraph m_body;
		rich_text::paragraph m_countdown;
		int m_content_h = placeholder_content_h; // fitted in on_open; never scrolls
		double m_remaining = 0.0;
		std::function<void()> m_on_keep;
		std::function<void()> m_on_revert;
		kit_button m_keep{ui_widgets::button_width::l, kit_button_role::primary};
		kit_button m_revert{ui_widgets::button_width::l};
	};

	// Owns and renders the dialog stack: z-order, tiers, click-to-raise, drag capture and hover wheel routing.
	// Modals dim the screen and swallow all input; the HUD action bar draws between the two render passes.
	class dialog_manager
	{
	public:
		using dialog_factory = std::function<std::unique_ptr<dialog>()>;

		dialog_manager(); // constructs the owned broker with *this

		// Registry: only a registered id can be opened. Re-registering replaces (debug log); re-opening an open id
		// mints a fresh instance at the front.
		void register_dialog(dialog_id id, dialog_factory factory);
		void open(dialog_id id);   // unregistered id => log::warning + no-op (recoverable, never throws)
		void toggle(dialog_id id); // open if closed, else close
		[[nodiscard]] bool is_open(dialog_id id) { return find(id) != nullptr; }

		void close_by_id(dialog_id id);
		[[nodiscard]] dialog* find(dialog_id id);

		// Where a window stands, as reported to the placement sink: open or closed, its top-left and (resizable windows
		// only, else 0) its panel size, logical px.
		struct placement_report
		{
			bool open = false;
			int x = 0;
			int y = 0;
			int width = 0;
			int height = 0;
		};
		using placement_sink = std::function<void(dialog_id, const placement_report&)>;
		// Told when a window opens, closes, or a move or resize ends (never per frame); popups are not reported. The
		// owner decides what to keep. A null sink reports nothing.
		void set_placement_sink(placement_sink sink) { m_placement_sink = std::move(sink); }
		// Where `id` next opens (clamped on-screen at that open); replaces this session's memory of it.
		void seed_placement(dialog_id id, int x, int y, int width, int height);
		// Drops every remembered place, so the next open of each window uses its own default.
		void forget_placements() { m_last_placement.clear(); }
		// Typed find: the registry maps an id to exactly one concrete type, so this downcast is safe by
		// construction. The per-frame "feed the open dialog" sites use it instead of find() + static_cast.
		template <class T>
		[[nodiscard]] T* find_as(dialog_id id)
		{
			return static_cast<T*>(find(id));
		}
		[[nodiscard]] bool has_modal() const;
		// Offers a left press to every window it missed so a focused text box can release.
		void release_focus_outside(const event& incoming, screen_context& ctx);
		// HB-0612: `id` is the window Escape would reach first - the front-most dismissable one, with no modal up
		[[nodiscard]] bool is_front_dismissable(dialog_id id) const;
		// The window a click at a LOGICAL screen point reaches first: the front-most window under it, any modal when
		// one is open (a modal swallows every click), or nullptr when no window takes it.
		[[nodiscard]] const dialog* front_dialog_at(const screen_context& ctx, int x, int y) const;
		// True when some window owns the mouse wherever the cursor is (mid-drag or popup open); the HUD bar asks
		// before pre-empting a press, so dragging a window across it is never interrupted.
		[[nodiscard]] bool any_capturing() const;
		// The lowest logical y a window's title band may rest at (the action bar's top): the bar hit-tests first,
		// so a grip parked under it could never be grabbed again. update() lifts windows back above it.
		void set_drag_floor(int logical_y) { m_drag_floor = logical_y; }
		// called whenever a modal opens, after the windows beneath let go (HB-0618)
		void set_on_modal_opened(std::function<void()> callback) { m_on_modal_opened = std::move(callback); }
		[[nodiscard]] bool any_open() const { return !m_dialogs.empty(); }
		// True when an open window covers the play field (the big map): the screen suppresses world clicks while
		// it is up, and render_under_hud dims the world behind it.
		[[nodiscard]] bool blocks_world_input() const;
		[[nodiscard]] bool dims_world() const; // a world-blocking window that dims asks for the veil

		// Item drag/drop broker (owned). A source reaches it through dialog::begin_item_drag; the in-game screen
		// reaches it here to wire the world-drop seam.
		[[nodiscard]] drag_broker& broker() { return m_broker; }
		// Deliver a dropped payload to the front-most opted-in drop target under the cursor (read from ctx),
		// mapping the cursor into that window's space. Returns accepted (consumed), referenced (the item stays put, as
		// the alchemy cauldron takes it) or rejected (nothing took it). Used by the broker.
		drag_broker::drop_result deliver_drop(const drag_payload& payload, screen_context& ctx);

		// Whether the cursor sits over ANY open window, so the world-drop seam never mistakes a drag released
		// over a window (e.g. a refused same-bag move) for a drop onto the world behind it.
		[[nodiscard]] bool point_over_any_open_window(screen_context& ctx) const;

		// Single entry point. Returns true when a dialog consumed the event. When a modal is up it consumes
		// everything (the caller should not also act on it).
		bool handle_event(const event& incoming, screen_context& ctx);
		void update(double step_seconds, screen_context& ctx);

		// True while an open window is too tall for the space above the action bar at the live UI scale. The
		// normal windows then draw OVER the bar and take its presses where one covers it, so every UI scale
		// stays usable (HB-0286).
		[[nodiscard]] bool windows_cover_bar(const screen_context& ctx) const;
		// The cursor is over an open window while windows_cover_bar holds: the bar must not pre-empt the press.
		[[nodiscard]] bool covers_bar_at_cursor(screen_context& ctx) const;
		// HB-0627: a layer above the windows took the pointer: every window drops its hover (and so its tooltip)
		void clear_all_hovers();

		// normal-tier dialogs; draws none of them while windows_cover_bar holds (render_over_bar does)
		void render_under_hud(renderer& target, screen_context& ctx);
		// the normal-tier dialogs again, after the action bar, only while windows_cover_bar holds
		void render_over_bar(renderer& target, screen_context& ctx);
		void render_over_hud(renderer& target, screen_context& ctx);   // modal veil + modal-tier dialogs
		// cursor-anchored item tooltips, drawn LAST (after the HUD) so they sit above the action bar
		void render_tooltip_overlay(renderer& target, screen_context& ctx);

#ifdef DEF_CLAUDE_TESTING
		// Every open window's controls, front to back in click hit-test order (modal tier first, then normal in
		// z-order), so the list reads as "what a click would reach first". A control another window covers carries
		// that window in covered_by.
		[[nodiscard]] std::vector<agent_widget> agent_widgets(screen_context& ctx);
		// The owner of the window a click at a LOGICAL screen point reaches first: the front-most window under it,
		// any modal when one is open (a modal swallows every click), or empty when no window takes it.
		[[nodiscard]] std::string agent_front_owner_at(const screen_context& ctx, int x, int y) const;
		// The open window whose cover swallows world clicks (the big map), or nullptr.
		[[nodiscard]] const dialog* agent_world_blocker() const;

		// One open window as get_state lists it: the registry name, whether it is modal, and its LOGICAL screen rect.
		struct agent_window
		{
			std::string name;
			bool modal = false;
			rect bounds{};
		};
		// Every open window, back to front (the last entry is the front-most).
		[[nodiscard]] std::vector<agent_window> agent_open_windows(const screen_context& ctx) const;
		// Closes the open window named `name` ("all" = every one) that can close, never the settings-driven minimap;
		// returns the names it closed (HB-0718).
		[[nodiscard]] std::vector<std::string> agent_close_windows(std::string_view name);
#endif

	private:
		static constexpr int min_restored_visible = 48;          // keep at least this much of a restored window on-screen
		static constexpr color modal_veil = ui_colors::modal_veil; // the modal dim, matching the overlay veil
		static constexpr color world_block_veil = ui_colors::world_block_veil; // dims the world behind a full-screen window (the big map)
		// the sentinel m_drag_floor keeps until set_drag_floor installs one (the menus never do)
		static constexpr int no_drag_floor = std::numeric_limits<int>::max();

		// last on-screen position per dialog_id, captured on close and restored on the next open (the registry
		// mints a fresh instance each open)
		struct saved_placement
		{
			int x = 0;
			int y = 0;
			int width = 0;  // the panel size, kept for resizable windows only (0 = never resized)
			int height = 0;
			bool valid = false;
		};

		void install(std::unique_ptr<dialog> window); // the only mint path: wires the broker + brings to front
		void prime(dialog& window, screen_context& ctx); // run on_open + restore the saved position, once
		// Records where a closing window sat, so it reopens there - only once it has been placed; a window closed
		// before its first draw never ran on_open, and its unplaced (0,0) would pin the next open to the corner.
		void remember_placement(const dialog& window);
		// Tells the placement sink where `window` stands now (a drag or resize ended, it opened, or it closed).
		void report_placement(const dialog& window, bool open) const;
		// Closes `id`; `announce` false is the quiet close of a re-open, whose new instance reports itself.
		void retire(dialog_id id, bool announce);
		// Where this window was last left this session (or was seeded).
		[[nodiscard]] saved_placement recall_placement(const dialog& window) const;
		void raise(std::size_t index);
		void reap();
		[[nodiscard]] dialog* topmost_capturing();
		// Lift one settled window until its title band clears m_drag_floor (see set_drag_floor). No-op while
		// the window is being dragged, so the snap lands on release rather than fighting the cursor.
		void keep_grip_reachable(dialog& window, screen_context& ctx) const;
		// HB-0626: a window with a min_fit_height fits the view above the floor at the live UI scale - its panel is cut
		// toward that minimum (grown back once there is room), and a resizable or cut window is slid wholly into view.
		void fit_frame_to_view(dialog& window, screen_context& ctx) const;
		// The fallback for a window that cannot fit (a fixed layout, or already at its minimum): drawn above 1.0 UI
		// scale, its title art never sits above the screen, and its foot runs low instead. true = it moved the window.
		bool keep_title_on_screen(dialog& window, screen_context& ctx) const;
		// Every frame, not only on a mouse move: a window behind the one under the cursor drops its hover (a window
		// opened or moved over a hovered card covers it without a move).
		void clear_covered_hovers(screen_context& ctx);
		static constexpr float pivot_halves = 2.0f; // a window scales about its panel centre: a cut moves the bottom by half of it...
		static constexpr float unit_scale = 1.0f;   // ...plus the scaled half

		// handle_event's per-event-type routing, after the capturing window has had its turn
		bool route_wheel(const event& incoming, screen_context& ctx, bool modal);
		bool route_move(const event& incoming, screen_context& ctx, bool modal);
		bool route_escape(const event& incoming, screen_context& ctx, bool modal);
		bool route_to_top(const event& incoming, screen_context& ctx, bool modal); // keys + typed text
		bool route_button(const event& incoming, screen_context& ctx, bool modal);
		// a release goes to every window, so a control armed in one never stays armed (HB-0618)
		bool route_release_to_all(const event& incoming, screen_context& ctx, bool modal);
		// a modal is opening: every window beneath lets go of its press, and a live item drag snaps home
		void cancel_presses_beneath();
		// whether a press lands on some open window's frame (panel, title band, tab band, ornament)
		[[nodiscard]] bool press_on_any_frame(const event& press, const screen_context& ctx) const;
		// the owner's layers outside the manager (the chat block, the NPC bar) let go of theirs here
		std::function<void()> m_on_modal_opened;

		// One window drawn inside the renderer's scale scope: the window about its panel centre (at every scale,
		// since the scope also snaps sliced chrome to whole window pixels), its cursor overlay inside a
		// tooltip_style::scope (the UI scale about the cursor, whatever the window's own scale).
		static void render_window_scaled(renderer& target, screen_context& ctx, dialog& window);
		static void render_overlay_scaled(renderer& target, screen_context& ctx, dialog& window);

		std::unordered_map<dialog_id, dialog_factory> m_factories;
		std::vector<std::unique_ptr<dialog>> m_dialogs; // z-order: front of the screen = back of the vector
		drag_broker m_broker;                           // constructed with *this in the ctor
		// the live context, refreshed at the top of every pass so install() can run on_open without threading ctx
		screen_context* m_ctx = nullptr;
		int m_drag_floor = no_drag_floor;
		std::unordered_map<dialog_id, saved_placement> m_last_placement;
		placement_sink m_placement_sink;
	};

} // namespace hb::client
