#include "override.h"

#include "shared/util/log.h"

#include <algorithm>

namespace hb::tools::mapedit
{

namespace
{

constexpr std::size_t bytes_per_pixel = 4;

struct rgba
{
	std::uint8_t r, g, b, a;
};

constexpr rgba highlight_override = {255, 220, 0, 70};   // yellow: synthesized tiles
constexpr rgba highlight_failed = {255, 50, 50, 80};     // red: zone could not solve
constexpr rgba overview_missing_art = {60, 60, 70, 255};

SDL_Texture* texture_from_pixels(SDL_Renderer& renderer, int width, int height,
                                 const std::vector<std::uint8_t>& pixels)
{
	SDL_Texture* texture = SDL_CreateTexture(&renderer, SDL_PIXELFORMAT_RGBA32,
	                                         SDL_TEXTUREACCESS_STATIC, width, height);
	if (texture == nullptr)
	{
		log::error("override texture creation failed: {}", SDL_GetError());
		return nullptr;
	}
	SDL_UpdateTexture(texture, nullptr, pixels.data(), width * static_cast<int>(bytes_per_pixel));
	SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_NEAREST);
	SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
	return texture;
}

} // namespace

tile_rect tile_rect::intersect(const tile_rect& a, const tile_rect& b)
{
	const int left = std::max(a.x, b.x);
	const int top = std::max(a.y, b.y);
	const int right = std::min(a.x + a.width, b.x + b.width);
	const int bottom = std::min(a.y + a.height, b.y + b.height);
	return {left, top, right - left, bottom - top};
}

override_store::~override_store()
{
	clear();
}

std::optional<override_store::tile_view> override_store::at(int world_x, int world_y) const
{
	for (auto it = m_regions.rbegin(); it != m_regions.rend(); ++it)
	{
		if (it->state != region_state::solved) continue;
		if (!it->zone.contains(world_x, world_y)) continue;
		const std::size_t i = it->zone.index(world_x, world_y);
		if (it->tiles[i] == pattern_db::no_tile) continue;
		return tile_view{it->tiles[i], it->attributes[i], &*it};
	}
	return std::nullopt;
}

void override_store::clear()
{
	for (override_region& region : m_regions) destroy_textures(region);
	m_regions.clear();
}

void override_store::build_textures(override_region& region, SDL_Renderer& renderer, tile_art& art)
{
	destroy_textures(region);
	if (region.zone.empty()) return;

	const std::size_t tile_count = static_cast<std::size_t>(region.zone.width) * region.zone.height;
	std::vector<std::uint8_t> overview_pixels(tile_count * bytes_per_pixel, 0);
	std::vector<std::uint8_t> highlight_pixels(tile_count * bytes_per_pixel, 0);
	bool any_tiles = false;

	for (std::size_t i = 0; i < tile_count; ++i)
	{
		if (region.state == region_state::failed)
		{
			// failed zones carry no tiles; tint the whole zone red so the problem is visible
			highlight_pixels[i * bytes_per_pixel] = highlight_failed.r;
			highlight_pixels[i * bytes_per_pixel + 1] = highlight_failed.g;
			highlight_pixels[i * bytes_per_pixel + 2] = highlight_failed.b;
			highlight_pixels[i * bytes_per_pixel + 3] = highlight_failed.a;
			continue;
		}
		if (i >= region.tiles.size() || region.tiles[i] == pattern_db::no_tile) continue;

		any_tiles = true;
		highlight_pixels[i * bytes_per_pixel] = highlight_override.r;
		highlight_pixels[i * bytes_per_pixel + 1] = highlight_override.g;
		highlight_pixels[i * bytes_per_pixel + 2] = highlight_override.b;
		highlight_pixels[i * bytes_per_pixel + 3] = highlight_override.a;

		const pattern_db::tile_key key = region.display_keys[i];
		const auto floor_id = static_cast<std::uint16_t>(key >> 16);
		const auto frame = static_cast<std::uint16_t>(key & 0xffff);
		const tile_color color = art.average_color(floor_id, frame, false);
		overview_pixels[i * bytes_per_pixel] = color.valid ? color.r : overview_missing_art.r;
		overview_pixels[i * bytes_per_pixel + 1] = color.valid ? color.g : overview_missing_art.g;
		overview_pixels[i * bytes_per_pixel + 2] = color.valid ? color.b : overview_missing_art.b;
		overview_pixels[i * bytes_per_pixel + 3] = 255;
	}

	region.highlight = texture_from_pixels(renderer, region.zone.width, region.zone.height,
	                                       highlight_pixels);
	if (any_tiles)
	{
		region.overview = texture_from_pixels(renderer, region.zone.width, region.zone.height,
		                                      overview_pixels);
	}
}

void override_store::destroy_textures(override_region& region)
{
	if (region.overview != nullptr)
	{
		SDL_DestroyTexture(region.overview);
		region.overview = nullptr;
	}
	if (region.highlight != nullptr)
	{
		SDL_DestroyTexture(region.highlight);
		region.highlight = nullptr;
	}
}

} // namespace hb::tools::mapedit
