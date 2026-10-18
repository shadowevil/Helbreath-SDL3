#pragma once

#include "events.h"
#include "renderer.h"
#include "ui_press_state.h"

// The UI kit's icon-only square button (HB-0560): one Material Icons glyph (ui_icons.h) in a small dark well with a
// 1px border, for send, message, remove, friends and ignore. A dialog places it, renders it and routes events.
namespace hb::client
{

	class font;
	class font_cache;
	class sound_manager;

	// the glyph's em, logical px: sets the face icon_button_font returns
	inline constexpr float icon_button_em = 14.0f;
	// the default square, logical px (an owner may place any square)
	inline constexpr int icon_button_size = 18;

	// the icon face at the button's em; a dialog passes its window scale, a screen takes the default
	[[nodiscard]] font& icon_button_font(font_cache& fonts, float draw_scale = 1.0f);
	// the icon face pinned at the dialog density (a window's buttons draw inside its scale scope)
	[[nodiscard]] font& icon_button_dialog_font(font_cache& fonts);

	class icon_button
	{
	public:
		void set_icon(int codepoint) { m_icon = codepoint; }
		[[nodiscard]] int icon() const { return m_icon; }
		void set_bounds(const rect& box) { m_box = box; }
		[[nodiscard]] const rect& bounds() const { return m_box; }
		// a disabled button draws grey and ignores the pointer
		void set_enabled(bool on)
		{
			m_enabled = on;
			if (!on)
			{
				m_pointer.disarm();
			}
		}
		[[nodiscard]] bool enabled() const { return m_enabled; }
		// lets go of an armed press without firing (a modal took the pointer)
		void cancel_press() { m_pointer.disarm(); }

		// `icon_face` is icon_button_font() at the density this draws at.
		void render(renderer& target, font& icon_face) const;
		// The kit's pointer convention (press_state::handle, the same as kit_button): returns consumed, and on the
		// firing release `activated` is set and the click has played.
		bool handle_event(const event& incoming, sound_manager& audio, bool& activated);

	private:
		int m_icon = 0;
		rect m_box{};
		bool m_enabled = true;
		press_state m_pointer;
	};

} // namespace hb::client
