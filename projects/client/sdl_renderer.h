#pragma once

#include "renderer.h"
#include "window.h"

#include <vector>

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

	[[nodiscard]] std::unique_ptr<texture> create_texture(const std::uint8_t* rgba_pixels,
	                                                      int width, int height) override;
	void draw(const texture& source_texture, const rect& source, int dest_x, int dest_y) override;
	void draw_tinted(const texture& source_texture, const rect& source, int dest_x, int dest_y,
	                 const color& tint) override;
	void fill_rect(const rect& area, const color& fill) override;
	void push_clip(const rect& area) override;
	void pop_clip() override;

#ifdef DEF_CLAUDE_TESTING
	bool save_screenshot(const std::filesystem::path& output_path) override;
#endif

	[[nodiscard]] std::string_view get_backend_name() const override;

private:
	SDL_Renderer* m_renderer = nullptr;
	std::vector<rect> m_clip_stack;
};

} // namespace hb::client
