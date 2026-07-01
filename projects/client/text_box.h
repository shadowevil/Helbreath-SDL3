#pragma once

#include "events.h"
#include "font.h"
#include "renderer.h"

#include <cstddef>
#include <string>
#include <vector>

namespace hb::client
{

// A standard single-line text box: insert, backspace/delete, caret movement,
// selection (shift+arrows / mouse drag / ctrl+a), copy/cut/paste, optional masking
// for passwords. Rendering clips to the box (scissor) and scrolls horizontally to
// keep the caret visible. Activation is managed by text_box_group - at most ONE
// box is active on a screen.
class text_box
{
public:
	text_box(rect bounds, font& text_font, bool masked = false, std::size_t max_length = 64);

	void handle_event(const event& incoming); // active-box input (group routes)
	void update(double step_seconds);         // caret blink
	void render(renderer& target);

	[[nodiscard]] bool contains(int x, int y) const;

	void set_active(bool active);

	// restricts typed input to letters and digits (character names; the server
	// enforces the same rule - this keeps invalid input from ever being sent)
	void set_alphanumeric_only(bool restricted)
	{
		m_alphanumeric_only = restricted;
	}

	// restricts typed input to digits 0-9 (numeric fields like a drop quantity)
	void set_digits_only(bool restricted)
	{
		m_digits_only = restricted;
	}

	[[nodiscard]] bool is_active() const
	{
		return m_active;
	}

	[[nodiscard]] const std::string& get_value() const
	{
		return m_value;
	}

	void set_value(std::string value);
	void clear();

	// Re-place the box (a dialog computes its field rect only once it knows its centred panel position, and
	// re-lays it out each frame). Resets the horizontal scroll so the (short) value stays visible.
	void set_bounds(const rect& bounds)
	{
		m_bounds = bounds;
		m_scroll = 0;
	}

	// places the caret from a mouse click and starts a drag selection
	void begin_mouse_selection(int x);

private:
	[[nodiscard]] std::string display_string() const;
	[[nodiscard]] int caret_pixel(std::size_t index) const;
	[[nodiscard]] std::size_t index_from_pixel(int local_x) const;
	[[nodiscard]] bool has_selection() const;
	void selection_range(std::size_t& first, std::size_t& last) const;
	void erase_selection();
	void insert_text(std::string_view text);
	void move_caret(std::size_t index, bool keep_selection);
	void ensure_caret_visible();
	void reset_blink();

	rect m_bounds;
	font& m_font;
	bool m_masked;
	bool m_alphanumeric_only = false;
	bool m_digits_only = false;
	std::size_t m_max_length;

	std::string m_value;
	std::size_t m_caret = 0;
	std::size_t m_anchor = 0;
	int m_scroll = 0;
	bool m_active = false;
	bool m_dragging = false;
	double m_blink_elapsed = 0.0;
	bool m_caret_visible = true;
};

// Owns the single-active-box rule for one screen: routes events, click-to-focus,
// tab / shift+tab cycling. Boxes themselves are owned by the screen.
class text_box_group
{
public:
	void add(text_box& box);

	// returns true when the event was consumed by a box (or focus handling)
	bool handle_event(const event& incoming);
	void update(double step_seconds);
	void render(renderer& target);

	void activate(std::size_t index);
	[[nodiscard]] text_box* get_active();

private:
	void deactivate_all();

	std::vector<text_box*> m_boxes;
	int m_active_index = -1;
};

} // namespace hb::client
