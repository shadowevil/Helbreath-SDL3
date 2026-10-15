#pragma once

#include "font_cache.h"
#include "graphics_settings.h"

// THE CHAT MESSAGE FACE (user, 2026-10-15: "for all chat messages, we need to make sure they stay the same font
// size"): one size, defined here, for every line of chat text - the top-left overlay log, the chat dialog's log
// (stamp, name and text alike) and the conversation bubbles. It never follows a dialog's size, a resize grip or a
// line count; it follows the UI scale only, like the rest of the UI.
namespace hb::client
{

	// Whole px at UI scale 100%, drawn through chat's own scale reference (chat_scale_reference, 1.0). Before the
	// ruling the overlay set 10 px at that reference and the dialog 10 px inside its 0.75 window scale (7.5 on
	// screen); 9 is their midpoint, 8.75, rounded to the whole px.
	inline constexpr int chat_message_face_px = 9;
	inline constexpr float chat_message_face_height = static_cast<float>(chat_message_face_px);

	// The row pitch every chat line rides (the overlay log, the say bubbles): the old 13 px pitch over the old 10 px
	// face, 4/3, rounded to the nearest whole px with integer maths.
	inline constexpr int chat_pitch_numerator = 4;
	inline constexpr int chat_pitch_denominator = 3;
	inline constexpr int chat_line_height =
		(chat_message_face_px * chat_pitch_numerator + chat_pitch_denominator / 2) / chat_pitch_denominator;

	// The same pitch in a dialog's own units: its content is drawn at ui_scale_reference of the screen scale.
	inline constexpr int chat_line_height_in_dialog = static_cast<int>(chat_line_height / ui_scale_reference + 0.5f);

	// The message face's height in a dialog's own units: the dialog draws at ui_scale_reference of the screen scale.
	inline constexpr float chat_message_face_dialog_height = chat_message_face_height / ui_scale_reference;

	// The face for message text inside a dialog: the window scales its content by ui_scale_reference, so the logical
	// height is the on-screen size divided by it, and the same size lands on screen as in the overlay.
	[[nodiscard]] inline font& chat_message_face_in_dialog(font_cache& fonts, float ui_scale)
	{
		return fonts.at(font_face::general, chat_message_face_dialog_height,
		                effective_ui_scale(ui_scale));
	}

} // namespace hb::client
