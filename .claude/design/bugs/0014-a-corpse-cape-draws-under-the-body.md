# 0014 - a dead player's cape draws UNDER the body instead of lying over it

> **Status (2026-10-29, HB-0773 sweep): UNKNOWN - the cape draw order on a corpse was not re-checked.**

Logged 2026-09-05, reported by the user while testing player-versus-player death, and traced to the
cause by the PM before filing.

## what happens

A player killed while wearing a cape has the cape drawn BENEATH their body, so it disappears under
the corpse instead of draping over it. A cloak on a prone body should lie on top of them.

Whether it happens depends on which way the character was facing when they died - see below - so it
will look intermittent to anyone who has not spotted the pattern.

## why - the cape's layer is chosen from FACING ALONE, and never from the action

`src/client/player_renderer.cpp:51-61`:

    constexpr int phase[game::direction_count] = {1, 1, 1, 0, 0, 0, 2, 2};

    // true when the cape hides behind the body for this facing (phase 0), so the under-body pass
    // draws it and the over-body pass skips it.
    constexpr bool cape_behind_body(std::uint8_t facing)
    {
        return cape_phase_for_facing(facing) == 0;
    }

That rule is correct for a character who is STANDING: facing away from the camera, the cape hangs
down their back and belongs behind the body; facing toward it, the cape drapes over the front.

Nothing in it knows about the ACTION. `draw_equipment_under_body`
(`src/client/player_renderer.cpp:311-330`) takes `action_id` and never consults it - it branches only
on `cape_behind_body(facing)` and `weapon_behind_body(facing)`. So a corpse that happened to die
facing one of the three phase-0 directions (facings 3, 4, 5) gets its cape routed into the under-body
pass and buried; a corpse facing any other direction looks right by accident.

The same question exists for a HELD WEAPON - `weapon_behind_body(facing)`, same function, same
missing action test - and a prone body's weapon has the same "should it still be behind me" problem.
Nobody has reported it, and it is not obviously wrong the way the cape is, so it is noted rather than
asserted.

## what should happen instead

A dying or dead body is prone, so its cape drapes OVER it regardless of which way it was facing when
it fell. The layer choice needs the action as well as the facing.

Note the over-body path is not a single answer either: `cape_over_body_rank`
(`player_renderer.cpp:65-68`) returns 1000 (in front of everything) for phase 1 and 55 (above the
head, below the hands) for phase 2. A fix has to choose which of those a corpse gets, and 1000 is the
likely answer for a body lying flat - but that is a judgment about how the art reads, so it wants
looking at rather than assuming.

## how to reproduce

1. Give a character a cape (the `SyncProbe` dev fixtures equip one on some of the eight).
2. Kill them while they are facing 3, 4 or 5 (the phase-0 arc - roughly south/south-west).
3. Expect: the cape vanishes under the body.
4. Repeat facing 0, 1, 2, 6 or 7 and it renders correctly - which is the tell that this is the facing
   table and not the corpse path.

## what is NOT known

- **Whether the 1999 client had this problem.** Not checked. Worth a look before choosing the fix,
  since the standing preference is fidelity where it is cheap, and the original's cape phase table is
  where our `phase[]` came from.
- Whether the held weapon needs the same treatment (above).
- Whether the DYING animation (still falling) wants a different answer from the settled corpse. Both
  are prone by the end, but the transition may look wrong if the cape jumps layer mid-animation.

## why it is filed rather than fixed

The user asked for a ticket. It is cosmetic, it is intermittent by facing, and the current work is
the draw-order and player-sync patch.

Related: `.claude/design/bugs/0013-players-spawn-on-top-of-each-other.md` is the other placement/ordering
finding from the same session, and a corpse draw-order change is in flight - a fix here should land
after that settles, since both touch how a dead body is composited.
