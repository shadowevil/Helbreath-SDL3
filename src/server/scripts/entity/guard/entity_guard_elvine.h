#pragma once

#include "server/scripts/entity/guard/guard_combat.h"

#include <string_view>

// The Elvine guard (HB-0401): the guards' shared combat style (guard_combat.h) on creature type 57.

namespace hb::server::scripts
{

	class entity_guard_elvine final : public guard_script<entity_guard_elvine>
	{
	public:
		static constexpr std::string_view script_name = "guard_elvine";

		using guard_script::guard_script;

	private:
		friend class guard_script<entity_guard_elvine>;

		static constexpr creature_ref guard = {.id = 57, .internal_name = "guard_elvine"};
	};

} // namespace hb::server::scripts
