#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace hb::client
{
	class asset_archives;
}

// The shipped COLOUR emoji set, authored as DATA (general.hba: data/emoji.json, a flat map of
// ":shortcode:" to a hex codepoint). Read at boot; the single source of truth for the font atlas
// bake (baked_codepoints) and chat substitution (codepoint_for / entries) - see
// .claude/design/plans/completed/chat_system.md "emoji" for the face, licensing and bake-cap rationale.
// Codepoints are integers/hex strings, never characters, so no non-ASCII appears in source or data.
namespace hb::client::emoji_store
{

	// One authored emoji: the shortcode a player types (without the surrounding colons) and the
	// codepoint it renders as. The chat parser and a future emoji picker both walk these.
	struct shortcode_entry
	{
		std::string shortcode; // lowercase ASCII letters, digits and underscores only
		int codepoint = 0;     // Unicode codepoint in the emoji face
	};

	// The most codepoints the atlas will bake, however many the data file lists. The full 1463-emoji face
	// would need a texture in the tens of megabytes; 256 is far above any plausible authored set.
	inline constexpr std::size_t max_baked_emoji = 256;

	// The shipped bake height for the colour face, in LOGICAL px - 12px reads as a glyph sitting on the
	// 14px body-text line. Declared here (not beside the other font sizes) since the atlas is minted
	// lazily by whoever draws emoji, so the size has to be reachable from the draw site.
	inline constexpr float emoji_face_height = 12.0f;

	// Reads data/emoji.json out of the mounted archive set. Non-fatal by design: a missing or broken
	// file logs and returns false, leaving the store empty, and the client boots with no emoji rather
	// than not at all. Individual malformed entries are skipped with a warning - one bad line must not
	// cost the player every other emoji in the file. Reloading replaces the whole set.
	[[nodiscard]] bool load(const asset_archives& archives);

	// The codepoint behind a shortcode (given WITHOUT colons, e.g. "smile"), or 0 when it is not
	// declared. This is the lookup chat substitution will run per candidate token.
	[[nodiscard]] int codepoint_for(std::string_view shortcode);

	// Every declared shortcode/codepoint pair in file order - for an emoji picker UI and for the chat
	// parser. Shortcodes are unique; codepoints need not be (two shortcodes may share a glyph).
	[[nodiscard]] std::span<const shortcode_entry> entries();

	// Every codepoint the emoji atlas bakes: deduplicated and sorted, capped at max_baked_emoji. Hand
	// this to font's sparse constructor. EMPTY when the data file was missing or held nothing usable -
	// the sparse constructor throws on an empty list, so callers must check before constructing.
	[[nodiscard]] std::span<const int> baked_codepoints();

	[[nodiscard]] std::size_t size();

} // namespace hb::client::emoji_store
