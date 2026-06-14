#include "tile_art.h"

#include "shared/util/log.h"

#include <stb/stb_image.h>

#include <format>
#include <utility>

namespace hb::tools::mapedit
{

namespace
{

// Tile-sprite registry: base id + count -> pak, sprite index = id - base + sprite_base.
// Field-by-field from the original client's MakeTileSpr calls (Game.cpp:3482-3532),
// documented in docs/analysis/refined/asset-formats.md section 1.3.
struct registry_band
{
	int base;
	int count;
	const char* pak;
	int sprite_base; // first pak sprite index used by this band
};

constexpr registry_band registry[] = {
	{0, 32, "maptiles1", 0},
	{51, 1, "Structures1", 1},  // structure shadow slots loaded individually
	{55, 1, "Structures1", 5},
	{70, 27, "Sinside1", 0},
	{100, 46, "Trees1", 0},
	{150, 46, "TreeShadows", 0},
	{200, 10, "Objects1", 0},
	{211, 5, "Objects2", 0},
	{216, 4, "Objects3", 0},
	{220, 2, "objects4", 0},
	{223, 3, "Tile223-225", 0},
	{226, 4, "Tile226-229", 0},
	{230, 9, "Objects5", 0},
	{238, 4, "Objects6", 0},
	{242, 7, "Objects7", 0},
	{300, 15, "maptiles2", 0},
	{320, 10, "maptiles4", 0},
	{330, 19, "maptiles5", 0},
	{349, 4, "maptiles6", 0},
	{353, 9, "maptiles353-361", 0},
	{363, 4, "Tile363-366", 0},
	{367, 1, "Tile367-367", 0},
	{370, 12, "Tile370-381", 0},
	{382, 6, "Tile382-387", 0},
	{388, 15, "Tile388-402", 0},
	{403, 3, "Tile403-405", 0},
	{406, 16, "Tile406-421", 0},
	{422, 8, "Tile422-429", 0},
	{430, 14, "Tile430-443", 0},
	{444, 1, "Tile444-444", 0},
	{445, 17, "Tile445-461", 0},
	{462, 12, "Tile462-473", 0},
	{474, 5, "Tile474-478", 0},
	{479, 10, "Tile479-488", 0},
	{489, 34, "Tile489-522", 0},
	{523, 8, "Tile523-530", 0},
	{531, 10, "Tile531-540", 0},
	{541, 5, "Tile541-545", 0},
};

const registry_band* find_band(std::uint16_t tile_id)
{
	for (const registry_band& band : registry)
	{
		if (tile_id >= band.base && tile_id < band.base + band.count) return &band;
	}
	return nullptr;
}

constexpr std::size_t bytes_per_pixel = 4;

} // namespace

tile_art::tile_art(SDL_Renderer& renderer, std::filesystem::path sprites_directory)
	: m_renderer(renderer), m_sprites_directory(std::move(sprites_directory))
{
}

tile_art::~tile_art()
{
	for (auto& [id, sprite] : m_sprites)
	{
		if (sprite.opaque && sprite.opaque->texture != nullptr) SDL_DestroyTexture(sprite.opaque->texture);
		if (sprite.keyed && sprite.keyed->texture != nullptr) SDL_DestroyTexture(sprite.keyed->texture);
	}
}

tile_art::loaded_sprite* tile_art::load_sprite(std::uint16_t tile_id)
{
	const auto existing = m_sprites.find(tile_id);
	if (existing != m_sprites.end())
	{
		return existing->second.failed ? nullptr : &existing->second;
	}

	loaded_sprite& sprite = m_sprites[tile_id];
	sprite.failed = true; // cleared only on full success, so failures are cached too

	const registry_band* band = find_band(tile_id);
	if (band == nullptr)
	{
		// gaps exist in the original registry too (unknown ids drew nothing)
		log::debug("tile id {} has no registered art", tile_id);
		return nullptr;
	}

	const std::string pak_key = band->pak;
	auto pak_it = m_pak_cache.find(pak_key);
	if (pak_it == m_pak_cache.end())
	{
		const std::filesystem::path pak_path = m_sprites_directory / std::format("{}.pak", band->pak);
		try
		{
			pak_it = m_pak_cache.emplace(pak_key, hb::shared::pak::load(pak_path)).first;
		}
		catch (const std::exception& error)
		{
			log::warning("tile pak load failed: {}", error.what());
			m_pak_cache.emplace(pak_key, hb::shared::pak::pak_file{}); // cache the failure
			return nullptr;
		}
	}

	const hb::shared::pak::pak_file& pak = pak_it->second;
	const std::size_t sprite_index = static_cast<std::size_t>(tile_id - band->base + band->sprite_base);
	if (sprite_index >= pak.sprites.size() || pak.sprites[sprite_index].image_data.empty())
	{
		log::debug("tile id {}: sprite {} missing in {}", tile_id, sprite_index, band->pak);
		return nullptr;
	}

	const hb::shared::pak::sprite& source = pak.sprites[sprite_index];
	int width = 0, height = 0, channels = 0;
	stbi_uc* decoded = stbi_load_from_memory(source.image_data.data(),
	                                         static_cast<int>(source.image_data.size()),
	                                         &width, &height, &channels, 4);
	if (decoded == nullptr)
	{
		const char* reason = stbi_failure_reason();
		log::warning("tile id {}: sheet decode failed ({})", tile_id,
		             (reason != nullptr) ? reason : "unknown");
		return nullptr;
	}

	sprite.pixels.assign(decoded, decoded + static_cast<std::size_t>(width) * height * bytes_per_pixel);
	stbi_image_free(decoded);
	sprite.width = width;
	sprite.height = height;
	sprite.frames = source.frames;
	sprite.opaque_averages.assign(sprite.frames.size(), {});
	sprite.keyed_averages.assign(sprite.frames.size(), {});
	sprite.failed = false;
	return &sprite;
}

tile_art::sheet* tile_art::build_sheet(loaded_sprite& source, bool keyed)
{
	std::unique_ptr<sheet>& slot = keyed ? source.keyed : source.opaque;
	if (slot) return slot.get();

	std::vector<std::uint8_t> pixels = source.pixels;
	if (keyed && !pixels.empty())
	{
		// original engine rule: a sheet's colorkey is its first pixel (Sprite.cpp:80)
		const std::uint8_t key_r = pixels[0], key_g = pixels[1], key_b = pixels[2];
		for (std::size_t p = 0; p + 3 < pixels.size(); p += bytes_per_pixel)
		{
			if (pixels[p] == key_r && pixels[p + 1] == key_g && pixels[p + 2] == key_b)
			{
				pixels[p + 3] = 0;
			}
		}
	}

	SDL_Texture* texture = SDL_CreateTexture(&m_renderer, SDL_PIXELFORMAT_RGBA32,
	                                         SDL_TEXTUREACCESS_STATIC, source.width, source.height);
	if (texture == nullptr)
	{
		log::error("sheet texture creation failed: {}", SDL_GetError());
		return nullptr;
	}
	SDL_UpdateTexture(texture, nullptr, pixels.data(),
	                  source.width * static_cast<int>(bytes_per_pixel));
	SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_NEAREST);
	SDL_SetTextureBlendMode(texture, keyed ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);

	slot = std::make_unique<sheet>();
	slot->texture = texture;
	slot->frames = source.frames;
	slot->width = source.width;
	slot->height = source.height;
	return slot.get();
}

const tile_art::sheet* tile_art::get_sheet(std::uint16_t tile_id, bool keyed)
{
	loaded_sprite* sprite = load_sprite(tile_id);
	if (sprite == nullptr) return nullptr;
	return build_sheet(*sprite, keyed);
}

tile_color tile_art::average_color(std::uint16_t tile_id, std::uint16_t frame, bool keyed)
{
	loaded_sprite* sprite = load_sprite(tile_id);
	if (sprite == nullptr || sprite->frames.empty()) return {};
	const std::size_t frame_index = (frame < sprite->frames.size()) ? frame : 0;

	std::vector<tile_color>& cache = keyed ? sprite->keyed_averages : sprite->opaque_averages;
	if (cache[frame_index].valid) return cache[frame_index];

	const hb::shared::pak::sprite_frame& rect = sprite->frames[frame_index];
	const std::uint8_t key_r = sprite->pixels.empty() ? 0 : sprite->pixels[0];
	const std::uint8_t key_g = sprite->pixels.empty() ? 0 : sprite->pixels[1];
	const std::uint8_t key_b = sprite->pixels.empty() ? 0 : sprite->pixels[2];

	std::uint64_t sum_r = 0, sum_g = 0, sum_b = 0, samples = 0;
	for (int y = rect.y; y < rect.y + rect.height && y < sprite->height; ++y)
	{
		for (int x = rect.x; x < rect.x + rect.width && x < sprite->width; ++x)
		{
			const std::size_t offset =
				(static_cast<std::size_t>(y) * sprite->width + x) * bytes_per_pixel;
			const std::uint8_t r = sprite->pixels[offset];
			const std::uint8_t g = sprite->pixels[offset + 1];
			const std::uint8_t b = sprite->pixels[offset + 2];
			if (keyed && r == key_r && g == key_g && b == key_b) continue;
			sum_r += r;
			sum_g += g;
			sum_b += b;
			++samples;
		}
	}

	tile_color color;
	if (samples > 0)
	{
		color.r = static_cast<std::uint8_t>(sum_r / samples);
		color.g = static_cast<std::uint8_t>(sum_g / samples);
		color.b = static_cast<std::uint8_t>(sum_b / samples);
		color.valid = true;
	}
	cache[frame_index] = color;
	return color;
}

} // namespace hb::tools::mapedit
