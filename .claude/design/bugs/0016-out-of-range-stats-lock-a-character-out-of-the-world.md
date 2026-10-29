# 0016 - a level above max_level mints points that no cap can hold, locking the character out forever

> **Status (2026-10-29, HB-0773 sweep): FIXED (code evidence) - world entry no longer rejects: `check_entry_stats` resets an over-cap or over-spent character to base stats and refunds the points (`world_runtime_leveling.cpp`). Not re-run live.**

Logged 2026-09-06 by the user, hit on their own character `ShadowEvil` (id 15). The character cannot
enter the world at all and there is no in-game way to repair it.

## what happens

World entry is REJECTED, every time:

```
[09:39:25.831] [WARN] world enter rejected: character 15 stats exceed caps (total 617 / cap 560, per-stat cap 200)
```

The client shows **"Lost connection while entering the world. Returning to character selection."**
and then strands the player on that dialog forever - that half is bug 0005, re-confirmed by this.
The two compound: the player is told the wrong cause AND cannot get back to pick another character,
so a single bad row strands the whole client and killing the process is the only way out.

## the actual cause - it is the LEVEL, not the stats

The user set character 15's level to **180** directly in SQL. **`max_level` is 160**, agreed in three
places: `src/server/leveling.h:21`, the shipped default at `src/server/app.cpp:87`, and the live
`bin/server/worldserver.json:85`. `bracket(L)` returns 0 at or above `max_level`, so levelling is
supposed to stop dead at 160 and a level of 180 should be unreachable.

Nothing bounds it. The point reconciliation at world entry (`world_runtime.cpp:552-570`) computes

```
earned = character_creation_points + points_per_level * max(0, stats.level - 1)
```

straight from the stored level, **with no clamp to `max_level`**. So level 180 honestly mints
`10 + 3 x 179 = 547` points. The character spent exactly those:

```
allocated = 617 (seven stats) - 70 (base) = 547 == earned
```

Nothing is hacked and nothing is corrupt *by the economy's own arithmetic* - the character spent
precisely what the server told it it had. Then the anti-cheat check three lines earlier
(`world_runtime.cpp:534-550`) rejects the result, because `stat_cap_total = 560` is correctly
derived for a level-160 game: `7*10 + 10 + 160*3 = 560`.

**So the server grants points it then refuses to accept.** The cap is not wrong; the level is
unbounded, and the cap is the only thing that notices.

Note the cap check sums **seven** stats - charisma is excluded - which is why a hand-sum of the eight
stat columns gives 627 while the server reports 617.

## what should happen

The user's call, 2026-09-06: **a level above the configured max is rejected and reset to `max_level`.**

That alone does not free character 15, and a fix that stops there will look correct and change
nothing - the ordering matters:

1. Clamp `level` to `max_level` on load, log it at `warning` with the old and new value, and persist
   the correction.
2. The reconciliation then computes `earned = 10 + 3 x 159 = 487` against `allocated = 547`, so the
   character is over-allocated by 60. The existing code clamps the unspent pool to 0 and
   deliberately leaves the stats intact ("no forced respec").
3. **The stats are therefore still 617 and the cap check still rejects.** The anti-cheat check at
   `:534` runs BEFORE the reconciliation at `:552`, so it never sees the corrected level either.

So the repair has to cover the stats as well: reset out-of-range stats to the creation defaults and
recompute `cur_hp` / `cur_mp` / `cur_sp` from the derived maxima, rather than refusing entry.
Refusing converts a data fault into a dead character, for a condition the player cannot see, cannot
reach through normal play, and cannot fix from inside the game.

**Derive `stat_cap_total` instead of hand-maintaining it.** It is currently the literal `560` with
the derivation in a comment (`combat_config.h:142`). Computing it as
`character_stat_count * character_stat_base + character_creation_points + max_level * points_per_level`
means raising `max_level` can never again leave a cap behind that locks out the players who reach it.

## where it lives

- The unbounded `earned`: `src/server/world_runtime.cpp:552-570`.
- The cap check that rejects, and runs before the reconciliation: `src/server/world_runtime.cpp:534-550`.
- The hand-maintained cap: `src/server/combat_config.h:142`.
- `max_level` and `points_per_level`: `src/server/leveling.h:21-22`, `bin/server/worldserver.json:84-91`.
- The client's wrong message and the strand: bug 0005.

## how to reproduce

1. Stop the servers. Set any character's level above `max_level`:
   `UPDATE characters SET level = 180 WHERE name = 'YourCharacter';`
2. Start the servers and enter the world. Entry succeeds - the level is accepted silently, and the
   reconciliation grants points for all 179 levels.
3. Spend the granted points through the in-game stat menu, so the seven-stat total passes 560.
4. Log out, then try to enter again. Entry is refused permanently;
   `bin/server/worldserver.log` carries the real reason and the client does not.

Step 2 is the defect in isolation: **the level above max is accepted at all.**

## what is NOT known

- Whether anything else in the codebase reads `stats.level` unbounded and would misbehave the same
  way - the experience table stops at `max_level`, but other consumers were not audited.
- Whether the repair should reset ALL seven stats to base, or scale them proportionally down to the
  cap. Resetting is simpler and was what the user asked for; scaling preserves the character's
  shape. Not decided.
- Whether any other character in `player.db` is already above `max_level`.
