#include "gm_tag_art.h"

#include "asset_archives.h"
#include "sharp_resampler.h"

#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace hb::client
{
	void gm_tag_art::load(renderer& target, const asset_archives& archives, sharp_resampler& resampler)
	{
		if (m_tried)
		{
			return;
		}
		m_tried = true;
		loaded_sprite source = archives.load_sprite(sprite_path);
		if (source.empty() || source.frames.empty())
		{
			hb::log::warning("gm tag sprite '{}' missing - GM mode draws no tag", sprite_path);
			return;
		}
		std::unique_ptr<texture> sheet = target.create_texture(source.rgba.data(), source.width, source.height, false);
		m_sprite = std::make_unique<sprite>(std::string(sprite_path), std::move(sheet), std::move(source.frames));
		m_sprite->enable_sharp(std::move(source.rgba), source.width, source.height, resampler);
		const hb::shared::sprite_sheet::sprite_frame frame = m_sprite->get_frame(0);
		m_frame_width = std::max(1, static_cast<int>(frame.width));
		m_frame_height = std::max(1, static_cast<int>(frame.height));
		const int max_height =
			static_cast<int>(std::lround(static_cast<double>(nominal_body_height) * max_height_fraction));
		m_world_height = std::min(m_frame_height, max_height);
		m_world_width = width_at(m_world_height);
	}

	int gm_tag_art::width_at(int height) const
	{
		if (m_sprite == nullptr || height <= 0)
		{
			return 0;
		}
		return std::max(1, static_cast<int>(std::lround(static_cast<double>(height) * m_frame_width / m_frame_height)));
	}

	void gm_tag_art::draw_world(renderer& target, int center_x, int center_y, std::uint8_t alpha)
	{
		if (m_sprite == nullptr || alpha == 0)
		{
			return;
		}
		const rect dest{center_x - m_world_width / 2, center_y - m_world_height / 2, m_world_width, m_world_height};
		m_sprite->draw_tinted_scaled_additive(target, 0, dest, color{untinted_color.r, untinted_color.g,
		                                                             untinted_color.b, alpha});
	}

	void gm_tag_art::draw_chat(renderer& target, int x, int y, int height, std::uint8_t alpha)
	{
		if (m_sprite == nullptr || alpha == 0 || height <= 0)
		{
			return;
		}
		const rect dest{x, y, width_at(height), height};
		m_sprite->draw_tinted_scaled(target, 0, dest, color{untinted_color.r, untinted_color.g, untinted_color.b,
		                                                    alpha});
	}
} // namespace hb::client
