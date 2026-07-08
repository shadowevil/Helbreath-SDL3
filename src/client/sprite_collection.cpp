#include "sprite_collection.h"

#include "asset_archives.h"

#include "shared/util/log.h"

#include <stb/stb_image.h>

#include <cmath>
#include <format>
#include <utility>

namespace hb::client
{
namespace
{

// One shared fallback: every missing slot resolves here; drawing it is a no-op.
sprite& get_empty_sprite()
{
	static sprite empty;
	return empty;
}

} // namespace

sprite_collection::sprite_collection(std::string name)
	: m_name(std::move(name))
{
}

sprite& sprite_collection::operator[](std::size_t index)
{
	if (index < m_slots.size() && m_slots[index] != nullptr)
	{
		return *m_slots[index];
	}
	if (m_reported.insert(index).second)
	{
		log::warning("sprite collection '{}': index {} is not loaded (size {}) - using empty fallback",
		             m_name, index, m_slots.size());
	}
	return get_empty_sprite();
}

bool sprite_collection::load_pak(renderer& target, const std::filesystem::path& pak_path,
                                 std::size_t first_slot, bool smooth, float render_density)
{
	try
	{
		const hb::shared::pak::pak_file pak = hb::shared::pak::load(pak_path);
		const std::string pak_name = pak_path.stem().string();
		for (std::size_t i = 0; i < pak.sprites.size(); ++i)
		{
			const hb::shared::pak::sprite& source = pak.sprites[i];

			int width = 0, height = 0, channels = 0;
			stbi_uc* pixels = stbi_load_from_memory(source.image_data.data(),
			                                        static_cast<int>(source.image_data.size()),
			                                        &width, &height, &channels, 4);
			if (pixels == nullptr)
			{
				log::error("sprite collection '{}': {}[{}] image decode failed: {}", m_name,
				           pak_name, i, stbi_failure_reason());
				return false;
			}
			// an HD sheet (baked denser than its on-screen size) samples LINEAR so its art scales cleanly;
			// native pixel-art sheets stay NEAREST. Caller's `smooth` forces LINEAR too.
			const bool use_smooth = smooth || render_density != 1.0f;
			std::unique_ptr<texture> sheet = target.create_texture(pixels, width, height, use_smooth);
			stbi_image_free(pixels);

			// the pak is resolution-agnostic (atlas sizes only); derive each frame's on-screen (design)
			// size here as atlas / render_density - the single place the client maps HD art onto 640x480
			std::vector<hb::shared::pak::sprite_frame> frames = source.frames;
			if (render_density != 1.0f)
			{
				for (hb::shared::pak::sprite_frame& f : frames)
				{
					f.design_width = static_cast<std::uint16_t>(std::lround(f.width / render_density));
					f.design_height = static_cast<std::uint16_t>(std::lround(f.height / render_density));
				}
			}
			set(first_slot + i, std::make_unique<sprite>(std::format("{}[{}]", pak_name, i),
			                                             std::move(sheet), std::move(frames)));
		}
		log::info("sprite collection '{}': loaded {} sprite(s) from {}", m_name,
		          pak.sprites.size(), pak_name);
		return true;
	}
	catch (const std::exception& error)
	{
		log::error("sprite collection '{}': failed to load {}: {}", m_name, pak_path.string(),
		           error.what());
		return false;
	}
}

bool sprite_collection::load_group(renderer& target, const asset_archives& archives,
                                   std::string_view prefix, std::size_t first_slot, bool smooth,
                                   float render_density)
{
	std::vector<loaded_sprite> sprites = archives.load_group(prefix);
	if (sprites.empty())
	{
		log::error("sprite collection '{}': no sprites under '{}'", m_name, prefix);
		return false;
	}
	std::size_t loaded = 0;
	for (std::size_t i = 0; i < sprites.size(); ++i)
	{
		loaded_sprite& source = sprites[i];
		if (source.empty())
		{
			continue; // a converter-skipped slot: leave it as the empty fallback, index preserved
		}
		// an HD sheet (baked denser than its on-screen size) samples LINEAR; native pixel-art stays
		// NEAREST. The caller's smooth flag forces LINEAR too (full-screen backdrops).
		const bool use_smooth = smooth || render_density != 1.0f;
		std::unique_ptr<texture> sheet =
			target.create_texture(source.rgba.data(), source.width, source.height, use_smooth);

		// derive each frame's on-screen (design) size as atlas / render_density - the single place the
		// client maps HD art onto 640x480 (identical to load_pak; the archive stays resolution-agnostic).
		if (render_density != 1.0f)
		{
			for (hb::shared::pak::sprite_frame& f : source.frames)
			{
				f.design_width = static_cast<std::uint16_t>(std::lround(f.width / render_density));
				f.design_height = static_cast<std::uint16_t>(std::lround(f.height / render_density));
			}
		}
		set(first_slot + i, std::make_unique<sprite>(std::format("{}[{}]", prefix, i),
		                                             std::move(sheet), std::move(source.frames)));
		++loaded;
	}
	log::info("sprite collection '{}': loaded {} sprite(s) from '{}'", m_name, loaded, prefix);
	return true;
}

void sprite_collection::set(std::size_t index, std::unique_ptr<sprite> loaded)
{
	if (index >= m_slots.size())
	{
		m_slots.resize(index + 1);
	}
	m_slots[index] = std::move(loaded);
	m_reported.erase(index);
}

void sprite_collection::clear()
{
	m_slots.clear();
	m_reported.clear();
}

} // namespace hb::client
