# creature combat: factions, retaliation, aggression, and floating damage numbers

_Split out of `.claude/design/decisions/creatures-and-npcs.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`. The canonical combat plan is `.claude/design/combat_design.md`._

**Resume-faction fix + creature-vs-creature aggression (user 2026-06-17).** (1) **Critical fix:** roll_creature
mirrored the template's faction/invulnerable onto the shared entity, but the RESUME path (gamedata.spawned_
creatures, run at every boot) did NOT - so after a reboot every creature streamed as faction traveler (wrong
nameplate) and, worse, compute_relationship saw enemy monsters as travelers -> neutral -> monsters stopped
aggressing the player. The resume path now sets entity.set_faction/set_invulnerable too. (2) **Town guards =
Combatant:** faction_label treats a faction-aligned CREATURE as a combatant (a guard), so Guard-Aresden/Elvine
read "Aresden/Elvine Combatant"; Guard-Neutral reads "Neutral". (3) **Guard retaliation:** the retaliation
gate is now `wander_radius > 0 || is_aggressive`, so a stationary aggressive guard fights back when struck (the
purely-passive dummy - wander 0 AND not aggressive - stays a still target). (4) **Creature-vs-creature
(combat_design sec.10):** the npc AI targeting was generalised to resolve a target that may be a PLAYER or a
CREATURE (decide_npc resolves position/map for either; tick_npcs strikes either via creature_attack or the new
creature_attack_creature). An aggressive creature now acquires the nearest HOSTILE player OR creature (new
nearest_hostile_npc), so guards hunt enemy monsters and a struck creature retaliates. (5) **relationship fix:**
compute_relationship's creature-target rule returned `enemy` for ANY enemy-faction target, which would make
enemy monsters attack EACH OTHER and read same-faction guards as foes; it now returns `friendly` for a
same-faction pair FIRST (two monsters, two same-town guards, an aresden player + aresden guard never fight),
matching sec.10's "same-faction creatures never hurt each other." This realises the previously-deferred
creature-vs-creature piece of the PvP/relationship work.

**/simplify cleanup pass (2026-06-17).** Code-quality consolidations after the combat work (no behaviour
change). (1) The resume-drift bug class is closed STRUCTURALLY: the template->instance init that roll_creature
and the resume loop both duplicated (the part that drifted and shipped the faction bug) is now one
`init_npc_from_template(npc&, tmpl, spawn)` factory that owns the entity faction/invulnerable mirror, so the
two paths cannot diverge again. (2) `npc.faction`/`npc.invulnerable` (duplicate state alongside the entity's
own) were removed - faction/keeper now live ONLY on the shared entity; the one reader (handle_attack) uses
`entity.is_invulnerable()`. (3) A shared `identity_of_player(const player&)` joins `identity_of_creature` in
relationship.h, replacing three hand-built player `combatant_identity` blocks (handle_attack, decide_npc,
client identity_of) so server + client cannot drift on what an identity contains. (4) The three near-identical
font glyph loops (draw_text / draw_text_scaled / _additive) collapsed to one private `draw_glyph_run` core +
thin forwarders, so the subtle device-space baseline-rounding logic lives in one place. Deferred (noted, not
fixed): abstracting an AI "combat target" over player-or-creature + merging creature_attack /
creature_attack_creature (settledness semantics differ; the PvP slice will reshape this anyway), and the
renderer's additive draw variants (inherent SDL blend-mode boilerplate).

**Combat feedback UI (client-only, 2026-06-16) - built BEFORE Phase 4 combat so the presentation channel
is ready.** All client-side (no wire/server change):
- **Floating DAMAGE NUMBERS** (`in_game_screen::spawn_damage_number` + a small rise list): anchored at the
  target's head world position, animated POP-in (ease-out-back scale overshoot, ~0.16s) -> graceful SLIDE
  up (ease-out-cubic) -> FADE over the tail, via a new `font::draw_text_scaled` (smooth sub-pixel scale).
  No combat yet, so a `DEF_CLAUDE_TESTING` click trigger (click a creature's silhouette) spawns test
  numbers; Phase 4 feeds real damage outcomes into the same call.
- **Colour (faithful, NOT red - user correction).** The original's damage text is colour-table entry [13]
  `RGB(85,85,8)` ("Yellow"), packed to RGB565, drawn at x2 brightness in 565-space (its colour "hack"):
  RGB(85,85,8) -> 565 components (10,21,1) -> x2 (20,42,2) -> bit-replicated to RGBA8888 = **(165,170,16)**,
  slightly alpha-blended (peak ~224/255). The 1:1 conversion preserves the original's luminosity loss; it
  is the authored value, not a guess (working/reference/original/Client/Game.cpp:727, Misc.cpp ColorTransfer, DXC_ddraw.cpp).
- **FONT toggle:** the numbers render through the decorative script face (`black_chancery.ttf`) OR the
  default bold TTF - a persisted `graphics_settings.damage_numbers_decorative`, exposed to players as
  **Settings > Graphics > Quality > "Ornate damage numbers"** (2026-09-06). It was previously an
  undocumented `u` key, which is retired: a single unmodified letter that silently persisted a
  graphics setting turned the decorative face off in the user's own config and cost a bug report.
  This was the original SPRITE font until the sprite banks were retired: black_chancery is the TrueType
  original the 1999 art was pre-rendered from, so the lettering is unchanged, but it now bakes per size
  at SCREEN density instead of block-magnifying with the world.
- **NAMES:** a creature's `internal_name` (registry, by display_id) shown BELOW it and ONLY while the
  cursor targets it - the original's hover-to-see-the-name behaviour, kept faithful (the proper localised
  name cache is later; internal names for now).
- **PIXEL-PERFECT TARGETING:** `creature_hitmask` decodes each creature kind's entity pak into per-frame
  alpha masks (stb, lazy + cached per display_id) and tests the cursor against the actual SILHOUETTE with a
  >= 5px margin (the original used rect hit-boxes; this is the modernised version). It also yields the
  silhouette top, used to anchor labels/numbers above/below the sprite.

## the damage-number column and the splash side columns (client, filed 2026-09-29)

_Moved from `in_game_screen.cpp` comments (wave-2 batch c9)._

- **The column: a new number takes the lowest row that is not occupied RIGHT NOW.** Several outcomes land on ONE
  target in the SAME instant - Blizzard's corridor, area and aimed-tile outcomes all resolve on the aim tile
  and tie on `offset_ms` - so there is no arrival-time spread to lean on and the separation is applied AT SPAWN,
  fixed for life (a per-frame re-layout would slide numbers against each other, which reads worse than the
  overlap it fixed).
- **"Occupied right now" is not "alive".** A readout RISES over its life, so a fraction of a second after it
  appears it has vacated the row it spawned on and the next blow belongs there again. Stacking against every
  LIVE number made the column creep upward under sustained attack (each hit cleared the top of a number that was
  no longer there) and it only reset in a gap long enough for the whole stack to expire (user, 2026-09-06:
  *"the offset of the damage numbers keeps increasing with consecutive attacks instead of resetting"*).
  Testing where the numbers ARE separates the cases: outcomes that TIE sit at rise 0 and still spill upward into a
  legible column, while consecutive blows a second apart each start at the head again.
- **The clearance is not added to the occupancy TEST**: a prominent readout is nearly as tall as the whole rise
  distance, so inflating the test by a gap would keep its row busy for almost its entire life and bring the
  creeping column straight back. The step above another number is the number's OWN measured line height (a
  column can mix a prominent figure with a low one; one assumed pitch would overlap or leave a gap).
- **The column has a depth cap**, in rows of the tallest (prominent) readout. Past it the offset stops growing and
  the deepest numbers share the top: a column running off the top of the view (or over the HUD) is a worse fault
  than the overlap, and 5+ simultaneous figures on one target are past reading anyway. Nothing is dropped or
  evicted early.
- **The rise curve and the figure's text are each ONE definition**, shared by the draw pass and the slot / side
  search. The search asks where a number is right now, and a second copy of the curve could answer differently
  from the one that draws it and hand a new readout a row that is still occupied; a suffix built in only one
  pass would drift and the side offsets would silently stop clearing the centre. The text is combat notation from
  the 1999 client, not UI prose, so it is not a `lang.json` string (same reason a minus sign is not).
- **Splash figures sit in side columns** (user, 2026-09-07: *"when we deal splash damage, we should indicate
  them on the left/right of the damage column above the entities head"*, *"Smaller font"*). The impact tile pays
  the full roll and the tiles around it pay `spell_outcomes.splash_damage_pct` of the same roll, and a player who
  cannot tell them apart cannot see the mechanic at all. Position carries most of it (a splash figure leaves the
  centre column entirely); the size confirms it.
- **The splash size is MEASURED, not picked**: the two sizes already shipped are the prominent readout
  (`font_damage`, line height 20) and the low one (`font_regular` 14 x `damage_number_low_scale` 0.7 = 9.8). Their
  geometric midpoint is sqrt(20 x 9.8) = 14.0 exactly and 20 x 0.7 lands on it: a splash figure is 30% shorter
  than the direct figure beside it and still 43% taller than the smallest figure the game draws. It is the same
  NUMBER as `damage_number_low_scale` and deliberately not the same constant - one answers "how much quieter is a
  small hit", the other "how much quieter is a splash hit", and they must be free to move apart.
- **Side-column clearance**: the horizontal gap is the twin of the head gap (equal air on both axes) and is a
  FLOOR, since the offset also carries half of each figure's own width so a long splash number moves out instead
  of growing back into the centre. It is measured against an ASSUMED centre width (three digits, the common
  case) rather than whatever is in the centre now, so a splash figure sits at the same distance whether its
  direct twin has arrived, expired or was never sent; a four-digit figure encroaches about half a digit into the
  clearance, which is what the clearance absorbs.
- `damage_number_low_scale` is back to the authored 0.7 (it was briefly 0.7 x 1.25 to claw back the 20%
  `world_text_scale` was taking; that is fixed at the boundary in `graphics_settings.h`).
- **Resist and immunity words are neutral (user, `plans/partial/spells.md` 4.75)**: they draw in the melee figure's ochre
  for every spell, because an element ink says what HURT you and "Resisted" / "Immune" report that nothing did.
- **Ink, in order: heal first (always green), then a word (always neutral), then the element.** A spell's number
  takes its payload's element (`ui_colors::element_color`, the palette the book row's element line uses, which is
  why it lives in `ui_colors`); a melee blow and a status tick keep the ordinary combat ink, and WHICH IS WHICH is
  `number.from_spell`, never the element (0 is Magic since 4.73b, so a test on `element != none` would read a
  Magic Missile as a melee blow). **A heal is always green whatever element the spell carries (user, 2026-09-06)**:
  Heal was authored element `water`, so the SAME heal read water-blue on the caster's screen (the spell path
  carries the element) and green on the recipient's (the pool path does not) - one heal, two colours, decided by
  which side you stood on; it still has to be tested first because Heal is Magic since 4.73b and would read
  violet. A WORD ("Resisted", "Immune") is neutral (4.75): it used to take the element ink - violet on every
  Magic spell, orange on a resisted Fireball - colouring the one readout that says nothing hurt you in the colour
  of what would have. A word is also PROMINENT whatever the amount (there is none; shrinking the one readout a
  resisted cast produces would make it the quietest thing on screen). The heal wording was set at the producer:
  without it a spell heal read "-17pts" over the player it had just healed (measured 2026-09-06, `spell_hit`
  amount -17 drew the damage wording; the melee producer always passed it, the spell one dropped it).
- **Face and size are chosen in ONE place**: the draw, the column's height measurement and the side column's width
  measurement need the identical answer, and the first two were already two copies before splash made a third.
  Widths are measured on the BASE face at density 1 (pre-world-scale logical units, like the height and stack
  offset), so they hold at every zoom instead of being right only at the density the atlas was last resolved
  for. **The splash floor**: a splash figure derived from an already-LOW direct figure would compound the
  reductions (14 x 0.7 x 0.7 = 6.9), well under the size the small numbers had already been RAISED to for exactly
  this complaint; clamped up, a splash of a low hit draws at the low size and the side column carries the whole
  distinction (position is the primary signal, and a number too small to read is not a signal). The invariant
  kept: a splash figure is never TALLER than the direct figure it accompanies (the floor is the smallest direct
  size, so the clamp only reaches equality).
- **Columns.** The three columns are separated horizontally, so a splash figure has no reason to climb over the
  direct figure beside it, and splash hits no longer push direct ones up the screen. Each column is capped in
  ITS OWN rows (the tallest thing a side column holds is a splash-sized prominent figure, so it reaches its four
  rows in less vertical space than the centre and can never overshoot it): EIGHT splash figures on one target
  stay separately legible, and past that one victim is struck more times in one instant than anyone could read.
  **Which side is decided by occupancy, not a toggle**: ask both sides where a figure this tall would start and
  take the LOWEST, ties to the left. Under simultaneous arrival that alternates exactly (L, R, L, R), and since the
  answer is occupancy a run of splash hits a second apart keeps landing on the left at the head instead of
  ping-ponging, and a vacated side is reused before a fresh row opens on the other - with no per-target state to
  allocate, invalidate on death or clean up (which a "next side" toggle keyed by anchor id would cost, for the same
  result). The offset is centre-to-centre: half an assumed direct figure, the clearance, and half of this figure's
  own width, symmetric for figures of the same length. It uses `world_scale`, NOT `overlay_scale`: a displacement
  made of TEXT, not a world position (the anchor already carries `overlay_scale`; a text offset following the
  stretch aspect's anisotropy would pull the cluster apart horizontally while its glyphs stayed square).
- **A splash figure leaves the centre column whatever it says**: a resist or immunity on a splash tile reads beside
  the direct one, and a splash HEAL keeps the green "+N" wording and the pool anchor but takes a side column at
  that height (nothing emits splash healing today; this is what it will do rather than an undefined case). The
  one exception is the pool path's: a splash heal on the LOCAL player is drawn by the `entity_hp` push (the queue
  site stands the spell producer down for a self-heal), and `entity_hp` carries no splash flag, so the player's
  own splash heal reads as an ordinary centred "+N".
