#pragma once

#include "events.h"
#include "renderer.h"
#include "ui_controls.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace hb::client
{

class font;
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
	dialog(std::string id, std::string title, dialog_tier tier);
	virtual ~dialog() = default;

	dialog(const dialog&) = delete;
	dialog& operator=(const dialog&) = delete;

	void render(renderer& target, screen_context& ctx);
	// Drawn by the manager AFTER the window's scaled content, in raw UI-logical space (NO scale-about-pivot) -
	// for cursor-anchored overlays like an item tooltip following the mouse, which must not scale about the
	// panel centre. Default no-op; the Character window draws its equip-slot tooltip here.
	virtual void render_unscaled_overlay(renderer& /*target*/, screen_context& /*ctx*/) {}
	// Returns true when the dialog consumed the event. The manager raises the dialog on a consumed press.
	bool handle_event(const event& incoming, screen_context& ctx);
	virtual void update(double step_seconds);

	// Child dialogs queued via spawn(), handed to the manager so a dialog can open another (e.g. the
	// Settings Apply opening a confirm-revert modal). The manager drains this each frame.
	[[nodiscard]] std::vector<std::unique_ptr<dialog>> take_pending_children();

	void set_size(int width, int height);
	void set_position(int x, int y);
	void center_in(int view_width, int view_height);
	void select_tab(int index); // open straight to a given page (e.g. Settings -> Graphics)

	[[nodiscard]] const rect& panel() const { return m_panel; }
	[[nodiscard]] dialog_tier tier() const { return m_tier; }
	[[nodiscard]] const std::string& id() const { return m_id; }
	[[nodiscard]] bool wants_close() const { return m_wants_close; }
	[[nodiscard]] bool is_capturing() const; // mid-drag or with an open popup - gets mouse events first
	[[nodiscard]] bool hit(int x, int y) const;

protected:
	// Close policy: the close button is drawn + acts only while this returns true. Closable -> always;
	// notification -> never (dismissed another way); conditional -> a caller-owned predicate.
	[[nodiscard]] virtual bool can_close() const { return true; }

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
	virtual void render_page(renderer& target, int page, const rect& area, screen_context& ctx) = 0;
	virtual bool handle_page_event(const event& incoming, int page, screen_context& ctx) = 0;
	// Unclipped overlay drawn after the page (dropdown popups that escape the scroll viewport).
	virtual void render_page_overlay(renderer& target, int page, screen_context& ctx);
	[[nodiscard]] virtual bool page_has_open_popup(int /*page*/) const { return false; }

	// A fixed, NON-scrolling footer band at the bottom of the content (above the tabs) for controls that
	// must stay reachable while the settings scroll - e.g. the Settings Apply button. 0 = no footer.
	[[nodiscard]] virtual int page_footer_height(int /*page*/) const { return 0; }
	virtual void render_page_footer(renderer& /*target*/, int /*page*/, const rect& /*footer*/,
	                                screen_context& /*ctx*/) {}
	virtual bool handle_page_footer_event(const event& /*incoming*/, int /*page*/, const rect& /*footer*/,
	                                      screen_context& /*ctx*/) { return false; }

	[[nodiscard]] int active_page() const;
	void request_close() { m_wants_close = true; }
	void spawn(std::unique_ptr<dialog> child); // queue a child dialog for the manager to open

	std::string m_id;
	std::string m_title;
	dialog_tier m_tier;
	rect m_panel{};
	bool m_wants_close = false;

private:
	void ensure_pages();
	// Chrome geometry derived from the content-box slice sizes (so it tracks the baked chrome scale). Fills
	// the full content rect + the bottom-tab anchor, and updates the title/tab hit bands.
	void compute_layout(screen_context& ctx, rect& content_area, int& tabs_top);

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
	notification_dialog(std::string id, std::string title);

protected:
	[[nodiscard]] bool can_close() const override { return false; }
};

// Closes only when its predicate allows (e.g. "all required fields filled"). The dialog owns the
// condition via a std::function so the close gate lives with the dialog.
class conditional_close_dialog : public dialog
{
public:
	conditional_close_dialog(std::string id, std::string title, dialog_tier tier,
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
	confirm_dialog(std::string id, std::string title, std::string message, double revert_seconds,
	               std::function<void()> on_keep, std::function<void()> on_revert);

	void update(double step_seconds) override;

protected:
	[[nodiscard]] int page_content_height(int page) const override;
	void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
	void render_page(renderer& target, int page, const rect& area, screen_context& ctx) override;
	bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;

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
	void open(std::unique_ptr<dialog> window);
	void close_by_id(const std::string& id);
	[[nodiscard]] dialog* find(const std::string& id);
	[[nodiscard]] bool has_modal() const;
	[[nodiscard]] bool any_open() const { return !m_dialogs.empty(); }

	// Single entry point. Returns true when a dialog consumed the event. When a modal is up it consumes
	// everything (the caller should not also act on it).
	bool handle_event(const event& incoming, screen_context& ctx);
	void update(double step_seconds);

	void render_under_hud(renderer& target, screen_context& ctx); // normal-tier dialogs
	void render_over_hud(renderer& target, screen_context& ctx);   // modal veil + modal-tier dialogs

private:
	void raise(std::size_t index);
	void reap();
	[[nodiscard]] dialog* topmost_capturing();

	std::vector<std::unique_ptr<dialog>> m_dialogs; // z-order: front of the screen = back of the vector
};

} // namespace hb::client
