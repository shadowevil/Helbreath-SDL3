#include "server/scripts/entity_modifier/entity_modifier_warded.h"

namespace hb::server::scripts
{

	bool entity_modifier_warded::absorbs(delivery_kind delivery)
	{
		return delivery == delivery_kind::spell || delivery == delivery_kind::field;
	}

} // namespace hb::server::scripts
