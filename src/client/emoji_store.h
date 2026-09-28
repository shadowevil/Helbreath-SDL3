#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace hb::client
{
	class asset_archives;
}

// The shipped COLOUR emoji set, authored as DATA rather than code: general.hba carries
// data/emoji.json, a flat map of ":shortcode:" to a Unicode codepoint written as an uppercase hex
// string. This store reads it at boot and is the single source of truth for both consumers - the
// font atlas bake (baked_codepoints) and, later, chat substitution (codepoint_for / entries).
//
// The face itself is Noto Color Emoji COLRv1 (SIL OFL 1.1, general.hba: fonts/noto_emoji_colr.ttf;
// licence in stage/client/licenses). It carries 1463 emoji and each is a full-colour bitmap roughly
// an em square, so the atlas bakes ONLY the codepoints the data file lists - baking the lot would
// mean a texture measured in tens of megabytes for glyphs nothing draws. That is also why the bake
// is capped (max_baked_emoji below): the data file is authored, and a runaway one must not be able
// to cost the player a boot.
//
// The colour path differs from the icon path in one visible way: an emoji carries its OWN colours,
// so font::draw_emoji does not tint. There is no way to recolour one - that is what an emoji is.
//
// Codepoints here are integers and hex strings, never characters, so no non-ASCII ever appears in
// source or in the data file (the repo-wide ASCII-only rule) and nothing has to survive a UTF-8
// round trip.
namespace hb::client::emoji_store
{

	// One authored emoji: the shortcode a player types (without the surrounding colons) and the
	// codepoint it renders as. The chat parser and a future emoji picker both walk these.
	struct shortcode_entry
	{
		std::string shortcode; // lowercase ASCII letters, digits and underscores only
		int codepoint = 0;     // Unicode codepoint in the emoji face
	};

	// The most codepoints the atlas will bake, however many the data file lists. A colour glyph is a
	// painted, multi-layer picture rasterized at the display density, so the atlas grows with the SET:
	// the shipped face's full 1463 emoji would need a texture in the tens of megabytes and a bake to
	// match, on every font construction and again on every display-scale change. 256 is far above any
	// plausible authored set and far below the point where the bake is felt.
	inline constexpr std::size_t max_baked_emoji = 256;

	// The shipped bake height for the colour face, in LOGICAL px. Larger than the 9px icon markers on
	// purpose: an emoji is a painted, multi-layer picture rather than a single-weight outline, so at 9px its
	// detail turns to mush. 12px reads as a glyph sitting on the 14px body-text line. Declared here rather
	// than beside the other font sizes because nothing PINS this face - the atlas is minted lazily by
	// whoever draws emoji, so the size has to be reachable from the draw site.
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
