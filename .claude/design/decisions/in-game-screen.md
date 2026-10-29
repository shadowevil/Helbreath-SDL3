# the in-game screen (client): clock, casting, warp and entry rationale (BUILT)

_Part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`.
Rationale moved out of `src/client/in_game_screen.cpp` / `.h` comments by the 2026-09-28 short-comments sweep
(wave 2, batch c9; filed 2026-09-29). Sister docs for the same file: `hud-bar.md` (the bar), `status-display.md`
(auras and body tints), `creatures-and-npcs/combat-factions-and-damage-numbers.md` (damage numbers),
`plans/partial/lighting-rework-design.md` 1e (emitters and the depth stamp). Only what those and
`plans/partial/spells.md` do not already carry is here._

**Size and judgment (2026-09-29): this file is ~93 KB, far past the 10 KB assessment threshold, and is KEPT WHOLE for
now** because every section is rationale for ONE source file (`in_game_screen.cpp` / `.h`) and a reader touching that
file wants it in one place; the sweep's rule against splitting without the PM's say-so applies. Proposed split if the PM
wants one: (1) clock: "the client-run world clock" + "the world clock's local advance"; (2) casting: "casting", "the
spell book..." and "spells on the wire" and the scheduling bullets in it; (3) input: "click, move and turn input",
"input ordering" and "notices"; (4) presentation: "world-anchored text", "Illusion", "the draw list" and "death, revive
and combat sound"; (5) `dev-instruments.md` for "dev instruments" (the agent-probe rationale). The two-line stream-order
section at the end goes with (1) or (2).

## the client-run world clock

- **World time `t` is a point on a circle.** It wraps at midnight, so two times must be compared by the SIGNED
  SHORTEST distance around it (`clock_shortest_delta`): 0.01 and 0.99 are 0.02 apart, not 0.98, and the naive
  difference would turn every midnight into a full-speed rewind of the sky.
- **The resync threshold is in REAL seconds of world time, not in `t`**: the same 0.01 of `t` is a third of a
  second on a ten-second day and half a minute on a ten-minute one, so a `t` threshold would snap constantly
  on the first and never on the second. The threshold is ONE PUSH INTERVAL. Below it lies everything ordinary
  timing explains (frame jitter, latency, the 1/65535 quantization of `t` on the wire) and that eases in
  invisibly; at or above it the server's clock has genuinely MOVED (a warp onto a time-pinned map and back, a
  restart, a checkpoint reload), which is a different hour, not drift.
- **An eased correction is deliberately shorter than the push cadence**, so each correction has fully landed
  before the next push and two can never queue or pull against each other, yet long enough that the largest
  eased delta spreads over tens of frames instead of landing as the single visible step this mechanism
  exists to remove.
- **The phase walk is capped per frame.** An ordinary step crosses at most one boundary (two segments); the cap
  only bites when `step_seconds` arrives huge (a stall, a loading hitch, a debugger break). The walk then stops
  early and the clock is left short - the next push corrects it. Grinding through phase after phase to "catch
  up" would burn frames replaying a day nobody watched.

## casting (client side)

- **The client holds no wind-up length at all.** `spell_charge_seconds = 1.28` (the 1999 client's own figure:
  16 magic frames at an effective 80 ms, `MapData.cpp:36-37` plus the sprite-omit toggle at `:1830-1836`) was
  the last client constant that was still the source of truth for a gameplay number (`plans/partial/spells.md` sect. 2).
  It went with the local prediction that used it: the wind-up is the server's `cast_ms` on `spell_cast_begin`,
  the number a haste effect will vary per cast, and the 1999 default now lives in `world.db spells.cast_ms`.
  (Every spell number on the wire is milliseconds and every clock in the screen is seconds, so the conversion
  has one name rather than a literal per site.) `plans/completed/agent_bridge_streaming.md` still describes the
  1.28 s wind-up as of its 2026-09-05 date.
- **The rune circle's height is authored on the SHEET, not in code.** It read as sitting a tile behind the
  caster rather than under them (user, 2026-09-08). The comparison that settles a placement question is the 1999
  art: `energy_ball_8` is `effect5.pak` sprite 7 and our frame table carried its seventeen pivots VERBATIM
  (same rects, same pvx, same pvy), so the height was faithful and the drop is a deliberate change, not a
  correction. There is nothing else to match on the 1999 side: that sprite's only draw site is effect case 57,
  which the 1999 server never dispatches (every `DEF_COMMONTYPE_MAGIC` effect it sends is `magic_number + 100`),
  so the original never drew a rune circle under a casting player at all. Every frame's `pivotY` moved down
  10 px in `effects.hba`, which keeps the authored per-frame track (it compensates the sheet's 35 -> 60 px
  growth) and only lowers it. The wind-up sound clip is warmed at entry: an ogg is decoded whole on first use,
  which would land the decode exactly when the sound should start (the late start); asking for its length
  forces the decode, and the clip plays at natural speed (`plans/partial/spells.md` 4.82).
- **The scan readout holds longer than a rejection notice on purpose**: a refusal is one clause and is done the
  moment it is understood, where the scan is a name and four numbers the player spent mana to obtain. It is
  still transient because it is a SNAPSHOT nothing updates, so a line that stayed would keep asserting a
  hit-point total that stopped being true.
- **A world click swallowed by a cast in flight** carries a closed reason token (`charging`, `aim_sent`) so the
  one event type stays diagnosable. `cancel_too_early` was retired 2026-09-06 with `plans/partial/spells.md` 4.35 point
  4 (a released-but-unresolved cast is cancellable); the right button now sends `spell_cancel_request`, which
  also un-wedged the `aim_sent` dead end (an aim that never resolved used to swallow every click for the rest
  of the session with only Escape as a way out). Arming no longer swallows the aim click: the two-step cast
  expects it DURING the wind-up, so `charging` is now the rare desync case.

## small client facts

- **A running step kicks up dust on dry ground and a splash once it is raining**, alternating sides so
  successive puffs read as left/right footfalls. The wet threshold sits below the drizzle anchor (0.3) so any
  visible rain counts; `weather01` is already shelter-zeroed, so indoor and underground maps stay dry.
- **The dev read-outs share one left column** (perf lines, then the light block directly beneath): the light
  block's start is DERIVED from where the perf block ends, not a copied number to re-check whenever a perf line
  is added. The user-facing FPS counter keeps its own anchor at (8, 8) because it is not dev-gated.
- **The dev diagnostic overlays, free-cam and zoom are session-only game settings** (never persisted;
  a fresh enter starts clean). The performance overlay (`debug_perf`) is the deliberate exception and persists
  across enters within a session. The run toggle is NOT session-only any more: it is a Gameplay setting saved as
  `game.run_toggle` from its checkbox and Ctrl+R, and entering the world keeps it (user, 2026-10-15, HB-0610).
- **The inventory is character-wide, not map state**: cleared on a fresh entry, then filled by the server's
  `inventory_update`, and NOT cleared on a warp (the server does not re-send it), so the bag persists across
  maps. Held-button flags (`m_mouse_held` and kin) are deliberately not cleared on a warp: they mirror the
  physical mouse and self-heal against whatever is under the cursor once the new map streams in.

## warp: what the client resets and why

The fade is `begin_warp` (fade out), `apply_warp` at full black, fade in; server-side rules are in
`world-objects/teleportation.md`.

- **The OLD map's streamed set stays on screen until full black and is dropped at the midpoint swap**
  (deferred from `begin_warp`), so those objects do not pop out while the screen is still bright. The NEW map's
  AOI messages that arrive during the fade-out (the four per-map collections: remote entities, static objects,
  ground items, teleport tiles, plus field cells) are BUFFERED (`m_warp_aoi_buffer`) and replayed after the
  clear, in the same frame (`update()` then `poll_network()` then `render()`), so the sets are repopulated the
  instant the swap becomes visible and there is no empty-map flash. Everything else (movement reconcile,
  combat, vitals, the warp itself, the server clock, inventory) applies live. **Buffering a field cell is not
  optional**: the swap calls `m_spells.clear()`, so a destination cell that arrived during the fade-out would be
  wiped by the very clear emptying the old map, and nothing re-sends it because the server already recorded it
  as known.
- **Queued intent is abandoned on a warp.** A queued walk-to-talk / walk-to-attack is anchored to a target guid,
  and creature guids are global (not per-map), so leaving it set let the per-tick pump resolve it later against
  a same-guid NPC on the destination map and open a conversation or swing with no click behind it - the
  reported "a talk survives a warp" bug. The queued path is dropped too: it was plotted over the old map's grid
  and resuming it could walk the player through walls or off the edge. A warp IS the arrival.
- **Floating overlays and live effects are dropped**: a heal "+N" or queued strike number spawned during the
  fade-out would float over the destination when it fades in (the swap must reveal a clean scene), and spell /
  effect instances are anchored to ABSOLUTE world pixels of the map being left while they light the scene and
  claim casters' shadows - a short burst hid this (the longest is about a second, inside the fade) but a
  sustained effect would have kept burning at the old map's coordinates. A warp interrupts a cast
  (`cast_interrupted`); the effect handle is cleared and the wind-up voice IS stopped, since a clip is not
  held by the effect player and would follow the player across.
- **A revive is a warp**: the dying pose is held through the fade-out (no popping upright) and the "You have
  died" window closes at once so it is not drawn over the fading screen; `apply_warp` clears `m_player_dead` and
  stands the body up on the destination tile at the midpoint. A standing resurrection offer is closed too: the
  server clears the offer when the player revives by their own hand and says nothing (there is no "your offer
  is gone" message and there should not be), so this close is the only thing that takes a Yes/No off the screen
  of a player who is already on their feet (`close()` on an unopened dialog is a no-op).
- Movement and path DO clear at `begin_warp`, not at the swap: input is locked while fading, but a held mouse
  or a pending goal would otherwise re-path the moment the player lands.

## the spell book, the study lifecycle and the two-click cast (client)

- **A bag drag is applied to the owned-items source FIRST (optimistic)**: the inventory dialog is re-fed
  `m_owned_items` every frame, so without it the next frame snaps the icon back to its old slot (the server's
  resnapshot may be a round trip away, and in the local test there is no server at all). The server stays
  authoritative: a rejected move resnapshots the old position back over it.
- **Spell tooltip tokens: the headline set and the ground field's are deliberately SEPARATE.** A field spell's own
  outcome set holds one `place_field` row carrying no magnitude, so its headline band is zero and `{damage_min}`
  never quietly becomes a per-tick number; what a body standing in the field takes lives on the PAYLOAD set that
  row names, projected into the `tooltip_field_*` bands (Poison Cloud and Cloud Kill carry a rider and no strike
  since world.db 0113, so their `{field_damage_*}` does not bind; Fire Wall and Fire Field carry both). The field
  and tick bands are PER TICK, not per cast and not per second: every authored field and periodic status ticks at
  1000 ms today, but the cadence deliberately does not ride the wire (world.db 0078 refused a `{tick_interval}`
  token as "a transform, not a column"), so no `{field_tick}` exists and neither the token names nor the code
  says "per second" - the day one field ticks at 500 ms the word would be a lie no data change could correct.
  Each pair binds only when its computed max is above 0; an unbound token prints VERBATIM and a debug build names
  it once (`spell_text::weave`), the visible failure the house rule wants instead of a 0 that reads as content.
  A band is inputs, never a cached number: world entry and `stats_updated` mark the book dirty so the hover after
  a stat point is spent quotes the new range.
- **The book's row order is sorted (circle, then id)** because the learned set is a hash set whose iteration order
  may differ between runs, and two rows on one page must not swap places between sessions for no visible reason.
  **There are no fallback rows in any build**: the hand-written fixtures that used to fill an empty book read as
  real spells in a live session and were removed once Blizzard existed to exercise the layout; an empty book is
  the honest answer to "what have I learned".
- **Study mode never strands the player's own book.** A learn asked for out of range is answered with
  `npc_interact_end` FIRST and `spell_learned(not_available)` second, so `m_pending_learn_spell_id` is KEPT to speak
  the refusal after the study is gone (a learn confirm still up belongs to a shop that no longer exists). On
  leaving (`npc_interact_end`, a walk out of range, another shop opening, or the player dismissing it) a book that
  PREDATES the study always comes back in normal mode, re-minted in place (`open()` replaces in place and keeps
  the position; a fresh mint builds no dev tabs): a book from before the study is never left closed because the
  player closed the STUDYING view of it. One shop at a time inside an interaction: the server closed an open item
  shop when it opened this one, so its window goes too, with the guid cleared FIRST so the per-frame "player closed
  the shop" check does not read the close as a leave. The auto-advance toggle persists in settings (the
  `shop_skip_sell_confirm` idiom); no sound is played on a learn request because the confirm's Yes already played
  the kit click (1999's request sound E14 is that click).
- **A re-arm replaces the arm** (`plans/partial/spells.md` 4.35d): this used to be a refusal, because the server dropped a
  second `spell_arm_request` silently; both halves are gone, the server cancels the old cast unconditionally, and a
  client that still refused would leave re-arm broken from the other side - the book's highlight has ALREADY moved
  to the new row when this is called, so refusing meant the screen said one spell and the server held another. The
  old arm's cancel echoes back as `spell_cast_cancelled` BEFORE the new `spell_cast_begin`, and that echo takes the
  old rune circle, pose, voice and overhead name down; what the client records is that an echo is coming, so
  `handle_spell_cast_cancelled` does not read it as the world cancelling the NEW arm (which would clear a
  selection the server is about to honour). A LOCAL-ONLY arm (the dev Magic page, spell id 0) sends the cancel
  itself, before the state is overwritten (so the journal names the dropped arm), since no `spell_arm_request`
  follows to displace the old one and the server would keep a rooted caster armed for a cast the player walked
  away from.
- **The aim is on the wire and the arm is NOT spent**: the spell stays armed (book row lit, cursor in its cast
  frame) because an aim can be refused (out of range, no valid target, forbidden) and a refused aim leaves the cast
  armed and re-clickable - disarming would make every mis-click cost a whole wind-up. Further world clicks are
  swallowed until the server answers because the server DROPS a second release against one arm as an anti-cheat
  signal; `released` makes that click a recorded no-op instead of a packet that vanishes. Selecting a spell does
  nothing else locally (no pose, rune, voice or root - every one is the server's `spell_cast_begin`), so a refused
  arm looks like nothing happened rather than a cast that fizzled halfway. A self-cast has no direction
  (`direction_to` returns south for a zero delta), so the caster keeps the facing it has instead of snapping south.
  The client composes none of the cast's footprint: a locally invented one would draw ice on tiles the resolver
  never touched, the one thing a renderer must not do.

## spells on the wire: what each message does to the client (filed 2026-09-29)

_The slice in one sentence (from the block comment): the client asks, and renders exactly what comes back.
Inbound `0x00BB-0x00BF` + `0x00C6`, outbound `0x00C3-0x00C5`; the spec is `plans/partial/spells.md`._

- **The aim is a server statement, not something the client composes.** `spell_cast_resolved` carries
  `aim_x` / `aim_y` (the tile the resolver centred its area outcome on) because a spell's authored climax has to
  land there and the beat list cannot answer it (an area's farthest beat is its own corner, not the aim).
  `spell_cast_begin` is broadcast at ARM, before any aim exists, so its `tile_x` / `tile_y` are the CASTER'S OWN
  tile and are deliberately unread. Step 1 (arm) carries no aim and starts the wind-up (the server answers with
  `spell_cast_begin`: pose, circle, voice); step 2 (release) may arrive DURING the wind-up or after it, because the
  server resolves when its own `cast_ms` elapses either way, so gating the click on the wind-up finishing would
  put a click's worth of delay on every cast for nothing. The cancel carries NO payload (the session names the
  caster and the server drops what THAT caster has armed, so there is no spell id to disagree about; a cancel
  racing the resolve is a plain server-side no-op, which is what lets it be sent on intent).
- **The wind-up is the server's `cast_ms` and nothing else**: a haste effect will vary it per cast, and pacing the
  circle to anything else would put art and authority out of step (they already differ per spell). Our own cast
  starts its one wind-up at `spell_cast_begin`; there is no local guess to reconcile. The auto-release for a
  self-cast is gone (world.db 0064 re-pointed the four protections at the ground; no row carries `target_kind` 0),
  so the aim always comes from a click. The overhead spell name (4.11) goes up at BEGIN on every caster because
  the original announced the cast as it began, which is what makes a wind-up readable. The rune circle is drawn on
  REMOTE casters' feet as well (without it a remote caster stood still for a second and then ice appeared), at
  `ground_level` so it draws UNDER the caster it belongs to, paced to the server's window. The wind-up voice plays
  at the clip's natural speed for our own caster as for everyone's (1999); it used to be resampled to fill the
  wind-up, about 1.6x fast and high over a 1280 ms cast, and the user reversed that. The clip can outlast the
  wind-up, so a cast that FIRES lets it finish and only an abandoned one cuts it.
- **Everything the wind-up put out comes down together when it ends without firing**, ours and a stranger's alike:
  circle, charge pose, voice and the name over the head (the name is chrome of the wind-up, and must not sit over
  someone who has visibly stopped). With the aim window deleted (4.35a) a cancelled cast has no natural end, so
  the rune circle a REMOTE cast started (it lives the server's whole `cast_ms`) would burn on empty ground
  forever if the caster were refused, died, warped or left view. Both stops are unconditional (a handle whose
  instance already finished matches nothing).
- **Refusals are three groups, and they do different things to the arm** (4.32 amended). A REFUSAL is only what
  this handler sees; a cast the WORLD took away arrives as `spell_cast_cancelled` (4.35), and the two overlap on
  death and warp where the server sends both (the cancel retracts the circle on every observer, the notice
  explains it to the caster; both idempotent, order irrelevant). A player's OWN cancel (right click, a step, a
  re-arm) carries no notice by design, so `cast_interrupted` (15) now means strictly death or warp.
  - **An aim refusal refuses the CLICK, never the cast**: the wind-up is real and either running or over with the
    arm still held, so the spell returns to ARMED and the next click re-aims free - an arm ends when CAST or
    CANCELLED and by nothing else (4.35a2). `already_protected` belongs here (4.46): the ward is refused at the AIM
    gate before mana is spent and the protections are tile-aimed, so the next tile may hold an unwarded ally;
    dropping the arm would charge a second wind-up for pointing at the one square already covered. So does
    `safe_mode_forbids`, the one member re-aiming does NOT fix (every tile answers the same, the player's own
    attack mode refused it): it is here because of what the group protects (the arm, when the server refused
    before arming anything and nothing was spent); the recovery is Ctrl+A and a second click, and charging a
    full wind-up for a toggle is the tax the group exists to avoid.
  - **A refused ARM** (no wind-up, no `spell_cast_begin`): nothing to end, but the book lit a row the server never
    armed and must stop saying so. The three stat codes (18/22/23) are ONE refusal split three ways for the
    WORDING alone and must never drift apart in what they do to the arm.
  - **A cast over without resolving** (fizzle, death, warp - "the aim window ran out" cannot happen since an arm no
    longer expires): release the wind-up (else the caster holds the charge pose and circle until the effect runs
    out) and drop the arm; `spell_cast_cancelled` does the same work and usually lands first, both idempotent.
  - **`notice_code` 21 (a status on us refused the action) is the one code whose meaning depends on OUR OWN arm
    state**: `armed` = the ARM gate refused and the server armed nothing (drop the row); `released` = the RELEASE
    gate refused, the server STILL HOLDS the arm and spent nothing, so it is an aim refusal (back to armed; losing
    the arm would charge a second wind-up for a status the player must wait out and disagree with the server
    about what is armed); `none` = an attack or pickup was refused and the notice line is the whole answer.
- **Whose cancel was this?** `spell_cast_cancelled` carries a caster id and nothing else, so the client remembers
  whether it asked. The one case where clearing the arm would be WRONG is the re-arm (one `spell_arm_request`
  cancels the old cast and arms the new, so the message arrives with the NEW selection already in the arm state;
  clearing it would leave the player winding up a cast the book no longer shows and no click can aim - the wedge
  4.35 exists to close). Every other cancel is news and disarms: death, a warp, a fizzle, and above all TAKING
  DAMAGE, the route the user hit in live play. The flag is a single bool and fails in the SAFE direction (losing it
  costs a re-pick; a stale one would strand a character), is dropped whenever nothing local is left for it to
  protect, and is reset at the one point every cast-ending route passes (`disarm_spell`, which is why
  `cancel_armed_cast` disarms BEFORE it counts its own echo). A local abandon never depends on it
  (`cancel_armed_cast` tears down first and asks second), so no dropped packet can leave the player unable to free
  themselves. Both the right click and a step the player asked for go through ONE helper: they used to disagree
  (the right click tore down locally and told nobody, so the server kept a rooted caster armed, dropped the
  player's NEXT spell as a duplicate arm, and refused moving outright with `move_reject` reason 5) - the client
  half of 4.35c. Any cast the player can still call off is cancellable (4.35 point 4); the one state that is not
  is a resolved cast, by which time there is nothing to see. A local-only arm (dev Magic page) never reached the
  server and has nothing to release; it consumes its arm at the click (nothing is coming back), where a SERVER
  spell is disarmed by its resolve or by a refusal that ends it - which is what lets a refused aim be re-clicked.
- **The arm is spent at the resolve, once**: the aim click deliberately does not spend it, and the book's row
  un-lights at the resolve, which tells the player the spell has gone; casting again means picking the row again,
  as the original did (`Game.cpp:32499` resets the magic command the moment it fires).
- **Beats and hits.** The wire offsets give the ORDER a storm sweeps in and how tiles are spaced; the spell's
  authored volley gives how long the whole thing takes and how ragged it is, and `spell_player` maps one onto the
  other, so a corridor reads as the column of falling ice it was composed as. **One beat means "the art is the
  whole picture"** (`spell_player::cast_volley_beat`): on the wire sprites equal beats, so a spell whose authored
  art multiplies itself (`ice_strike`'s 21 shards, `energy_strike`'s 8 strikes) drew exactly one sprite when its
  outcome asked for a single beat at the aim; a sweep still gets one shot per beat (many beats mean the SERVER
  owns the footprint and a second invented one would double the picture). The test is the beat count alone, so
  no wire change. The footprint the server damages is in whole tiles, `area_x/y_tiles` being HALF-extents (2n+1
  per axis, the resolver's own arithmetic, so retuning it in world.db moves the picture in one edit, 4.33); BOTH
  the one-beat volley and the climax are sized by it - the volley was not, so `ice_strike` drew 21 shards over
  3.5 x 1.75 tiles inside a 5x5 it damaged, the "ice landing on people standing outside the visible burst" 4.33
  was written against. **A beat is a tile, not a hit**: its `target_id` is an anchor for numbers that arrive
  separately (an id this viewer never heard of draws at its tile; a beat may carry the CASTER's id when his tile
  falls in the footprint and he takes no damage), so nothing there consults the entity map or draws a number. The
  climax plays once on the aim tile after the LAST beat (the aim is not one of the tiles the schedule names); a
  spell with no authored burst never looks for an aim.
- **Hits arrive after the resolve now (per-beat resolution)**, so the ordinary path times a hit against the
  schedule already held (numbers walk down a corridor with the ice instead of all appearing at the resolve); a
  miss there is legitimate (no beat names this target: land at once rather than wait for a schedule that never
  mentions it). The resolve still walks impacts found already queued, because ordering is the server's to choose:
  such an impact is still un-ticked (the frame runs `update()` before `poll_network()`), so placing it there is
  exactly as good as having known the offset. A hit is a SPELL by `spell_id` alone: a periodic status tick rides
  the same message with `spell_id` 0 and element byte 0, which is MAGIC now (4.73b), so neither element nor
  `cast_id` can tell them apart. **DIRECT vs SPLASH is read off the wire, never inferred**: it rides the impact
  queue because the message is long gone at the readout, and nothing is left to derive it from (an
  `emits_beats` 0 outcome draws no beats and a corridor's direct set is its Bresenham path); it is a separate axis
  from `result` (a splash tile can be resisted or immune). **A resist is not silence**: it carries no number (the
  payload did not apply), so it reads out as a word - without it a resisted cast and a cast that never fired
  look alike, which is the confusion `spell_hit_result` exists to end. Only a blow the local player dealt or took
  reads out (same as melee); the FLINCH is not gated.
- **One readout per pool change, and the local player's belongs to the pool push, not the spell.** A heal on
  yourself drew TWO identical figures (user, 2026-09-06): this one and the green "+N" the `entity_hp` handler
  floats for any HP gain. The pool push must survive, being the ONLY readout a regen tick or drunk potion has (no
  `spell_hit` is sent for either) and already at the position the user picked. Exact, not a de-duplication
  window (which arrival order rules out anyway: the server calls `apply_health_delta` -> `broadcast_entity_hp`
  BEFORE `broadcast_spell_hit`, so the pool push is handled first in the same pump): a landed spell heal on the
  local player ALWAYS produces an `entity_hp` gain that reads out, one for one - `spell_hit.amount` is
  `-(hp_after - hp_before)`, the applied delta, not the roll; a heal of 0 (already full) shows nothing on either
  path; the handler's `prev_hp > 0` respawn guard can never bite (`collect_tile_occupants` skips a dead session);
  MP and SP never ride `spell_hit` (owner-private in `vitals_update`), so a negative amount is always HP. A heal
  on ANYONE ELSE keeps its spell readout (`entity_hp` is only read out for the local player, and creatures get
  none).
- **Only damage staggers** (user, 2026-09-06: *"Healing also causes the damage animation instead of doing
  nothing"*): `amount` is the wire's own discriminator ("damage, or healing as a NEGATIVE"), and a landed payload
  of 0 (the status-only outcome: a protection on an ally) staggered too. Being helped is not being hit; a resist
  and an immunity already cleared it. A hit the target SURVIVES sounds its recoil (the thud, then the voice): 1999
  broadcast magic damage as the damage motion a blow uses (`Effect_Damage_Spot`, `sV2 = 0`) and voiced that
  motion; a kill sent the dying motion, voiced by the killed branch.
- **Ground fields and statuses.** A cache miss for a field's spell says so once and draws nothing (the hazard is
  still ticking and its hits read out on their own). On a field's vanish, the `reason` decides the one thing: expiry
  and early removal are the hazard ENDING (the art dies down); leaving the interest area is the OBSERVER moving,
  and an outro there would show a wall dying while it still burns behind us and the next step back would stream it
  in alive again; an unknown code from a newer server errs toward the outro (a dying fire is a smaller lie than
  one burning on a tile the server no longer holds). The status message is the COMPLETE list: assign, never merge
  (an empty list is the server saying nothing is on them; an accumulating client would hold statuses that expired
  minutes ago), `remaining_ms` is a display hint and never a timer that decides anything (a status is not dropped
  locally when its countdown hits zero), and the revision bump is on EVERY message, including one that changes
  nothing, because an unchanged set still carries a newer `remaining_ms` than the copy being aged. The journal
  records the internal name and aura art key the client could RESOLVE the id into: an empty pair is the
  signature of an undelivered cache, otherwise indistinguishable on screen from a status with no aura.
- **A local-only cast (the dev Magic page, spell id 0)** sends nothing, so nothing comes back: the local
  composition still runs (which keeps effect authoring possible against `spells.json` entries no world.db row
  exists for) and carries its own movement lock. A real spell must NOT take that path or it would draw the cast
  twice, once invented and once resolved.

- **Damage numbers and flinches are scheduled onto the strike, and a spell's onto its beat.** An `attack_event`'s number
  is not shown at the swing's START but queued to appear when the swing's strike lands (a fraction of the attacker's
  attack-animation duration), so it reads as connected to the blow rather than popping at the wind-up. The queue
  carries the FLINCH too, so it is scheduled for every `attack_event` that lands, including fights the local
  player is not in (a bystander must still see the struck target recoil); only the NUMBER is the local player's
  business, so `show_number` gates that one step and nothing else. **Measured ordering: the server sends `spell_hit`
  BEFORE `spell_cast_resolved` for the same cast**, so the beat schedule an impact wants to be timed against does
  not exist yet when the impact is queued; the impact carries its `cast_id` and the resolve, arriving in the SAME
  pump, goes back and places it on the beat that anchored it (a small list, not a map: casts are few, short-lived
  and scanned once per hit). Nothing on a hit says WHEN in the schedule its target was struck, and the mapping
  (target id to the earliest beat offset naming it, in beat order) is what makes an ice corridor's number appear
  with the ice that caused it rather than all at the resolve. A field tick arrives with `cast_id` = the field's
  id, needing no handling: an unknown `cast_id` already means "no schedule names this target" and reads out at
  once, exactly right for a hazard that struck someone standing in it this second. The recoil-sound flag (the hit
  thud and the target's voice) is set only by `spell_hit` for a damaging spell the target SURVIVES; a swing sounds at
  its `attack_event` and a kill plays the dying voice instead.
- **The wind-up's rune circle and voice are held by handle and DROPPED, not stopped, on a normal finish** (IS-0011):
  the circle was paced to fill exactly the wind-up window and the voice plays its natural length, which can run past
  it (`plans/partial/spells.md` 4.82). Only an abandoned cast ENDS them (one function does both, so a cancel cannot silence
  the voice while leaving the circle burning, or the reverse; unconditional because a handle whose instance already
  retired matches nothing). The wind-up the client holds is the server's only: selecting a spell in the book only
  ARMS it, so the player never sees a wind-up the server has not approved and the client never roots a caster the
  server has not rooted; `m_cast_lock_seconds` is the separate hold for a purely LOCAL cast (the dev Magic page).

## world-anchored text and overlays (filed 2026-09-29)

- **A nameplate, a damage number, an item label and a say bubble are WORLD OBJECTS**: their size, gap above the
  head, drop below the foot and rise distance are all world measurements multiplied by `world_text_scale()`, so
  at the far zoom the name shrinks with the character it names and a blow reads at the scale of the character that
  took it. Nothing there compensates for the zoom. The scale is deliberately UNIFORM (the vertical world-px to
  UI-px ratio on both axes) while the x POSITION still carries `overlay_scale`: in the stretch aspect the world is
  magnified further horizontally, and a label following that anisotropy exactly would draw stretched glyphs.
  Anchors go through ONE function (`entity_render_center`, the expression `draw_world_sprites` places the sprite
  at, sampled at the same instant) - two call sites computing "where is this character drawn" is how a nameplate
  or a say bubble ends up a tile behind its own character, and the copies read as correct until one changes. The
  local player is not in `m_remote_entities` (the server broadcasts a say line back to its speaker), so that is
  the path a player's own bubble takes.
- **Atlases for scaled text are picked at the RESTING density, not the live one**: a damage number pops (scales up
  with overshoot) then slides and fades; resolving the atlas at the popping density would mint an atlas per frame
  and thrash the cache, so a number is native-sharp once settled and only minified during the fraction of a
  second it grows. The plate is post-scaled by `plate_scale` and drawn outside any UI-scale scope, so it takes the
  atlas baked at exactly that density (a NEAREST-sampled atlas resamples badly); the pinned face still supplies the
  LOGICAL metrics, resolved ONCE per pass (the lazy reference stays valid for the whole pass, `font_cache.h`).
  Small hits use a smaller plainer TTF in BOTH font modes: low damage should not shout. The decorative face is a
  pinned SCREEN-density binding (the sprite bank it replaced was fixed-resolution art that magnified with the
  world, so it was only ever crisp at one zoom).
- **The hover name is shown for a player and for a corpse too**: identifying is a different question from
  targeting, and reading who died is exactly what a body answers in a game with no killfeed. The whole plate is
  drawn from ONE identity (`viewed_identity_of`): colour, faction line and criminal red were three independent
  reads (`relationship()`, `get_faction()`, `is_criminal()`), so a lie applied to one produced a green plate
  reading "Elvine Criminal" in red; that single answer is what makes Illusion (#80 / #90) a two-line change
  instead of a bug farm. Under `disguises_factions` the allegiance line is ONE FIXED STRING in ONE FIXED GREY and
  asks `compute_relationship` nothing. It REPLACES the old lie rather than joining it: that line used to print
  the VIEWER'S OWN faction on everything, so a field of enemies read friendly-green - a specific, confident
  falsehood a player who learns the tell reads as "that one is lying to me", so they had MORE information than
  before the spell; "(Unknown)" leaks nothing and is the string the original chose. Confusion carries no
  appearance swap and no name mask, so this line is the entirety of what it does, and Illusion carries the same
  flag, which makes it a strict superset of Confusion. The text of both branches comes from one helper (the probe
  reads the same one); only the colour is decided at the draw, because the honest line's colour is a relationship
  the withheld line never computes.
- **Item labels** name only the top item on a tile, with an ellipsis hint that a stack lies beneath
  (Diablo-style); the lift off the tile is a WORLD distance so the label keeps its place at any zoom.
- **A bag drag released over an open WINDOW must not drop on the ground**: a same-bag reposition the inventory
  refuses reaches the broker as a "rejected" drop and returns not-handled so the source repositions; only a
  release over the WORLD drops on the local player's tile. The drop-warning setting applies to everything: ON
  puts the confirm first and a STACK chains into the amount picker on Yes; OFF sends a stack straight to the
  picker and drops a single item at once. The bag reflects the drop optimistically and the server's
  `inventory_update` corrects a rejected one (a full tile).

## Illusion, the client half (`plans/partial/spells.md` 4.50 items 25-28; filed 2026-09-29)

- **Four spells, one mechanism: a status on the VICTIM that changes what the VICTIM sees.** Illusion (#80) and
  Mass Illusion (#90) share `disguises_factions`; Illusion Movement (#77) and Mass Illusion Movement (#95) share
  `inverts_movement`; a "mass" form is the same status over a 5x5 from the aim and needs nothing on the client.
  **Why the client and not the wire**: the deception is per-viewer and the viewer holds the status, so reading it
  off the local player's own set costs no packet, no per-observer fan-out and no refresh problem
  (`protocol.h status_effect_cache_row` has the full argument and the one case - an entity that looks friendly
  to EVERYONE - this shape cannot express). A status the cache has not delivered resolves to nullptr and
  contributes NOTHING: an undelivered catalogue must never invent a deception, because a player fooled by a cache
  miss could never be told why.
- **What is left on the name line**: the criminal brand is dropped (a plate whose allegiance reads "(Unknown)" over
  a name burning red is a broken disguise, not a partial one), and `team` is still overridden so anything reading
  the DISPLAYED identity (the bridge probe's `plate_faction`) sees one answer. The disguise covers CREATURES as
  well as players for the allegiance line: that is 1999 read exactly ("(Unknown)" is written by `DrawNpcName`,
  the creature plate; the player plate got its lie from the swapped status word), and applying the one string to
  both is the only reading under which Confusion, which does no appearance swap, does what its notify string
  claims ("impossible to determine player allegience"). The local player never reaches it (the plate is drawn only
  for the hovered `m_remote_entities` entry), so a victim's own criminal brand is never hidden from them by their
  own illusion. **Rule 0 no longer leaks through the plate**, a side effect worth recording:
  `compute_relationship`'s first line is `if (viewer.criminal_count > 0) return enemy`, consulted before the target
  is looked at, so while the VIEWER was a flagged criminal the old faction-colour lie was a complete no-op on them
  (every plate already read enemy-red); a fixed string in a fixed grey asks nothing, so the viewer's own brand
  cannot colour it. Whether a spell may talk a criminal out of seeing the world as hostile is still unanswered and
  belongs to the CURSOR, which stays honest either way.
- **The NAME is the half that actually delivers the spell** (world.db 0106 `masks_identity`; `Game.cpp:29232`, whose
  whole name block is guarded by `if (m_iIlusionOwnerH == 0)` and whose else branch writes "?????"): a field of
  identical bodies with their real names floating over them is not a disguise, and the appearance swap alone would
  ship a spell that fails its own description. Players only, matching the swap and 1999 (`DrawObjectName` writes
  the masked string; `DrawNpcName` keeps printing the creature's kind - a plate that names WHAT it is conceals
  nothing when hidden). A creature's kind name localizes through the content cache: the wire's TEMPLATE id
  (creatures cache -> exact template `internal_name`) disambiguates shared art like the three guard templates;
  fall back to the registry ART name when the template is not cached; a missing `creature.<name>.name` shows the
  raw internal name.
- **The pose is theirs, the look is yours**: tile, slide origin and clock, facing, action, animation phase and
  stance come from the entity they really are (a disguised player still walks where they walk and swings when they
  swing); only `look()` is replaced, which is the whole of 1999's substitution once its four packed appearance
  values and appearance colour are expressed as our appearance struct. **The status word is deliberately NOT
  copied** (1999 copied `_tmp_iStatus = m_iStatus_IE`): half of it was the foe/citizen/criminal bits, which are the
  faction lie handled by `viewed_identity_of`, and the other half drove the body treatments, far richer here
  (`status_overlays.h`) - copying the viewer's treatment onto everyone would push an invisible player back to
  opaque and un-freeze a frozen one; a disguise that REVEALS is worse than none.
- **Illusion Movement reflects the goal through the player**: `goal' = p + (p - goal)` (click north-east, walk
  south-west by the same number of tiles - what "inverts the players movements" means for a click-to-move game with
  no movement keys). Nothing is clamped: `issue_move_to` re-reads walkability and occupancy from the mirrored tile
  and finds no path when the reflection lands off the map or in a wall, the same outcome as clicking a wall. **The
  reflection moves with the player**, and on the HELD drag that is a real behaviour: a single click mirrors once
  and arrives, but the held drag re-mirrors every repath tick from the new tile, so the goal recedes a tile per
  tile walked and a victim holding the button toward somewhere flees it for as long as they hold - the held drag
  (which already tracks the cursor) run backwards, and more disorienting than a fixed inversion.

## click, move and turn input (client, filed 2026-09-29)

- **A ground click always walks as near as it can (HB-0765, 2026-10-28).** A click on a blocked tile, or on one no
  walk reaches, walks to the nearest reachable tile (octile to the click; ties to the tile nearer the player, then
  ring order). Teleports keep HB-0348's rule - never crossed or stepped on unless the click is on the teleport's own
  cluster - but nearer ground past one no longer refuses the click: the walk stops at the nearest tile reachable
  without a teleport (verdict `teleport_avoided`). This retires the HB-0348 refusal (`move_refused`, "only a
  teleport leads there"), which left every wall tile around a door a dead click. User: "I am not a fan of clicking
  beyond my destination, even if it's a blocked tile, and not moving. ... that makes it difficult to move up to a
  wall unless I click the tile just before the wall." A click on our own tile is still a stop; the held-drag repath
  follows the same rule.
- **A turn is adopted locally, then corrected** (unlike the stance toggle, which waits for the server): a turn is
  frequent and throttled, so a round trip before the sprite moves would put ~one RTT of lag on the most
  twitch-responsive input in the game. Authority is kept - a facing the server refuses (its rate limit) is
  re-asserted by `entity_facing_changed`, applied over the local value. A turn to the facing already held sends
  nothing (a held right button ticks ten times a second; re-sending would be pure fan-out to every observer).
- **A move onto the tile we already stand on is a STOP, not a move**: clear the goal and path so a held repath
  that lands on the player's own tile settles instead of leaving an empty-path goal that pins the walk pose (the
  "walk animation never ends" bug). A step is ready once the current RENDER SLIDE has finished, gated on the slide's
  own clock not the action: a STANDING player can still have a slide in flight (the glide after a rejected step,
  `reconcile_reject`), and reading "not moving" as "ready" both cut that glide short and turned a rejected step
  into a fresh request every round trip instead of one per step-time (`move_progress()` is 1.0 with no slide, so
  an idle player is ready at once). Running is decided at the tile boundary (shift or the Ctrl+R toggle), so a
  mid-slide change never alters the tile in progress; a character out of stamina is forced to walk (the server
  downgrades a 0-SP run, so we predict it too and avoid a run/walk animation mismatch; offline test modes have no
  live SP and are never gated). The right-click stop is the original's: ask "is the right button down" at every
  tile while moving and halt at the boundary; direction only changes once stopped.
- **A run kicks dust off the tile being LEFT** (the foot pushing off), one puff per step; walking raises none - the
  1999 client drew this sprite only for a run or a tremor (`Game.cpp:5787`, "Traces de pas ou Tremor"). It
  alternates about +/-4 px, the run sheet's own planted foot. **No status suppresses it, deliberately**: the user's
  Invisibility spec is explicit that footstep PARTICLES and sounds keep playing, because they are the spell's
  counterplay.
- **A step onto a teleport tile is the last we may take**: the server locks us the instant it lands and would reject
  anything further, so the queued path is truncated there; the player slides fully on and the warp resolves a
  slide-length later with no rejected step or snap-back jitter. On a rejected step (`reconcile_reject`) three
  separate decisions used to be one: WHERE (the authoritative tile is not negotiable, but under one tile it is
  GLIDED back over a step-time because `set_tile` ends the slide and teleported the sprite mid-stride; larger is a
  warp and snaps), THE POSE (`start_rest()`, not a forced `stand_peace` - a rejected step visibly dropped a
  player out of combat stance), THE JOURNEY (only an OCCUPANCY loss keeps the goal: the winner is now in our
  occupancy set, so a fresh path detours; the common case is the follow stall, A one tile behind B rejected on B's
  vacated tile and stopping dead; every other reason is an authority correction - bad origin, too fast, immobile,
  out of range - and re-plans nothing). Moving cancels the cast (4.35b) on the player's INTENT, which is what the
  server matches (it cancels when the move REQUEST arrives, before validating), so a step refused for terrain or a
  lost tile race still ends the cast on both sides; a client waiting for `move_confirm` would hold a cast the
  server had dropped. Talking replaces any combat intent and clears the held-mouse flags at once: the conversation
  bar consumes every button event, so the normal mouse-up reset never runs and a still-armed held-follow dragged
  the player toward the cursor the moment they moved the mouse (the reported "stuck mouse button" after talking).
- **Self versus others under the cursor**: identifying is a different question from swinging, so every streamed
  entity - player or creature, living or dead - is a hit-test candidate with no filter in front of it (as the 1999
  client contact-tested every drawn object), and whether it may be SWUNG AT is a separate verdict on whatever the
  cursor landed on. Our own body is tested pixel-perfect exactly as every remote is; the generous self box (~one
  tile wide, body+head tall) is what swallowed overlapping entities in the first place and is not used where a
  pick is needed (clicks on body and head map to a tile NORTH of the foot, the cause of the click "passing through"
  to a move). Where both silhouettes cover the point the one drawn LATER wins (the same (row, column) key the
  sorted pass uses; the corpse band is left out because a corpse is neither attackable nor interactable). A held
  left button re-selects from what is under the cursor NOW (self -> pickup, enemy -> attack, ground -> move), in
  the same order as the click, so dragging over a creature standing north of us keeps attacking instead of flipping
  to pickup the moment its art touches our self box; it does NOT flip to pickup while a move is in flight
  (`tile_x/y` jumps to the DESTINATION when a step starts, so a 1-tile move puts the cursor momentarily on our own
  tile and switching would wipe the goal). The held RIGHT button is action-only (stationary attack, pickup, or
  facing) and never moves or paths.
- **The swing samples safe attack mode at the swing**: `1` = protected, and a target the server calls `needs_force`
  is refused; `0` opens the swing at a target that is not hostile. The polarity is the REVERSE of the `ctrl_attack`
  this field replaced, so it is read through the accessor and never inverted by hand. It is the MELEE sampler, so a
  held Ctrl still opens one blow at an ally, read from the SAME value `attackable_target` gates on: reading only
  `ctrl_down` was a real split - with the latch armed and no key held the cursor advertised the swing, the click
  sent it, and the server dropped it at its `needs_force` gate with nothing shown for the miss.

## notices, and local versus server strings (client, filed 2026-09-29)

- **The cast gate's stat backstop is three codes since 2026-09-09** (`protocol.h` 18 / 22 / 23). One gate tests
  INT, level and SPI and answered all three with `int_too_low`, so the string had to stay vague ("you are not wise
  enough"); Resurrection (INT 100 / SPI 200) made that absurd - a caster with INT 200 was told their intelligence
  was too low - so each requirement carries its own code and line, `int_too_low` narrowed to INT alone, and the
  server sends the first unmet one only. `spell_not_known` is authored though the cast path never sends it (an
  unlearned cast is dropped silently, an anti-cheat signal): the acquisition path can raise it and a code with no
  string is a silent failure either way. `notice_code` 20 (safe attack mode refused a cast) is the attack-mode half
  only: a field spell in a no-damage zone answers `magic_forbidden` (17), so that string must not mention safe
  zones. `notice_code` 21 names neither a status nor an action: it is one code for all three gates (`blocks_cast` /
  `blocks_attack` / `blocks_pickup`), the player knows which action they tried, and which status is answered by
  their own icon bar and its pie timer.
- **A refusal decided on the client uses `world.LOCAL_notice.*`, through `show_local_notice`**, not
  `world.notice.*`: the latter read exactly like one of the server's `notice_code` strings (there has never been a
  `wrong_sex` in the enum, because that refusal is decided here - a wrong-sex equip is blocked up front so it never
  leaves the bag, the server enforcing the same rule as the anti-cheat backstop) and the namespace should say
  which kind it is without checking the enum.
- **The scan answer (4.60) is caster-only, never broadcast, and drawn as a READING, not a bar**: it is a snapshot
  taken when the beat resolved and nothing re-sends it when the target's hp moves, so a bar kept on screen would
  keep asserting a number that stopped being true; a line that says what was true and then goes cannot lie about
  when it was true. The string is composed on the client because the server sends the VALUES (1999 assembled
  " Player: %s HP:%d MP:%d." server-side down its chat channel, a pre-resolved localized string on the wire), and
  the name resolves through the content cache or shows RAW (a character has no entry and correctly misses; an
  un-localized creature shows its internal name, the house rule working).

## the draw list and the remote entity record (client, filed 2026-09-29)

- **State that must outlive its cause lives on the entity record, not in a side map keyed by object id.** Object ids
  are recycled by the server, so a side map outlives its entity on every removal path but one and a new entity
  landing on a retired id inherits stale state: the footstep watcher's last step (a new entity missed, or
  spuriously fired, its first footfall) and the status overlay fades (it would inherit a half-faded tint). On the
  record, the state dies with the entity exactly as the aura does - which is the whole of the conceal hand-off: when
  the server stops streaming an entity to a viewer, `entity_vanished` erases the record in the same pump, and every
  status visual (treatment, veil, aura, static, light) is gathered per frame off the live map, so none can outlive
  the body. A remote is stored POLYMORPHICALLY so the correct shared subclass drives its animation clock, and
  `is_creature` (not `display_id`) selects the renderer: `display_id` 0 is both a real creature (the slime) and the
  default for a player. The entity's status set is REPLACED WHOLE on every `entity_status_effects`, never merged
  (the message is the whole list, so an empty one means nothing is on them).
- **A status overlay's copied fields are copied because the ebb outlives the status.** The colour, the draw model,
  the signed `replace` offset, the ripple and the light are all copied from the winning record: a fading
  self-composite sheen would finish as an alpha wash without its model, an offset reverting to zero mid-fade would
  snap the body back, a ripple dropped with the record would snap the body straight while it dissolves, and a
  light would go dark the instant the status left the list (`gather_status_lights` scales intensity by `level`,
  which is what puts the light on the colour's own ramp). **The shadow is the one field that does NOT ride the
  fade**: a shadow cannot be drawn 40% of the way and cross-fading one would be a second treatment nobody authored,
  so it flips with the winning record and flips back when the fade has fully ebbed. The ripple keeps no clock (it
  waves on the ambient clock the trees sway on, phase-spread by entity id) and only the veil ever carries one
  (the loader refuses it on any other model).
- **Two ways a status ends, and the fade is driven by both** (the user, 2026-09-06: "the status tints should fade
  in and fade out"). It RUNS OUT: the server told us `remaining_ms` at apply, so the ramp is ANTICIPATORY and
  `level` follows the countdown to 0 as the status ends, rather than starting to ebb when the expiry lands - the
  local countdown copy is a display hint only (the sanctioned "countdown ring" hint of `handle_status_effects`),
  and the status is still dropped on the server's word alone. Or it is REMOVED EARLY (Cancellation, Cure, death, a
  warp): no warning, nothing to anticipate, the status leaves the list, `target` snaps to 0 and the same `level`
  arithmetic eases it off at the fall rate. Early removal therefore needs no special case, it is the scheduled ramp
  with a target that arrived early. The countdown is an ABSOLUTE deadline seeded once from the packet's RECEIPT
  time, because the frame loop caps and then DISCARDS its accumulator: a subtracting countdown loses whole seconds
  across a hang and a status would fade early or outlive its fade. `statuses_revision` (bumped per message) is
  what tells "the server just said 4 s remain" from "we have counted down locally for 4 s".
- **A body's overlay is resolved once into the draw item, not at the draw**: resolving is a cache lookup per status
  per entity and the draw sees the entity, not the record holding its status set. The colour is carried as a
  colour (alpha 0 = "none", four bytes - an index into a pool would cost an int of the same width plus an
  indirection); the `replace` offset is three SIGNED ints because a colour cannot carry the -50 that pulls 1999's
  frozen red down; the draw model is carried per item because two entities can be under different models in one
  frame; and `casts_shadow` is resolved onto the item because the SHADOW pass runs long before the body draw
  (1999 drops the shadow for an invisible body, `Game.cpp:8615`). Body alpha MULTIPLIES with the corpse fade rather
  than replacing it (an invisible player who dies still fades to nothing) and is both layers' alphas multiplied;
  the veil's share is carried apart because it is the one translucency that also scales the TREATMENT.
  Worn gear is likewise resolved once (`worn_index`, an index into `m_worn_pool`, -1 for none) because three
  passes want it and the depth stamp runs BEFORE the sprites; it is an index rather than a vector because a
  draw item is sorted every frame and a container member would be copied on every swap. Illusion's stand-in is a
  FLAG on the item, not inferred, because the stand-in keeps the real entity's id and an id lookup would hand back
  the gear the disguise is meant to hide. Which light casts an item's shadow is resolved once in
  `build_draw_items` because the shadow field is drawn once PER LIGHT and re-scoring every emitter against every
  caster on each pass was the same answer computed a dozen times. A renderable that casts nothing must answer
  "no shadow" (a flat or walk-on object, an effect declaring none, a spell layer naming one of those): the answer
  is what stops it claiming a light, and so making that lamp pay a merge, two full-size clears and a multiply by an
  all-white mask every frame for a shadow that was never going to appear.
- **The draw band is a BAND, not a rule between entities, because a sort needs a strict weak ordering.** A corpse is
  WIDE and LOW, so its art bleeds a tile or more to either side and being one row nearer the camera was enough to
  draw it over a standing character's feet; no row-local tie-break reaches that because the two are not on the same
  row, so the fix has to outrank the row (user rule). "A corpse is behind every entity but keeps its row against
  objects" is intransitive (corpse < entity < object < corpse) and would be undefined behaviour in the sort, so the
  corpse plane sits under the whole sorted pass. The cost is bounded: only art reaching SOUTH of its own anchor tile
  can newly cover a corpse (upright art extends north), and ground tiles are a separate earlier pass, so the body
  still lies on the floor rather than under it. Tie order: an entity draws after a same-tile object, a rain streak
  after both, and tall objects sort by their BASE tile so a character one row below a tree overdraws it. The sorted
  list is SHARED (shadows draw from it into the light buffer while sprites draw into the world), so building it
  twice would be both wasteful and a chance for the two to disagree about what is on screen. A status aura is a
  separate renderable at tie 0 (the ground layer entities draw in front of), which is what puts the ring under the
  player. Co-located spell layers tie-break on the authored layer index: sort stability is NOT enough, since a volley
  pushes shot-major and a `one_per_tile` refresh reuses an existing slot while its siblings append.
- **The cursor pick is resolved once per simulation step (and once more per click, at the event's own point) and
  every reader shares it.** Four places used to filter (the hover pick, the cursor frame, the held-cursor resolve and
  the click routing) and had already drifted apart: the hover admitted a live creature only, and the cursor frame
  re-checked the same thing a second time, so relaxing one of them changed nothing. The split is the 1999 client's
  (`Game.cpp:1921` captures one focus record for EVERY object during the draw, players included; the command layer
  gates separately at `:31885`): IDENTIFY admits every streamed entity and asks only "the cursor is on its
  silhouette", TARGET is a second verdict (kind, relationship, no-damage zone, force-attack latch), INTERACT a
  third. **The pick holds an `id`, never a pointer into `m_remote_entities`**: the map is mutated between the pick
  and its readers (the pump streams entities out, `update()` erases finished corpse fades), so a cached pointer
  would dangle exactly when a fight is busiest; the id costs one hash lookup. The self-versus-pick comparison
  exists because the self test used to run FIRST and `pointer_on_self`'s box is generous (~one tile wide, body +
  head tall), so an entity merely overlapping it (a creature directly NORTH, head clear of ours) was swallowed into a
  pickup and could not be clicked at all.
- **Status aura placement.** The aura is a stateless draw, deliberately NOT an `effect_player` instance, for three
  structural reasons: an instance's position is fixed at spawn (it only looks like it follows a caster because a
  caster is rooted), `effect_player` has exactly two lifetimes (play-once and a fixed 5 s loop, and pacing a 17-frame
  sheet across a 60 s buff is a slideshow), and an ownerless instance outlives its entity (the leak D.4 exists to
  design out). Ten shielded players pulsing in unison is what the original did and reads as one status rather than
  ten. The sheet's placement is measured once per sheet: y is a FLOOR (only a sheet that hovers entirely above its
  tile is pushed down; three of our four already reach the ground) and x is a CENTRING (every sheet moves so its ink
  column is the entity's) - different claims, neither generalises to the other. An overhead aura needs the raw lowest
  ink as well, because a ring floors on to a line fixed by the tile while a cloud pins to a line that belongs to the
  ENTITY's silhouette, so the vertical offset lives on the draw (two entities of different heights carrying one
  status get different numbers from one sheet) and a ground aura just copies the art's cached floor into it. The
  colour-mod is resolved when the aura is pushed (only a status that SHARES a sheet and is told apart by hue has
  one, Absolute Magic Protection borrowing Magic Protection's ring), so the per-frame path does no map lookup. The
  fade alpha (the veil's alpha times a retired corpse's fade) scales every ring and spark but NOT the status light,
  because the light is the ground's, not the body's.
- **The self-composite worn draw brackets the body**: the behind-the-body piece (a cape facing the camera) must run
  BEFORE the body, so the body's own opaque blit wipes the sheen off the part of the piece it covers and only the
  visible sliver keeps it; a hidden piece never ghosts through the one over it. `alpha` fades the gear with the
  body so a fading corpse keeps what it was wearing.

## dev instruments

- **A load read-out must not cost what it weighs**: the light overlay prints what the frame is carrying (emitters
  iterated by the light passes, and `lit` = how many declared one, the expensive kind) so an A/B on the lighting
  toggles can be trusted (effects expire and get recast, so "fps went down when I turned the layer off" is
  indistinguishable from "more on screen the second time"). `lit` is RECORDED WHERE THE WORK HAPPENS; the first
  cut asked each effect whether it emits (a string-keyed lookup per effect), so switching the overlay on to
  measure a screen full of effects added hundreds of map lookups a frame. `emitters` is read live from the
  controller (not cleared until the next `begin_frame`, one member read, cannot go stale).
- **The celestial read-out prints BOTH the field and the legacy colour from one instant**, the acceptance
  instrument for the lighting inversion: a read-out of the new model alone cannot move when the legacy toggle is
  flipped, and comparing two captures cannot stand in (the server clock, flame flicker and cloud drift all move
  between frames by more than the error under test). EXPECT delta 0 at noon and midnight for every weather state
  (provably identical) and at most 1 through dawn and dusk (the new path rounds twice, the old once); a delta of 2 or
  more is a mapping bug. A separate line samples the light field at the player's feet (every emitter reaching them),
  which answers whether a character in a lamp pool looking brighter than the night allows is the lamp or a bug.
  The phase name reads the LIGHT MODEL, not the relayed server clock, because indoor maps pin at noon and
  always-night maps at midnight while that clock keeps turning.

- **The probe and the journal report what a screenshot cannot say.** Each of these fields exists because a picture
  cannot answer the question:
  - **The outgoing half of a swing.** The server's `attack_event` echo carries the outcome, never the mode the
    request asked for, so "did Ctrl reach the packet" was unassertable from the journal; the swing row carries the
    byte the swing put on the wire, its cast counterpart is `spell_release_sent`'s `safe_attack`, and the pair
    makes the melee/cast divergence provable. The latch (sticky) and the held key (not) are broken out beside it,
    so "why was it unsafe" is one row.
  - **HB-0378 (2026-10-06) replaced the two values below** with `safe_mode` (the latch) and `force_held` (Ctrl),
    reported raw on the journal row and the probe, because the wire now carries both bits (`attack_modes`) and
    `game::may_strike` folds them on both sides. History of the old pair:
  - **Two safe-attack values in one reply** (Ctrl is physical allied combat only, user 2026-09-07): `safe_attack` is
    the MELEE value (the Ctrl+A toggle minus a held Ctrl) so it agrees with `attackable` in the same reply -
    reporting the bare toggle there once made the probe say "on" while a held Ctrl was arming real same-faction PvP
    swings - and `safe_attack_spell` is the latch alone, the byte a cast puts on the wire. Polarity is
    `plans/partial/spells.md` 4.58: TRUE means allies and the caster are protected; this replaced the `force_attack` /
    `force_attack_toggle` pair, which meant the opposite.
  - **The cast row names everything** (spell, wind-up left, wind-up length, the clicked point) so "why did my cast
    not fire" is one row. `spell` is normally SET because the two-step cast's arm outlives the aim click
    (`aim_sent`: the aim is on the wire and unanswered); empty only for `charging`, the desync case (rooted with the
    arm already thrown away). `remaining_ms` no longer gates anything, the aim click is accepted during the wind-up
    by design. BOTH tiles are reported, always: a cast aimed at a body sends the BODY's tile while the cursor's
    ground tile is one to two rows north of it, and bare ground sends target 0 with the two equal - the fault this
    catches is invisible from either alone, so `cursor_tile_x/y` is not redundant (it is the aim the click WOULD
    have sent before the entity was consulted).
  - **Illusion's three states** are unanswerable from pixels: a nameplate colour would have to be read out of
    pixels, the movement mirror has NO pixels (it changes only which tile a click resolves to, invisible until the
    player has walked), and a successful `masks_identity` disguise is a screenshot of an ordinary crowd
    (every other player drawn in the viewer's own body and gear), indistinguishable from "the spell did nothing"
    without knowing what the viewer carries. All are the LOCAL player's own state, where the statuses live. The
    mirrored ground-click tile is reported so a harness asserts the mirror by reading one field. The nameplate text
    comes through the SAME `viewed_identity_of` the plate draws from (so it cannot drift), with `true_faction`
    beside it so the LIE is the assertion; `name` stays the TRUE display name. Faction values are the shared enum
    (0 traveler, 1 neutral, 2 enemy, 3 aresden, 4 elvine).
  - **The pick is reported with both verdicts** (identify admits a player and a corpse, target does not), because a
    harness that only saw `attackable` could not tell "nothing there" from "a player I may not swing at". A harness
    once concluded "attackable: true, twenty clicks, zero swings" - the entity was behind our own sprite and the
    click became a self-pickup - so `self_hides_pick` reports the missing half. `entity_id` is the id of whatever
    was picked; `creature_id` is the older key kept for existing harnesses and appears only for a real creature (a
    player reported as `creature_id` reads as a mis-pick to anyone who has not memorised that the key predates
    players being pickable).
  - **Every live ground-field cell, not just the one under the point**: a field's correctness is a statement about
    which frame of which stage is showing ("joined mid-loop instead of replaying the ignition"), which a picture of
    a fire cannot answer, and the tests that matter are about the SET (walk out of view and back: same cells, no
    replayed intro; overlap two fields: one flame or two; watch a wall die raggedly).
  - **The character name and the object id are reported separately**: `m_character` is what we asked to enter AS
    (the name the world server keyed the session on), `m_player.id()` is what it answered with and stays 0 until
    `apply_spawn`, so a pre-spawn client still names its character rather than looking like a menu.
- **The journal's streamed-entity records exist for two-client tests.** `net_packet` carries a message NAME and a
  byte count and nothing else, so an `attack_event` could be timed and counted but never inspected; "B's client saw
  A land 7 damage" was unassertable, and the only content-bearing evidence (`damage_number`) names neither attacker
  nor target and does not fire on a MISS.
- **The testing kill is deliberately the whole implementation**: it queues `net::debug_kill_request` and touches
  nothing local (not `m_player_dead`, not the dying action, not the revive dialog), because the server answers with
  the ordinary `attack_event` (attacker 0, killed) and `entity_hp` (hp 0) a creature's lethal blow sends, which
  already call `mark_local_player_dead`. Anticipating it would test the half that already works, hide whether the
  server's gate was ever reached, and put the client into a dead state the server might not share.
- **The status body-visual preview writes ONE pointer** and everything after it (fade, blend, translucency, draw) is
  the shipping path - a preview that used a second draw would prove nothing about the one players see. It replaces
  the local body's resolution for the ONE layer the previewed record resolves on, the other keeps reading the
  server's list, so a previewed Invisibility can be looked at over a real Berserk (the pairing 4.76 is about).
- **Widget discovery reports in the order `handle_event` resolves a click**, so the report reads as "what a click
  would reach": the HUD action bar BEFORE the windows (the bar renders between the manager's two passes), except
  that a modal draws over the bar AND swallows everything, so with one up the windows go first and every HUD entry
  reports disabled. The HUD rects go out through `hud_scale_rect` (authored in a 638 x 80 space; the authored rects
  would be right only at scale 1.0). The status icon row maps through the same transform and reports as SLOTS, not
  buttons (nothing clicks them), with `live` still gating them. The NPC conversation bar is reported AFTER the HUD
  because a bar button overlapped by the HUD loses the click; its rects are already logical screen space.

- **Journal rows for input the server may refuse are split request / result.** A stance the player ASKED for is its own
  event, separate from `stance_changed`: a request the server refuses (dead, staggered, mid-swing, flood floor)
  produces the first and no second, which is the only way a test tells "the input never fired" from "the server said
  no" (only the un-networked fallback records `stance_changed` itself; the authoritative change is reported when
  `entity_status_changed` arrives for us). A sent facing is the sending half of a turn, paired with the observer's
  facing row so "A turned, B saw it" is assertable end to end. A world click dropped during a wind-up is a
  `client.warnings` event, not a state one (nothing happened, and the point is that a caller or a person sees WHY
  instead of concluding the cast path is broken); it is LEFT-BUTTON ONLY, reasons `cast_ignored_aim_sent` /
  `cast_ignored_charging`, since the right button now cancels (4.35 point 4) and `cancel_too_early` is gone.
  `player_stat_changed` is produced by comparing the mirrored vitals against the live ones once per network pump (the
  state channel carries DELTAS and this catches every message that can move a stat from one place); the last
  reported values start at the struct defaults so world entry reads as 0 -> the real value and an agent draining
  from the beginning learns them without a snapshot command.
- **The Ctrl safe-attack split was verified through the bridge**: an earlier reason for the latch (a held modifier
  is unreachable from the test bridge because `screen_context::shift/ctrl/alt_down` are overwritten every frame
  from `SDL_GetModState` in `window.cpp`) no longer holds - `hb_modifiers` latches a modifier ORed over the hardware
  state. The chase argument (a four-tile chase with Ctrl held is not a real input) is the one that stands.

## the world clock's local advance (continued from the clock section above)

- **The clock RUNS locally every frame at the day's own speed; the server's `world_clock` pushes correct it, they do
  not animate it.** Indoor maps pin to plain noon and always-night maps to the moonlit dark, exempt from the clock
  entirely, though it keeps turning underneath so stepping back outside lands on the right hour.
- **`t` is walked PHASE BY PHASE because the rate changes at each boundary**: the day crosses `day_phase_span` over
  `day_seconds` of real time and the night crosses `night_phase_span` over `night_seconds`, configured
  independently. One averaged rate would run the sky fast through one phase and slow through the other and arrive
  at each boundary at the wrong moment (the sun still climbing after sunset). **The night segment is
  discontinuous in `t`** (0.75 -> 1.0 -> 0.25), so it is walked in the UNWRAPPED coordinate as 0.75 -> 1.25 and
  folded back, exactly as the server walks it; treating night as two stretches ending at 1.0 and at 0.25 is the
  classic midnight fault (a stall at the wrap, or a jump straight to dawn). Each boundary belongs to the phase it
  OPENS (`is_day_phase` is half-open the same way), so the distance to a boundary is never zero and the walk always
  makes progress. With no pace for the phase (no push yet, or a phase with no configured length, `day_percent` 0)
  the clock HOLDS rather than inventing a rate - a phase with no duration is the server's to cross.
- **The owed correction is handed over LINEARLY across its window**: the one shape that can neither overshoot nor
  leave a tail (the delta remaining and the time remaining reach zero together at any frame rate). **A phase
  disagreement always snaps, however small the delta**: a local advance counting out a different phase than the
  server's would be pacing against the wrong duration, so the error GROWS each frame instead of shrinking, and
  easing toward the right time at the wrong speed is a lie that outlives the correction. Snapping costs nothing
  where it fires harmlessly (two times either side of a boundary are a hair apart).
- The weather levels for a destination are usually already cached the moment `m_map_name` catches up:
  `map_weather` rides the same flush as `world_warp` / `world_enter_response` (`perform_warp`), so no wait for a
  second push. The frame's cursor pick is resolved ONCE, first in `update()`, and read by everything downstream
  (hover nameplate, cursor frame, held-action resolve): it is an O(visible entities) per-pixel test that used to
  run up to three times a frame, and a crowd is exactly the situation PvP creates. The status key audit is gated on
  the content cache having been rebuilt since the last one (one integer compare in the steady state) and lives next
  to the code that consumes the keys, not at world entry: the handshake answer and the enter response arrive in the
  same burst in the server's order, so anything keyed to entry would race the delivery it depends on. Status overlay
  fades advance in `update()`, not in `build_draw_items`: a fade is state and the draw list is not, it must keep
  running for an entity whose tint is already gone so the ebb finishes, and it must run once per frame however many
  passes read the list (an entity with no status costs one float compare, then resets to "never had one"). The
  agent preview REPLACES the local body's resolution for the ONE layer the previewed record resolves on (the other
  keeps reading the server's list), so a previewed Invisibility can be looked at over a real Berserk - the pairing
  4.76 is about - and it leaves the way a real status does because the fade's held colour carries the ebb.

**The four numbers the packet means** (filed 2026-09-30, from `shared/game/day_cycle.h`): the day-night clock's
parameterization is shared by the server that paces it and the client that renders it, because these four numbers
define what the `world_clock` packet MEANS. They were once declared twice (the sky service's and the light source's
own day start / end / span), agreeing only by authorship. Now that the client advances the clock LOCALLY between
pushes, pacing each phase against these boundaries, a boundary moved on one side only would make the client DRIFT
against the server instead of merely looking different.

## death, revive and combat sound (client, filed 2026-09-29)

- **Dying breaks off a wind-up inline, not through `end_local_wind_up()`**, which settles the caster to a STAND pose
  and would overwrite the dying animation started three lines above. A revived body stands back up through
  `start_rest()` (the combat stance decides the pose) once the dying one-shot - which holds its last frame, and
  `player::can_start` refuses to leave it until finished - has completed, long before any resurrection can be
  answered. A player who leaves to character select while dead auto-revives at their next login (no death state is
  persisted server-side). **A finished one-shot swing or flinch returns to standing**, and this used to be gated on
  `is_creature`: `entity_action::hit` does not loop, so a remote PLAYER struck once held the flinch pose (and a
  swing its last frame) until they next walked somewhere and stopped - in a standing melee both fighters saw the
  other locked mid-flinch for the whole fight. Dying is excluded while the entity is actually dead. A stance toggle
  ASKS and renders whatever `entity_status_changed` returns (never adopts on the strength of its own request); a
  refusal (dead, staggered, mid-swing against the FULL swing time, a short flood floor) is silent, so a refused
  toggle leaves the pose where it was and cannot read as a stuck input because no local latch was flipped.
- **Melee sound, per the 1999 order**: the weapon impact first, then the victim's own voice (`MapData.cpp`, the
  `DEF_OBJECTDAMAGE` branch computes `iSoundIndex` for players AND the `default:` creature case, then a nested
  switch layers the creature's grunt on top); treating them as either/or left a struck monster grunting with no
  impact. The impact reads the ATTACKER's weapon, never the victim's gear (1999's server put the attacker's weapon
  on a blow's damage motion as `sV2`, `iCalculateAttackEffect`: a player's weapon appearance, or 1 for a creature);
  only a SPELL's damage motion carried `sV2 = 0` (`Effect_Damage_Spot`), which resolves the hand thud, and a spell
  hit sounds from its recoil, not from here. Not yet matched: a creature's blow resolves to `weapon_class::none`
  (the hand thud) where 1999's 1 resolved the blade impact. A remote's worn entry carries no `item_sub_type` (not on
  the wire) and our sub-type enum has no weapon values yet, so the model pak name is the interim weapon identity.
  **Peace stance has no swing to hear**: the peace attack is a restrained bow, so a wielded weapon stays silent,
  gated on the STANCE the event carries and not on `hit` (a combat swing inside a no-damage zone also reports hit 0
  and is a real swing that should be heard). A recoil's frame counters are the target's own hit-action frames (its
  kind's nominal count spread over the duration; a creature re-keys frames to its art but keeps the duration), and
  a kill since the recoil began plays the dying voice instead (1999's dying motion replaced the damage motion before
  frame 4). **Footfalls fire on `animation_STEP`, not `animation_frame`**: the frame is the direction-major sheet
  index (`direction * frames_per_direction + step`), so facing anything but north it never equals a small step
  number and the footfall silently never fires.
- **Footfalls are never muted by a status, and that is deliberate** (user, `plans/partial/spells.md` 4.50 item 20, *"Footstep
  particles and sounds are not muted or hidden"*): it is the counterplay to Invisibility - an invisible player is
  heard, so invisibility is an advantage rather than an erasure. The footfall function consults no status set at
  all, and so does the run-dust puff; a change that silences a footfall for an invisible entity is reverting a
  design decision, not tightening a leak.
- **Two anchors, and which outcome owns each (user, 2026-09-06)**: above the head is the DAMAGE position, and the
  entity's render centre is the POOL position - where the green "+N" the `entity_hp` handler floats for the local
  player's own HP gains has always read. A heal is a pool change, so it takes the pool anchor whoever it lands on
  (a heal on an ally now reads at exactly the height a heal on yourself does); anything with a figure that is not a
  heal, and a word like "Resisted" that reports no pool movement, keeps the head. The branch is written for the
  readout's KIND, not the target (only a heal on someone else reaches it today). A spell impact takes the spell
  readout by the `from_spell` flag, never the element, and that also settles heals: Great Heal (then authored
  element none) used to fall through to the melee readout. A label or a splash opens the spell readout on its own,
  since the melee one knows neither a word nor a side column. Flinch: never a DEAD target (a corpse whose death
  animation finished must not twitch when the delayed number lands); a spell that did no DAMAGE clears `flinch` at
  the producer.

## input ordering and small fixes (client, filed 2026-09-29)

- **Hit-test order follows draw order, and the HUD action bar is the case that had them disagreeing.** The bar
  renders BETWEEN the dialog manager's two passes (`render_under_hud`, the bar, `render_over_hud`), so it sits above
  every normal-tier window and below the modal tier - but its press used to be offered AFTER the whole dialog
  stack, so a window merely dragged over the bar swallowed clicks on buttons the player could plainly see drawn on
  top of it (measured 2026-09-06: with the spell book moved down over the bar, a left click on the Settings button
  opened nothing). Three claims still outrank the bar, all "something already owns the mouse": a modal, a window
  mid-drag or with a popup open (`dialog::is_capturing`), and a live item drag. Only the PRESS is taken; move,
  release and wheel still go to the stack first, so a drag released over the bar completes in the broker. The
  bar's top is the windows' drag FLOOR (set every frame, since the bar's height follows the live scale setting): the
  bar is offered a press before them, so a window whose grip came to rest under it could never be dragged back out.
- **Chat comes before every world hotkey**: an open input line owns the keyboard, so typing "map" cannot toggle the
  big map, and Escape puts the line away. **Escape cancels and does nothing else** (user, 4.50 item 6): it used to
  warp the player to a random town spawn as a debug stand-in for a Recall the game did not have; Recall is a real
  spell now, so the key gives the convenience up. The three things it cancels (a modal or window, the chat line,
  an NPC conversation) all consume it above and return; a press with none open falls through to the world hotkeys,
  where it matches nothing. The two failure phases of the "entering" popup differ only in where Escape sends the
  player: a failed entry returns to character select (still logged in, so the player can retry at once), a
  mid-session drop goes all the way to the login screen (`leave_to_menu`) because the account session itself is
  suspect after a link that died out from under it.
- **Ctrl+A latches safe attack mode**, the original's chord and its on/off event line (`Game.cpp:25003-25011`); it is
  a MODE, not a held key (a chase across four tiles with Ctrl held is not a real input, and the two "Ctrl released
  mid-approach" target drops in `update()` were the scar). **It persists AT THE TOGGLE, not at exit**: the client
  does not rewrite `client.json` on shutdown, only when a setting is applied, so saving at the toggle is the
  difference between a choice that survives the next login and one that survives only a clean one - the bug the
  user reported 2026-09-08 (the latch was never written anywhere, so every login handed back the default and read
  as the setting not being kept). The toggle's two announcements are `world.LOCAL_notice.*`; the REFUSAL the mode
  produces is the server's and stays `world.notice.safe_mode_forbids`. A cast in flight owns the RIGHT button and
  it is ONE case now: the old split (an aim not yet given thrown away locally, an aim already on the wire refused as
  "too early") was wrong both ways - the local throw-away told the server nothing (so it kept a rooted caster armed
  and dropped the next spell as a duplicate arm), and the refusal made the most common fast-play moment the one
  moment a mis-click could not be taken back (4.35 point 4: "until it is CAST" means until `spell_cast_resolved`,
  not until the aim is sent); it is also the escape from a released cast that never resolves. A click swallowed
  while winding up with nothing armed (the arm disarmed under a live wind-up) is still recorded, so "my click did
  nothing" is one drain from its answer.
- **Click ordering: what you clicked is what you see.** The pick runs FIRST and the self-pickup wins only where our
  own sprite is what is drawn at that pixel; the order used to be reversed and `pointer_on_self`'s box is generous
  by design, so an entity that merely overlapped it (a creature directly north, its head clear of ours) was
  swallowed into `begin_pickup` and could not be attacked at all while the cursor over the same pixel still said
  attackable. The pick uses the EVENT's own point, not the cached one. The right button had the identical early
  return. A non-attackable entity (a neutral without force-attack, a keeper, a corpse) is not a target: the click
  falls through to a talk, the self-pickup, or a walk toward it, so a corpse or stack under our own feet still
  loots.
- **The HUD's own consumption**: a press anywhere on the bottom bar is consumed so it never falls through to a world
  move/attack/face - or, since the ordering fix, to a window underneath it. Shop and spell-shop windows closed by the
  user (X / Escape / right click / the book button) leave the keeper, since the window replaced the conversation
  bar; every server-driven end clears the guid first, so the local-close check only ever fires for a local close.
- **Indoor rain is heard**: outdoor weather audio uses the visual (shelter-zeroed) weather, and indoor / underground
  uses the RAW server value (the building's reference weather the server sends) so indoor rain hears the outside
  without showing rain particles indoors. Flat defence from active statuses is summed the way the server sums it
  (the status catalog is a DISPLAY copy of a column only the server applies), so the sheet includes a live Defense
  Shield instead of under-reporting for the whole minute it is up; an unresolvable status contributes nothing.

## streamed messages: ordering rules the handlers depend on (client, filed 2026-09-29)

- **Movement reconciliation is dropped during a whole warp (fade-out AND fade-in)**: `begin_warp` already cleared
  the predicted path and in-flight step count and `apply_warp` snaps to the authoritative destination at full
  black, so a `move_reject` / `move_confirm` arriving mid-fade refers to a pre-warp step that no longer exists.
  Letting a `move_reject` through would call `reconcile_reject` and SNAP the visible player to that stale tile ON THE
  OLD MAP before the screen is black - the "position moved before the fade midpoint" glitch. Every visible position
  change waits for the midpoint, so these are discarded, not applied or replayed. The buffered AOI is replayed by
  PREPENDING it ahead of the pump's fresh messages so it flows through the same handlers in chronological order. A
  turn (`entity_facing_changed`) is deliberately NOT a streamed-AOI message: applied live it is harmless (the old
  map's entities are dropped at the swap anyway), and keeping it out of the replay buffer means a facing echo can
  never land AFTER `apply_warp` and overwrite the authoritative facing the warp just seated. A turn is
  `set_direction` and nothing else - deliberately not `entity_moved` with an unchanged tile - so no walk animation
  starts and the render slide of an entity still gliding into its tile keeps running. Our OWN turn echo is adopted
  only while we are not driving the facing ourselves: a held right button re-asserts a facing up to ten times a
  second and every echo arrives a round trip late, so applying them mid-sweep would fight the local prediction and
  read as a stutter; on release the echoes in flight apply in order and the last (the server's truth) wins.
- **The spell book arrives in the ENTRY BURST**: the server queues one `spell_learned` per known spell in the SAME
  flush as `world_enter_response`, so it is handled in any phase, ahead of the connecting branch - which consumes and
  discards everything that is not the enter response, so a handler that scanned for the enter response first would
  throw the whole book away and the character would look as though it had learned nothing. It is ADDITIVE and never
  revokes (4.17: no "book cleared" signal, learning is permanent; learned is not castable, which is derived). The
  ANSWER to a learn we asked for is spoken (learned, or the refusal's reason) and nothing else is: the entry burst
  and any other grant arrive with no request pending and stay silent; it is matched on the pending id, not on an
  open study, because an out-of-range learn is answered `npc_interact_end` FIRST. A studying book's auto-advance
  fires on that trigger only, never on the `stats_updated` / `inventory_update` refreshes that set the same dirty
  flag, and a stat refresh re-binds the book's tooltips only on a REAL change (a rebuild drops the book's hover; a
  level-up that moved only the point pool has nothing new to quote).
- **A visible entity's MUTABLE identity or stance has an update channel** (`entity_status_changed`): `entity_appeared`
  carried these fields ONCE, at first sighting, with no update channel at all, so a player who went criminal
  mid-fight kept the nameplate colour they appeared with on every observer already watching, a drawn weapon looked
  unchanged, and a REVIVE was broadcast nowhere - a revived player stayed a corpse on every other screen for the
  rest of the session. The whole mutable set arrives each time, so applying it is an assignment, not a merge, and
  cannot desync. Engagement and criminal are player-only (flattening a creature as a player is the identity bug the
  pass exists to remove). The peace/combat POSE is not the engagement flag (two different things called "stance");
  `set_combat_stance` is mid-slide safe. **Our own live/dead state is authoritative in BOTH directions**: death
  already was, but revival was inferred from the warp home on the reasoning that the only way back up was the
  Revive button; Resurrection stands the target up WHERE THEY FELL with no warp, so the revived player kept the "You
  have died" window over an hp bar showing them alive with nothing left to clear it (the message needed no change:
  `revive_player_in_place` already broadcasts it to the subject). **Not during a warp**: `revive_player` clears
  `dead`, warps, and only then broadcasts, so the status lands mid-fade, and standing the body up there would pop it
  upright before black (the glitch `begin_warp` avoids; `apply_warp` clears the flag at the midpoint anyway).
- **A remote's vitals are RECORDED on the entity and nothing more**: the server broadcasts them, but 1999 drew no bar
  over another character's head and damage numbers were the whole feedback, so this is state for the journal, never
  new chrome. The local player's HP gain floats a green "+N" at the POOL anchor and is the local player's ONLY heal
  readout (regen and potions send no `spell_hit`); the lateral x jitter it once carried is gone, since overlapping
  readouts spill UPWARD as a column and a sideways scatter fought that by moving the number off its character; a
  respawn (0 -> full) is guarded out with `prev > 0`. The day-night push is a periodic CORRECTION, not the
  animation: the cadence is a fixed few seconds however long the configured day is, so assigning `t` there stepped
  the whole sky and left it still in between. A map's sky levels can arrive for a map we have not switched TO yet
  (it rides the same flush as the warp, and `m_map_name` catches up only at the fade's midpoint), so every push is
  cached per map name regardless of match, the destination's entry is pulled at `apply_warp` / `apply_spawn`, and
  it is applied immediately too when it already matches (a live server weather change).
- **Illusion Movement's held drag is MIRRORED FIRST, then compared**: `m_move_goal` holds the tile the player is
  actually WALKING to, which is already the mirrored one; comparing the raw cursor against it would differ on every
  tick under the status and re-path continuously.
