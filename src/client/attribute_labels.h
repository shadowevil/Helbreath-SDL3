#pragma once

#include "shared/net/protocol.h" // character_stat_count - the seven primary attributes on the wire

#include <array>
#include <cstddef>
#include <string_view>

namespace hb::client
{

	// The seven primary attributes in the canonical wire order (str, vit, dex, int, mag, spi, agi).
	inline constexpr std::size_t attribute_count = hb::shared::net::character_stat_count;
	inline constexpr std::size_t attribute_strength = 0; // the index the combat math reads STR from
	// HB-0775: the other stats an item requirement reads, in the same order
	inline constexpr std::size_t attribute_vitality = 1;
	inline constexpr std::size_t attribute_dexterity = 2;
	inline constexpr std::size_t attribute_intelligence = 3;
	inline constexpr std::size_t attribute_magic = 4;
	inline constexpr std::size_t attribute_spirit = 5;
	inline constexpr std::size_t attribute_agility = 6;

	// lang.json ids for the full attribute names, shared with character creation's labels
	inline constexpr std::array<std::string_view, attribute_count> attribute_lang_ids{
		"charcreate.strength", "charcreate.vitality", "charcreate.dexterity", "charcreate.intelligence",
		"charcreate.magic",    "charcreate.spirit",   "charcreate.agility"};

	// the short stable ids the agent bridge names each attribute by
	inline constexpr std::array<std::string_view, attribute_count> attribute_short_ids{
		"str", "vit", "dex", "int", "mag", "spi", "agi"};

} // namespace hb::client
