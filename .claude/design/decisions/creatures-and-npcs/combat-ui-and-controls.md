# creature combat: combat UI refinements, the Ctrl gate, and the text-baseline fix

_Split out of `.claude/design/decisions/creatures-and-npcs.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`. The canonical combat plan is `.claude/design/combat_design.md`._

**Combat UI refinements (user 2026-06-17).** (1) **Cursor passivity:** the attack-sword cursor (frame 3)
shows ONLY over a relationship-enemy; neutral wildlife, town guards, and your own side are passive to a
traveler and get the plain pointer (an invulnerable keeper gets the actionable frame 6). Matches the original
- a traveler is at peace with guards/neutrals. (2) **Pickup on self:** clicking (or holding) the player's own
character with EITHER button now plays the pickup animation and never falls through to a move. Detection is
`pointer_on_self` - the cursor over the player's sprite box (approximate; no player hitmask yet) OR its foot
tile (clicking the body maps to a tile north of the foot, which was the "click passes through and walks" bug).
`begin_pickup` plays entity_action::pickup, holds the busy timer through it, then settles to stand, and
requests any ground item on the tile (inert until items exist). Critical-on-RIGHT-click already worked
(engage_target routes Alt->critical for both buttons; dash stays left-click only via allow_move). (3) **Vital
bars:** type labels (HP/MP/SP/FD) dropped; each bar shows only its value, drawn 12px, additively blended over
the bar, right-aligned with a small margin, vertically centered; the fill EASES toward its true value
(m_vital_fill, exponential) so a hit/heal slides rather than snaps. New `renderer::draw_tinted_scaled_additive`
+ `font::draw_text_scaled_additive` back the additive text; `font::get_pixel_height()` gives the exact 12px
scale. (4) **Overall UI text** dropped from 16px to 14px (`body_text_height`).

**Text baseline jitter fix (user 2026-06-17).** Glyphs were positioned by rounding `(baseline + y_offset)` in
LOGICAL space per glyph (font.cpp draw_text / draw_text_scaled / _additive). Since the atlas bakes at a
fractional `device_scale`, each glyph's logical `y_offset` (= baked_yoff / device_scale) is fractional, so the
per-glyph round landed each letter's baseline a different fraction of a pixel high/low - visible as wobbling,
uneven text (e.g. a character name where letters don't share a line). Fix: round the baseline + pen ONCE in
DEVICE pixels and add each glyph's baked offset (`y_offset * scale` recovers the integer stbtt yoff), so every
glyph on a line shares the exact same baseline and snaps to a real device pixel (also crisper). This is
general - it improves all UI/nameplate/damage text, not just the reported name box. (It originally noted
that sprite fonts, at scale 1.0 with ascent 0, were unaffected; those banks are gone as of HB-0021, so
every face now goes through this path.)

**Ctrl required for non-hostile attacks + peace dash (user 2026-06-17).** (1) **Ctrl gate:** a swing at a
non-hostile target (relationship != enemy: neutral wildlife/dummy, town guards, same-faction) now REQUIRES
Ctrl held - Alt (critical) or a plain click alone no longer attacks a neutral. A new client predicate
`attackable_target` (hostile OR Ctrl-held, never a keeper) is the single source of truth shared by the cursor
(sword), the click handlers (a non-attackable creature falls through to a walk/face instead of swinging), and
the hold/pending repeats (releasing Ctrl mid-hold on a neutral stops). The server enforces the same:
handle_attack computes `compute_relationship(attacker, target)` and drops the swing if it is non-enemy and
`ctrl_attack == 0` (authoritative anti-cheat). Hostile enemies are unaffected (no Ctrl needed). (2) **Peace
stance now zero-damages EVERY attack type, not just basic:** server `peace_attack = (stance == peace)`
replaces the old `peace_basic`, so a peace dash/critical also deals no damage; the client plays the peace pose
for all attacks in peace stance (begin_attack: `combat_swing = is_combat_stance`) and the dash lunge uses
attack_peace in peace stance (the lunge slide + impact hold are otherwise unchanged).

**Phase 4a loose ends closed (user 2026-06-17).** The four remaining 4a items from combat_design.md. (1)
**Neutral retaliation (sec.10):** handle_attack, on a surviving damaging hit, makes a creature with NO target
yet acquire its attacker and chase (single-target - the `target_id == 0` guard prevents tag-team; an already-
aggressive creature already has a target so it no-ops). Stationary fixtures (wander_radius 0 - the practice
dummy) are excluded so the dummy stays a passive target. The existing leash/return logic resets it when the
attacker is lost. (2) **HP/MP/SP persistence:** player.db migration 0006 adds cur_hp/cur_mp/cur_sp (default
-1 = "unset -> full"); handle_world_enter loads them (clamped to the freshly-derived max, -1 -> max) and the
world_enter_response now carries the CURRENT pools (not max); save_player writes them on logout + the periodic
world-save. A respawn's full heal is captured by the next save. (3) **Faction-home respawn (fork 2):**
respawn_player routes by faction - Aresden->'aresden', Elvine->'elvine', traveler (everyone for now)->the
starting map - with an `is_active` fallback to the start map if a home map is missing. Both town maps exist +
have spawn points. (4) **No-damage-zone cursor suppression (sec.10):** the per-map `damage_allowed` flag is
now streamed (world_enter_response + world_warp); the client stores it (m_map_damage_allowed) and cursor_frame
suppresses the attack sword when the map forbids combat OR the player's/target's tile is a per-tile no-damage
pad (m_map.is_nodamage). Cursor-only - the server still no-ops the damage as the authority. With Phase 4a's
items all now implemented (some inert pending items/PvP/map-authoring), the combat slice is complete; what
remains is the deferred PvP slice + the post-4a depth list (combat_design.md sec.9 Deferred).

## rationale filed from code (2026-09-28)

_Moved from source comments by the 2026-09-28 short-comments sweep._

- **Safe attack mode persists, and defaults OFF (`game_settings.h` `safe_attack`, user 2026-09-08).** It
  lives in `game_settings` because it must survive a login: as a bare `in_game_screen` member it was
  re-seeded from a literal on every construction, so a player who turned it off got it back at their next
  character select (read, correctly, as the setting not being kept). It shipped default TRUE, which made
  `notice_code::safe_mode_forbids` the first thing a new player met - every field spell refused on the
  first cast until they found Ctrl+A. Default FALSE since; the notice now follows turning protection ON,
  the deliberate act it should explain.

## safe mode and the Ctrl override, re-ruled (HB-0378, user 2026-10-06)

**Supersedes** the Ctrl wording in the 2026-06-17 entry above and the melee-sampler bullets in the next section
(the 2026-09-29 "ANY PLAYER target needs safe mode off" input gate, and "Ctrl only ever REMOVED protection").
User: "1. Yes, unless they are of enemy faction or criminal status 2. safe-attack is off by default. 3. When in
safe mode, the player cannot 'attack' any friendlies, only enemies and criminals"; "Safe mode also allows them to
avoid any self-damage".

| target (`attack_permission_of`) | safe mode OFF (default) | safe mode ON |
|---|---|---|
| `allowed` - enemy faction, criminal | strikes | strikes |
| `needs_force` - any other non-hostile | only with Ctrl held | never, Ctrl or not |
| `forbidden` - keeper, traveler/civilian immunity | never | never |
| self (own area effects) | can be hit | never |

- One shared predicate, `game::may_strike(permission, safe_mode, force_held)` (`shared/game/relationship.h`), is
  the cursor, the click gate, the hold-repeat and the server's `handle_attack` gate, for melee and bow shots alike.
- Wire: the `safe_attack` byte on `attack_request` and `spell_release_request` became `attack_modes` (bit0 the
  Ctrl+A latch, bit1 Ctrl held). The client sends both raw; nothing is pre-combined on the client.
- Follow-up rulings (user, 2026-10-06), all matching the code as built:
  - "Cast at friendlies do not need CTRL": casts read only bit0.
  - Safe mode spares the caster from their own spell casts; "Field spells no": a field still burns its caster. A
    field cannot be cast with safe mode on.
  - "DoT no": self-inflicted damage over time is not spared.
  - Melee in peace stance keeps its dash and critical inputs ("No" to removing them); peace attacks still deal no
    damage.

## the attack affordance, the cursor and the safe-attack samplers (client, filed 2026-09-29)

_Melee-sampler and player-target-gate bullets below are superseded by HB-0378 (section above); kept as history._

_Moved from `in_game_screen.cpp` / `.h` comments (wave-2 batch c9). Spec: `plans/partial/spells.md` 4.36, 4.58; the
server side is `combat-resolution-rationale.md`._

- **Display may lie; an affordance may not.** The attackable predicate uses `identity_of`, NOT
  `viewed_identity_of`: Illusion's faction lie stops at the nameplate. This one predicate answers BOTH the
  cursor frame and the click routing (`handle_event` sends the swing on `hit.attackable`), so a disguised entity
  reading friendly here would not merely change a colour - it would take away the victim's ability to swing back
  at the thing deceiving them. That is a gameplay ruling nobody has made, and a cursor that lied while the server
  still accepted the attack would be the worst of both.
- **The kind matters.** The predicate once took a bare entity and flattened every target as a CREATURE, so
  `compute_relationship` took the creature rule instead of the PvP one: a criminal same-faction player read
  FRIENDLY and a criminal traveler read NEUTRAL, silently dropping the whole open-target mechanic.
  `remote_entity` knows the kind, so it is passed in. The permission rule is the SHARED one the server's damage
  gate calls (an invulnerable keeper, traveler immunity and the civilian opt-out all resolve inside it), so the
  cursor and the server's verdict cannot disagree. In a no-combat zone (the whole map, or a per-tile no-damage pad
  under either party) a swing does no damage, so it is not a target: the server no-ops it, and the client keeps
  the cursor from advertising a sword that would do nothing.
- **The client-only rule, ported from the original's click gate** (`Client/Game.cpp:31884`: object types 1..6,
  the player bodies, `&& !m_bForceAttack` right after the `_iGetFOE >= 0` foe test): ANY PLAYER target needs SAFE
  ATTACK MODE OFF - an enemy-faction one and a criminal included. It is NOT in `attack_permission_of`, which
  answers "may this damage happen" (still yes for enemy-faction PvP, and the server must keep saying yes); it is
  an INPUT gate that stops a mis-click during a mob fight from opening PvP. The two stay in agreement because it
  only ever NARROWS (strictly fewer swings than the server would permit, never one it would refuse) and because
  `send_attack_request` carries the same sampled mode, so a swing that passes here passes the server's
  `needs_force` gate. `needs_force` keeps its name after 4.58 but means "protectable - safe mode decides", and the
  test inverted because the flag did (it asked "is force on", it now asks "is protection off").
- **Melee's sampler is the latch OR a held Ctrl; a cast's is the latch ALONE** (user rule, 2026-09-07: *CTRL IS
  PHYSICAL ALLIED COMBAT ONLY*). Sharing the melee sampler made a self-cast or an ally buff/heal demand a held
  Ctrl on top of the Ctrl+A latch - a modifier the player has no reason to associate with casting and which the
  bridge cannot deliver at all. So the cast reads the persistent mode and nothing else: Ctrl+A off, then click
  yourself or an ally with no key held; holding Ctrl while casting is a no-op. The cast samples the mode at the
  RELEASE click (the cast's swing, read at the commit as melee reads it per blow) and not at the arm, and the
  server snapshots it onto the cast so a toggle mid-flight cannot re-judge beats already in the air. `1` =
  protected (allies AND the caster skipped), `0` = everything in the area is struck, the caster included - this is
  the ONLY thing between a player and their own Blizzard now that every spell is 1/1/1 on its targeting columns,
  so it is read through an accessor rather than recomputed. The attack predicate deliberately keeps MELEE's
  sampler, Ctrl and all: it has no reachable spell consumer (with a spell armed `cursor_frame()` returns the cast
  frame above the branch that reads the pick and both mouse buttons leave `handle_event` through
  `cast_armed_spell()` / `cancel_armed_cast()` first), so the affordance it drives is only ever the sword, and a
  held Ctrl must keep showing an ally as meleeable or the momentary override loses its cursor.
- **A swing samples the mode for that one blow**: the latch is the mode and a held Ctrl is the momentary override
  that turns it off for the swing in flight. Unchanged by the default moving off (2026-09-08): with the latch off
  the sampler returns false whatever Ctrl does, so holding it is a no-op rather than a different answer - Ctrl
  only ever REMOVED protection, never added it, and becomes useful again the moment the player latches the mode
  on. It is THE one reading of "am I protected" for physical combat: the cursor affordance, the click gate, the
  hold-repeat and `attack_request` all come through it, so they cannot disagree (they did once - see
  `send_attack_request`).
- **Cursor order.** An armed spell still waiting for its aim keeps the cast cursor, wind-up or not, and is tested
  BEFORE the wait cursor: the aim click is expected DURING the wind-up, so a wait cursor there would tell the
  player to hold off at exactly the moment they should click (a RELEASED cast falls through; from there they are a
  spectator). Over a streamed entity - player or creature - the frame reads the FRAME'S PICK and re-derives
  nothing: it used to re-run its own `is_creature && !dead` filter, a second copy of the hover pick's, which is
  why relaxing the hover filter alone would still have left the attack cursor off a player. Unless OUR OWN body is
  what is drawn at that pixel (`m_cursor_self`): then the click is a self-pickup and the cursor must say so.
  Cursor, click gate and swing read one verdict, so neither the sword over an entity hidden behind us nor the plain
  pointer over one we can plainly see can come back; the sword shows exactly when a swing would land, a keeper or
  talkable NPC shows the actionable frame, everything else passive the plain pointer.
