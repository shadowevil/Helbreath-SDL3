#include "sdl_renderer.h"

#include <SDL3/SDL.h>

#include <format>
#include <stdexcept>

namespace hb::client
{

sdl_renderer::sdl_renderer(window& target)
{
	m_renderer = SDL_CreateRenderer(target.get_native_handle(), nullptr);
	if (m_renderer == nullptr)
	{
		throw std::runtime_error(std::format("SDL_CreateRenderer failed: {}", SDL_GetError()));
	}
}

sdl_renderer::~sdl_renderer()
{
	SDL_DestroyRenderer(m_renderer);
}

void sdl_renderer::clear(const color& clear_color)
{
	SDL_SetRenderDrawColor(m_renderer, clear_color.r, clear_color.g, clear_color.b, clear_color.a);
	SDL_RenderClear(m_renderer);
}

void sdl_renderer::present()
{
	SDL_RenderPresent(m_renderer);
}

std::string_view sdl_renderer::get_backend_name() const
{
	return SDL_GetRendererName(m_renderer);
}

} // namespace hb::client
