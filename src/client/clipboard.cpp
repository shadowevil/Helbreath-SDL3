#include "clipboard.h"

#include <SDL3/SDL.h>

namespace hb::client::clipboard
{

	std::string get_text()
	{
		char* native = SDL_GetClipboardText();
		if (native == nullptr)
		{
			return {};
		}
		std::string text(native);
		SDL_free(native);
		return text;
	}

	void set_text(const std::string& text)
	{
		SDL_SetClipboardText(text.c_str());
	}

} // namespace hb::client::clipboard
