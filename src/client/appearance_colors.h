#pragma once

#include "renderer.h"
#include "tint_recolor.h"

#include "shared/game/appearance.h"
#include "shared/net/protocol.h"

#include <cstdint>
#include <span>
#include <vector>

namespace hb::client::appearance
{

	// Character appearance colours (HB-0442): server-owned rows of the appearance_colors cache, applied at render
	// time as multiply tints over the grayscale or white base art. A stored id the palette lacks draws as the
	// lowest id of its usage; a usage with no rows at all draws untinted.

	// the three layer tints one appearance resolves to, shared by every renderer
	struct appearance_tints
	{
		color skin;
		color underwear;
		color hair;
	};

	// A palette entry resolved (HB-0569): the blend mode and its signed channels. luminance rows hold the target
	// colour (0..255 each); add rows hold offsets (-255..255) laid over the art.
	using palette_tint = tint_recolor::tint_spec;

	// An item's colour as the worn and icon draws carry it: the palette id plus the usage it indexes (definition
	// colour = item, instance colour = weapon on a weapon slot, armor elsewhere).
	struct item_color
	{
		std::uint16_t id = 0;
		hb::shared::game::appearance_usage usage = hb::shared::game::appearance_usage::item;
	};

	// Replaces the palette whole; the content cache calls it on every appearance_colors rebuild.
	void set_palette(std::vector<hb::shared::net::appearance_color_cache_row> rows);
	// HB-0840: bumped by every set_palette, so a memo of resolved colours (item_text's name inks) knows it is stale
	[[nodiscard]] std::uint64_t palette_generation();

	// The colour `id` of `usage` resolves to (see above).
	[[nodiscard]] palette_tint color_of(hb::shared::game::appearance_usage usage, std::uint16_t id);

	// The flat colour a palette tint reads as (a dye's swatch, a tinted item's name): a luminance row's own colour,
	// an add row's offsets laid over mid grey, each channel clamped to 0..255. Opaque.
	[[nodiscard]] color swatch_of(const palette_tint& tint);

	[[nodiscard]] appearance_tints tints_for(const hb::shared::game::appearance& look);

	// Every id of one usage, ascending (character create steps through them); empty before the cache arrives.
	[[nodiscard]] std::vector<std::uint16_t> ids_of(hb::shared::game::appearance_usage usage);

} // namespace hb::client::appearance
