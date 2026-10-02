#pragma once

#include "lang.h" // string_hash - the transparent hash the shortcode lookup shares with the string table

#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{
	class asset_archives;
}

// The colour emoji set from data/emoji.json (shortcode -> hex codepoint): the one source for the atlas bake
// and chat substitution (see plans/completed/chat_system.md "emoji").
namespace hb::client::emoji_store
{

	// one authored emoji: the shortcode a player types (without colons) and the codepoint it renders as
	struct shortcode_entry
	{
		std::string shortcode; // lowercase ASCII letters, digits and underscores only
		int codepoint = 0;     // Unicode codepoint in the emoji face
	};

	// the .hba data entry the set is read from
	inline constexpr std::string_view data_entry = "data/emoji.json";

	// the loaded set; codepoint_for looks a string_view up without allocating - chat substitution runs it
	// per candidate token in every line
	struct emoji_table
	{
		std::vector<shortcode_entry> entries; // file order
		std::unordered_map<std::string, int, lang::string_hash, std::equal_to<>> by_shortcode;
		std::vector<int> baked;               // sorted, deduped, capped
	};

	// the atlas bake cap: the whole face would need a texture of tens of megabytes
	inline constexpr std::size_t max_baked_emoji = 256;

	// logical px, to sit on the 14px body-text line; here because the atlas is minted lazily at the draw site
	inline constexpr float emoji_face_height = 12.0f;

	// Non-fatal: a missing or broken file leaves the store empty, and a bad entry is skipped with a warning.
	// Reloading replaces the whole set.
	[[nodiscard]] bool load(const asset_archives& archives);

	// the codepoint behind a shortcode given without colons ("smile"), or 0 when it is not declared
	[[nodiscard]] int codepoint_for(std::string_view shortcode);

	// every pair in file order; shortcodes are unique, codepoints need not be
	[[nodiscard]] std::span<const shortcode_entry> entries();

	// the atlas's codepoints, deduplicated, sorted and capped, for font's sparse constructor. Check for
	// EMPTY first: that constructor throws on an empty list.
	[[nodiscard]] std::span<const int> baked_codepoints();

	[[nodiscard]] std::size_t size();

} // namespace hb::client::emoji_store
