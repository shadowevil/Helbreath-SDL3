#include "window.h"

#include <SDL3/SDL.h>

#include <format>
#include <stdexcept>

namespace hb::client
{

window::window(const std::string& title, int width, int height)
{
	if (!SDL_Init(SDL_INIT_VIDEO))
	{
		throw std::runtime_error(std::format("SDL_Init failed: {}", SDL_GetError()));
	}

	m_window = SDL_CreateWindow(title.c_str(), width, height, 0);
	if (m_window == nullptr)
	{
		SDL_Quit();
		throw std::runtime_error(std::format("SDL_CreateWindow failed: {}", SDL_GetError()));
	}
}

window::~window()
{
	SDL_DestroyWindow(m_window);
	SDL_Quit();
}

void window::poll_events(std::vector<event>& out_events)
{
	SDL_Event sdl_event;
	while (SDL_PollEvent(&sdl_event))
	{
		switch (sdl_event.type)
		{
		case SDL_EVENT_QUIT:
			out_events.push_back(event{event_type::quit});
			break;
		default:
			break;
		}
	}
}

} // namespace hb::client
