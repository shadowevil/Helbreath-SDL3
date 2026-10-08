#pragma once

#include "server/scripts/entity/guard/guard_combat.h"

#include <string_view>

// The neutral guard (HB-0401): the guards' shared combat style (guard_combat.h) on creature type 58.

namespace hb::server::scripts
{

	class entity_guard_neutral final : public guard_script<entity_guard_neutral>
	{
	public:
		static constexpr std::string_view script_name = "guard_neutral";

		using guard_script::guard_script;

	private:
		friend class guard_script<entity_guard_neutral>;

		static constexpr creature_ref guard = {.id = 58, .internal_name = "guard_neutral"};
	};

} // namespace hb::server::scripts
