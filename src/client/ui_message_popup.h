#pragma once

#include "renderer.h"
#include "rich_text.h"
#include "ui_colors.h"

#include <span>
#include <string>
#include <string_view>

namespace hb::client
{

	class font;

	// HB-0772: the one message popup layout (yes_no_dialog, connection lost, entering, revive, resurrect offer). From the
	// top: top_pad, the message band (the wrapped message centred in it, never under min_lines tall), anything the popup
	// stacks under it (a countdown, a checkbox row), body_gap, the button row, bottom_pad. The popup owns its buttons
	// and places them at button_row_y; the message is a lang.json template laid out once per change.
	class message_popup_body
	{
	public:
		static constexpr int top_pad = 6;          // over the message band
		static constexpr int line_gap = 2;         // extra px between wrapped message lines
		static constexpr int min_lines = 2;        // a short message never shrinks the band below this
		static constexpr int body_gap = 8;         // between the stack under the message and the button row
		static constexpr int bottom_pad = 4;       // under the button row
		static constexpr int message_width = 260;  // a one-button notice's content width (a pair popup takes the pair's)

		// Lays the message out to `width` in `face` and returns the band's height, floored at `floor_lines` lines (a
		// popup whose message changes while open reserves its longest); re-wraps only when the text, its arguments,
		// their inks, the face or the width change, so a per-frame call costs a comparison. `inks` colours arguments
		// (HB-0840: an item name in its tint); pass draw() the same.
		int fit(std::string_view text, std::span<const std::string> arguments, font& face, int width,
		        int floor_lines = min_lines, rich_text::argument_inks inks = {});
		[[nodiscard]] int band_height() const { return m_band_h; }

		// The popup's content height around the fitted band: `stacked_h` sits under it, the `button_h` row at the foot.
		[[nodiscard]] int content_height(int stacked_h, int button_h) const
		{
			return top_pad + m_band_h + stacked_h + body_gap + button_h + bottom_pad;
		}
		// the top of the button row (`button_h` tall) in the content `area`
		[[nodiscard]] static int button_row_y(const rect& area, int button_h)
		{
			return area.y + area.height - bottom_pad - button_h;
		}

		// Draws the message centred in its band at the top of `area`; returns the y just under the band, where a
		// stacked line starts. Call fit() first (fit_content / on_open), so this lays nothing out per frame.
		int draw(renderer& target, std::string_view text, std::span<const std::string> arguments, font& face,
		         const rect& area, const color& ink = ui_colors::panel_body, rich_text::argument_inks inks = {});

	private:
		[[nodiscard]] static rich_text::faces faces_of(font& face);

		rich_text::paragraph m_paragraph;
		int m_block_h = 0; // the wrapped message, without the gap after its last line
		int m_band_h = 0;
	};

} // namespace hb::client
