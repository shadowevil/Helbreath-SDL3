# npc dialogue, slice 1 (BUILT 2026-07-05, user-approved plan)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


Full design in `working/reference/historical/docs/plans/npc-dialogue.md`; this records the landed architecture. The 7 named town
keepers carry a `creatures.interactable` flag (migration 0037; content seeded in 0038): clicking one
approaches to within a shared 6-tile range (`shared/game/dialogue.h npc_interaction_range_tiles`) and
opens a SERVER-OWNED conversation - a rolled greeting + offering buttons (only `talk` functional this
slice), then a server-authored talk tree (root -> topic -> answer -> back). All display text is authored
in world.db `localization` (`dialogue.*` bodies/labels + `creature.<name>.role`) and delivered through
the content cache: new structure resource `npc_dialogue` (4) + localization slice `loc_dialogue` (15),
both owned by the WORLD server. The wire moves ids only (0x00E0-0x00E6: interact/open/offering/
talk-state/choice/leave/end); the client renders everything from its cache, so no display text ever
rides gameplay messages. Conversation STATE is per-session and transient; the server force-ends it on
walking out of range, combat (either direction), a warp, the NPC dying, or disconnect. The faction gate
is a single named predicate: `relationship != enemy` (travelers can talk to neutral keepers). The client
bar (`npc_dialogue_bar`) is the test screen's polished kit treatment ported (content_box panel, native-
size kit buttons picked per label width, contain-fit face medallion), anchored above the HUD action bar
at any scale/width, with a typewriter reveal (500ms hold, 60 cps, slow 1000ms caret) via the reusable
`ui_typewriter` helper. Offering CATEGORY labels + Leave stay client chrome in lang.json (the per-NPC
`npc.*` content entries moved server-side and were removed).

The world.db column that holds an offering `kind`'s typed key (empty for quest/repair/unknown) is stated once server-side in `dialogue_service.h`, and `shared/net/cache_service.cpp` duplicates the rule because it cannot include that header - so a new offering kind is added in BOTH places (server batch G4, 2026-09-28).

## the client bar (`npc_dialogue_bar`): what its comments used to carry (2026-09-30 wave 3, batch w3c2)

_Moved from `npc_dialogue_bar.*` comments (HB-0168). Code comments cited this file's "section 2a" (the bar treatment) and
"section 9b" (the typewriter beat); those names were the retired plan's, and the bullets below are what they meant._

- **Which offerings show.** `talk`, `shop` and `spell_shop` are the functional kinds; the rest (quest) stay HIDDEN until their
  slices land, rather than showing dead buttons. Repair is not a kind any more: it is a capability flag on the shop
  (`plans/completed/shop-dialog.md`). A spell shop opens the player's own spell book in its study mode
  (`plans/completed/magic-shop.md` sect. 5c.1). (The slice-1 paragraph above says only `talk` was functional; that was
  slice 1.) The button row is the offerings or the node's choices plus the always-present client Leave; category labels are
  client chrome and choice labels are server content.
- **Buttons are the smallest kit frame that fits the label** (m, then l, then xl), drawn at NATIVE size: `draw_kit_button`
  centres the label on the rect, so the rect MUST be a frame's own size and never a stretched one. The row is right-aligned
  along the bottom of the interior with the bottoms aligned, because the kit frames differ by a pixel in height.
- **The face is contain-fit into the medallion**: scale by the more constraining axis so the WHOLE face fits, then centre.
  Cover-crop was the alternative and it sliced heads off. The art slots are in `npc_portraits.pak`, keyed by the creature
  template's INTERNAL name (body at slot x 2, face at slot x 2 + 1, the pak's baked cast order); that is a pure client art
  mapping, since which creature is interactable comes from the server's dialogue cache. (`npc_dialogue_bar::draw_portrait_contained`,
  `face_slot_of`; the pak's bake is `asset-pipeline.md`.)
- **The typewriter beat is a silent hold, then a quick reveal, and the caret blinks SLOWLY**: 1000 ms on, 1000 ms off,
  deliberately calmer than the retired dialog test screen's 560 (the 500 ms hold and 60 cps are above).
- **Every world click is consumed while the conversation is open.** The world stays visible but is not clickable; the HUD
  and the dialogs were offered the event before the bar, and the owner swallows what is left. (`npc_dialogue_bar::handle_event`.)
- **Strings re-resolve only when the content cache's generation advances.** A live localization push bumps it, so an open
  conversation re-localizes without rebuilding every string and button each frame; the bar remembers the generation it last
  folded in and `update` compares. (`npc_dialogue_bar::refresh_content`, `update`.)
- **The bar reports its buttons to the agent bridge, from the CACHED layout.** They are plain kit buttons, not an item grid,
  so they belong in the report as a dialog's do; without them an open conversation read as an empty screen carrying only the
  seven HUD cells, and a harness had to measure the buttons off a screenshot. The rects are the cached layout, not re-measured:
  they are already in logical screen space (`rebuild_layout` seats the panel from `renderer::ui_width`), and the layout is
  what `button_index_at` hit-tests, so a report and a click cannot disagree. The bridge pumps after the frame's render, so the
  cache is this frame's. `live` is the OWNER's verdict on whether input can reach the bar at all (a modal swallows every event):
  drawn but dead is what `enabled` is for, and the bar cannot see the dialog stack from here. Ids name what the button DOES
  plus its ordinal within that action ("the second offering"), never its row position, because the row order comes from the
  server's list and shifts with the node; Leave is a client fixture and takes the bare name. Where the bar sits in the
  overall report order is `in-game-screen.md`. (`npc_dialogue_bar::agent_widgets`.)
