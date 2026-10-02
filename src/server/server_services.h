#pragma once

// Aggregate header for the world server's "service" family: read-only definition layers loaded at boot from
// hb_world, and replaced whole by the cache check when their rows change (content_reload.h). Include this for two or more.

#include "creature_service.h"
#include "dialogue_service.h"
#include "item_service.h"
#include "map_service.h"
#include "shop_service.h"
#include "sky_service.h"
#include "spell_service.h"
#include "spell_shop_service.h"
