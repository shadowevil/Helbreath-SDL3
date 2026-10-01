# the chat lock padlock - plan

**Status: designed, not started.** Nothing has been built. Every decision below is the user's, taken
2026-09-05; where this document reasons, it is marked as reasoning.

## 1. Intent

The chat log is a transparent overlay pinned at the top-left of the world view. Unlocked, it answers
the mouse - it brightens on hover, shows its scrollbar, and drags by its resize grip. That means it
consumes mouse input over a rectangle of the world the player may want to click through.

The user's framing: *"We don't want to take away their world view or interacting with a floating
stationary dialog."*

So a padlock button toggles the chat between **interactive** and **inert**. Locked, the log still
reads and still updates, but the mouse passes it by.

## 2. The settled behaviour

The user's words, and they are the specification:

> *"If it's locked, that button/icon/glyph is still hover-able and clickable, but the chat is only
> affected by incoming messages or sent messages not the mouse hovering/resizing. While the chat is
> faded/idle the padlock should fade."*

And, narrowing it:

> *"Locking is strictly for mouse hover and resize interaction, everything else stays as is."*

So the lock touches **exactly two** behaviours and nothing else:

| | unlocked | **locked** |
|---|---|---|
| **hover brightens the scrim** | yes | **no** |
| **resize grip** | yes (still gated on the setting) | **no** |
| padlock hover + click | yes | yes |
| scrollbar / mouse scroll | yes | yes - unchanged |
| emoji picker | yes | yes - unchanged |
| input line focus + typing | yes | yes - unchanged |
| chat reacts to an incoming message | yes | yes - unchanged |
| chat reacts to a sent message | yes | yes - unchanged |
| padlock fades with the scrim | yes | yes |

**This is a two-line gate, not an inertness mode.** An earlier draft of this plan read the intent
more broadly and had locking suppress the scrollbar and the picker too; that was wrong and is
recorded here so nobody re-derives it. Everything except hover-brightening and the resize grip
behaves identically in both states.

It still achieves the goal, because those two are the behaviours that claim the WHOLE box rectangle.
The scrollbar is a `chat_scroll_track_width = 4` px strip and the padlock is one glyph; what was
eating the world view was the full-box hover region and the grip, and those are exactly what the lock
removes.

**The padlock stays hittable in both states.** A locked chat that could not be unlocked from the chat
itself would be a trap - and a padlock that stayed bright while the surface dimmed would defeat the
point of a transparent overlay, so it is both hoverable and faded.

**The keyboard is not part of this at all.** Locking is about the mouse.

## 3. The glyph - measured, not remembered

Two states, from the shipped icon face. **Measured from
`external/fonts/MaterialIconsOutlined-Regular.otf`** (the shipped TTF is `post` format 3.0 and carries
no glyph names), at the client's real 9 px bake height using the same `ascent - descent` divisor the
font code uses - which is 512 in this face, so one em is exactly the bake height:

| state | upstream name | codepoint | ink at 9 px |
|---|---|---|---|
| locked | `lock` | **0xE897** | 6.01 x 7.88 px |
| unlocked | `lock_open` | **0xE898** | 6.01 x 7.88 px |

Two things fall out of that and both matter:

- **Both clear the threshold comfortably.** `.claude/design/plans/icon_audit.md` established that glyphs
  filling their em win at this binding while thin directional slivers collapse; at 7.88 px tall these
  are firmly in the winning class. This is the first real draw site for the icon face beyond the hint
  marker.
- **The two states are pixel-identical in footprint**, so toggling cannot shift the layout by even a
  pixel. No reserved box or re-measure is needed.

### the bake cost, stated

`ui_icons.h` declares 7 codepoints and `ui_icons.cpp` bakes exactly **1** (`info`). Both padlock
states need a constant AND a line in `baked_codepoints()` - the header is explicit that declaring is
free, baking is not, and that an unbaked codepoint draws **nothing, silently**.

From the cost curve computed in `.claude/design/plans/shapes_and_icons.md`: glyphs 2 and 3 are free, because
the atlas stays 64x64; the 4th quadruples it to 64 KiB, doubled across the two pinned densities. So
this change takes the bake from 1 to 3 and costs nothing - **and it consumes the whole of the free
headroom.** The next icon added after this one is the expensive one. That is not a reason to avoid it,
but it should be a deliberate step rather than a surprise.

## 4. Where it goes

Top-right of the log box. Against the existing geometry (`chat_overlay.h`):

- the box is anchored at `chat_anchor_x = 6`, `chat_anchor_y = 6`;
- its width is `m_log_width` (default `chat_log_default_width = 375`), **and it is resizable**, so the
  right edge moves;
- the scrollbar occupies `chat_scroll_gutter` (`chat_scroll_track_width + 2`) on the right.

So the anchor is the box's top-right corner **computed from the live width**, not a constant - it must
follow a resize. Whether it sits inside or outside the scroll gutter is a layout call for
implementation; the gutter is only 6 px, so the two overlap.

## 5. The setting

**One toggle already exists and should be widened, not duplicated** (this is reasoning, not a user
decision - flag it if you disagree):

    src/client/settings_catalog.cpp:316   setting_id::chat_resizable, kind::toggle,
                                          "settings.row_chat_resizable",
                                          "settings.hint_chat_resizable", section_interface
    src/client/settings_catalog.h:91      chat_resizable
    src/client/game_settings.cpp:135      persisted in client.json
    src/client/chat_overlay.cpp:479       the grip's gate reads it live every frame

The user asked for the setting to *"handle both resizing and hover interaction"* - one control over
both, which is what the padlock toggles. Widening it means renaming the id and its two `lang.json`
keys to describe interaction rather than resizing alone.

**Trap:** the setting and the padlock are two faces of one state, not two states. If the settings
screen writes `chat_resizable` while the padlock writes something else, they will disagree the moment
either is used. One value, two surfaces.

## 6. Persistence

Locked/unlocked survives a restart, the way the chat box size already does (`client.json`, via
`game_settings.cpp`). If the widened setting IS the state, this is free.

## 7. What must be built, in order

1. **Bake the two glyphs** - two constants in `ui_icons.h`, two lines in `baked_codepoints()`. Verify
   they draw before anything depends on them; an unbaked codepoint fails silently.
2. **Widen the setting** to cover interaction rather than resizing alone, with its `lang.json` keys.
3. **Draw the padlock** at the live top-right, fading on the same eased `m_scrim_alpha` the rest of
   the surface uses (`chat_overlay.h:503`, eased between `chat_scrim_dim_fraction = 0.40` and full).
4. **Gate exactly two things** - the hover brightening and the resize grip consult the state. Nothing
   else does: not the scroll track, not the picker, not the input line, not the padlock's own hit
   test.
5. **Verify the world is reachable** through the locked box. This is the actual deliverable, not the
   button: a click inside the locked chat's rectangle, away from the scrollbar and the padlock, must
   reach the world beneath.

## 8. Blockers and traps

- **An unbaked codepoint draws nothing and says nothing.** Bake first, verify, then build on it.
- **The padlock must stay hittable while the surface is inert.** The natural implementation - an early
  return when locked - would swallow the padlock's own click. It is the one live target.
- **A faded padlock must still be findable.** The scrim work measured a **6.7 luma edge step** at 0.40
  dim against 3.4 at 0.20, with roughly 5 the threshold below which an edge cannot be located. At 0.40
  the padlock is findable; if a future change lowers the idle dim, re-measure rather than assume.
- **Two surfaces, one state** (section 5).
- **The resize grip is already gated** on `chat_resizable`. Locking adds a second gate over the same
  control; make sure they compose rather than fight.
- **Do not over-apply the lock.** The temptation is to make the whole surface inert, and section 2
  says not to. The scrollbar, the picker, the input line and the message wake-up all behave
  identically in both states.

## 9. Still open

- Whether the padlock sits inside or outside the 6 px scroll gutter.
- Whether a locked chat should show any persistent hint beyond the glyph itself. The user has not
  asked for one; the two glyphs are the indicator.
