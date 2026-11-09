#include "water_tiles.h"
#include "client_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <string>
#include <system_error>
#include <exception>
#include <iterator>
#include <limits>
#include <optional>
#include <unordered_set>

namespace hb::client
{
	namespace
	{
		constexpr std::string_view full_key = "full";
		constexpr std::string_view masked_key = "masked";
		constexpr std::string_view no_foam_key = "no_foam";
		constexpr std::string_view painted_key = "painted";
		constexpr std::string_view painted_id_key = "id";
		constexpr std::string_view painted_rows_key = "rows";
		constexpr std::string_view painted_shore_key = "shore"; // optional: same format as "rows"
		constexpr std::string_view painted_front_key = "front"; // optional: same format as "rows"
		constexpr std::size_t row_hex_digits = 8;   // one 32-bit word per pixel row
		constexpr int hex_base = 16;
		constexpr int msb_bit = 31;                 // bit (31 - x) is pixel x: the MSB is the leftmost pixel
		constexpr std::int64_t first_tile_id = 1; // 0 is "no tile"
		constexpr std::int64_t last_tile_id = std::numeric_limits<std::uint16_t>::max();

		// entry[key] as 32 rows of 8 hex digits into `out` (1 = bit set); false when it is not that shape.
		[[nodiscard]] bool read_rows(const nlohmann::json& entry, std::string_view key, water_tiles::pixel_mask& out)
		{
			constexpr auto row_count = static_cast<std::size_t>(water_tiles::tile_px);
			const auto rows = entry.find(key);
			bool good = rows != entry.end() && rows->is_array() && rows->size() == row_count;
			for (std::size_t y = 0; good && y < row_count; ++y)
			{
				const nlohmann::json& row = (*rows)[y];
				const std::string text = row.is_string() ? row.get<std::string>() : std::string{};
				std::uint32_t bits = 0;
				const std::from_chars_result parsed =
					std::from_chars(text.data(), text.data() + text.size(), bits, hex_base);
				good = text.size() == row_hex_digits && parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
				for (int x = 0; good && x < water_tiles::tile_px; ++x)
				{
					out[y * row_count + static_cast<std::size_t>(x)] = (bits >> (msb_bit - x)) & 1U;
				}
			}
			return good;
		}

		// An optional layer of a painted entry: false when absent, or malformed (one warning: the layer is dropped).
		[[nodiscard]] bool read_layer(const nlohmann::json& entry, std::string_view key, std::uint16_t id,
		                              water_tiles::pixel_mask& out)
		{
			if (!entry.contains(key))
			{
				return false;
			}
			if (!read_rows(entry, key, out))
			{
				log::warning("water tiles: painted tile {} \"{}\" needs {} rows of {} hex digits - that layer is dropped",
				             id, key, water_tiles::tile_px, row_hex_digits);
				return false;
			}
			return true;
		}

		// The list under `key`, sorted and unique; nullopt when it is not an array of tile ids.
		[[nodiscard]] std::optional<std::vector<std::uint16_t>> read_ids(const nlohmann::json& document,
		                                                                 std::string_view key)
		{
			const auto found = document.find(key);
			if (found == document.end() || !found->is_array())
			{
				return std::nullopt;
			}
			std::vector<std::uint16_t> ids;
			ids.reserve(found->size());
			for (const nlohmann::json& item : *found)
			{
				if (!item.is_number_integer() || item.get<std::int64_t>() < first_tile_id
				    || item.get<std::int64_t>() > last_tile_id)
				{
					return std::nullopt;
				}
				ids.push_back(static_cast<std::uint16_t>(item.get<std::int64_t>()));
			}
			std::ranges::sort(ids);
			ids.erase(std::ranges::unique(ids).begin(), ids.end());
			return ids;
		}
	}

	bool water_tiles::load(const std::vector<std::uint8_t>& json_bytes)
	{
		m_full.clear();
		m_masked.clear();
		m_no_foam.clear();
		m_painted.clear();
		m_loaded = false;
		if (json_bytes.empty())
		{
			log::error("water tiles: {} is missing - water is drawn still", data_entry);
			return false;
		}
		nlohmann::json document;
		try
		{
			document = client_config::parse_with_comments(json_bytes.begin(), json_bytes.end());
		}
		catch (const std::exception& error)
		{
			log::error("water tiles: {} parse failed: {} - water is drawn still", data_entry, error.what());
			return false;
		}
		const std::optional<std::vector<std::uint16_t>> full =
			document.is_object() ? read_ids(document, full_key) : std::nullopt;
		const std::optional<std::vector<std::uint16_t>> masked =
			document.is_object() ? read_ids(document, masked_key) : std::nullopt;
		if (!full.has_value() || !masked.has_value())
		{
			log::error("water tiles: {} needs \"{}\" and \"{}\" arrays of tile ids - water is drawn still", data_entry,
			           full_key, masked_key);
			return false;
		}
		// the no-foam list is optional; present, it must be well formed like the others
		std::optional<std::vector<std::uint16_t>> no_foam = std::vector<std::uint16_t>{};
		if (document.contains(no_foam_key))
		{
			no_foam = read_ids(document, no_foam_key);
			if (!no_foam.has_value())
			{
				log::error("water tiles: {} \"{}\" is not an array of tile ids - water is drawn still", data_entry,
				           no_foam_key);
				return false;
			}
		}
		m_no_foam = *no_foam;
		m_full = *full;
		// an id on both lists is full: the cheaper, hole-free reading
		std::ranges::set_difference(*masked, m_full, std::back_inserter(m_masked));
		if (m_masked.size() != masked->size())
		{
			log::warning("water tiles: {} ids are on both lists; they count as full", masked->size() - m_masked.size());
		}
		if (document.contains(painted_key) && !read_painted(document))
		{
			log::error("water tiles: {} \"{}\" is not an array - water is drawn still", data_entry, painted_key);
			m_full.clear();
			m_masked.clear();
			m_no_foam.clear();
			m_painted.clear();
			return false;
		}
		m_loaded = true;
		return true;
	}

	bool water_tiles::read_painted(const nlohmann::json& document)
	{
		const nlohmann::json& list = document.at(painted_key);
		if (!list.is_array())
		{
			return false;
		}
		// painted ids read so far: a good painting is kept once, and a bad entry demotes only ids no good entry painted
		std::unordered_set<std::uint16_t> painted_ids;
		std::vector<std::uint16_t> bad_ids;
		std::size_t repeats = 0;
		for (const nlohmann::json& entry : list)
		{
			const auto id_field = entry.is_object() ? entry.find(painted_id_key) : entry.end();
			if (!entry.is_object() || id_field == entry.end() || !id_field->is_number_integer()
			    || id_field->get<std::int64_t>() < first_tile_id || id_field->get<std::int64_t>() > last_tile_id)
			{
				log::warning("water tiles: a \"{}\" entry has no valid \"{}\" - skipped", painted_key, painted_id_key);
				continue;
			}
			const auto id = static_cast<std::uint16_t>(id_field->get<std::int64_t>());
			// the full and masked lists win: a painting of a listed tile is a leftover, ignored rather than trusted
			if (std::ranges::binary_search(m_full, id) || std::ranges::binary_search(m_masked, id))
			{
				log::warning("water tiles: painted tile {} is also on \"{}\" or \"{}\" - the painting is ignored", id,
				             full_key, masked_key);
				continue;
			}
			if (painted_ids.contains(id))
			{
				++repeats;
				continue;
			}
			painted_tile tile{};
			tile.id = id;
			if (!read_rows(entry, painted_rows_key, tile.water))
			{
				// one line per bad tile; it still shows water, through the masked rule
				log::warning("water tiles: painted tile {} needs {} rows of {} hex digits - drawn masked unless another entry "
				             "paints it", id, tile_px, row_hex_digits);
				bad_ids.push_back(id);
				continue;
			}
			// the optional layers; a bad one is dropped alone, the water rows stay
			tile.has_front = read_layer(entry, painted_front_key, id, tile.front);
			tile.has_shore = read_layer(entry, painted_shore_key, id, tile.shore);
			// one class per pixel, highest first: water > front > shore > solid
			for (std::size_t i = 0; i < tile_pixel_count; ++i)
			{
				tile.front[i] = tile.has_front && tile.water[i] == 0 ? tile.front[i] : 0;
				tile.shore[i] = tile.has_shore && tile.water[i] == 0 && tile.front[i] == 0 ? tile.shore[i] : 0;
			}
			painted_ids.insert(id);
			m_painted.push_back(tile);
		}
		if (repeats != 0)
		{
			log::warning("water tiles: {} painted tiles are listed twice - the first painting is kept", repeats);
		}
		// ids are unique by now; stable all the same, so the kept painting can never depend on the sort
		std::ranges::stable_sort(m_painted, {}, &painted_tile::id);
		for (const std::uint16_t id : bad_ids)
		{
			if (!painted_ids.contains(id) && !std::ranges::binary_search(m_masked, id))
			{
				m_masked.insert(std::ranges::upper_bound(m_masked, id), id);
			}
		}
		return true;
	}

	const water_tiles::pixel_mask* water_tiles::painted_mask(std::uint16_t tile_id) const
	{
		const auto found = std::ranges::lower_bound(m_painted, tile_id, {}, &painted_tile::id);
		return found != m_painted.end() && found->id == tile_id ? &found->water : nullptr;
	}

	const water_tiles::pixel_mask* water_tiles::painted_shore(std::uint16_t tile_id) const
	{
		const auto found = std::ranges::lower_bound(m_painted, tile_id, {}, &painted_tile::id);
		return found != m_painted.end() && found->id == tile_id && found->has_shore ? &found->shore : nullptr;
	}

	const water_tiles::pixel_mask* water_tiles::painted_front(std::uint16_t tile_id) const
	{
		const auto found = std::ranges::lower_bound(m_painted, tile_id, {}, &painted_tile::id);
		return found != m_painted.end() && found->id == tile_id && found->has_front ? &found->front : nullptr;
	}

	bool water_tiles::no_foam(std::uint16_t tile_id) const
	{
		return std::ranges::binary_search(m_no_foam, tile_id);
	}

	water_tiles::kind water_tiles::kind_of(std::uint16_t tile_id) const
	{
		if (std::ranges::binary_search(m_full, tile_id))
		{
			return kind::full;
		}
		if (std::ranges::binary_search(m_masked, tile_id))
		{
			return kind::masked;
		}
		return painted_mask(tile_id) != nullptr ? kind::painted : kind::none;
	}

} // namespace hb::client
