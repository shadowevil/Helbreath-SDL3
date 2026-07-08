# Movement analysis: 1999 original -> faithful + smooth remake

A design analysis to review **before** writing movement code. Built from a cross-reference of the
original source (`reference/original/Client/Game.cpp`, `MapData.cpp`, `reference/original/HGServer/*`) against our docs and
current remake. All line cites are into `reference/original/` unless noted. Corrections from an adversarial
completeness pass are folded in (marked where they overturned a first-pass claim).

## 0. The de-facto speed (settle this first)

- Raw move frame time = `38 / 1.1 = 34.5 -> short 34 ms`; run = `21 / 1.1 = 19 ms` (`MapData.cpp:24-43`,
  computed as `X / 1.1` then truncated to `short` - re-derive each value from the division, not the
  rounded number).
- For **human body types 1-6** the integer frame only advances every *other* tick (`m_bSpriteOmit`
  half-rate gate, `MapData.cpp:1830`), so a tile takes **16** intervals, not 8:
  **walk ~= 0.544 s/tile, run ~= 0.304 s/tile**. Monsters advance every tick (no doubling).
- Our remake already encodes this correctly: `entity_action.h` walk `{68,8}` / run `{38,8}` periods are
  pre-doubled -> 0.544 / 0.304 s. (bugs-and-quirks C19 flags the half-rate gate "preserve exactly".)

## 1. Original model, end to end

**Local player = optimistic, tile-locked prediction.** Mouse only (arrows are menu-only). Click ->
`CommandProcessor` -> `cGetNextMoveDir` greedy single 8-dir step toward the clicked tile (no path,
clockwise/ccw bias from `GetPlayerTurn`) -> `bSendCommand(MSGID_COMMAND_MOTION, MOVE|RUN, dir)` sending
**current tile + dir + client time** (21 bytes, `Game.cpp:1848`, `NetMessages.h:34`) -> **logical
position teleports a full tile immediately**; the slide is a render-only effect (`Game.cpp:32379`). The
client does NOT wait for the server.
- Run needs Shift / Ctrl+R toggle + SP>0 + human body; downgrades to walk at SP<1.
- Before each step the client self-cancels if it reached the destination, the adjacent tile is owned,
  or a tile within 2 is `m_bIsMoveAllowed==false` (client-side wall-stop, `Game.cpp:32357-32364`).
- Turn-in-place sends `MSGID_COMMAND_MOTION, DEF_OBJECTSTOP, dir` (a real wire message, `32256`).
- `m_bParalyze` short-circuits all movement (`32354`).

**Server = fully tile-authoritative.** `iClientMotion_Move_Handler` (`HGServer/Game.cpp:1237`) rejects
bad dir, and **requires the client's claimed tile == the server's stored tile** (else REJECT). Collision
= `bGetMoveable(destTile)` only (`Map.cpp:272`): blocked by the 20-tile border, an owned tile
(`m_sOwner!=0`), or `m_bIsMoveAllowed/m_bIsTempMoveAllowed==false`. **Diagonals do NOT check corner
tiles** (corner-cutting allowed). Per-tile ownership (`SetOwner`/`ClearOwner`) IS the collision system,
shared by players + NPCs. Accept -> CONFIRM only to mover (+ viewport edge strip, SP/HP). Anti-cheat =
`bCheckClientMoveFrequency`: successive client timestamps `<200 ms` apart -> disconnect (single 200 ms
floor in this build; the legacy 590/290 ms split is commented out).

**Broadcast:** `MSGID_EVENT_MOTION` to clients ~+-13x/+-11y tiles (excl. owner). Short packet ~9 bytes:
type+objectID+dir+sV1+sV2+newX+newY - **new facing + new tile only, no velocity/sub-tile** (`Game.cpp:3099`).
Object IDs namespaced: players +30000, NPCs +40000.

**Remote chars/NPCs live on the map tile** (`CTile.m_cOwnerAction/Frame/Dir`, `Tile.h:40`), not a
separate list. `MotionEventHandler` -> `bSetOwner` relocates instantly to the dest tile at frame 0; the
slide is drawn open-loop by the frame counter. If the next move arrives early, it just relocates again
(hard reset, no easing).

**NPC movement (server):** 300 ms global `NpcProcess` tick, each NPC self-gates by its own
`m_dwActionTime`; Bresenham one step toward target then rotate cw/ccw past blocked tiles, same
`bGetMoveable`, same ownership + broadcast.

**Forced/other movement actions (don't forget these):**
- `DEF_OBJECTDAMAGEMOVE` (knockback): server-forced step via an 8-dir knockback table; own frame entry
  (`maxFrame=3, frameTime=24`) and renderer. A first-class movement action (`Game.cpp:32294`).
- `DEF_OBJECTATTACKMOVE` (attack while moving): distinct action (`maxFrame=12, frameTime=38`).
- Teleport/warp: instantaneous, non-adjacent position change (`m_bIsTeleportRequested` gates commands).

## 2. How the original interpolates (and where it stutters)

- **Sub-tile offset is frame-indexed, not time-based:** `dy = (frame<<2) + spriteOmit - 30` etc.
  (`DrawObject_OnMove` `Game.cpp:11544`, `_OnRun` `15613`) = **4 px per anim frame** + a 1 px omit nudge.
  8 frames x 4 px = 32 px = one tile. Quantized and slightly uneven (4px,1px,4px...).
- **Camera:** player pinned to screen center, world scrolls. Target = `(playerTile-13/-9)*32` from the
  **destination** tile (snaps +-32 px on tile change); `CalcViewPoint` (`Game.cpp:960`) eases toward it
  with integer +-1/+-2 px velocity. **Only advances on ticks where the anim frame advanced.**
- **Frame engine** `iObjectFrameCounter` (`MapData.cpp:1621,1802`): accumulator (`m_dwOwnerTime += frameTime`),
  per-action frame tables. Step end (`frame>max`) -> reset to STOP frame 0; for the local player returns
  2 -> re-arms `m_bCommandAvailable`.
- **Stutter sources:** event-driven redraw only when something animates (~29 fps, irregular); 4 px
  quantization; camera steps on anim ticks only with integer velocity; player half-rate (4px/1px);
  logical pos teleports while visuals lag; hard snaps on REJECT/map-strip.

**Takeaway:** keep the original's *logic* (instant tile-snap of authoritative pos, 8-frame anim,
0.544/0.304 cadence, anim-gated stepping, prediction window) but **replace the presentation** with
continuous, time-based, every-display-frame interpolation.

## 3. Our remake: what we have vs the gap

Have (faithful): correct animation model + pre-doubled cadence (`entity_action.h`, `entity.cpp`); a
fixed-timestep 60 Hz loop that already computes `interpolation_alpha` (`application.cpp:202-219`);
stateless entity draw taking `(x,y)` (`entity_renderer.cpp`).

Gaps:
| Capability | Target | Today | Gap |
|---|---|---|---|
| Position | tile + scrolling viewpoint | integer `m_tile_x/y`, `set_tile` teleports | no sub-tile from->to/progress on entity |
| Interp alpha | render lerps between sim states | computed then **discarded** at `helbreath_game.cpp` | not threaded game->screen->renderer |
| Camera | eased scroll | hard center lock; `draw_map` origin snaps per integer tile (32 px jump) | no smooth scroll |
| Input/command | mouse->predict->COMMAND_MOTION->confirm | `update()` only idles + pumps handshake | whole input/command/predict/reconcile path unbuilt |

## 4. Recommended design (faithful feel, no stutter)

1. **Authority:** server-authoritative integer tiles + client optimistic prediction (mirror original).
2. **Entity move-state (shared):** add `from_tile`, `to_tile`; logical tile = `to_tile` *immediately*
   (collision/targeting see destination, like the original); render pos = `lerp(from,to, progress)` where
   `progress = clamp(m_action_elapsed / action_duration, 0, 1)`. Reuses the clock that drives animation,
   so position + animation are auto-locked.
3. **Continuous slide (Option B):** renderer derives position from `m_action_elapsed + alpha*sim_step`
   -> progress -> lerp. The 32 px slide becomes a continuous lerp over 0.544/0.304 s, sampled every
   display frame. **Clamp progress at 1.0 AND queue the next step / look-ahead** so there is no 1-frame
   stall at each tile boundary.
4. **Animation frame stays quantized** to the authentic period (legs cycle at the 1999 look) while
   position interpolates continuously - separate the two things the original conflated.
5. **Camera:** center directly on the player's interpolated position (anchor 320,248). The continuous
   slide already provides smoothness, so a second `CalcViewPoint` easing layer is optional. **Note:** the
   original *snaps* the camera on REJECT (`Game.cpp:31033`); a light ease on REJECT correction would be a
   deliberate **deviation** (nicer, not faithful) - label it as such if we do it.
6. **Snap, don't lerp, when delta > 1 tile** (teleport/warp and REJECT snap-back) - essential or a
   teleport visibly slides across the map.
7. **Remote entities:** each `EVENT_MOTION` starts a fresh from->to step (same durations); lerp
   continuously (an improvement over the original's per-tile snap). If a new step arrives mid-slide,
   restart from the current interpolated pos toward the new tile.
8. **Command gate in shared sim:** `m_bCommandAvailable` (one action/cycle) + in-flight cap (`count<6`,
   re-issue at 5), 200 ms floor (server clock), run drains 1 SP/tile (downgrade at SP<1), `m_bParalyze`
   disables. Response opcodes: MOTION/ATTACK-CONFIRM (count--), MOVE-CONFIRM (SP/HP + map strip + count--),
   REJECT variants (count=0, snap, force STOP, camera snap, MOVE-REJECT also resyncs appearance).

## 5. Open questions / decisions

> **DECIDED 2026-06-14** (recorded in `design/decisions.md`): optimistic prediction with the original's
> <=6 in-flight window; client-side A\* (octile) with path-to-nearest-reachable + route-around-objects;
> **water = blocked** (deviation); faithful corner-cutting; re-path proactively + on reject + ~1s on
> mouse-hold; debug path colors (path=light green, sliding-into=dark green, requested=light red,
> confirmed=yellow); multi-entity tile-claim race layer scaffolded + deferred. The list below is the
> original framing for reference.

- **Q1 step durations:** confirm 0.544 s walk / 0.304 s run (already encoded); want a tunable speed
  scalar for feel testing, or hard-lock to 1999?
- **Q2 prediction vs wait:** mirror optimistic prediction up front (needs REJECT reconcile), or
  animate-on-confirm first and add prediction later?
- **Q3 input:** faithful mouse click-to-move (greedy single-step), or also add WASD/arrow walking (not
  in the original)?
- **Q4 camera:** direct-center (simplest) vs add a `CalcViewPoint`-style ease; ease-on-REJECT is a
  deviation.
- **Q5 scope of first milestone:** smooth walk/run interpolation + camera with a *scripted* move (no
  networking) first, then input, then prediction/server, then NPCs? (Phases below.)
- **Q6 forced actions:** include knockback (`DAMAGEMOVE`) + attack-move in the move-state model now, or
  defer (they reuse the same slide path)?
- **Q7 diagonals:** reproduce corner-cutting (no corner-tile check) faithfully, or tighten?
- **Q8 sim rate:** keep 60 Hz client sim (independent of the server's 300 ms NPC tick)?

## 6. Phased implementation plan

- **Phase 0 - plumbing:** thread `interpolation_alpha` game->screen_manager->screen->in_game_screen->
  entity_renderer (currently discarded). No behavior change.
- **Phase 1 - entity move-state (shared):** add from/to tiles + `move_progress()` + `start_move(dir,
  action)`; drive via a `DEF_CLAUDE_TESTING` scripted step to verify.
- **Phase 2 - continuous render interp:** draw the entity at the interpolated position; verify a
  scripted walk slides smoothly over one tile at 0.544 s, no stutter (clamp + look-ahead).
- **Phase 3 - smooth camera:** fractional eased world origin centered on interpolated player; world
  scrolls continuously (no 32 px jumps).
- **Phase 4 - input -> prediction:** click-to-move greedy step, walk/run, optimistic start, send
  COMMAND_MOTION, shared command gate.
- **Phase 5 - server validation + reconcile:** claimed-tile check, destination-only collision, per-tile
  ownership, CONFIRM/REJECT; then remote-entity interpolation from EVENT_MOTION.
- **Phase 6 - NPC movement + polish:** server NPC stepping; A/B frame-quantize and camera-ease; tune to
  the 1999 feel; later add knockback/attack-move/teleport-snap.

## 7. Verify-before-locking (thin evidence)

- Re-read `MapData.cpp:24-43` + `1802-1879` to transcribe every `X/1.1` frame time exactly and confirm
  the half-rate gate + STOP-reset transition.
- Read `DrawObject_OnMove/_OnRun/_OnDamageMove/_OnAttackMove` fully for the per-direction offset tables
  (only dir 5 was sampled).
- In `HGServer/`, pin the per-step emission cadence for a continuously-walking *remote player* (unresolved)
  and where the server originates `DAMAGEMOVE` knockback.
