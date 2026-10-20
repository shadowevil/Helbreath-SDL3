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
- Kit buttons are nine-slice at any size (HB-0546): `sprites/ui/buttons/00` is 36 frames (4 `widget_state` x 9 `nine_slice` parts, from the user's `buttons.png`), `button_frame(state, part)`; `nine_slice_batch` builds each button into one `renderer::draw_pixel_quads` geometry draw (alpha or additive `pixel_blend`, pixel-art sampling, 1-texel pieces one stretched quad, half-texel inset only at fractional scales, colour mod reset); `button_preset_size` (xl/l/m/s/xs) replaces `button_width`; the disabled state draws its own frame and `button_disabled_tint` is gone; the Level-Up glow draws the normal nine-slice additively.
- Confirm dialogs size to their wrapped body: `yes_no_dialog` measures the text through `rich_text::paragraph::layout`, and `dialog_manager::prime` calls the new `dialog::fit_content` before centring, so a long message no longer runs under the buttons (HB-0686).
- The character-select card glow is generated in post (HB-0689): a `glow` kind in the kit shape cache, `draw_inner_glow` (one bake nine-sliced to any size, tinted per frame for hover and pulse), kept inside the card because the cards sit 1 px apart; the `sprites/ui/select_glow` sheet, its slot, `family_sheets` row and frame helpers are removed and `tab` / `scrollbar` renumber.
- `sprites/ui/close_button/00` re-authored by the user at higher quality; same 4 frames, 38x38, same pivots, so no code change.
- Content-box titles wrap before they shrink (HB-0687): `fit_title_lines` gives one native line, else two native lines split at the most balanced space, else the two lines shrunk together (`max_title_lines`); `content_box_title_plate` returns a `title_plate` {fit, `plate_w`, `extra_h`} that every caller feeds to the style (`label_min_width`, new `label_extra_height`) and hands to `draw_content_box_title`, which no longer recomputes it; `content_box_title_plate_width` is removed; the ornate header title follows the same order inside its band; dialogs cache the plate keyed on a copy of the title, the panel width and the font, and `compute_layout` / `set_content_size` / the drag band add its extra height.
- `dialog_manager::dims_world` builds in every configuration (the veil uses it), fixing the Release link.
- Testing-only draw counter: `hb_probe` `draw_stats` {world/ui draws, texture changes} per presented frame (`sdl_renderer` `COUNT_DRAW`, a no-op in Release).
- `/to` and GM click-teleport read their command ids from the shared `chat_command_id` (`to`, `teleport`) instead of literals 6 and 10 (HB-0617).

### Project

- npc_builder reads the paper-doll layout from `data/doll_layout.json` in `items.hba` (`archive_store.doll_layout`, read-only through hbacli); its `DOLL_ANCHORS` / `DOLL_REF` copy is gone (HB-0549).
- `src/tools/frame_namer/` (HB-0546 M0): a local tool on port 18540 that shows a spritesheet's frames, names frames and ranges (seeded from `asset_ids.h`), and saves `data/frames/<group>_<NN>.json` into the sheet's `.hba` through `hbacli add` - refused while the Workbench has the archive open (read-only `get_state`) or the archive changed since load, backed up through `backup.ps1` first, re-extracted and byte-compared plus `hbacli verify` after; loopback Host/Origin checks, one save lock, live in-place page patching. Selftest 101/101 on a scratch copy.
- `database_versioning.md`: every row a data migration inserts into an auto-numbered table states its id (HB-0639).
- `CLAUDE.md`: a feature branch is deleted locally and on the remote after it merges into `dev`.
- The Debug client builds as `client_d.exe`, Release stays `client.exe` (`TargetName` per configuration), so both live side by side in `bin/client`; the agent bridge launches `client_d.exe`, `deploy_assets.ps1`'s running-client check covers both, docs and agent briefs name the right exe (HB-0683).
