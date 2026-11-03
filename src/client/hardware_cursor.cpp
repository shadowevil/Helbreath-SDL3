#include "hardware_cursor.h"

#include "shared/util/log.h"

#include <algorithm>
#include <vector>

namespace hb::client
{

	SDL_Cursor* hardware_cursor::cursor_for(sprite& cursor_sprite, std::size_t frame, int width, int height, int hot_x,
	                                        int hot_y)
	{
		auto& slot = m_cursors[frame];
		if (slot.cursor != nullptr && slot.width == width && slot.height == height && slot.hot_x == hot_x &&
		    slot.hot_y == hot_y)
		{
			return slot.cursor.get();
		}
		// a stale cursor is dropped first; SDL falls back to the default one if it was the active cursor
		if (slot.cursor.get() == m_current)
		{
			m_current = nullptr;
			SDL_SetCursor(SDL_GetDefaultCursor());
		}
		slot = built_cursor{};
		// scale-ok: the sprite's sharp resample (catmull-rom / nearest), never plain linear
		std::vector<std::uint8_t> rgba = cursor_sprite.resampled_rgba(frame, width, height);
		if (rgba.size() != static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * rgba_bytes_per_pixel)
		{
			const hb::shared::sprite_sheet::sprite_frame art = cursor_sprite.get_frame(frame);
			m_failure_reason = !cursor_sprite.is_sharp()          ? "the cursor sprite is not in sharp mode"
			                   : !cursor_sprite.has_atlas_pixels() ? "the cursor sprite's atlas pixels are gone"
			                   : art.width == 0 || art.height == 0 ? "the cursor frame is zero-size"
			                                                       : "the cursor resample returned the wrong size";
			return nullptr;
		}
		SDL_Surface* surface = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, rgba.data(),
		                                             width * rgba_bytes_per_pixel);
		if (surface == nullptr)
		{
			m_failure_reason = SDL_GetError();
			return nullptr;
		}
		SDL_Cursor* made = SDL_CreateColorCursor(surface, std::clamp(hot_x, 0, width - 1), std::clamp(hot_y, 0, height - 1));
		SDL_DestroySurface(surface); // the cursor copied the pixels
		if (made == nullptr)
		{
			m_failure_reason = SDL_GetError();
			return nullptr;
		}
		slot.cursor.reset(made);
		slot.width = width;
		slot.height = height;
		slot.hot_x = hot_x;
		slot.hot_y = hot_y;
		return made;
	}

	void hardware_cursor::fail(std::string_view reason)
	{
		log::warning("hardware cursor unavailable ({}); the game draws its own cursor", reason);
		m_failed = true;
		release_cursors();
	}

	bool hardware_cursor::show(sprite& cursor_sprite, std::size_t frame, int width, int height, int hot_x, int hot_y)
	{
		if (m_failed)
		{
			return false;
		}
		SDL_Cursor* wanted = cursor_for(cursor_sprite, frame, width, height, hot_x, hot_y);
		if (wanted == nullptr)
		{
			fail(m_failure_reason);
			return false;
		}
		if (wanted != m_current)
		{
			if (!SDL_SetCursor(wanted))
			{
				fail(SDL_GetError());
				return false;
			}
			m_current = wanted;
		}
		if (!m_shown)
		{
			SDL_ShowCursor();
			m_shown = true;
		}
		return true;
	}

	void hardware_cursor::hide()
	{
		if (m_shown)
		{
			SDL_HideCursor();
			m_shown = false;
		}
	}

	void hardware_cursor::release_cursors()
	{
		hide();
		if (!m_cursors.empty())
		{
			if (SDL_WasInit(SDL_INIT_VIDEO) != 0)
			{
				SDL_SetCursor(SDL_GetDefaultCursor());
			}
			m_current = nullptr;
			m_cursors.clear();
		}
	}

	void hardware_cursor::release()
	{
		release_cursors();
		m_failed = false;
	}

} // namespace hb::client
