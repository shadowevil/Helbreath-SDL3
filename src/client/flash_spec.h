#pragma once

#include "renderer.h" // color

#include <algorithm>

namespace hb::client
{

	// An effects.json `flash` block (HB-0438): an overexposed burst that blooms up, then fades, with no art sheet.
	// Three parts, each optional in the data: the CORE over the subject (it hides what is under it at the peak),
	// the BLOOM over the lit scene (strong at night, capped by day) and the LIGHT it throws on the light layer.
	// The defaults are the pet summon flash the user approved.
	struct flash_spec
	{
		double rise_ms = 250.0;  // up to full
		double fade_ms = 1350.0; // full back to nothing

		color core_tint{255, 252, 240, 255};
		double core_radius = 20.0;   // world px at the start
		double core_growth = 15.0;   // world px per second it widens while it plays
		int core_passes = 2;         // additive passes; the second takes the centre past white

		color bloom_tint{255, 240, 214, 255};
		bool bloom_subject_tint = true; // tint omitted or "subject": the subject's own colour, bloom_tint if it has none
		double bloom_night = 0.45;   // peak alpha share (0..1) at full night
		double bloom_day_cap = 0.18; // peak alpha share at full day: a gentle overexposure, never a white-out
		double bloom_radius = 72.0;  // world px on the wide axis, foreshortened like a ground pool

		bool light = true;           // whether it throws light on the light layer
		color light_tint{255, 240, 214, 255};
		bool light_subject_tint = true; // as bloom_subject_tint
		double light_radius = 112.0; // world px on the wide axis
		double light_intensity = 1.0;
		double light_height = 24.0;  // world px the source hangs above its ground point

		static constexpr int max_core_passes = 4; // each pass is a full additive quad

		// 0..1 at `elapsed` seconds: a linear rise, then a linear fade; 0 before it starts and after it ends.
		[[nodiscard]] double level_at(double elapsed_seconds) const
		{
			constexpr double ms_per_second = 1000.0;
			const double elapsed_ms = elapsed_seconds * ms_per_second;
			if (elapsed_seconds < 0.0)
			{
				return 0.0;
			}
			if (elapsed_ms < rise_ms)
			{
				return elapsed_ms / rise_ms;
			}
			return fade_ms > 0.0 ? std::max(0.0, 1.0 - (elapsed_ms - rise_ms) / fade_ms) : 0.0;
		}
	};

} // namespace hb::client
