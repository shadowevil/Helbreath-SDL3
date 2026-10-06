#pragma once

#include "renderer.h"           // color
#include "static_electricity.h" // static_spec - the "static" block both static tunings author

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <string_view>

namespace hb::client
{

	//=============================================================================
	// THE TUNING READERS the client's hand-authored data files share (statuses.json, critical_static.json): every
	// key optional, a bad value reported by file, record, block and key and never clamped, the default kept.
	//=============================================================================

	// Who a warning is about: "<source>: '<name>' <group> '<key>' ...".
	struct tuning_origin
	{
		std::string_view source; // the file's log prefix ("statuses", "critical static")
		std::string_view name;   // the record (a status's internal name, or the file's own block)
		std::string_view group;  // the block the key sits in
	};

	// One optional number from a block, kept only when it is a number inside [low, high].
	template <typename T>
	void read_ranged(const nlohmann::json& block, std::string_view key, T low, T high, T& value,
	                 const tuning_origin& origin)
	{
		const auto found = block.find(key);
		if (found == block.end())
		{
			return;
		}
		if (!found->is_number())
		{
			log::warning("{}: '{}' {} '{}' is not a number - kept {}", origin.source, origin.name, origin.group, key,
			             value);
			return;
		}
		const T authored = found->get<T>();
		if (authored < low || authored > high)
		{
			log::warning("{}: '{}' {} '{}' {} outside {}..{} - kept {}", origin.source, origin.name, origin.group, key,
			             authored, low, high, value);
			return;
		}
		value = authored;
	}

	// One optional duration authored in milliseconds inside [low_ms, high_ms], held in SECONDS.
	void read_milliseconds(const nlohmann::json& block, std::string_view key, double low_ms, double high_ms,
	                       double& seconds, const tuning_origin& origin);

	// One optional [r, g, b] from a block, opaque. Absent, malformed or out of range keeps `out`.
	void read_rgb(const nlohmann::json& block, std::string_view key, color& out, const tuning_origin& origin);

	// A "static" block onto `out`, which keeps whatever the block leaves unauthored (so a caller seeds its own
	// defaults). False when the block is not an object or leaves nothing to draw (intensity 0).
	[[nodiscard]] bool read_static_spec(const nlohmann::json& block, const tuning_origin& origin, static_spec& out);

} // namespace hb::client
