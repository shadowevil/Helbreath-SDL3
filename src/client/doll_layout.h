#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace hb::client::doll_layout
{

	// The paper-doll overlay anchors, shared by every doll view (Character sheet, portrait), are authored data:
	// items.hba "data/doll_layout.json" (per sex, per equip position {x, y}, plus the reference point).
	inline constexpr std::string_view layout_path = "data/doll_layout.json";
	inline constexpr int slot_count = 16;  // equip positions 0..15; 0 is "not worn" and never draws
	inline constexpr int female_sex = 1;   // the appearance sex that reads the female table

	// false only when the file is missing or unparseable; a bad or missing slot is logged and draws at (0,0)
	[[nodiscard]] bool load(std::span<const std::uint8_t> bytes);

	// A slot's overlay offset from the doll reference point, added to the caller's draw origin. False when the
	// slot has no doll overlay (equip_position out of range); a slot the data lacks yields (0,0) and true.
	[[nodiscard]] bool anchor_offset(int equip_position, int sex, int& off_x, int& off_y);

} // namespace hb::client::doll_layout
