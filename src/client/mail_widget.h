#pragma once

#include "renderer.h"
#include "sprite.h"

#include <memory>
#include <numbers>
#include <string_view>

namespace hb::client
{
	class asset_archives;
	class sharp_resampler;

	// HB-0793: the envelope badge beside the minimap while letters wait unread (general.hba sprites/mail_widget/00,
	// one frame). Baked at the largest size it is ever drawn (1440p at the 150% UI scale) and scaled down through the
	// sharp resampler at every other density. Its brightness breathes slowly (a sine), never its size.
	class mail_widget
	{
	public:
		// One attempt: a missing sheet logs once, then every draw is a no-op.
		void load(renderer& target, const asset_archives& archives, sharp_resampler& resampler);
		[[nodiscard]] bool loaded() const { return m_sprite != nullptr; }

		// the badge's width for a given height, from the art's own proportions (0 when not loaded)
		[[nodiscard]] int width_for_height(int height) const;

		// the envelope into `dest`, brightened by `pulse` (0 = as drawn, 1 = the peak of the breath)
		void draw(renderer& target, const rect& dest, double pulse);

		// the pulse (0..1) at a point in time: starts and ends dim, peaks at mid-period
		[[nodiscard]] static double pulse_at(double seconds);

		static constexpr std::string_view sprite_path = "sprites/mail_widget/00";
		static constexpr double pulse_period_seconds = 2.5; // one full breath: slowly brighter, slowly back to normal

	private:
		static constexpr double breath_half = 0.5;   // the raised cosine's offset and half-range: 0.5 +/- 0.5
		static constexpr double full_turn = 2.0 * std::numbers::pi; // radians in one breath
		static constexpr double peak_glow_alpha = 150.0; // additive glow alpha at the breath's peak (255 = full white)

		std::unique_ptr<sprite> m_sprite;
		bool m_tried = false;
	};
} // namespace hb::client
