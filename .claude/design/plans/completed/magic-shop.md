# Wizard Tower magic shop - plan

*KEPT WHOLE (2026-09-11): one design argument, read start to finish before a layout is picked. The layouts in
sect. 5 assume the rules in sect. 4, and the contracts in sect. 6-9 assume a layout, so a split would make every
read span files.*

**Status: SHIPPED 2026-09-15** (branch `dev-05-magic-shop`; this file moved to `completed/` when the branch
was raised). A purchase is durable end to
end: gold 1,605 -> 1,405 and `character_spells` 50 -> 51 on disk after the session closed, the spell known and
the row reading "Known" again after a relog (2026-09-15). Two display faults the user found in game are fixed: a page of spells they already knew showed no price, no
requirement and nothing marking the rows learned (the rows now follow sect. 5's shared state table, and this
plan's sect. 5c.1 bullet is corrected below), and the teacher's name overran the title plate, which now
stretches to its title. The tooltip carries the price and state at its foot, and the circle advance after a
learn is a toggle in the study footer, default on (both user, 2026-09-15). The earlier in-game run covered opening study mode, the row
states, the tooltip, five real learns with their gold, sound and audit line, every way a study ends and the
4:3 layout. Three things stay unverified by play and are not faults: a readied spell dropping as study opens
(the clicks that reach the teacher clear the arm first), a red Spirit figure (only Resurrection requires
spirit, and it is not for sale) and the server's refusal lines (the client blocks a refused row before any
request, so the gate's order is held by `worldserver --self-test` alone). Branch `dev-05-magic-shop`: world.db
0118 (`spell_shops`, `spell_shop_spells`, Gandalf's kind-5 offering), the server's `spell_shop_service`, the
0x00F5-0x00F7 messages and the learn gate, and the client's spell-book study mode are written and compile in Debug
and Release; the world self-test (learn gate order, wire sizes) and the handoff test pass. **Layout chosen: 5c, the spell book in a study
mode** (user, 2026-09-15). **Every proposal in this plan is confirmed** (user, 2026-09-15: "Proposals look right,
go with them") - the PM defaults in sect. 4, study mode in sect. 5c.1, the contracts in sect. 6-9 and the
proposals in sect. 11. Sort by the code, not by this line (`.claude/docs/documentation_standards.md` sect. 7).

Read this before building the magic shop, or before changing how a character acquires a spell. The spell system
itself is `.claude/design/plans/partial/spells.md`; the item shop this mirrors is `.claude/design/plans/completed/shop-dialog.md`.

## 1. The ask

The user, 2026-09-11: with spells finished, the next step is the Wizard Tower's actual shop dialog and how to
build it. Asked to pick a layout, they wanted to see several first - the 1999 layout, a card shop like the item
shop, and a few others - written up as a plan.

## 2. What exists today

Measured 2026-09-11 against the code and `bin/server/data/world.db`.

**The tower and its archmage.** world.db maps `wzdtwr_1` (id 78) and `wzdtwr_2` (id 79) are seeded, and creature
`gandalf` (id 54, "Archmage of the Tower", `interactable = 1`) is spawned on both. His only `npc_offerings` row
is a talk (id 3760, kind 1). Both towers' Gandalfs are the same creature row, so an offering added to him appears
in both.

**The spell data is ready to sell.** All 64 `spells` rows are `learnable`, and 57 are `buyable`. The seven that
are not carry `learn_cost = 0`: Ice Storm (circle 5), Mass Fire Strike and Resurrection (6), Bloody Shock Wave
and Cancellation (7), Inhibition Casting (8) and Earth Shock Wave (9). `required_level` is 0 on every row, and
only Resurrection has a `required_spirit` (200, beside INT 100).

| circle | spells | cost, for-sale spells | Req. Int |
|---|---|---|---|
| 0 | 3 | 100 | 12 |
| 1 | 6 | 120 - 400 | 20 - 26 |
| 2 | 8 | 300 - 800 | 20 - 32 |
| 3 | 8 | 700 - 1,100 | 30 - 38 |
| 4 | 7 | 1,200 - 2,000 | 42 - 48 |
| 5 | 8 | 1,800 - 4,200 | 49 - 60 |
| 6 | 8 | 5,000 - 20,000 | 67 - 100 |
| 7 | 7 | 13,500 - 35,000 | 105 - 135 |
| 8 | 6 | 27,000 - 45,000 | 150 - 180 |
| 9 | 3 | 27,000 - 43,000 | 195 - 200 |

No circle holds more than eight spells, which is exactly the spell book's page of eight rows.

**The server can grant a spell, but nothing asks it to.** `world_runtime::grant_spell` exists to record a learned
spell and send `spell_learned`, and nothing calls it. Today a spell reaches a character only through
`src/tools/scripts/dev_grant_spell.ps1` (deleted 2026-09-29, MySQL P5), which writes `player.db` directly. There is no request message for
learning a spell. `spell_service` already loads `buyable` and `learn_cost`.

**`spell_learned` has one refusal code.** It carries `spell_id` and a `spell_learn_result`
(`shared/game/spell.h`): `learned = 0` and `refused = 1`, where refused covers every reason at once.

**The spell cache already carries almost everything a shop row draws.** `spell_cache_row` has the circle,
element, `required_int`, `required_level`, `required_spirit`, `mana_cost`, `learn_cost` and the tooltip bands.
It does NOT carry `buyable`.

**The spell book shows only spells you know.** `spell_book_dialog` pages by circle through a footer strip of
plain numerals 0-9, eight rows a page. A row is the name in `black_chancery`, the element beneath it in the
element's colour, and the mana cost right-aligned in `avqest`. Resting on a row for a second raises the spell
tooltip, and a locked row is drawn grey with its reason (spells.md 4.25 - 4.29).

**The item shop is the pattern to mirror.** An offering button in `npc_dialogue_bar` sends `shop_open_request`
(`npc_guid`, `offering_id`); the server checks the offering's kind and `npc_interaction_range_tiles` (6, checked
again on every later request) and answers `shop_open`. `shop_dialog` is a `closable_dialog` (420x392 in its
plan) with Buy / Sell / Repair tabs, and prices draw through `draw_gold_price` (-1 draws nothing, 0 is "Free",
red when unaffordable). Buying an item is instant; selling and buying back confirm through
`shop_confirm_dialog`, whose `shop_confirm_spec` is item-shaped - it carries a `panel_item`.

**There are no spell icons.** `.claude/design/plans/icon_audit.md` and `.claude/design/plans/shapes_and_icons.md` list them as
authored content that does not exist yet.

## 3. What 1999 did

**Client** - dialog box 16, `CGame::DrawDialogBox_MagicShop` and `CGame::DlgBoxClick_MagicShop`.

- Clicking Gandalf (object type 19) calls `EnableDialogBox(20, 0, 16, 0)`, the NPC query that leads into the
  Magic Shop.
- **The pages are the circles.** Page N lists magic numbers N*10 to N*10+8 - nine rows, 18 px apart. Ten
  numbered buttons sit along the bottom, and the mouse wheel steps the page and wraps (9 to 0, 0 to 9).
- Three columns: Spell Name, Req.Int and Cost. A spell whose config marks it invisible is not listed.
- A known spell draws dark purple and ignores clicks. An unknown one draws dark blue, and white under the
  cursor. Req.Int and Cost never change colour, whether or not the player meets them.
- **One click buys.** Clicking an unknown row sends `DEF_COMMONTYPE_REQ_STUDYMAGIC` with the spell's name at once
  - no confirm, no client-side check - and plays sound E14.

**Server** - `CGame::RequestStudyMagicHandler(iClientH, pName, bIsPurchase)`, in order:

1. An unknown spell name does nothing.
2. When purchasing, a config gold cost below 0 refuses (not sold), and gold below the cost refuses.
3. *Commented out and marked "wizard remove":* purchasing only while `m_bIsInsideWizardTower`, a flag the server
   sets on the wizard tower maps. The tower gate existed and was switched off.
4. A spell already known returns silently, with no message at all.
5. INT refuses unless the required INT is at most `m_iInt + m_iAngelicInt`. There is no level, spirit or faction
   check.
6. Success debits the gold, marks the spell known and sends `DEF_NOTIFY_MAGICSTUDYSUCCESS`; the client
   (`CGame::NotifyMsg_MagicStudySuccess`) prints a learned line and plays sound E23.
7. A refusal sends `DEF_NOTIFY_MAGICSTUDYFAIL` carrying the cost and the required INT; the client
   (`CGame::NotifyMsg_MagicStudyFail`) prints one of two lines, chosen only by whether the cost is above 0 -
   never which requirement failed.

**Scrolls.** An item with `DEF_ITEMEFFECTTYPE_STUDYMAGIC` calls the same handler with `bIsPurchase = false`: no
gold, no tower flag, INT only.

## 4. Decided so far

**The user's decisions, 2026-09-11:**

- **Confirm before learning.** Clicking a learnable spell opens a Yes / No confirm naming the spell and its
  price; nothing is spent until Yes. This departs from 1999's one-click buy, because a spell cannot be sold back
  and prices reach 45,000.
- **Show why.** A requirement the player falls short of reads up front - the Req. Int, Spirit or Cost figure
  draws red - and a refused learn names its reason: not enough gold, INT too low, Spirit too low, and so on. This
  departs from 1999's single failure line.
- **Reward-only spells are listed as not for sale.** The seven `buyable = 0` spells appear dimmed, with "Not for
  sale" where the price would be, and ignore clicks.
- **The layout is 5c, the spell book studying** (user, 2026-09-15) - its behaviour is sect. 5c.1.

**PM defaults, stated to the user on 2026-09-11 and written in at their request.** Confirm them when the layout
is picked:

- The shop opens from Gandalf within `npc_interaction_range_tiles`, checked again on every request, exactly like
  the item shops. No tower-map gate - 1999 switched its own off.
- Each shop's spell list is data (sect. 6), priced from `spells.learn_cost`, so the two towers could sell
  different lists later without a code change.
- `required_level` is neither shown nor gated in v1; it is 0 on every spell.
- Spell scrolls wait for the item work.

## 5. Layout candidates

**Every layout shares these row states.** How a state reads is fixed; what a layout changes is how the rows are
arranged and how much is on screen at once.

| state | when | reads as | click |
|---|---|---|---|
| learnable | not known, for sale, every requirement and the gold met | normal ink, price in gold | opens the confirm |
| short | not known, for sale, a requirement or the gold not met | normal ink, the unmet figure red | nothing - the red figure is the answer (proposal, sect. 11) |
| known | already in the character's book | dimmed, "Known" | nothing |
| not for sale | `buyable = 0` | dimmed, "Not for sale" | nothing |

Every layout also reuses the spell book's tooltip, so resting on a spell shows its description and scaled damage
before anyone pays for it.

**Reading the wireframes.** Each shows circle 6 - the one page with every state - for an example character with
INT 90, SPI 40 and 10,000 gold who already knows Energy Strike. `!` marks a figure drawn red, `dim` a dimmed row,
`[6]` the open page and `(o)` the gold coin. Names are the internal names title-cased; the real ones come from the
content cache. Sizes are relative, not measured.

### 5a. The 1999 ledger

The 1999 dialog rebuilt from the UI kit: one page per circle, one row per spell, three columns.

```text
+--------------------------------------------------------------+
|  Magic Shop                                             [x]  |
+--------------------------------------------------------------+
|  Spell                          Req. Int            Cost     |
|                                                              |
|  Energy Strike                        67           Known     |  dim
|  Scan                                 70           7,500     |
|  Mass Fire Strike                     75    Not for sale     |  dim
|  Confusion                            75           7,500     |
|  Mass Chill Wind                      77           9,800     |
|  Earthworm Strike                     97!         12,000!    |
|  Armor Break                          97!         20,000!    |
|  Resurrection               100, SPI 200    Not for sale     |  dim
|                                                              |
+--------------------------------------------------------------+
|   0    1    2    3    4    5   [6]   7    8    9             |
+--------------------------------------------------------------+
```

- **Reuses:** the spell book's circle strip, row metrics and tooltip, and `draw_gold_price` for the Cost column.
- **For:** the closest to 1999 and the smallest new dialog; eight rows fit every circle, so nothing scrolls.
- **Against:** the least on screen - a spell's description and damage are a hover away.
- **Where it differs from 1999:** circles number 0-9 like the book; spirit shows beside INT; the red figures and
  the confirm; and the wheel stops at the ends like the book instead of wrapping (proposal, sect. 11).

### 5b. Item-shop cards

The item shop's look: circle tabs across the top, the circle's spells as cards, the player's gold in the header.

```text
+--------------------------------------------------------------------+
|  Magic Shop                                                   [x]  |
|   0    1    2    3    4    5   [6]   7    8    9       (o) 10,000  |
+--------------------------------------------------------------------+
|  ....................  +------------------+  ....................  |
|  : Energy Strike    :  | Scan             |  : Mass Fire Strike :  |
|  : element          :  | element          |  : element          :  |
|  : INT 67           :  | INT 70           |  : INT 75           :  |
|  :            Known :  |        (o) 7,500 |  :     Not for sale :  |
|  ....................  +------------------+  ....................  |
|  +------------------+  +------------------+  +------------------+  |
|  | Confusion        |  | Mass Chill Wind  |  | Earthworm Strike |  |
|  | element          |  | element          |  | element          |  |
|  | INT 75           |  | INT 77           |  | INT 97!          |  |
|  |        (o) 7,500 |  |        (o) 9,800 |  |      (o) 12,000! |  |
|  +------------------+  +------------------+  +------------------+  |
|  +------------------+  ....................                        |
|  | Armor Break      |  : Resurrection     :                        |
|  | element          |  : element          :                        |
|  | INT 97!          |  : INT 100, SPI 200 :                        |
|  |      (o) 20,000! |  :     Not for sale :                        |
|  +------------------+  ....................                        |
+--------------------------------------------------------------------+
```

A dotted card is dimmed.

- **Reuses:** `shop_dialog`'s header band and `draw_gold_price`; players already know the look from Marta and
  Tom.
- **For:** every requirement sits on the card, and the look is familiar.
- **Against:** no spell icons exist, so the cards stay text-only until someone authors icons; a card holds less
  than a row, so long names are tight; the furthest of the paged layouts from 1999.

### 5c. The spell book, studying

No new dialog. Talking to Gandalf opens the player's own spell book in a study mode: every spell of the circle
is listed, known rows exactly as today (mana on the right) and unknown rows with their requirement and price.

```text
+--------------------------------------------------------------+
|  Spell Book - studying with Gandalf                     [x]  |
+--------------------------------------------------------------+
|  Energy Strike                                        65     |
|      element                                                 |
|  Scan                             INT 70       (o) 7,500     |
|      element                                                 |
|  Mass Fire Strike                 INT 75    Not for sale     |  dim
|      element                                                 |
|  Confusion                        INT 75       (o) 7,500     |
|      element                                                 |
|  Mass Chill Wind                  INT 77       (o) 9,800     |
|      element                                                 |
|  Earthworm Strike                 INT 97!     (o) 12,000!    |
|      element                                                 |
|  Armor Break                      INT 97!     (o) 20,000!    |
|      element                                                 |
|  Resurrection           INT 100, SPI 200    Not for sale     |  dim
|      element                                                 |
+--------------------------------------------------------------+
|   0    1    2    3    4    5   [6]   7    8    9             |
+--------------------------------------------------------------+
```

- **Reuses:** the whole spell book - rows, circle strip, tooltip and locking.
- **For:** one place for every spell, known and unknown, with nothing new for the player to learn.
- **Against:** it mixes a casting surface with a shop - a click on a known row must not arm a spell
  mid-purchase; the book grows a mode that depends on an open NPC interaction; it is not what 1999 did.

#### 5c.1 Study mode, made concrete - PM proposals (2026-09-15, confirmed by the user the same day)

Read against `spell_book_dialog.h` and `in_game_screen.cpp` on 2026-09-15. Each item answers one of 5c's
"against" points, or a question 5c raises that the other layouts did not.

- **How study begins.** Gandalf's spell-shop offering sends `spell_shop_open_request`. The server's
  `spell_shop_open` closes the conversation bar and opens the book in study mode - or switches an already-open
  book into it - at the point where `shop_open` opens `shop_dialog` today. The player's own book button
  (`m_dialogs.toggle(dialog_id::spell_book)`) never enters study mode.
- **Studying disarms, and never arms.** Entering study mode drops any armed spell (`disarm_spell`,
  `clear_selection`). While it lasts, a click on a known row does nothing: the book is a shop until the study
  ends, so a purchase click can never start a wind-up. Casting returns with normal mode.
- **How study ends.** Closing the book (X, Escape, right click) sends `npc_leave_request`, as closing the item
  shop does; `npc_interact_end` or walking out of range ends it from the server's side. Ending returns a book
  that was already open to normal mode and closes a book the study opened, so the player is left with what they
  had before speaking to Gandalf.
- **The rows.** Every spell in the shop's list plus every spell the player knows, in the book's existing order
  (circle, then id). EVERY row shows its sect. 5 state where the normal book shows mana - the price, "Known" or
  "Not for sale" - with the requirement beside it and any unmet figure red; known and not-for-sale rows draw
  dimmed. (Corrected 2026-09-15: this bullet first said known rows draw exactly as today, name, element and mana.
  Built that way, a page of spells the player already knew showed no price, no requirement and no sign the book
  was a shop - the user caught it in game. Sect. 5's shared row-state table governs.) Unknown rows are built by the same code as
  `build_spell_book_rows`, so their tooltips quote this character's scaled figures too.
- **The tooltip carries the state too** (user, 2026-09-15). While studying, a row's tooltip ends with a footer
  line holding the price and the state - the gold figure, "Known" or "Not for sale", with the same reds and
  dimming the row uses - so the decision to buy can be made from the tooltip alone. It shares its source with the
  row, so tooltip and row can never disagree. The normal book's tooltip is unchanged.
- **The title** names the teacher: a new `lang.json` key beside `spellbook.title`, taking the NPC's cached name
  ("Spell Book - studying with <npc>").
- **No wallet in the book.** The red price is computed from the player's gold, but the book draws no gold of its
  own, as it draws no MP pool - the inventory already carries it, and the circle strip fills the footer.
- **The opening page** is the lowest circle holding a spell the player can learn right now; with none, circle 0.
- **The dev pages** (Effects and Magic, Debug builds only) are hidden while studying.
- **After a learn** the row flips to known in place through `set_spells`; the book stays in study mode. It stays
  on the same circle while that circle still holds a spell the player could learn - and when it holds none, it
  moves to the next circle that does (upward, wrapping to the lowest; nowhere to go means it stays), which is the
  same "learnable right now" rule as the opening page. **A toggle in the study dialog governs it, default on**
  (user, 2026-09-15, choosing this over the original "always stays on the same circle"); the choice persists
  between sessions, and the normal book has no such toggle.

### 5d. List and detail

The circle's spells on the left, the selected spell in full on the right, and a Learn button under the detail. A
short row's detail shows its red figure and a disabled Learn button.

```text
+---------------------------------------------------------------------------+
|  Magic Shop                                                          [x]  |
+----------------------------------+----------------------------------------+
|  Energy Strike            Known  |  Mass Chill Wind                       |
|  Scan                     7,500  |  element - circle 6                    |
|  Mass Fire Strike  Not for sale  |                                        |
|  Confusion                7,500  |  <description, from the content cache> |
| >Mass Chill Wind          9,800  |                                        |
|  Earthworm Strike        12,000! |  Damage    <the tooltip's band>        |
|  Armor Break             20,000! |  Mana      90                          |
|  Resurrection      Not for sale  |  Cast      <cast time>                 |
|                                  |                                        |
|                                  |  Requires  INT 77    (you have 90)     |
|                                  |  Price     (o) 9,800 (you have 10,000) |
|                                  |                                        |
|                                  |               [ Learn ]                |
+---------------------------------------------------------------------------+
|   0    1    2    3    4    5   [6]   7    8    9                          |
+---------------------------------------------------------------------------+
```

- **Reuses:** the circle strip, and the tooltip's content (description, scaled damage band) laid out as a pane
  instead of a hover.
- **For:** a player reads exactly what they are buying without hovering; a shortfall reads in words ("you have
  90"); select-then-Learn leads naturally into the confirm.
- **Against:** about twice the book's width; one more click than the others (row, Learn, Yes); the most new
  layout code apart from 5e.

### 5e. Tower floors

The whole catalogue on one screen and no paging: ten floors with circle 9 at the top, like the tower's top floor,
each floor a line of spell names. This example character also knows every spell of circles 0-4.

```text
+----------------------------------------------------------------------------+
|  Magic Shop                                                           [x]  |
+----------------------------------------------------------------------------+
| 9 | Blizzard!  ~Earth Shock Wave~  Mass Illusion Movement!                 |
| 8 | Illusion!  Meteor Strike!  Illusion Movement!  Mass Magic Missile!     |
|   | ~Inhibition Casting~  Mass Illusion!                                   |
| 7 | ~Bloody Shock Wave~  Absolute Magic Protection!  Mass Ice Strike!      |
|   | Cloud Kill!  Lightning Strike!  Mass Confusion!  ~Cancellation~        |
| 6 | (Energy Strike)  Scan  ~Mass Fire Strike~  Confusion  Mass Chill Wind  |
|   | Earthworm Strike!  Armor Break!  ~Resurrection~                        |
| 5 | Poison Cloud  Lightning Bolt  Mass Poison  Spike Field  ~Ice Storm~    |
|   | Berserk  Mass Lightning Arrow  Ice Strike                              |
| 4 | (Confuse Language)  (Triple Energy Bolt)  (Fire Wall)                  |
|   | (Greater Defense Shield)  (Lightning)  (Chill Wind)  (Fire Field)      |
| 3 | (Detect Invisibility)  (Tremor)  (Fire Strike)  (Cure)                 |
|   | (Magic Protection)  (Paralyze)  (Lightning Arrow)  (Summon Creature)   |
| 2 | (Arrow Protection)  (Fire Ball)  (Hold Person)  (Possession)  (Poison) |
|   | (Great Heal)  (Invisibility)  (Great Stamina Recovery)                 |
| 1 | (Recall)  (Stamina Recovery)  (Stamina Drain)  (Energy Bolt)           |
|   | (Celebrating Light)  (Defense Shield)                                  |
| 0 | (Heal)  (Create Food)  (Magic Missile)                                 |
+----------------------------------------------------------------------------+
|  (Known)   Learnable   Short!   ~Not for sale~                 (o) 10,000  |
+----------------------------------------------------------------------------+
```

- **Reuses:** the spell tooltip only.
- **For:** the whole progression at a glance - what is known, what is next and what is out of reach - and the
  theme.
- **Against:** 64 names at once is dense and the long floors wrap; prices show only in the tooltip and the
  confirm; it needs a new chip widget; the biggest departure from 1999.

### 5f. Side by side

| | 5a ledger | 5b cards | 5c book | 5d list + detail | 5e floors |
|---|---|---|---|---|---|
| closeness to 1999 | closest | far | middling | middling | furthest |
| on screen before hovering | name, INT, cost | name, element, INT, cost | name, INT, cost | everything, for one spell | names only |
| clicks to learn | 2 (row, Yes) | 2 | 2 | 3 (row, Learn, Yes) | 2 |
| new art | none | none, unless cards get icons | none | none | none |
| new client code | small | medium | medium | medium-large | large |
| size | book-sized | item-shop-sized | the book | about two books wide | most of the UI width |

Parts combine: an element filter (Magic, Fire, Ice, Earth, Lightning) fits the header of 5a, 5b or 5d, and 5a's
ledger can take 5d's detail pane.

## 6. Data model - proposal (sql)

- **A new offering kind, `offering_kind::spell_shop = 5`** (`shared/game/dialogue.h`, a stable authored value;
  1-4 are talk, shop, quest and repair, so 5 is free as of 2026-09-15).
  The item shop's open path, tabs and stock rows are item-shaped end to end, and a separate kind keeps the item
  shop's handlers item-only - the same reason `shop_open_request` was split from the talk path.
- **`spell_shops`** - `id INTEGER PRIMARY KEY`, `internal_name TEXT NOT NULL`.
- **`spell_shop_spells`** - `id INTEGER PRIMARY KEY`, `spell_shop_id INTEGER NOT NULL REFERENCES spell_shops(id)
  ON DELETE CASCADE`, `spell_id INTEGER NOT NULL REFERENCES spells(id)`, `sort_order INTEGER NOT NULL DEFAULT 0`,
  `UNIQUE (spell_shop_id, spell_id)`, indexed on `spell_shop_id`.
- **Price and for-sale come from `spells`** (`learn_cost`, `buyable`). A per-shop price override would be a
  later column, as `shop_items` left it.
- **Seed:** one shop, `wizard_tower`, listing all 64 spells - the reward-only ones included, so they can show as
  not for sale - ordered by circle, then required INT; plus an `npc_offerings` row for `gandalf` (54), kind 5,
  with `ref_id` naming the shop.
- The next free world.db migration is 0118 (re-checked 2026-09-15; the last is
  `0117_poison_and_burn_keep_the_strongest.sql`).

## 7. Wire contract - proposal (server and client agree it before either side is written)

Message ids, free as of 2026-09-15 (the world block ends at `spell_scan_result = 0x00F4`; 0x0100 up is
inter-server): `spell_shop_open_request = 0x00F5`, `spell_shop_open = 0x00F6`, `spell_learn_request = 0x00F7`.

- **`spell_shop_open_request`** (client): `npc_guid`, `offering_id`.
- **`spell_shop_open`** (server): `npc_guid`, `spell_shop_id`, a `u16` count, then per row `u16 spell_id` and
  `i32 price` - `learn_cost` when for sale, -1 when not (the `draw_gold_price` convention). Everything else a row
  draws already rides `spell_cache_row`, and whether a spell is known comes from the client's own book.
- **`spell_learn_request`** (client): `npc_guid`, `spell_id` - by id, never by list index, as `shop_buy_request`
  does.
- **The reply is the existing `spell_learned`**, with `spell_learn_result` extended ADDITIVELY, the way the cast
  refusals were split on 2026-09-09: `learned = 0` and `refused = 1` keep their values (1 stays true, only less
  precise), and new values follow: `not_enough_gold = 2`, `int_too_low = 3`, `spirit_too_low = 4`,
  `already_known = 5`, `not_for_sale = 6` and `not_available = 7` (out of range, the shop closed, or the spell
  not sold here). `level_too_low = 8` is reserved and never sent in v1.
- Gold is an inventory stack, so the debit rides the `inventory_update` sent after a learn, as an item
  purchase's does (`protocol.h`: gold and item changes ride `inventory_update`).

## 8. Server - proposal

- A `spell_shop_service` loads `spell_shops` and `spell_shop_spells`, shaped like `shop_service`.
- Opening validates the offering (kind 5, on this NPC, in range) and sends the list.
- A learn request checks, in order, and answers the first failure:
  1. the interaction is open and in range, and this shop sells the spell - else `not_available`;
  2. the spell is not already known - else `already_known` (1999 stayed silent);
  3. it is for sale - else `not_for_sale`;
  4. INT, read the way the cast gate reads it - else `int_too_low`;
  5. SPI - else `spirit_too_low`;
  6. gold - else `not_enough_gold`;
  7. debit the gold and call `grant_spell` (its first caller), so the book and the shop both update from
     `spell_learned`.

  Stats come before gold, the reverse of 1999, so a player short on both hears about the one gold cannot fix.
- The gold debit and the spell row land together: a failed insert must not keep the gold. An audit line is
  logged, as item sales are.

## 9. Client - proposal (layout 5c)

- No new dialog: `spell_book_dialog` gains the study mode of sect. 5c.1, entered from `npc_dialogue_bar` for
  offering kind 5.
- The row states from sect. 5, with the red figures computed from the player's own INT, SPI and gold; the
  server stays the authority.
- The confirm reuses `shop_confirm_dialog`'s chrome, but `shop_confirm_spec` carries a `panel_item`, so it needs
  a spell form - generalized or a sibling, the client agent's call within the UI-kit rule.
- On `spell_learned`: refresh the book's rows in either mode (`spell_book_dialog::set_spells`), and print a
  refusal's reason from `data/lang.json`.
- Sounds: 1999's click (E14) and learned (E23), bound through `sounds.hba` data, not code.
- Agent-bridge widgets for the dialog, inside `DEF_CLAUDE_TESTING`, so `test` can drive it.

## 10. Test - after build and deploy

- The shop opens from Gandalf in both towers, is refused beyond 6 tiles, and refuses or closes when the player
  walks away mid-shop.
- Learning a learnable spell debits exactly its price, writes `character_spells`, adds the spell to an open book
  and flips the row to Known.
- Each refusal names its reason: short INT, short gold, already known, not for sale and not available. The
  client never sends the last three, so they need a raw request.
- `spirit_too_low` cannot be reached with today's data - the only spirit-gated spell, Resurrection, is not for
  sale and is refused at gate 3 - so it is covered by `worldserver --self-test` unless a fixture is wanted.

## 11. Open questions

1. **The layout** - decided: 5c, the spell book studying (user, 2026-09-15).
2. **Short rows** - inert, with the red figure as the answer (proposal), or open the confirm and let the server
   refuse?
3. **Known spells** - settled by 5c: the book lists them, as it always has.
4. **An element filter** - does not apply to 5c; the book has none.
5. **The mouse wheel** - settled by 5c: the book already stops at the ends.
6. **1999's sounds** E14 and E23 - use them (proposal)?
7. **Different lists per tower** would need a second archmage creature row; the data model already allows it.
8. **Study-mode behaviour** (sect. 5c.1) - confirm or change each PM proposal.
