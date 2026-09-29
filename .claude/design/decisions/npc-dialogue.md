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
