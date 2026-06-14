#include "canvas.h"

#include "shared/util/log.h"

#include <algorithm>
#include <cmath>

namespace hb::tools::mapedit
{

namespace
{

constexpr double min_zoom = 1.0 / 32.0; // one screen pixel per tile
constexpr double max_zoom = 4.0;        // 128 screen pixels per tile
constexpr double wheel_zoom_factor = 1.2;

constexpr std::size_t bytes_per_pixel = 4;

struct rgba
{
	std::uint8_t r, g, b, a;
};

constexpr rgba attribute_none = {0, 0, 0, 0};
constexpr rgba attribute_blocked = {220, 40, 40, 110};
constexpr rgba attribute_teleport = {0, 230, 230, 230};
constexpr rgba attribute_farm = {60, 220, 60, 110};
constexpr rgba overview_missing_art = {40, 40, 48, 255};

SDL_Texture* create_static_texture(SDL_Renderer& renderer, int width, int height,
                                   const std::vector<std::uint8_t>& pixels, bool blend)
{
	SDL_Texture* texture = SDL_CreateTexture(&renderer, SDL_PIXELFORMAT_RGBA32,
	                                         SDL_TEXTUREACCESS_STATIC, width, height);
	if (texture == nullptr)
	{
		log::error("canvas texture creation failed: {}", SDL_GetError());
		return nullptr;
	}
	SDL_UpdateTexture(texture, nullptr, pixels.data(), width * static_cast<int>(bytes_per_pixel));
	SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_NEAREST);
	SDL_SetTextureBlendMode(texture, blend ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
	return texture;
}

} // namespace

canvas::canvas(SDL_Renderer& renderer) : m_renderer(renderer)
{
}

canvas::~canvas()
{
	clear();
}

placement& canvas::add(amd_map&& map, tile_art& art, int tile_x, int tile_y)
{
	auto placed = std::make_unique<placement>();
	placed->map = std::move(map);
	placed->tile_x = tile_x;
	placed->tile_y = tile_y;

	const amd_map& data = placed->map;
	const std::size_t tile_count = static_cast<std::size_t>(data.width) * data.height;

	// overview: one pixel per tile - floor average only (objects are stripped from the
	// composed world by design; user directive 2026-06-12)
	std::vector<std::uint8_t> overview_pixels(tile_count * bytes_per_pixel);
	std::vector<std::uint8_t> attribute_pixels(tile_count * bytes_per_pixel);
	for (std::size_t i = 0; i < tile_count; ++i)
	{
		const tile_color color = art.average_color(data.floor_id[i], data.floor_frame[i], false);
		const std::size_t offset = i * bytes_per_pixel;
		if (color.valid)
		{
			overview_pixels[offset] = color.r;
			overview_pixels[offset + 1] = color.g;
			overview_pixels[offset + 2] = color.b;
		}
		else
		{
			overview_pixels[offset] = overview_missing_art.r;
			overview_pixels[offset + 1] = overview_missing_art.g;
			overview_pixels[offset + 2] = overview_missing_art.b;
		}
		overview_pixels[offset + 3] = 255;

		rgba tint = attribute_none;
		const std::uint8_t attribute = data.attributes[i];
		if ((attribute & tile_attribute::blocked) != 0) tint = attribute_blocked;
		else if ((attribute & tile_attribute::teleport) != 0) tint = attribute_teleport;
		else if ((attribute & tile_attribute::farm) != 0) tint = attribute_farm;
		attribute_pixels[offset] = tint.r;
		attribute_pixels[offset + 1] = tint.g;
		attribute_pixels[offset + 2] = tint.b;
		attribute_pixels[offset + 3] = tint.a;
	}

	placed->overview = create_static_texture(m_renderer, data.width, data.height, overview_pixels, false);
	placed->attribute_overlay =
		create_static_texture(m_renderer, data.width, data.height, attribute_pixels, true);

	m_placements.push_back(std::move(placed));
	return *m_placements.back();
}

void canvas::remove(const placement* target)
{
	const auto it = std::ranges::find_if(m_placements,
	                                     [target](const auto& placed) { return placed.get() == target; });
	if (it == m_placements.end()) return;
	if ((*it)->overview != nullptr) SDL_DestroyTexture((*it)->overview);
	if ((*it)->attribute_overlay != nullptr) SDL_DestroyTexture((*it)->attribute_overlay);
	m_placements.erase(it);
}

void canvas::clear()
{
	for (const auto& placed : m_placements)
	{
		if (placed->overview != nullptr) SDL_DestroyTexture(placed->overview);
		if (placed->attribute_overlay != nullptr) SDL_DestroyTexture(placed->attribute_overlay);
	}
	m_placements.clear();
}

placement* canvas::find(const std::string& map_name)
{
	for (const auto& placed : m_placements)
	{
		if (placed->map.name == map_name) return placed.get();
	}
	return nullptr;
}

std::optional<tile_rect> canvas::bounding_box() const
{
	if (m_placements.empty()) return std::nullopt;
	int min_x = m_placements.front()->tile_x, min_y = m_placements.front()->tile_y;
	int max_x = min_x, max_y = min_y;
	for (const auto& placed : m_placements)
	{
		min_x = std::min(min_x, placed->tile_x);
		min_y = std::min(min_y, placed->tile_y);
		max_x = std::max(max_x, placed->tile_x + placed->map.width);
		max_y = std::max(max_y, placed->tile_y + placed->map.height);
	}
	return tile_rect{min_x, min_y, max_x - min_x, max_y - min_y};
}

placement* canvas::pick(int world_tile_x, int world_tile_y)
{
	// reverse order: the placement drawn last sits on top
	for (auto it = m_placements.rbegin(); it != m_placements.rend(); ++it)
	{
		placement& placed = **it;
		if (world_tile_x >= placed.tile_x && world_tile_x < placed.tile_x + placed.map.width &&
		    world_tile_y >= placed.tile_y && world_tile_y < placed.tile_y + placed.map.height)
		{
			return &placed;
		}
	}
	return nullptr;
}

void canvas::set_viewport_center(double world_pixel_x, double world_pixel_y)
{
	m_center_x = world_pixel_x;
	m_center_y = world_pixel_y;
}

void canvas::set_zoom(double zoom)
{
	m_zoom = std::clamp(zoom, min_zoom, max_zoom);
}

void canvas::pan_by_screen_delta(float delta_x, float delta_y)
{
	m_center_x -= delta_x / m_zoom;
	m_center_y -= delta_y / m_zoom;
}

void canvas::zoom_at(float screen_x, float screen_y, float wheel_steps,
                     int viewport_width, int viewport_height)
{
	double anchor_x = 0.0, anchor_y = 0.0;
	screen_to_world(screen_x, screen_y, viewport_width, viewport_height, anchor_x, anchor_y);

	m_zoom = std::clamp(m_zoom * std::pow(wheel_zoom_factor, static_cast<double>(wheel_steps)),
	                    min_zoom, max_zoom);

	// keep the world point under the cursor stationary while zooming
	m_center_x = anchor_x - (screen_x - viewport_width / 2.0) / m_zoom;
	m_center_y = anchor_y - (screen_y - viewport_height / 2.0) / m_zoom;
}

void canvas::frame_all(int viewport_width, int viewport_height)
{
	if (m_placements.empty()) return;

	int min_x = m_placements.front()->tile_x, min_y = m_placements.front()->tile_y;
	int max_x = min_x, max_y = min_y;
	for (const auto& placed : m_placements)
	{
		min_x = std::min(min_x, placed->tile_x);
		min_y = std::min(min_y, placed->tile_y);
		max_x = std::max(max_x, placed->tile_x + placed->map.width);
		max_y = std::max(max_y, placed->tile_y + placed->map.height);
	}

	const double world_width = static_cast<double>(max_x - min_x) * tile_pixels;
	const double world_height = static_cast<double>(max_y - min_y) * tile_pixels;
	constexpr double fit_margin = 1.1;
	m_zoom = std::clamp(std::min(viewport_width / (world_width * fit_margin),
	                             viewport_height / (world_height * fit_margin)),
	                    min_zoom, max_zoom);
	m_center_x = (min_x + max_x) / 2.0 * tile_pixels;
	m_center_y = (min_y + max_y) / 2.0 * tile_pixels;
}

void canvas::screen_to_world(float screen_x, float screen_y, int viewport_width,
                             int viewport_height, double& world_x, double& world_y) const
{
	world_x = m_center_x + (screen_x - viewport_width / 2.0) / m_zoom;
	world_y = m_center_y + (screen_y - viewport_height / 2.0) / m_zoom;
}

void canvas::world_to_screen(double world_x, double world_y, int viewport_width,
                             int viewport_height, float& screen_x, float& screen_y) const
{
	screen_x = static_cast<float>((world_x - m_center_x) * m_zoom + viewport_width / 2.0);
	screen_y = static_cast<float>((world_y - m_center_y) * m_zoom + viewport_height / 2.0);
}

hover_info canvas::hover_at(float screen_x, float screen_y, int viewport_width, int viewport_height)
{
	double world_x = 0.0, world_y = 0.0;
	screen_to_world(screen_x, screen_y, viewport_width, viewport_height, world_x, world_y);

	hover_info info;
	info.world_tile_x = static_cast<int>(std::floor(world_x / tile_pixels));
	info.world_tile_y = static_cast<int>(std::floor(world_y / tile_pixels));
	info.over = pick(info.world_tile_x, info.world_tile_y);
	if (info.over != nullptr)
	{
		info.local_x = info.world_tile_x - info.over->tile_x;
		info.local_y = info.world_tile_y - info.over->tile_y;
	}
	return info;
}

SDL_FRect canvas::placement_screen_rect(const placement& placed,
                                        int viewport_width, int viewport_height) const
{
	return zone_screen_rect({placed.tile_x, placed.tile_y, placed.map.width, placed.map.height},
	                        viewport_width, viewport_height);
}

SDL_FRect canvas::zone_screen_rect(const tile_rect& zone,
                                   int viewport_width, int viewport_height) const
{
	float left = 0.0f, top = 0.0f;
	world_to_screen(static_cast<double>(zone.x) * tile_pixels,
	                static_cast<double>(zone.y) * tile_pixels,
	                viewport_width, viewport_height, left, top);
	return SDL_FRect{left, top,
	                 static_cast<float>(zone.width * tile_pixels * m_zoom),
	                 static_cast<float>(zone.height * tile_pixels * m_zoom)};
}

void canvas::render_region_tiles(const override_region& region, tile_art& art,
                                 int viewport_width, int viewport_height)
{
	double world_left = 0.0, world_top = 0.0, world_right = 0.0, world_bottom = 0.0;
	screen_to_world(0.0f, 0.0f, viewport_width, viewport_height, world_left, world_top);
	screen_to_world(static_cast<float>(viewport_width), static_cast<float>(viewport_height),
	                viewport_width, viewport_height, world_right, world_bottom);

	const tile_rect visible{static_cast<int>(std::floor(world_left / tile_pixels)),
	                        static_cast<int>(std::floor(world_top / tile_pixels)),
	                        static_cast<int>(std::ceil((world_right - world_left) / tile_pixels)) + 1,
	                        static_cast<int>(std::ceil((world_bottom - world_top) / tile_pixels)) + 1};
	const tile_rect clipped = tile_rect::intersect(region.zone, visible);
	if (clipped.empty()) return;

	const float tile_screen_size = static_cast<float>(tile_pixels * m_zoom);
	for (int y = clipped.y; y < clipped.y + clipped.height; ++y)
	{
		for (int x = clipped.x; x < clipped.x + clipped.width; ++x)
		{
			const std::size_t i = region.zone.index(x, y);
			if (region.tiles[i] == pattern_db::no_tile) continue;
			// region.tiles holds packed (id,frame) keys resolved by the app before render
			const auto floor_id = static_cast<std::uint16_t>(region.display_keys[i] >> 16);
			const auto frame_value = static_cast<std::uint16_t>(region.display_keys[i] & 0xffff);
			const tile_art::sheet* sheet = art.get_sheet(floor_id, false);
			if (sheet == nullptr || sheet->texture == nullptr || sheet->frames.empty()) continue;
			const std::size_t frame_index =
				(frame_value < sheet->frames.size()) ? frame_value : 0;
			const hb::shared::pak::sprite_frame& frame = sheet->frames[frame_index];
			const SDL_FRect source{static_cast<float>(frame.x), static_cast<float>(frame.y),
			                       static_cast<float>(frame.width), static_cast<float>(frame.height)};
			float screen_x = 0.0f, screen_y = 0.0f;
			world_to_screen(static_cast<double>(x) * tile_pixels,
			                static_cast<double>(y) * tile_pixels,
			                viewport_width, viewport_height, screen_x, screen_y);
			const SDL_FRect destination{screen_x, screen_y, tile_screen_size, tile_screen_size};
			SDL_RenderTexture(&m_renderer, sheet->texture, &source, &destination);
		}
	}
}

void canvas::render_placement_tiles(const placement& placed, tile_art& art,
                                    int viewport_width, int viewport_height)
{
	// visible tile range of this placement, in local tile coordinates
	double world_left = 0.0, world_top = 0.0, world_right = 0.0, world_bottom = 0.0;
	screen_to_world(0.0f, 0.0f, viewport_width, viewport_height, world_left, world_top);
	screen_to_world(static_cast<float>(viewport_width), static_cast<float>(viewport_height),
	                viewport_width, viewport_height, world_right, world_bottom);

	const amd_map& data = placed.map;
	const auto clamp_local_x = [&data](int value) { return std::clamp(value, 0, data.width); };
	const auto clamp_local_y = [&data](int value) { return std::clamp(value, 0, data.height); };

	const int first_x = clamp_local_x(static_cast<int>(std::floor(world_left / tile_pixels)) - placed.tile_x);
	const int first_y = clamp_local_y(static_cast<int>(std::floor(world_top / tile_pixels)) - placed.tile_y);
	const int last_x = clamp_local_x(static_cast<int>(std::ceil(world_right / tile_pixels)) - placed.tile_x + 1);
	const int last_y = clamp_local_y(static_cast<int>(std::ceil(world_bottom / tile_pixels)) - placed.tile_y + 1);
	if (first_x >= last_x || first_y >= last_y) return;

	const float tile_screen_size = static_cast<float>(tile_pixels * m_zoom);

	// floor pass
	for (int y = first_y; y < last_y; ++y)
	{
		for (int x = first_x; x < last_x; ++x)
		{
			const std::size_t i = data.index(x, y);
			const tile_art::sheet* sheet = art.get_sheet(data.floor_id[i], false);
			if (sheet == nullptr || sheet->texture == nullptr || sheet->frames.empty()) continue;

			const std::size_t frame_index =
				(data.floor_frame[i] < sheet->frames.size()) ? data.floor_frame[i] : 0;
			const hb::shared::pak::sprite_frame& frame = sheet->frames[frame_index];
			const SDL_FRect source{static_cast<float>(frame.x), static_cast<float>(frame.y),
			                       static_cast<float>(frame.width), static_cast<float>(frame.height)};
			float screen_x = 0.0f, screen_y = 0.0f;
			world_to_screen(static_cast<double>(placed.tile_x + x) * tile_pixels,
			                static_cast<double>(placed.tile_y + y) * tile_pixels,
			                viewport_width, viewport_height, screen_x, screen_y);
			const SDL_FRect destination{screen_x, screen_y, tile_screen_size, tile_screen_size};
			SDL_RenderTexture(&m_renderer, sheet->texture, &source, &destination);
		}
	}

	// no object pass: objects are stripped from the composed world by design
	// (user directive 2026-06-12); the object planes stay in amd_map for provenance only
}

void canvas::render_placement_overview(const placement& placed,
                                       int viewport_width, int viewport_height)
{
	if (placed.overview == nullptr) return;
	const SDL_FRect destination = placement_screen_rect(placed, viewport_width, viewport_height);
	SDL_RenderTexture(&m_renderer, placed.overview, nullptr, &destination);
}

void canvas::render(tile_art& art, const override_store* overrides, const view_options& options,
                    const placement* selected, int viewport_width, int viewport_height)
{
	const bool true_tiles = (tile_pixels * m_zoom) >= true_tile_threshold_pixels;

	for (const auto& placed : m_placements)
	{
		if (true_tiles)
		{
			render_placement_tiles(*placed, art, viewport_width, viewport_height);
		}
		else
		{
			render_placement_overview(*placed, viewport_width, viewport_height);
		}
	}

	// synthesized tiles draw over the originals they replace (fill first, seams after)
	if (overrides != nullptr)
	{
		for (const override_region& region : overrides->regions())
		{
			if (region.state != region_state::solved) continue;
			if (true_tiles)
			{
				render_region_tiles(region, art, viewport_width, viewport_height);
			}
			else if (region.overview != nullptr)
			{
				const SDL_FRect destination =
					zone_screen_rect(region.zone, viewport_width, viewport_height);
				SDL_RenderTexture(&m_renderer, region.overview, nullptr, &destination);
			}
		}
	}

	if (options.show_attributes)
	{
		for (const auto& placed : m_placements)
		{
			if (placed->attribute_overlay == nullptr) continue;
			const SDL_FRect destination =
				placement_screen_rect(*placed, viewport_width, viewport_height);
			SDL_RenderTexture(&m_renderer, placed->attribute_overlay, nullptr, &destination);
		}
	}

	if (overrides != nullptr && options.show_overrides)
	{
		for (const override_region& region : overrides->regions())
		{
			if (region.highlight != nullptr)
			{
				const SDL_FRect destination =
					zone_screen_rect(region.zone, viewport_width, viewport_height);
				SDL_RenderTexture(&m_renderer, region.highlight, nullptr, &destination);
			}
			if (region.state == region_state::failed)
			{
				const SDL_FRect outline =
					zone_screen_rect(region.zone, viewport_width, viewport_height);
				SDL_SetRenderDrawColor(&m_renderer, 255, 60, 60, 255);
				SDL_RenderRect(&m_renderer, &outline);
			}
		}
	}

	if (options.show_placement_borders)
	{
		for (const auto& placed : m_placements)
		{
			const SDL_FRect rect = placement_screen_rect(*placed, viewport_width, viewport_height);
			if (placed.get() == selected)
			{
				SDL_SetRenderDrawColor(&m_renderer, 255, 220, 0, 255);
			}
			else
			{
				SDL_SetRenderDrawColor(&m_renderer, 255, 255, 255, 90);
			}
			SDL_RenderRect(&m_renderer, &rect);
		}
	}
}

} // namespace hb::tools::mapedit
