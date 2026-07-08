# NPC dialogue — implementation plan (slice 1: server owns -> serves -> client displays)

Status: PLANNED, not started. This is the authoritative brief for the implementation. Design was
settled across a long discussion; this file preserves every decision + the codebase-integration facts
so no context is lost. Follow it exactly; where you must deviate, say so and why.

## 1. Scope

IN this slice:
- A `creatures.interactable` flag marks clickable NPCs (the 7 named town keepers).
- Click an interactable NPC -> the player approaches to within 6 tiles -> an interaction opens.
- All displayed content is SERVER-OWNED, authored in `world.db`, delivered to the client through the
  EXISTING content-cache, and localized through the cache (never sent as text on the wire).
- The client shows the **bar** treatment (the one we already designed) driven by that data: a rolled
  greeting + the NPC's offering buttons, and a server-authored **talk tree** you can navigate.
- Only the `talk` offering is functional. A **Leave** button always ends the conversation.

OUT (later slices, do NOT build): shop / sell / repair / quest transactions, gated/conditional
choices, variable substitution ("Hello <name>"), multi-locale, a server Back-stack.

## 2. Binding rules (project rules — non-negotiable)

- **Backup before editing any existing file**: `projects/tools/scripts/backup.ps1 save -Label npc-dialogue -Files <paths...>` (track created files with `-NewFiles`). Keep the set until it builds + the user confirms.
- **Git read-only**: never stage/commit/push/branch. Editing `.gitignore` is allowed.
- **Build (PowerShell, not the Bash tool — it mangles MSBuild switches)**:
  `& "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" helbreath.slnx /p:Configuration=Debug /p:Platform=x64 /m /v:minimal /nologo`
  Build after every phase; keep it warning-clean.
- **Coding standards** (`docs/coding_standards.md`): ASCII only, snake_case everything, tabs + Allman, `m_` members, `hb::shared|client|server::` namespaces, `unique_ptr` only, exceptions-for-fatal / `bool`-for-recoverable, `//` comments explaining WHY, `switch` always has `default`, **no magic numbers** (name every literal), all output via `hb::log`. Wire structs keep Hungarian field names to mirror the byte layout — only there.
- **DEF_CLAUDE_TESTING** wraps any test/dev hook you add.
- **Changelog**: keep the single living `changelog.md` entry (merge, don't stack). Terse, for a non-coder.
- **Localization ownership (the ORIGIN split)**: SERVER content (greetings, talk-node bodies, choice
  labels, NPC role) is authored in `world.db localization` and reaches the client via cache. CLIENT
  chrome (the offering *category* labels Talk/Shop/..., and **Leave**) lives in `assets/client/data/lang.json`.

### 2a. UI KIT REUSE (the user emphasized this — enforce it)

- Draw the bar panel with `draw_content_box` (the shared kit), never a hand-rolled frame.
- Draw every button with `draw_kit_button` AT THE KIT FRAME'S NATIVE SIZE: `draw_kit_button` blits the
  art at its native size and centers the label on the rect you pass, so the rect MUST equal
  `buttons.get_frame(ui_widgets::kit_btn_*_normal).logical_width()/height()` (query it — the asset_ids.h
  size comments go stale). See `main_menu_screen::button_rect` / `login_screen` for the pattern.
- Content padding: the content_box interior is inset by the border SLICE thickness (the corner frames'
  `logical_width/height`); place content past that inset, then a constant `content_pad` (~5px). Never
  measure padding from the panel's outer rect.
- Colors from `ui_colors.h`; fonts from `screen_context`. Measure static layout once, not per frame.
- The polished bar layout already exists in `projects/client/npc_dialog_test_screen.cpp`
  (`compute_bar_layout`, `draw_bar`, `draw_portrait_contained`): PORT that approach (kit-derived insets,
  `content_pad`, native-size buttons, face contain-fit) into the real component. Do not regress it.
- Anything genuinely reusable you need (e.g. a typewriter-reveal text helper) -> put it in a shared UI
  spot (a `ui_*` helper or `content_box.h`) so it can be reused. A visual that is truly one-off for this
  dialog stays local to the dialog file, well-commented. Do NOT invent a parallel kit.

## 3. Data model — `world.db` migration `0037_npc_dialogue.sql`

(Confirm the next free version: exploration found current max = `0036`, so schema file = `0037`, seed =
`0038`. Verify by listing `assets/server/db/world/`.)

```sql
-- world.db schema v37: NPC dialogue (interactable NPCs, their offerings, rollable greetings, talk tree).
-- Structure only, locale-free. NO raw display text here: greeting/node bodies + choice labels are
-- authored as `localization` rows and delivered through the content cache, like item/creature names.

ALTER TABLE creatures ADD COLUMN interactable INTEGER NOT NULL DEFAULT 0;  -- 1 = clickable NPC

-- the NPC's top-level buttons (tall: one row per capability; new kinds = new rows, no schema change)
CREATE TABLE npc_offerings (
	id          INTEGER PRIMARY KEY,
	creature_id INTEGER NOT NULL REFERENCES creatures(id) ON DELETE CASCADE,
	kind        INTEGER NOT NULL,             -- offering_kind: 1 talk, 2 shop, 3 quest, 4 repair
	ref_id      INTEGER,                      -- id into that kind's data (talk -> npc_talk_nodes.id); NULL if none
	sort_order  INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX idx_npc_offerings_creature ON npc_offerings(creature_id);

-- rollable openers (tall: 3+ per NPC; the server picks one on open)
CREATE TABLE npc_greetings (
	id            INTEGER PRIMARY KEY,
	creature_id   INTEGER NOT NULL REFERENCES creatures(id) ON DELETE CASCADE,
	internal_name TEXT NOT NULL UNIQUE        -- localization 'dialogue.<internal_name>.body'
);
CREATE INDEX idx_npc_greetings_creature ON npc_greetings(creature_id);

-- conversation nodes (free-floating graph; an offering's ref_id names the entry node)
CREATE TABLE npc_talk_nodes (
	id            INTEGER PRIMARY KEY,
	internal_name TEXT NOT NULL UNIQUE        -- localization 'dialogue.<internal_name>.body'
);

-- buttons inside a node; chain to the next node
CREATE TABLE npc_talk_choices (
	id            INTEGER PRIMARY KEY,
	node_id       INTEGER NOT NULL REFERENCES npc_talk_nodes(id) ON DELETE CASCADE,
	internal_name TEXT NOT NULL UNIQUE,       -- localization 'dialogue.<internal_name>.label'
	action        INTEGER NOT NULL DEFAULT 0, -- talk_action: 0 branch, 1 close
	next_node_id  INTEGER REFERENCES npc_talk_nodes(id) ON DELETE SET NULL,  -- action=branch target
	sort_order    INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX idx_npc_talk_choices_node ON npc_talk_choices(node_id);
CREATE INDEX idx_npc_talk_choices_next ON npc_talk_choices(next_node_id);  -- reverse lookup (authoring/validation)
```

Notes: `ref_id` is a polymorphic (tagged-by `kind`) pointer, so it is a plain INTEGER, not an FK. The
`kind` column is what tells server + client "talk vs repair"; `ref_id` is only meaningful with it.
Author explicit ids in the seed (choices reference `next_node_id`); give each NPC a disjoint id block.

## 4. Shared code

- New `projects/shared/game/dialogue.h`: `enum class offering_kind : std::uint8_t { talk = 1, shop = 2, quest = 3, repair = 4 };` and `enum class talk_action : std::uint8_t { branch = 0, close = 1 };`. These are the single source shared by the DB loader, the cache codec, the server, and the client.
- `projects/shared/game/localization.h`: add namespace `ns_dialogue = "dialogue"` and field tokens
  `field_body = "body"`, `field_label = "label"`, `field_role = "role"`. (The key builder + grammar live
  here; adding a namespace/field is data, not a schema change.)

## 5. Content — seed migration `0038_seed_npc_dialogue.sql` (server-owned)

The 7 named keepers already exist as `creatures` rows (internal_name: `gail`, `gandalf`, `howard`,
`kennedy`, `shopkeeper_w` [Marta], `tom`, `william`). Their name is already
`creature.<internal_name>.name` (seeded in `0031`). For each:
1. `UPDATE creatures SET interactable = 1 WHERE internal_name = '<name>';`
2. `localization` row `creature.<name>.role` (their title, e.g. "Scholar of the Archive").
3. **>=3** `npc_greetings` rows + a `dialogue.<greeting>.body` localization row each (varied openers).
4. one `npc_offerings` row: `kind = 1` (talk), `ref_id = <the NPC's talk root node id>`.
5. a talk tree: a **root** node (`dialogue.<root>.body` = an "ask me" prompt) whose choices are the 3
   topics; each topic choice `action=branch` -> a **response** node (`dialogue.<resp>.body` = a short
   in-character answer); each response node has one `action=branch` "Back" choice -> the root.
   (Leave is injected by the client — do NOT author a leave choice.)

Internal names: globally-unique snake_case, NPC-prefixed, e.g. `gail_greet_1`, `gail_talk_root`,
`gail_topic_studying`, `gail_ans_studying`, `gail_back_studying`. `date_updated` =
`strftime('%s','now')*1000`.

Source the wording from the current `lang.json` `npc.*` entries (role + greeting + topic1..3), then
WRITE the missing pieces (2 extra greetings + the 3 topic responses + role) in each NPC's voice. Full
worked example for Gail (author the other 6 in the same shape, matched to their persona):

```sql
UPDATE creatures SET interactable = 1 WHERE internal_name = 'gail';

INSERT INTO npc_greetings (id, creature_id, internal_name) VALUES
  (3701, (SELECT id FROM creatures WHERE internal_name='gail'), 'gail_greet_1'),
  (3702, (SELECT id FROM creatures WHERE internal_name='gail'), 'gail_greet_2'),
  (3703, (SELECT id FROM creatures WHERE internal_name='gail'), 'gail_greet_3');

INSERT INTO npc_talk_nodes (id, internal_name) VALUES
  (3710, 'gail_talk_root'),
  (3711, 'gail_ans_studying'),
  (3712, 'gail_ans_courier'),
  (3713, 'gail_ans_old_war');

INSERT INTO npc_offerings (id, creature_id, kind, ref_id, sort_order) VALUES
  (3720, (SELECT id FROM creatures WHERE internal_name='gail'), 1, 3710, 0);

INSERT INTO npc_talk_choices (id, node_id, internal_name, action, next_node_id, sort_order) VALUES
  (3730, 3710, 'gail_topic_studying', 0, 3711, 0),
  (3731, 3710, 'gail_topic_courier',  0, 3712, 1),
  (3732, 3710, 'gail_topic_old_war',  0, 3713, 2),
  (3733, 3711, 'gail_back_studying',  0, 3710, 0),
  (3734, 3712, 'gail_back_courier',   0, 3710, 0),
  (3735, 3713, 'gail_back_old_war',   0, 3710, 0);

INSERT INTO localization (key, locale, text, date_updated) VALUES
  ('creature.gail.role',              'enUS', 'Scholar of the Archive',                            strftime('%s','now')*1000),
  ('dialogue.gail_greet_1.body',      'enUS', 'Ah, a reader''s eye! The archive keeps more secrets than it lends.', strftime('%s','now')*1000),
  ('dialogue.gail_greet_2.body',      'enUS', 'Mind the dust, friend - some of these tomes predate the wall.',      strftime('%s','now')*1000),
  ('dialogue.gail_greet_3.body',      'enUS', 'You have the look of someone chasing an answer.',   strftime('%s','now')*1000),
  ('dialogue.gail_talk_root.body',    'enUS', 'Ask, and I may point you to the right shelf.',      strftime('%s','now')*1000),
  ('dialogue.gail_topic_studying.label','enUS','What are you studying?',                           strftime('%s','now')*1000),
  ('dialogue.gail_topic_courier.label', 'enUS','Any work for a courier?',                          strftime('%s','now')*1000),
  ('dialogue.gail_topic_old_war.label', 'enUS','Tell me of the old war',                           strftime('%s','now')*1000),
  ('dialogue.gail_ans_studying.body', 'enUS', 'The migration of the frost-wyrms, mostly. Dull to some; the whole map to others.', strftime('%s','now')*1000),
  ('dialogue.gail_ans_courier.body',  'enUS', 'Perhaps. Bring me a clean copy of the east ledgers and we will talk pay.',         strftime('%s','now')*1000),
  ('dialogue.gail_ans_old_war.body',  'enUS', 'It ended in a treaty no one reads and a wall no one trusts. Ask the guards.',      strftime('%s','now')*1000),
  ('dialogue.gail_back_studying.label','enUS','(back)',                                            strftime('%s','now')*1000),
  ('dialogue.gail_back_courier.label', 'enUS','(back)',                                            strftime('%s','now')*1000),
  ('dialogue.gail_back_old_war.label', 'enUS','(back)',                                            strftime('%s','now')*1000);
```

### 5a. lang.json changes
- REMOVE the per-NPC content keys (`npc.gail.name/role/greeting/topic1..3` and the same for the other 6)
  — that content now lives server-side. Leave the file's other entries untouched.
- KEEP `npc.action.leave`; ADD `npc.action.talk` (and, for later, shop/quest/repair are fine to leave if
  present). These are the client chrome labels for the offering categories + Leave.

## 6. Cache delivery (extend the existing content-cache; do not build a new one)

Add ONE structure resource + ONE localization slice, following the exact pattern the item/creature
resources already use.

- `projects/shared/net/protocol.h`, `enum cache_resource`: add a structure id `npc_dialogue` (next free in
  the 1..9 structure range) and a localization id `loc_dialogue` (next free in the 10..19 range; `id >= 10`
  is the "is localized / merge into the string table" rule — do not break it). Add a
  `serialize_npc_dialogue_blob` / `parse_npc_dialogue_blob` codec pair (mirror the existing
  `serialize_/parse_*_blob` in protocol.cpp). Constants `max_cache_resources` etc. already headroom this.
- Structure blob carries everything the client needs to render offline: offerings `{creature_id, id, kind,
  ref_id, sort_order}`, greetings `{creature_id, id, internal_name}`, talk_nodes `{id, internal_name}`,
  talk_choices `{node_id, id, internal_name, action, next_node_id, sort_order}`. Carry `internal_name` so
  the client can build `dialogue.*` localization keys. (`creature.<name>.role` rides the EXISTING
  `loc_creature` slice automatically via its `creature.` prefix — no new work beyond authoring the rows.)
- Server:
  - New `dialogue_service` (server) with `bool load(hb::shared::db::database& world)` mirroring
    `creature_service::load`: `select` each of the four tables (empty columns/where = all), build structs
    via `cell_int/cell_text`, store nodes in a map by id and choices bucketed under `node_id`
    (the `m_members[spawn_id]` fan-out idiom), offerings + greetings bucketed under `creature_id`.
  - `cache_service.cpp`: `namespace_of` gains `loc_dialogue -> "dialogue"`; `serialize_structure` gains the
    `npc_dialogue` case (emit the blob above, deterministically ordered for a stable hash).
  - `world_runtime.cpp`: add both ids to `cache_owned` and to `cache_resources::world_enter` (+ `::all`) in
    `content_cache.h`. NPCs are in-world, so the WORLD server owns them (not login).
- Client `content_cache`: `rebuild_derived` parses the new structure blob into lookups; add accessors
  mirroring `item_of`/`creature_of`, e.g. `offerings_of(creature_id)`, `greetings_of(creature_id)`,
  `talk_node(id)`, `choices_of(node_id)`. The localization merge is automatic (id >= 10).

## 7. Wire (thin — pointers + the rolled greeting only; NO display text)

New `message_id`s + POD structs in protocol.h (Hungarian field names per the wire exception), server-
authoritative. The client already has the tree cached, so these only move ids:

- client -> `npc_interact_request { u32 npc_guid }`
- server -> `npc_interact_open { u32 npc_guid; u32 greeting_id }`  (server rolled the greeting)
- client -> `npc_offering_request { u32 npc_guid; u32 offering_id }`
- server -> `npc_talk_state { u32 npc_guid; u32 node_id }`  (entering talk root, and every branch)
- client -> `npc_choice_request { u32 npc_guid; u32 choice_id }`
- client -> `npc_leave_request { u32 npc_guid }`
- server -> `npc_interact_end { u32 npc_guid }`  (Leave, close action, or server force-end)

## 8. Server logic (world_runtime, or a small `npc_interaction` helper it owns)

- Per-player transient conversation state (NOT persisted): the target `npc_guid` and the current
  position (offering-menu, or a `node_id`). One conversation at a time per player.
- `npc_interact_request`: validate the target is a live creature with `interactable = 1`,
  `relationship(player, npc) != enemy` (see open item on the faction rule), and within the interaction
  range (**6 tiles Chebyshev**, a named constexpr). Roll a greeting with the existing rng. Set state =
  menu. Reply `npc_interact_open{guid, greeting_id}`.
- `npc_offering_request`: validate the offering belongs to that NPC; `kind == talk` -> set state =
  node(ref_id), reply `npc_talk_state{guid, ref_id}`. Other kinds: no-op this slice.
- `npc_choice_request`: validate the choice belongs to the current node. `branch` -> state =
  node(next_node_id), reply `npc_talk_state`. `close` -> end (below).
- `npc_leave_request` / auto-end: clear state, reply `npc_interact_end`. AUTO-END when the player moves
  beyond the interaction range, takes/deals combat, the NPC dies/despawns, or the player disconnects.
- Reuse the shared `relationship()` (server + client compute the identical verdict). No new authority
  model — validate then respond, like every other action.

## 9. Client display

### 9a. Initiate + approach
- An interactable NPC gets a talk-affordance cursor (reuse the existing `screen::cursor_frame()` hook +
  the actionable/friendly frame used for keepers). A neutral/keeper NPC is already non-attackable, so make
  a click on an interactable NPC route to TALK, not a swing.
- Click flow: if already within 6 tiles -> send `npc_interact_request`. Else path to within 6 tiles
  (reuse the combat click-to-approach / pending-action pattern) and fire the request on arrival.

### 9b. `npc_dialogue_bar` component (new, owned by `in_game_screen`)
- States: `inactive` | `menu` (rolled greeting + offering buttons) | `node` (talk-node body + choices).
  Holds `npc_guid`, the current greeting/node id, the typewriter reveal, and the caret clock.
- Rendering (KIT, per section 2a): `draw_content_box` panel; the NPC face medallion (contain-fit, from
  `npc_portraits`, same as the test screen); name + role; the message with the typewriter reveal; a row of
  buttons = the server-provided choices/offerings PLUS an always-present client Leave. Port
  `compute_bar_layout`/`draw_bar` from `npc_dialog_test_screen.cpp` (kit-derived insets, `content_pad`,
  native-size `draw_kit_button`) — do not regress that polish.
- **Position**: anchor the panel's BOTTOM just ABOVE the HUD action bar (not the view bottom). Find where
  the action bar computes its on-screen rect (it scales with `graphics.action_bar_scale`); anchor to
  `action_bar_top - margin`. Must hold at 4:3 AND widescreen. Non-modal: the world stays visible.
- **Typewriter**: on each new message (the menu greeting and every node), hold `typewriter_hold_ms` (500)
  showing nothing, then reveal the body quickly at `typewriter_cps` (~60 chars/s). Named constants.
- **Caret**: a block glyph at the tail of the revealed text, **slow** blink `caret_blink_ms` (~1000, vs the
  test screen's 560). It trails the reveal head, then parks at the end.
- **Input**: while active the bar hit-tests + hovers + handles clicks on its own button rects (choices /
  offerings / Leave) and routes each to the right request; Esc or Leave sends `npc_leave_request` and
  closes. World clicks while the bar is open are ignored (do not fall through to move/attack).
- **Message handlers** (in the in-game message loop, beside the cache_sync handling): `npc_interact_open`
  -> menu with that greeting; `npc_talk_state` -> node; `npc_interact_end` -> close.
- **Labels**: offering-category + Leave via `lang::get(...)`; greeting/node body, choice labels, role via
  `content.localization().resolve(...)` with the raw internal name as fallback (upgrades automatically
  once the cache lands, like every other server string).

## 10. Phasing — implement, BUILD, and VERIFY each before the next

1. **DB + content**: `0037` schema, `0038` seed, `lang.json` move. Verify migrations apply on world-server
   boot (`worldserver --self-test` warms a fresh DB single-threaded — see the DB-migration-race note) and a
   `SELECT` shows the rows.
2. **Cache serving**: shared enums/tokens, `cache_resource` + codec, `dialogue_service`, registration.
   Verify the client receives + parses the blob (log the parsed offering/greeting/node/choice counts on the
   client after `world_enter`).
3. **Wire + server logic**: the messages + handlers + conversation state. Verify a full logged round-trip
   (interact -> open -> offering -> node -> branch -> leave) server-side.
4. **Client bar**: the component, initiate/approach, rendering, typewriter, position, input. Verify with a
   headless screenshot via the existing capture flow (bring a client in-world with the charselect-test +
   `--screenshot` path, launched from `run/client`), showing the bar over the world ABOVE the action bar —
   one capture mid-typewriter, one settled.

## 11. Codebase-integration reference (from exploration — use this, don't re-discover)

Schema / DB:
- Migrations live in `assets/server/db/world/` (`NNNN_snake.sql`, one file per `PRAGMA user_version`; boot
  runs each higher-numbered file in a transaction; duplicate version numbers are a hard error). Current max
  `0036`. Every added column supplies a DEFAULT. Timestamps `strftime('%s','now')*1000`.
- DB access `projects/shared/db/database.h`: `select(table, columns={}, where={}, limit=0) -> vector<row>`
  (empty columns/where = all; empty result on both no-rows and failure), `insert/update/remove`,
  RAII `transaction`. Tolerant readers `cell_int/cell_real/cell_text(row, key)` in `cell_readers.h`.
- Loader pattern to mirror: `projects/server/creature_service.cpp::load` — select the parent whole into a
  map by id, then select child tables whole and bucket under the parent id (`m_members[spawn_id]`). Also
  `item_service.cpp` shows joining `localization` rows to definitions by splitting the dotted key into
  `<identifier>.<entity>.<field>` (skip unknown identifiers).

Cache:
- Client `projects/client/content_cache.{h,cpp}`: `content_localization::resolve(key, fallback)` returns the
  cached text or the fallback (the raw-interim behavior). `cache_resource` ids: structure `1..9`, localized
  `>=10`. `content_cache::apply(cache_sync_response|cache_update)` + `rebuild_derived()` merges every
  localized blob and rebuilds structure views (`item_of`, `creature_of` — add `*_of` for dialogue).
  `cache_resources::{char_select, world_enter, all}` in `content_cache.h` list per-phase resources.
- Server `projects/shared/net/cache_service.{h,cpp}`: `load(world, owned, locales)`, `handle(request)`
  (UNCHANGED vs fresh bytes by per-resource fnv1a hash), `recheck(world, push_locale)` (force-push on edit).
  `namespace_of(resource)` maps `loc_* -> "<namespace>."`; `serialize_structure` dispatches per structure
  resource; localized rows loaded by `SELECT key,text FROM localization WHERE locale=?` then C++ prefix-
  filtered by `"<namespace>."` and SORTED for a stable hash.
- World server registration: `projects/server/world_runtime.cpp` builds `cache_owned` (~lines 197-202),
  answers `cache_sync_request` inline (`m_cache.handle(*request)`), and force-pushes via `recheck_cache`
  every 5s (~lines 3826-3841, 3912-3916). Protocol structs: `cache_sync_request/response`,
  `cache_update` (message_ids `0x00C0..0x00C2`); blob codecs in `protocol.cpp` (`serialize_/parse_*_blob`).
  `cache_default_locale = "enUS"` is the only locale.
- Raw-interim resolve sites for reference (each resolves per-frame, upgrades after a `cache_update`):
  creatures `in_game_screen.cpp` ~2312-2320, items `inventory_panel.cpp` ~158-166, maps
  `in_game_screen.cpp::localized_map_name`.

Localization: `projects/shared/game/localization.h` — `key(identifier, entity, field)`; namespaces
`ns_item/effect/archetype/map/creature`; fields `field_name/description`. Add `ns_dialogue` + body/label/role.

Client find-yourself (not fully mapped — locate these): where `in_game_screen` computes the HUD **action
bar rect** (scales with `graphics.action_bar_scale`) so the dialogue bar can anchor above it; and the
combat **click-to-approach / pending-action** flow (left-click a creature out of reach -> walk then act) to
reuse for the 6-tile approach. The polished bar layout to PORT is `npc_dialog_test_screen.cpp`
(`compute_bar_layout`, `draw_bar`, `draw_portrait_contained`).

## 12. Open items (defaults are chosen so you can build; flag if a default causes friction)

- **Faction gate = `relationship(player, npc) != enemy`** (friendly OR neutral). The user said "same
  faction", but strict same-faction locks out the default **traveler** (every fresh player) from every
  neutral/town keeper and makes the feature untestable. `!= enemy` honors the intent (no interacting with
  hostiles / enemy-faction NPCs) while keeping travelers usable. This is the ONE gameplay rule most likely
  to be adjusted — leave it a single named predicate so it flips trivially.
- **Interaction range = 6 tiles (Chebyshev)**, a named constexpr.
- **Two-level entry**: the interaction opens on the greeting + offering buttons; the Talk offering opens
  the talk-tree root. (Faithful to the agreed model; costs a talk-only NPC one extra click.)
- **Typewriter beat on every message** (menu greeting and each node), not just the first.
- **No server Back-stack**: "Back" is authored forward edges only (choices whose `next_node_id` points at an
  earlier node), as in the seed.
