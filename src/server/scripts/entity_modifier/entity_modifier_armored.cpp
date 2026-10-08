#include "server/scripts/entity_modifier/entity_modifier_armored.h"

namespace hb::server::scripts
{

	bool entity_modifier_armored::absorbs(delivery_kind delivery)
	{
		return delivery == delivery_kind::melee || delivery == delivery_kind::arrow;
	}

} // namespace hb::server::scripts
