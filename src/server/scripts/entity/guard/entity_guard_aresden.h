#pragma once

#include "server/scripts/entity/guard/guard_combat.h"

#include <string_view>

// The Aresden guard (HB-0401): the guards' shared combat style (guard_combat.h) on creature type 56.

namespace hb::server::scripts
{

	class entity_guard_aresden final : public guard_script<entity_guard_aresden>
	{
	public:
		static constexpr std::string_view script_name = "guard_aresden";

		using guard_script::guard_script;

	private:
		friend class guard_script<entity_guard_aresden>;

		static constexpr creature_ref guard = {.id = 56, .internal_name = "guard_aresden"};
	};

} // namespace hb::server::scripts
