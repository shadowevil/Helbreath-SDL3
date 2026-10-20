## Dyed items keep their colour on the ground, pasted chat commands, shared command ids

### Server (login/world)

- `make_ground_item_appeared` fills the new `ground_item_appeared.color_id` from `ground_item.color_id` (HB-0623).
- `chat_command_id` moved to `shared/game/chat_command_id.h` (`hb::shared::game`) so the client shares the ids; `chat_command_manager.h` brings it into `hb::server::chat_commands` with a using-declaration (HB-0617).
- The comment on `slots_under_ceiling` names its caller, `plan_starter_items`; the bag ceiling helpers stay (HB-0602).

### Shared

- `ground_item_appeared` gains a trailing `u16 color_id`, the dropped copy's dye (0 = the type's own colour) (HB-0623).

### Client

- The ground-item draw tints through `item_art::color_of_piece` with the wire `color_id`, so a dyed item keeps its dye on the ground (HB-0623).
- A pasted multi-character text event consumes its leading invokers (`/`, channel invokers, `\` escape) like typed keystrokes, so a pasted `/command` line enters command mode with hints (HB-0601).
- UI sheets grouped by widget family, pilot (HB-0546): the kit buttons moved from `sprites/ui_widgets/00` to their own sheet `sprites/ui/buttons/00` (slot `ui_widgets::buttons` = 7, `general.hba`), addressed by shared `widget_state` / `button_width` enums and `button_frame(width, state)` instead of 20 `kit_btn_*` constants; `kit_button` takes a `button_width`; the two blank frames left in `ui_widgets/00` are removed and its later constants repointed (98 frames). Draw counts and texture changes unchanged in game. M2: every kit family has its own sheet (`sprites/ui/{content_box,close_button,steppers,select_glow,tab,scrollbar}/00`; the label plate lives in `content_box`); `ui_widgets/00` is retired and `01..06` renumbered `00..05` (`ui_frame_sizes.json` remapped); a `family_sheets` table (static_asserted unique and contiguous from `legacy_sheet_count`) drives one load loop that fails loudly on a missing sheet; per-frame constants replaced by shared `nine_slice` / `eight_slice` / `three_slice` / `widget_state` enums and frame helpers; scroll views, sliders, text areas, tab strips and steppers take their own family sheet; `draw_content_box` no longer draws the close X (the dialog does); pivot hot reload covers the family sheets (`pivot_reload_group.first_slot`).
- Testing-only draw counter: `hb_probe` `draw_stats` {world/ui draws, texture changes} per presented frame (`sdl_renderer` `COUNT_DRAW`, a no-op in Release).
- `/to` and GM click-teleport read their command ids from the shared `chat_command_id` (`to`, `teleport`) instead of literals 6 and 10 (HB-0617).

### Project

- npc_builder reads the paper-doll layout from `data/doll_layout.json` in `items.hba` (`archive_store.doll_layout`, read-only through hbacli); its `DOLL_ANCHORS` / `DOLL_REF` copy is gone (HB-0549).
- `src/tools/frame_namer/` (HB-0546 M0): a local tool on port 18540 that shows a spritesheet's frames, names frames and ranges (seeded from `asset_ids.h`), and saves `data/frames/<group>_<NN>.json` into the sheet's `.hba` through `hbacli add` - refused while the Workbench has the archive open (read-only `get_state`) or the archive changed since load, backed up through `backup.ps1` first, re-extracted and byte-compared plus `hbacli verify` after; loopback Host/Origin checks, one save lock, live in-place page patching. Selftest 101/101 on a scratch copy.
- `database_versioning.md`: every row a data migration inserts into an auto-numbered table states its id (HB-0639).
- `CLAUDE.md`: a feature branch is deleted locally and on the remote after it merges into `dev`.
- The Debug client builds as `client_d.exe`, Release stays `client.exe` (`TargetName` per configuration), so both live side by side in `bin/client`; the agent bridge launches `client_d.exe`, `deploy_assets.ps1`'s running-client check covers both, docs and agent briefs name the right exe (HB-0683).
