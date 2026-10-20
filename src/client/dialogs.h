#pragma once

// Aggregate header for every concrete dialog; excludes dialog.h (the base), so a dialog including this would cycle.

#include "bigmap_dialog.h"
#include "character_sheet_dialog.h"
#include "connection_lost_dialog.h"
#include "yes_no_dialog.h"
#include "entering_dialog.h"
#include "inventory_dialog.h"
#include "mailbox_dialog.h"
#include "minimap_dialog.h"
#include "cooking_dialog.h"
#include "path_choice_dialog.h"
#include "quantity_dialog.h"
#include "resurrect_offer_dialog.h"
#include "revive_dialog.h"
#include "settings_dialog.h"
#include "shop_confirm_dialog.h"
#include "shop_dialog.h"
#include "chat_dialog.h"
#include "skills_dialog.h"
#include "spell_book_dialog.h"
#include "stat_allocate_dialog.h"
