#include "sprite_collection.h"

#include "asset_archives.h"
#include "sharp_resampler.h"
#include "ui_frame_sizes.h"

#include "shared/util/log.h"

#include <cmath>
#include <format>
#include <utility>

namespace hb::client
{
	sprite_collection::sprite_collection(std::string name)
		: m_name(std::move(name))
	{
	}

	sprite& sprite_collection::empty_sprite()
	{
		static sprite empty;
		return empty;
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
		return empty_sprite();
	}

	sprite* sprite_collection::find(std::size_t index)
	{
		if (index >= m_slots.size())
		{
			return nullptr;
		}
		return m_slots[index].get();
	}

	bool sprite_collection::load_group(renderer& target, const asset_archives& archives,
	                                   std::string_view prefix, std::size_t first_slot, bool smooth,
	                                   float render_density)
	{
		return load_slots(target, archives, prefix, first_slot, smooth, render_density, nullptr, nullptr);
	}

	bool sprite_collection::load_sharp_group(renderer& target, const asset_archives& archives, std::string_view prefix,
	                                         std::size_t first_slot, float render_density, sharp_resampler& resampler,
	                                         const ui_frame_sizes* sizes)
	{
		return load_slots(target, archives, prefix, first_slot, false, render_density, &resampler, sizes);
	}

	bool sprite_collection::load_slots(renderer& target, const asset_archives& archives, std::string_view prefix,
	                                   std::size_t first_slot, bool smooth, float render_density,
	                                   sharp_resampler* resampler, const ui_frame_sizes* sizes)
	{
		std::vector<loaded_sprite> sprites = archives.load_group(prefix);
		if (sprites.empty())
		{
			log::error("sprite collection '{}': no sprites under '{}'", m_name, prefix);
			return false;
		}
		std::size_t loaded = 0;
		std::size_t retained_bytes = 0;
		for (std::size_t i = 0; i < sprites.size(); ++i)
		{
			loaded_sprite& source = sprites[i];
			if (source.empty())
			{
				continue; // a converter-skipped slot: leave it as the empty fallback, index preserved
			}
			// an HD sheet samples LINEAR, native pixel art NEAREST; `smooth` forces LINEAR (backdrops)
			const bool use_smooth = smooth || render_density != native_render_density;
			std::unique_ptr<texture> sheet =
				target.create_texture(source.rgba.data(), source.width, source.height, use_smooth);

			// each frame's on-screen (design) size is atlas / render_density - the one HD-to-logical mapping
			if (render_density != native_render_density)
			{
				for (hb::shared::sprite_sheet::sprite_frame& frame : source.frames)
				{
					frame.design_width = static_cast<std::uint16_t>(std::lround(frame.width / render_density));
					frame.design_height = static_cast<std::uint16_t>(std::lround(frame.height / render_density));
				}
			}
			// ...unless the art declares its own (mixed-density sheets, data/ui_frame_sizes.json)
			if (sizes != nullptr)
			{
				sizes->apply(prefix, i, source.frames);
			}
			auto made = std::make_unique<sprite>(std::format("{}[{}]", prefix, i), std::move(sheet),
			                                     std::move(source.frames));
			if (resampler != nullptr)
			{
				retained_bytes += source.rgba.size();
				made->enable_sharp(std::move(source.rgba), source.width, source.height, *resampler);
			}
			set(first_slot + i, std::move(made));
			++loaded;
		}
		log::info("sprite collection '{}': loaded {} sprite(s) from '{}'", m_name, loaded, prefix);
		if (resampler != nullptr)
		{
			log::info("sprite collection '{}': {:.2f} MB of atlas pixels kept on the CPU for sharp resampling", m_name,
			          static_cast<double>(retained_bytes) / bytes_per_megabyte);
		}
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
