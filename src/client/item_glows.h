#pragma once

#include "renderer.h" // color

#include <cstdint>
#include <span>
#include <string_view>

// HB-0869: the worn glow of a special item (Merien, Xelima, Medusa, Ice and later ones) authored whole as data:
// items.hba "data/item_glows.json", keyed by the u8 GLOW ID (items.glow; 0 = none). Each entry authors the colour the
// worn sprite pulses with, the pulse itself and the light the glow throws on its wearer.
//   { "1": { "tint": {"r":255,"g":0,"b":0},
//            "pulse": {"peak_level":25, "step_ms":40, "full_level":31},
//            "light": {"tint":{"r":255,"g":60,"b":40}, "radius":112, "intensity":1.4, "height":24,
//                      "follows_pulse":true} } }
//   tint            the additive colour at full_level; the sprite's pass takes tint * level / full_level
//   pulse.peak_level   the top of the 0..peak..0 triangle (1999's draw-flag ceiling)
//   pulse.step_ms      wall time of one level step (one 1999 screen update)
//   pulse.full_level   the level that means the whole tint (1999's 5-bit channel)
//   light.tint         the light's colour
//   light.radius       world px on the wide (screen x) axis; the short axis is foreshortened by the ground ratio
//   light.intensity    the light's strength (at the pulse peak when follows_pulse)
//   light.height       world px above the wearer's foot the light sits
//   light.follows_pulse  true: the strength follows the pulse (level / peak_level); false: steady
//   An entry with no `light` block, or a zero radius or intensity, gives the glow no light.
namespace hb::client::item_glows
{

	inline constexpr std::string_view glows_path = "data/item_glows.json";

	struct glow_pulse
	{
		int peak_level = 1;
		int step_ms = 1;
		int full_level = 1;
	};

	struct glow_light
	{
		bool present = false;
		color tint{};
		double radius = 0.0;
		float intensity = 0.0f;
		double height = 0.0;
		bool follows_pulse = false;
	};

	struct item_glow
	{
		color tint{};
		glow_pulse pulse;
		glow_light light;
	};

	// false only when the file is missing or unparseable; a bad entry is logged and skipped
	[[nodiscard]] bool load(std::span<const std::uint8_t> bytes);

	// The glow's entry, or nullptr (glow 0 silently; any other unknown id with one warning per id).
	[[nodiscard]] const item_glow* find(std::uint8_t glow_id);

	// The pulse's level now, 0..peak_level..0 on the shared wall clock, and the same as a 0..1 fraction.
	[[nodiscard]] int pulse_level_now(const glow_pulse& pulse);
	[[nodiscard]] double pulse_fraction_now(const glow_pulse& pulse);

	// The sprite's additive colour for the pulse's current level.
	[[nodiscard]] color sprite_tint_now(const item_glow& glow);

} // namespace hb::client::item_glows
