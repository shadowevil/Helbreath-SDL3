#pragma once

#include "renderer.h"
#include "sprite.h"

#include "shared/net/protocol.h" // mail_sender_kind

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

namespace hb::client
{
	class asset_archives;
	class sharp_resampler;

	// HB-0605: the mail sender icons (general.hba sprites/mail_icons/00), baked at the inbox's draw size for the 1440p
	// UI 150% target (90 px squares, Lanczos from the user's art) and drawn through the sharp resampler at every other
	// density. The inbox shows one per letter; the HUD mail icon is the closed envelope.
	class mail_icons
	{
	public:
		// the sheet's frames, each a square with its art centred inside
		enum class icon : std::size_t
		{
			system = 0,        // the splash screen's Helbreath icon
			gm = 1,            // the gm_tag art
			player_unread = 2, // a closed envelope
			player_read = 3,   // the same envelope, open
		};

		// One attempt: a missing sheet logs once, then every draw is a no-op.
		void load(renderer& target, const asset_archives& archives, sharp_resampler& resampler);
		[[nodiscard]] bool loaded() const { return m_sprite != nullptr; }

		// the frame into the square `dest`, normal alpha
		void draw(renderer& target, icon which, const rect& dest, std::uint8_t alpha = opaque_alpha);
		// the same frame added over itself, for a glow in the art's own shape
		void draw_glow(renderer& target, icon which, const rect& dest, const color& glow);

		[[nodiscard]] static icon for_letter(hb::shared::net::mail_sender_kind kind, bool read);

		static constexpr std::string_view sprite_path = "sprites/mail_icons/00";

	private:
		static constexpr std::uint8_t opaque_alpha = 255;
		static constexpr std::size_t frame_count = 4;

		std::unique_ptr<sprite> m_sprite;
		bool m_tried = false;
	};
} // namespace hb::client
