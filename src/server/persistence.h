#pragma once

// The persistence family (.claude/design/plans/completed/db_off_tick.md sect. 4): what the tick enqueues, the backend
// that writes it, and the worker thread that orders and commits it. Consumers include this one header.
#include "persistence_backend.h"
#include "persistence_character.h"
#include "persistence_ledger.h"
#include "persistence_mail.h"
#include "persistence_player.h"
#include "persistence_provenance.h"
#include "persistence_unit.h"
#include "persistence_worker.h"
