#pragma once

#include "renderer.h"
#include "window.h"

#include <vector>

struct SDL_Renderer;
struct SDL_Texture;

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
	void begin_world_layer(int view_width, int view_height) override;
	void end_world_layer(float offset_x, float offset_y) override;

	[[nodiscard]] std::unique_ptr<texture> create_texture(const std::uint8_t* rgba_pixels,
	                                                      int width, int height) override;
	void draw(const texture& source_texture, const rect& source, int dest_x, int dest_y) override;
	void draw_scaled(const texture& source_texture, const rect& source, const rect& dest) override;
	void draw_tinted(const texture& source_texture, const rect& source, int dest_x, int dest_y,
	                 const color& tint) override;
	void fill_rect(const rect& area, const color& fill) override;
	void push_clip(const rect& area) override;
	void pop_clip() override;

#ifdef DEF_CLAUDE_TESTING
	bool save_screenshot(const std::filesystem::path& output_path) override;
	void set_render_scale(float scale_x, float scale_y) override;
#endif

	[[nodiscard]] std::string_view get_backend_name() const override;

private:
	SDL_Renderer* m_renderer = nullptr;
	std::vector<rect> m_clip_stack;
	// off-screen world layer for sub-pixel smooth scrolling: lazily created at the view size + margin,
	// recreated if the view size changes. begin_world_layer redirects drawing here; end_world_layer
	// composites it to the window shifted by the sub-pixel remainder.
	SDL_Texture* m_world_target = nullptr;
	int m_world_target_w = 0;
	int m_world_target_h = 0;
};

} // namespace hb::client
