#pragma once

#include "content_box.h" // kit_max_border_px
#include "events.h"
#include "renderer.h"
#include "ui_colors.h"
#include "ui_press_state.h"

#include <string>
#include <string_view>

// The UI kit's small markers (HB-0560): the chip (a boxed word in a channel colour, static or a clickable on/off
// toggle), the unread count badge and the online / offline presence dot. Dialogs draw them through these and never
// hand-roll a copy; every shape is a kit radius and every colour comes from ui_colors.h.
namespace hb::client
{

	class font;

	// --- chips ------------------------------------------------------------------------------------------------
	// A BOXED word set in the small face: a 1px rounded outline in the channel's colour keeps it from reading as the
	// first word of a message.
	inline constexpr float chip_face_height = 9.0f; // the default chip's label face (the overlay's input chip); its own size, not the message face
	inline constexpr int chip_pad_x = 3;
	inline constexpr int chip_border = kit_border_px; // output px: a chip is a 1 px ring on all four sides
	inline constexpr int chip_height = 12;
	static_assert(chip_border <= kit_max_border_px, "a chip border obeys the kit's border rule");

	// A chip's measures. The default is the overlay's; a roomier surface passes scaled_chip_metrics(factor).
	struct chip_metrics
	{
		float face_height = chip_face_height; // the font size the word is set in (a real size, never a bitmap scale)
		int pad_x = chip_pad_x;
		int border = chip_border;
		int height = chip_height;
	};
	inline constexpr chip_metrics default_chip_metrics{};
	// The default metrics grown by `factor`: the face scales exactly, padding and height round to whole pixels, the
	// border stays 1 px.
	[[nodiscard]] chip_metrics scaled_chip_metrics(float factor);
	// Metrics for a chip of exactly `height` px: the face and the label padding follow the height, so a chip sized
	// to fill a band keeps the kit's proportions (a face a bit over half the box, padding ~40% of it).
	inline constexpr float chip_face_share = 0.62f;
	inline constexpr float chip_pad_share = 0.4f;
	[[nodiscard]] chip_metrics fitted_chip_metrics(int height);

	enum class chip_look
	{
		outline, // a channel label: the outline and word in the channel colour, no fill
		on,      // a lit toggle: the same plus a faint wash of the colour inside
		off      // an unlit toggle: stone outline and word
	};

	// the box width a chip needs for `word` in `face`
	[[nodiscard]] int measure_chip(font& face, std::string_view word, const chip_metrics& metrics = default_chip_metrics);

	// One chip in `box` (its width from measure_chip, its height chip_height); `hovered` lifts the ink toward the panel's.
	void draw_chip(renderer& target, font& face, const rect& box, std::string_view word, const color& ink,
	               chip_look look = chip_look::outline, bool hovered = false,
	               const chip_metrics& metrics = default_chip_metrics);

	// A clickable on/off chip: set the label and channel colour, measure it once, place it, then render and route
	// events. A left press anywhere on it flips it.
	class toggle_chip
	{
	public:
		// lets go of an armed press without flipping (a modal took the pointer)
		void cancel_press() { m_pointer.disarm(); }
		void set_label(std::string label);
		void set_ink(const color& ink) { m_ink = ink; }
		// the chip's measures; set before measure()
		void set_metrics(const chip_metrics& metrics)
		{
			m_metrics = metrics;
			m_width = 0;
		}
		void set_on(bool on) { m_on = on; }
		[[nodiscard]] bool on() const { return m_on; }
		[[nodiscard]] std::string_view label() const { return m_label; }

		// Measures the label in the face this chip draws with; call once the label and the face are known.
		void measure(font& face);
		// the box width (0 before measure)
		[[nodiscard]] int width() const { return m_width; }
		// Seats the chip with its top-left at (x, y).
		void set_origin(int x, int y) { m_box = rect{x, y, m_width, m_metrics.height}; }
		[[nodiscard]] const rect& bounds() const { return m_box; }

		void render(renderer& target, font& face) const;
		// Tracks the hover (never consumed) and flips on a left press; returns consumed, `changed` set when it flipped.
		bool handle_event(const event& incoming, bool& changed);

	private:
		std::string m_label;
		color m_ink = ui_colors::chat_say;
		chip_metrics m_metrics{};
		bool m_on = false;
		press_state m_pointer; // hover, and the press that flips the chip on its release inside
		int m_width = 0;
		rect m_box{};
	};

	// --- unread count badge -----------------------------------------------------------------------------------
	// A red disc (a pill once the number needs the width) carrying the count; nothing draws for a count of 0 or less.
	inline constexpr int badge_max_shown = 99; // above it the badge reads "99+"
	inline constexpr std::string_view badge_overflow_suffix = "+";
	inline constexpr int badge_pad_x = 3;      // air each side of the number when it is wider than the disc

	struct badge_size
	{
		int width = 0;
		int height = 0;
	};

	// The badge's size for `count` in `face`; the height is the face's line height, the width at least as much.
	[[nodiscard]] badge_size measure_unread_badge(font& face, int count);
	// the text a count shows ("7", "99+"); a caller that draws the badge every frame builds it once and passes it below
	[[nodiscard]] std::string unread_badge_text(int count);
	[[nodiscard]] badge_size measure_unread_badge(font& face, std::string_view text);
	badge_size draw_unread_badge(renderer& target, font& face, std::string_view text, int x, int y);
	// The badge with its top-left at (x, y); returns its size so the caller can place what follows (0 x 0 for no badge).
	badge_size draw_unread_badge(renderer& target, font& face, int count, int x, int y);

	// --- presence dot -----------------------------------------------------------------------------------------
	inline constexpr int presence_dot_size = 7;

	// The dot centred on (center_x, center_y): a filled green disc when online, a hollow stone ring when offline.
	void draw_presence_dot(renderer& target, int center_x, int center_y, bool online);

} // namespace hb::client
