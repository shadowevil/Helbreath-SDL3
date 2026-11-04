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
//   light.intensity    the light's strength (at the pulse peak when follows_pulse): the worn piece's own silhouette
//                      is laid into the light layer in light.tint * intensity, so the whole shape brightens together
//   light.follows_pulse  true: the strength follows the pulse (level / peak_level); false: steady
//   light.spill        optional {"spread":px 0..64, "intensity":0..1}: the same silhouette bled outward in rings of
//                      fainter copies (each ring also pulses with the light), so the glow reaches the ground and
//                      what is near it in the item's own shape. intensity is the share of light.intensity the spill
//                      carries. Missing, or zero spread or intensity, means no spill.
//   light.weapon_intensity  optional multiplier (1..4, default 1) on the CORE light of a weapon piece (the right-hand
//                      weapon or bow), so a glowing weapon can read a little stronger than a shield sharing the glow id.
//                      Only the silhouette brightens: the spill keeps the base strength, so the halo never widens.
//   light.radius, light.height  RETIRED (HB-0870, the light was a radial point): still parsed, no longer used
//   An entry with no `light` block, or a zero intensity, gives the glow no light.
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
		float weapon_intensity = 1.0f; // multiplier on the core silhouette light of a weapon piece; the spill ignores it
		int spill_spread = 0;        // px the silhouette bleeds outward; 0 = no spill
		float spill_intensity = 0.0f; // the spill's share (0..1) of the light's own strength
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
