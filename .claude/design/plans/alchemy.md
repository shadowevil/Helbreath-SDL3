# Alchemy - plan, no code written

Alchemy is herbalism's crafting pair: herbalism gathers, alchemy brews. Its recipes set the herb ranks that
herbalism left provisional (`herbalism.md` sect. 1: "re-ranked when recipes land").

## 1. Settled with the user (2026-11-02)

- **Primary profession**, learned like herbalism and mining.
- **Anywhere, with a tool.** Using the alchemy bowl item opens the dialog. Without Alchemy learned, it refuses with the
  usual not-learned notice. The bowl replaces the 1999 Alchemy Bowl (Item.cfg 227).
- **Ingredients:** herbs as the base; the 1999 creature parts (HB-0831) go into the stronger mixtures.
- **Discover once, then it's a recipe.**
  - Learning Alchemy puts the basic small potions in the recipe book.
  - Anything else is found by experimenting in the cauldron, or learned from a recipe note.
  - Recipe notes are a usable item: "a note of a brewing recipe". They will later drop from creatures.
- **Art:**
  - The user's cauldron, `working/alchemy_cauldron.png` (395x428), is both the dialog's centrepiece and the source
    of the bowl item.
  - Bowl item sizes are the 1999 ones, aspect kept: inventory 42x45, ground 21x23.
  - The resample is a sharp downscale, then alpha threshold 128. Preview:
    `working/analysis/alchemy/bowl_item_preview_4x.png`.

## 2. The dialog (mockups approved: `working/analysis/alchemy/alchemy_dialog_{idle,drag}.png`)

- **Left: the cauldron.**
  - Each of the six star points is an ingredient slot.
  - Slot centres were measured on the source art, just inside each point (0.14 of the way from the tip to the star
    centre, centre (199,159)). The tips are: top (199,66), upper right (303,108), lower right (308,203),
    bottom (199,250), lower left (88,203) and upper left (90,108).
- **Slot contents** (user: "make sure the items sit within the slots instead of off to the side"):
  - An ingredient draws at its inventory icon size shrunk by 25%.
  - **Small icons have a floor** (user, 2026-11-02: "threshold the size of the item in the slot - so it doesn't become
    too small"):
    - The floor is 32 px on the icon's longer visible side at the 1x UI scale, and scales with the UI. Comparison:
      `working/analysis/alchemy/slot_floor_32.png`.
    - Icons smaller than the floor ARE enlarged up to it, with nearest neighbour (user, 2026-11-02: "enlarge floor
      of 32px - we want to keep it easy to see"). This in-game scale is user-approved; mark it `// scale-ok`.
    - Larger icons shrink 25%, but never below 32 px.
    - The floor applies to the resting slot. The brew spiral may still shrink items as they fade into the centre.
  - It is centred on the slot by its visible pixels, not by its frame rectangle or pivot.
  - Its count sits inside the slot's bounds.
  - No part of a slot's contents may hang outside it.
- **Dragging:**
  - While the player drags an item alchemy can use, the free star points glow.
  - An item alchemy can't use lights nothing.
- **Below the cauldron:**
  - a match line ("Matches: <recipe>", or a hint while dragging);
  - a count stepper;
  - **Mix** (primary) and **Clear**.
- **Right: the recipe book.**
  - Known recipes, each with its skill level.
  - Unknown ones show as "?".
  - Under the list, the selected recipe's ingredients appear as held / needed.

- **Selecting a known recipe** fills the slots from the bag; clicking a slot takes its item back out (user,
  2026-11-02).
- **An unknown recipe is hinted** (user: "If a recipe is not known, but the player places the necessary items in the
  pot, we can indicate that this combination might be a recipe some how"). The pot shows the hint without naming
  the recipe.
- **Brewing shakes only the pot and the items in it, never the whole dialog** (user, 2026-11-02).
- **Brew** (the button is named Brew; user: "When we click 'brew' we should spiral the items inward while shaking a
  bit"). Mockup: `working/analysis/alchemy/alchemy_brew.gif`, with stills in `alchemy_brew_steps.png`.
  - The items spiral into the star's centre, about 1.25 turns, shrinking and fading over the last quarter.
  - The pot and its items shake a little: about 2.5 px at the peak, easing in and out.
  - The star pulses while the brew runs.
  - A progress bar replaces the match line, and the controls are dimmed.
  - The potion then rises at the centre and the line reads "Brewed <potion>".

## 3. Open (proposed, awaiting the user)

- **The hint's look:** the star brightens and slowly pulses, and the match line reads "Something stirs in the brew"
  in place of a recipe name.
- **When the hint shows: SETTLED** (user, 2026-11-02: "Your recommendation is fine"). It shows when the slots hold
  exactly the recipe's ingredient TYPES, even if the counts are off. "Might be a recipe" then also teaches the right
  ingredients before the right amounts.
- **The hint is the server's answer:**
  - The client never holds unknown recipes. If it did, a read of the cache would spoil discovery.
  - The client asks the server about the slot contents when they change.
  - The server answers known / maybe / nothing, and nothing more.

- **Discovery rules:**
  - An unmatched mix costs nothing.
  - An unknown recipe that matches rolls skill: a success brews the potion and records the recipe, and a failure
    ruins the ingredients.
  - A match above the player's skill refuses without naming the recipe.
- **Notes:** reading a note records its recipe and uses up the note; if the recipe is already known, it refuses and
  the note is kept.
- **Containers:** six ingredient types at most. Whether every recipe needs a container (a vial) is not decided.
- **Herb ranks:** a herb's rank comes from the lowest-skill recipe that needs it. A herb found only in note-only
  recipes becomes rare.

## 4. Recipes and what each potion does (DRAFT v2, 2026-11-02, for the user to adjust)

Skill runs 1-400. The steps are 1 / 50 / 100 / 175 / 250 / 325 / 400, where 400 is max level.
- Slime jelly is the base, as in 1999, where it was in 18 of 19 recipes.
- Each potion family has its own herbs:
  - health: red flowers, berries and roots;
  - mana: blue and violet herbs;
  - stamina: green herbs, grapes and mushrooms;
  - wards: earthy roots and golem parts.
- Creature parts climb with the tier, so a stronger potion also needs a tougher hunt.
- **New** means the item does not exist yet; it gets the placeholder art.
- **Starter** recipes are in the book from the moment Alchemy is learned. Everything else is discovered or read
  from a note.

Every potion states its effect AND the outcome it's for, so it can be balanced against what it costs to brew.
Numbers marked "today" are the live item_effects; the rest are proposals.

### Restoratives

| Skill | Potion | Effect | Outcome it's for | Ingredients (max 6 types) | Learned |
|---|---|---|---|---|---|
| 1 | Small health potion (41) | heal 5-35 HP, a flat roll (today) | an early top-up, cheap and common | starwort x2, slime jelly x1, snake tongue x1 | starter |
| 1 | Small mana potion (43) | restore 5-35 MP (today) | an early caster's refill | cornflower x2, lavender x1, slime jelly x1, ant feeler x1 | starter |
| 1 | Small stamina potion (45) | restore 5-35 SP (today) | keeps a new player running and swinging | fiddlehead x2, tansy x1, slime jelly x1 | starter |
| 50 | Cure poison potion (47) | removes poison (today) | the answer to scorpions and poison clouds, before a priest is handy | oyster cap x1, puffball x1, scorpion sting x1, slime jelly x1 | discover |
| 100 | Big health potion (42) | heal 35-100 HP (today) | mid-game sustain | bloodpoppy x2, redcurrants x2, chanterelle x1, slime jelly x2, troll meat x1 | discover |
| 100 | Big mana potion (44) | restore 35-100 MP (today) | mid-game caster sustain | blueberries x2, elderberries x1, lavender x2, slime jelly x2, cyclops meat x1 | discover |
| 100 | Big stamina potion (46) | restore 35-100 SP (today) | long fights and long runs | wild grapes x2, porcini x1, snowberries x1, slime jelly x2, snake skin x1 | discover |
| 175 | Greater health potion (new) | heal 100-200 HP, flat (proposed) | late mid-game sustain, before rejuvenation | bloodroot x2, goldenseal x1, bloodpoppy x2, troll heart x1, slime jelly x1 | discover |
| 175 | Greater mana potion (new) | restore 100-200 MP, flat (proposed) | as above, for casters | sloe berries x2, morel x1, elderberries x2, cyclops heart x1, slime jelly x1 | discover |
| 175 | Greater stamina potion (new) | restore 100-200 SP, flat (proposed) | as above | buckthorn berries x2, wild grapes x2, helbound heart x1, slime jelly x1 | discover |
| 325 | Small rejuvenation potion (new) | restores 15% of max HP AND 15% of max MP at once, a percentage, not a roll (user) | high-level sustain that scales with the drinker; one drink covers both pools | ginseng x1, amethyst deceiver x1, glowcap x1, mandrake x1, cyclops heart x1, slime jelly x1 | note |
| 400 | Big rejuvenation potion (new) | restores 30% of max HP and 30% of max MP (proposed) | the max-level alchemist's signature brew | ginseng x2, amethyst deceiver x2, mandrake x1, glowcap x1, troll heart x1, ogre heart x1 | note |

### Wards and battle potions (each gives the drinker the named spell's status, at the spell's strength)

Each of these spells lasts 60 s when cast today.

| Skill | Potion | Effect | Outcome it's for | Ingredients | Learned |
|---|---|---|---|---|---|
| 100 | Defense potion (new) | the Defense Shield status (spell circle 1) | lets a non-caster take basic protection into a fight | chanterelle x1, lump of clay x2, stone golem piece x1, slime jelly x1 | discover |
| 175 | Magic protection potion (new) | the Magic Protection status (circle 3) | a melee fighter's answer to casters | morel x1, lavender x2, cyclops eye x1, helbound tongue x1, slime jelly x1 | discover |
| 250 | Greater defense potion (new) | the Greater Defense Shield status (circle 4) | a strong physical ward for the hardest hunts | monkshood x1, goldenseal x1, stone golem piece x2, ogre leather x1, troll claw x1 | note |
| 250 | Berserk potion (new) | the Berserk status (circle 5) | burst damage for a fighter who can't cast it | fly agaric x1, bloodroot x1, helbound claw x1, orc teeth x2, troll heart x1 | note |
| 250 | Invisibility potion (new; 1999) | the Invisibility status (circle 2) | slipping past or escaping, as in 1999 | nightshade x1, fly agaric x1, skeleton bones x1, orc teeth x1, slime jelly x1 | note |
| 250 | Unfreeze potion (new; 1999) | removes the frozen or ice slow status | the counter to ice golems, frost and ice spells | monkshood x1, snowberries x2, scorpion sting x1, orc leather x1, cyclops leather x1 | note |
| 400 | Absolute magic protection potion (new) | the AMP status (circle 7) | the top ward; casting the spell needs 56 INT | glowcap x2, monkshood x1, mandrake x1, cyclops eye x2, slime jelly x1 | note |

### Ogre potion: dropped (user, 2026-11-02)

The 1999 Ogre Potion (Item.cfg 275) cast Summon Creature on the drinker with a forced creature of 8, which is
"Orge". Drinking it summoned an ogre ally; it was not a strength buff.

The user dropped it. Mandrake moved into small rejuvenation, replacing bloodroot, so it keeps rank 325.

### Balance questions (open)

- **Cooldowns: SETTLED, none for now** (user, 2026-11-02). Potions keep the per-item 100 ms use cooldown, and no
  shared cooldown is added for a potion type.
- **Ward durations: SETTLED** (user, 2026-11-02: "Existing magic duration"). Each ward potion uses its spell's own
  duration (60 s today) and its strength, and follows that spell if it is retuned.
- **Wards and casting.** A potion ward neither stacks with nor replaces a stronger cast of the same family. The
  stronger one stays, as the spells behave today.
- **Greater potion numbers.** The greater restoratives' 100-200 assumes the HP and MP pools of a character at about
  skill 175. These should be checked against the stat curve before they are authored.

Left for later: the 1999 appearance potions (hair colour, hair style, skin colour, sex change, underwear). They need
appearance systems first. Dilution is also left, because its 1999 meaning is not confirmed.

## 5. Herb rank changes this draft implies

A herb's rank is the lowest skill of any recipe that uses it.

| Herb | Now | Draft | Why |
|---|---|---|---|
| Bloodpoppy | 50 | 100 | first used in big health |
| Redcurrants | 50 | 100 | first used in big health |
| Blueberries | 50 | 100 | first used in big mana |
| Nightshade | 175 | 250 | only in invisibility |

Unchanged:
- 1: starwort, cornflower, lavender, tansy, fiddlehead.
- 50: oyster, puffball.
- 100: wild grapes, elderberries, snowberries, porcini, chanterelle.
- 175: bloodroot, goldenseal, sloe, buckthorn, morel.
- 250: monkshood, fly agaric.
- 325: mandrake, ginseng, amethyst deceiver, glowcap.

No herb's first use is at 400, so the herb ranks stay within 1-325 and harvesting caps out before alchemy does.

## 6. Map difficulty and where herbs grow (DRAFT)

**Difficulty score.** Data: `working/analysis/alchemy/alchemy_data.md`, measured 2026-11-02.
- **Creature strength** is the HB-0778 threat score (user: "We kind of already did a threat rating system"):
  threat = sqrt(hp_max x (average melee + average spell)), from `src/tools/scripts/gen_creature_tier_migration.py`.
- **Per map:** the geometric mean of threat, weighted by spawn count. This keeps a single boss (abaddon, fire wyvern)
  from deciding the tier.
- **Density** scales that score by sqrt(density / median density). Density is hostile spawns per 1,000 walkable tiles,
  and the median is 11.4 (user: walkable tiles against creature count).
- **Towns and farms are pinned easy** (user: "the towns should be considered easy, same as farms"). aresdencity,
  elvinecity, afarm and efarm are left out of the cut points.
- **Tiers** are the quartiles over the other 27 maps. The cut points are 33.5 / 79.4 / 157.6.

| Tier | Surface maps with herbs | Underground maps with herbs | Maps with no herbs |
|---|---|---|---|
| Easy | travelerzone, afarm, efarm, rockyhighland, eternalfield, middleland; the 4 middle roads (no creatures) | adungeonlv1, edungeonlv1, dungeonlv2 | aresdencity, elvinecity |
| Medium | promiseland, agardens, egardens, silentwood | middledungeon, middlemine | deathvalley |
| Hard | icebound | dungeonlv3, dungeonlv4, tohlv1 | druncniancity, labyrinth |
| Very hard | battlefield, procella | tohlv2, tohlv3 | infernia1, infernia2, landofcollapse |

- bloodyisle and heldenianrampart grow herbs but have no creatures; their tier is open.
- Three maps sit on or near a cut: deathvalley is exactly on medium/hard, and labyrinth and druncniancity are close to
  hard/very hard.
- druncniancity scores lower than it plays. The threat script skips faction creatures, which drops its 50 sorceress
  spawns.

**Herbs by tier.** A herb grows on maps of its tier and every harder tier. Common herbs therefore still appear on
hard maps, but rare herbs never appear on easy ones.

| Herb rank | Skill | Lowest tier it grows on |
|---|---|---|
| 1-2 | 1, 50 | easy |
| 3-4 | 100, 175 | medium |
| 5 | 250 | hard |
| 6 | 325 | very hard |

Settled (user, 2026-11-02):
- **Middleland is easy-medium.** It grows the medium tier's herbs, ranks 1-4, though its score is easy.
- **Rarity is intended.** Rare herbs grow on only a few surface maps, and only the deepest dungeons grow glowcap; the
  user confirmed this ("Correct"). The other 8 dungeons grow no herbs until underground herbs are added.

- **heldenianrampart** (the 1999 HRampart, one of the Heldenian war-event maps with BtField and GodH) keeps easy herbs
  (user, 2026-11-02).
- **bloodyisle** (a 1999 PvP map) is medium-hard: it grows the hard tier's herbs, ranks 1-5.
  - Its regrowth follows the players on the map (user: "respawning should be based on active players on the map, so
    it's not an easy to farm spot if no players are on. If that is possible").
  - Proposed: an empty map regrows nothing. Regrowth speeds up with each player present, until a named player count
    reaches the normal 30 min respawn.
  - Proposed as a per-map setting (`herb_regrow_players`, 0 = off), so any map can use it later.

Problems this draft raised (kept for the record):
- **Middleland was easy.** It is huge and sparse, so the main hunting map would have grown only rank 1-2 herbs.
- **Hard surface herbs are scarce.** Rank-5 herbs (monkshood, fly agaric) would grow only on icebound, battlefield and
  procella. Rank-6 herbs would grow only on battlefield and procella.
- **Underground has one herb.** Glowcap is the only underground herb, and it is rank 6, so only tohlv2 and tohlv3
  would grow it. The other 8 dungeons would grow nothing.
- **Data needed:** this needs a per-map difficulty tier (one column, computed by a script and editable) and a lowest
  tier per herb. Today the spawner picks herbs uniformly within a group.

## 7. Phased build (user, 2026-11-02: "lets begin. Create a phased plan and send agents on it until it's complete")

Settled for the build: Bloody Isle regrowth reaches full speed at 6 players; invisible players count (they are on the map).
Work stays on branch dev-53-herbalism (alchemy builds on the unmerged herbalism).

| Phase | Who | What | Done when |
|---|---|---|---|
| P1 contracts | server (Opus), then sql + client read their halves | alchemy_contracts.md: schema, packets, brew/discovery/hint rules, herb tier + regrowth rules, id allocation | both halves agreed by the PM |
| P2a data | sql | migration: alchemy profession + trainer offering, bowl tool item, new potion items + effects (rejuvenation % kind), recipes with multi-input, known-recipes table, starter flags, herb rank changes, map difficulty tier + herb lowest tier + herb_regrow_players | reviewed, applied on DEV |
| P2b art | client-assets | bowl item frames (inventory 42x45, ground 21x23) from the user's cauldron; cauldron dialog art into the UI archive; placeholder displays for new potions | read back from disk |
| P3 server | server | bowl use opens alchemy, hint probe, brew (match, roll, consume, grant, record), starter recipes on learn, known-recipe sync, rejuvenation and ward effects, herb tier filter, player-scaled regrowth | reviewed, built, boots |
| P4 client | client | the dialog per sect. 2 (slots, floor 32 px, drag glow, recipe book, hint, Brew spiral and shake), lang keys | reviewed, built |
| P5 test | test | learn, brew starters, discover one, hint, wards, rejuvenation, Bloody Isle regrowth | evidence per check |

Recipe notes ARE in this build (note items plus a read-to-learn effect, available through GM /createitem), or the
note-only recipes would be unreachable. Their creature drops wait for HB-0132.

Later (not in this build): note drops, underground herbs, the appearance potions.
