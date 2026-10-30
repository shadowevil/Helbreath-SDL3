#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// The client's bookkeeping file (HB-0620, user ruling 2026-10-16): data/favorite_emoji.json in the client data folder.
// client.json holds configurable settings only; what the client counts or remembers on its own goes here. Shared by
// every character on the machine, read with a type-checked, clamped loader (one bad value never resets the rest) and
// written atomically (a temp file renamed over the old one). Its first section is emoji usage.
namespace hb::client::client_logistics
{

	inline constexpr std::string_view file_name = "favorite_emoji.json";

	// Loads `data_directory`/favorite_emoji.json; a missing or corrupt file starts empty. Later saves go to the same file.
	void load(const std::filesystem::path& data_directory);

	// An emoji was picked from the list: counted now. A pick into a chat line (`chat_line`) is also remembered, so that
	// line's send does not count it twice; a pick anywhere else (a letter) never discounts a later chat line.
	void emoji_picked(std::string_view shortcode, bool chat_line);
	// A chat line went out: each declared ":code:" in it counts once, less the picks already counted for it.
	void emoji_line_sent(std::string_view line);
	// The chat line the picks were waiting on will not be sent as chat (a command, Esc, an empty or refused line put
	// away): they stay counted once and are forgotten.
	void forget_emoji_picks();

	// The bare ':' pins: the last used emoji, then up to `top_count` more by usage count (ties to the more recently
	// used), never repeating. Empty with no usage yet.
	[[nodiscard]] std::vector<std::string> pinned_emoji(std::size_t top_count);

	// The client data folder given to load(), where files beside favorite_emoji.json (data/profiles/) live. Empty before load.
	[[nodiscard]] const std::filesystem::path& client_data_directory();

} // namespace hb::client::client_logistics
