#include "snow_look.h"

#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <exception>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace hb::client
{
	namespace
	{
#ifdef DEF_CLAUDE_TESTING
		// one client look key: its name in the file, the painter's range and where it lands
		struct look_key
		{
			std::string_view name;
			double low = 0.0;
			double high = 0.0;
			double snow_look::*member = nullptr;
		};

		// snow_data.py CLIENT_SPECS (min, max), the keys this phase reads
		constexpr auto look_keys = std::to_array<look_key>({
			{"depth_px", 4.0, 40.0, &snow_look::depth_px},
			{"drift_strength", 0.0, 1.0, &snow_look::drift_strength},
			{"drift_scale", 32.0, 1024.0, &snow_look::drift_scale},
			{"step_reach", 0.0, 3.0, &snow_look::step_reach},
			{"step_count", 1.0, 5.0, &snow_look::step_count},
			{"edge_light", 0.0, 1.0, &snow_look::edge_light},
			{"blanket", 0.0, 0.5, &snow_look::blanket},
			{"blanket_opacity", 0.0, 1.0, &snow_look::blanket_opacity},
			{"step_feather", 0.0, 16.0, &snow_look::step_feather},
			{"step_shade", 0.0, 1.0, &snow_look::step_shade},
			{"step_edge_px", 0.0, 24.0, &snow_look::step_edge_px},
			{"step_edge_shade", 0.0, 0.3, &snow_look::step_edge_shade},
			{"step_edge_front", 0.0, 3.0, &snow_look::step_edge_front},
			{"step_edge_back", 0.0, 3.0, &snow_look::step_edge_back},
			{"step_edge_crisp", 0.1, 0.5, &snow_look::step_edge_crisp},
			{"frost", 0.0, 1.0, &snow_look::frost},
			{"tint_strength", 0.0, 1.0, &snow_look::tint_strength},
			{"tint_base", 0.0, 1.0, &snow_look::tint_base},
			{"tint_shadow", 0.0, 1.0, &snow_look::tint_shadow},
			{"cover_px", 0.5, 8.0, &snow_look::cover_px},
			{"grain", 0.0, 1.0, &snow_look::grain},
			{"shade", 0.0, 2.0, &snow_look::shade},
			{"glint", 0.0, 1.0, &snow_look::glint},
			{"glint_density", 0.0, 1.0, &snow_look::glint_density},
			{"bloom", 0.0, 1.0, &snow_look::bloom},
			{"threshold", 0.05, 1.0, &snow_look::threshold},
			{"cap_edge", 0.01, 0.3, &snow_look::cap_edge},
			{"overhang", 0.0, 1.0, &snow_look::overhang},
			{"cap_thickness", 0.0, 8.0, &snow_look::cap_thickness},
			{"edge_height", 0.0, 2.0, &snow_look::edge_height},
			{"edge_wave", 0.0, 1.0, &snow_look::edge_wave},
			{"edge_shade", 0.0, 1.0, &snow_look::edge_shade},
			{"edge_contact", 0.0, 1.0, &snow_look::edge_contact},
			{"bank_width", 0.0, 1.5, &snow_look::bank_width},
			{"bank_height", 0.0, 2.0, &snow_look::bank_height},
			{"wrap_height", 0.0, 1.0, &snow_look::wrap_height},
			{"unevenness", 0.0, 1.0, &snow_look::unevenness},
			{"trail_feather", 0.0, 8.0, &snow_look::trail_feather},
			{"refill_s", 1.0, 20.0, &snow_look::refill_s},
			{"trail_depth", 0.0, 1.0, &snow_look::trail_depth},
			{"ridge", 0.0, 1.0, &snow_look::ridge},
			{"sink", 0.0, 1.0, &snow_look::sink},
		});

		constexpr std::string_view key_format = "format";
		constexpr std::string_view key_active = "active";
		constexpr std::string_view key_presets = "presets";
		constexpr std::string_view key_look = "look";
		constexpr std::string_view key_client = "client";
#endif
	}

#ifdef DEF_CLAUDE_TESTING
	snow_look parse_snow_look(const nlohmann::json& client_block)
	{
		snow_look look{};
		if (!client_block.is_object())
		{
			return look;
		}
		for (const look_key& key : look_keys)
		{
			const auto found = client_block.find(std::string(key.name));
			if (found != client_block.end() && found->is_number())
			{
				look.*key.member = std::clamp(found->get<double>(), key.low, key.high);
			}
		}
		return look;
	}

	void snow_look_file::load(const std::filesystem::path& file)
	{
		m_file = file;
		m_watch.emplace(std::vector<std::filesystem::path>{m_file});
		m_look = read_disk().value_or(snow_look{});
	}

	bool snow_look_file::poll()
	{
		if (!m_watch.has_value() || !m_watch->poll())
		{
			return false;
		}
		const std::optional<snow_look> read = read_disk();
		if (!read.has_value() || *read == m_look)
		{
			return false;
		}
		m_look = *read;
		return true;
	}

	std::optional<snow_look> snow_look_file::read_disk() const
	{
		std::error_code exists_error;
		if (!std::filesystem::exists(m_file, exists_error))
		{
			return snow_look{}; // no file: the compiled look
		}
		try
		{
			std::ifstream stream(m_file, std::ios::binary);
			const nlohmann::json document = nlohmann::json::parse(stream);
			if (!document.is_object() || document.value(std::string(key_format), std::int64_t{0}) != file_format)
			{
				throw std::runtime_error("not format 1");
			}
			const nlohmann::json& presets = document.at(std::string(key_presets));
			if (!presets.is_array() || presets.empty())
			{
				return snow_look{}; // the compiled (approved) look with no preset saved
			}
			const std::int64_t active = document.value(std::string(key_active), std::int64_t{0});
			const std::size_t index =
				active >= 0 && static_cast<std::size_t>(active) < presets.size() ? static_cast<std::size_t>(active) : 0;
			return parse_snow_look(presets[index].at(std::string(key_look)).value(std::string(key_client),
			                                                                       nlohmann::json::object()));
		}
		catch (const std::exception& failure)
		{
			hb::log::warning("snow look: {} does not parse ({}) - the last look stays", m_file.string(),
			                 failure.what());
			return std::nullopt;
		}
	}
#endif
}
