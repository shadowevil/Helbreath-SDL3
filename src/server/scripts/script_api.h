#pragma once

// THE SCRIPT AUTHOR'S HEADER (HB-0395): the aggregate parent of the script family - the six script kinds, every
// hook, the context, declared attacks and the shared vocabulary. A concrete script includes this and nothing of the
// framework's insides; its kind's register list (entity_scripts.h, ...) includes the script.
#include "server/scripts/attack_options.h"
#include "server/scripts/hook_context.h"
#include "server/scripts/hook_table.h"
#include "server/scripts/hooks.h"
#include "server/scripts/script.h"
#include "server/scripts/script_binding.h"
#include "server/scripts/script_types.h"

#include <nlohmann/json.hpp>
