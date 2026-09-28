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
