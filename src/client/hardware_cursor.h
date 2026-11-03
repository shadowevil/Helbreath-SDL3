#pragma once

#include "sprite.h"

#include <SDL3/SDL.h>

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

namespace hb::client
{

	// The game cursor as an operating-system cursor (HB-0835): the OS draws it at the monitor's refresh rate, whatever
	// the game's frame rate. One SDL cursor per frame, built at the pixel size the software draw would use and rebuilt
	// when that size changes. A failed build turns the whole feature off for the session (the software cursor stays).
	class hardware_cursor
	{
	public:
		// Shows `frame` of `cursor_sprite` as the OS cursor, `width` x `height` pixels with the hotspot (hot_x, hot_y)
		// inside it. False = the OS cursor could not be made: the caller draws the software cursor instead.
		[[nodiscard]] bool show(sprite& cursor_sprite, std::size_t frame, int width, int height, int hot_x, int hot_y);

		// Hides the OS cursor (a passive screen); the built cursors stay, so coming back costs no bake.
		void hide();

		// The feature is switched off: hides the OS cursor, frees the built cursors and clears a failure, so a later
		// off -> on retries.
		void release();

		[[nodiscard]] bool failed() const
		{
			return m_failed;
		}

	private:
		struct cursor_deleter
		{
			// SDL_Quit already freed every cursor, so a deleter that runs after it (an exit that skipped
			// close_network) must not touch them
			void operator()(SDL_Cursor* cursor) const
			{
				if (SDL_WasInit(SDL_INIT_VIDEO) != 0)
				{
					SDL_DestroyCursor(cursor);
				}
			}
		};

		struct built_cursor
		{
			std::unique_ptr<SDL_Cursor, cursor_deleter> cursor;
			int width = 0;
			int height = 0;
			int hot_x = 0;
			int hot_y = 0;
		};

		// the cursor is built or rebuilt when `width` x `height` or the hotspot differ from the cached one
		[[nodiscard]] SDL_Cursor* cursor_for(sprite& cursor_sprite, std::size_t frame, int width, int height, int hot_x,
		                                     int hot_y);
		void fail(std::string_view reason);
		void release_cursors(); // hide and free, keeping a failure latched

		static constexpr int rgba_bytes_per_pixel = 4;

		std::unordered_map<std::size_t, built_cursor> m_cursors;
		SDL_Cursor* m_current = nullptr; // the cursor last handed to SDL_SetCursor (owned by m_cursors)
		bool m_shown = false;
		bool m_failed = false;
		std::string m_failure_reason; // why cursor_for returned nullptr: a copy, since SDL_GetError's buffer is reused
	};

} // namespace hb::client
