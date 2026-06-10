#pragma once

#include "renderer.h"
#include "window.h"

struct SDL_Renderer;

namespace hb::client
{

class sdl_renderer final : public renderer
{
public:
	explicit sdl_renderer(window& target);
	~sdl_renderer() override;

	sdl_renderer(const sdl_renderer&) = delete;
	sdl_renderer& operator=(const sdl_renderer&) = delete;

	void clear(const color& clear_color) override;
	void present() override;

	[[nodiscard]] std::string_view get_backend_name() const override;

private:
	SDL_Renderer* m_renderer = nullptr;
};

} // namespace hb::client
