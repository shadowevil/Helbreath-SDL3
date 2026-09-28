# server tuning values - why they are what they are

_Part of the decisions ledger. Index: `.claude/design/decisions.md`._

The world server's named tuning constants (`world_runtime`'s private static members) say what they
are in one line; the incidents and rulings that set them live here. Moved from source comments by the
2026-09-28 short-comments sweep.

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

### spell_tuning::summon_max_per_caster, original Magery/20 cap (`src/server/combat_config.h`)

HOW MANY CONJURED CREATURES ONE CASTER MAY HOLD ALIVE AT ONCE. It is a bound on the world AND a
balance dial, and the second is why it is data: 1999 capped followers at Magery/20
(working/reference/original/HGServer/Game.cpp:19214), which is a SKILL-derived number - so how many a caster
gets is a POWER question, and only "not unbounded" is the safety one. This is the single value that
becomes a lookup on the day skills land. 0 disables summoning outright, which is a legitimate setting.

### spell_tuning::summon_default_lifetime_ms (`src/server/combat_config.h`)

A summon whose spell_outcomes row authors no duration_ms lasts THIS long. 0 on the row means "the
author did not say", never "forever": a permanent conjured monster is the accumulation the cap above
exists to prevent. Generous on purpose - long enough to fight beside, short enough that a logged-out
player leaves nothing behind for more than a minute. Must be positive.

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
