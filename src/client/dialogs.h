#pragma once

// Aggregate header for every concrete dialog (helbreath\dialogs in client.vcxproj.filters). A consumer
// that reaches for three or more of these individually includes this instead; dialog.h (the base class)
// is NOT included here - only the concrete dialogs, so a dialog header including this one would cycle.

#include "bigmap_dialog.h"
#include "character_sheet_dialog.h"
#include "drop_confirm_dialog.h"
#include "entering_dialog.h"
#include "inventory_dialog.h"
#include "minimap_dialog.h"
#include "quantity_dialog.h"
#include "resurrect_offer_dialog.h"
#include "revive_dialog.h"
#include "settings_dialog.h"
#include "shop_confirm_dialog.h"
#include "shop_dialog.h"
#include "spell_book_dialog.h"
#include "stat_allocate_dialog.h"
