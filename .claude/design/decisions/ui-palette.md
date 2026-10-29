# the UI palette - why each ink is the colour it is (BUILT)

_Part of the decisions ledger. Index: `.claude/design/decisions.md`._

`src/client/ui_colors.h` is the audited palette: colours marked ORIGINAL are measured from the 1999
source, colours marked REMAKE are this project's choices. It is the forerunner of the "game colors" cache
table; when that lands, these values move into gamedata. The reasoning below was moved out of the
header's comments by the 2026-09-28 short-comments sweep, so the header keeps one line per colour.

## chat (`.claude/design/plans/completed/chat_system.md`)

- **Text style D is the 1999 colouring kept whole**: one colour per channel plus the ORIGINAL
  `text_shadow`, nothing reweighted - these are the only inks the two chat surfaces use.
- **Faction is a single red for both sides.** Aresden and Elvine are told apart by the tag TEXT, never by
  colour - the same rule the building art follows. The "own" shade is a saturation lift at the same hue
  (#d97a7a -> #e56c6c), so your own line is findable in a moving log without becoming a second channel.
- **The overhead spell name is read out of the original, not picked** (`plans/partial/spells.md` 4.11). A cast
  was filed as chat type 41, and the 1999 draw switch gave that type RGB(255,80,80) where plain speech took
  a variable font colour (`Client/Game.cpp` `DrawChatMsgBox`). A cast was meant to look distinct from
  speech, so it keeps its own entry.
- **The faction log's scrollbar is a scrubber on nothing** - no track at all (the mockup's `.sbar` has
  no background). A track drew a dark stripe down the right edge of a window whose premise is that it is
  transparent until you go looking, and read as a panel border rather than a scrollbar. It is invisible
  at rest and fades in on hover; its alpha is the fully faded-in value.
- **The emoji picker's scrollbar is the deliberate opposite**: same 4 / 2 / 1 geometry, but the panel is
  opaque and transient, so "there is more below" must read the instant it opens - a faint always-visible
  track carrying a GOLD scrubber.
- **The "return to current" pill is a button, so it has three states.** Quiet at rest is deliberate: it
  sits over the world with no panel behind it, and drawn in faction red over a denser fill it read as one
  more faction line rather than a control. But quiet at rest shipped DEAD on hover: at .22 the hairline
  was decoration with no cue it could be clicked. So hover is a step, not a nudge - border ~4x (56 -> 235),
  fill ~2x (107 -> 219), label from its muted .72 to solid parchment; nothing else in the block moves on
  hover. Held goes GOLD, this project's "you have hold of it" colour (the chat resize grip, the picker's
  scrubber) - a hue change plus the deepest plate, so pressed reads as a third state, the job the kit's
  third art frame does.
- **The picker's panel has its own fill and border**, not the pill's: the pill must not compete with the
  log under it, the picker must be readable over the world on its own. Its highlighted row is warm and
  low-contrast so it never competes with the gold of the matched prefix the eye is tracking while typing.
- **A muted chip means "you may not send this"** - a traveler on the faction channel and a dead player
  on either read the same. A server NOTICE in the log uses the same stone: a notice has no speaker and must
  never take a channel colour, or a refusal would read as something somebody said.

## spell elements (`plans/partial/spells.md` 4.27, completed by 4.73b)

- **Shared, not the spell book's own**: two consumers read it - the book row's element line and the
  floating damage number (`spell_hit` carries the element). Keyed on the SHARED enum
  (`shared/game/spell.h`), since the element is the server's vocabulary on the wire; an unknown code (a
  newer server's sixth element) draws the neutral panel ink, never a guess.
- **Ice is more saturated than the mana figure beside it**, so an ice spell's element and its cost do not
  read as one ink. Lightning is the palest of the five. Lightning and Ice keep the hexes Air and Water had:
  4.73b renamed those elements and asked for no new colours.
- **Magic is violet** - the one hue family nothing on either surface owned (green Earth and the heal
  "+N", ochre the melee figure, gold the mana cost, orange Fire, two blues Lightning and Ice, beige
  `panel_hint`). Measured 2026-09-10 against this palette (WCAG contrast, CIELAB dE76):
  - readable wherever Fire is: 5.4:1 on the book panel's base (Fire 5.3), 3.0:1 on the armed row's blue
    wash (Fire 2.9), 6.0:1 on the tooltip fill (Fire 5.9); its luminance sits with the damage inks;
  - dE 62 from its nearest ink (Ice) with normal vision, where the closest existing pairs are 21-30;
  - saturated on purpose: the paler lavender that looks like the obvious pick lands on Ice under
    red-green colour blindness (simulated deutan dE 4); this one keeps dE 18 (protan 28), clear of the pairs
    the palette already has there (Earth/gold 9-11, Fire/melee 13).
  The element's NAME rides beside it in the book row and the tooltip, so colour is never the only marker.

## spell book (`plans/partial/spells.md` 4.25)

- **The circle strip's four states are font colours** because it is plain text, not buttons - a text
  control's states have nowhere else to come from. `normal` is quiet enough that ten numerals read as a
  scale, not ten controls; `hover` lifts to the panel's body ink; `pressed` goes gold; `current` is the
  brightest, because which page you are ON must win over which numeral the mouse is over.
- **A disabled spell stays and goes grey** - the INT that bought it has been lost (4.17 never unlearns),
  but its element keeps its hue at a weight, or five elements would become one unreadable colour the moment
  a player's INT dropped. `spell_disabled_element_mix` = 0.55 was picked against Lightning (then Air), the
  palest element: past it the row stops being a colour at all, short of it the row does not read as
  disabled. One blend helper does all of it, so nothing can disagree about what "dimmed" means.

## status row countdown

- **The pie is a darkening veil over the spent part**, not a bright wedge over what is left: the icon
  must stay readable for its whole life, and dimming the spent part keeps the symbol's own colours in front.
  Alpha is the whole design - opaque enough that the boundary reads as a hand at 18x24, sheer enough that
  the symbol is still identifiable at 0 seconds left.

## chat scrim (2026-09-28)

_Moved from source comments by the 2026-09-28 short-comments sweep._

- **Retired 2026-10-13 (HB-0494):** the idle 40% dim state is gone; the scrim now shows only while chat lines are visible and hides during a spell wind-up. The measurement below is kept as history.
- **`chat_scrim_dim_fraction` = 0.40 was measured.** This world is dark end to end - lit Elvine grass solves
  to luma 35 and night cobble to luma 34 - so even a full scrim steps the box edge by only ~17 luma.
  Re-composited off one live frame at 0.20/0.25/0.32/0.40/0.50, the edge steps 3.4/4.2/5.4/6.7/8.4 luma over
  lit grass and 3.3/4.1/5.3/6.6/8.2 over night cobble. Below ~5 the edge is not findable at 1:1; 0.40 is the
  first value that reads on both grounds.
