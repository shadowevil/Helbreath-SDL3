# 0018 - creature columns that are authored, loaded, and never applied

> **Status (2026-10-29, HB-0773 sweep): PARTLY FIXED - regen applied (`step_creature_regen`, HB-0283); crit columns HB-0383 done and HB-0284 wont_do (kept for later). Other columns not re-audited.**

Found 2026-09-06 by the SQL agent while capturing the Training Dummy as migration 0056. Not a
regression - it appears never to have been implemented.

**Update 2026-10-07:** the regen half is fixed - `step_creature_regen` (`world_runtime_creature_ai.cpp`)
now applies the three regen columns. The rest of this file is the original finding.

## what is wrong

`creatures` carries three regeneration columns - `regen_time`, `regen_percent`, `regen_tick` - and
they are authored across the whole creature table. `creature_service.cpp:59-61` reads all three into
`creature_template`. **Nothing else in `src/server/` ever reads them.** There is no regeneration tick
for creatures anywhere.

So the columns are content that silently does nothing. A designer setting a creature to heal is given
no feedback that it will not.

## how it was noticed

The user hand-authored a Training Dummy (creature 101) meant to be unkillable, and configured it two
ways at once: **999999 HP** and **`regen_percent 100.0` every `regen_tick 1000` ms**. Only the first
does anything. The dummy is unkillable in practice - nothing in the game deals 999999 - so the fault
is invisible in exactly the case that would have exposed it, which is why it is worth writing down
rather than leaving to be rediscovered.

## the same fault, in two more places

Found 2026-09-06 by the SQL agent writing migration 0057, by the identical test - one hit for the
read, one for the struct member, none anywhere else:

- **`base_crit_chance` and `base_crit_damage`** are read at `creature_service.cpp:42-43` and
  referenced nowhere but their declaration at `creature_service.h:26-27`. Two authored COMBAT knobs
  that do nothing, which is worse than the regen trio: a designer tuning a creature's crit behaviour
  gets silence, and melee already has crits for players.
- **`gold_min` / `gold_max`** are read into the template and never read again, because no inventory
  or currency system exists yet - `world_runtime.cpp:3274-3276` says so in a comment, and a kill pays
  experience only. This one is DIFFERENT in kind and should not be lumped in: it is deferred work with
  a known reason, not a column somebody forgot to wire. It is recorded here only so the next person
  measuring "which creature columns are inert" gets the same answer without redoing the search.

Everything else on `creatures` is genuinely consumed; the agent checked the whole row.

**And two on `status_effects`** - ~~found 2026-09-06 by the same test~~ **RESOLVED the same day**: both now ride the new `status_effects` cache resource and have their first reader. Left here only so the record shows what the fix was:

- **`positive`** - read at `spell_service.cpp:120`, declared at `spell_service.h:115`, used nowhere.
- **`internal_name`** - read at `spell_service.cpp:119`, declared at `:114`, used nowhere. It is
  documented in migration 0055 as the key for `status_effect.<name>.name` - **and no such
  localization row has ever been authored, and there is no status cache resource**, so `freeze` has
  had no name the client could show since the day it shipped.

These two are milder than the creature cases: both are DISPLAY fields blocked on the same missing
thing (a status catalogue the client can read), not gameplay knobs that silently do nothing. They get
their first reader when that cache resource is built for the aura wave.

## why it matters beyond the dummy

- Every creature's authored regen is inert, so creature durability is uniformly lower than the
  content says it is.
- A migration that records the intent (0056 does) is correct and will start working the day regen
  lands - which means the dummy's behaviour will CHANGE silently when it does. That is fine for a
  dummy and would not be fine for a balanced creature.

## where it lives

- The read with no consumer: `src/server/creature_service.cpp:59-61`.
- The columns: `stage/server/db/world/` creature schema; the Training Dummy row is `0056_training_dummy.sql`.
- Player regeneration is separate and is NOT implicated - this is creatures only.

## what is NOT known

- Whether creature regen was deliberately deferred or simply missed. No decision record mentions it.
- What the three columns are meant to mean together - `regen_time` versus `regen_tick` is not
  self-evident, and both being present suggests a delay-then-repeat shape that should be pinned down
  before anything is built against it.
- Whether any creature's authored values are balanced for a world where regen works; they have never
  been exercised.

## a related floor that data cannot reach

`creature_experience_award` ends `return std::max<long long>(1, award)` (`world_runtime.cpp:3697`),
so a creature authored at `experience_min/max = 0` still pays **1** experience per kill.

**RESOLVED by the user, 2026-09-06:** *"Exp should still be 0 if the data authors it so. So if max is
0, then the experience reward should return early."* The award returns **0 immediately when
`experience_max == 0`**, before the floor. The floor itself stays for every creature that does grant
experience - it exists so a small award never rounds away to nothing, and that is still right. What
was wrong was letting it overrule an author who wrote zero on purpose.

The distinction worth keeping: a floor is for a computed value that came out too small; it is not a
licence to overrule declared content. `0` in the row is a statement, not a small number.
