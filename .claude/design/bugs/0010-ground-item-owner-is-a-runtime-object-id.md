# 0010 - ground-item drop protection is keyed on a RUNTIME object id, and it is persisted

> **Status (2026-10-29, HB-0773 sweep): FIXED (code evidence) - ground items now persist `owner_character_id` and resolve the runtime id from the live session (`world_runtime_ground_items.cpp`). Not re-run live.**

Logged 2026-09-05, found by the server agent during the player-state streaming work and verified by
the PM before filing. A player-versus-player loot fault, which is why it is filed rather than left in
the plan: it is small, it is real, and it will be invisible until someone is robbed by it.

## what happens

A dropped item records who may pick it up during its protection window. The column is documented as a
CHARACTER id and populated with a **runtime object id**, and the value is written to the database.

Runtime object ids are handed out from 1 on every world-server boot. So after a restart, the id in a
persisted row names **whoever happens to receive that object id next** - not the player who dropped
the item. The protection window then protects a stranger, and locks out the owner.

## what should happen instead

Drop protection should name the character, which is stable across restarts, or it should not be
persisted at all. Either is defensible. What cannot stand is a persisted row whose meaning depends on
a counter that resets.

## where it lives

The declaration says character id:

    src/server/world_runtime.h:196
    std::int64_t owner_id = 0;            // owning character id (0 = free-for-all)
    src/server/world_runtime.h:199
    std::int64_t owner_protect_until = 0; // UTC epoch ms; before it, only owner_id may pick up

The drop path writes an object id, and its own comment says so - the two comments contradict each
other four lines apart in one subsystem:

    src/server/world_runtime.cpp:2353
    item.owner_id = session.entity.id(); // owning OBJECT id (runtime): the client fades it for non-owners

And it round-trips through the database, which is what makes it outlive the id space:

    src/server/world_runtime.cpp:2181
    item.owner_id = as_int64(row.at("owner_id"));

## how to reproduce

Not empirically reproduced - the three code paths were read and confirmed. The reproduction is stated
as the check to run before fixing:

1. With the dev world server up, have a character drop an item. Note the character and the protection
   window (15 s of the item's 5-minute lifetime).
2. Read the persisted `owner_id` and confirm it equals that session's runtime object id, not the
   character id.
3. Restart the world server. Log in DIFFERENT characters until one is assigned that object id.
4. Expect: that unrelated character may pick the item up during the window, and the real owner may not.

The window is narrow, so the odds of hitting it by accident are low - which is exactly why it wants a
deliberate test rather than waiting for a report.

## what a fix involves

Server-side only; no wire change. `entity_appeared` and the ground-item stream are unaffected because
the client only uses the value to fade an item it does not own, and that comparison is against the
runtime id it already holds.

Decide first: does drop protection need to survive a restart at all? If not, the cheapest correct fix
is to stop persisting it and let a restart clear every window. If it does, store the character id and
resolve the runtime id at compare time.

## what is NOT known

- Whether the client's own non-owner fade comparison is against the runtime id (believed so, not
  verified - it would be unaffected either way).
- Whether any other persisted column holds a runtime object id. Not audited; this one was found by
  accident, so the question is open.
