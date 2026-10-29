# 0012 - a character can exist with no character_position row, and nothing prevents it

> **Status (2026-10-29, HB-0773 sweep): OPEN (unverified) - no migration adds a constraint tying `characters` to `character_position`; the loader has a missing-position branch (`persistence_character.cpp`).**

Logged 2026-09-05, found by the SQL agent while building the multi-client sync fixtures and confirmed
by the PM against the live player.db.

## what happens

`stage/server/db/player/0003_character_position.sql` states that every character has a position row.
Seven of the eighteen characters in player.db do not:

    id  3  Cedric
    id  5  Evelyn
    id  6  Dasha
    id  8  Brienne
    id 10  Garek
    id 11  Hadrian
    id 12  SimpHero

All seven were created 2026-07-08/09. The current creation path DOES write a position row - verified
by minting a character through the real login server over the wire - so these are almost certainly
stale rows from an older creation path rather than evidence of a live defect.

**The durable problem is not the seven rows. It is that nothing stops an eighth.** The invariant is
stated in a comment and enforced nowhere: there is no `NOT NULL` foreign key from `characters` into
`character_position`, no trigger, and no check at creation time that the second insert succeeded. A
future path that writes the character and fails before the position - a crash, a rolled-back second
statement, a new creation flow that simply forgets - produces exactly this state again, silently.

## what should happen instead

Either the invariant is enforced, or it is dropped and world-enter handles a missing position by
placing the character at its faction spawn. Enforcing it is the better answer: a character with no
position is not a valid character, and discovering that at world-enter is discovering it too late.

What cannot stand is an invariant asserted in a comment that nothing checks.

## how to reproduce

    SELECT ch.id, ch.name FROM characters ch
    LEFT JOIN character_position p ON p.character_id = ch.id
    WHERE p.character_id IS NULL ORDER BY ch.id;

Returns the seven above against `bin/server/data/player.db`.

## what is NOT known

- **Whether these characters actually fail at world-enter, or are silently re-spawned.** Nobody has
  tried to enter the world with one. That is the single most useful next step and it is cheap: log in
  as Cedric and see what happens. The answer decides whether this is a data-cleanup task or a
  crash waiting for a player.
- Why the seven lack rows. The creation path changed at some point between 2026-07-09 and now; which
  change, and whether it was a fix or a regression that was later fixed by accident, was not traced.
- Whether any other per-character table has the same unenforced one-to-one assumption. Not audited.

## why it is filed rather than fixed

The seven are dead test characters and no live work depends on them. But the fix involves a schema
decision (enforce, or handle the absence at enter) that wants taking deliberately rather than inside
an unrelated change set - and the reproduce step above should be run first, because it changes which
fix is right.
