#include "mail_icons.h"

#include "asset_archives.h"
#include "sharp_resampler.h"

#include "shared/util/log.h"

#include <string>
#include <utility>

namespace hb::client
{
	void mail_icons::load(renderer& target, const asset_archives& archives, sharp_resampler& resampler)
	{
		if (m_tried)
		{
			return;
		}
		m_tried = true;
		loaded_sprite source = archives.load_sprite(sprite_path);
		if (source.empty() || source.frames.size() < frame_count)
		{
			hb::log::warning("mail icon sheet '{}' missing or short - the mailbox draws no sender icons", sprite_path);
			return;
		}
		std::unique_ptr<texture> sheet = target.create_texture(source.rgba.data(), source.width, source.height, false);
		m_sprite = std::make_unique<sprite>(std::string(sprite_path), std::move(sheet), std::move(source.frames));
		m_sprite->enable_sharp(std::move(source.rgba), source.width, source.height, resampler);
	}

	void mail_icons::draw(renderer& target, icon which, const rect& dest, std::uint8_t alpha)
	{
		if (m_sprite == nullptr || alpha == 0 || dest.width <= 0 || dest.height <= 0)
		{
			return;
		}
		m_sprite->draw_tinted_scaled(target, static_cast<std::size_t>(which), dest,
		                             color{untinted_color.r, untinted_color.g, untinted_color.b, alpha});
	}

	void mail_icons::draw_glow(renderer& target, icon which, const rect& dest, const color& glow)
	{
		if (m_sprite == nullptr || glow.a == 0 || dest.width <= 0 || dest.height <= 0)
		{
			return;
		}
		m_sprite->draw_tinted_scaled_additive(target, static_cast<std::size_t>(which), dest, glow);
	}

	mail_icons::icon mail_icons::for_letter(hb::shared::net::mail_sender_kind kind, bool read)
	{
		switch (kind)
		{
		case hb::shared::net::mail_sender_kind::system:
			return icon::system;
		case hb::shared::net::mail_sender_kind::gm:
			return icon::gm;
		case hb::shared::net::mail_sender_kind::player:
		default:
			return read ? icon::player_read : icon::player_unread;
		}
	}
} // namespace hb::client
