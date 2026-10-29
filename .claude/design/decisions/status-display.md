# status display - the icon bar and the body tints (BUILT)

_Part of the decisions ledger. Index: `.claude/design/decisions.md`. Spec: `plans/partial/spells.md` 4.43, 4.47,
4.50, 4.53, 4.76, 4.80. Moved from `status_icon_bar.*` and `status_overlays.h` comments by the 2026-09-28
short-comments sweep (the icon-table history recovered from the pre-sweep backup). Since 2026-09-29 (wave 2, batch c9)
it also carries the client's aura draw, body draw and status body overlay rationale, so it is now ~29 KB, past the 10 KB
assessment threshold; a split into `status-icon-bar` and `status-body-visuals` is proposed, not done (2026-09-30, wave 3 batch w3c3: the icon bar's
clocks, pie, capacity and tooltip were added, so it is now ~39 KB; the `statuses.json` record and its loader went to the new
`status-record.md` instead of growing this file further). The fade/ebb copy
rules and the draw-item resolution are in `in-game-screen.md` ("the draw list and the remote entity record")._

## the icon bar (`status_icon_bar`)

- **Layout, as the user corrected it against the running client (2026-09-07).** Positives are anchored
  to the bar's LEFT edge and pack rightward, negatives to its RIGHT edge and pack leftward, each side
  taking up to HALF the bar. An earlier reading centred a half-width strip and gave each side a quarter;
  the user, looking at that on screen, said the positioning was doing "some math wrong" - the halves are
  the two halves of the WHOLE bar.
- **Countdowns are deadlines, not accumulated frame deltas.** `application.cpp` runs a fixed 60 Hz
  accumulator capped at 5 updates per rendered frame and ZEROES the leftover when it saturates, so a
  frame that took 5 s hands the game 83 ms of simulated time and throws 4.9 s away. An accumulating
  countdown loses exactly that; a deadline does not, because the wall clock ran regardless. The same
  immunity covers alt-tab, a debugger breakpoint, and the pauses the bridge tooling causes.

### the icon bar's clocks, pie, capacity and tooltip (filed 2026-09-30, wave 3 batch w3c3)

- **Every surface that prints a time reads ONE local clock**: the aged copy, never the wire snapshot
  (`entry.remaining_ms` is the last packet's number), so the pie, the tooltip, the widget report and the woven
  `{remaining}` token all tick off the same value and cannot disagree. A slot past its deadline holds at 0 with a full
  veil instead of vanishing, until the server actually removes it. The deadline is read at layout time, not from the
  per-frame cache: `update()` runs before the network pump, so that copy can trail the packet by a frame. The owner's
  receipt time (not the render pass's) seeds it - that part is in `hud-bar.md`.
- **The pie's denominator is RAISE-ONLY from first sight**, because the wire carries no total and the row is self-only
  (`active_status.h`). The previous row is the clock's memory: an id in it is an instance already on screen and keeps its
  ceiling; one that is not is NEW and takes this packet's remaining time as its full duration (so an expiry then a
  reapply starts its pie over, which is correct). A refresh that extends a live status pushes the ceiling up; nothing
  pulls it down, or the arc would jump back to full and lie about what is left. A packet time of 0 means "no duration":
  no pie is drawn at all, rather than a wheel pinned at full, because a dial that never moves reads as a broken widget
  where a clean icon reads as "this one has no clock".
- **The pie's clip radius comes from the DESTINATION width** and its corner arc is a measured fraction of the cell
  (`plate_corner_radius_fraction`: about 25.4 px of the 91 px cell, alpha-scanned off the baked plate, agreeing with the
  253x333 bake's 0.277), so it tracks the action-bar scale and the window the way the plate does and never paints the
  plate's transparent corners. A radius measured once in logical px would leave a bare corner at 1.9x and over-eat the
  plate at 0.475x. The plate and the symbol take the SAME destination rect: every symbol is centred on its cell to within
  half a pixel, so one uniform bake factor kept them centred and the draw needs no per-symbol offset.
- **Capacity is measured, not chosen** (`side_width_divisor = 2`, `max_icon_rows = 3`). Each side takes half the WHOLE
  bar, anchored at its outer edge: at 638 px that is 319 px a side, which holds 13 icons at 21 px wide. The pitch is
  DERIVED (icon width + `icon_gap` 2): when the plate grew 15% the gap stayed 2 (2 x 1.15 rounds back to 2; a separation
  is not art and does not scale with it) and the pitch grew 20 -> 23 on its own. `max_active_statuses` caps an entity at 32
  statuses in total, so three rows (39) still cover the worst set the wire can deliver even if every one lands on the same
  side; two would not (they did not when the icons were 16 px wide, which is why an older comment said "16 a row"). Row 0
  is the BOTTOM row, just above the bar, later rows stack upward. Where the clamp would bite, the last row keeps packing
  PAST its side instead of dropping a status, because an invisible status is the one outcome worth avoiding; that overflow
  is unreachable at the current art size and is there so it stays so if either number changes. It can put one side's icons
  under the other's, so the hit test walks the slots in REVERSE (the last drawn is the one on top and the one pointed at).
  The row is ordered by status id, so a reshuffle of the wire list on the server never swaps icons under the cursor.
- **A status with no cache row is skipped, one with no icon binding draws its plate alone**: different failures, shown
  differently on purpose. A guessed side (positive or negative) would be worse than an absent icon.
- **The drift measurement (`DEF_CLAUDE_TESTING`) is what the local countdown is judged on.** Two reads: how far the aged
  value had wandered from the authoritative one when a packet re-stated it (only for a status already running whose
  duration did NOT change; a refresh re-states the full duration and its difference is the refresh, not drift, so it is
  counted apart, not averaged in), and the countdown's reading at the instant the server retires an instance, which should
  be 0. Both carry confounds named rather than hidden: one-way latency, and the server's expiry check running late. Both
  push the reading negative (the client reaches zero first), so a POSITIVE reading is the interesting one.
- **The tooltip** dwells 0.5 s, half the spell book's 1 s (user, 2026-09-07): a status icon is a small aimed-at target,
  not a row the pointer crosses in passing. The dwell restarts on moving to another slot, and the countdowns run
  regardless of the cursor, which is what keeps an OPEN tooltip ticking. It draws last, after the HUD and the modals. It
  takes the ITEM tooltip's look with the `body_bold` hierarchy (a status is a plain named thing with a sentence, not a
  spell title), anchored near the cursor and preferring UP because the row sits above the bar. Lists the live
  countdown, and the stack count only where stacking is in play. **No fallback sentence**: a status with no authored
  description shows no description block, since an invented line would hide the gap the raw-interim rule exists to
  expose. An unlisted `{token}` renders verbatim.
- **Description tokens, and the ones deliberately withheld.** `{status_duration}` is NOT offered: in a spell description
  it means the authored full duration, where the client only ever holds the REMAINING time here. `{magic_protection_pct}`
  is percent STOPPED, not taken (world.db 0078 renamed the column with its meaning inverted). `{tick_min}`/`{tick_max}`
  (4.78) are the instance's own roll band, from the wire entry not the catalogue row, bound only when both magnitude and
  `tick_ms` are set, or the band would describe damage that never lands. `{arrow_protection_pct}` stays unbound:
  migration 0078 moved protections into `status_effect_damage_modifiers` per damage type and the cache blob projects only
  the `magic` row, so `arrow` never reaches the client; a bound 0 would read "protecting by nothing", so it stays visibly
  raw until the blob carries per-aspect rows (a client and server packet change).
- **The widget report names what the tooltip names.** The label is the status name exactly as the tooltip resolves it (an
  un-localized status reports raw, like it draws); the value carries polarity and the live countdown (what a test asserts
  on: is poison on the right, and ticking down?); the pie's two numbers (ceiling and swept fraction) ride along so a test
  can assert the wedge without reading pixels, with "no timer" as its own third state rather than a 0 that reads "just
  expired". It is reported from the cached layout mapped forward through the same mapper the draw used, so a report and a
  click cannot disagree.

## the status -> symbol table (`icon_bindings`)

_The `status_icons` enum in `asset_ids.h` is named for the ART FILE, never the status (for four symbols the two
vocabularies are different words: the art names the SPELL, the status names its effect on the VICTIM - `confuse_language`
is status `babbling`), and this binding table is the only place they meet. Members are INSERTED in file-name order, not
appended, which is safe because every consumer names its frame through the enum and no index is written down. The record
the body tints are keyed on is `status-record.md`._

An authored table on purpose: a status's internal name and its art file's name often differ, and no
string rule turns one into the other. A deliberate gap (a bare backing plate) is the designed behaviour
for an unbound status - a wrong symbol is read as fact where a gap is read as a gap. The boot-time audit
(`bound_status_names`, called from `in_game_screen`) checks every key against the status cache, so a
server-side rename reports instead of silently unbinding.

- **absolute_magic_protection** (world.db migration 0095, status id 8): the symbol (the barred disc with
  fire, ice, lightning and void plumes turned away, frame 1) was always on the sheet; only the binding was
  missing. The user named the frame on 2026-09-08 ("it's not using it's status icon which is 1 in the
  status_icons, 00 in general.hba"). It is NOT magic_protection's symbol: the two wards share one AURA
  sheet told apart by hue, so the icon is where their difference is stated outright.
- **chilled** - one key, once two. Migration 0077 renamed status id 1 from `freeze` to `chilled` (it only
  slows; it never immobilised). While that migration was authored but not deployed, both spellings were
  bound - scaffolding with a stated removal condition. Met once world.db reached migration 103; the
  `freeze` row was removed.
- **berserk**: the symbol existed from the start; the binding waited for a `berserk` status row, because a
  guessed internal name is worse than a visible gap. The body treatment (4.50 item 18) uses the same name,
  so both halves of 4.53 (an icon for the owner, a body visual for everyone else) agree. If the server ever
  seeds it under another name, this row and the `statuses.json` record change together.
- **immobile / paralyzed share one symbol** (migration 0097 seeds two rows). They differ only in duration
  and whether damage breaks them; what they do to you is the same, and the icon says what is happening,
  not which spell caused it. The pie timer separates them (30 s vs 15 s). Unlike freeze/chilled, these are
  two permanent statuses, with no removal condition.
- **invisible** (not `invisibility`, the art file's name). The last time this pair drifted, the body
  treatment in `statuses.json` was keyed on the file name and did nothing at all. The symbol (a translucent
  figure dissolving into water and air, frame 9) was authored and baked on 2026-09-08; until then the
  status drew its plate alone.
- **inhibited** (migration 0097, id 12; art file `inhibition_casting`). Until 2026-09-08 its symbol was
  withheld ON PURPOSE: the only stand-ins were the two WARD frames, which would have told a player they were
  PROTECTED from magic at the moment they were cut off from casting it - the exact inverse. The new symbol:
  a hand whose arcane charge is breaking apart.
- **burn** on the `burning` frame. Held back until 2026-09-08: a fire glyph and a `burn` row resembling
  each other is not a statement that they mean one thing. Answered, not assumed: there is one burning
  status (Mass Fire Strike, Meteor Strike) and one fire glyph.
- **electrocuted**: held back for the opposite reason - the art existed and the status did not. Migration
  0105 seeds it as id 18.
- **babbling, confused, illusion, illusion_movement**: the four symbols authored on 2026-09-08. Two follow
  the art/status split - the file is named for the spell that inflicts it, the status for what the victim is
  doing.
- **Complete as of 2026-09-08**: all eighteen status_effects rows are bound and the sheet has no unauthored
  symbol. A statement of fact, not a property - a nineteenth status makes it incomplete, and the audit says so.

## body tints (`status_overlays`)

- **1999 has four mechanisms, not one** (`working/reference/original/Client/Game.cpp`): :8622-8634 is ONE
  body draw with three branches - `PutTransSprite` when invisible, `PutSpriteRGB` with per-channel offsets
  when frozen, plain `PutSpriteFast` otherwise; :9669 is Berserk's `PutTransSpriteRGB(..., 0, -5, -5)`;
  :8615 skips the shadow entirely while invisible; :42148 (status bit 0x80) is an effect SPRITE over the
  head, not a body treatment.
- **The magnitudes are ours, the directions are 1999's.** User, 2026-09-08: "all status tints were very
  light instead of being more prominent - we need them to stick out more. Same goes with berserk." The
  original's numbers are genuinely faint - Berserk moves green 8% and blue 16%, Frozen gentler still.
- **Frozen's own numbers**: the original passes `m_wR[10] - m_wR[0]/2` per channel, with entry 10
  `RGB(0, 35, 60)` and entry 0 `RGB(100, 100, 100)` (Game.cpp:711-724; entry 10 is assigned a gold first
  and immediately overwritten - the comment there calls it "buggy"). That is (-50, -15, +10) out of 255: red
  pulled down hard, green a little, blue nudged up.
- **Keys must match the server's status names** (`authored_keys`): `statuses.json` once authored
  invisibility's translucency under `invisibility` while world.db calls the status `invisible`, so the model
  was correct and nothing ever looked it up - a shipped bug.

## the aura draw: where an aura sits and how it sorts (client, filed 2026-09-29)

_Moved from `in_game_screen.cpp` comments (wave-2 batch c9). Spec: `plans/partial/spells.md` 4.39, 4.43, 4.53, 4.76._

- **The aura idiom is the 1999 successor's, copied deliberately** (`CheckActiveAura`): stateless - no instance, no
  registry, no lifetime - blitting at the entity's CURRENT position from a global frame counter. Three
  consequences fall out of that shape instead of being handled: it follows a walking entity for free; warp, death
  and leaving view need no code (the status set is a field of the entity record and dies with it, so the aura
  leak `spell_rendering.md` D.4 exists to design out cannot happen); and it loops for as long as the server says
  the status is on, with nothing to invent for "loop until stopped". The counter being GLOBAL is deliberate too:
  ten shielded players pulse in unison, which reads as one status rather than ten and costs nothing.
- **One renderable per drawn status per entity, gathered apart from the body**, because each needs a depth tie of
  its OWN. On a tile tie the larger number draws later: 0 is the ground/decal layer, 1 an entity standing on it,
  2 anything in the AIR over it (a rain streak, a projectile, an OVERHEAD status aura). A ground aura keeps tie 0
  so the entity stands in front of its own ring (the ring under the feet, not over the character); an overhead
  cloud takes the air tie so it covers the head, for the same reason 1999 drew it last, after the whole body and
  gear stack (`CheckActiveAura2` is the final call of the character draw, `Client/Game.cpp:8840`). The status
  TINT is not a renderable of its own: it draws over the sprite, so it belongs to the body's draw and is read,
  never resolved, there (`update()` advanced both layers' fades once for the frame).
- **The ground line is a FLOOR, not an alignment.** `entity_render_center` is the TILE CENTRE (tile * 32 + 16), so
  half a tile down is the near edge of the tile the entity occupies - the line an aura asked to "sit under the
  player" has to touch; derived from the tile, not measured off one sheet, so it encodes no single piece of
  art's habits. A sheet whose ink already reaches the line keeps its authored height exactly and only one that
  floats entirely above it is pulled down. An alignment would assert where every aura belongs and sink a sheet
  that already reaches the ground; a floor asserts only that no aura may hover entirely ABOVE its owner's tile,
  the one thing that is always wrong. The pivots are 1999's, recovered verbatim, and the original applied a
  SECOND per-sheet offset at draw time (`CheckActiveAura`, `Client/Game.cpp:42095`) - deriving beats
  transcribing, and the original's own numbers are what says so. The reported fault had exactly this split:
  `summon_swirl`'s ink ran -65..-18 and never reached the ground, reading as "one tile up, behind the player" on
  Arrow Protection (user). Measured once per sheet (it walks the frame table), not per aura per frame.
- **The horizontal anchor is a CENTRE, not a line**: an aura is a ring around its owner, so the one thing always
  true on this axis is that the entity stands in the MIDDLE of its ink; nothing about an aura is ever correct
  hanging off to one side, which is why the two axes get different rules. Derived, then checked against the
  numbers 1999 authored by hand (same anchor as `entity_render_center`):

  | sheet | ink x, anchor space | derived | 1999's authored x |
  |---|---|---|---|
  | `fire_ring` | -100 .. -51 | +75 | +75 |
  | `spin_slash` | -120 .. -81 | +100 | +101 |
  | `summon_swirl` | -22 .. 21 | +0 | +0 |

  The worst disagreement is a single pixel, and `summon_swirl` is the control: the one sheet 1999 gave no x
  offset is the one this derives nothing for, and the one the user confirmed already looked right. Truncating
  division is deliberate (75 / 100 / 0 against 75 / 101 / 0; rounding away from zero lands 76 / 101 / 1 and
  misses two of three instead of one).
- **First sight of an aura reads effects.json exactly once** (frame window, pace, blend): every lookup is keyed by
  string and allocates, and would otherwise run per aura per entity per frame. A status whose art key is absent
  from effects.json draws nothing rather than a guessed sheet - but SAYS SO once, because a mis-authored key is
  otherwise indistinguishable from a status that correctly has no aura (the silent-content failure). The sheet is
  loaded once too (`preload_lights` covers every sheet that authors a light block, but an aura on an unlit sheet
  would never draw: `draw_frame` is a silent no-op for art never loaded).
- **The server's sheet wins and the client's only fills a blank** (`status_overlay::aura_effect`):
  `status_effects.display_id` stays authoritative, and the authored presentation in `statuses.json` (same
  `internal_name` as the tint and loc strings, looked up BEFORE the sheet is chosen because it can decide WHICH
  sheet) is consulted only where that column is empty, so no client record can move an aura the server named.
  SQL deliberately seeded five statuses blank and recorded that picking a sheet for them was a client question
  (4.53); this is where the client answers it. The status CACHE exists for exactly this: `entity_status_effects`
  carries a bare integer, only the cache can say what it is, and a miss means not-yet-delivered, so nothing is
  drawn.
- **Static electricity rides the same record and the same walk but is not an aura**: no `draw_item`, drawn after
  the light layer (`draw_status_statics`); a corpse carries none, and a body that has stopped moving has stopped
  crackling.
- **The shortest overlay fade guards the divisor**: the ramp rate is step / duration, so the minimum (authored
  values live in `status_overlays.h`) keeps it off zero, stated in the loader's clamp AND here because either
  alone would leave the other free to divide by nothing.

- **The OVERHEAD aura rule hangs the sheet's lowest ink on the top of THIS entity's own silhouette**, so one sheet
  lands at a different height on a player and on something twice its size (`status_aura_anchor`; resolved in
  `push_status_auras`, not `aura_art_of`, because only this rule needs the entity). It is our derivation of what
  1999 hand-typed - the cloud at `sY + 120 - _iAttackerHeight[type]` (`CheckActiveAura2`,
  `Client/Game.cpp:42148-42152`, a per-owner-type height table). Measured against it: the player body is pivot_y
  -56 (`Wm.pak` sprite 0) and the cloud's lowest ink is -136, so this derives +80 where the original authored
  +85 - 5 px, the same order as the ground floor's worst (34 / 137 / 103 against 1999's 35 / 135 / 107 on the three
  ward sheets). It is measured off the CURRENT animation frame, so the cloud rides the head as the entity moves
  instead of hovering at a fixed height above a bobbing body. A status with no record is GROUND, so nothing that
  already worked moves. **BODY takes the ground branch and only the air tie** (`overhead` and `over_entity` must
  not be collapsed): sparks and flames are placed exactly where a ring would be and simply draw over the entity
  rather than behind it. `fire_flames_smoke` exercises it - 1999's pivots float its ink at -140..-44, entirely
  clear of the tile, so the ground floor pulls it down +60 to -80..+16 and the flames stand on the ground and
  rise past the head (the floor was written for the ward rings; this is the first new sheet to need it). Offsets
  apply to every frame alike, so the sheet's per-frame pivots (its animation path) play unaltered; the camera is
  strictly 1:1 world px to target px, so world nudges are the same number of screen pixels at every zoom. The
  authored colour-mod rides as `draw_frame`'s own `tint_override` (two wards, one ring, told apart by hue), and
  the ring rides the body's own fade (`status_aura_draw::alpha`, 4.79) so an invisible body's ring dissolves with
  it.
- **Static electricity draws AFTER the light layer, not in the depth-sorted pass.** The world pass is multiplied by
  the light layer once finished, so anything drawn in it is only as bright as the light over it allows: a gold
  spark under the moon's fill (about 56, 68, 100) lands near (56, 53, 18), a dull olive smear on a dark body. Drawn
  after that multiply it is added to the finished frame at full strength at noon and midnight alike, and the body
  under it stays as dark as the night made it. The opposite trap is the weather strike's (light drawn INTO the
  light layer is capped by a daylit frame that is already full and vanishes at noon); this is neither. What leaving
  the sorted pass costs - a spark would draw over a wall standing in front of the body - is paid by running each
  body's sparks through the same depth compare the lit effects' cores use, at the body's own row (a nearer sprite
  cuts them, the body does not); with no depth compare they draw uncut, the degradation every effect core takes.

## the body draw: ripple bands, illusion, corpses (client, filed 2026-09-29)

- **The body's ripple is the trees' band mechanism cut by a CLIP instead of a source rect** (`plans/partial/spells.md`
  4.80), because a body is not one sheet: it is the body, every worn piece and any treatment stamped over them,
  and a source-rect band per layer would need every layer to agree on where its rows are. Clipping the whole
  composite to one band and drawing at that band's offset lands exactly the pixels a band of one flattened
  sprite would, at one composite draw per band (about fifteen for a player-sized body) and only while a body
  ripples. Bands are counted UP FROM THE FOOT, so a walk cycle that bobs the head never moves a band edge (only
  the height the wave is measured over, a fraction of a pixel). The lowest band's clip runs on down and the
  highest's on up, and every band's across (`body_ripple_clip_reach`): a boot below the anchor or a weapon over
  the head is still art that must land in SOME band, since a row outside every band would vanish. A body's bands
  are thinner than a crown's: the ripple's phase TRAVELS over a fraction of a tree's height, so the offset changes
  faster per row, and at the authored reach and wavelength six rows keep neighbouring bands within a pixel of
  each other, which is what makes the steps read as a bend. There is no trunk pin on a body (a pinned curve would
  hold the feet still and wave only the head).
- **Illusion's swap is a property of the VIEWER**, resolved once per frame: it cannot differ between two entities
  in one frame, and `local_status_flag_active` walks the local status set on every call. `m_remote_entities`
  holds only OTHER entities and the local body is pushed separately, so "not me" needs no test (1999 compared
  names). **A corpse is disguised too**: 1999 swapped on the drawn tile with no regard for the dying pose, and the
  reason survives the port - a body on the ground is exactly as identifying as a standing one, and leaving
  corpses honest would let a victim read the field by counting the dead. **The disguise branch of the worn-gear
  lookup comes FIRST**: a stand-in body keeps the real player's id (the pose was copied wholesale), so the plain
  lookup would find them and hand back the very gear the swap exists to hide - a crowd with your face wearing
  their own armour. 1999 got this free because its four packed appearance values WERE the equipment; ours are
  two systems and both halves are replaced. Both are LIVE, not a snapshot: a victim who swaps armour
  mid-illusion re-dresses the whole crowd on the next frame.
- **A corpse joins the band under everything**, keyed on `dead`, not on the fade clock: `fade_elapsed` only starts
  once the SERVER retires the body, so a player killed and left lying (the case the report was shot from) holds
  its dying pose with no fade running at all. `dead` is set on every path a body arrives by (the killing
  `attack_event`, an `entity_status` the observer catches up on, an `entity_appeared` already flagged dead) and
  cleared on revive. `draw_band` leads the sort key and is the ONLY key that outranks the row (user rule): a dead
  entity draws behind every other renderable on any row; corpses still sort against each other by row inside
  their band, and the depth stamp and shadow field walk the same list in the same order so all three passes agree
  without either learning what a corpse is. `layer_order` is an EXPLICIT key, not a reliance on sort stability:
  co-located spell layers share tile_y / tile_x / tie, and with mixed blends an opaque layer swapping above and
  below its additive siblings flickers (the four-layer worm-bite found this); push order does not encode it
  (a volley pushes shot-major, and a `one_per_tile` refresh reuses a slot while siblings append), so the sort
  uses the authored index and stays stable for everything that is not a spell layer.
- **Worn gear is resolved once per frame per player**, because the depth stamp (which runs BEFORE the sprite pass)
  needs the same list as the sprite pass and the shadow pass; building it inside the later pass made it
  unreachable from the earlier, and building it twice re-walks `item_catalog` and reallocates per player per
  frame. The pool reuses its vectors (`clear()` keeps capacity), so a screen of players settles into allocating
  nothing after the first frame.
- **Rain streaks, effect previews and spell projectiles join the sorted pass keyed by the tile under their current
  world point**, so an effect is occluded by nearer objects and draws over farther ones (a bolt passes behind a
  tree one row ahead) instead of a flat overlay; ground splashes stay under everything.

## the status body overlay (client, filed 2026-09-29)

_From the block comment over the status body draw (`plans/partial/spells.md` 4.47 tint, 4.50 items 18 and 20 additive
treatments, 4.53 every status authors one, 4.76 two layers, 4.79, 4.80)._

- **The ring under the feet and the body treatment are different mechanisms and coexist**: a warded, chilled
  player carries a ring at their feet and a blue cast over their armour. One path, a handful of knobs: a record
  authors a draw MODEL, its numbers, a body alpha and a ripple. `replace` (chilled / poisoned / inhibited / holds,
  opaque body) is an affliction the body has GONE, per-channel offsets on its own pixels; `composite` (berserk,
  opaque body) is a power-up glowing out of the armour, the art's own light added back over itself;
  `translucent` (invisible, faint body) has no colour at all - a body held steady at 120/255 with its rows
  rippling and no shadow. Two flat models remain working though nothing ships on them (a record authored before
  the others existed keeps the pixels it had); `translucent` falls through both tests and draws nothing at that
  step, which is the point - its whole treatment is the body alpha and the shadow it does not cast.
- **Two layers, only one of them blends**: the first four models resolve ONE winner by priority (Berserk against
  Chilled is one look); `translucent` is resolved apart as a VEIL over the winner, because Invisibility is the one
  treatment with no colour to fight over, so an ally sees an invisible berserker's glow, pool, static and aura,
  all faint. A record on the OTHER layer is no rival: Invisibility never takes the treatment from Berserk and
  Berserk never takes the veil. Enemies see none of it because the server never streams them the body
  (`concealed_from_viewer`); the client's whole part is the layering. A treatment's blend and translucency travel
  together (one look: an additive glow at an alpha record's translucency is neither status). 4.53 had accepted
  that an invisible berserker read as invisible "more of a trade off instead of a real issue"; 4.76 took that back
  for Invisibility alone.
- **The veil dissolves the TREATED body as a whole.** The body draws at the veil's alpha and the treatment is scaled
  by the SAME alpha (the composite's added sheen, the `replace` offsets, a flat colour), so on screen it is
  `ground * (1 - a) + a * (treated body)`: the berserk look at exactly Invisibility's faintness. A sheen left at
  full over a faint body would add the armour's highlights straight onto the ground - an invisible berserker would
  read almost as solid as a visible one, and stacking a buff would quietly undo the translucency the user signed
  off at 120. The status LIGHT is the deliberate exception and stays at full (it lights the ground round the body,
  and at night keeps the faint glow readable); rings and sparks fade with the body (4.79). The treatment is NOT
  scaled by a treatment's OWN translucency: a record authors "how faint the body is" and "how strongly it is
  treated" as two independent numbers, and folding one into the other would fade the treatment in exact step with
  the thing it lies on - hence `status_veil_alpha` rides apart from `status_body_alpha`. It IS scaled by the
  CORPSE fade, or a frozen body dissolved out from under a tint that stayed at full strength, leaving a flat blue
  ghost of a sprite that had gone. Corpse fade and status translucency MULTIPLY (4.50 item 20): an invisible
  player who is killed still fades to nothing instead of stalling at the status's own alpha.
- **The additive blend is why Berserk reaches "armor included" convincingly**: an alpha wash strong enough to read
  as orange on dark plate also flattens the plate (it replaces the sprite's own pixels in proportion to its
  alpha), where an additive one adds to them and every highlight the armour carries survives. It is one extra
  `draw_silhouette` per afflicted entity from the flat white coverage bake the depth stamp already calls every
  frame (a hot cache, not new work). The silhouette covers body + every worn piece and NOT HAIR (baked off the
  body sheet and the equipment paks; hair is a third layer with no bake) - which happens to match 1999, which
  recoloured the body sprite alone (`Game.cpp:8630-8632`) and left mantle, hair, boots and hands untouched, so
  reaching the gear at all is our own improvement and the divergence runs the other way from the usual one.
  **Composite has to INTERLEAVE with the body draw** (it re-draws the entity's own art per layer and additive
  does not occlude, so a pass at the end would push a behind-the-body blade through the chest), which is why the
  treatment is resolved BEFORE the body draws and rides inside the per-band composite (a stamped tint left
  outside would stand still over rows that had moved).
- **`replace` is TWO stamps, and that is the whole of 1999's `PutSpriteRGB`**: a signed per-channel offset is an
  ADD of the channels it pushes up and a SUBTRACT of those it pulls down, and neither pass touches a channel the
  other owns. Frozen's (-50, -15, +10) is a subtract of (50, 15, 0) and an add of (0, 0, 10) - red and green out of
  the body, a little blue in. The clamping at both ends is the model's artefact and is left to happen: crushing
  every dark red texel to nothing is what flattens a held or frozen body into stone, and why this model and not
  `composite` belongs on an affliction. A constant per channel does not care what is underneath, so one stamp over
  the finished entity equals stamping each layer as drawn. The footprint models sit outside the worn test on
  purpose: a creature wears nothing separable and must still be treated.
- **The fade and its clock.** The fade heads to 1 while a tinting status is on and, while one is, to the tail of its
  own countdown, so a status that runs out has already ebbed to nothing when it ends. One line serves both
  endings: a scheduled expiry walks `target` down at the fall rate so the level tracks it, and an early removal
  drops `target` to 0 in one frame and the level eases down at the same rate from where it had reached. The
  deadline is RE-SEEDED ONLY WHEN THE SERVER SPOKE (or a different status took over), because
  `entity_status_effects` arrives on CHANGE, so `remaining_ms` is a snapshot; and it is an ABSOLUTE deadline, not
  `-= step_seconds` - the hang bug `status_icon_bar.h` documents: the 60 Hz step is capped at 5 per rendered frame
  with the rest discarded, so a 5 s stall advanced the tail by 83 ms and a chill would fade late by nearly the
  whole stall. Body alpha is OPAQUE EASED TOWARD the authored value by the same level ramp as the colour (two
  clocks would let one finish first and the body flicker solid under a half-faded glow), then HOLDS (4.80: nothing
  modulates it once landed). A dead body shows only what it was sent (4.79): the server sheds every status at
  death except one flagged to persist, and a corpse layer whose status left the announced set is dropped at once
  rather than ebbing.
- **The status key audit (`audit_status_key_bindings`)** exists because two client tables are keyed on a status's
  `internal_name` (`statuses.json` treatments, `status_icon_bar` bindings) and neither can detect its own typo:
  both are lookups by name where a miss is a legitimate answer (measured off the audit's own boot line,
  2026-09-08: 8 authored treatments against 18 cached statuses, so ten statuses draw no body treatment and a
  wrong key produces exactly the pixels an unauthored status does). So it runs the other way round, told the real
  names by the content cache. It waits for the cache (an empty catalogue is "not delivered yet", and auditing
  against it would report every key broken); it names a bad key as INERT rather than as an error (the file is
  well-formed and it simply never draws; "unknown key" would send the author hunting a parse fault that is not
  there); and it logs the CLEAN result too, with the count (a guard that only speaks when something is wrong cannot
  be told from one never wired up). With the icon table complete an icon miss is now unambiguously a fault. Not
  hypothetical: `statuses.json` authored invisibility's translucency under `invisibility` while the status is
  `invisible`, and it shipped drawing a solid body.
- **A corpse's gear fades with it**: the fade used to be the `if` half of a branch whose `else` was the only place
  equipment was drawn, so a slain player was stripped naked the instant the server retired them, and at full
  opacity (`player_renderer` had no `draw_with_alpha` and the base discarded the alpha). Both halves now run the
  same three passes and the alpha is the only difference. No shadow past the start of the fade.
