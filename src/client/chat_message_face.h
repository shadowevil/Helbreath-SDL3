#pragma once

#include "game_settings.h"     // chat_font_offset_* and clamp_chat_font_offset (the setting's own range)
#include "graphics_settings.h" // ui_scale_reference

// THE CHAT MESSAGE FACE (user, 2026-10-15: "for all chat messages, we need to make sure they stay the same font
// size"): one size, defined here, for every line of chat text - the top-left overlay log, the chat dialog's log
// (stamp, name and text alike), the say bubbles and the conversation bubbles. It never follows a dialog's size, a
// resize grip or a line count; it follows the UI scale and the player's chat font offset (HB-0610) only.
namespace hb::client
{

	// Whole px at UI scale 100%, drawn through chat's own scale reference (chat_scale_reference, 1.0). Before the
	// ruling the overlay set 10 px at that reference and the dialog 10 px inside its 0.75 window scale (7.5 on
	// screen); 9 is their midpoint, 8.75, rounded to the whole px.
	inline constexpr int chat_message_face_px = 9;

	// The row pitch every chat line rides (the overlay log, the say bubbles): the old 13 px pitch over the old 10 px
	// face, 4/3, rounded to the nearest whole px with integer maths.
	inline constexpr int chat_pitch_numerator = 4;
	inline constexpr int chat_pitch_denominator = 3;

	// the face in whole px for a stored offset (clamped, so a hand-edited client.json cannot leave the range)
	[[nodiscard]] constexpr int chat_face_px_for(int offset)
	{
		return chat_message_face_px + clamp_chat_font_offset(offset);
	}

	[[nodiscard]] constexpr float chat_face_height_for(int offset)
	{
		return static_cast<float>(chat_face_px_for(offset));
	}

	// the pitch derived from the face, never authored beside it
	[[nodiscard]] constexpr int chat_line_height_for(int offset)
	{
		return (chat_face_px_for(offset) * chat_pitch_numerator + chat_pitch_denominator / 2) / chat_pitch_denominator;
	}

	// The same pitch in a dialog's own units: its content is drawn at ui_scale_reference of the screen scale.
	[[nodiscard]] constexpr int chat_line_height_in_dialog_for(int offset)
	{
		return static_cast<int>(static_cast<float>(chat_line_height_for(offset)) / ui_scale_reference + 0.5f);
	}

	// The message face's height in a dialog's own units: the dialog draws at ui_scale_reference of the screen scale.
	[[nodiscard]] constexpr float chat_face_dialog_height_for(int offset)
	{
		return chat_face_height_for(offset) / ui_scale_reference;
	}

	// the stock size (offset 0), for bounds that are fixed px rather than rows of the live face
	inline constexpr int chat_line_height = chat_line_height_for(chat_font_offset_default);

} // namespace hb::client
