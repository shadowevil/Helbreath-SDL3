#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace hb::client
{

	// The two 3D player bodies (and the item meshes fitted to each).
	enum class model_sex : std::uint8_t
	{
		male,
		female,
		count,
	};
	inline constexpr std::size_t model_sex_count = static_cast<std::size_t>(model_sex::count);
	// The sex as data files spell it (player_models.json keys, models/items/<key>_<sex>.glb)
	inline constexpr std::array<std::string_view, model_sex_count> model_sex_names{"male", "female"};

} // namespace hb::client
