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
