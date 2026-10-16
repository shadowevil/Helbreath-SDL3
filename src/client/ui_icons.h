#pragma once

#include <span>

// UI icon glyphs as integer codepoints in Material Icons Outlined (general.hba, Apache 2.0), so source stays
// ASCII. Only baked_codepoints() is baked; each comment is the upstream codepoints-file name.
namespace hb::client::ui_icons
{

	inline constexpr int info = 0xE88E;     // "info"
	inline constexpr int help = 0xE887;     // "help"
	inline constexpr int warning = 0xE002;  // "warning"
	inline constexpr int error_mark = 0xE000; // "error" (error is a common macro name, hence the suffix)
	inline constexpr int settings = 0xE8B8; // "settings"
	inline constexpr int check_circle = 0xE86C; // "check_circle"
	inline constexpr int lock = 0xE897;     // "lock" - a locked entry (skills / mastery list)
	inline constexpr int close = 0xE5CD;    // "close"
	inline constexpr int check = 0xE5CA;    // "check" - a worn set piece's tick in the item tooltip
	inline constexpr int check_box = 0xE834;             // "check_box" - the kit checkbox, ticked
	inline constexpr int check_box_outline_blank = 0xE835; // "check_box_outline_blank" - the kit checkbox, empty
	inline constexpr int send = 0xE163;     // "send" - the message input's send button
	inline constexpr int mail = 0xE158;     // "mail" - a message to someone (the friends list's message button)
	inline constexpr int group = 0xE7EF;    // "group" - the friends list tab
	inline constexpr int block = 0xE14B;    // "block" - the ignore list tab
	inline constexpr int person_add = 0xE7FE; // "person_add" - the friends list's add button (HB-0563)
	inline constexpr int visibility = 0xE8F4; // "visibility" - the Social tab's privacy section (HB-0563)
	inline constexpr int arrow_down = 0xE5DB; // "arrow_downward" - the return pill: back down to the newest line
	inline constexpr int attach_file = 0xE226; // "attach_file" - a letter carries attachments (HB-0605)
	inline constexpr int reply = 0xE15E;       // "reply" - answer a letter (HB-0605)
	inline constexpr int delete_letter = 0xE872; // "delete" - delete a letter (HB-0605; delete is a keyword)
	inline constexpr int refresh = 0xE5D5;     // "refresh" - ask for the inbox again (HB-0605)

	// Every codepoint the icon atlas bakes - only glyphs with a draw site, since each bakes at every
	// density. A glyph left out draws as a gap; add its line with its first draw call.
	[[nodiscard]] std::span<const int> baked_codepoints();

} // namespace hb::client::ui_icons
