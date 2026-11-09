#include "sprite_collection.h"

#include "asset_archives.h"
#include "sharp_resampler.h"
#include "ui_frame_sizes.h"

#include "shared/util/log.h"

#include <algorithm>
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
	                                   float render_density, ui_smoothing smoothing, bool keep_pixels,
	                                   std::span<const std::size_t> keep_pixel_slots)
	{
		return load_slots(target, archives.load_group(prefix), prefix, first_slot, smooth, render_density, nullptr,
		                  nullptr, enlarge_filter::catmull_rom, {}, smoothing, {}, keep_pixels, keep_pixel_slots);
	}

	bool sprite_collection::load_sharp_group(renderer& target, const asset_archives& archives, std::string_view prefix,
	                                         std::size_t first_slot, float render_density, sharp_resampler& resampler,
	                                         const ui_frame_sizes* sizes)
	{
		return load_slots(target, archives.load_group(prefix), prefix, first_slot, false, render_density, &resampler,
		                  sizes, enlarge_filter::catmull_rom, {}, ui_smoothing::never, {}, false);
	}

	bool sprite_collection::load_pixel_art_group(renderer& target, const asset_archives& archives,
	                                             std::string_view prefix, std::span<const std::string_view> sheet_names,
	                                             std::size_t first_slot, sharp_resampler& resampler,
	                                             enlarge_filter enlarge, std::span<const std::size_t> sharp_slots,
	                                             std::span<const std::size_t> smoothed_slots)
	{
		std::vector<loaded_sprite> sprites;
		sprites.reserve(sheet_names.size());
		bool every_sheet = true;
		for (const std::string_view name : sheet_names)
		{
			const std::string path = std::format("{}/{}", prefix, name);
			sprites.push_back(archives.load_sprite(path));
			if (sprites.back().empty())
			{
				log::error("sprite collection '{}': no sheet '{}'", m_name, path);
				every_sheet = false;
			}
		}
		// an empty list would mean every slot, so no slot named means none smoothed
		const ui_smoothing smoothing = smoothed_slots.empty() ? ui_smoothing::never : ui_smoothing::allowed;
		const bool loaded = load_slots(target, std::move(sprites), prefix, first_slot, false, native_render_density,
		                               &resampler, nullptr, enlarge, sharp_slots, smoothing, smoothed_slots, true);
		return loaded && every_sheet;
	}

	bool sprite_collection::load_slots(renderer& target, std::vector<loaded_sprite> sprites, std::string_view prefix,
	                                   std::size_t first_slot, bool smooth, float render_density,
	                                   sharp_resampler* resampler, const ui_frame_sizes* sizes,
	                                   enlarge_filter enlarge, std::span<const std::size_t> sharp_slots,
	                                   ui_smoothing smoothing, std::span<const std::size_t> smoothed_slots,
	                                   bool keep_pixels, std::span<const std::size_t> keep_pixel_slots)
	{
		if (sprites.empty())
		{
			log::error("sprite collection '{}': no sprites under '{}'", m_name, prefix);
			return false;
		}
		for (std::size_t i = 0; i < sprites.size(); ++i)
		{
			loaded_sprite& source = sprites[i];
			if (source.empty())
			{
				continue; // a converter-skipped slot: leave it as the empty fallback, index preserved
			}
			// an HD sheet samples LINEAR, native pixel art NEAREST; `smooth` forces LINEAR (backdrops), which UI
			// anti-aliasing never touches
			const bool use_smooth = smooth || render_density != native_render_density;
			const bool smoothed_slot =
				smoothed_slots.empty() || std::ranges::find(smoothed_slots, i) != smoothed_slots.end();
			const ui_smoothing slot_smoothing = !use_smooth && smoothed_slot ? smoothing : ui_smoothing::never;
			std::unique_ptr<texture> sheet =
				target.create_texture(source.rgba.data(), source.width, source.height, use_smooth, slot_smoothing);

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
			const bool sharp = resampler != nullptr &&
			                   (sharp_slots.empty() || std::ranges::find(sharp_slots, i) != sharp_slots.end());
			if (sharp)
			{
				made->enable_sharp(std::move(source.rgba), source.width, source.height, *resampler, enlarge);
			}
			else if (keep_pixels || std::ranges::find(keep_pixel_slots, i) != keep_pixel_slots.end())
			{
				made->keep_atlas_pixels(std::move(source.rgba), source.width, source.height, slot_smoothing);
			}
			set(first_slot + i, std::move(made));
		}
		return true;
	}

	bool sprite_collection::load_decoded(renderer& target, std::vector<loaded_sprite> sprites,
	                                     std::string_view prefix, std::span<const std::size_t> keep_pixel_slots)
	{
		return load_slots(target, std::move(sprites), prefix, 0, false, native_render_density, nullptr, nullptr,
		                  enlarge_filter::catmull_rom, {}, ui_smoothing::never, {}, false, keep_pixel_slots);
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

	void sprite_collection::drop_recolored()
	{
		for (std::unique_ptr<sprite>& slot : m_slots)
		{
			if (slot != nullptr)
			{
				slot->drop_recolored();
			}
		}
	}

	void sprite_collection::clear()
	{
		m_slots.clear();
		m_reported.clear();
	}

} // namespace hb::client
