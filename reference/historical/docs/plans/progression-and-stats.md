# progression: stats, itemization, mastery + professions (PLAN, 2026-07-01, user-directed)

_A design plan, not yet implemented. When it lands or evolves, update it here and add a one-line
pointer from `docs/decisions.md`. Sibling to `docs/plans/leveling-and-experience.md`: that plan owns
the XP curve and the level-up loop; THIS plan owns what a level-up GRANTS and how power is expressed._

## the one ruling everything hangs on

**Stats own identity. Gear owns only a small, capped bonus.**

Write this on the wall first, because every other decision falls out of it: it sets the power budget
(stats primary, gear hard-capped), it is why gear requirements are thresholds your allocated stats
clear (not stat-sticks you buy), it makes the gear cap non-negotiable so the faction war stays
skill-decided, and it is the single thing that keeps this Helbreath instead of WoW or Albion in an
HB skin.

## 1. the stat system

Classless -- there is no class object; the "classes" are emergent stat builds. Seven stats, each
starting at BASE 10, per-stat hard cap 200 (see open questions re: 300). Each stat owns a clean job:

| stat | owns | notes |
|---|---|---|
| Strength | melee damage + weapon wield-gate | + light stamina |
| Dexterity | accuracy (ALL attacks, incl ranged) + evasion | contested: attacker DEX vs defender DEX (the original's hit model) |
| Vitality | HP + HP regen + damage mitigation | + light stamina; the survivability stat |
| Spirit | stamina (primary) + support/heal spell power | + a small slice of mana & HP regen; the "life-force" stat |
| Intelligence | caster CORE: spell/staff ACCESS + base spell power + efficiency + mana | scales CONTINUOUSLY (higher = strictly better spells/staves), access reads RAW INT, practical range ~150-200 |
| Magic | offensive spell-damage amp + spell hit + mana pool/regen | the nuker's power stat (the caster parallel to STR) |
| Agility | ranged damage + fire rate + mobility | the archer's power stat |

Two shared "everyone wants a little" stats hold it together: VIT (survivability) and DEX (hit/evade);
Spirit becomes a third light tax (stamina). Every other stat is SOME archetype's primary, which is
the test a stat has to pass to exist.

FUTURE (needs the cache system): a brief per-stat DESCRIPTION shown as a subscript line beneath each stat
in the Level-Up allocate panel (and the Character sheet), telling the player what the stat feeds -- a
condensed form of the "owns" column above (e.g. Strength -> "Melee damage and how much you can carry").
These are SERVER-AUTHORED content delivered via the cache (like item/NPC descriptions), NOT lang.json --
so a designer can re-word them without a client rebuild -- and render at a smaller, dimmer type than the
stat name. Deferred until the cache lands; the allocate/sheet layouts leave room to add a line per stat.

## 2. archetypes (emergent) = the starter presets

Five recognizable builds fall out of the lanes and double as onboarding presets ("pick an archetype,
get a sane allocation"). Still classless -- a preset is a starting point, not a lock.

- **Warrior**: STR primary; DEX + VIT mid.
- **Archer**: AGI primary (damage); DEX mid (accuracy + evade, so the warrior's higher DEX does not
  just delete you); VIT.
- **Mage (offensive)**: INT core (access + power); MAG (damage amp).
- **Support**: Spirit primary (heal/support power); INT (~150, access to the good heals); a little
  MAG (mana).
- **Battlemage**: a swing-caster. Wields a STAFF whose on-hit effect casts a spell; the effect needs
  ~150 INT. STR/VIT + the magic weapon carry it. A swing (<1s) is faster than a mage's cast (1-2s),
  so a battlemage lands ~2 procs per mage nuke -- SUSTAIN vs BURST. High armor, but its raw melee is
  a notch below a pure Warrior and each proc is modest (2 procs < 1 nuke), so "armor + magic" stays a
  sidegrade, not a god. Its magic being GEAR (the staff effect) rather than the caster stats is what
  keeps it a clean two-pillar build instead of an all-mids master-of-none.

## 3. the build economy (points budget)

Target shape: a build is **1 primary (~200) + 2 mid (~100) + a few player-chosen light splashes
(~50)** -- a thinking spread, NOT "slam two stats and dump."

- Cost to raise a stat from base 10 to X = (X - 10). Maxing one stat = 190.
- Free allocatable points = points_per_level * levels + 10 at creation.
- **Decision: 160 levels at 3 points/level -> ~490 free points.** That funds the intended spread
  (190 + 180 + 120 = 490) as a WHOLE-number scheme, and stays UNDER the 570 that would fund a
  zero-waste triple-max.
- Why not 4/level: 4 * 140 + 10 = 570 = exactly three maxed stats (3 x 190) -- a clean triple-cap,
  the anti-goal.
- Why 160 levels, not 3.5/level: it hits ~490 at a whole 3/level (no half-point banking exploits or
  alternating-grant gaming), and level count is trivially tunable in alpha.
- Note: the two-stat glass dump (2 x 200 = 380) is affordable at EVERY budget from 3/level up. The
  point count cannot block it -- which is the whole point of section 4.

## 4. anti-dump: a combat-formula job, not a points knob

The load-bearing lesson: **the point budget can AFFORD a spread but cannot FORCE one.** No
points_per_level value walls off the two-stat glass dump. Forcing the spread to WIN is a job for the
combat formulas, not the point economy.

The mechanism (for combat-tuning time, not now):

- **Smooth, CONCAVE diminishing returns baked into the real formulas** (damage, HP, accuracy, mana),
  tuned so the SECOND 100 of a single stat yields less marginal value than the FIRST 100 of a
  complementary stat. Use a curve (e.g. value ~ raw^0.8), NEVER a hard knee -- a knee makes raw-100 a
  Schelling "park here" point and produces a one-knee monoculture.
- **Applied UNIFORMLY, including INT.** No carve-out -- an exempt stat becomes the new dump lane. Keep
  INT "continuous" by gating spell/staff ACCESS on RAW INT while its raw->power scales concavely like
  every other lane.
- **Asymmetric + an HP floor.** Pure-output stats (STR/AGI/MAG) decay HARDER than survival stats;
  give HP a base floor independent of VIT. That is what actually lengthens fights and cuts one-shots
  -- directly, not as a hoped-for side effect.
- **Validate against real burst-vs-HP at the shipped budget**, never an abstract "sum of effective
  stat points."

Rejected mechanisms (recorded so we do not revisit them):

- A summed-effective-points soft cap ("the spread has more total effective points"): a fungibility
  fallacy -- a glass dumper only needs burst > HP, and a symmetric cap does not push points into
  survival, so it does not stop one-shots.
- A hard knee at raw 100: everyone parks every offensive stat at exactly 100.
- Exempting INT from the curve: makes INT the one untaxed stat and reopens the dump.

## 5. itemization: capped, effect-based, crafted

Gear is desirable WITHOUT being the power source. It carries no raw stat-sticks (one bounded
exception below); its excitement comes from EFFECTS, built on the existing on_hit/on_use effect
system (effect_id / effect_type trigger / values), which already renders "On use: <effect>".

- **Affixes (prefix/suffix), RNG-rolled**: on-hit / on-equip effects -- fire/frost/bleed/poison,
  utility procs. HORIZONTAL by rule (which flavor, not how much), tightly power-bounded.
- **Quality tiers** (Ancient/Sharp/Light -- the HB lineage): small, capped rolls on base properties
  (speed / damage / durability).
- **Enchanting (a player profession)**: WoW-style ADDITIVE and NON-DESTRUCTIVE -- apply an effect,
  the item never shatters (the opposite of MU's destructive gamble). The "worked for, not given"
  comes from the profession grind + materials, not a slot machine that eats your gear.
- **The cap rule**: affixes + quality + enchant TOGETHER stay under a hard total-power ceiling, so the
  faction war is decided by skill/coordination, not who farmed the god-roll. "Which, not how much."
- **Stat-requirements gate gear, pinned to ALLOCATED stats** (never gear-inflated totals) -- so gear
  cannot cheat the gate and a newbie and a veteran meet the same requirement at the same real
  investment.
- **The one bounded stat-stick exception: shoulder angels** (an HB callback) -- a single dedicated
  stat-boost item slot: small, ideally broadly attainable, and requirements still read ALLOCATED
  stats so angels add power, never skip a gate. This is NOT a licence for stats on all gear.
- **Endgame chase past the finite stat build**: rare-effect weapon hunting + capped non-stat
  enhancement + horizontal goals (faction rank, titles, cosmetics) -- the answer to HB's "I maxed
  out, now what?"

## 6. mastery (skill-by-use proficiency)

Per-weapon and per-school proficiency trained by use: raises hit + speed (weapons) or efficiency
(magic). A SOFT ramp, not a hard gate (e.g. 10% mastery for full swing speed on a longsword, ~40% on
a greatsword). It is a second progression axis; treat it with care.

Anti-bot / anti-AFK (the biggest risk here):

- **Mastery gain scales with target CHALLENGE.** Trivial/grey mobs and TRAINING DUMMIES give ~0; a
  real threat gives full. You only learn from a fair fight -- this kills both the "swing at a wall"
  and the "farm a trivial spawn" exploits at once.
- **Per-target diminishing returns** (rolling / decaying) stop wailing on one tanky target forever.
  (GUID-per-instance tracking alone does not work -- creatures respawn as new GUIDs.)
- **Cap mastery FAST** -- a short per-weapon learning curve, not a months-long grind -- so the
  veteran-vs-newbie front-line gap stays small.

Caveat: skill-by-use is a bot magnet and the single biggest threat to a healthy PvP front line. It is
on-brand (the 1999 game had weapon/magic mastery), but it stays OFF the critical path.

## 7. professions: the economy + war-logistics layer

Lean on professions HARD (the original did not). The listed roles are ONE supply chain, not nine
hobbies:

**Gather -> Refine -> Craft -> Enhance**
- Gather: Lumberjack, Miner, Herbalist (from server-spawned nodes).
- Refine: Blacksmith (bars), Alchemist (potions).
- Craft: Armorer, Weapon Engineer, Jeweler (cuts gems for sockets/affixes).
- Enhance: Enchanter (applies the affix/enchant layer from section 5).

- **2 primary + 2 sub professions per character** -- forces reliance on other players -> trade -> a
  living economy and a coveted role for non-combatants.
- **Enriching, NEVER gating**: a PvP player must never NEED a profession to be competitive -- they
  WANT its output and buy it.
- **Faucet/sink**: gathering is the faucet; the sinks (recipe/skill training, NPC reagents, failed
  crafts, and above all DURABILITY + REPAIR) keep the economy from inflating. Durability is the
  flywheel -- design it first.
- **Gathering nodes = interactable server objects** on the existing spawn/AOI system; contested nodes
  (rare ore in border zones) become PvP flashpoints.
- **The hook -- professions are the faction war's LOGISTICS**: the side with the deeper crafting base
  out-sustains the other (potions, repairs, enchants, siege consumables). Downtime crafting
  materially affects who wins the war.
- Cautions: gathering bots (apply the same challenge / diminishing-returns rigor); alts hollowing the
  2+2 cap (decide per-character vs account-bound slots); SCOPE -- build ONE vertical slice first
  (Miner -> Blacksmith -> one Enchanter-applied affix), prove the gather->craft->enhance->trade loop
  and the durability sink, THEN fan out.

## 8. respec

**Gold cost + a time-gate (cooldown), together.**
- The COOLDOWN is the fairness mechanism -- equal for rich and poor, and it stops mid-siege
  meta-flipping.
- The GOLD is a modest economic SINK, not a wall (let the clock be the real gate).
- The FIRST full respec (or early-level respecs) is cheap/free -- so a newbie's misclick never means
  a reroll.

## 9. deliberate deviations from 1999 (for the quirks/deviations ledger)

- Charisma -> Agility (CHR was a dump stat; AGI enables the Archer).
- Stamina moved from STR to an explicit Spirit stat.
- 140 -> 160 levels (build-budget tuning; keeps 3/level a whole number).
- Smooth concave stat->power curves (vs the original's flat/linear payoff) -- the anti-dump.
- Gear = capped, effect-based, crafted (no stat-stick dominance; one bounded angel exception) -- vs
  the original's stat-requirement + destructive-enhance model.
- Non-destructive enchanting (vs the destructive upgrade gamble).

## 10. open questions / to decide

- The exact concave curve shape + the output-vs-survival asymmetry + the HP floor value
  (combat-tuning time).
- Per-stat cap 200 vs 300 -- a SEPARATE, optional endgame stat-requirement-headroom call; not needed
  to make the budget work.
- Mana sources -- de-dupe INT (core) vs MAG (pool/regen) vs Spirit (small regen) into clean,
  non-overlapping contributions.
- Profession slots: per-character vs account-bound (the alt-vs-economy trade).
- Shoulder-angel boost values + attainability (must not become a whale gap).
- Confirm each archetype keeps a DISTINCT dominant primary once the concave curves are in (no
  homogenization into one rounded mush).

## implementation order (when this leaves the plan stage)

1. The 7-stat model + the combat formulas (with the concave curves + HP floor) in `shared/` -- the
   math both client and server share.
2. The 160 x 3 point economy + allocation UI (showing effective-vs-raw value) + the presets.
3. Gear stat-requirements pinned to allocated stats + the effect-based affix/enchant layer on the
   existing effect system (start with ONE affix end-to-end).
4. Mastery (challenge-scaled gain) as a second, off-critical-path axis.
5. Professions -- one vertical slice (Miner -> Blacksmith -> Enchanter) + durability/repair.
6. Respec (cooldown + modest gold).
