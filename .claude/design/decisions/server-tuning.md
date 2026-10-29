# server tuning values - why they are what they are

_Part of the decisions ledger. Index: `.claude/design/decisions.md`._

The world server's named tuning constants (`world_runtime`'s private static members) say what they
are in one line; the incidents and rulings that set them live here. Moved from source comments by the
2026-09-28 short-comments sweep.

_ASSESSED 2026-09-28 (server batch G3) at ~21 KB (re-measured 2026-10-29: 40,379 bytes, so the reassess trigger below has fired; verdict stands until a reviewed split). KEPT WHOLE: every section is a short, independent story
about ONE named constant or gate, found by its heading rather than by reading the file start to finish: a
sidecar split would trade this for a folder of files a few hundred bytes to a couple of KB each, more hops for
no cohesion gained (documentation standards sect. 6). Reassess if any one section's own story grows past what
the rest of the file carries combined._

## worldserver.json: the key table, the two files and the reload - 2026-10-01 (HB-0262)

**The key list is not kept here.** `world_key_table()` (`src/server/world_config.cpp`) is the one source for every
key's default, unit, range, reload class and one-line description; the tracked `bin/server/worldserver.json` is
GENERATED from it (`worldserver.exe --write-default-config <file>`, a Release build) with a `//` comment above each
key, so read that file for the list. This section records only why the mechanism is the way it is. Layout and the
operator's view: `.claude/docs/environment.md` sect. 3.2.

- **Two files.** `worldserver.json` is every key at its default, tracked. `worldserver.local.json` beside it is
  untracked (`.gitignore`), holds only the keys this machine changes, and lies over the first: objects merge key by
  key, a `{stat: weight}` map is replaced whole. So a tuning experiment never shows up in `git status`.
- **A bad file is refused whole.** Syntax error, wrong type, value out of range, or a cross-key rule broken: at boot
  the server logs every fault with file and key (or line) and exits with code 78, which `dev_servers.ps1` treats as
  "do not restart" (a restart loop on a typo helps nobody); on a running server nothing is applied and the running
  config stays. It never falls back to defaults: the old loader did, on any parse error, silently.
- **Unknown keys warn**, in every block, and are otherwise ignored - a typo is visible and harmless.
- **Reload.** The loop polls both files' time and size every 2 s (`config_reloader::poll_interval_seconds`), acts on a
  change once it has held still for one poll (an editor's save is several writes), skips a save whose content hash
  did not change, and swaps the whole config between two ticks (`world_runtime::apply_config`). Every changed key
  is one log line: `config: <key>: <old> -> <new> [<class>]`.
- **Four classes.** `[live]`: the next read sees it. `[applies to new only: ...]`: stored state keeps the old value
  (a creature's rolled HP, a countdown already running), and the line says which. `[needs a restart: clients or live
  state hold a copy]`: the 19 keys a client mirrors or a session derived from (pool formulas, cast timings, stat caps,
  the level curve); logged and NOT applied until batch 2 brings the client push. `[needs a restart]`: process wiring
  (ports, database, assets), logged and not applied.
- **Lowering a cap is refused.** `combat.stat_caps.per_stat` / `.total` and `experience.max_level` cannot drop below
  the highest value any character holds (scanned from `characters` at boot, raised as players enter, allocate and
  level); the key keeps its old value with a warning and the rest of the reload applies.
  `experience.points_per_level` is retroactive (spendable points are derived), so its change is logged loudly.
- **New keys in batch 1, all seeded with the constant they replace**, so behaviour is unchanged until one is edited:
  `creatures.attack_min_seconds` 0.6, `attack_variance_ms` 700, `wander_stay_chance` 0.25, `sleep_grace_seconds` 60,
  `activation_view_percent` 150, `respawn_jitter_ms` 3000; `players.arrival_grace_seconds` 10;
  `combat.durability.weapon_wear_per_hit` / `armor_wear_per_hit` 1; `combat.death.revive_hp_fraction` 1.0;
  `experience.creature_defense_softness` 50, `level_up_full_heal` true; `chat.rate_period_seconds` 2, `rate_burst` 3;
  `sim_report_seconds` 60 (retired 2026-10-07 with the sim report line).
- **HB-0390 keys (2026-10-07):** `creatures.spawn_active_seconds` 60 (a fresh spawn stays awake this long unseen;
  new creatures only) and `creatures.boot_spawn_window_seconds` 180 (3 minutes since 2026-10-08, user: "60s is not enough for boot up"; every map respawns and every creature is awake
  for this long after boot; needs a restart). Why: `creature-spawning.md`, the HB-0390 entry.
- **Three global creature factors** (user, 2026-10-01), 1.0 = as authored: `creatures.damage_factor` multiplies the
  roll at the swing (live); `creatures.health_factor` multiplies the max HP a creature rolls as it spawns (new
  spawns only: a living creature keeps its pool, and a creature's experience follows its effective HP, so a raised
  factor raises the reward inside its band); `creatures.respawn_rate_factor` divides a respawn countdown as it
  starts (2.0 = half the wait; countdowns already running keep theirs).
- **`loginserver.json`** gets the same table, comments, unknown-key warnings and optional `loginserver.local.json`;
  every key is restart class and nothing reloads. `password_pepper` has a default only on a first run: an existing
  file that lost it is refused, since a fresh pepper would invalidate every stored password.

### creature regeneration - BUILT, both choices ruled (2026-10-01, ruled 2026-10-03, HB-0262, HB-0283)

The template columns `regen_time` / `regen_percent` / `regen_tick` were loaded and never read. Now
(`world_runtime::step_creature_regen`): a wounded creature that has neither taken damage nor held a target for
`regen_time` ms restores `floor(max_hp * regen_percent)` HP, at least 1, every `regen_tick` ms until full. HP only.
A summon and a corpse never regenerate. A wounded creature with regen authored is not settled, so it stays awake
until it is full; a creature already asleep does not catch up, and one woken wounded waits its `regen_time` first.
`creatures.regen_enabled` (default true, live) switches all of it off. The log says when a creature starts,
finishes or is interrupted (debug), never per tick. 1999 for comparison: every 15 s, +dice(1, HitDice), never a
summon (`Game.cpp:9005`).

**The user's rulings (2026-10-03, HB-0283), both as built:**
`regen_clock_restarts(harmed, holds_target)` - taking damage OR holding a target restarts the wait: "A creature
should regen only when not in combat. When it combat they should not regen." A paralyze with no damage does not
restart it, but the paralyzed creature still holds its target, so it does not regenerate.
`regen_share_of_max_hp(regen_percent)` - a FRACTION (0.01 = 1% a tick): "Ideally a fraction, so that we can fine
tune." The data fits it: 100 creatures carry 0.01, and `training_dummy` carries 100 ("full in one tick").

Measured (self-test `creature regen measured`, 1 hp to full from the moment it is left alone): slime (4-18 hp,
wait 5 s, 1 hp a tick) 7.0 s to 21.0 s; demon (680-3060 hp, wait 60 s) 173.0 s at 680 hp (6 a tick) and 161.0 s at
3060 hp (30 a tick). At 1% a tick every creature is full about 100 s after its wait; the floor makes small pools a
little slower or faster.

## movement floor is a token bucket (`move_burst_steps`, `loop_hitch_warn_seconds`) - 2026-09-08

Normal walking produced five false speedhack refusals in 170 steps, all inside a repeating ~5 s stall
window: a stall swallowed 700-900 ms, and the two steps after it arrived 36 ms and 79 ms apart. A strict
minimum gap between steps punished the catch-up after the server's own stall. The floor became a token
bucket - `move_burst_steps` is how many step floors may be banked ahead of real time - so a burst after
a stall is accepted while sustained over-speed is still refused. `loop_hitch_warn_seconds` exists
because the stall itself was only diagnosable by cross-referencing log timestamps by hand; the server
now logs a hitch when servicing clients is delayed past it.

## crowd entry search radius (`tile_recovery_radius_tiles` = 30) - 2026-09-15

1000 fresh characters landed on ~26 tiles of one row (~38 players per tile), because every fresh
character resolves to the same starting-map initial point. Entry now searches a ring outward for a free
tile. A radius of 12 was tried and rejected by the user the same day: in a crowd it still left hundreds
refused entry outright. 30 is the ceiling chosen. (Bug record: `.claude/design/bugs/0013`.)

## spell aim tolerance (`spell_target_tolerance_tiles` = 1) - 2026-09-07

User: "That avoids having to lead your targets too much." One tile (Chebyshev) of drift between the
aimed tile and the target's tile is accepted when a spell resolves. It is a tolerance for aim drift,
not a homing chase, and is not to be hardened into a stricter check (PM ruling, same date).

## rationale filed from server code (2026-09-28)

_Moved verbatim from source comments by the 2026-09-28 short-comments sweep (server batch G1); the code keeps a one-line summary._

### regen_config amount_bonus_max/interval_cut_max, doubled seeded values (`src/server/combat_config.h`)

The two CEILINGS the weight maps scale. Each is the most its axis can move, reached only by a character
at the cap in EVERY stat its map names. (interval_cut_max was formerly applied once PER regen stat, so
two capped stats reached twice it; the seeded values doubled when the maps landed, which is what keeps
a character capped in every named stat regenerating exactly as before.)

### criminal_config fields, original 1999 source citations (`src/server/combat_config.h`)

How long a PvP aggression mark lives. When A damages player B, B remembers A for this long; while the
mark stands, B may strike or KILL A back with no brand, and every further blow from A refreshes it.
5 minutes is OUR number, from .claude/design/combat_design.md "Resolved forks" 1, not the original's - the
1999 server has no aggression record of any kind (working/reference/original/HGServer/Client.h carries no
attacker field, and ApplyPKpenalty at Game.cpp:24877 never asks who swung first)."
"How much the killer's counter moves per branded kill. The original increments by exactly one:
`m_pClientList[sAttackerH]->m_iPKCount++` (working/reference/original/HGServer/Game.cpp:24891)."
"The counter's ONLY decay in the original: a criminal sheds exactly one count each time they die, by
a player's hand or a creature's (working/reference/original/HGServer/Game.cpp:25223-25224 in Crusade mode and
25234-25235 otherwise, both inside ApplyCombatKilledPenalty, which ClientKilledHandler calls on both
death paths at Game.cpp:16156-16224). There is NO decay with time and none with play: the only other
writes to m_iPKCount in the whole server are the increment above, the zero at character creation
(Client.cpp:49) and the load from the character file (Game.cpp:6662).

### combat_config::creature_min_sight_range_tiles = 4 - user, 2026-10-01 (`src/server/combat_config.h`, HB-0265)

User: "we need to create a floor for range - which I feel like 4 is a good floor for mobs." THE LEAST AGGRO RADIUS
AN AGGRESSIVE CREATURE GETS, in tiles (Chebyshev), whatever `creatures.sight_range` authors: slime and giant_ant
author 2 and amphis 3 (aggressive creatures span 2..9 across 77 templates), which let a player stand two tiles from
a hostile monster unnoticed. It is applied in `apply_creature_template` - `aggro_radius = max(floor, sight_range)`
when `is_aggressive` - the one list a fresh roll, the boot resume from `hb_gamedata` and a content reload of
creatures all go through, so the three can never disagree. AUTHORED DATA IS NOT CHANGED: lower the key and the
authored values show again. A PASSIVE creature keeps its authored value, since it never acquires on sight and the
radius means nothing for it. `worldserver.json` key `combat.creature_min_sight_range_tiles`; 0 is legal and means
"no floor"; a negative value keeps the seeded 4 with a warning. It is read at boot (the combat block is not
reloaded live).

### combat_config::creature_post_retry_seconds = 30 - user, 2026-10-01 (`src/server/combat_config.h`, HB-0274)

User: "we should make them stand next to the desired tile and have it check every 30 seconds to try to move into it
again". THE SECONDS BETWEEN THE TRIES A POSTED CREATURE MAKES AT A POST ANOTHER BODY HOLDS. A creature with no wander
radius (a guard, a keeper, a dummy) whose post is occupied stands beside it - which counts as back, so a leash pull
ends there - and looks at the post again this often: free, it walks onto it on one path search; still held, it
stays and searches for nothing. Between tries it runs no path search at all, which is the point of the wait: before
HB-0274 a guard beside a held post planned the same blocked path every step delay. A post that frees between two
tries is taken at the next one, so the worst case is this many seconds of a guard standing one tile off a free
post. `worldserver.json` key `combat.creature_post_retry_seconds` (a number, fractions allowed); zero or a negative
value is refused by the key table (range: above 0, up to 3600). Live: a save of the config files reaches the
running server. A sleeping creature is not ticked, so its tries wait until a player wakes it. Behaviour:
`decisions/creatures-and-npcs/creature-movement-fixes.md` (HB-0274).

### combat_config::creature_chase_give_up_seconds = 10 - user, 2026-10-01 (`src/server/combat_config.h`, HB-0278)

User, approving the PM's proposal as written ("This are perfect"): "If a chasing creature has made no progress for
10 seconds (it has not got closer to its target and has not landed or attempted a hit), it gives up. [...] The 10
seconds is a config value.", then "That's fine" to "A completed step toward the target counts as progress, so
only a stuck creature gives up.", and, narrowing it to terrain the same day: "The far away creatures is fine for the
30s but up close that means people can't kite groups properly". THE SECONDS A CHASE THE TERRAIN OFFERS NO PATH FOR
MAY GO WITHOUT PROGRESS BEFORE THE CREATURE GIVES UP. The clock runs only while the chase's last path search stopped
short of the target (water, walls); a creature kept away by other creatures or players alone never gives up, and a
path that reappears starts the window over. Without a path, progress is a step of the chase, standing nearer the
target than at any earlier decision, an attempted strike, or standing in reach of the target; the clock is paused
while a status roots the creature. So the value is how long a WALLED-OFF creature holds its target: measured, a
slime gives up 10.4 s after its last step. Outside its wander range the give-up is a leash pull; inside it, it is
not. `worldserver.json` key `combat.creature_chase_give_up_seconds` (a number, fractions allowed); zero or a
negative value is refused by the key table, since zero would end every walled-off chase at its first
decision. Live. Behaviour and measurements:
`decisions/creatures-and-npcs/creature-movement-fixes.md` (HB-0278).

### combat_config::creature_give_up_ignore_seconds = 30 - user, 2026-10-01 (`src/server/combat_config.h`, HB-0278)

User: "Yes" to "Ignore that particular target for a while after giving up (30 s as a config value)", and then
"Arriving home ends the ignore early; a creature that was already home serves the full 30 seconds". THE MOST SECONDS
A CREATURE WILL NOT ACQUIRE AGAIN THE TARGET IT GAVE UP ON. A creature that gave up INSIDE its wander range serves
all of it; one that gave up OUTSIDE it serves it only until it is back in its wander range, if that comes sooner
(measured: home, and the target taken again, 1.2 s after the give-up when home is a step away). Without the value
a creature that gives up inside its wander range took the same unreachable target back at the same decision
(measured: 11 takes and 10 give-ups in 120 s). One target is remembered, the latest give-up; every other target is
acquired as usual, and a blow from the ignored target is still answered. Measured with 30, inside the wander range:
3 takes and 3 give-ups in 120 s, the longest wait 34.2 s, the creature wandering and settled in between.
`worldserver.json` key `combat.creature_give_up_ignore_seconds` (a number, fractions allowed); zero or a negative
value is refused by the key table, since zero would take the target back at once. Live. Behaviour:
`decisions/creatures-and-npcs/creature-movement-fixes.md` (HB-0278).

### world_runtime::unreachable_goal_node_budget = 2000 - measured, 2026-10-01 (`src/server/world_runtime.h`, HB-0266)

THE NODES A CREATURE'S PATH SEARCH MAY EXPAND TOWARD A GOAL ITS MAP'S REGIONS SAY CANNOT BE REACHED. Such a search
can only ever return a partial path - to the reachable tile nearest the goal - and under the full 20000-node budget
it spent all of it finding that tile: on `icebound` 23 of 1322 bench searches did, each a chase toward a player
standing in a cut-off pocket, costing 131-145 ms apiece in Debug. Replaying those 23 at smaller budgets, the partial
path was IDENTICAL to the 20000-node one at 1000 nodes and above in 23 of 23, and differed in several at 500; 2000
is twice the smallest budget that changed nothing. It is a constant and not a `worldserver.json` key: it trades
search time against how good a hopeless chase's last step is, which is not a thing an operator tunes. Reachable
goals keep the full budget and are untouched. Fourteen other maps probed the same way had no full-budget search.

### spell_tuning::summon_max_per_caster, original Magery/20 cap (`src/server/combat_config.h`)

HOW MANY CONJURED CREATURES ONE CASTER MAY HOLD ALIVE AT ONCE. It is a bound on the world AND a
balance dial, and the second is why it is data: 1999 capped followers at Magery/20
(working/reference/original/HGServer/Game.cpp:19214), which is a SKILL-derived number - so how many a caster
gets is a POWER question, and only "not unbounded" is the safety one. This is the single value that
becomes a lookup on the day skills land. 0 disables summoning outright, which is a legitimate setting.

### summon_tuning::lifetime_minutes, user quote 2026-10-08 (`src/server/world_config.h`, `summons.lifetime_minutes`)

"a time limit of 10m per summon when they were summoned" (HB-0412). Every summon lasts this long from its
conjuring, whatever its spell_outcomes row authors in duration_ms (the seeded rows say 5 minutes and are no
longer read for this). Default 10, range 1 to 1440, applies to summons conjured after a change. It replaced
`spell_tuning::summon_default_lifetime_ms`, retired 2026-10-08.

A summon is also dismissed when its online summoner is on another map or farther than
`summon_abandon_radius_tiles` (2 x the streaming radius, `world_runtime.h`; user 2026-10-08: "double the render
distance as a rule of thumb, then despawn"), checked once a second. A logged-out summoner's summon stays until
its lifetime ends, so a relog keeps it.

### spell_tuning::summon_placement_radius_tiles, user quote 2026-09-08 (`src/server/combat_config.h`)

HOW FAR FROM THE SUMMONER THE PLACEMENT SEARCH LOOKS FOR A FREE TILE, in tiles (Chebyshev), when a
summon is conjured (user, 2026-09-08: *"It should spawn on a free tile near the summoner"*). The
search walks outward ring by ring and takes the first free tile, so this is the distance at which it
GIVES UP rather than a distance it aims for - on open ground a summon always appears adjacent.

IT IS THE DIAL AND NOTHING ELSE HERE IS. What counts as free - passable ground, one body per tile -
is CORRECTNESS and stays in code with its reason stated at the search; how far a conjuring reaches
is a feel and balance question ("can I put a wolf on the other side of that wall?"), and 3 is chosen
as roughly a doorway plus its approach. Must be positive: a radius of 0 searches nothing at all and
would refuse every summon on open ground, which is a disabled spell rather than a tight one (the way
to switch summoning off is summon_max_per_caster 0, which says so).

### spell_tuning::summon_follow_distance_tiles, user quote 2026-09-08 (`src/server/combat_config.h`)

(section header cut alongside: "--- THE THREE PET DIALS (user, 2026-09-08: *"should follow the summoner at least 2 tiles in toe"*) ---")
"HOW CLOSE A SUMMON HEELS, in tiles (Chebyshev). It closes the gap only while it stands FURTHER than
this from its summoner, so this is both the trailing distance and the stopping distance. The user's
"at least 2 tiles" is the SEED, not the rule - 1999 closed at a gap of 3 or more
(working/reference/original/HGServer/Game.cpp:10366), which is the same 2-tile heel read from the other end.
It is a feel number before it is a balance one: too small and the pet treads on its owner's heels in
every doorway, too large and it arrives after the fight. 0 is legal and means "stand on top of me"
(it still cannot share the tile - see the yield rule in handle_move); negative is not."

### spell_tuning::summon_leash_tiles (`src/server/combat_config.h`)

HOW FAR FROM ITS SUMMONER A SUMMON WILL CHASE before it breaks off and heels again. This is the
summon's leash, and it deliberately REPLACES the creature leash for a summon: an ordinary creature
is anchored to its spawn tile, and a pet anchored to the tile it was conjured on would run home
while its owner walked away - which is the opposite of a pet. Seeded at the default creature
chase_distance so a summon ranges no further than the monster it was rolled from. Must be positive:
0 would break the chase off on the tick it started.

### spell_tuning::summon_retarget_delay_ms (`src/server/combat_config.h`)

THE FLOOR BETWEEN TWO INHERITED TARGETS, in milliseconds. A summoner attacking two things in turn
would otherwise flip their pet's target on every swing and it would close on neither. It gates
inheritance ONLY - the summon's own aggro and its retaliation are untouched. 0 is legal and means
"always take the newest thing my owner touched", which is a legitimate (twitchier) setting.

### spell_tuning::summon_defends_summoner, user quote 2026-09-08 (`src/server/combat_config.h`)

DOES A SUMMON DEFEND ITS SUMMONER? The user asked for *"should attack what the summoner attacks"*
and did NOT name the other half - something attacking the SUMMONER. Shipped ON, because a bodyguard
that watches its owner get hit is not a bodyguard, but shipped as a SWITCH rather than as a rule
precisely because it is the half nobody asked for: if it turns out to make summons feel like they
have a mind of their own, it goes off in worldserver.json rather than in a rebuild. Off leaves
inheritance purely offensive (the summon takes what its owner attacks and nothing else).

### spell_tuning::resurrect_hp_fraction, original source citations (`src/server/combat_config.h`)

THE HP A RESURRECTED PLAYER STANDS UP WITH, as a fraction of their maximum. HALF is 1999's number on
both of its resurrection paths (Game.cpp:19981 for the spell, 46886 for the wand) and is the whole of
what makes the spell weaker than walking home: the Revive button gives FULL hp at the town spawn,
this gives half where you fell, and what you buy with the difference is not losing your position.
A FRACTION rather than the divisor it replaced, so a tuner can author 0.75; in (0, 1].

### combat_config::dash_flat_bonus/critical_flat_bonus, original hit-ratio model (`src/server/combat_config.h`)

FLAT damage added on top of the rolled hand damage (not a percentage). The original did NOT scale
dash/critical by weapon skill: weapon skill fed the HIT RATIO (one point of skill = one point of
attacker hit ratio), and the critical's damage bonus was +level% plus a fixed percentage keyed on
WHICH weapon skill was used. We have neither skills nor a hit roll yet, so a flat bonus reads better
on low bare-hand damage; revisit when items + skills land (the hit roll belongs to the skills effort).

### combat_config::run_stamina_per_tile/hunger_percent_per_stamina, halved rate (`src/server/combat_config.h`)

stamina + hunger drain from running (data-driven so the economy retunes without a rebuild). Running (not
walking) spends run_stamina_per_tile SP per tile stepped (0.5 = 1 SP per 2 tiles). Every SP actually
spent drains hunger_percent_per_stamina hunger points (0.05 = 1 hunger% per 20 SP). Halved from the old
10-SP rate because passive regen now also charges hunger (see regen_hunger_percent), so the two together
keep the overall hunger burn in the same ballpark. Fractional debt is carried per session so the costs
accumulate smoothly across steps.

### stat_term_value vocabulary centralization (`src/server/combat_config.h`)

THE FORMULA VOCABULARY, IN ONE PLACE: which stat_block field a term key names, or nullopt when nothing
recognizes the key. `str vit dex int mag spi agi level` - the eight keys every data-driven formula in
worldserver.json is written in.

It exists because the list used to be written out THREE times - the parser's known-term array, the pool
formula's evaluator, and the regen weight ramp in world_runtime - each an independent if-chain over the
same eight names. Three copies of a vocabulary is three chances for a term to be accepted at boot and
then contribute nothing at runtime, which is a config that validates and does not work.

nullopt is 'contributes nothing', never an error: the parser has already warned about an unknown key
once, at boot, and an evaluator that met one has nothing useful to say a second time.

### parse_combat_config, MP regen weight split rationale (`src/server/combat_config.cpp`)

WHO DRIVES EACH POOL'S TWO REGEN AXES (see regen_weights). Shares are percentages of that axis's cap
and sum to 1.0.

MP is the authored one: MAG 65% of the amount and Spirit 25%, with the remaining 10% in INT and level
(the user's ruling, .claude/design/decisions/progression-and-stats.md). The INTERVAL map is that map with MAG
and Spirit SWAPPED - so Spirit leads the frequency in exactly the proportion MAG leads the amount,
which is the whole "Spirit controls both, but more on the frequency" rule in one readable line. INT
takes slightly more of the 10% than level does because INT is SPENT from the level-up pool - a point
the player chose not to put in MAG - while a level arrives on its own; a chosen stat should pay a
little better than an inevitable one.

### parse_combat_config, HP/SP regen map seeding (`src/server/combat_config.cpp`)

HP and SP are seeded to reproduce their PRE-MAP behaviour exactly, not rebalanced: the maps are a new
vocabulary here, not a new curve. HP's old rule was "VIT alone scales the amount; VIT and Spirit each
cut the interval by up to interval_cut_max", and {vit 0.5, spi 0.5} against the now-doubled 0.40 cut is
that same arithmetic for every possible stat pair. SP's only regen stat is Spirit, so it is a one-entry
map against an UNdoubled 0.20 cut - which is likewise exactly what it did before. A single-stat pool
needs no special case: there is simply nothing else in the map to share with.

### parse_combat_config read_pool, interval_cut_max meaning-moved detection (`src/server/combat_config.cpp`)

THE ONE FIELD WHOSE MEANING MOVED. interval_cut_max used to be applied once PER regen stat, so a
two-stat pool reached twice it; with the weight maps it is the TOTAL, and the seeded values for
the two-stat pools doubled to match. A worldserver.json written before the maps therefore carries
a number that now buys HALF what it used to, and it fails silently - as a pool that regenerates a
little less often than whoever tuned it intended.

The stale config cannot be spotted by a missing weight map, because config::load_or_create fills
missing keys from the defaults before this ever sees the json: an old file arrives here already
wearing this build's maps, with only its own interval_cut_max surviving. So the fingerprint is
the VALUE - a multi-stat pool authored below what this build seeds - which is also the honest
thing to say to an operator who lowered it deliberately.

### summoner_character_id, why character id not object id / no summoner_id field (`src/server/npc.h`)

--- CONJURED BY A SPELL (Summon Creature, #31 - spells.md 4.50 item 7) ---

A summon has NO spawn to belong to: spawn_id stays 0, nothing counts it against a spawn's cap, and
it is NEVER written to gamedata.spawned_creatures. That last point is the load-bearing one - a
persisted summon would be resurrected by every reboot for the rest of the world's life, and a
spammable INT 38 spell would fill the map with them one restart at a time.

All of these are runtime state that dies with the process, exactly like `statuses` above.

WHO OWNS IT, and it is the CHARACTER id rather than the object id for the reason ground_field
learned the hard way (world_runtime.h, ground_field::caster_character_id): an object id is minted
fresh by every world enter, so a summoner who relogs comes back as a DIFFERENT id and every rule
keyed on the old one silently stops recognising them. For a wall that meant relogging exempted you
from your own fire; here it would mean relogging orphaned your own pet AND exempted you from the
per-caster cap, so the relog would be the way to hold six summons instead of three. 0 = not a
summon, which is the single test the rest of the server uses (see is_summon()).

THERE IS DELIBERATELY NO `summoner_id` BESIDE IT. An object-id copy of the same link would be
correct on the day it was written and wrong the moment the owner relogged, and a stale field that
reads like an identity is how the two get used interchangeably. Anything that genuinely needs the
owner's CURRENT object id (a future nameplate tint, a pet frame) resolves it at the moment it is
needed: world_runtime::find_session_by_character(summoner_character_id)->entity.id().

### spell_outcome_def::max_hits_per_target_per_tick / _total, rider charging the cap - user, 2026-09-07 (`src/server/spell_service.h`)

--- THE THREE HIT CAPS COUNT DAMAGE APPLICATIONS ONLY (user, 2026-09-07) ---

All three are budgets of HITS, and outcome_kind::damage is the only kind that is one. A status, a
removal, a heal, a restore and an item grant resolve without spending from any of them, so a spell
capped at 3 can still land three damage rolls AND its rider. Charging a rider was the fault these
read as fixed: the rider sorts last, the damage ate the budget first, and no column value could
repair it (Mass Ice Strike would have needed 34). Enforced in one gated block in apply_spell_beat.

### spell_outcome_def::max_hits_per_target_per_strike - user, 2026-09-07 (`src/server/spell_service.h`)

--- THE PER-STRIKE HIT CAP (world.db migration 0073; user, 2026-09-07) ---

The most times ONE STRIKE may hit ONE target. 0 = uncapped, like its two siblings above. The user's
rule, verbatim: "The hits are per spawned projectile per target. So if a target is hit by multiple
projectiles, hits can be more than 2." A strike IS a spawned projectile - one strike, one beat, one
sprite (4.48) - so the cap is scoped to it and the counter restarts at each strike.

IT SITS ON THE SPELL, BESIDE THE OTHER TWO, even though a strike belongs to an outcome (PM,
2026-09-07). Splitting one family of caps across two tables is worse than one number reaching down
a level, and all three are read at the same point in apply_spell_beat.

IT COMPOSES WITH THEM, it does not replace them. _per_tick and _total span the WHOLE cast - every
outcome and every strike of it; this one is counted per (outcome, strike, target). All three are
tested and the tightest wins.

ON A NON-MULTI-STRIKE OUTCOME the whole outcome is one strike, so this reads as "per outcome, per
target" - which is NOT the same as _per_tick unless the spell has exactly one outcome, since
_per_tick also counts what every OTHER outcome landed on that target.

### spell_outcome_def::strike_step_ms, why authored not derived - possibly newer than spells.md 4.48's "no per-strike delay column" note (`src/server/spell_service.h`)

--- THE STAGGER, AUTHORED (world.db migration 0073; supersedes the derived one 4.48 shipped) ---

Milliseconds added per STRIKE, in roll order: strike i is due at its own tile's distance ramp PLUS
i * this. 0 reproduces the derived behaviour exactly, so every row that does not author it is
unchanged.

WHY IT IS A COLUMN AND NOT DERIVED. 4.48 said the stagger was free: beat_offset_of_tile ramps by
Chebyshev distance from the caster, so a strike that scattered further out is simply due later, and
no column was needed. That reasoning is arithmetically true and was wrong in practice, because the
spread it produces is bounded by the SCATTER, not by the volley. Inside Lightning Strike's 5x5 the
reach differs by at most 2 tiles - about 80 ms at the seeded beat_step_ms of 40 - and 80 ms across
six strikes reads to a player as one simultaneous flash (user, 2026-09-07: "Lightning strike happens
all at once instead of like Mass Magic Missile"). A derived stagger also SHRINKS as the scatter
tightens, which is backwards: the tighter the volley, the more the eye needs the strikes separated
in time to count them at all. So the rhythm of a volley is now authored next to the volley.

IT IS ADDED TO THE RAMP, NEVER SUBSTITUTED FOR IT. The ramp is the flight from the caster and it is
still real; this is when each strike is THROWN. Both terms go into one expression, because an
offset_ms is an ARRIVAL time (4.44) and the damage deadline is the same number - the picture and the
damage cannot be allowed to drift apart over a long volley any more than over a short one.

### the hit-cap gate ordering, in `apply_spell_beat` (server batch G3, 2026-09-28)

_Moved verbatim (condensed) from `world_runtime.cpp`'s `apply_spell_beat` comments; extends the three hit-cap
entries above with WHERE and WHEN they are charged, not just what they count._

The kind gate (caps count `outcome_kind::damage` only) sits ABOVE the outcome-kind switch, gated on kind -
`continue` abandons the application, which a case's `break` cannot. Before the fix: Cancellation's four
`remove_status` outcomes left one ward standing under a cap of 3; Blizzard lost two of its own damage rolls to
six applications on the aim tile. `heal`/`restore_pool(hp)` spend neither cap - they are deliberately
redundant routes to one pool (spells.md 4.38), so charging one would let an author dodge the cap by the other
spelling. 0 (uncapped) matches 1999's three rolls (corridor + area + aimed tile) on a target on the aim tile.

The hit-cap counter lives on the PENDING CAST, spanning every beat. A target straddling two tiles is struck
on both (summing to one full hit) and spends TWO of the budget - the flagged simplification (spells.md 4.4b);
fractional charging would be fairer and fiddlier.

All three hit caps are charged ABOVE the resist roll - a resisted hit still reached the target and still
costs, or a target could be pelted indefinitely by a spell it keeps resisting.

Every per-victim log line is stamped with which hit-cap spend it made (or none) - "cap 3, four outcomes
landed" is otherwise unreadable; a status/removal/restore/grant states it spent nothing.

### regen in `world_runtime`: level's own ramp, empty pools, hunger cost (server batch G3, 2026-09-28)

_Moved from `world_runtime.cpp`'s `regen_weight_fraction`, `regen_pool` and `regen_players` comments. The config side (seeded maps, meaning-moved ceilings) is in the three `parse_combat_config` / `regen_config` entries above._

**Level ramps between its OWN ends (1 to max_level), not between the stat floor and the stat cap.** Every other
term ramps from `character_stat_base` to the per-stat cap (`stat_ramp`, the same ramp STR melee scaling
uses); `level` is the one term `regen_weight_fraction` asks about by name. Run level through the stat ramp and
every character below level 10 would sit at the very bottom of it while a maxed one (level 160) reached only four
fifths of the way up - level's authored share would then mean something quite different from every other term's.
Because every ramp is 0..1 and the shares sum to 1.0, each character lands between none and all of the cap IN
PROPORTION TO THE SHARES, which is what makes "MAG is 65% of MP regen" literally true and not approximately so. The
shares are meant to sum to 1.0 (parse warns), and the result is clamped anyway: "a cap that an authoring slip
can exceed is not a cap". A ramp whose cap sits at or below its floor is a step, never a division by zero.

**An EMPTY pool still regenerates; only HP has a death guard, and it lives at the call site.** Recovering from
exhaustion is the whole point of regen, and `regen_pool`'s old `<= 0` guard froze a live player's emptied SP and
MP at 0 (the earlier "0 never regenerates" bug). HP is the only pool that must not tick when the player is
dead (revive restores full HP), so that rule is `regen_players`' own check on `session.dead`. HP streams via
`entity_hp` (the client turns it into the green heal float); MP and SP stream via `vitals_update`; SP regen
also pauses for a config-driven window after a running step (regen only while not running).

**Recovery costs hunger: 1% of max hunger, charged ONCE per tick.** Any regen tick that restored at least one
point in any pool spends `regen_hunger_percent`, not once per pool - the gentlest reading of "recovering
anything costs hunger", consistent with hunger being the fuel for all regen. It is bounded at the 0 floor:
regen still fires at empty hunger, it just cannot charge past the floor (hunger never goes negative). This is
why the running stamina rate was halved (see "halved rate" above).

### the per-cast hit counters are never cleared - flagged, not fixed (server batch G4, 2026-09-28)

**The per-cast hit counters are never cleared, so
`max_hits_per_target_per_tick` and `_total` read the same number.** `pending_cast::hits_this_tick` spans the WHOLE
cast, not one tick, which makes the two caps functionally interchangeable. Nothing exposes it today: `tick_count`
is 1 on all 34 spells and the runtime never reads that column, so there is no second tick to clear against. The
clear belongs to whichever change first makes `tick_count > 1` do something - adding it now would be a no-op that
looks like the two columns are already distinguished. Both counters live on the pending cast (not as locals in
the resolver) because the caps are per ENTITY per cast and a beat schedule spreads one cast over a second; a
beat-local counter would reset in the middle of what it is counting. Only `outcome_kind::damage` charges either
map, and every write is inside the one gated block in `apply_spell_beat` - a second site would reintroduce the
Chill-rider fault (damage strikes eating the budget ahead of the rider).

### two config bounds and one derived cap, with their reasons (server batch G4, 2026-09-28)

`resurrect_hp_fraction` is bounded to (0, 1]: above 1.0 stands a player up past their own maximum, which no other path in the server can do; at or below 0 the floor of 1 hp makes the spell raise people at one hit point, which reads in play as a bug and not as a hard setting. `stat_cap_total` = 560 is derived, not chosen: 7 stats x base 10 + creation 10 + max_level 160 x 3 per level (70 + 10 + 480). (`creatures-and-npcs/melee-combat-core.md` still says "200/610 stat caps" from phase 4a; 560 is the current value in `combat_config.h`.)

## map population band - user rule, 2026-10-08 (HB-0416)

"50% is the target, 75% is the limit. If a map falls below 50%, we increase random spawns until we are at or above
50%. If it's above 80% we drop the random spawns or reduce spawners limits until we hit 75%" - "That's the concrete
rule for all maps" (user, 2026-10-08). Towns and farms included.

- Map limit (`map_creature_limits`) = clamp(ceil(target / 0.75), 100, 1000), target = walkable / density, curve C
  (70 tiles per creature at 15k-40k walkable, down to 55 for tiny maps, up to 130 at 80k+). The 100 floor exists "so
  that tiny maps never hit their cap with the curve".
- Fixed spawns have priority: over 80% cuts random spawns first, then scales fixed spawners proportionally.
- Every non-player creature counts, summons included; at the limit summons are refused.
- Any spawn data change is checked against the band; full rulings are in the HB-0416 ticket body.
