#include "teleport_smoke.h"

#include "angles.h"
#include "asset_archives.h"
#include "client_config.h"
#include "light_controller.h"
#include "ui_effects.h" // make_glow

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <numeric>
#include <string>
#include <utility>

namespace hb::client
{

	namespace
	{

		// wraps a drift offset into [0, period), so the clock can run for days without losing precision
		double wrap_period(double value, double period)
		{
			return value - period * std::floor(value / period);
		}

		// the cubic ease: 0 at 0, 1 at 1, flat at both ends
		double smoothstep_unit(double t)
		{
			const double clamped = std::clamp(t, 0.0, 1.0);
			return clamped * clamped * (3.0 - 2.0 * clamped);
		}

		// a 0..1 level as a colour channel
		std::uint8_t unit_channel(double level)
		{
			constexpr double channel_full_value = 255.0;
			return static_cast<std::uint8_t>(std::lround(std::clamp(level, 0.0, 1.0) * channel_full_value));
		}

		// a stable 0..1 hash of an integer lattice point (the same tile always gets the same noise)
		double lattice_hash(int x, int y)
		{
			constexpr std::uint32_t prime_x = 0x27d4eb2du;
			constexpr std::uint32_t prime_y = 0x165667b1u;
			constexpr int mix_shift = 15;
			constexpr double to_unit = 1.0 / 4294967296.0; // 2^-32
			std::uint32_t h = static_cast<std::uint32_t>(x) * prime_x ^ static_cast<std::uint32_t>(y) * prime_y;
			h ^= h >> mix_shift;
			h *= prime_x;
			h ^= h >> mix_shift;
			return static_cast<double>(h) * to_unit;
		}

		// smoothstepped value noise over the lattice, 0..1
		double value_noise(double x, double y)
		{
			const double cell_x = std::floor(x);
			const double cell_y = std::floor(y);
			const double u = smoothstep_unit(x - cell_x);
			const double v = smoothstep_unit(y - cell_y);
			const int ix = static_cast<int>(cell_x);
			const int iy = static_cast<int>(cell_y);
			const double top = std::lerp(lattice_hash(ix, iy), lattice_hash(ix + 1, iy), u);
			const double bottom = std::lerp(lattice_hash(ix, iy + 1), lattice_hash(ix + 1, iy + 1), u);
			return std::lerp(top, bottom, v);
		}
	} // namespace

	// a number from the tuning file, or the default when absent; a wrong type keeps the default and says so
	void teleport_smoke::read_number(const nlohmann::json& document, std::string_view key, double& value)
	{
		const auto found = document.find(std::string(key));
		if (found == document.end())
		{
			return;
		}
		if (!found->is_number())
		{
			log::warning("teleport smoke: '{}' is not a number - the default {} stays", key, value);
			return;
		}
		value = found->get<double>();
	}

	// [r, g, b] in 0..255; anything else keeps the default
	void teleport_smoke::read_color(const nlohmann::json& document, std::string_view key, color& value)
	{
		constexpr std::size_t rgb_channels = 3;
		constexpr int channel_max = 255;
		const auto found = document.find(std::string(key));
		if (found == document.end())
		{
			return;
		}
		if (!found->is_array() || found->size() != rgb_channels
		    || !std::all_of(found->begin(), found->end(),
		                    [](const nlohmann::json& channel) { return channel.is_number_integer(); }))
		{
			log::warning("teleport smoke: '{}' is not an [r, g, b] array - the default colour stays", key);
			return;
		}
		const auto channel = [&](std::size_t index)
		{ return static_cast<std::uint8_t>(std::clamp((*found)[index].get<int>(), 0, channel_max)); };
		value.r = channel(0);
		value.g = channel(1);
		value.b = channel(2);
	}

	void teleport_smoke::read_tuning(const nlohmann::json& document)
	{
		if (const auto enabled = document.find("enabled");
		    enabled != document.end() && enabled->is_boolean())
		{
			m_tuning.enabled = enabled->get<bool>();
		}
		read_color(document, "color", m_tuning.tint);
		read_number(document, "mote_density", m_tuning.mote_density);
		read_number(document, "mote_peak_brightness", m_tuning.mote_peak_brightness);
		read_number(document, "mote_ground_seconds", m_tuning.mote_ground_seconds);
		read_number(document, "mote_rise_seconds", m_tuning.mote_rise_seconds);
		read_number(document, "mote_rise_height", m_tuning.mote_rise_height);
		read_number(document, "mote_bloom_radius", m_tuning.mote_bloom_radius);
		read_number(document, "mote_bloom_strength", m_tuning.mote_bloom_strength);
		read_number(document, "light_strength", m_tuning.light_strength);
		read_number(document, "speed", m_tuning.speed);
		read_number(document, "max_motes", m_tuning.max_motes);
	}

	void teleport_smoke::read_field_tuning(const nlohmann::json& document)
	{
		read_number(document, "edge_warp_tiles", m_tuning.edge_warp_tiles);
		read_number(document, "haze_strength", m_tuning.haze_strength);
		read_number(document, "haze_spill_tiles", m_tuning.haze_spill_tiles);
		read_number(document, "haze_noise", m_tuning.haze_noise);
		read_number(document, "haze_drift_speed", m_tuning.haze_drift_speed);
		read_number(document, "haze_drift_degrees", m_tuning.haze_drift_degrees);
		read_number(document, "haze_noise_tiles", m_tuning.haze_noise_tiles);
		read_number(document, "tile_glow_spill_tiles", m_tuning.tile_glow_spill_tiles);
		read_number(document, "tile_glow_emissive", m_tuning.tile_glow_emissive);
		read_number(document, "tile_glow_strength", m_tuning.tile_glow_strength);
		read_number(document, "tile_glow_motion_speed", m_tuning.tile_glow_motion_speed);
		read_number(document, "tile_glow_edge_motion", m_tuning.tile_glow_edge_motion);
		read_number(document, "tile_glow_shimmer", m_tuning.tile_glow_shimmer);
		read_number(document, "tile_glow_noise_tiles", m_tuning.tile_glow_noise_tiles);
	}

	void teleport_smoke::clamp_tuning()
	{
		m_tuning.edge_warp_tiles = std::clamp(m_tuning.edge_warp_tiles, 0.0, max_warp_tiles);
		m_tuning.haze_strength = std::clamp(m_tuning.haze_strength, 0.0, 1.0);
		m_tuning.haze_spill_tiles = std::clamp(m_tuning.haze_spill_tiles, min_spill_tiles, max_spill_tiles);
		m_tuning.haze_noise = std::clamp(m_tuning.haze_noise, 0.0, 1.0);
		m_tuning.haze_noise_tiles = std::max(m_tuning.haze_noise_tiles, min_noise_tiles);
		m_tuning.tile_glow_spill_tiles = std::clamp(m_tuning.tile_glow_spill_tiles, min_spill_tiles, max_spill_tiles);
		m_tuning.tile_glow_emissive = std::clamp(m_tuning.tile_glow_emissive, 0.0, 1.0);
		m_tuning.tile_glow_strength = std::clamp(m_tuning.tile_glow_strength, 0.0, 1.0);
		m_tuning.tile_glow_edge_motion = std::clamp(m_tuning.tile_glow_edge_motion, 0.0, 1.0);
		m_tuning.tile_glow_shimmer = std::clamp(m_tuning.tile_glow_shimmer, 0.0, 1.0);
		m_tuning.tile_glow_noise_tiles = std::max(m_tuning.tile_glow_noise_tiles, min_noise_tiles);
		m_tuning.mote_density = std::max(m_tuning.mote_density, 0.0);
		m_tuning.mote_peak_brightness = std::clamp(m_tuning.mote_peak_brightness, 0.0, 1.0);
		m_tuning.mote_ground_seconds = std::max(m_tuning.mote_ground_seconds, min_stage_seconds);
		m_tuning.mote_rise_seconds = std::max(m_tuning.mote_rise_seconds, min_stage_seconds);
		m_tuning.mote_rise_height = std::max(m_tuning.mote_rise_height, 0.0);
		m_tuning.mote_bloom_radius = std::max(m_tuning.mote_bloom_radius, 0.0);
		m_tuning.mote_bloom_strength = std::clamp(m_tuning.mote_bloom_strength, 0.0, 1.0);
		m_tuning.light_strength = std::max(m_tuning.light_strength, 0.0);
		m_tuning.speed = std::max(m_tuning.speed, 0.0);
		m_tuning.max_motes = std::clamp(std::floor(m_tuning.max_motes), 0.0, max_mote_cap);
	}

	void teleport_smoke::load(const asset_archives& archives, std::string_view section)
	{
		m_fields = !section.empty(); // even with no file: the aim patch draws its fields on the defaults
		const std::vector<std::uint8_t> bytes = archives.read_data(data_entry);
		if (bytes.empty())
		{
			log::warning("teleport smoke: no {} in the archive set - drawing with the defaults", data_entry);
		}
		else
		{
			try
			{
				// ignore_comments: the tuning file explains its keys inline, like lang.json
				const nlohmann::json document =
					client_config::parse_with_comments(bytes.begin(), bytes.end());
				if (!document.is_object())
				{
					log::warning("teleport smoke: {} is not an object - drawing with the defaults", data_entry);
				}
				else
				{
					read_tuning(document);
					// a named section (the aim patch) lays its own values over the shared ones
					if (!section.empty())
					{
						const auto found = document.find(std::string(section));
						if (found != document.end() && found->is_object())
						{
							m_section = *found;
							read_tuning(*found);
							read_field_tuning(*found);
						}
					}
				}
			}
			catch (const std::exception& error)
			{
				log::warning("teleport smoke: {} parse failed ({}) - drawing with the defaults", data_entry,
				             error.what());
			}
		}
		clamp_tuning();
		// the whole cap up front: a frame never grows the pool
		m_motes.clear();
		m_motes.reserve(static_cast<std::size_t>(m_tuning.max_motes));
		m_dirty = true;
		log::info("teleport smoke: tuning ({}; fields {}, motes {}/tile/s cap {})", m_tuning.enabled ? "on" : "off",
		          m_fields ? "on" : "off", m_tuning.mote_density, m_tuning.max_motes);
	}

	std::uint32_t teleport_smoke::tile_key(int x, int y)
	{
		return (static_cast<std::uint32_t>(x) << key_y_bits) | (static_cast<std::uint32_t>(y) & key_y_mask);
	}

	int teleport_smoke::key_x(std::uint32_t key)
	{
		return static_cast<int>(key >> key_y_bits);
	}

	int teleport_smoke::key_y(std::uint32_t key)
	{
		return static_cast<int>(key & key_y_mask);
	}

	double teleport_smoke::random_unit()
	{
		constexpr int shift_left_first = 13;
		constexpr int shift_right = 17;
		constexpr int shift_left_second = 5;
		constexpr double to_unit = 1.0 / 4294967296.0; // 2^-32: the state as a fraction of its range
		m_random ^= m_random << shift_left_first;
		m_random ^= m_random >> shift_right;
		m_random ^= m_random << shift_left_second;
		return static_cast<double>(m_random) * to_unit;
	}

	double teleport_smoke::random_factor(double spread)
	{
		return 1.0 + (random_unit() - unit_midpoint) * 2.0 * spread;
	}

	double teleport_smoke::patch_reach_tiles() const
	{
		return tile_core_radius + std::max(m_tuning.haze_spill_tiles, m_tuning.tile_glow_spill_tiles)
		       + m_tuning.edge_warp_tiles;
	}

	std::vector<std::vector<std::uint32_t>> teleport_smoke::group_tiles(
		std::span<const hb::shared::game::tile_coord> tiles) const
	{
		std::vector<std::uint32_t> keys;
		keys.reserve(tiles.size());
		for (const hb::shared::game::tile_coord tile : tiles)
		{
			keys.push_back(tile_key(tile.x, tile.y));
		}
		std::ranges::sort(keys);
		keys.erase(std::unique(keys.begin(), keys.end()), keys.end());

		// two tiles share fields when their patches could overlap: centres closer than two reaches
		const double reach = 2.0 * patch_reach_tiles();
		const double reach_squared = reach * reach;
		std::vector<std::size_t> parent(keys.size());
		std::iota(parent.begin(), parent.end(), std::size_t{0});
		const auto root_of = [&parent](std::size_t index)
		{
			while (parent[index] != index)
			{
				parent[index] = parent[parent[index]];
				index = parent[index];
			}
			return index;
		};
		for (std::size_t first = 0; first < keys.size(); ++first)
		{
			for (std::size_t second = first + 1; second < keys.size(); ++second)
			{
				const double dx = key_x(keys[first]) - key_x(keys[second]);
				const double dy = key_y(keys[first]) - key_y(keys[second]);
				if (dx * dx + dy * dy < reach_squared)
				{
					parent[root_of(second)] = root_of(first);
				}
			}
		}

		// sorted keys in, so each group comes out sorted too: the identity a later rebuild compares
		std::vector<std::vector<std::uint32_t>> groups;
		std::vector<std::size_t> group_of_root(keys.size(), keys.size());
		for (std::size_t index = 0; index < keys.size(); ++index)
		{
			const std::size_t root = root_of(index);
			if (group_of_root[root] == keys.size())
			{
				group_of_root[root] = groups.size();
				groups.emplace_back();
			}
			groups[group_of_root[root]].push_back(keys[index]);
		}
		return groups;
	}

	bool teleport_smoke::build_fields(renderer& target, field_group& group) const
	{
		int min_x = key_x(group.keys.front());
		int max_x = min_x;
		int min_y = key_y(group.keys.front());
		int max_y = min_y;
		for (const std::uint32_t key : group.keys)
		{
			min_x = std::min(min_x, key_x(key));
			max_x = std::max(max_x, key_x(key));
			min_y = std::min(min_y, key_y(key));
			max_y = std::max(max_y, key_y(key));
		}
		// a margin past the farthest reach, so both fields fade to nothing inside their own texture
		const int margin_tiles = static_cast<int>(std::ceil(patch_reach_tiles() - tile_centre));
		group.world_x = (min_x - margin_tiles) * hb::shared::game::tile_pixels;
		group.world_y = (min_y - margin_tiles) * hb::shared::game::tile_pixels;
		group.texels_wide = (max_x - min_x + 1 + 2 * margin_tiles) * texels_per_tile;
		group.texels_high = (max_y - min_y + 1 + 2 * margin_tiles) * texels_per_tile;
		// a fieldless patch keeps the extents (its motes spawn by them) and bakes nothing
		return !m_fields || bake_fields(target, group, group.keys, group.haze, group.glow);
	}

	const teleport_smoke::front_fields* teleport_smoke::front_for(renderer& target, field_group& group,
	                                                              std::span<const std::uint32_t> keys) const
	{
		const auto found = std::ranges::find_if(group.fronts, [keys](const front_fields& front)
		                                        { return std::ranges::equal(front.keys, keys); });
		if (found != group.fronts.end())
		{
			return &*found;
		}
		if (group.fronts.size() >= max_fronts)
		{
			group.fronts.clear();
		}
		// HB-0355: the first time one object puts exactly these tiles in front - once per (group, tile set), never per
		// frame; objects that agree share it
		front_fields front;
		front.keys.assign(keys.begin(), keys.end());
		if (!bake_fields(target, group, front.keys, front.haze, front.glow))
		{
			return nullptr;
		}
		group.fronts.push_back(std::move(front));
		return &group.fronts.back();
	}

	bool teleport_smoke::bake_fields(renderer& target, const field_group& group, std::span<const std::uint32_t> keys,
	                                 std::unique_ptr<texture>& haze_out, std::unique_ptr<texture>& glow_out) const
	{
		const int origin_tile_x = group.world_x / hb::shared::game::tile_pixels - group.bake_shift_x;
		const int origin_tile_y = group.world_y / hb::shared::game::tile_pixels - group.bake_shift_y;

		// Each tile adds a ROUND soft disc, combined by max; the sample point is domain-warped by world-anchored noise
		// first, so the outline wanders organically and no straight edge or corner of the grid survives.
		const std::size_t texel_count = static_cast<std::size_t>(group.texels_wide) * group.texels_high;
		std::vector<std::uint8_t> haze_pixels(texel_count * rgba_channels, channel_full);
		std::vector<std::uint8_t> glow_pixels(texel_count * rgba_channels, channel_full);
		const double warp = m_tuning.edge_warp_tiles;
		const auto edge_noise = [](double x, double y)
		{
			const double base = value_noise(x / edge_noise_tiles, y / edge_noise_tiles);
			const double fine = value_noise(x * edge_noise_octave / edge_noise_tiles,
			                                y * edge_noise_octave / edge_noise_tiles);
			return std::lerp(base, fine, edge_noise_octave_weight);
		};
		const double reach = patch_reach_tiles();
		for (int row = 0; row < group.texels_high; ++row)
		{
			const double world_y = origin_tile_y + (row + texel_centre) / texels_per_tile;
			for (int column = 0; column < group.texels_wide; ++column)
			{
				const double world_x = origin_tile_x + (column + texel_centre) / texels_per_tile;
				const double warped_x = world_x + (edge_noise(world_x, world_y) - unit_midpoint) * 2.0 * warp;
				const double warped_y =
					world_y + (edge_noise(world_x + noise_offset_y, world_y + noise_offset_y) - unit_midpoint) * 2.0
					              * warp;
				// the nearest tile centre decides: max over discs is the smallest distance
				double nearest = reach;
				for (const std::uint32_t key : keys)
				{
					const double dx = warped_x - (key_x(key) - group.bake_shift_x + tile_centre);
					const double dy = warped_y - (key_y(key) - group.bake_shift_y + tile_centre);
					if (std::abs(dx) < nearest && std::abs(dy) < nearest)
					{
						nearest = std::min(nearest, std::sqrt(dx * dx + dy * dy));
					}
				}
				const double outside = std::max(0.0, nearest - tile_core_radius);
				const double haze = smoothstep_unit(1.0 - outside / m_tuning.haze_spill_tiles);
				const double mottle =
					1.0 - glow_mottle_depth
					          * (1.0 - edge_noise(world_x + noise_offset_mottle, world_y + noise_offset_mottle));
				const double glow = smoothstep_unit(1.0 - outside / m_tuning.tile_glow_spill_tiles) * mottle;
				const std::size_t alpha =
					(static_cast<std::size_t>(row) * group.texels_wide + column) * rgba_channels + rgba_channels - 1;
				haze_pixels[alpha] = unit_channel(haze);
				glow_pixels[alpha] = unit_channel(glow);
			}
		}
		try
		{
			// scale-ok: generated density fields sampled LINEAR - smooth data, not art (sharp-art rule, HB-0348)
			haze_out = target.create_texture(haze_pixels.data(), group.texels_wide, group.texels_high, true);
			glow_out = target.create_texture(glow_pixels.data(), group.texels_wide, group.texels_high, true);
		}
		catch (const std::exception& error)
		{
			log::warning("teleport smoke: a {}x{} field could not be made: {}", group.texels_wide, group.texels_high,
			             error.what());
			return false;
		}
		return true;
	}

	void teleport_smoke::rebuild(renderer& target, std::span<const hb::shared::game::tile_coord> tiles)
	{
		const auto started = std::chrono::steady_clock::now();
		m_dirty = false;
		if (!m_tuning.enabled)
		{
			m_groups.clear();
			m_motes.clear();
			return;
		}
		// the aim patch moving to another tile: slide the baked fields, no bake and no upload
		if (m_translate_single_tile && m_groups.empty() && !m_parked.empty())
		{
			m_groups = std::move(m_parked);
			m_parked.clear();
		}
		if (m_translate_single_tile && tiles.size() == 1 && m_groups.size() == 1 && m_groups.front().keys.size() == 1
		    && m_groups.front().haze != nullptr)
		{
			field_group& group = m_groups.front();
			const int move_x = tiles.front().x - key_x(group.keys.front());
			const int move_y = tiles.front().y - key_y(group.keys.front());
			if (move_x != 0 || move_y != 0)
			{
				group.keys.front() = tile_key(tiles.front().x, tiles.front().y);
				group.world_x += move_x * hb::shared::game::tile_pixels;
				group.world_y += move_y * hb::shared::game::tile_pixels;
				group.bake_shift_x += move_x;
				group.bake_shift_y += move_y;
				group.fronts.clear(); // keyed by the old tile
				drop_orphan_motes();
			}
			m_last_rebuild_microseconds =
				std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - started).count();
			return;
		}
		std::vector<std::vector<std::uint32_t>> grouped = group_tiles(tiles);
		std::vector<field_group> next;
		next.reserve(grouped.size());
		for (std::vector<std::uint32_t>& keys : grouped)
		{
			// an unchanged group keeps its textures; a moved-from one has none, so it cannot match twice
			const bool fields = m_fields;
			const auto same = std::ranges::find_if(m_groups, [&keys, fields](const field_group& old)
			                                       {
				                                       return !old.keys.empty() && (!fields || old.haze != nullptr)
				                                              && old.keys == keys;
			                                       });
			if (same != m_groups.end())
			{
				next.push_back(std::move(*same));
				continue;
			}
			field_group group;
			group.keys = std::move(keys);
			if (build_fields(target, group))
			{
				next.push_back(std::move(group));
			}
		}
		m_groups = std::move(next);

		drop_orphan_motes();
		m_last_rebuild_microseconds =
			std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - started).count();
	}

	void teleport_smoke::drop_orphan_motes()
	{
		const auto home_exists = [this](std::uint32_t home)
		{
			return std::ranges::any_of(m_groups, [home](const field_group& group)
			                           { return std::ranges::binary_search(group.keys, home); });
		};
		for (std::size_t index = 0; index < m_motes.size();)
		{
			if (home_exists(m_motes[index].home))
			{
				++index;
				continue;
			}
			m_motes[index] = m_motes.back();
			m_motes.pop_back();
		}
	}

	bool teleport_smoke::group_in_view(const field_group& group, int origin_x, int origin_y, int view_width,
	                                   int view_height, int margin) const
	{
		const int left = origin_x + group.world_x;
		const int top = origin_y + group.world_y;
		const int width = group.texels_wide * texel_pixels;
		const int height = group.texels_high * texel_pixels;
		return left + width >= -margin && top + height >= -margin && left <= view_width + margin
		       && top <= view_height + margin;
	}

	bool teleport_smoke::on_screen(double x, double y, int view_width, int view_height) const
	{
		return x >= -mote_cull_margin && y >= -mote_cull_margin && x <= view_width + mote_cull_margin
		       && y <= view_height + mote_cull_margin;
	}

	void teleport_smoke::spawn_mote(const field_group& group)
	{
		const std::size_t pick = std::min(group.keys.size() - 1,
		                                  static_cast<std::size_t>(random_unit() * static_cast<double>(group.keys.size())));
		const std::uint32_t home = group.keys[pick];
		mote firefly;
		firefly.home = home;
		firefly.ground_x = (key_x(home) + mote_spawn_inset + random_unit() * mote_spawn_span)
		                   * hb::shared::game::tile_pixels;
		firefly.ground_y = (key_y(home) + mote_spawn_inset_y + random_unit() * mote_spawn_span)
		                   * hb::shared::game::tile_pixels;
		firefly.ground_time = m_tuning.mote_ground_seconds * random_factor(mote_stage_jitter);
		firefly.rise_time = m_tuning.mote_rise_seconds * random_factor(mote_stage_jitter);
		firefly.rise_height = m_tuning.mote_rise_height * random_factor(mote_height_jitter);
		firefly.phase = random_unit() * two_pi;
		firefly.twinkle_rate = mote_twinkle_rate_min + random_unit() * mote_twinkle_rate_span;
		m_motes.push_back(firefly);
	}

	teleport_smoke::mote_state teleport_smoke::state_of(const mote& firefly) const
	{
		mote_state state;
		double level = 0.0;
		if (firefly.age < firefly.ground_time)
		{
			// the ground stage: grows in from nothing, brightening to its peak
			state.growth = smoothstep_unit(firefly.age / firefly.ground_time);
			level = state.growth;
		}
		else
		{
			// the rise: whole, dimming smoothly to nothing as it climbs
			state.growth = 1.0;
			state.rise = std::clamp((firefly.age - firefly.ground_time) / firefly.rise_time, 0.0, 1.0);
			level = 1.0 - smoothstep_unit(state.rise);
		}
		const double twinkle =
			1.0 - mote_twinkle_depth * unit_midpoint * (1.0 - std::sin(firefly.phase + firefly.age * firefly.twinkle_rate));
		state.brightness = m_tuning.mote_peak_brightness * level * twinkle;
		return state;
	}

	void teleport_smoke::advance_drift(noise_drift& drift, double speed_pixels, double heading_degrees,
	                                   double cell_tiles, double step)
	{
		const double cell_pixels = cell_tiles * hb::shared::game::tile_pixels;
		const double broad_cells = speed_pixels * step / cell_pixels;
		const double heading = heading_degrees * radians_per_degree;
		const double fine_heading = heading + fine_layer_turn_degrees * radians_per_degree;
		const double fine_cells = broad_cells * fine_layer_speed * fine_layer_scale;
		// the lookup moves AGAINST the heading, so the pattern itself drifts along it
		drift.broad_x = wrap_period(drift.broad_x - std::cos(heading) * broad_cells, noise_period_cells);
		drift.broad_y = wrap_period(drift.broad_y - std::sin(heading) * broad_cells, noise_period_cells);
		drift.fine_x = wrap_period(drift.fine_x - std::cos(fine_heading) * fine_cells, noise_period_cells);
		drift.fine_y = wrap_period(drift.fine_y - std::sin(fine_heading) * fine_cells, noise_period_cells);
	}

	smoke_noise teleport_smoke::noise_for(const noise_drift& drift, double cell_tiles, double contrast, double erosion,
	                                      int origin_x, int origin_y)
	{
		smoke_noise noise;
		noise.origin_x = static_cast<float>(-origin_x);
		noise.origin_y = static_cast<float>(-origin_y);
		noise.cell_pixels = static_cast<float>(cell_tiles * hb::shared::game::tile_pixels);
		noise.period_cells = static_cast<float>(noise_period_cells);
		noise.broad_drift_x = static_cast<float>(drift.broad_x);
		noise.broad_drift_y = static_cast<float>(drift.broad_y);
		noise.fine_drift_x = static_cast<float>(drift.fine_x);
		noise.fine_drift_y = static_cast<float>(drift.fine_y);
		noise.fine_scale = static_cast<float>(fine_layer_scale);
		noise.contrast = static_cast<float>(contrast);
		noise.erosion = static_cast<float>(erosion);
		return noise;
	}

	double teleport_smoke::fallback_breath() const
	{
		const double phase = two_pi * m_clock_seconds / fallback_breath_seconds;
		return 1.0 - fallback_breath_depth * unit_midpoint * (1.0 + std::sin(phase));
	}

	void teleport_smoke::advance(double seconds, int origin_x, int origin_y, int view_width, int view_height)
	{
		const double step = std::clamp(seconds, 0.0, max_step_seconds);
		m_clock_seconds = wrap_period(m_clock_seconds + step, fallback_breath_seconds);
		if (m_fields)
		{
			advance_drift(m_haze_drift, m_tuning.haze_drift_speed, m_tuning.haze_drift_degrees,
			              m_tuning.haze_noise_tiles, step);
			advance_drift(m_glow_drift, m_tuning.tile_glow_motion_speed,
			              m_tuning.haze_drift_degrees + glow_heading_turn_degrees, m_tuning.tile_glow_noise_tiles, step);
		}
		if (!m_tuning.enabled)
		{
			return;
		}

		const double mote_step = step * m_tuning.speed;
		const double damping = std::pow(mote_damping_per_60th, mote_step * mote_damping_rate);
		for (std::size_t index = 0; index < m_motes.size();)
		{
			mote& firefly = m_motes[index];
			firefly.age += mote_step;
			if (firefly.age >= firefly.ground_time + firefly.rise_time)
			{
				firefly = m_motes.back();
				m_motes.pop_back();
				continue;
			}
			const mote_state state = state_of(firefly);
			if (state.rise > 0.0)
			{
				// the rise wanders: damped random drift with a soft pull home, easing in from the still ground stage
				const double home_x = (key_x(firefly.home) + tile_centre) * hb::shared::game::tile_pixels;
				const double home_y = (key_y(firefly.home) + tile_centre) * hb::shared::game::tile_pixels;
				const double ease = smoothstep_unit(state.rise);
				firefly.velocity_x += (random_unit() - unit_midpoint) * mote_jitter_x * mote_step * ease;
				firefly.velocity_y += (random_unit() - unit_midpoint) * mote_jitter_y * mote_step * ease;
				firefly.velocity_x *= damping;
				firefly.velocity_y *= damping;
				firefly.velocity_x += (home_x - firefly.ground_x) * mote_home_pull * mote_step;
				firefly.velocity_y += (home_y - firefly.ground_y) * mote_home_pull * mote_step;
				firefly.ground_x += firefly.velocity_x * mote_step;
				firefly.ground_y += firefly.velocity_y * mote_step;
			}
			// the climb starts and ends gently
			firefly.height = firefly.rise_height * smoothstep_unit(state.rise);
			++index;
		}

		// spawn per tile, only for groups near the view; at the cap the credit is dropped
		const int spawn_margin = static_cast<int>(mote_cull_margin);
		const auto cap = static_cast<std::size_t>(m_tuning.max_motes);
		for (field_group& group : m_groups)
		{
			if (!group_in_view(group, origin_x, origin_y, view_width, view_height, spawn_margin))
			{
				group.spawn_credit = 0.0;
				continue;
			}
			const bool hovered = m_hover_active && std::ranges::binary_search(group.keys, m_hover_key);
			const double rate = hovered ? hover_spawn_multiplier : 1.0;
			group.spawn_credit += mote_step * static_cast<double>(group.keys.size()) * m_tuning.mote_density * rate;
			while (group.spawn_credit >= 1.0)
			{
				group.spawn_credit -= 1.0;
				if (m_motes.size() < cap)
				{
					spawn_mote(group);
				}
			}
		}
	}

	void teleport_smoke::ensure_sprites(renderer& target)
	{
		if (m_mote_glow != nullptr)
		{
			return;
		}
		m_mote_glow = make_glow(target, mote_glow_texture_size, 0.0, mote_glow_falloff_power);
		m_mote_core = make_glow(target, mote_core_texture_size, mote_core_plateau);
		m_mote_bloom = make_glow(target, mote_glow_texture_size, 0.0, mote_bloom_falloff_power);
	}

	teleport_smoke::scope_opened teleport_smoke::open_scope(renderer& target, const smoke_noise* noise,
	                                                        const ground_depth* depth)
	{
		if (depth != nullptr)
		{
			if (target.begin_smoke_depth(noise, *depth))
			{
				return scope_opened::shader;
			}
			// untested, an over-art draw would paint the whole object: it draws nothing instead
			if (depth->cover == ground_cover::over_art)
			{
				return scope_opened::refused;
			}
		}
		if (noise != nullptr && target.begin_smoke(*noise))
		{
			return scope_opened::shader;
		}
		return scope_opened::plain;
	}

	bool teleport_smoke::within_owner(const ground_depth* depth, const rect& area)
	{
		if (depth == nullptr || depth->cover != ground_cover::over_art)
		{
			return true;
		}
		const rect& art = depth->owner_art;
		return area.x < art.x + art.width && art.x < area.x + area.width && area.y < art.y + art.height
		       && art.y < area.y + area.height;
	}

	rect teleport_smoke::group_rect(const field_group& group, int origin_x, int origin_y)
	{
		return rect{origin_x + group.world_x, origin_y + group.world_y, group.texels_wide * texel_pixels,
		            group.texels_high * texel_pixels};
	}

	void teleport_smoke::cull_groups(renderer& target, int origin_x, int origin_y, int view_width, int view_height,
	                                 const ground_depth* depth, const object_front_rows* front)
	{
		m_visible.clear();
		if (!m_fields)
		{
			return; // nothing baked, so nothing to draw
		}
		for (field_group& group : m_groups)
		{
			if (!group_in_view(group, origin_x, origin_y, view_width, view_height, 0)
			    || !within_owner(depth, group_rect(group, origin_x, origin_y)))
			{
				continue;
			}
			visible_field field{&group, group.haze.get(), group.glow.get()};
			// HB-0355: over an object, only the tiles in front of it in their own column; all of them = the whole group,
			// none = nothing, some = that tile set's own fields
			if (front != nullptr)
			{
				m_front_keys.clear();
				for (const std::uint32_t key : group.keys)
				{
					if (front->in_front(key_x(key), key_y(key)))
					{
						m_front_keys.push_back(key);
					}
				}
				if (m_front_keys.empty())
				{
					continue;
				}
				if (m_front_keys.size() < group.keys.size())
				{
					const front_fields* fields = front_for(target, group, m_front_keys);
					if (fields == nullptr)
					{
						continue;
					}
					field.haze = fields->haze.get();
					field.glow = fields->glow.get();
				}
			}
			m_visible.push_back(field);
		}
	}

	std::size_t teleport_smoke::draw_glow_fields(renderer& target, int origin_x, int origin_y, const color& tint,
	                                             const ground_depth* depth) const
	{
		if (m_visible.empty())
		{
			return 0;
		}
		// the shader erodes and mottles the glow with slow drifting noise, so its rim breathes and bright patches wander
		const smoke_noise noise = noise_for(m_glow_drift, m_tuning.tile_glow_noise_tiles, m_tuning.tile_glow_shimmer,
		                                    m_tuning.tile_glow_edge_motion, origin_x, origin_y);
		const scope_opened scope = open_scope(target, &noise, depth);
		if (scope == scope_opened::refused)
		{
			return 0;
		}
		color drawn = tint;
		if (scope != scope_opened::shader)
		{
			drawn.a = unit_channel(tint.a / static_cast<double>(channel_full) * fallback_breath());
		}
		for (const visible_field& field : m_visible)
		{
			const field_group& group = *field.group;
			target.draw_tinted_scaled_additive(*field.glow, rect{0, 0, group.texels_wide, group.texels_high},
			                                   static_cast<float>(origin_x + group.world_x),
			                                   static_cast<float>(origin_y + group.world_y),
			                                   static_cast<float>(group.texels_wide * texel_pixels),
			                                   static_cast<float>(group.texels_high * texel_pixels), drawn);
		}
		if (scope == scope_opened::shader)
		{
			target.end_smoke();
		}
		return m_visible.size();
	}

	std::size_t teleport_smoke::draw_haze(renderer& target, int origin_x, int origin_y,
	                                                     const ground_depth* depth) const
	{
		// culled first (m_visible), so the shader scope opens only when a field will actually draw
		if (m_tuning.haze_strength <= 0.0 || m_visible.empty())
		{
			return 0;
		}
		const smoke_noise noise =
			noise_for(m_haze_drift, m_tuning.haze_noise_tiles, m_tuning.haze_noise, 0.0, origin_x, origin_y);
		const scope_opened scope = open_scope(target, &noise, depth);
		if (scope == scope_opened::refused)
		{
			return 0;
		}
		const bool shaded = scope == scope_opened::shader;
		double alpha = m_tuning.haze_strength * m_opacity;
		if (!shaded)
		{
			alpha *= fallback_breath();
		}
		// the mote colour, mixed toward a pale mist: the haze reads as air, the motes carry the colour
		const auto mix = [](std::uint8_t from, std::uint8_t toward)
		{ return static_cast<std::uint8_t>(std::lround(from + (toward - from) * haze_mist_mix)); };
		const color tint{mix(m_tuning.tint.r, haze_mist.r), mix(m_tuning.tint.g, haze_mist.g),
		                 mix(m_tuning.tint.b, haze_mist.b), unit_channel(alpha)};
		for (const visible_field& field : m_visible)
		{
			const field_group& group = *field.group;
			target.draw_tinted_scaled(*field.haze, rect{0, 0, group.texels_wide, group.texels_high},
			                          static_cast<float>(origin_x + group.world_x),
			                          static_cast<float>(origin_y + group.world_y),
			                          static_cast<float>(group.texels_wide * texel_pixels),
			                          static_cast<float>(group.texels_high * texel_pixels), tint);
		}
		if (shaded)
		{
			target.end_smoke();
		}
		return m_visible.size();
	}

	std::size_t teleport_smoke::draw_blooms(renderer& target, int origin_x, int origin_y, int view_width,
	                                        int view_height, const ground_depth* depth,
	                                        const object_front_rows* front) const
	{
		if (m_tuning.mote_bloom_strength <= 0.0 || m_tuning.mote_bloom_radius <= 0.0)
		{
			return 0;
		}
		const rect source{0, 0, mote_glow_texture_size, mote_glow_texture_size};
		std::size_t count = 0;
		scope_opened scope = scope_opened::plain;
		bool opened = false;
		for (const mote& firefly : m_motes)
		{
			// HB-0355: a bloom keeps its home tile's depth, wherever on the ground it lies
			if (front != nullptr && !front->in_front(key_x(firefly.home), key_y(firefly.home)))
			{
				continue;
			}
			const double x = origin_x + firefly.ground_x;
			const double y = origin_y + firefly.ground_y;
			if (!on_screen(x, y, view_width, view_height))
			{
				continue;
			}
			// brightest on the ground; as the mote climbs its pool on the ground fades faster than the mote itself
			const mote_state state = state_of(firefly);
			const auto alpha = unit_channel(m_tuning.mote_bloom_strength * state.brightness * m_opacity
			                                * (1.0 - mote_bloom_rise_fade * state.rise));
			if (alpha == 0)
			{
				continue;
			}
			const double radius =
				m_tuning.mote_bloom_radius * std::lerp(mote_bloom_min_scale, 1.0, state.growth);
			const double radius_y = radius * mote_bloom_aspect;
			const rect area{static_cast<int>(std::floor(x - radius)), static_cast<int>(std::floor(y - radius_y)),
			                static_cast<int>(std::ceil(2.0 * radius)), static_cast<int>(std::ceil(2.0 * radius_y))};
			if (!within_owner(depth, area))
			{
				continue;
			}
			// the scope opens at the first bloom that draws: a plain texture under the occluder mask
			if (!opened)
			{
				opened = true;
				scope = open_scope(target, nullptr, depth);
			}
			if (scope == scope_opened::refused)
			{
				return 0;
			}
			target.draw_tinted_scaled_additive(*m_mote_bloom, source, static_cast<float>(x - radius),
			                                   static_cast<float>(y - radius_y), static_cast<float>(2.0 * radius),
			                                   static_cast<float>(2.0 * radius_y),
			                                   color{m_tuning.tint.r, m_tuning.tint.g, m_tuning.tint.b, alpha});
			++count;
		}
		if (scope == scope_opened::shader)
		{
			target.end_smoke();
		}
		return count;
	}

	color teleport_smoke::glow_tint(double strength) const
	{
		return color{m_tuning.tint.r, m_tuning.tint.g, m_tuning.tint.b, unit_channel(strength * m_opacity)};
	}

	void teleport_smoke::draw_ground(renderer& target, int origin_x, int origin_y, int view_width, int view_height,
	                                 const ground_depth* depth)
	{
		m_groups_drawn = 0;
		m_blooms_drawn = 0;
		m_repaints = 0;
		if (!m_tuning.enabled || m_groups.empty())
		{
			return;
		}
		ensure_sprites(target);
		cull_groups(target, origin_x, origin_y, view_width, view_height, depth, nullptr);
		m_groups_drawn = draw_haze(target, origin_x, origin_y, depth);
		// the drawn glow shows by day, when the light layer is already near full and extra light shows nothing
		if (m_tuning.tile_glow_emissive > 0.0)
		{
			draw_glow_fields(target, origin_x, origin_y, glow_tint(m_tuning.tile_glow_emissive), depth);
		}
		m_blooms_drawn = draw_blooms(target, origin_x, origin_y, view_width, view_height, depth, nullptr);
	}

	void teleport_smoke::draw_over_art(renderer& target, int origin_x, int origin_y, int view_width, int view_height,
	                                   const ground_depth& depth, const object_front_rows& front)
	{
		if (!m_tuning.enabled || m_groups.empty() || depth.cover != ground_cover::over_art)
		{
			return;
		}
		// only what reaches the object's art from tiles in front of it in their column: most objects cost nothing
		cull_groups(target, origin_x, origin_y, view_width, view_height, &depth, &front);
		std::size_t drawn = draw_haze(target, origin_x, origin_y, &depth);
		if (m_tuning.tile_glow_emissive > 0.0)
		{
			drawn += draw_glow_fields(target, origin_x, origin_y, glow_tint(m_tuning.tile_glow_emissive), &depth);
		}
		drawn += draw_blooms(target, origin_x, origin_y, view_width, view_height, &depth, &front);
		if (drawn > 0)
		{
			++m_repaints;
		}
	}

	void teleport_smoke::draw_light_glow(renderer& target, int origin_x, int origin_y, int view_width,
	                                     int view_height, const ground_depth* depth)
	{
		if (!m_tuning.enabled || m_groups.empty() || m_tuning.tile_glow_strength <= 0.0)
		{
			return;
		}
		cull_groups(target, origin_x, origin_y, view_width, view_height, depth, nullptr);
		draw_glow_fields(target, origin_x, origin_y, glow_tint(m_tuning.tile_glow_strength), depth);
	}

	void teleport_smoke::draw_light_glow_over(renderer& target, int origin_x, int origin_y, int view_width,
	                                          int view_height, const ground_depth& depth, const object_front_rows& front)
	{
		if (!m_tuning.enabled || m_groups.empty() || m_tuning.tile_glow_strength <= 0.0
		    || depth.cover != ground_cover::over_art)
		{
			return;
		}
		cull_groups(target, origin_x, origin_y, view_width, view_height, &depth, &front);
		draw_glow_fields(target, origin_x, origin_y, glow_tint(m_tuning.tile_glow_strength), &depth);
	}

	void teleport_smoke::gather_lights(light_controller& lights, int origin_x, int origin_y, int view_width,
	                                   int view_height)
	{
		m_lights_declared = 0;
		if (!m_tuning.enabled || m_tuning.light_strength <= 0.0)
		{
			return;
		}
		for (const mote& firefly : m_motes)
		{
			if (!on_screen(origin_x + firefly.ground_x, origin_y + firefly.ground_y, view_width, view_height))
			{
				continue;
			}
			const mote_state state = state_of(firefly);
			const double level =
				m_tuning.light_strength * state.brightness * m_opacity * (1.0 - mote_bloom_rise_fade * state.rise);
			if (level < mote_light_floor)
			{
				continue;
			}
			// a pool on the GROUND under the mote, narrowing as it climbs
			const double radius =
				mote_light_radius - std::min(mote_light_shrink_max, mote_light_shrink * firefly.height);
			light_emitter emitter;
			emitter.world_x = firefly.ground_x;
			emitter.world_y = firefly.ground_y;
			emitter.depth_tile_x = static_cast<int>(std::floor(firefly.ground_x / hb::shared::game::tile_pixels));
			emitter.depth_tile_y = static_cast<int>(std::floor(firefly.ground_y / hb::shared::game::tile_pixels));
			emitter.shape = light_shape::radial;
			emitter.radius = radius;
			emitter.radius_y = radius * mote_light_aspect;
			emitter.tint = m_tuning.tint;
			emitter.intensity = static_cast<float>(mote_light_gain * level);
			// a soft magic glow: no shadows, nothing stands between it and the floor, no weather, no rim, no bloom
			emitter.produces_shadows = false;
			emitter.occludable = false;
			emitter.weather_dimmed = false;
			emitter.hard_edged = false;
			emitter.visible_source = false;
			lights.push(emitter);
			++m_lights_declared;
		}
	}

	void teleport_smoke::draw_motes(renderer& target, int origin_x, int origin_y, int view_width, int view_height)
	{
		m_motes_drawn = 0;
		if (!m_tuning.enabled || m_motes.empty())
		{
			return;
		}
		ensure_sprites(target);
		const rect glow_source{0, 0, mote_glow_texture_size, mote_glow_texture_size};
		const rect core_source{0, 0, mote_core_texture_size, mote_core_texture_size};
		for (const mote& firefly : m_motes)
		{
			const double x = origin_x + firefly.ground_x;
			const double y = origin_y + firefly.ground_y - firefly.height;
			if (!on_screen(x, y, view_width, view_height))
			{
				continue;
			}
			const mote_state state = state_of(firefly);
			const auto glow_alpha = unit_channel(mote_glow_alpha * state.brightness * m_opacity);
			if (glow_alpha == 0)
			{
				continue;
			}
			// it grows in from nothing during the ground stage
			const double glow_radius = mote_glow_radius * state.growth;
			const double core_radius = mote_core_radius * state.growth;
			target.draw_tinted_scaled_additive(*m_mote_glow, glow_source, static_cast<float>(x - glow_radius),
			                                   static_cast<float>(y - glow_radius),
			                                   static_cast<float>(2.0 * glow_radius),
			                                   static_cast<float>(2.0 * glow_radius),
			                                   color{m_tuning.tint.r, m_tuning.tint.g, m_tuning.tint.b, glow_alpha});
			target.draw_tinted_scaled_additive(*m_mote_core, core_source, static_cast<float>(x - core_radius),
			                                   static_cast<float>(y - core_radius),
			                                   static_cast<float>(2.0 * core_radius),
			                                   static_cast<float>(2.0 * core_radius),
			                                   color{mote_core_color.r, mote_core_color.g, mote_core_color.b,
			                                         unit_channel(state.brightness * m_opacity)});
			++m_motes_drawn;
		}
	}

} // namespace hb::client
