#pragma once

// Aggregate header for the world server's "service" family: read-only definition layers loaded once at
// boot from hb_world. A consumer needing two or more includes this instead of listing them one by one.

#include "creature_service.h"
#include "dialogue_service.h"
#include "item_service.h"
#include "map_service.h"
#include "shop_service.h"
#include "sky_service.h"
#include "spell_service.h"
#include "spell_shop_service.h"
