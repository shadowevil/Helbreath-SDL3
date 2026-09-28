#pragma once

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING (agent_widgets below)
#include "dialog_id.h"  // the closed enum of dialog identities (registry keys)
#include "drag_broker.h" // drag_payload + drag_broker (owned by the manager; sources forward through it)
#include "events.h"
#include "renderer.h"
#include "ui_controls.h"

#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	class font;
	class item_drop_target;
	class sprite;
	struct screen_context;

	// Layer tiers: normal dialogs sit below the HUD action bar, modal ones above everything (they dim +
	// block). The HUD action bar is the implicit `hud` tier between them, rendered by the in-game screen
	// between the manager's two render passes.
	enum class dialog_tier : std::uint8_t
	{
		normal,
		modal,
	};

	// Base movable window. Owns the chrome - a content-box panel with a header-2 title plate, a togglable
	// close button, optional bottom tabs (each page independently scrolled) - and dispatches the page body
	// to the derived class. The derived class lays out + draws + hit-tests its own content; the base handles
	// dragging, the close button, tab switching, and scrolling. Position is in 640x480 logical coordinates.
	class dialog
	{
	public:
		dialog(dialog_id id, std::string title, dialog_tier tier);
		virtual ~dialog() = default;

		dialog(const dialog&) = delete;
		dialog& operator=(const dialog&) = delete;

		void render(renderer& target, screen_context& ctx);
		// Drawn by the manager AFTER the window's content and after the HUD, for cursor-anchored overlays like a
		// tooltip following the mouse. The manager wraps this in the window's UI scale about the CURSOR (not the
		// panel centre), so an overlay draws at the same size as the window it belongs to while staying pinned to
		// the mouse. Lay out in plain logical units and read renderer::active_ui_scale() for anything that has to
		// match that density (font atlases, clamping to the view). Default no-op.
		virtual void render_cursor_overlay(renderer& /*target*/, screen_context& /*ctx*/) {}
		// Drop any live item/slot hover state. The manager calls this on a window the cursor does NOT own because a
		// window in front of it covers the cursor, so an occluded window never lights up a hover (or shows a tooltip)
		// through the window on top. Default no-op; windows with item hover (inventory, Character sheet) override it.
		virtual void clear_hover() {}
		// Returns true when the dialog consumed the event. The manager raises the dialog on a consumed press.
		bool handle_event(const event& incoming, screen_context& ctx);
		virtual void update(double step_seconds);
		// Called by the manager the moment the dialog is installed, BEFORE its first render - so a dialog can
		// size + position itself up front (no top-left flash before the first layout). Default no-op; windows
		// that need the live UI width (the minimap, inventory, the big map) place themselves here.
		virtual void on_open(screen_context& /*ctx*/) {}

		// Child dialogs queued via spawn(), handed to the manager so a dialog can open another (e.g. the
		// Settings Apply opening a confirm-revert modal). The manager drains this each frame.
		[[nodiscard]] std::vector<std::unique_ptr<dialog>> take_pending_children();

		void set_size(int width, int height);
		// Size the PANEL so its CONTENT AREA is (content_w x content_h): inverts the content-box chrome overhead
		// (borders + header/padding gaps from compute_layout) so a dialog fits itself to its content instead of
		// guessing a panel size. Needs ctx for the baked chrome slice sizes.
		void set_content_size(int content_w, int content_h, screen_context& ctx);
		void set_position(int x, int y);
		void center_in(int view_width, int view_height);
		void select_tab(int index); // open straight to a given page (e.g. Settings -> Graphics)

		[[nodiscard]] const rect& panel() const { return m_panel; }
		// The draggable header band, in the window's own UNSCALED space (it hangs above the panel). Public
		// because the manager has to keep it reachable - see dialog_manager::set_drag_floor.
		[[nodiscard]] const rect& title_band() const { return m_title_band; }
		[[nodiscard]] dialog_tier tier() const { return m_tier; }
		[[nodiscard]] dialog_id id() const { return m_id; }
		[[nodiscard]] bool wants_close() const { return m_wants_close; }
		[[nodiscard]] bool is_capturing() const; // mid-drag or with an open popup - gets mouse events first
		[[nodiscard]] bool hit(int x, int y) const;
		// Whether a right-click on the window's whitespace or the Escape key may close it. Default yes; a
		// persistent HUD widget (the minimap) or a forced-choice modal (the confirm) overrides to no, so Escape
		// skips it (and still leaves the world once only such windows remain).
		[[nodiscard]] virtual bool dismissable() const { return true; }
		// Whether this window covers the play field so the world behind it should be dimmed and NOT receive
		// clicks (the action bar still works). Default no; the near-full-screen big map overrides to yes.
		[[nodiscard]] virtual bool blocks_world_input() const { return false; }
		// Whether this window is scaled by the user's small-dialog UI scale. Default yes; a full-screen window
		// (the big map) overrides to no so it renders at its baked size regardless of the UI scale.
		[[nodiscard]] virtual bool scales_with_ui_scale() const { return true; }

		// Item drag/drop capability. A dialog that can RECEIVE drops overrides as_drop_target() to return itself
		// (and inherits item_drop_target); the broker discovers targets through this (no dynamic_cast / RTTI).
		// Default: not a drop target.
		[[nodiscard]] virtual item_drop_target* as_drop_target() { return nullptr; }
		// Called by the broker when a live drag THIS dialog started is hard-cancelled (a modal stole focus, or
		// this dialog closed mid-drag). The source clears its own drag bookkeeping. Default no-op.
		virtual void cancel_drag() {}

#ifdef DEF_CLAUDE_TESTING
		// Agent-bridge WIDGET DISCOVERY (agent_widget.h): this window's interactive controls in the LOGICAL
		// screen space a click takes. NOT virtual on purpose - it collects the base chrome (the title bar
		// grip, the bottom tabs, the close button), asks the derived window for its page controls in the
		// window's own UNSCALED local space, and then maps every rect FORWARD through the same
		// scale-about-panel-centre transform dialog_local_point inverts. Leaving that mapping to each
		// derived window would mean a report that is right at UI scale 1.0 and quietly wrong at every other,
		// which is the worst failure shape available here - so no override can forget it.
		[[nodiscard]] std::vector<agent_widget> agent_widgets(screen_context& ctx);
#endif

	protected:
		// Close policy: the close button ACTS only while this returns true. Closable -> always;
		// notification -> never (dismissed another way); conditional -> a caller-owned predicate.
		[[nodiscard]] virtual bool can_close() const { return true; }

		// Whether the close-button chrome is drawn at all. Default: yes (a non-closable window still shows a
		// disabled X socket). A window that must not be closed AND wants no dead socket (the "You have died"
		// prompt) overrides this to false so the header carries no close button at all.
		[[nodiscard]] virtual bool shows_close_button() const { return true; }

		// Which content-box header straddles the top: 2 = the standard bar + title plate (Settings et al.);
		// 1 = the ornate banner (no title plate - a window that titles itself in its own content overrides
		// this). The header sits ABOVE the panel either way, so it never changes where the content seats.
		[[nodiscard]] virtual int header_kind() const { return 2; }

		// Empty -> a single untabbed page. Otherwise one bottom tab per label, each its own scroll page.
		[[nodiscard]] virtual std::vector<std::string> tab_labels() const { return {}; }

		// The total content height of `page` (drives the scrollbar range).
		[[nodiscard]] virtual int page_content_height(int page) const = 0;
		// Position the page's controls. `area` is the visible content rect, `top_y` is where the page content
		// starts (already scrolled). Render and event passes both call this first so hit rects match the art.
		virtual void layout_page(int page, const rect& area, int top_y, screen_context& ctx) = 0;
		// The two explicit drawing phases EVERY dialog has. render_background draws the window's panel: the base
		// default draws the content-box chrome (border + fill + header + title) so existing windows are unchanged,
		// and a window with its own art (the inventory chest) overrides it. render_contents draws the body inside
		// `area` (the visible content rect) - this is the former render_page.
		virtual void render_background(renderer& target, screen_context& ctx);
		virtual void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) = 0;
		virtual bool handle_page_event(const event& incoming, int page, screen_context& ctx) = 0;
		// Unclipped overlay drawn after the contents (dropdown popups that escape the scroll viewport).
		virtual void render_page_overlay(renderer& target, int page, screen_context& ctx);
		[[nodiscard]] virtual bool page_has_open_popup(int /*page*/) const { return false; }
		// Whether the page is mid-interaction (e.g. an item drag) and must keep the event stream even when the
		// cursor leaves the panel - ORed into is_capturing() so the manager routes move/release here first.
		[[nodiscard]] virtual bool page_is_capturing() const { return false; }
		// Whether the base draws the content-box close button (deferred, after the contents, so the scrollbar
		// passes behind it). A window that draws its OWN background and has no X overrides this to false.
		[[nodiscard]] virtual bool draws_content_box_chrome() const { return true; }
		// Called after a window-drag (moving the panel) releases. Default no-op; the minimap overrides it to
		// snap to the nearest corner. m_panel already holds the dropped position.
		virtual void on_window_drag_end() {}

#ifdef DEF_CLAUDE_TESTING
		// The active page's fixed FOOTER band in this window's local space - the same rect render_page_footer
		// and handle_page_footer_event are handed. A footer control is laid out from that band rather than
		// cached in a member, so a window reporting one has to recompute it; this is that computation, kept
		// beside the one render runs so the two cannot drift.
		[[nodiscard]] rect agent_footer_rect(screen_context& ctx);

		// The active page's fixed HEADER band, the same rect render_page_header and
		// handle_page_header_event are handed. Same reasoning as the footer: a window whose header holds
		// live controls (the shop's search field + filter dropdowns) has to recompute the band to report
		// them, and this is that computation kept beside render's.
		[[nodiscard]] rect agent_header_rect(screen_context& ctx);

		// The derived window's own controls, appended in this window's UNSCALED LOCAL space - the same rects
		// layout_page produced and handle_page_event tests against. agent_widgets() stamps the owner and maps
		// them to screen space, so an override here never touches the UI scale. Ids are bare
		// ("revive", "confirm"): agent_widgets prefixes them with the window's dialog_id name, so a window
		// cannot disagree with itself about what it is called. Default: none.
		virtual void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
		{
			static_cast<void>(out);
			static_cast<void>(ctx);
		}
#endif

		// A fixed, NON-scrolling header band at the TOP of the content (below the title, above the scroll area) -
		// a toolbar that stays put while the list scrolls (e.g. a search field + filter dropdowns). 0 = none. Like
		// the footer it is opaque to clicks; unlike it the base ALSO routes keyboard here (for a text field) and,
		// while page_has_open_popup() is set, routes popup events here first (for a header dropdown's dropped list).
		[[nodiscard]] virtual int page_header_height(int /*page*/) const { return 0; }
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

		// The CONTENT width this window's TITLE needs: the width of the stretched header-2 title plate
		// (content_box.h) with set_content_size's chrome overhead taken back off, so it can be compared with the
		// content widths a window measures its body from. A window that fits itself to its content treats this as
		// one more claimant on the width - a long title then WIDENS THE PANEL instead of being squeezed onto a
		// plate that cannot hold it. 0 when the window draws no header-2 title.
		[[nodiscard]] int title_content_width(screen_context& ctx) const;

		[[nodiscard]] int active_page() const;
		void request_close() { m_wants_close = true; }
		void spawn(std::unique_ptr<dialog> child); // queue a child dialog for the manager to open

		// Begin an item drag FROM this dialog: forwards to the manager's broker, which then owns the floating icon
		// and the drop resolution. grab offset = the cursor's native-pixel offset within the icon at the grab. The
		// source keeps its OWN local drag bookkeeping (live icon position, snap-back origin).
		void begin_item_drag(const drag_payload& payload, int grab_offset_x, int grab_offset_y);
		// Resolve the drop at the current cursor (read from ctx). Returns accepted (a target/world took it) or
		// rejected (snap back / leave put). Inert if no broker / no active drag.
		[[nodiscard]] drag_broker::drop_result end_item_drag(screen_context& ctx);
		// Abort a live drag WITHOUT delivering it (e.g. the source is closing): clears the broker and resets the
		// source via cancel_drag(). Use this, not end_item_drag, when closing a window mid-drag.
		void cancel_item_drag();
		[[nodiscard]] bool item_drag_active() const; // the broker has a live drag (any source)
		// Whether the cursor (ctx.mouse_x/y, raw UI space) currently sits over this window's panel, mapped through
		// the UI scale. The broker does not notify a drop target while an item merely HOVERS over it, so a target
		// uses this to light up (e.g. a "drop to sell" cue) during a live drag.
		[[nodiscard]] bool cursor_over_panel(screen_context& ctx) const;
		// The cursor in this window's OWN coordinate space - ctx.mouse_x/y mapped back through the UI scale,
		// the same transform handle_event applies to incoming events. Render-time hit tests (a hover hint, a
		// lit-up row) need this: their rects are the unscaled ones layout produced, but ctx's mouse is raw.
		void cursor_local_point(screen_context& ctx, int& local_x, int& local_y) const;

		dialog_id m_id;
		std::string m_title;
		dialog_tier m_tier;
		rect m_panel{};
		bool m_wants_close = false;

	private:
		void ensure_pages();
		// Chrome geometry derived from the content-box slice sizes (so it tracks the baked chrome scale). Fills
		// the full content rect + the bottom-tab anchor, and updates the title/tab hit bands.
		void compute_layout(screen_context& ctx, rect& content_area, int& tabs_top);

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
		// Runs the page's layout pass: chrome geometry, the header/scroll/footer split, the scroll view's
		// viewport and content height, then layout_page. render() and handle_event() BOTH need the result and
		// both must see the same rects, so this is one function rather than the same fourteen lines twice.
		page_bands layout_active_page(screen_context& ctx);

		tab_strip m_tabs;
		std::vector<scroll_view> m_page_scroll; // one per page: independent scroll positions
		bool m_pages_built = false;
		bool m_dragging = false;
		int m_drag_dx = 0;
		int m_drag_dy = 0;
		int m_close_state = 0;  // 0 normal, 1 hover, 2 pressed
		rect m_title_band{};    // draggable header band (the title plate hangs above the panel)
		rect m_tab_band{};      // the bottom tabs' hit band (they hang below the panel like ornaments)
		std::vector<std::unique_ptr<dialog>> m_pending_children;

		drag_broker* m_broker = nullptr; // non-owning; the manager wires it in when this dialog is installed
		bool m_opened = false;           // the manager has run on_open() (+ position restore) once - see prime()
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

	// A blocking modal confirmation: a message, Keep / Revert buttons, and a countdown that auto-fires the
	// revert. Gates a risky display change - the change is applied first, then this asks the user to keep
	// it, reverting automatically if they do nothing. on_keep / on_revert capture whatever they need (they
	// take no arguments; the spawning dialog captures the live screen_context by reference).
	class confirm_dialog : public notification_dialog
	{
	public:
		confirm_dialog(dialog_id id, std::string title, std::string message, double revert_seconds,
		               std::function<void()> on_keep, std::function<void()> on_revert);

		void update(double step_seconds) override;

	protected:
		[[nodiscard]] bool shows_close_button() const override { return false; } // Keep / Revert are the only way out
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		std::string m_message;
		double m_remaining;
		std::function<void()> m_on_keep;
		std::function<void()> m_on_revert;
		rect m_keep_rect{};
		rect m_revert_rect{};
		bool m_keep_hover = false;
		bool m_revert_hover = false;
	};

	// Owns and renders the dialog stack: z-order, tier separation, click-to-raise, drag capture, and
	// hover-based wheel routing. Modal dialogs dim the screen and swallow all input. The HUD action bar
	// lives between the two render passes (render_under_hud / render_over_hud) and the matching event
	// phases, so it stays above normal dialogs but below modal ones.
	class dialog_manager
	{
	public:
		using dialog_factory = std::function<std::unique_ptr<dialog>()>;

		dialog_manager(); // constructs the owned broker with *this

		// Registry: a dialog_id -> factory map is the single explicit gate. Only a registered id can be opened, so
		// the set of available windows is fixed by what the owner registers up front. Re-registering replaces
		// (debug log). Re-opening an open id mints a fresh instance at the front (today's semantics).
		void register_dialog(dialog_id id, dialog_factory factory);
		[[nodiscard]] bool is_registered(dialog_id id) const;
		void open(dialog_id id);   // unregistered id => log::warning + no-op (recoverable, never throws)
		void toggle(dialog_id id); // open if closed, else close
		void close(dialog_id id) { close_by_id(id); }
		[[nodiscard]] bool is_open(dialog_id id) { return find(id) != nullptr; }

		void close_by_id(dialog_id id);
		[[nodiscard]] dialog* find(dialog_id id);
		// Typed find: the registry maps an id to exactly one concrete type, so this downcast is safe by
		// construction. The per-frame "feed the open dialog" sites use it instead of find() + static_cast.
		template <class T>
		[[nodiscard]] T* find_as(dialog_id id)
		{
			return static_cast<T*>(find(id));
		}
		[[nodiscard]] bool has_modal() const;
		// True when SOME open window currently owns the mouse wherever the cursor is - mid-drag, or with a
		// popup open (dialog::is_capturing). The in-game screen asks before letting the HUD action bar
		// pre-empt a press, so dragging a window across the bar is never interrupted by the bar underneath it.
		[[nodiscard]] bool any_capturing() const;
		// The lowest logical y a window's TITLE BAND may come to rest at. The in-game screen sets it to the top
		// of the action bar, and it exists because of the hit-test order: the bar is offered a press BEFORE the
		// windows (it draws above them), so a window parked with its grip under the bar would have no grabbable
		// chrome left at all - the user could drag it there and never drag it back. update() lifts any settled
		// window back above the floor, which also repairs a placement restored from an older session.
		// Default: no floor.
		void set_drag_floor(int logical_y) { m_drag_floor = logical_y; }
		[[nodiscard]] bool any_open() const { return !m_dialogs.empty(); }
		// True when an open window covers the play field (the big map): the screen suppresses world clicks while
		// it is up, and render_under_hud dims the world behind it.
		[[nodiscard]] bool blocks_world_input() const;

		// Item drag/drop broker (owned). A source reaches it through dialog::begin_item_drag; the in-game screen
		// reaches it here to wire the world-drop seam.
		[[nodiscard]] drag_broker& broker() { return m_broker; }
		// Deliver a dropped payload to the front-most opted-in drop target under the cursor (read from ctx),
		// mapping the cursor into that window's space. Returns true if a target consumed it. Used by the broker.
		bool deliver_drop(const drag_payload& payload, screen_context& ctx);

		// Whether the cursor (read from ctx, raw UI space) sits over ANY open window's panel. The world-drop
		// seam consults this so a drag RELEASED over a window (e.g. a same-bag reposition the inventory refuses,
		// which comes back "rejected") is not mistaken for a drop onto the world behind it.
		[[nodiscard]] bool point_over_any_open_window(screen_context& ctx) const;

		// Single entry point. Returns true when a dialog consumed the event. When a modal is up it consumes
		// everything (the caller should not also act on it).
		bool handle_event(const event& incoming, screen_context& ctx);
		void update(double step_seconds, screen_context& ctx);

		void render_under_hud(renderer& target, screen_context& ctx); // normal-tier dialogs
		// The floating dragged icon, drawn at the live UI scale about the cursor, AFTER the under-hud stack and
		// BELOW the HUD (where the inventory's floating icon used to sit). The screen calls this between the passes.
		void render_drag_overlay(renderer& target, screen_context& ctx);
		void render_over_hud(renderer& target, screen_context& ctx);   // modal veil + modal-tier dialogs
		// cursor-anchored item tooltips, drawn LAST (after the HUD) so they sit above the action bar
		void render_tooltip_overlay(renderer& target, screen_context& ctx);

#ifdef DEF_CLAUDE_TESTING
		// Agent-bridge widget discovery: every open window's controls, FRONT TO BACK in the order a click is
		// hit-tested - modal-tier windows first, then normal-tier ones in z-order. So the reported list reads
		// as "what a click would reach first" and a caller never has to reason about z-order separately.
		[[nodiscard]] std::vector<agent_widget> agent_widgets(screen_context& ctx);
#endif

	private:
		void install(std::unique_ptr<dialog> window); // the only mint path: wires the broker + brings to front
		void prime(dialog& window, screen_context& ctx); // run on_open + restore the saved position, once
		void raise(std::size_t index);
		void reap();
		[[nodiscard]] dialog* topmost_capturing();
		// Lift one settled window until its title band clears m_drag_floor (see set_drag_floor). No-op while
		// the window is being dragged, so the snap lands on release rather than fighting the cursor.
		void keep_grip_reachable(dialog& window, screen_context& ctx) const;

		std::unordered_map<dialog_id, dialog_factory> m_factories;
		std::vector<std::unique_ptr<dialog>> m_dialogs; // z-order: front of the screen = back of the vector
		drag_broker m_broker;                           // constructed with *this in the ctor
		// the live screen_context, refreshed at the top of every handle_event/update/render pass, so install()
		// can call a freshly-minted dialog's on_open() (needs the UI width) without threading ctx through open().
		screen_context* m_ctx = nullptr;
		// the floor set_drag_floor installs; the sentinel means "no floor", which is what a screen that never
		// sets one (the menus) keeps.
		static constexpr int no_drag_floor = std::numeric_limits<int>::max();
		int m_drag_floor = no_drag_floor;
		// last on-screen position per dialog_id, captured on close and restored on the next open, so a window
		// reopens where the user left it (the registry mints a fresh instance each open).
		struct saved_placement
		{
			int x = 0;
			int y = 0;
			bool valid = false;
		};
		std::unordered_map<dialog_id, saved_placement> m_last_placement;
	};

} // namespace hb::client
