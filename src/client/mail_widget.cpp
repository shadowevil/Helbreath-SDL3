#include "mail_widget.h"

#include "asset_archives.h"
#include "sharp_resampler.h"
#include "ui_colors.h"

#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>
#include <utility>

namespace hb::client
{
	void mail_widget::load(renderer& target, const asset_archives& archives, sharp_resampler& resampler)
	{
		if (m_tried)
		{
			return;
		}
		m_tried = true;
		loaded_sprite source = archives.load_sprite(sprite_path);
		if (source.empty() || source.frames.empty())
		{
			hb::log::warning("mail widget sheet '{}' missing - the minimap draws no mail envelope", sprite_path);
			return;
		}
		std::unique_ptr<texture> sheet = target.create_texture(source.rgba.data(), source.width, source.height, false);
		m_sprite = std::make_unique<sprite>(std::string(sprite_path), std::move(sheet), std::move(source.frames));
		m_sprite->enable_sharp(std::move(source.rgba), source.width, source.height, resampler);
	}

	int mail_widget::width_for_height(int height) const
	{
		if (m_sprite == nullptr)
		{
			return 0;
		}
		const auto frame = m_sprite->get_frame(0);
		if (frame.logical_height() == 0)
		{
			return 0;
		}
		return static_cast<int>(std::lround(static_cast<double>(height) * frame.logical_width() / frame.logical_height()));
	}

	double mail_widget::pulse_at(double seconds)
	{
		// 0 at the period's start, 1 at its middle, back to 0: a raised cosine, so both turns are gentle
		return breath_half - breath_half * std::cos(full_turn * seconds / pulse_period_seconds);
	}

	void mail_widget::draw(renderer& target, const rect& dest, double pulse)
	{
		if (m_sprite == nullptr || dest.width <= 0 || dest.height <= 0)
		{
			return;
		}
		// scale-ok: the badge follows the UI scale; the sheet is baked at its largest size and the sharp resampler
		// reduces it (the documented resolution-scaled-UI exception)
		m_sprite->draw_tinted_scaled(target, 0, dest, untinted_color);
		color glow = ui_colors::mail_flash_glow;
		glow.a = static_cast<std::uint8_t>(std::lround(peak_glow_alpha * std::clamp(pulse, 0.0, 1.0)));
		if (glow.a > 0)
		{
			m_sprite->draw_tinted_scaled_additive(target, 0, dest, glow);
		}
	}
} // namespace hb::client
